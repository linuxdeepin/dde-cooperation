// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "keymap.h"
#include "protocol_types.h"
#include "server_config.h"

#include <deskmesh/input.h>

#include <functional>
#include <mutex>
#include <string>

namespace coop {
namespace share {
namespace mesh {

// Hooks used by EdgeSwitchController. They decouple the state machine from
// the wire session so it can be unit tested without a TLS connection.
struct EdgeSwitchCallbacks {
    std::function<bool(int x, int y, std::string *error)> enterRemote;
    std::function<bool(std::string *error)> leaveRemote;
    std::function<bool(const deskmesh::InputEvent &event, std::string *error)> forwardInput;
    std::function<ScreenInfo()> clientScreenInfo;
};

// Legacy modifier mask (including lock bits) for a deskmesh lock state.
uint16_t lockStateMask(const deskmesh::LockState &state);

// CINN mask. halfDuplex* screen options suppress the matching lock bit so the
// remote side keeps its own toggle state.
uint16_t entryMask(const ServerConfig &config, const std::string &screen,
                   const deskmesh::LockState &state);

// Primary-side edge switching state machine.
//
// Local input events come from IInputCapture. While remote is active the
// platform grabber reports relative motion; the controller tracks the virtual
// pointer across the client screen and ungrabs when it leaves that screen.
class EdgeSwitchController {
public:
    EdgeSwitchController() = default;

    EdgeSwitchController(const ServerConfig &config, std::string localScreen,
                         const ScreenRect &localRect, EdgeSwitchCallbacks callbacks);

    void setConfig(const ServerConfig &config);
    void setLocalScreen(std::string screen, const ScreenRect &rect);
    void setCallbacks(EdgeSwitchCallbacks callbacks);
    void setGrabber(deskmesh::IInputGrabber *grabber);

    bool isRemote() const;
    ScreenRect localScreenRect() const;

    // Process one capture event. Returns true when the controller consumed it
    // (switched screens or forwarded it to the remote side).
    bool handleEvent(const deskmesh::InputEvent &event, std::string *error = nullptr);

    // Explicit enter/leave, e.g. from a keyboard shortcut or screen removal.
    bool enterRemote(Direction direction, int edgeX, int edgeY, std::string *error = nullptr);
    bool leaveRemote(std::string *error = nullptr);

    uint16_t currentMask() const;

private:
    bool enterRemoteLocked(Direction direction, int edgeX, int edgeY, std::string *error);
    bool leaveRemoteLocked(int returnX, int returnY, std::string *error);
    bool forwardLocked(const deskmesh::InputEvent &event, std::string *error);
    int returnMargin() const;

    mutable std::mutex mutex_;
    ServerConfig config_;
    std::string localScreen_;
    ScreenRect localRect_;
    EdgeSwitchCallbacks callbacks_;
    deskmesh::IInputGrabber *grabber_ = nullptr;

    bool remote_ = false;
    Direction entryDirection_ = Direction::Right;
    int remoteX_ = 0;
    int remoteY_ = 0;
    int lastLocalX_ = 0;
    int lastLocalY_ = 0;
};

} // namespace mesh
} // namespace share
} // namespace coop
