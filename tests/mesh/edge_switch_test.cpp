// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <gtest/gtest.h>

#include "lib/cooperation/core/share/mesh/edge_switch.h"

#include <string>

using namespace coop::share::mesh;

namespace {

class FakeGrabber : public deskmesh::IInputGrabber {
public:
    deskmesh::Status grab(const deskmesh::GrabOptions &options) override
    {
        grabOptions = options;
        grabCalls++;
        if (!grabStatus)
            return grabStatus;
        grabbed = true;
        return {};
    }

    deskmesh::Status ungrab(int returnX, int returnY) override
    {
        ungrabCalls++;
        lastReturnX = returnX;
        lastReturnY = returnY;
        grabbed = false;
        return {};
    }

    bool isGrabbed() const override { return grabbed; }

    deskmesh::Status warpPointer(int, int) override { return {}; }

    deskmesh::LockState lockState() const override { return state; }

    deskmesh::PointerState pointerState() const override { return {}; }

    void setGrabCallback(
            std::function<void(deskmesh::GrabState, const deskmesh::Status &)>) override
    {
    }

    deskmesh::Status grabStatus;
    int grabCalls = 0;
    int ungrabCalls = 0;
    int lastReturnX = -1;
    int lastReturnY = -1;
    bool grabbed = false;
    deskmesh::GrabOptions grabOptions;
    deskmesh::LockState state;
};

struct Harness {
    ServerConfig config;
    std::string localScreen = "server";
    ScreenRect localRect { 0, 0, 1000, 700 };
    ScreenInfo clientInfo { 0, 0, 800, 600, 0, 0, 0 };

    bool enterOk = true;
    bool forwardOk = true;
    int enterCalls = 0;
    int enterX = -1;
    int enterY = -1;
    int leaveCalls = 0;
    int forwardCalls = 0;
    deskmesh::InputEvent lastForward;

    FakeGrabber grabber;
    EdgeSwitchController controller;

    Harness()
        : controller(config, localScreen, localRect, makeCallbacks())
    {
        config.screens["server"].name = "server";
        config.screens["client"].name = "client";
        config.links["server"][Direction::Right] = "client";
        controller.setConfig(config);
        controller.setGrabber(&grabber);
    }

    EdgeSwitchCallbacks makeCallbacks()
    {
        EdgeSwitchCallbacks callbacks;
        callbacks.enterRemote = [this](int x, int y, std::string *) {
            enterCalls++;
            enterX = x;
            enterY = y;
            return enterOk;
        };
        callbacks.leaveRemote = [this](std::string *) {
            leaveCalls++;
            return true;
        };
        callbacks.forwardInput = [this](const deskmesh::InputEvent &event, std::string *) {
            forwardCalls++;
            lastForward = event;
            return forwardOk;
        };
        callbacks.clientScreenInfo = [this]() { return clientInfo; };
        return callbacks;
    }
};

deskmesh::InputEvent edgeEvent(int x, int y)
{
    deskmesh::InputEvent event;
    event.type = deskmesh::InputEvent::Type::ScreenEdge;
    event.x = x;
    event.y = y;
    return event;
}

deskmesh::InputEvent motionEvent(int deltaX, int deltaY)
{
    deskmesh::InputEvent event;
    event.type = deskmesh::InputEvent::Type::PointerMotion;
    event.deltaX = deltaX;
    event.deltaY = deltaY;
    return event;
}

} // namespace

TEST(EdgeSwitchControllerTest, SwitchesOnLinkedRightEdge)
{
    Harness h;
    EXPECT_TRUE(h.controller.handleEvent(edgeEvent(999, 350)));
    EXPECT_TRUE(h.controller.isRemote());
    EXPECT_EQ(h.grabber.grabCalls, 1);
    EXPECT_EQ(h.enterCalls, 1);
    EXPECT_EQ(h.enterX, 0);
    // 1000x700 local -> 800x600 client maps 350 to 300 by fraction.
    EXPECT_EQ(h.enterY, 300);
}

TEST(EdgeSwitchControllerTest, IgnoresUnlinkedEdge)
{
    Harness h;
    EXPECT_FALSE(h.controller.handleEvent(edgeEvent(500, 699)));
    EXPECT_FALSE(h.controller.isRemote());
    EXPECT_EQ(h.grabber.grabCalls, 0);
    EXPECT_EQ(h.enterCalls, 0);
}

TEST(EdgeSwitchControllerTest, LockedCornersDoNotSwitch)
{
    Harness h;
    ScreenOptions &options = h.config.screens["server"].options;
    options.hasSwitchCorners = true;
    options.switchCorners = kCornerTopRight;
    options.hasSwitchCornerSize = true;
    options.switchCornerSize = 20;
    h.controller.setConfig(h.config);

    EXPECT_FALSE(h.controller.handleEvent(edgeEvent(999, 5)));
    EXPECT_FALSE(h.controller.isRemote());

    EXPECT_TRUE(h.controller.handleEvent(edgeEvent(999, 300)));
    EXPECT_TRUE(h.controller.isRemote());
}

TEST(EdgeSwitchControllerTest, GrabFailureKeepsLocal)
{
    Harness h;
    h.grabber.grabStatus = deskmesh::Status(deskmesh::StatusCode::Conflict, "busy");
    std::string error;
    EXPECT_FALSE(h.controller.handleEvent(edgeEvent(999, 350), &error));
    EXPECT_FALSE(h.controller.isRemote());
    EXPECT_EQ(h.enterCalls, 0);
    EXPECT_NE(error.find("cannot grab"), std::string::npos);
}

TEST(EdgeSwitchControllerTest, EnterFailureUngrabs)
{
    Harness h;
    h.enterOk = false;
    EXPECT_FALSE(h.controller.handleEvent(edgeEvent(999, 350)));
    EXPECT_FALSE(h.controller.isRemote());
    EXPECT_EQ(h.grabber.grabCalls, 1);
    EXPECT_EQ(h.grabber.ungrabCalls, 1);
    EXPECT_FALSE(h.grabber.grabbed);
}

TEST(EdgeSwitchControllerTest, TracksRemoteMotionAndReturns)
{
    Harness h;
    ASSERT_TRUE(h.controller.handleEvent(edgeEvent(999, 350)));
    ASSERT_TRUE(h.controller.isRemote());

    EXPECT_TRUE(h.controller.handleEvent(motionEvent(-5, 0)));
    EXPECT_FALSE(h.controller.isRemote());
    EXPECT_EQ(h.leaveCalls, 1);
    EXPECT_EQ(h.grabber.ungrabCalls, 1);
    // Returning from the left side of the client warps near the local right
    // edge, inside the suppression margin.
    EXPECT_EQ(h.grabber.lastReturnX, 996);
    EXPECT_EQ(h.grabber.lastReturnY, 350);
    EXPECT_EQ(h.forwardCalls, 0);
}

TEST(EdgeSwitchControllerTest, ClampsOnUnlinkedClientEdge)
{
    Harness h;
    ASSERT_TRUE(h.controller.handleEvent(edgeEvent(999, 350)));
    ASSERT_TRUE(h.controller.isRemote());

    // The client's right edge has no linked neighbour: Deskflow clamps the
    // pointer there instead of returning to the local screen.
    EXPECT_TRUE(h.controller.handleEvent(motionEvent(790, 0)));
    EXPECT_TRUE(h.controller.isRemote());
    EXPECT_TRUE(h.controller.handleEvent(motionEvent(20, 0)));
    EXPECT_TRUE(h.controller.isRemote());
    EXPECT_EQ(h.leaveCalls, 0);
    EXPECT_EQ(h.forwardCalls, 2);
    EXPECT_EQ(h.lastForward.x, 799);
    EXPECT_EQ(h.lastForward.deltaX, 0);

    // The same applies to the top and bottom edges.
    EXPECT_TRUE(h.controller.handleEvent(motionEvent(0, 400)));
    EXPECT_TRUE(h.controller.isRemote());
    EXPECT_EQ(h.lastForward.y, 599);

    // Reversing direction moves the pointer again immediately.
    EXPECT_TRUE(h.controller.handleEvent(motionEvent(-10, -10)));
    EXPECT_TRUE(h.controller.isRemote());
    EXPECT_EQ(h.lastForward.x, 789);
    EXPECT_EQ(h.lastForward.y, 589);

    // Leaving through the entry edge still returns to the local screen.
    EXPECT_TRUE(h.controller.handleEvent(motionEvent(-800, 0)));
    EXPECT_FALSE(h.controller.isRemote());
    EXPECT_EQ(h.leaveCalls, 1);
}

TEST(EdgeSwitchControllerTest, ForwardsRemoteMotionWithClientOrigin)
{
    Harness h;
    h.clientInfo = { 1920, 0, 800, 600, 0, 0, 0 };
    ASSERT_TRUE(h.controller.handleEvent(edgeEvent(999, 350)));
    ASSERT_TRUE(h.controller.isRemote());

    EXPECT_TRUE(h.controller.handleEvent(motionEvent(10, 20)));
    EXPECT_TRUE(h.controller.isRemote());
    ASSERT_EQ(h.forwardCalls, 1);
    EXPECT_EQ(h.lastForward.x, 1930);
    EXPECT_EQ(h.lastForward.y, 320);
}

TEST(EdgeSwitchControllerTest, ForwardsKeysButtonsAndWheelRemotely)
{
    Harness h;
    ASSERT_TRUE(h.controller.handleEvent(edgeEvent(999, 350)));

    deskmesh::InputEvent key;
    key.type = deskmesh::InputEvent::Type::KeyPress;
    key.keysym = 0x61;
    EXPECT_TRUE(h.controller.handleEvent(key));

    deskmesh::InputEvent button;
    button.type = deskmesh::InputEvent::Type::ButtonPress;
    button.button = 1;
    EXPECT_TRUE(h.controller.handleEvent(button));

    deskmesh::InputEvent wheel;
    wheel.type = deskmesh::InputEvent::Type::Wheel;
    wheel.deltaY = 1;
    EXPECT_TRUE(h.controller.handleEvent(wheel));

    EXPECT_EQ(h.forwardCalls, 3);
    EXPECT_EQ(h.lastForward.type, deskmesh::InputEvent::Type::Wheel);
}

TEST(EdgeSwitchControllerTest, ExplicitLeaveWarpesInside)
{
    Harness h;
    ASSERT_TRUE(h.controller.enterRemote(Direction::Right, 999, 350));
    ASSERT_TRUE(h.controller.isRemote());

    EXPECT_TRUE(h.controller.leaveRemote());
    EXPECT_FALSE(h.controller.isRemote());
    EXPECT_EQ(h.leaveCalls, 1);
    EXPECT_EQ(h.grabber.ungrabCalls, 1);
    EXPECT_EQ(h.grabber.lastReturnX, 996);
    EXPECT_EQ(h.grabber.lastReturnY, 350);
}

TEST(EdgeSwitchControllerTest, HandlesNegativeLocalOrigin)
{
    Harness h;
    h.localRect = { -1000, 0, 1000, 700 };
    h.config.links["server"][Direction::Left] = "client";
    h.controller.setLocalScreen("server", h.localRect);
    h.controller.setConfig(h.config);

    EXPECT_TRUE(h.controller.handleEvent(edgeEvent(-1000, 100)));
    EXPECT_TRUE(h.controller.isRemote());
    EXPECT_EQ(h.enterX, 799);
    // 700 high local -> 600 high client maps 100 to 86 by fraction.
    EXPECT_EQ(h.enterY, 86);
}

TEST(EdgeSwitchControllerTest, MapsFractionallyBetweenDifferentScreenSizes)
{
    Harness h;
    h.localRect = { 0, 0, 3840, 2160 };
    h.clientInfo = { 0, 0, 1920, 1080, 0, 0, 0 };
    h.controller.setLocalScreen("server", h.localRect);

    ASSERT_TRUE(h.controller.handleEvent(edgeEvent(3839, 1080)));
    ASSERT_TRUE(h.controller.isRemote());
    EXPECT_EQ(h.enterX, 0);
    // The middle of the 4K server edge enters the middle of the 1080p client.
    EXPECT_EQ(h.enterY, 540);

    // Downward motion from the middle of the client stays remote; the old
    // clamped mapping entered at y=1079 and left on the first downward step.
    EXPECT_TRUE(h.controller.handleEvent(motionEvent(0, 100)));
    EXPECT_TRUE(h.controller.isRemote());
    EXPECT_EQ(h.lastForward.y, 640);
    EXPECT_TRUE(h.controller.handleEvent(motionEvent(0, -100)));
    EXPECT_TRUE(h.controller.isRemote());

    EXPECT_TRUE(h.controller.handleEvent(motionEvent(100, 0)));
    EXPECT_TRUE(h.controller.isRemote());
    EXPECT_TRUE(h.controller.handleEvent(motionEvent(-101, 0)));
    EXPECT_FALSE(h.controller.isRemote());
    EXPECT_EQ(h.grabber.lastReturnX, 3836);
    // Returning at the middle of the client edge lands in the middle of the
    // server, not at the clamped y=1079.
    EXPECT_EQ(h.grabber.lastReturnY, 1081);
}

TEST(EdgeSwitchControllerTest, ForwardFailureReleasesGrab)
{
    Harness h;
    ASSERT_TRUE(h.controller.handleEvent(edgeEvent(999, 350)));
    h.forwardOk = false;

    deskmesh::InputEvent key;
    key.type = deskmesh::InputEvent::Type::KeyPress;
    key.keysym = 0x61;
    EXPECT_TRUE(h.controller.handleEvent(key));
    EXPECT_FALSE(h.controller.isRemote());
    EXPECT_EQ(h.grabber.ungrabCalls, 1);
}

TEST(LockStateTest, BuildsModifierMaskFromLockState)
{
    deskmesh::LockState state;
    EXPECT_EQ(lockStateMask(state), 0u);
    state.capsLock = true;
    EXPECT_EQ(lockStateMask(state), kModifierCapsLock);
    state.numLock = true;
    EXPECT_EQ(lockStateMask(state), kModifierCapsLock | kModifierNumLock);
    state.scrollLock = true;
    EXPECT_EQ(lockStateMask(state),
              kModifierCapsLock | kModifierNumLock | kModifierScrollLock);
}

TEST(LockStateTest, EntryMaskHonoursHalfDuplexOptions)
{
    ServerConfig config;
    config.screens["server"].name = "server";
    ScreenOptions &options = config.screens["server"].options;
    options.halfDuplexCapsLock = true;
    options.halfDuplexScrollLock = true;

    deskmesh::LockState state;
    state.capsLock = true;
    state.numLock = true;
    state.scrollLock = true;
    EXPECT_EQ(entryMask(config, "server", state), kModifierNumLock);
    EXPECT_EQ(entryMask(config, "missing", state),
              kModifierCapsLock | kModifierNumLock | kModifierScrollLock);
}

TEST(LockStateTest, ControllerReadsGrabberState)
{
    Harness h;
    h.config.screens["server"].options.halfDuplexNumLock = true;
    h.controller.setConfig(h.config);
    h.grabber.state.capsLock = true;
    h.grabber.state.numLock = true;
    EXPECT_EQ(h.controller.currentMask(), kModifierCapsLock);
}
