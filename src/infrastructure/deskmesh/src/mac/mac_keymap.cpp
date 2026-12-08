// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "mac_keymap.h"

#include "common/keysym.h"

namespace deskmesh::mac {
namespace {

using namespace deskmesh::keysym;

// ANSI virtual keycodes (HIToolbox/Events.h).
enum : uint16_t {
    kKeyA = 0x00,
    kKeyS = 0x01,
    kKeyD = 0x02,
    kKeyF = 0x03,
    kKeyH = 0x04,
    kKeyG = 0x05,
    kKeyZ = 0x06,
    kKeyX = 0x07,
    kKeyC = 0x08,
    kKeyV = 0x09,
    kIsoSection = 0x0a,
    kKeyB = 0x0b,
    kKeyQ = 0x0c,
    kKeyW = 0x0d,
    kKeyE = 0x0e,
    kKeyR = 0x0f,
    kKeyY = 0x10,
    kKeyT = 0x11,
    kKey1 = 0x12,
    kKey2 = 0x13,
    kKey3 = 0x14,
    kKey4 = 0x15,
    kKey6 = 0x16,
    kKey5 = 0x17,
    kKeyEqual = 0x18,
    kKey9 = 0x19,
    kKey7 = 0x1a,
    kKeyMinus = 0x1b,
    kKey8 = 0x1c,
    kKey0 = 0x1d,
    kKeyRightBracket = 0x1e,
    kKeyO = 0x1f,
    kKeyU = 0x20,
    kKeyLeftBracket = 0x21,
    kKeyI = 0x22,
    kKeyP = 0x23,
    kReturn = 0x24,
    kKeyL = 0x25,
    kKeyJ = 0x26,
    kKeyQuote = 0x27,
    kKeyK = 0x28,
    kKeySemicolon = 0x29,
    kKeyBackslash = 0x2a,
    kKeyComma = 0x2b,
    kKeySlash = 0x2c,
    kKeyN = 0x2d,
    kKeyM = 0x2e,
    kKeyPeriod = 0x2f,
    kTab = 0x30,
    kSpace = 0x31,
    kKeyGrave = 0x32,
    kDelete = 0x33,
    kEscape = 0x35,
    kRightCommand = 0x36,
    kCommand = 0x37,
    kShift = 0x38,
    kCapsLock = 0x39,
    kOption = 0x3a,
    kControl = 0x3b,
    kRightShift = 0x3c,
    kRightOption = 0x3d,
    kRightControl = 0x3e,
    kFunction = 0x3f,
    kF17 = 0x40,
    kKeypadDecimal = 0x41,
    kKeypadMultiply = 0x43,
    kKeypadPlus = 0x45,
    kKeypadClear = 0x47,
    kVolumeUp = 0x48,
    kVolumeDown = 0x49,
    kVolumeMute = 0x4a,
    kKeypadDivide = 0x4b,
    kKeypadEnter = 0x4c,
    kKeypadMinus = 0x4e,
    kF18 = 0x4f,
    kF19 = 0x50,
    kKeypadEquals = 0x51,
    kKeypad0 = 0x52,
    kKeypad1 = 0x53,
    kKeypad2 = 0x54,
    kKeypad3 = 0x55,
    kKeypad4 = 0x56,
    kKeypad5 = 0x57,
    kKeypad6 = 0x58,
    kKeypad7 = 0x59,
    kF20 = 0x5a,
    kKeypad8 = 0x5b,
    kKeypad9 = 0x5c,
    kF5 = 0x60,
    kF6 = 0x61,
    kF7 = 0x62,
    kF3 = 0x63,
    kF8 = 0x64,
    kF9 = 0x65,
    kF11 = 0x67,
    kF13 = 0x69,
    kF16 = 0x6a,
    kF14 = 0x6b,
    kF10 = 0x6d,
    kF12 = 0x6f,
    kF15 = 0x71,
    kHelp = 0x72,
    kHome = 0x73,
    kPageUp = 0x74,
    kForwardDelete = 0x75,
    kF4 = 0x76,
    kEnd = 0x77,
    kF2 = 0x78,
    kPageDown = 0x79,
    kF1 = 0x7a,
    kLeftArrow = 0x7b,
    kRightArrow = 0x7c,
    kDownArrow = 0x7d,
    kUpArrow = 0x7e
};

constexpr uint16_t kLetterKeycodes[26] = {
    kKeyA, kKeyB, kKeyC, kKeyD, kKeyE, kKeyF, kKeyG, kKeyH, kKeyI, kKeyJ,
    kKeyK, kKeyL, kKeyM, kKeyN, kKeyO, kKeyP, kKeyQ, kKeyR, kKeyS, kKeyT,
    kKeyU, kKeyV, kKeyW, kKeyX, kKeyY, kKeyZ,
};

constexpr uint16_t kDigitKeycodes[10] = {
    kKey0, kKey1, kKey2, kKey3, kKey4, kKey5, kKey6, kKey7, kKey8, kKey9,
};

constexpr uint16_t kFunctionKeycodes[20] = {
    kF1, kF2, kF3, kF4, kF5, kF6, kF7, kF8, kF9, kF10,
    kF11, kF12, kF13, kF14, kF15, kF16, kF17, kF18, kF19, kF20,
};

constexpr uint16_t kKeypadDigitKeycodes[10] = {
    kKeypad0, kKeypad1, kKeypad2, kKeypad3, kKeypad4,
    kKeypad5, kKeypad6, kKeypad7, kKeypad8, kKeypad9,
};

struct Entry {
    uint32_t keysym;
    uint16_t keycode;
};

const Entry kSpecialMap[] = {
    {BackSpace, kDelete},
    {Tab, kTab},
    {Linefeed, kReturn},
    {Clear, kKeypadClear},
    {Return, kReturn},
    {Escape, kEscape},
    {Home, kHome},
    {Left, kLeftArrow},
    {Up, kUpArrow},
    {Right, kRightArrow},
    {Down, kDownArrow},
    {Prior, kPageUp},
    {Next, kPageDown},
    {End, kEnd},
    {Begin, kHome},
    {Insert, kHelp},
    {Delete, kForwardDelete},
    {Help, kHelp},
    {space, kSpace},
    {Caps_Lock, kCapsLock},
    {Shift_L, kShift},
    {Shift_R, kRightShift},
    {Control_L, kControl},
    {Control_R, kRightControl},
    {Alt_L, kOption},
    {Alt_R, kRightOption},
    {Meta_L, kCommand},
    {Meta_R, kRightCommand},
    {Super_L, kCommand},
    {Super_R, kRightCommand},
    {ISO_Level3_Shift, kRightOption},
    {ISO_Left_Tab, kTab},
    {KP_Space, kSpace},
    {KP_Tab, kTab},
    {KP_Enter, kKeypadEnter},
    {KP_Home, kHome},
    {KP_Left, kLeftArrow},
    {KP_Up, kUpArrow},
    {KP_Right, kRightArrow},
    {KP_Down, kDownArrow},
    {KP_Prior, kPageUp},
    {KP_Next, kPageDown},
    {KP_End, kEnd},
    {KP_Insert, kHelp},
    {KP_Delete, kForwardDelete},
    {KP_Multiply, kKeypadMultiply},
    {KP_Add, kKeypadPlus},
    {KP_Separator, kKeypadDecimal},
    {KP_Subtract, kKeypadMinus},
    {KP_Decimal, kKeypadDecimal},
    {KP_Divide, kKeypadDivide},
    {KP_0, kKeypad0},
    {KP_1, kKeypad1},
    {KP_2, kKeypad2},
    {KP_3, kKeypad3},
    {KP_4, kKeypad4},
    {KP_5, kKeypad5},
    {KP_6, kKeypad6},
    {KP_7, kKeypad7},
    {KP_8, kKeypad8},
    {KP_9, kKeypad9},
    {XF86_AudioRaiseVolume, kVolumeUp},
    {XF86_AudioLowerVolume, kVolumeDown},
    {XF86_AudioMute, kVolumeMute},
};

const Entry kAsciiMap[] = {
    {' ', kSpace},
    {'!', kKey1},
    {'"', kKeyQuote},
    {'#', kKey3},
    {'$', kKey4},
    {'%', kKey5},
    {'&', kKey7},
    {'\'', kKeyQuote},
    {'(', kKey9},
    {')', kKey0},
    {'*', kKey8},
    {'+', kKeyEqual},
    {',', kKeyComma},
    {'-', kKeyMinus},
    {'.', kKeyPeriod},
    {'/', kKeySlash},
    {':', kKeySemicolon},
    {';', kKeySemicolon},
    {'<', kKeyComma},
    {'=', kKeyEqual},
    {'>', kKeyPeriod},
    {'?', kKeySlash},
    {'@', kKey2},
    {'[', kKeyLeftBracket},
    {'\\', kKeyBackslash},
    {']', kKeyRightBracket},
    {'^', kKey6},
    {'_', kKeyMinus},
    {'`', kKeyGrave},
    {'{', kKeyLeftBracket},
    {'|', kKeyBackslash},
    {'}', kKeyRightBracket},
    {'~', kKeyGrave},
};

} // namespace

bool keysymToKeycode(uint32_t keysym, uint16_t *keycode)
{
    if (!keycode)
        return false;

    if (keysym >= 'a' && keysym <= 'z') {
        *keycode = kLetterKeycodes[keysym - 'a'];
        return true;
    }
    if (keysym >= 'A' && keysym <= 'Z') {
        *keycode = kLetterKeycodes[keysym - 'A'];
        return true;
    }
    if (keysym >= '0' && keysym <= '9') {
        *keycode = kDigitKeycodes[keysym - '0'];
        return true;
    }
    if (keysym >= F1 && keysym <= F20) {
        *keycode = kFunctionKeycodes[keysym - F1];
        return true;
    }
    for (const Entry &entry : kAsciiMap) {
        if (entry.keysym == keysym) {
            *keycode = entry.keycode;
            return true;
        }
    }
    for (const Entry &entry : kSpecialMap) {
        if (entry.keysym == keysym) {
            *keycode = entry.keycode;
            return true;
        }
    }
    return false;
}

uint32_t keycodeToKeysym(uint16_t keycode)
{
    for (int index = 0; index < 26; ++index) {
        if (kLetterKeycodes[index] == keycode)
            return static_cast<uint32_t>('a' + index);
    }
    for (int index = 0; index < 10; ++index) {
        if (kDigitKeycodes[index] == keycode)
            return static_cast<uint32_t>('0' + index);
        if (kKeypadDigitKeycodes[index] == keycode)
            return KP_0 + static_cast<uint32_t>(index);
    }
    for (int index = 0; index < 20; ++index) {
        if (kFunctionKeycodes[index] == keycode)
            return F1 + static_cast<uint32_t>(index);
    }

    switch (keycode) {
    case kDelete: return BackSpace;
    case kTab: return Tab;
    case kReturn: return Return;
    case kEscape: return Escape;
    case kHome: return Home;
    case kLeftArrow: return Left;
    case kUpArrow: return Up;
    case kRightArrow: return Right;
    case kDownArrow: return Down;
    case kPageUp: return Prior;
    case kPageDown: return Next;
    case kEnd: return End;
    case kForwardDelete: return Delete;
    case kHelp: return Help;
    case kSpace: return space;
    case kCapsLock: return Caps_Lock;
    case kShift: return Shift_L;
    case kRightShift: return Shift_R;
    case kControl: return Control_L;
    case kRightControl: return Control_R;
    case kOption: return Alt_L;
    case kRightOption: return Alt_R;
    case kCommand: return Super_L;
    case kRightCommand: return Super_R;
    case kKeypadClear: return Clear;
    case kKeypadEnter: return KP_Enter;
    case kKeypadMultiply: return KP_Multiply;
    case kKeypadPlus: return KP_Add;
    case kKeypadMinus: return KP_Subtract;
    case kKeypadDecimal: return KP_Decimal;
    case kKeypadDivide: return KP_Divide;
    case kKeypadEquals: return equal;
    case kVolumeUp: return XF86_AudioRaiseVolume;
    case kVolumeDown: return XF86_AudioLowerVolume;
    case kVolumeMute: return XF86_AudioMute;
    case kKeySemicolon: return semicolon;
    case kKeyEqual: return equal;
    case kKeyComma: return comma;
    case kKeyMinus: return minus;
    case kKeyPeriod: return period;
    case kKeySlash: return slash;
    case kKeyGrave: return grave;
    case kKeyLeftBracket: return bracketleft;
    case kKeyBackslash: return backslash;
    case kKeyRightBracket: return bracketright;
    case kKeyQuote: return apostrophe;
    case kIsoSection:
    case kFunction:
        return 0;
    default:
        return 0;
    }
}

uint32_t shiftedKeysym(uint32_t keysym)
{
    return deskmesh::keysym::shiftedAscii(keysym);
}

Modifier modifierForKeysym(uint32_t keysym)
{
    switch (keysym) {
    case Shift_L:
    case Shift_R:
        return Modifier::Shift;
    case Control_L:
    case Control_R:
        return Modifier::Control;
    case Alt_L:
    case Alt_R:
    case ISO_Level3_Shift:
        return Modifier::Option;
    case Meta_L:
    case Meta_R:
    case Super_L:
    case Super_R:
        return Modifier::Command;
    case Caps_Lock:
        return Modifier::CapsLock;
    default:
        return Modifier::None;
    }
}

bool hotkeyModifiers(uint32_t x11Modifiers, uint32_t *carbonModifiers)
{
    if (!carbonModifiers)
        return false;

    uint32_t result = 0;
    if (x11Modifiers & ShiftMask)
        result |= CarbonShiftKey;
    if (x11Modifiers & ControlMask)
        result |= CarbonControlKey;
    if (x11Modifiers & Mod1Mask)
        result |= CarbonOptionKey;
    if (x11Modifiers & Mod4Mask)
        result |= CarbonCmdKey;

    constexpr uint32_t kHandled = ShiftMask | ControlMask | Mod1Mask | Mod4Mask
        | LockMask | Mod2Mask;
    if ((x11Modifiers & ~kHandled) != 0)
        return false;

    *carbonModifiers = result;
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

} // namespace deskmesh::mac
