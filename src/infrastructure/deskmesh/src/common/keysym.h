// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "deskmesh/export.h"

#include <cstdint>
#include <string>

// X11 keysym values used as the platform-neutral key representation in the
// public ABI. The constants are plain integers on purpose: the core library
// and the non-X11 backends must not depend on <X11/keysym.h>.
namespace deskmesh::keysym {

// X11 modifier masks. They are part of the Hotkey ABI on every platform; the
// Windows and macOS backends translate them to their native modifier bits.
enum ModifierMask : uint32_t {
    ShiftMask = 1u << 0,
    LockMask = 1u << 1,
    ControlMask = 1u << 2,
    Mod1Mask = 1u << 3, // Alt on the usual X11 layouts
    Mod2Mask = 1u << 4, // NumLock on the usual X11 layouts
    Mod3Mask = 1u << 5,
    Mod4Mask = 1u << 6, // Super/Windows/Command
    Mod5Mask = 1u << 7
};

inline constexpr uint32_t NoSymbol = 0;

// ASCII/Latin-1 keysyms are their Unicode code points.
inline constexpr uint32_t space = 0x20;
inline constexpr uint32_t apostrophe = 0x27;
inline constexpr uint32_t comma = 0x2c;
inline constexpr uint32_t minus = 0x2d;
inline constexpr uint32_t period = 0x2e;
inline constexpr uint32_t slash = 0x2f;
inline constexpr uint32_t digit0 = 0x30;
inline constexpr uint32_t digit9 = 0x39;
inline constexpr uint32_t semicolon = 0x3b;
inline constexpr uint32_t equal = 0x3d;
inline constexpr uint32_t bracketleft = 0x5b;
inline constexpr uint32_t backslash = 0x5c;
inline constexpr uint32_t bracketright = 0x5d;
inline constexpr uint32_t grave = 0x60;
inline constexpr uint32_t a = 0x61;
inline constexpr uint32_t z = 0x7a;

// Special keys.
inline constexpr uint32_t BackSpace = 0xff08;
inline constexpr uint32_t Tab = 0xff09;
inline constexpr uint32_t Linefeed = 0xff0a;
inline constexpr uint32_t Clear = 0xff0b;
inline constexpr uint32_t Return = 0xff0d;
inline constexpr uint32_t Pause = 0xff13;
inline constexpr uint32_t Scroll_Lock = 0xff14;
inline constexpr uint32_t Sys_Req = 0xff15;
inline constexpr uint32_t Escape = 0xff1b;
inline constexpr uint32_t Delete = 0xffff;
inline constexpr uint32_t Multi_key = 0xff20;
inline constexpr uint32_t Home = 0xff50;
inline constexpr uint32_t Left = 0xff51;
inline constexpr uint32_t Up = 0xff52;
inline constexpr uint32_t Right = 0xff53;
inline constexpr uint32_t Down = 0xff54;
inline constexpr uint32_t Prior = 0xff55; // Page Up
inline constexpr uint32_t Next = 0xff56;  // Page Down
inline constexpr uint32_t End = 0xff57;
inline constexpr uint32_t Begin = 0xff58;
inline constexpr uint32_t Select = 0xff60;
inline constexpr uint32_t Print = 0xff61;
inline constexpr uint32_t Execute = 0xff62;
inline constexpr uint32_t Insert = 0xff63;
inline constexpr uint32_t Undo = 0xff65;
inline constexpr uint32_t Redo = 0xff66;
inline constexpr uint32_t Menu = 0xff67;
inline constexpr uint32_t Find = 0xff68;
inline constexpr uint32_t Cancel = 0xff69;
inline constexpr uint32_t Help = 0xff6a;
inline constexpr uint32_t Break = 0xff6b;
inline constexpr uint32_t Mode_switch = 0xff7e;
inline constexpr uint32_t Num_Lock = 0xff7f;

// Keypad.
inline constexpr uint32_t KP_Space = 0xff80;
inline constexpr uint32_t KP_Tab = 0xff89;
inline constexpr uint32_t KP_Enter = 0xff8d;
inline constexpr uint32_t KP_F1 = 0xff91;
inline constexpr uint32_t KP_F2 = 0xff92;
inline constexpr uint32_t KP_F3 = 0xff93;
inline constexpr uint32_t KP_F4 = 0xff94;
inline constexpr uint32_t KP_Home = 0xff95;
inline constexpr uint32_t KP_Left = 0xff96;
inline constexpr uint32_t KP_Up = 0xff97;
inline constexpr uint32_t KP_Right = 0xff98;
inline constexpr uint32_t KP_Down = 0xff99;
inline constexpr uint32_t KP_Prior = 0xff9a;
inline constexpr uint32_t KP_Next = 0xff9b;
inline constexpr uint32_t KP_End = 0xff9c;
inline constexpr uint32_t KP_Begin = 0xff9d;
inline constexpr uint32_t KP_Insert = 0xff9e;
inline constexpr uint32_t KP_Delete = 0xff9f;
inline constexpr uint32_t KP_Multiply = 0xffaa;
inline constexpr uint32_t KP_Add = 0xffab;
inline constexpr uint32_t KP_Separator = 0xffac;
inline constexpr uint32_t KP_Subtract = 0xffad;
inline constexpr uint32_t KP_Decimal = 0xffae;
inline constexpr uint32_t KP_Divide = 0xffaf;
inline constexpr uint32_t KP_0 = 0xffb0;
inline constexpr uint32_t KP_1 = 0xffb1;
inline constexpr uint32_t KP_2 = 0xffb2;
inline constexpr uint32_t KP_3 = 0xffb3;
inline constexpr uint32_t KP_4 = 0xffb4;
inline constexpr uint32_t KP_5 = 0xffb5;
inline constexpr uint32_t KP_6 = 0xffb6;
inline constexpr uint32_t KP_7 = 0xffb7;
inline constexpr uint32_t KP_8 = 0xffb8;
inline constexpr uint32_t KP_9 = 0xffb9;

// Function keys: XK_F1..XK_F35 are consecutive.
inline constexpr uint32_t F1 = 0xffbe;
inline constexpr uint32_t F2 = F1 + 1;
inline constexpr uint32_t F3 = F1 + 2;
inline constexpr uint32_t F4 = F1 + 3;
inline constexpr uint32_t F5 = F1 + 4;
inline constexpr uint32_t F6 = F1 + 5;
inline constexpr uint32_t F7 = F1 + 6;
inline constexpr uint32_t F8 = F1 + 7;
inline constexpr uint32_t F9 = F1 + 8;
inline constexpr uint32_t F10 = F1 + 9;
inline constexpr uint32_t F11 = F1 + 10;
inline constexpr uint32_t F12 = F1 + 11;
inline constexpr uint32_t F13 = F1 + 12;
inline constexpr uint32_t F14 = F1 + 13;
inline constexpr uint32_t F15 = F1 + 14;
inline constexpr uint32_t F16 = F1 + 15;
inline constexpr uint32_t F17 = F1 + 16;
inline constexpr uint32_t F18 = F1 + 17;
inline constexpr uint32_t F19 = F1 + 18;
inline constexpr uint32_t F20 = F1 + 19;
inline constexpr uint32_t F21 = F1 + 20;
inline constexpr uint32_t F22 = F1 + 21;
inline constexpr uint32_t F23 = F1 + 22;
inline constexpr uint32_t F24 = F1 + 23;
inline constexpr uint32_t F25 = F1 + 24;
inline constexpr uint32_t F26 = F1 + 25;
inline constexpr uint32_t F27 = F1 + 26;
inline constexpr uint32_t F28 = F1 + 27;
inline constexpr uint32_t F29 = F1 + 28;
inline constexpr uint32_t F30 = F1 + 29;
inline constexpr uint32_t F31 = F1 + 30;
inline constexpr uint32_t F32 = F1 + 31;
inline constexpr uint32_t F33 = F1 + 32;
inline constexpr uint32_t F34 = F1 + 33;
inline constexpr uint32_t F35 = F1 + 34;

inline constexpr uint32_t Shift_L = 0xffe1;
inline constexpr uint32_t Shift_R = 0xffe2;
inline constexpr uint32_t Control_L = 0xffe3;
inline constexpr uint32_t Control_R = 0xffe4;
inline constexpr uint32_t Caps_Lock = 0xffe5;
inline constexpr uint32_t Shift_Lock = 0xffe6;
inline constexpr uint32_t Meta_L = 0xffe7;
inline constexpr uint32_t Meta_R = 0xffe8;
inline constexpr uint32_t Alt_L = 0xffe9;
inline constexpr uint32_t Alt_R = 0xffea;
inline constexpr uint32_t Super_L = 0xffeb;
inline constexpr uint32_t Super_R = 0xffec;
inline constexpr uint32_t Hyper_L = 0xffed;
inline constexpr uint32_t Hyper_R = 0xffee;

inline constexpr uint32_t ISO_Level3_Shift = 0xfe03;
inline constexpr uint32_t ISO_Left_Tab = 0xfe20;

// XFree86 vendor keysyms used by the multimedia/browser keys.
inline constexpr uint32_t XF86_MonBrightnessUp = 0x1008ff02;
inline constexpr uint32_t XF86_MonBrightnessDown = 0x1008ff03;
inline constexpr uint32_t XF86_KbdLightOnOff = 0x1008ff04;
inline constexpr uint32_t XF86_KbdBrightnessUp = 0x1008ff05;
inline constexpr uint32_t XF86_KbdBrightnessDown = 0x1008ff06;
inline constexpr uint32_t XF86_AudioLowerVolume = 0x1008ff11;
inline constexpr uint32_t XF86_AudioMute = 0x1008ff12;
inline constexpr uint32_t XF86_AudioRaiseVolume = 0x1008ff13;
inline constexpr uint32_t XF86_AudioPlay = 0x1008ff14;
inline constexpr uint32_t XF86_AudioStop = 0x1008ff15;
inline constexpr uint32_t XF86_AudioPrev = 0x1008ff16;
inline constexpr uint32_t XF86_AudioNext = 0x1008ff17;
inline constexpr uint32_t XF86_HomePage = 0x1008ff18;
inline constexpr uint32_t XF86_Mail = 0x1008ff19;
inline constexpr uint32_t XF86_Search = 0x1008ff1b;
inline constexpr uint32_t XF86_AudioRecord = 0x1008ff1c;
inline constexpr uint32_t XF86_Calculator = 0x1008ff1d;
inline constexpr uint32_t XF86_Back = 0x1008ff26;
inline constexpr uint32_t XF86_Forward = 0x1008ff27;
inline constexpr uint32_t XF86_Stop = 0x1008ff28;
inline constexpr uint32_t XF86_Refresh = 0x1008ff29;
inline constexpr uint32_t XF86_WakeUp = 0x1008ff2b;
inline constexpr uint32_t XF86_Eject = 0x1008ff2c;
inline constexpr uint32_t XF86_Sleep = 0x1008ff2f;
inline constexpr uint32_t XF86_WWW = 0x1008ff2e;
inline constexpr uint32_t XF86_AudioPause = 0x1008ff31;
inline constexpr uint32_t XF86_Launch0 = 0x1008ff40;
inline constexpr uint32_t XF86_Launch1 = 0x1008ff41;
inline constexpr uint32_t XF86_Launch2 = 0x1008ff42;
inline constexpr uint32_t XF86_Launch3 = 0x1008ff43;
inline constexpr uint32_t XF86_Launch4 = 0x1008ff44;
inline constexpr uint32_t XF86_Launch5 = 0x1008ff45;
inline constexpr uint32_t XF86_Launch6 = 0x1008ff46;
inline constexpr uint32_t XF86_Launch7 = 0x1008ff47;
inline constexpr uint32_t XF86_Launch8 = 0x1008ff48;
inline constexpr uint32_t XF86_Launch9 = 0x1008ff49;
inline constexpr uint32_t XF86_AudioMicMute = 0x1008ffb2;

// Unicode keysyms use the X11 convention 0x01000000 | code point.
inline constexpr bool isUnicodeKeysym(uint32_t keysym) noexcept
{
    return (keysym & 0xff000000u) == 0x01000000u;
}

inline constexpr uint32_t unicodeKeysym(uint32_t codePoint) noexcept
{
    return 0x01000000u | (codePoint & 0x00ffffffu);
}

// Canonical keysym for a Unicode code point, or NoSymbol when the code point
// has no X11 keysym representation.
constexpr uint32_t fromCodePoint(uint32_t codePoint) noexcept
{
    if (codePoint == 0)
        return NoSymbol;
    if (codePoint < 0x20 || codePoint == 0x7f)
        return NoSymbol;
    if (codePoint <= 0xff)
        return codePoint;
    if (codePoint < 0x01000000u)
        return unicodeKeysym(codePoint);
    return NoSymbol;
}

// Unicode code point for a keysym, or 0 when the keysym is not a character.
constexpr uint32_t toCodePoint(uint32_t keysym) noexcept
{
    if ((keysym >= 0x20 && keysym <= 0x7e) || (keysym >= 0xa0 && keysym <= 0xff))
        return keysym;
    if (isUnicodeKeysym(keysym))
        return keysym & 0x00ffffffu;
    return 0;
}

// US-layout shifted keysym for an unshifted ASCII keysym ("a" -> "A",
// "1" -> "!"). Returns 0 when there is no shifted form.
constexpr uint32_t shiftedAscii(uint32_t keysym) noexcept
{
    if (keysym >= 'a' && keysym <= 'z')
        return keysym - 'a' + 'A';
    switch (keysym) {
    case '0': return ')';
    case '1': return '!';
    case '2': return '@';
    case '3': return '#';
    case '4': return '$';
    case '5': return '%';
    case '6': return '^';
    case '7': return '&';
    case '8': return '*';
    case '9': return '(';
    case '`': return '~';
    case '-': return '_';
    case '=': return '+';
    case '[': return '{';
    case ']': return '}';
    case '\\': return '|';
    case ';': return ':';
    case '\'': return '"';
    case ',': return '<';
    case '.': return '>';
    case '/': return '?';
    default: return 0;
    }
}

// Parse an X11 keysym name ("Return", "F5", "0x6b", "a"). Returns false for
// names that are not in the built-in table.
DESKMESH_EXPORT bool fromName(const std::string &name, uint32_t *keysym);

// Canonical name for a keysym, or nullptr when it has no table entry.
DESKMESH_EXPORT const char *name(uint32_t keysym);

} // namespace deskmesh::keysym
