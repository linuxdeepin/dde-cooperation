// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace coop {
namespace share {
namespace mesh {

enum class Direction {
    Left,
    Right,
    Top,
    Bottom,
};

struct ScreenRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

enum CornerMask : uint32_t {
    kCornerNone = 0,
    kCornerTopLeft = 1,
    kCornerTopRight = 2,
    kCornerBottomLeft = 4,
    kCornerBottomRight = 8,
    kCornerAll = kCornerTopLeft | kCornerTopRight | kCornerBottomLeft | kCornerBottomRight,
};

struct ScreenOptions {
    bool halfDuplexCapsLock = false;
    bool halfDuplexNumLock = false;
    bool halfDuplexScrollLock = false;
    bool xtestIsXineramaUnaware = false;
    bool preserveFocus = false;
    bool hasSwitchCorners = false;
    uint32_t switchCorners = kCornerNone;
    bool hasSwitchCornerSize = false;
    int switchCornerSize = 0;
};

struct ScreenDefinition {
    std::string name;
    ScreenOptions options;
};

// Server configuration (screens/links/options). Only the fields used
// by dde-cooperation are modelled; unknown screen options are ignored for
// forward compatibility, while malformed syntax is rejected.
struct ServerConfig {
    std::map<std::string, ScreenDefinition> screens;
    std::map<std::string, std::map<Direction, std::string>> links;

    bool relativeMouseMoves = false;
    bool screenSaverSync = true;
    bool win32KeepForeground = false;
    bool clipboardSharing = false;
    bool hasSwitchCorners = false;
    uint32_t switchCorners = kCornerNone;
    bool hasSwitchCornerSize = false;
    int switchCornerSize = 0;

    static bool parse(std::string_view text, ServerConfig &config, std::string *error);

    bool hasScreen(const std::string &name) const;
    std::string neighbor(const std::string &screen, Direction direction) const;
    const ScreenOptions *screenOptions(const std::string &name) const;
    uint32_t effectiveCorners(const std::string &screen) const;
    int effectiveCornerSize(const std::string &screen) const;
};

// "none", "all", "top-left", "bottom-right", optionally combined with
// whitespace/comma separated +/- modifiers ("top-left +bottom-right").
uint32_t parseCorners(std::string_view value, bool *ok);

// Corner currently occupied by (x,y), using the protocol's size semantics.
uint32_t cornerAt(const ScreenRect &screen, int x, int y, int cornerSize);

struct EdgeSwitch {
    bool switchScreen = false;
    Direction direction = Direction::Left;
    std::string target;
};

// Decide whether the local cursor at (x,y) should move to a linked screen.
// Corners listed in switchCorners are "locked" and never switch.
EdgeSwitch detectEdgeSwitch(const ServerConfig &config, const std::string &screen,
                            const ScreenRect &localRect, int x, int y);

} // namespace mesh
} // namespace share
} // namespace coop
