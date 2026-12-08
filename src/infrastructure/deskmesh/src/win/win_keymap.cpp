// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "win_keymap.h"

#include "common/keysym.h"

namespace deskmesh::win {
namespace {

using namespace deskmesh::keysym;

// Stable Win32 virtual-key codes (winuser.h).
enum : uint16_t {
    kVkCancel = 0x03,
    kVkBack = 0x08,
    kVkTab = 0x09,
    kVkClear = 0x0c,
    kVkReturn = 0x0d,
    kVkShift = 0x10,
    kVkControl = 0x11,
    kVkMenu = 0x12,
    kVkPause = 0x13,
    kVkCapital = 0x14,
    kVkEscape = 0x1b,
    kVkSpace = 0x20,
    kVkPrior = 0x21,
    kVkNext = 0x22,
    kVkEnd = 0x23,
    kVkHome = 0x24,
    kVkLeft = 0x25,
    kVkUp = 0x26,
    kVkRight = 0x27,
    kVkDown = 0x28,
    kVkSelect = 0x29,
    kVkPrint = 0x2a,
    kVkExecute = 0x2b,
    kVkSnapshot = 0x2c,
    kVkInsert = 0x2d,
    kVkDelete = 0x2e,
    kVkHelp = 0x2f,
    kVkLWin = 0x5b,
    kVkRWin = 0x5c,
    kVkApps = 0x5d,
    kVkSleep = 0x5f,
    kVkNumpad0 = 0x60,
    kVkNumpad9 = 0x69,
    kVkMultiply = 0x6a,
    kVkAdd = 0x6b,
    kVkSeparator = 0x6c,
    kVkSubtract = 0x6d,
    kVkDecimal = 0x6e,
    kVkDivide = 0x6f,
    kVkF1 = 0x70,
    kVkF24 = 0x87,
    kVkNumlock = 0x90,
    kVkScroll = 0x91,
    kVkLShift = 0xa0,
    kVkRShift = 0xa1,
    kVkLControl = 0xa2,
    kVkRControl = 0xa3,
    kVkLMenu = 0xa4,
    kVkRMenu = 0xa5,
    kVkBrowserBack = 0xa6,
    kVkBrowserForward = 0xa7,
    kVkBrowserRefresh = 0xa8,
    kVkBrowserStop = 0xa9,
    kVkBrowserSearch = 0xaa,
    kVkBrowserFavorites = 0xab,
    kVkBrowserHome = 0xac,
    kVkVolumeMute = 0xad,
    kVkVolumeDown = 0xae,
    kVkVolumeUp = 0xaf,
    kVkMediaNextTrack = 0xb0,
    kVkMediaPrevTrack = 0xb1,
    kVkMediaStop = 0xb2,
    kVkMediaPlayPause = 0xb3,
    kVkLaunchMail = 0xb4,
    kVkLaunchMediaSelect = 0xb5,
    kVkOem1 = 0xba,
    kVkOemPlus = 0xbb,
    kVkOemComma = 0xbc,
    kVkOemMinus = 0xbd,
    kVkOemPeriod = 0xbe,
    kVkOem2 = 0xbf,
    kVkOem3 = 0xc0,
    kVkOem4 = 0xdb,
    kVkOem5 = 0xdc,
    kVkOem6 = 0xdd,
    kVkOem7 = 0xde,
    kVkOem8 = 0xdf,
    kVkOem102 = 0xe2,
};

struct Entry {
    uint32_t keysym;
    uint16_t vk;
    bool extended;
};

// Keysyms whose native key needs an explicit extended flag or whose value is
// not an ASCII code point. ASCII letters/digits/punctuation are handled
// arithmetically below.
const Entry kSpecialMap[] = {
    {BackSpace, kVkBack, false},
    {Tab, kVkTab, false},
    {Linefeed, kVkReturn, false},
    {Clear, kVkClear, false},
    {Return, kVkReturn, false},
    {Pause, kVkPause, false},
    {Break, kVkCancel, true},
    {Scroll_Lock, kVkScroll, false},
    {Sys_Req, kVkSnapshot, true},
    {Escape, kVkEscape, false},
    {Home, kVkHome, true},
    {Left, kVkLeft, true},
    {Up, kVkUp, true},
    {Right, kVkRight, true},
    {Down, kVkDown, true},
    {Prior, kVkPrior, true},
    {Next, kVkNext, true},
    {End, kVkEnd, true},
    {Begin, kVkHome, true},
    {Select, kVkSelect, false},
    {Print, kVkSnapshot, true},
    {Execute, kVkExecute, false},
    {Insert, kVkInsert, true},
    {Delete, kVkDelete, true},
    {Menu, kVkApps, true},
    {Help, kVkHelp, false},
    {Mode_switch, kVkMenu, false},
    {Num_Lock, kVkNumlock, true},

    {KP_Space, kVkSpace, false},
    {KP_Tab, kVkTab, false},
    {KP_Enter, kVkReturn, true},
    {KP_Home, kVkNumpad0 + 7, false},
    {KP_Left, kVkNumpad0 + 4, false},
    {KP_Up, kVkNumpad0 + 8, false},
    {KP_Right, kVkNumpad0 + 6, false},
    {KP_Down, kVkNumpad0 + 2, false},
    {KP_Prior, kVkNumpad0 + 9, false},
    {KP_Next, kVkNumpad0 + 3, false},
    {KP_End, kVkNumpad0 + 1, false},
    {KP_Begin, kVkNumpad0 + 5, false},
    {KP_Insert, kVkNumpad0, false},
    {KP_Delete, kVkDecimal, false},
    {KP_Multiply, kVkMultiply, false},
    {KP_Add, kVkAdd, false},
    {KP_Separator, kVkSeparator, false},
    {KP_Subtract, kVkSubtract, false},
    {KP_Decimal, kVkDecimal, false},
    {KP_Divide, kVkDivide, true},
    {KP_0, kVkNumpad0 + 0, false},
    {KP_1, kVkNumpad0 + 1, false},
    {KP_2, kVkNumpad0 + 2, false},
    {KP_3, kVkNumpad0 + 3, false},
    {KP_4, kVkNumpad0 + 4, false},
    {KP_5, kVkNumpad0 + 5, false},
    {KP_6, kVkNumpad0 + 6, false},
    {KP_7, kVkNumpad0 + 7, false},
    {KP_8, kVkNumpad0 + 8, false},
    {KP_9, kVkNumpad0 + 9, false},

    {Shift_L, kVkLShift, false},
    {Shift_R, kVkRShift, false},
    {Control_L, kVkLControl, false},
    {Control_R, kVkRControl, true},
    {Caps_Lock, kVkCapital, false},
    {Shift_Lock, kVkCapital, false},
    {Meta_L, kVkLWin, true},
    {Meta_R, kVkRWin, true},
    {Alt_L, kVkLMenu, false},
    {Alt_R, kVkRMenu, true},
    {Super_L, kVkLWin, true},
    {Super_R, kVkRWin, true},
    {ISO_Level3_Shift, kVkRMenu, true},

    {XF86_AudioRaiseVolume, kVkVolumeUp, true},
    {XF86_AudioLowerVolume, kVkVolumeDown, true},
    {XF86_AudioMute, kVkVolumeMute, true},
    {XF86_AudioPlay, kVkMediaPlayPause, true},
    {XF86_AudioStop, kVkMediaStop, true},
    {XF86_AudioNext, kVkMediaNextTrack, true},
    {XF86_AudioPrev, kVkMediaPrevTrack, true},
    {XF86_HomePage, kVkBrowserHome, true},
    {XF86_Search, kVkBrowserSearch, true},
    {XF86_Mail, kVkLaunchMail, true},
    {XF86_Back, kVkBrowserBack, true},
    {XF86_Forward, kVkBrowserForward, true},
    {XF86_Stop, kVkBrowserStop, true},
    {XF86_Refresh, kVkBrowserRefresh, true},
    {XF86_Sleep, kVkSleep, false},
};

// F1..F24 map arithmetically.
// US-layout punctuation: both the unshifted and shifted keysym resolve to the
// same physical key (the caller sends Shift separately).
struct AsciiKey {
    uint32_t keysym;
    uint16_t vk;
    bool extended;
};

const AsciiKey kAsciiMap[] = {
    {' ', kVkSpace, false},
    {'!', '1', false},
    {'"', kVkOem7, false},
    {'#', '3', false},
    {'$', '4', false},
    {'%', '5', false},
    {'&', '7', false},
    {'\'', kVkOem7, false},
    {'(', '9', false},
    {')', '0', false},
    {'*', '8', false},
    {'+', kVkOemPlus, false},
    {',', kVkOemComma, false},
    {'-', kVkOemMinus, false},
    {'.', kVkOemPeriod, false},
    {'/', kVkOem2, false},
    {':', kVkOem1, false},
    {';', kVkOem1, false},
    {'<', kVkOemComma, false},
    {'=', kVkOemPlus, false},
    {'>', kVkOemPeriod, false},
    {'?', kVkOem2, false},
    {'@', '2', false},
    {'[', kVkOem4, false},
    {'\\', kVkOem5, false},
    {']', kVkOem6, false},
    {'^', '6', false},
    {'_', kVkOemMinus, false},
    {'`', kVkOem3, false},
    {'{', kVkOem4, false},
    {'|', kVkOem5, false},
    {'}', kVkOem6, false},
    {'~', kVkOem3, false},
};

uint16_t vkForAscii(uint32_t keysym)
{
    if (keysym >= 'a' && keysym <= 'z')
        return static_cast<uint16_t>(keysym - 'a' + 'A');
    if (keysym >= 'A' && keysym <= 'Z')
        return static_cast<uint16_t>(keysym);
    if (keysym >= '0' && keysym <= '9')
        return static_cast<uint16_t>(keysym);
    for (const AsciiKey &entry : kAsciiMap) {
        if (entry.keysym == keysym)
            return entry.vk;
    }
    return 0;
}

} // namespace

bool keysymToVk(uint32_t keysym, VkMapping *mapping)
{
    if (!mapping)
        return false;
    mapping->vk = 0;
    mapping->extended = false;

    const uint16_t asciiVk = vkForAscii(keysym);
    if (asciiVk != 0) {
        mapping->vk = asciiVk;
        return true;
    }

    if (keysym >= F1 && keysym <= F24) {
        mapping->vk = static_cast<uint16_t>(kVkF1 + (keysym - F1));
        return true;
    }

    for (const Entry &entry : kSpecialMap) {
        if (entry.keysym == keysym) {
            mapping->vk = entry.vk;
            mapping->extended = entry.extended;
            return true;
        }
    }

    return false;
}

uint32_t vkToKeysym(uint16_t vk, bool extended)
{
    if (vk >= 'A' && vk <= 'Z')
        return static_cast<uint32_t>(vk - 'A' + 'a');
    if (vk >= '0' && vk <= '9')
        return vk;
    if (vk >= kVkNumpad0 && vk <= kVkNumpad9)
        return KP_0 + (vk - kVkNumpad0);
    if (vk >= kVkF1 && vk <= kVkF24)
        return F1 + (vk - kVkF1);

    switch (vk) {
    case kVkBack: return BackSpace;
    case kVkTab: return Tab;
    case kVkClear: return Clear;
    case kVkReturn: return extended ? KP_Enter : Return;
    case kVkPause: return Pause;
    case kVkCapital: return Caps_Lock;
    case kVkEscape: return Escape;
    case kVkSpace: return space;
    case kVkPrior: return Prior;
    case kVkNext: return Next;
    case kVkEnd: return End;
    case kVkHome: return Home;
    case kVkLeft: return Left;
    case kVkUp: return Up;
    case kVkRight: return Right;
    case kVkDown: return Down;
    case kVkSelect: return Select;
    case kVkPrint: return Print;
    case kVkExecute: return Execute;
    case kVkSnapshot: return Print;
    case kVkInsert: return Insert;
    case kVkDelete: return Delete;
    case kVkHelp: return Help;
    case kVkLWin: return Super_L;
    case kVkRWin: return Super_R;
    case kVkApps: return Menu;
    case kVkSleep: return XF86_Sleep;
    case kVkMultiply: return KP_Multiply;
    case kVkAdd: return KP_Add;
    case kVkSeparator: return KP_Separator;
    case kVkSubtract: return KP_Subtract;
    case kVkDecimal: return KP_Decimal;
    case kVkDivide: return KP_Divide;
    case kVkNumlock: return Num_Lock;
    case kVkScroll: return Scroll_Lock;
    case kVkLShift:
    case kVkShift: return Shift_L;
    case kVkRShift: return Shift_R;
    case kVkLControl:
    case kVkControl: return Control_L;
    case kVkRControl: return Control_R;
    case kVkLMenu:
    case kVkMenu: return Alt_L;
    case kVkRMenu: return Alt_R;
    case kVkBrowserBack: return XF86_Back;
    case kVkBrowserForward: return XF86_Forward;
    case kVkBrowserRefresh: return XF86_Refresh;
    case kVkBrowserStop: return XF86_Stop;
    case kVkBrowserSearch: return XF86_Search;
    case kVkBrowserHome: return XF86_HomePage;
    case kVkVolumeMute: return XF86_AudioMute;
    case kVkVolumeDown: return XF86_AudioLowerVolume;
    case kVkVolumeUp: return XF86_AudioRaiseVolume;
    case kVkMediaNextTrack: return XF86_AudioNext;
    case kVkMediaPrevTrack: return XF86_AudioPrev;
    case kVkMediaStop: return XF86_AudioStop;
    case kVkMediaPlayPause: return XF86_AudioPlay;
    case kVkLaunchMail: return XF86_Mail;
    case kVkOem1: return semicolon;
    case kVkOemPlus: return equal;
    case kVkOemComma: return comma;
    case kVkOemMinus: return minus;
    case kVkOemPeriod: return period;
    case kVkOem2: return slash;
    case kVkOem3: return grave;
    case kVkOem4: return bracketleft;
    case kVkOem5: return backslash;
    case kVkOem6: return bracketright;
    case kVkOem7: return apostrophe;
    case kVkOem8:
    case kVkOem102: return backslash;
    case kVkCancel: return Break;
    default: return 0;
    }
}

uint32_t shiftedKeysym(uint32_t keysym)
{
    return keysym::shiftedAscii(keysym);
}

bool hotkeyModifiers(uint32_t x11Modifiers, uint32_t *winModifiers)
{
    if (!winModifiers)
        return false;

    uint32_t result = 0;
    if (x11Modifiers & ShiftMask)
        result |= ModShift;
    if (x11Modifiers & ControlMask)
        result |= ModControl;
    if (x11Modifiers & Mod1Mask)
        result |= ModAlt;
    if (x11Modifiers & Mod4Mask)
        result |= ModWin;

    // CapsLock/NumLock (LockMask/Mod2Mask) are ignored so the hotkey fires
    // regardless of their state. Any other modifier has no Windows mapping.
    constexpr uint32_t kHandled = ShiftMask | ControlMask | Mod1Mask | Mod4Mask
        | LockMask | Mod2Mask;
    if ((x11Modifiers & ~kHandled) != 0)
        return false;

    *winModifiers = result;
    return true;
}

uint32_t modifierBitForKeysym(uint32_t keysym)
{
    switch (keysym) {
    case Shift_L:
    case Shift_R:
        return ModifierShift;
    case Control_L:
    case Control_R:
        return ModifierControl;
    case Alt_L:
        return ModifierAlt;
    case Alt_R:
    case ISO_Level3_Shift:
        return ModifierAltGr;
    case Meta_L:
    case Meta_R:
    case Super_L:
    case Super_R:
        return ModifierSuper;
    default:
        return 0;
    }
}

uint32_t modifierKeysym(uint32_t modifierFlag)
{
    switch (modifierFlag) {
    case ModifierShift: return Shift_L;
    case ModifierControl: return Control_L;
    case ModifierAlt: return Alt_L;
    case ModifierSuper: return Super_L;
    case ModifierAltGr: return ISO_Level3_Shift;
    default: return 0;
    }
}

} // namespace deskmesh::win
