// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "waylandinjector.h"

#include "deskmesh/log.h"

#include <wayland-client.h>

#include <virtual-keyboard-client-protocol.h>
#include <virtual-pointer-client-protocol.h>

#include <linux/input-event-codes.h>
#include <linux/memfd.h>
#include <sys/eventfd.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <fcntl.h>
#include <poll.h>

namespace deskmesh {
namespace wayland {

namespace {

uint32_t monotonicMs()
{
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint32_t>((static_cast<uint64_t>(ts.tv_sec) * 1000
                                  + static_cast<uint64_t>(ts.tv_nsec) / 1000000)
                                 & 0xFFFFFFFFULL);
}

int createAnonymousFile(size_t size)
{
    int fd = static_cast<int>(syscall(SYS_memfd_create, "dde-cooperation-keymap",
                                      MFD_CLOEXEC));
    if (fd < 0)
        return -1;
    if (ftruncate(fd, static_cast<off_t>(size)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

bool writeAll(int fd, const void *data, size_t size)
{
    const char *bytes = static_cast<const char *>(data);
    size_t written = 0;
    while (written < size) {
        const ssize_t n = write(fd, bytes + written, size - written);
        if (n <= 0) {
            if (n < 0 && errno == EINTR)
                continue;
            return false;
        }
        written += static_cast<size_t>(n);
    }
    return true;
}

xkb_keysym_t keysymForModifierBit(uint32_t bit)
{
    switch (bit) {
    case ModifierShift: return XKB_KEY_Shift_L;
    case ModifierControl: return XKB_KEY_Control_L;
    case ModifierAlt: return XKB_KEY_Alt_L;
    case ModifierMeta: return XKB_KEY_Meta_L;
    case ModifierSuper: return XKB_KEY_Super_L;
    case ModifierAltGr: return XKB_KEY_ISO_Level3_Shift;
    default: return XKB_KEY_NoSymbol;
    }
}

uint32_t x11ButtonToEvdev(int button)
{
    switch (button) {
    case 1: return BTN_LEFT;
    case 2: return BTN_MIDDLE;
    case 3: return BTN_RIGHT;
    case 8: return BTN_SIDE;
    case 9: return BTN_EXTRA;
    default: return 0;
    }
}

// Pick a keycode that carries no symbols in the base layout. Its keymap entry
// is replaced temporarily when a Unicode keysym without a physical key must
// be typed.
uint32_t findSpareKeycode(xkb_keymap *keymap, std::string *name)
{
    if (!keymap)
        return 0;

    for (xkb_keycode_t keycode = 8; keycode <= 255; ++keycode) {
        const int levels = xkb_keymap_num_levels_for_key(keymap, keycode, 0);
        bool hasSymbol = false;
        for (int level = 0; level < levels; ++level) {
            const xkb_keysym_t *syms = nullptr;
            if (xkb_keymap_key_get_syms_by_level(keymap, keycode, 0, level, &syms) > 0) {
                hasSymbol = true;
                break;
            }
        }
        if (hasSymbol)
            continue;
        const char *keyName = xkb_keymap_key_get_name(keymap, keycode);
        if (!keyName || !*keyName)
            continue;
        *name = keyName;
        return keycode;
    }
    return 0;
}

} // namespace

WaylandInjector::WaylandInjector() = default;

WaylandInjector::~WaylandInjector()
{
    stopThread();
    if (m_xkbState)
        xkb_state_unref(m_xkbState);
    if (m_xkbKeymap)
        xkb_keymap_unref(m_xkbKeymap);
    if (m_xkbContext)
        xkb_context_unref(m_xkbContext);
}

Status WaylandInjector::init(std::string *error)
{
    if (m_running)
        return Status();

    std::string reason;
    if (!m_connection.connect(&reason)) {
        if (error)
            *error = reason;
        return Status(StatusCode::Disconnected, reason);
    }

    if (!m_connection.virtualKeyboardManager() || !m_connection.virtualPointerManager()) {
        if (error)
            *error = "virtual keyboard/pointer protocol is missing";
        m_connection.disconnect();
        return Status(StatusCode::NotSupported,
                      "virtual keyboard/pointer protocol is missing");
    }
    if (!m_connection.seat()) {
        if (error)
            *error = "wl_seat is missing";
        m_connection.disconnect();
        return Status(StatusCode::NotSupported, "wl_seat is missing");
    }

    m_keyboard = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(
            m_connection.virtualKeyboardManager(), m_connection.seat());
    if (!m_keyboard) {
        if (error)
            *error = "cannot create the virtual keyboard";
        m_connection.disconnect();
        return Status(StatusCode::Internal, "cannot create the virtual keyboard");
    }

    m_xkbContext = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    const char *layout = std::getenv("XKB_DEFAULT_LAYOUT");
    const xkb_rule_names names = {
        std::getenv("XKB_DEFAULT_RULES") ? std::getenv("XKB_DEFAULT_RULES") : "evdev",
        std::getenv("XKB_DEFAULT_MODEL") ? std::getenv("XKB_DEFAULT_MODEL") : "pc105",
        layout && *layout ? layout : "us",
        std::getenv("XKB_DEFAULT_VARIANT"),
        std::getenv("XKB_DEFAULT_OPTIONS"),
    };
    if (!m_xkbContext) {
        if (error)
            *error = "cannot create the XKB context";
        return Status(StatusCode::Internal, "cannot create the XKB context");
    }
    m_xkbKeymap = xkb_keymap_new_from_names(m_xkbContext, &names,
                                            XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!m_xkbKeymap) {
        if (error)
            *error = "cannot compile the XKB keymap";
        return Status(StatusCode::Internal, "cannot compile the XKB keymap");
    }
    m_xkbState = xkb_state_new(m_xkbKeymap);
    if (!m_xkbState) {
        if (error)
            *error = "cannot create the XKB state";
        return Status(StatusCode::Internal, "cannot create the XKB state");
    }

    char *keymapString = xkb_keymap_get_as_string(m_xkbKeymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    if (!keymapString) {
        if (error)
            *error = "cannot serialize the XKB keymap";
        return Status(StatusCode::Internal, "cannot serialize the XKB keymap");
    }
    m_keymapText = keymapString;
    free(keymapString);
    m_spareKeycode = findSpareKeycode(m_xkbKeymap, &m_spareKeyName);
    if (m_spareKeycode == 0) {
        logMessage(LogLevel::Warning,
                   "no spare keycode is available; Unicode-only keysyms are disabled");
    }
    if (!uploadKeymap(m_xkbKeymap)) {
        if (error)
            *error = "cannot upload the virtual keyboard keymap";
        return Status(StatusCode::Internal, "cannot upload the virtual keyboard keymap");
    }

    if (wl_proxy_get_version(reinterpret_cast<wl_proxy *>(
                m_connection.virtualPointerManager()))
                >= 2
        && m_connection.output()) {
        m_pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer_with_output(
                m_connection.virtualPointerManager(), m_connection.seat(),
                m_connection.output());
    } else {
        m_pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(
                m_connection.virtualPointerManager(), m_connection.seat());
    }
    if (!m_pointer) {
        if (error)
            *error = "cannot create the virtual pointer";
        return Status(StatusCode::Internal, "cannot create the virtual pointer");
    }

    if (wl_display_roundtrip(m_connection.display()) < 0) {
        if (error)
            *error = "virtual keyboard/pointer setup failed";
        return Status(StatusCode::Disconnected, "virtual keyboard/pointer setup failed");
    }

    m_eventFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (m_eventFd < 0) {
        if (error)
            *error = "eventfd is unavailable";
        return Status(StatusCode::Internal, "eventfd is unavailable");
    }

    m_running = true;
    m_stop = false;
    m_thread = std::thread([this] { run(); });
    return Status();
}

void WaylandInjector::stopThread()
{
    if (!m_thread.joinable())
        return;

    m_stop = true;
    if (m_eventFd >= 0) {
        const uint64_t one = 1;
        const ssize_t ignored = write(m_eventFd, &one, sizeof(one));
        (void)ignored;
    }
    m_thread.join();

    if (m_pointer)
        zwlr_virtual_pointer_v1_destroy(m_pointer);
    m_pointer = nullptr;
    if (m_keyboard)
        zwp_virtual_keyboard_v1_destroy(m_keyboard);
    m_keyboard = nullptr;

    if (m_eventFd >= 0) {
        close(m_eventFd);
        m_eventFd = -1;
    }
    m_running = false;
    m_connection.disconnect();
}

bool WaylandInjector::uploadKeymap(xkb_keymap *keymap)
{
    if (!m_keyboard || !keymap)
        return false;

    char *text = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    if (!text)
        return false;

    const size_t size = std::strlen(text) + 1;
    const int fd = createAnonymousFile(size);
    if (fd < 0) {
        free(text);
        return false;
    }
    const bool ok = writeAll(fd, text, size);
    free(text);
    if (!ok) {
        close(fd);
        return false;
    }

    lseek(fd, 0, SEEK_SET);
    zwp_virtual_keyboard_v1_keymap(m_keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd,
                                   static_cast<uint32_t>(size));
    close(fd);
    return true;
}

void WaylandInjector::sendModifiers()
{
    if (!m_keyboard || !m_xkbState)
        return;

    const xkb_mod_mask_t depressed =
            xkb_state_serialize_mods(m_xkbState, XKB_STATE_MODS_DEPRESSED);
    const xkb_mod_mask_t latched =
            xkb_state_serialize_mods(m_xkbState, XKB_STATE_MODS_LATCHED);
    const xkb_mod_mask_t locked =
            xkb_state_serialize_mods(m_xkbState, XKB_STATE_MODS_LOCKED);
    const xkb_layout_index_t group =
            xkb_state_serialize_layout(m_xkbState, XKB_STATE_LAYOUT_EFFECTIVE);
    zwp_virtual_keyboard_v1_modifiers(m_keyboard, depressed, latched, locked, group);
}

uint32_t WaylandInjector::findKeycode(uint32_t keysym) const
{
    if (!m_xkbKeymap)
        return 0;
    if (const auto it = m_keysymToKeycode.find(keysym); it != m_keysymToKeycode.end())
        return it->second;

    const xkb_keycode_t min = xkb_keymap_min_keycode(m_xkbKeymap);
    const xkb_keycode_t max = xkb_keymap_max_keycode(m_xkbKeymap);

    for (xkb_keycode_t keycode = min; keycode <= max; ++keycode) {
        const xkb_keysym_t *syms = nullptr;
        const int count = xkb_keymap_key_get_syms_by_level(m_xkbKeymap, keycode, 0, 0,
                                                           &syms);
        for (int i = 0; i < count; ++i) {
            if (syms[i] == static_cast<xkb_keysym_t>(keysym))
                return keycode;
        }
    }

    // A keysym that only exists on a shifted level (for example ISO_Left_Tab)
    // is not the base symbol the barrier protocol forwards. Use the spare
    // keycode so the exact keysym reaches the compositor.
    return 0;
}

void WaylandInjector::sendKeycode(uint32_t xkbKeycode, bool pressed)
{
    if (!m_keyboard || xkbKeycode < 8)
        return;

    const uint32_t state =
            pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED;
    zwp_virtual_keyboard_v1_key(m_keyboard, monotonicMs(), xkbKeycode - 8, state);

    if (m_xkbState) {
        xkb_state_update_key(m_xkbState, xkbKeycode, pressed ? XKB_KEY_DOWN : XKB_KEY_UP);
        sendModifiers();
    }
}

bool WaylandInjector::injectSpareKeysym(xkb_keysym_t keysym)
{
    if (!m_xkbContext || m_spareKeycode == 0 || m_spareKeyName.empty())
        return false;

    // The serialized keymap has no definition for the spare keycode. Add one
    // to the first xkb_symbols section so the compositor resolves that
    // keycode to the requested keysym.
    const size_t symbols = m_keymapText.find("xkb_symbols");
    if (symbols == std::string::npos)
        return false;
    const size_t open = m_keymapText.find('{', symbols);
    if (open == std::string::npos)
        return false;

    int depth = 0;
    size_t close = std::string::npos;
    for (size_t i = open; i < m_keymapText.size(); ++i) {
        if (m_keymapText[i] == '{') {
            ++depth;
        } else if (m_keymapText[i] == '}') {
            if (--depth == 0) {
                close = i;
                break;
            }
        }
    }
    if (close == std::string::npos)
        return false;

    char replacement[96];
    const int length = std::snprintf(replacement, sizeof(replacement),
                                     "\n    key <%s> { [ 0x%08x ] };\n",
                                     m_spareKeyName.c_str(),
                                     static_cast<unsigned>(keysym));
    if (length <= 0 || static_cast<size_t>(length) >= sizeof(replacement))
        return false;

    std::string text = m_keymapText;
    text.insert(close, replacement, static_cast<size_t>(length));

    xkb_keymap *temporary = xkb_keymap_new_from_string(m_xkbContext, text.c_str(),
                                                       XKB_KEYMAP_FORMAT_TEXT_V1,
                                                       XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!temporary)
        return false;

    const bool uploaded = uploadKeymap(temporary);
    xkb_keymap_unref(temporary);
    if (!uploaded)
        return false;

    return m_connection.display() == nullptr
            || wl_display_roundtrip(m_connection.display()) >= 0;
}

void WaylandInjector::sendSpareKeysym(xkb_keysym_t keysym, bool pressed)
{
    if (!m_keyboard || !m_xkbContext || m_spareKeycode == 0 || m_spareKeyName.empty())
        return;

    if (!pressed) {
        if (m_spareKeysyms.erase(keysym) == 0)
            return;
        sendKeycode(m_spareKeycode, false);
        if (m_spareKeysyms.empty()) {
            uploadKeymap(m_xkbKeymap);
            sendModifiers();
            if (m_connection.display())
                wl_display_roundtrip(m_connection.display());
        }
        return;
    }

    // Only one temporary mapping exists at a time; a second special key
    // releases the first one and restores the base keymap before remapping.
    if (!m_spareKeysyms.empty()) {
        m_spareKeysyms.clear();
        sendKeycode(m_spareKeycode, false);
        uploadKeymap(m_xkbKeymap);
        if (m_connection.display() && wl_display_roundtrip(m_connection.display()) < 0)
            return;
    }

    if (!injectSpareKeysym(keysym))
        return;

    m_spareKeysyms.insert(keysym);
    sendKeycode(m_spareKeycode, true);
}

void WaylandInjector::sendKey(uint32_t keysym, bool pressed)
{
    if ((keysym & 0xFF000000u) == 0x01000000u) {
        const uint32_t codepoint = keysym & 0x00FFFFFFu;
        const xkb_keysym_t sym = xkb_utf32_to_keysym(codepoint);
        if (sym != XKB_KEY_NoSymbol)
            sendSpareKeysym(sym, pressed);
        return;
    }

    const uint32_t keycode = findKeycode(keysym);
    if (keycode == 0) {
        // Dead keys, group switches and shifted-level symbols have no
        // level-0 keycode; map them through the spare keycode.
        sendSpareKeysym(static_cast<xkb_keysym_t>(keysym), pressed);
        return;
    }

    if (pressed)
        m_pressedKeysyms.insert(keysym);
    else
        m_pressedKeysyms.erase(keysym);
    sendKeycode(keycode, pressed);
}

void WaylandInjector::sendMove(int x, int y)
{
    if (!m_pointer)
        return;

    const uint32_t width = m_connection.outputWidth();
    const uint32_t height = m_connection.outputHeight();
    if (width == 0 || height == 0)
        return;

    const uint32_t px = static_cast<uint32_t>(std::clamp(x, 0, static_cast<int>(width) - 1));
    const uint32_t py = static_cast<uint32_t>(std::clamp(y, 0, static_cast<int>(height) - 1));
    zwlr_virtual_pointer_v1_motion_absolute(m_pointer, monotonicMs(), px, py, width, height);
    zwlr_virtual_pointer_v1_frame(m_pointer);

    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_pointerState.x = px;
    m_pointerState.y = py;
}

void WaylandInjector::sendButton(int button, bool pressed)
{
    if (!m_pointer)
        return;

    const uint32_t evdevButton = x11ButtonToEvdev(button);
    if (evdevButton == 0)
        return;

    const uint32_t state =
            pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED;
    zwlr_virtual_pointer_v1_button(m_pointer, monotonicMs(), evdevButton, state);
    zwlr_virtual_pointer_v1_frame(m_pointer);

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        if (pressed)
            m_pressedButtons.insert(button);
        else
            m_pressedButtons.erase(button);
        m_pointerState.buttons = 0;
        for (const int pressedButton : m_pressedButtons) {
            if (pressedButton > 0 && pressedButton <= 32)
                m_pointerState.buttons |= 1u << (pressedButton - 1);
        }
    }
}

void WaylandInjector::sendWheel(int deltaX, int deltaY)
{
    if (!m_pointer)
        return;

    const uint32_t time = monotonicMs();
    zwlr_virtual_pointer_v1_axis_source(m_pointer, WL_POINTER_AXIS_SOURCE_WHEEL);
    if (deltaY != 0) {
        // wlroots forwards the virtual-pointer value to
        // wlr_pointer_axis_event.delta unchanged; treeland cooperation
        // converts delta*120 to discrete 120ths, so one detent is 1.0.
        const double value = -static_cast<double>(deltaY);
        zwlr_virtual_pointer_v1_axis(m_pointer, time, WL_POINTER_AXIS_VERTICAL_SCROLL,
                                     wl_fixed_from_double(value));
    }
    if (deltaX != 0) {
        const double value = static_cast<double>(deltaX);
        zwlr_virtual_pointer_v1_axis(m_pointer, time, WL_POINTER_AXIS_HORIZONTAL_SCROLL,
                                     wl_fixed_from_double(value));
    }
    zwlr_virtual_pointer_v1_frame(m_pointer);
}

uint32_t WaylandInjector::semanticModifiers() const
{
    if (!m_xkbState)
        return 0;

    uint32_t modifiers = 0;
    if (xkb_state_mod_name_is_active(m_xkbState, XKB_MOD_NAME_SHIFT,
                                     XKB_STATE_MODS_EFFECTIVE) > 0)
        modifiers |= ModifierShift;
    if (xkb_state_mod_name_is_active(m_xkbState, XKB_MOD_NAME_CTRL,
                                     XKB_STATE_MODS_EFFECTIVE) > 0)
        modifiers |= ModifierControl;
    if (xkb_state_mod_name_is_active(m_xkbState, XKB_MOD_NAME_ALT,
                                     XKB_STATE_MODS_EFFECTIVE) > 0)
        modifiers |= ModifierAlt;
    if (xkb_state_mod_name_is_active(m_xkbState, XKB_MOD_NAME_LOGO,
                                     XKB_STATE_MODS_EFFECTIVE) > 0)
        modifiers |= ModifierSuper;
    if (xkb_state_mod_name_is_active(m_xkbState, "Meta", XKB_STATE_MODS_EFFECTIVE) > 0)
        modifiers |= ModifierMeta;
    if (xkb_state_mod_name_is_active(m_xkbState, "LevelThree",
                                     XKB_STATE_MODS_EFFECTIVE) > 0)
        modifiers |= ModifierAltGr;
    return modifiers;
}

LockState WaylandInjector::semanticLocks() const
{
    LockState locks;
    if (!m_xkbState)
        return locks;

    locks.capsLock = xkb_state_mod_name_is_active(m_xkbState, XKB_MOD_NAME_CAPS,
                                                  XKB_STATE_MODS_LOCKED) > 0;
    locks.numLock = xkb_state_mod_name_is_active(m_xkbState, XKB_MOD_NAME_NUM,
                                                 XKB_STATE_MODS_LOCKED) > 0;
    locks.scrollLock = xkb_state_mod_name_is_active(m_xkbState, "Scroll Lock",
                                                    XKB_STATE_MODS_LOCKED) > 0
            || xkb_state_mod_name_is_active(m_xkbState, "Mod3",
                                            XKB_STATE_MODS_LOCKED) > 0;
    locks.group = static_cast<uint32_t>(
            xkb_state_serialize_layout(m_xkbState, XKB_STATE_LAYOUT_EFFECTIVE));
    return locks;
}

void WaylandInjector::post(const Event &event)
{
    if (!m_running)
        return;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue.push_back(event);
        ++m_posted;
    }
    if (m_eventFd >= 0) {
        const uint64_t one = 1;
        const ssize_t ignored = write(m_eventFd, &one, sizeof(one));
        (void)ignored;
    }
}

Status WaylandInjector::movePointer(int x, int y)
{
    if (!m_running)
        return Status(StatusCode::Disconnected, "injector is not running");
    Event event;
    event.type = EventType::Move;
    event.x = x;
    event.y = y;
    post(event);
    return Status();
}

Status WaylandInjector::button(int button, bool pressed)
{
    if (!m_running)
        return Status(StatusCode::Disconnected, "injector is not running");
    Event event;
    event.type = EventType::Button;
    event.button = button;
    event.pressed = pressed;
    post(event);
    return Status();
}

Status WaylandInjector::wheel(int deltaX, int deltaY)
{
    if (!m_running)
        return Status(StatusCode::Disconnected, "injector is not running");
    Event event;
    event.type = EventType::Wheel;
    event.deltaX = deltaX;
    event.deltaY = deltaY;
    post(event);
    return Status();
}

Status WaylandInjector::key(uint32_t keysym, bool pressed)
{
    if (!m_running)
        return Status(StatusCode::Disconnected, "injector is not running");
    Event event;
    event.type = EventType::Key;
    event.keysym = keysym;
    event.pressed = pressed;
    post(event);
    return Status();
}

Status WaylandInjector::flush()
{
    if (!m_running)
        return Status(StatusCode::Disconnected, "injector is not running");

    std::unique_lock<std::mutex> lock(m_mutex);
    const uint64_t target = m_posted;
    if (!m_cv.wait_for(lock, std::chrono::milliseconds(1000),
                       [this, target] { return !m_running || m_flushed >= target; })) {
        return Status(StatusCode::Internal, "injector flush timed out");
    }
    return m_running ? Status() : Status(StatusCode::Disconnected, "injector stopped");
}

void WaylandInjector::drainWakePipe()
{
    if (m_eventFd < 0)
        return;
    uint64_t value = 0;
    while (read(m_eventFd, &value, sizeof(value)) > 0)
        ;
}

void WaylandInjector::run()
{
    while (!m_stop) {
        pollfd fds[2] = {
            { m_connection.fd(), POLLIN, 0 },
            { m_eventFd, POLLIN, 0 },
        };
        const int ret = poll(fds, 2, 100);
        if (ret < 0) {
            if (errno == EINTR)
                continue;
            break;
        }

        if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))
            break;
        if (fds[0].revents & POLLIN) {
            if (wl_display_dispatch(m_connection.display()) < 0)
                break;
        }
        if (fds[1].revents & POLLIN) {
            drainWakePipe();
            std::deque<Event> events;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                events.swap(m_queue);
            }
            for (const Event &event : events) {
                if (event.type == EventType::Stop)
                    m_stop = true;
                else
                    handleEvent(event);
            }
            if (m_connection.display())
                wl_display_flush(m_connection.display());
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_dequeued += events.size();
                m_flushed = m_dequeued;
            }
            m_cv.notify_all();
        }
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_running = false;
    }
    m_cv.notify_all();
}

void WaylandInjector::handleEvent(const Event &event)
{
    switch (event.type) {
    case EventType::Move:
        sendMove(event.x, event.y);
        break;
    case EventType::Button:
        sendButton(event.button, event.pressed);
        break;
    case EventType::Wheel:
        sendWheel(event.deltaX, event.deltaY);
        break;
    case EventType::Key:
        sendKey(event.keysym, event.pressed);
        break;
    case EventType::ReleaseAll: {
        const std::set<uint32_t> keys = m_pressedKeysyms;
        for (const uint32_t keysym : keys)
            sendKey(keysym, false);
        const std::set<int> buttons = m_pressedButtons;
        for (const int button : buttons)
            sendButton(button, false);
        sendModifiers();
        break;
    }
    case EventType::SetLockState: {
        const LockState current = semanticLocks();
        if (current.capsLock != event.lockState.capsLock) {
            sendKey(XKB_KEY_Caps_Lock, true);
            sendKey(XKB_KEY_Caps_Lock, false);
        }
        if (current.numLock != event.lockState.numLock) {
            sendKey(XKB_KEY_Num_Lock, true);
            sendKey(XKB_KEY_Num_Lock, false);
        }
        if (current.scrollLock != event.lockState.scrollLock
            && findKeycode(XKB_KEY_Scroll_Lock) != 0) {
            sendKey(XKB_KEY_Scroll_Lock, true);
            sendKey(XKB_KEY_Scroll_Lock, false);
        }
        break;
    }
    case EventType::SetModifierState: {
        const uint32_t current = semanticModifiers();
        for (uint32_t bit = ModifierShift; bit <= ModifierAltGr; bit <<= 1) {
            if ((current & bit) == (event.modifiers & bit))
                continue;
            const xkb_keysym_t sym = keysymForModifierBit(bit);
            if (sym != XKB_KEY_NoSymbol)
                sendKey(sym, (event.modifiers & bit) != 0);
        }
        break;
    }
    case EventType::Stop:
        break;
    }
}

Status WaylandInjector::releaseAll()
{
    if (!m_running)
        return Status(StatusCode::Disconnected, "injector is not running");
    Event event;
    event.type = EventType::ReleaseAll;
    post(event);
    return flush();
}

Status WaylandInjector::setLockState(const LockState &state)
{
    if (!m_running)
        return Status(StatusCode::Disconnected, "injector is not running");
    Event event;
    event.type = EventType::SetLockState;
    event.lockState = state;
    post(event);
    return Status();
}

Status WaylandInjector::setModifierState(uint32_t modifiers)
{
    if (!m_running)
        return Status(StatusCode::Disconnected, "injector is not running");
    Event event;
    event.type = EventType::SetModifierState;
    event.modifiers = modifiers;
    post(event);
    return Status();
}

PointerState WaylandInjector::pointerState()
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    return m_pointerState;
}

} // namespace wayland
} // namespace deskmesh
