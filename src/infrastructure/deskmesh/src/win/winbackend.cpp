// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "winprelude.h"

#include "winbackend.h"
#include "winutil.h"

#include "deskmesh/log.h"

#include <memory>
#include <string>

namespace deskmesh {
namespace {

class WindowsBackend final : public IBackend {
public:
    std::string name() const override { return "windows"; }

    BackendCapabilities capabilities() const override
    {
        BackendCapabilities caps;
        caps.inputInject = true;
        caps.inputCapture = true; // low-level hooks
        caps.inputGrab = true;
        caps.inputState = true;
        caps.clipboardPrimary = false;
        caps.clipboard = true;
        caps.screenLayout = true;
        caps.globalHotkey = true;
        caps.screenCast = false;
        return caps;
    }

    std::unique_ptr<IInputInjector> createInputInjector() override
    {
        return win::createInjector();
    }

    std::unique_ptr<IInputCapture> createInputCapture() override
    {
        return win::createCapture();
    }

    std::unique_ptr<IClipboard> createClipboard() override
    {
        return win::createClipboard();
    }

    std::unique_ptr<IScreenLayout> createScreenLayout() override
    {
        return win::createScreenLayout();
    }

    std::unique_ptr<IGlobalHotkey> createGlobalHotkey() override
    {
        return win::createHotkey();
    }
};

} // namespace

namespace detail {

std::unique_ptr<IBackend> createWindowsBackend()
{
    return std::make_unique<WindowsBackend>();
}

bool windowsSessionAvailable(std::string *reason)
{
    const HWINSTA station = GetProcessWindowStation();
    if (!station) {
        if (reason)
            *reason = "cannot query the process window station: "
                + win::lastErrorMessage();
        return false;
    }

    USEROBJECTFLAGS flags{};
    DWORD needed = 0;
    if (!GetUserObjectInformationW(station, UOI_FLAGS, &flags, sizeof(flags), &needed)) {
        // Do not disable the backend on an unexpected query failure; the
        // capability calls will report a precise error if they cannot work.
        if (reason)
            reason->clear();
        return true;
    }

    if ((flags.dwFlags & WSF_VISIBLE) == 0) {
        if (reason)
            *reason = "window station is not visible (service or detached session)";
        return false;
    }

    if (reason)
        reason->clear();
    return true;
}

} // namespace detail
} // namespace deskmesh
