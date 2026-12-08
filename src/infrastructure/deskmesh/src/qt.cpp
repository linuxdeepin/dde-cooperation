// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "deskmesh/qt.h"

#include <QtCore/qnamespace.h>

#include "common/keysym.h"

namespace deskmesh {
namespace {

namespace ks = keysym;

struct KeyMapping {
    int qt;
    uint32_t keysym;
};

// Non-printing keys. Printable ASCII is handled arithmetically below.
const KeyMapping kSpecialKeys[] = {
    {Qt::Key_Escape, ks::Escape},
    {Qt::Key_Tab, ks::Tab},
    {Qt::Key_Backtab, ks::ISO_Left_Tab},
    {Qt::Key_Backspace, ks::BackSpace},
    {Qt::Key_Return, ks::Return},
    {Qt::Key_Enter, ks::KP_Enter},
    {Qt::Key_Insert, ks::Insert},
    {Qt::Key_Delete, ks::Delete},
    {Qt::Key_Pause, ks::Pause},
    {Qt::Key_Print, ks::Print},
    {Qt::Key_SysReq, ks::Sys_Req},
    {Qt::Key_Home, ks::Home},
    {Qt::Key_End, ks::End},
    {Qt::Key_Left, ks::Left},
    {Qt::Key_Up, ks::Up},
    {Qt::Key_Right, ks::Right},
    {Qt::Key_Down, ks::Down},
    {Qt::Key_PageUp, ks::Prior},
    {Qt::Key_PageDown, ks::Next},
    {Qt::Key_Shift, ks::Shift_L},
    {Qt::Key_Control, ks::Control_L},
    {Qt::Key_Meta, ks::Meta_L},
    {Qt::Key_Alt, ks::Alt_L},
    {Qt::Key_AltGr, ks::ISO_Level3_Shift},
    {Qt::Key_CapsLock, ks::Caps_Lock},
    {Qt::Key_NumLock, ks::Num_Lock},
    {Qt::Key_ScrollLock, ks::Scroll_Lock},
    {Qt::Key_Menu, ks::Menu},
    {Qt::Key_Help, ks::Help},
    {Qt::Key_Super_L, ks::Super_L},
    {Qt::Key_Super_R, ks::Super_R},
    {Qt::Key_Hyper_L, ks::Hyper_L},
    {Qt::Key_Hyper_R, ks::Hyper_R},
    {Qt::Key_Multi_key, ks::Multi_key},
    {Qt::Key_Mode_switch, ks::Mode_switch},
    {Qt::Key_VolumeUp, ks::XF86_AudioRaiseVolume},
    {Qt::Key_VolumeDown, ks::XF86_AudioLowerVolume},
    {Qt::Key_VolumeMute, ks::XF86_AudioMute},
    {Qt::Key_MediaPlay, ks::XF86_AudioPlay},
    {Qt::Key_MediaStop, ks::XF86_AudioStop},
    {Qt::Key_MediaNext, ks::XF86_AudioNext},
    {Qt::Key_MediaPrevious, ks::XF86_AudioPrev},
    {Qt::Key_MediaRecord, ks::XF86_AudioRecord},
    {Qt::Key_HomePage, ks::XF86_HomePage},
    {Qt::Key_Search, ks::XF86_Search},
    {Qt::Key_LaunchMail, ks::XF86_Mail},
    {Qt::Key_Calculator, ks::XF86_Calculator},
    {Qt::Key_Sleep, ks::XF86_Sleep},
    {Qt::Key_MicMute, ks::XF86_AudioMicMute},
    {Qt::Key_MonBrightnessUp, ks::XF86_MonBrightnessUp},
    {Qt::Key_MonBrightnessDown, ks::XF86_MonBrightnessDown},
    {Qt::Key_KeyboardBrightnessUp, ks::XF86_KbdBrightnessUp},
    {Qt::Key_KeyboardBrightnessDown, ks::XF86_KbdBrightnessDown},
    {Qt::Key_KeyboardLightOnOff, ks::XF86_KbdLightOnOff},
    {Qt::Key_Back, ks::XF86_Back},
    {Qt::Key_Forward, ks::XF86_Forward},
    {Qt::Key_Stop, ks::XF86_Stop},
    {Qt::Key_Refresh, ks::XF86_Refresh},
    {Qt::Key_Launch0, ks::XF86_Launch0},
    {Qt::Key_Launch1, ks::XF86_Launch1},
    {Qt::Key_Launch2, ks::XF86_Launch2},
    {Qt::Key_Launch3, ks::XF86_Launch3},
    {Qt::Key_Launch4, ks::XF86_Launch4},
    {Qt::Key_Launch5, ks::XF86_Launch5},
    {Qt::Key_Launch6, ks::XF86_Launch6},
    {Qt::Key_Launch7, ks::XF86_Launch7},
    {Qt::Key_Launch8, ks::XF86_Launch8},
    {Qt::Key_Launch9, ks::XF86_Launch9},
};

uint32_t shiftedAsciiKeysym(int qtKey)
{
    switch (qtKey) {
    case '!': return '1';
    case '"': return ks::apostrophe;
    case '#': return '3';
    case '$': return '4';
    case '%': return '5';
    case '&': return '7';
    case '\'': return ks::apostrophe;
    case '(': return '9';
    case ')': return '0';
    case '*': return '8';
    case '+': return ks::equal;
    case ',': return ks::comma;
    case '-': return ks::minus;
    case '.': return ks::period;
    case '/': return ks::slash;
    case ':': return ks::semicolon;
    case ';': return ks::semicolon;
    case '<': return ks::comma;
    case '=': return ks::equal;
    case '>': return ks::period;
    case '?': return ks::slash;
    case '@': return '2';
    case '[': return ks::bracketleft;
    case '\\': return ks::backslash;
    case ']': return ks::bracketright;
    case '^': return '6';
    case '_': return ks::minus;
    case '`': return ks::grave;
    case '{': return ks::bracketleft;
    case '|': return ks::backslash;
    case '}': return ks::bracketright;
    case '~': return ks::grave;
    default: return 0;
    }
}

} // namespace

uint32_t keysymFromQt(int qtKey)
{
    if (qtKey <= 0)
        return 0;

    if (qtKey >= Qt::Key_A && qtKey <= Qt::Key_Z)
        return static_cast<uint32_t>(qtKey - Qt::Key_A + 'a');
    if (qtKey >= Qt::Key_0 && qtKey <= Qt::Key_9)
        return static_cast<uint32_t>(qtKey);
    if (qtKey >= Qt::Key_F1 && qtKey <= Qt::Key_F35)
        return ks::F1 + static_cast<uint32_t>(qtKey - Qt::Key_F1);

    const uint32_t shifted = shiftedAsciiKeysym(qtKey);
    if (shifted != 0)
        return shifted;

    for (const KeyMapping &mapping : kSpecialKeys) {
        if (mapping.qt == qtKey)
            return mapping.keysym;
    }

    // Latin-1 code points are valid keysyms.
    if (qtKey >= 0x20 && qtKey <= 0xff)
        return static_cast<uint32_t>(qtKey);

    // Other printable Unicode characters use the X11 Unicode keysym range.
    if (qtKey > 0xff && qtKey < 0x01000000)
        return 0x01000000u | static_cast<uint32_t>(qtKey);

    return 0;
}

int qtKeyFromKeysym(uint32_t keysym)
{
    if (keysym == 0)
        return Qt::Key_unknown;

    if (keysym >= ks::F1 && keysym <= ks::F35)
        return Qt::Key_F1 + static_cast<int>(keysym - ks::F1);

    for (const KeyMapping &mapping : kSpecialKeys) {
        if (mapping.keysym == keysym)
            return mapping.qt;
    }

    // ASCII keysyms map to Qt keys: letters are reported uppercase, every
    // other printable character keeps its ASCII value.
    if (keysym >= 'a' && keysym <= 'z')
        return Qt::Key_A + static_cast<int>(keysym - 'a');
    if (keysym >= 0x20 && keysym <= 0x7e)
        return static_cast<int>(keysym);
    if (keysym >= 0xa0 && keysym <= 0xff)
        return static_cast<int>(keysym);

    if ((keysym & 0xff000000u) == 0x01000000u) {
        const uint32_t codepoint = keysym & 0x00ffffffu;
        if (codepoint >= 0x20 && codepoint < 0x01000000)
            return static_cast<int>(codepoint);
    }

    return Qt::Key_unknown;
}

uint32_t x11ModifiersFromQt(int qtModifiers)
{
    uint32_t mask = 0;
    if (qtModifiers & Qt::ShiftModifier)
        mask |= ks::ShiftMask;
    if (qtModifiers & Qt::ControlModifier)
        mask |= ks::ControlMask;
    if (qtModifiers & Qt::AltModifier)
        mask |= ks::Mod1Mask;
    if (qtModifiers & Qt::MetaModifier)
        mask |= ks::Mod4Mask;
    return mask;
}

int qtModifiersFromX11(uint32_t x11Modifiers)
{
    int modifiers = 0;
    if (x11Modifiers & ks::ShiftMask)
        modifiers |= Qt::ShiftModifier;
    if (x11Modifiers & ks::ControlMask)
        modifiers |= Qt::ControlModifier;
    if (x11Modifiers & ks::Mod1Mask)
        modifiers |= Qt::AltModifier;
    if (x11Modifiers & ks::Mod4Mask)
        modifiers |= Qt::MetaModifier;
    return modifiers;
}

int x11ButtonFromQt(int qtButton)
{
    switch (qtButton) {
    case Qt::LeftButton: return 1;
    case Qt::MiddleButton: return 2;
    case Qt::RightButton: return 3;
    case Qt::BackButton: return 8;
    case Qt::ForwardButton: return 9;
    default: return 0;
    }
}

int qtButtonFromX11(int x11Button)
{
    switch (x11Button) {
    case 1: return Qt::LeftButton;
    case 2: return Qt::MiddleButton;
    case 3: return Qt::RightButton;
    case 8: return Qt::BackButton;
    case 9: return Qt::ForwardButton;
    default: return Qt::NoButton;
    }
}

} // namespace deskmesh
