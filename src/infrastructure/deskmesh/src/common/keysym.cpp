// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "keysym.h"

#include <cctype>
#include <cstdlib>
#include <cstring>

namespace deskmesh::keysym {
namespace {

struct NamedKeysym {
    const char *name;
    uint32_t keysym;
};

const NamedKeysym kNamedKeysyms[] = {
    {"BackSpace", BackSpace},
    {"Tab", Tab},
    {"Linefeed", Linefeed},
    {"Clear", Clear},
    {"Return", Return},
    {"Enter", Return},
    {"Pause", Pause},
    {"Scroll_Lock", Scroll_Lock},
    {"Sys_Req", Sys_Req},
    {"Escape", Escape},
    {"Multi_key", Multi_key},
    {"Home", Home},
    {"Left", Left},
    {"Up", Up},
    {"Right", Right},
    {"Down", Down},
    {"Prior", Prior},
    {"Page_Up", Prior},
    {"Page_Down", Next},
    {"Next", Next},
    {"End", End},
    {"Begin", Begin},
    {"Select", Select},
    {"Print", Print},
    {"Execute", Execute},
    {"Insert", Insert},
    {"Delete", Delete},
    {"Undo", Undo},
    {"Redo", Redo},
    {"Menu", Menu},
    {"Find", Find},
    {"Cancel", Cancel},
    {"Help", Help},
    {"Break", Break},
    {"Mode_switch", Mode_switch},
    {"Num_Lock", Num_Lock},
    {"Space", space},
    {"KP_Space", KP_Space},
    {"KP_Tab", KP_Tab},
    {"KP_Enter", KP_Enter},
    {"KP_F1", KP_F1},
    {"KP_F2", KP_F2},
    {"KP_F3", KP_F3},
    {"KP_F4", KP_F4},
    {"KP_Home", KP_Home},
    {"KP_Left", KP_Left},
    {"KP_Up", KP_Up},
    {"KP_Right", KP_Right},
    {"KP_Down", KP_Down},
    {"KP_Prior", KP_Prior},
    {"KP_Next", KP_Next},
    {"KP_End", KP_End},
    {"KP_Begin", KP_Begin},
    {"KP_Insert", KP_Insert},
    {"KP_Delete", KP_Delete},
    {"KP_Multiply", KP_Multiply},
    {"KP_Add", KP_Add},
    {"KP_Separator", KP_Separator},
    {"KP_Subtract", KP_Subtract},
    {"KP_Decimal", KP_Decimal},
    {"KP_Divide", KP_Divide},
    {"KP_0", KP_0},
    {"KP_1", KP_1},
    {"KP_2", KP_2},
    {"KP_3", KP_3},
    {"KP_4", KP_4},
    {"KP_5", KP_5},
    {"KP_6", KP_6},
    {"KP_7", KP_7},
    {"KP_8", KP_8},
    {"KP_9", KP_9},
    {"Shift_L", Shift_L},
    {"Shift_R", Shift_R},
    {"Control_L", Control_L},
    {"Control_R", Control_R},
    {"Caps_Lock", Caps_Lock},
    {"Shift_Lock", Shift_Lock},
    {"Meta_L", Meta_L},
    {"Meta_R", Meta_R},
    {"Alt_L", Alt_L},
    {"Alt_R", Alt_R},
    {"Super_L", Super_L},
    {"Super_R", Super_R},
    {"Hyper_L", Hyper_L},
    {"Hyper_R", Hyper_R},
    {"ISO_Level3_Shift", ISO_Level3_Shift},
    {"ISO_Left_Tab", ISO_Left_Tab},
    {"XF86MonBrightnessUp", XF86_MonBrightnessUp},
    {"XF86MonBrightnessDown", XF86_MonBrightnessDown},
    {"XF86KbdLightOnOff", XF86_KbdLightOnOff},
    {"XF86KbdBrightnessUp", XF86_KbdBrightnessUp},
    {"XF86KbdBrightnessDown", XF86_KbdBrightnessDown},
    {"XF86AudioLowerVolume", XF86_AudioLowerVolume},
    {"XF86AudioMute", XF86_AudioMute},
    {"XF86AudioRaiseVolume", XF86_AudioRaiseVolume},
    {"XF86AudioPlay", XF86_AudioPlay},
    {"XF86AudioStop", XF86_AudioStop},
    {"XF86AudioPrev", XF86_AudioPrev},
    {"XF86AudioNext", XF86_AudioNext},
    {"XF86AudioPause", XF86_AudioPause},
    {"XF86AudioRecord", XF86_AudioRecord},
    {"XF86AudioMicMute", XF86_AudioMicMute},
    {"XF86HomePage", XF86_HomePage},
    {"XF86Mail", XF86_Mail},
    {"XF86Search", XF86_Search},
    {"XF86Calculator", XF86_Calculator},
    {"XF86Back", XF86_Back},
    {"XF86Forward", XF86_Forward},
    {"XF86Stop", XF86_Stop},
    {"XF86Refresh", XF86_Refresh},
    {"XF86WakeUp", XF86_WakeUp},
    {"XF86Eject", XF86_Eject},
    {"XF86Sleep", XF86_Sleep},
    {"XF86WWW", XF86_WWW},
    {"XF86Launch0", XF86_Launch0},
    {"XF86Launch1", XF86_Launch1},
    {"XF86Launch2", XF86_Launch2},
    {"XF86Launch3", XF86_Launch3},
    {"XF86Launch4", XF86_Launch4},
    {"XF86Launch5", XF86_Launch5},
    {"XF86Launch6", XF86_Launch6},
    {"XF86Launch7", XF86_Launch7},
    {"XF86Launch8", XF86_Launch8},
    {"XF86Launch9", XF86_Launch9},
};

bool equalsNoCase(const char *lhs, const char *rhs)
{
    while (*lhs && *rhs) {
        const unsigned char ca = static_cast<unsigned char>(*lhs++);
        const unsigned char cb = static_cast<unsigned char>(*rhs++);
        if (std::tolower(ca) != std::tolower(cb))
            return false;
    }
    return *lhs == '\0' && *rhs == '\0';
}

} // namespace

bool fromName(const std::string &name, uint32_t *keysym)
{
    if (!keysym)
        return false;
    *keysym = NoSymbol;
    if (name.empty())
        return false;

    // Single printable ASCII characters are their own keysyms.
    if (name.size() == 1) {
        const unsigned char c = static_cast<unsigned char>(name[0]);
        if (c >= 0x20 && c <= 0x7e) {
            *keysym = c;
            return true;
        }
        return false;
    }

    if ((name[0] == '0') && (name[1] == 'x' || name[1] == 'X')) {
        char *end = nullptr;
        const unsigned long value = std::strtoul(name.c_str(), &end, 16);
        if (end && *end == '\0' && value <= 0xffffffffUL) {
            *keysym = static_cast<uint32_t>(value);
            return *keysym != NoSymbol;
        }
        return false;
    }

    // F1..F35.
    if (name.size() >= 2 && (name[0] == 'F' || name[0] == 'f')) {
        char *end = nullptr;
        const long number = std::strtol(name.c_str() + 1, &end, 10);
        if (end && *end == '\0' && number >= 1 && number <= 35) {
            *keysym = F1 + static_cast<uint32_t>(number - 1);
            return true;
        }
    }

    for (const NamedKeysym &entry : kNamedKeysyms) {
        if (equalsNoCase(entry.name, name.c_str())) {
            *keysym = entry.keysym;
            return true;
        }
    }

    return false;
}

const char *name(uint32_t keysym)
{
    if (keysym >= F1 && keysym <= F35) {
        static const char *const kFunctionNames[] = {
            "F1",  "F2",  "F3",  "F4",  "F5",  "F6",  "F7",  "F8",  "F9",
            "F10", "F11", "F12", "F13", "F14", "F15", "F16", "F17", "F18",
            "F19", "F20", "F21", "F22", "F23", "F24", "F25", "F26", "F27",
            "F28", "F29", "F30", "F31", "F32", "F33", "F34", "F35",
        };
        return kFunctionNames[keysym - F1];
    }

    for (const NamedKeysym &entry : kNamedKeysyms) {
        if (entry.keysym == keysym)
            return entry.name;
    }
    return nullptr;
}

} // namespace deskmesh::keysym
