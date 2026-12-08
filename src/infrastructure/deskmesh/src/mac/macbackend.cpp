// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "macbackend.h"

#include "deskmesh/log.h"

#include <memory>
#include <string>

namespace deskmesh {
namespace {

class MacosBackend final : public IBackend {
public:
    std::string name() const override { return "macos"; }

    BackendCapabilities capabilities() const override
    {
        BackendCapabilities caps;
        caps.inputInject = true;
        caps.inputCapture = true; // CGEventTap (Input Monitoring permission)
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
        return mac::createInjector();
    }

    std::unique_ptr<IInputCapture> createInputCapture() override
    {
        return mac::createCapture();
    }

    std::unique_ptr<IClipboard> createClipboard() override
    {
        return mac::createClipboard();
    }

    std::unique_ptr<IScreenLayout> createScreenLayout() override
    {
        return mac::createScreenLayout();
    }

    std::unique_ptr<IGlobalHotkey> createGlobalHotkey() override
    {
        return mac::createHotkey();
    }
};

} // namespace

namespace detail {

std::unique_ptr<IBackend> createMacosBackend()
{
    return std::make_unique<MacosBackend>();
}

} // namespace detail
} // namespace deskmesh
