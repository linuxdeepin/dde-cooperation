// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "backends.h"

#include <memory>

namespace deskmesh::win {

std::unique_ptr<IInputInjector> createInjector();
std::unique_ptr<IInputCapture> createCapture();
std::unique_ptr<IClipboard> createClipboard();
std::unique_ptr<IScreenLayout> createScreenLayout();
std::unique_ptr<IGlobalHotkey> createHotkey();

} // namespace deskmesh::win
