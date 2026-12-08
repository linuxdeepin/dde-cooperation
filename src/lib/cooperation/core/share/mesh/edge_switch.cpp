// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "edge_switch.h"

#include <algorithm>
#include <utility>

namespace coop {
namespace share {
namespace mesh {

namespace {

bool fail(std::string *error, std::string message)
{
    if (error)
        *error = std::move(message);
    return false;
}

int clampCoordinate(int value, int low, int high)
{
    if (high < low)
        return low;
    return std::clamp(value, low, high);
}

// Deskflow maps positions between screens of different sizes by fraction
// (Server::mapToFraction/mapToPixel), so a pointer entering a neighbour at
// the middle of an edge lands in the middle of the peer edge. Mapping the
// absolute coordinate instead would put a 1080p client at its bottom edge
// when the 4K server is entered at 1080, where the first downward motion
// immediately leaves the client again.
int mapCoordinate(int value, int sourceOrigin, int sourceLength, int targetLength)
{
    if (sourceLength <= 0 || targetLength <= 0)
        return 0;
    long long relative = static_cast<long long>(value) - sourceOrigin;
    relative = std::clamp(relative, 0LL, static_cast<long long>(sourceLength - 1));
    // floor((relative + 0.5) * targetLength / sourceLength)
    long long mapped = ((2 * relative + 1) * static_cast<long long>(targetLength))
            / (2LL * sourceLength);
    mapped = std::clamp(mapped, 0LL, static_cast<long long>(targetLength - 1));
    return static_cast<int>(mapped);
}

Direction oppositeDirection(Direction direction)
{
    switch (direction) {
    case Direction::Left: return Direction::Right;
    case Direction::Right: return Direction::Left;
    case Direction::Top: return Direction::Bottom;
    case Direction::Bottom: return Direction::Top;
    }
    return Direction::Right;
}

} // namespace

uint16_t lockStateMask(const deskmesh::LockState &state)
{
    uint16_t mask = 0;
    if (state.capsLock)
        mask |= kModifierCapsLock;
    if (state.numLock)
        mask |= kModifierNumLock;
    if (state.scrollLock)
        mask |= kModifierScrollLock;
    return mask;
}

uint16_t entryMask(const ServerConfig &config, const std::string &screen,
                   const deskmesh::LockState &state)
{
    uint16_t mask = lockStateMask(state);
    if (const ScreenOptions *options = config.screenOptions(screen)) {
        if (options->halfDuplexCapsLock)
            mask &= ~kModifierCapsLock;
        if (options->halfDuplexNumLock)
            mask &= ~kModifierNumLock;
        if (options->halfDuplexScrollLock)
            mask &= ~kModifierScrollLock;
    }
    return mask;
}

EdgeSwitchController::EdgeSwitchController(const ServerConfig &config,
                                           std::string localScreen,
                                           const ScreenRect &localRect,
                                           EdgeSwitchCallbacks callbacks)
    : config_(config), localScreen_(std::move(localScreen)), localRect_(localRect),
      callbacks_(std::move(callbacks))
{
}

void EdgeSwitchController::setConfig(const ServerConfig &config)
{
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = config;
}

void EdgeSwitchController::setLocalScreen(std::string screen, const ScreenRect &rect)
{
    std::lock_guard<std::mutex> lock(mutex_);
    localScreen_ = std::move(screen);
    localRect_ = rect;
}

void EdgeSwitchController::setCallbacks(EdgeSwitchCallbacks callbacks)
{
    std::lock_guard<std::mutex> lock(mutex_);
    callbacks_ = std::move(callbacks);
}

void EdgeSwitchController::setGrabber(deskmesh::IInputGrabber *grabber)
{
    std::lock_guard<std::mutex> lock(mutex_);
    grabber_ = grabber;
}

bool EdgeSwitchController::isRemote() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return remote_;
}

ScreenRect EdgeSwitchController::localScreenRect() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return localRect_;
}

int EdgeSwitchController::returnMargin() const
{
    // Keep the pointer clear of the edge band so ungrab() does not immediately
    // re-trigger a switch.
    return 3;
}

bool EdgeSwitchController::handleEvent(const deskmesh::InputEvent &event,
                                       std::string *error)
{
    std::lock_guard<std::mutex> lock(mutex_);

    if (!remote_) {
        if (event.type != deskmesh::InputEvent::Type::ScreenEdge)
            return false;

        lastLocalX_ = event.x;
        lastLocalY_ = event.y;
        const EdgeSwitch edge =
                detectEdgeSwitch(config_, localScreen_, localRect_, event.x, event.y);
        if (!edge.switchScreen)
            return false;
        return enterRemoteLocked(edge.direction, event.x, event.y, error);
    }

    if (event.type == deskmesh::InputEvent::Type::ScreenEdge)
        return false;

    if (event.type == deskmesh::InputEvent::Type::PointerMotion) {
        remoteX_ += event.deltaX;
        remoteY_ += event.deltaY;

        ScreenInfo clientInfo;
        if (callbacks_.clientScreenInfo)
            clientInfo = callbacks_.clientScreenInfo();
        const int width = std::max(1, static_cast<int>(clientInfo.w));
        const int height = std::max(1, static_cast<int>(clientInfo.h));

        if (remoteX_ < 0 || remoteX_ >= width || remoteY_ < 0 || remoteY_ >= height) {
            // Deskflow semantics (Server::onMouseMoveSecondary): an
            // exit from the client screen switches only to a screen linked on
            // that edge; otherwise the pointer is clamped to the edge. With
            // the two-screen layout the link back to the local screen sits on
            // the edge we entered through, so only that edge returns. Any
            // other edge used to teleport the user straight back home.
            Direction exitDirection = Direction::Right;
            if (remoteX_ < 0)
                exitDirection = Direction::Left;
            else if (remoteX_ >= width)
                exitDirection = Direction::Right;
            else if (remoteY_ < 0)
                exitDirection = Direction::Top;
            else
                exitDirection = Direction::Bottom;

            if (exitDirection == oppositeDirection(entryDirection_)) {
                leaveRemoteLocked(remoteX_, remoteY_, error);
                return true;
            }

            remoteX_ = std::clamp(remoteX_, 0, width - 1);
            remoteY_ = std::clamp(remoteY_, 0, height - 1);
            // Pull the peer pointer back to the edge, like Deskflow's
            // mouseMove() after clamping.
            deskmesh::InputEvent clamped = event;
            clamped.deltaX = 0;
            clamped.deltaY = 0;
            clamped.x = clientInfo.x + remoteX_;
            clamped.y = clientInfo.y + remoteY_;
            forwardLocked(clamped, error);
            return true;
        }

        deskmesh::InputEvent forwarded = event;
        forwarded.x = clientInfo.x + remoteX_;
        forwarded.y = clientInfo.y + remoteY_;
        forwardLocked(forwarded, error);
        return true;
    }

    if (!forwardLocked(event, error)) {
        leaveRemoteLocked(remoteX_, remoteY_, error);
        return true;
    }
    return true;
}

bool EdgeSwitchController::enterRemote(Direction direction, int edgeX, int edgeY,
                                       std::string *error)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (remote_)
        return true;
    lastLocalX_ = edgeX;
    lastLocalY_ = edgeY;
    return enterRemoteLocked(direction, edgeX, edgeY, error);
}

bool EdgeSwitchController::leaveRemote(std::string *error)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!remote_)
        return true;
    return leaveRemoteLocked(remoteX_, remoteY_, error);
}

uint16_t EdgeSwitchController::currentMask() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!grabber_)
        return 0;
    return entryMask(config_, localScreen_, grabber_->lockState());
}

bool EdgeSwitchController::enterRemoteLocked(Direction direction, int edgeX, int edgeY,
                                             std::string *error)
{
    if (!callbacks_.enterRemote)
        return fail(error, "no remote screen is available");

    ScreenInfo clientInfo;
    if (callbacks_.clientScreenInfo)
        clientInfo = callbacks_.clientScreenInfo();
    const int width = std::max(1, static_cast<int>(clientInfo.w));
    const int height = std::max(1, static_cast<int>(clientInfo.h));

    int entryX = 0;
    int entryY = 0;
    switch (direction) {
    case Direction::Right:
        entryX = 0;
        entryY = mapCoordinate(edgeY, localRect_.y, localRect_.height, height);
        break;
    case Direction::Left:
        entryX = width - 1;
        entryY = mapCoordinate(edgeY, localRect_.y, localRect_.height, height);
        break;
    case Direction::Bottom:
        entryX = mapCoordinate(edgeX, localRect_.x, localRect_.width, width);
        entryY = 0;
        break;
    case Direction::Top:
        entryX = mapCoordinate(edgeX, localRect_.x, localRect_.width, width);
        entryY = height - 1;
        break;
    }

    bool grabbedHere = false;
    if (grabber_ && !grabber_->isGrabbed()) {
        deskmesh::GrabOptions options;
        options.hideCursor = true;
        if (const ScreenOptions *screen = config_.screenOptions(localScreen_))
            options.preserveFocus = screen->preserveFocus;
        const deskmesh::Status status = grabber_->grab(options);
        if (!status)
            return fail(error, "cannot grab local input: " + status.message);
        grabbedHere = true;
    }

    if (!callbacks_.enterRemote(entryX, entryY, error)) {
        if (grabbedHere)
            grabber_->ungrab(lastLocalX_, lastLocalY_);
        return false;
    }

    remote_ = true;
    entryDirection_ = direction;
    remoteX_ = entryX;
    remoteY_ = entryY;
    return true;
}

bool EdgeSwitchController::leaveRemoteLocked(int returnX, int returnY, std::string *error)
{
    ScreenInfo clientInfo;
    if (callbacks_.clientScreenInfo)
        clientInfo = callbacks_.clientScreenInfo();
    const int width = std::max(1, static_cast<int>(clientInfo.w));
    const int height = std::max(1, static_cast<int>(clientInfo.h));
    const int margin = returnMargin();

    int localX = lastLocalX_;
    int localY = lastLocalY_;
    switch (entryDirection_) {
    case Direction::Right:
        localX = localRect_.x + localRect_.width - 1 - margin;
        localY = localRect_.y
                + mapCoordinate(returnY, 0, height, localRect_.height);
        break;
    case Direction::Left:
        localX = localRect_.x + margin;
        localY = localRect_.y
                + mapCoordinate(returnY, 0, height, localRect_.height);
        break;
    case Direction::Bottom:
        localY = localRect_.y + localRect_.height - 1 - margin;
        localX = localRect_.x
                + mapCoordinate(returnX, 0, width, localRect_.width);
        break;
    case Direction::Top:
        localY = localRect_.y + margin;
        localX = localRect_.x
                + mapCoordinate(returnX, 0, width, localRect_.width);
        break;
    }
    localX = clampCoordinate(localX, localRect_.x,
                             localRect_.x + std::max(0, localRect_.width - 1));
    localY = clampCoordinate(localY, localRect_.y,
                             localRect_.y + std::max(0, localRect_.height - 1));

    std::string leaveError;
    if (callbacks_.leaveRemote && !callbacks_.leaveRemote(&leaveError) && error)
        *error = leaveError;

    if (grabber_ && grabber_->isGrabbed()) {
        const deskmesh::Status status = grabber_->ungrab(localX, localY);
        if (!status && error && error->empty())
            *error = "cannot release local input: " + status.message;
    }

    remote_ = false;
    lastLocalX_ = localX;
    lastLocalY_ = localY;
    return leaveError.empty();
}

bool EdgeSwitchController::forwardLocked(const deskmesh::InputEvent &event,
                                         std::string *error)
{
    if (!callbacks_.forwardInput)
        return fail(error, "no remote input sink");
    return callbacks_.forwardInput(event, error);
}

} // namespace mesh
} // namespace share
} // namespace coop
