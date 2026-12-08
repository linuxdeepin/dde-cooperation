// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "backends.h"

namespace deskmesh {
namespace {

class NullBackend final : public IBackend {
public:
    std::string name() const override { return "null"; }
    BackendCapabilities capabilities() const override { return {}; }

    std::unique_ptr<IInputInjector> createInputInjector() override { return nullptr; }
    std::unique_ptr<IInputCapture> createInputCapture() override { return nullptr; }
    std::unique_ptr<IClipboard> createClipboard() override { return nullptr; }
    std::unique_ptr<IScreenLayout> createScreenLayout() override { return nullptr; }
    std::unique_ptr<IGlobalHotkey> createGlobalHotkey() override { return nullptr; }
};

} // namespace

namespace detail {

std::unique_ptr<IBackend> createNullBackend()
{
    return std::make_unique<NullBackend>();
}

} // namespace detail
} // namespace deskmesh
