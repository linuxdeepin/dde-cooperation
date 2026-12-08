// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "server_config.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <sstream>
#include <vector>

namespace coop {
namespace share {
namespace mesh {

namespace {

enum class Section {
    None,
    Screens,
    Links,
    Aliases,
    Options,
};

std::string trim(std::string_view value)
{
    std::size_t begin = 0;
    std::size_t end = value.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(value[begin])))
        ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1])))
        --end;
    return std::string(value.substr(begin, end - begin));
}

std::string lower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

bool parseBool(std::string_view value, bool &result)
{
    const std::string text = lower(trim(value));
    if (text == "true" || text == "yes" || text == "1") {
        result = true;
        return true;
    }
    if (text == "false" || text == "no" || text == "0") {
        result = false;
        return true;
    }
    return false;
}

bool parseInt(std::string_view value, int &result)
{
    const std::string text = trim(value);
    if (text.empty())
        return false;
    errno = 0;
    char *end = nullptr;
    const long parsed = std::strtol(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0' || parsed < INT_MIN || parsed > INT_MAX)
        return false;
    result = static_cast<int>(parsed);
    return true;
}

bool splitAssignment(const std::string &line, std::string &key, std::string &value)
{
    const std::size_t equals = line.find('=');
    if (equals == std::string::npos)
        return false;
    key = trim(std::string_view(line).substr(0, equals));
    value = trim(std::string_view(line).substr(equals + 1));
    return !key.empty();
}

bool parseDirection(std::string_view value, Direction &direction)
{
    const std::string text = lower(trim(value));
    if (text == "left") {
        direction = Direction::Left;
        return true;
    }
    if (text == "right") {
        direction = Direction::Right;
        return true;
    }
    if (text == "up" || text == "top") {
        direction = Direction::Top;
        return true;
    }
    if (text == "down" || text == "bottom") {
        direction = Direction::Bottom;
        return true;
    }
    return false;
}

bool cornerFromName(const std::string &name, uint32_t &mask)
{
    if (name == "none") {
        mask = kCornerNone;
        return true;
    }
    if (name == "all") {
        mask = kCornerAll;
        return true;
    }
    if (name == "top-left") {
        mask = kCornerTopLeft;
        return true;
    }
    if (name == "top-right") {
        mask = kCornerTopRight;
        return true;
    }
    if (name == "bottom-left") {
        mask = kCornerBottomLeft;
        return true;
    }
    if (name == "bottom-right") {
        mask = kCornerBottomRight;
        return true;
    }
    return false;
}

bool applyBoolOption(bool &target, const std::string &value, std::string *error)
{
    bool parsed = false;
    if (!parseBool(value, parsed)) {
        if (error)
            *error = "invalid boolean value: " + value;
        return false;
    }
    target = parsed;
    return true;
}

bool applyCorners(bool &hasCorners, uint32_t &corners, const std::string &value, std::string *error)
{
    bool ok = false;
    const uint32_t parsed = parseCorners(value, &ok);
    if (!ok) {
        if (error)
            *error = "invalid switchCorners value: " + value;
        return false;
    }
    hasCorners = true;
    corners = parsed;
    return true;
}

bool applyCornerSize(bool &hasSize, int &size, const std::string &value, std::string *error)
{
    int parsed = 0;
    if (!parseInt(value, parsed) || parsed < 0) {
        if (error)
            *error = "invalid switchCornerSize value: " + value;
        return false;
    }
    hasSize = true;
    size = parsed;
    return true;
}

bool applyScreenOption(ScreenOptions &options, const std::string &key, const std::string &value,
                       std::string *error)
{
    if (key == "halfDuplexCapsLock")
        return applyBoolOption(options.halfDuplexCapsLock, value, error);
    if (key == "halfDuplexNumLock")
        return applyBoolOption(options.halfDuplexNumLock, value, error);
    if (key == "halfDuplexScrollLock")
        return applyBoolOption(options.halfDuplexScrollLock, value, error);
    if (key == "xtestIsXineramaUnaware")
        return applyBoolOption(options.xtestIsXineramaUnaware, value, error);
    if (key == "preserveFocus")
        return applyBoolOption(options.preserveFocus, value, error);
    if (key == "switchCorners")
        return applyCorners(options.hasSwitchCorners, options.switchCorners, value, error);
    if (key == "switchCornerSize")
        return applyCornerSize(options.hasSwitchCornerSize, options.switchCornerSize, value, error);
    return true; // unknown options are ignored for forward compatibility
}

bool applyGlobalOption(ServerConfig &config, const std::string &key, const std::string &value,
                       std::string *error)
{
    if (key == "relativeMouseMoves")
        return applyBoolOption(config.relativeMouseMoves, value, error);
    if (key == "screenSaverSync")
        return applyBoolOption(config.screenSaverSync, value, error);
    if (key == "win32KeepForeground")
        return applyBoolOption(config.win32KeepForeground, value, error);
    if (key == "clipboardSharing")
        return applyBoolOption(config.clipboardSharing, value, error);
    if (key == "switchCorners")
        return applyCorners(config.hasSwitchCorners, config.switchCorners, value, error);
    if (key == "switchCornerSize")
        return applyCornerSize(config.hasSwitchCornerSize, config.switchCornerSize, value, error);
    return true;
}

bool fail(std::string *error, std::size_t line, const std::string &message)
{
    std::ostringstream stream;
    stream << "line " << line << ": " << message;
    if (error)
        *error = stream.str();
    return false;
}

} // namespace

uint32_t parseCorners(std::string_view value, bool *ok)
{
    uint32_t mask = kCornerNone;
    bool first = true;
    std::string token;
    std::string text = lower(trim(value));
    const bool commaSeparated = text.find(',') != std::string::npos;
    std::replace(text.begin(), text.end(), ',', ' ');

    std::istringstream stream(text);
    while (stream >> token) {
        bool remove = false;
        if (token.front() == '+' || token.front() == '-') {
            remove = token.front() == '-';
            token.erase(token.begin());
        } else if (!first && !commaSeparated) {
            if (ok)
                *ok = false;
            return kCornerNone;
        }
        if (token.empty()) {
            if (ok)
                *ok = false;
            return kCornerNone;
        }

        uint32_t bits = kCornerNone;
        if (!cornerFromName(token, bits)) {
            if (ok)
                *ok = false;
            return kCornerNone;
        }
        if (remove)
            mask &= ~bits;
        else
            mask |= bits;
        first = false;
    }

    if (first) { // empty value
        if (ok)
            *ok = false;
        return kCornerNone;
    }
    if (ok)
        *ok = true;
    return mask;
}

bool ServerConfig::parse(std::string_view text, ServerConfig &config, std::string *error)
{
    ServerConfig parsed;
    Section section = Section::None;
    std::string currentScreen;

    std::istringstream stream { std::string(text) };
    std::string raw;
    std::size_t lineNumber = 0;
    while (std::getline(stream, raw)) {
        ++lineNumber;
        const std::size_t comment = raw.find('#');
        if (comment != std::string::npos)
            raw.erase(comment);
        const std::string line = trim(raw);
        if (line.empty())
            continue;

        if (line == "end") {
            section = Section::None;
            currentScreen.clear();
            continue;
        }

        static const std::string kSectionPrefix = "section:";
        if (lower(line).compare(0, kSectionPrefix.size(), kSectionPrefix) == 0) {
            const std::string name = lower(trim(std::string_view(line).substr(kSectionPrefix.size())));
            currentScreen.clear();
            if (name == "screens") {
                section = Section::Screens;
            } else if (name == "links") {
                section = Section::Links;
            } else if (name == "aliases") {
                section = Section::Aliases;
            } else if (name == "options") {
                section = Section::Options;
            } else {
                return fail(error, lineNumber, "unknown section: " + name);
            }
            continue;
        }

        if (line.back() == ':') {
            if (section != Section::Screens && section != Section::Links)
                return fail(error, lineNumber, "screen name outside of screens/links section");
            currentScreen = trim(std::string_view(line).substr(0, line.size() - 1));
            if (currentScreen.empty())
                return fail(error, lineNumber, "empty screen name");
            if (section == Section::Screens) {
                ScreenDefinition definition;
                definition.name = currentScreen;
                parsed.screens[currentScreen] = definition;
            }
            continue;
        }

        if (section == Section::None)
            return fail(error, lineNumber, "entry outside of a section");

        std::string key;
        std::string value;
        if (!splitAssignment(line, key, value))
            return fail(error, lineNumber, "expected key = value");
        if (value.empty())
            return fail(error, lineNumber, "empty value for " + key);

        if (section == Section::Screens) {
            if (currentScreen.empty())
                return fail(error, lineNumber, "screen option before screen name");
            std::string optionError;
            if (!applyScreenOption(parsed.screens[currentScreen].options, key, value, &optionError))
                return fail(error, lineNumber, optionError);
        } else if (section == Section::Links) {
            Direction direction = Direction::Left;
            if (!parseDirection(key, direction))
                return fail(error, lineNumber, "unknown link direction: " + key);
            parsed.links[currentScreen][direction] = value;
        } else if (section == Section::Options) {
            std::string optionError;
            if (!applyGlobalOption(parsed, key, value, &optionError))
                return fail(error, lineNumber, optionError);
        }
        // aliases are accepted but unused.
    }

    config = std::move(parsed);
    return true;
}

bool ServerConfig::hasScreen(const std::string &name) const
{
    return screens.find(name) != screens.end();
}

std::string ServerConfig::neighbor(const std::string &screen, Direction direction) const
{
    const auto screenIt = links.find(screen);
    if (screenIt == links.end())
        return {};
    const auto linkIt = screenIt->second.find(direction);
    if (linkIt == screenIt->second.end())
        return {};
    return linkIt->second;
}

const ScreenOptions *ServerConfig::screenOptions(const std::string &name) const
{
    const auto it = screens.find(name);
    if (it == screens.end())
        return nullptr;
    return &it->second.options;
}

uint32_t ServerConfig::effectiveCorners(const std::string &screen) const
{
    const ScreenOptions *options = screenOptions(screen);
    if (options && options->hasSwitchCorners)
        return options->switchCorners;
    return switchCorners;
}

int ServerConfig::effectiveCornerSize(const std::string &screen) const
{
    const ScreenOptions *options = screenOptions(screen);
    if (options && options->hasSwitchCornerSize)
        return options->switchCornerSize;
    return switchCornerSize;
}

uint32_t cornerAt(const ScreenRect &screen, int x, int y, int cornerSize)
{
    if (cornerSize <= 0 || screen.width <= 0 || screen.height <= 0)
        return kCornerNone;

    const int xSide = x <= screen.x ? -1 : (x >= screen.x + screen.width - 1 ? 1 : 0);
    const int ySide = y <= screen.y ? -1 : (y >= screen.y + screen.height - 1 ? 1 : 0);

    if (xSide != 0 && y < screen.y + cornerSize)
        return xSide < 0 ? kCornerTopLeft : kCornerTopRight;
    if (xSide != 0 && y >= screen.y + screen.height - cornerSize)
        return xSide < 0 ? kCornerBottomLeft : kCornerBottomRight;

    if (ySide != 0 && x < screen.x + cornerSize)
        return ySide < 0 ? kCornerTopLeft : kCornerBottomLeft;
    if (ySide != 0 && x >= screen.x + screen.width - cornerSize)
        return ySide < 0 ? kCornerTopRight : kCornerBottomRight;

    return kCornerNone;
}

EdgeSwitch detectEdgeSwitch(const ServerConfig &config, const std::string &screen,
                            const ScreenRect &localRect, int x, int y)
{
    EdgeSwitch result;
    if (localRect.width <= 0 || localRect.height <= 0)
        return result;

    const uint32_t locked = config.effectiveCorners(screen);
    const uint32_t corner = cornerAt(localRect, x, y, config.effectiveCornerSize(screen));
    if (corner != kCornerNone && (corner & locked) != 0)
        return result;

    const bool atLeft = x <= localRect.x;
    const bool atRight = x >= localRect.x + localRect.width - 1;
    const bool atTop = y <= localRect.y;
    const bool atBottom = y >= localRect.y + localRect.height - 1;

    if (atLeft || atRight) {
        const Direction direction = atLeft ? Direction::Left : Direction::Right;
        const std::string target = config.neighbor(screen, direction);
        if (!target.empty()) {
            result.switchScreen = true;
            result.direction = direction;
            result.target = target;
            return result;
        }
    }
    if (atTop || atBottom) {
        const Direction direction = atTop ? Direction::Top : Direction::Bottom;
        const std::string target = config.neighbor(screen, direction);
        if (!target.empty()) {
            result.switchScreen = true;
            result.direction = direction;
            result.target = target;
            return result;
        }
    }
    return result;
}

} // namespace mesh
} // namespace share
} // namespace coop
