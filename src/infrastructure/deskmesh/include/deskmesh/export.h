// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Symbol visibility for the shared library.
//
// Linux/macOS use the default visibility unless the build enables hidden
// visibility; Windows requires an explicit export/import annotation.
// DESKMESH_STATIC is defined when the library is linked statically (as in
// dde-cooperation), where no import/export decoration is needed.
#if defined(DESKMESH_STATIC)
#    define DESKMESH_EXPORT
#elif defined(_WIN32)
#    if defined(DESKMESH_BUILDING_LIBRARY)
#        define DESKMESH_EXPORT __declspec(dllexport)
#    else
#        define DESKMESH_EXPORT __declspec(dllimport)
#    endif
#elif defined(__GNUC__) || defined(__clang__)
#    define DESKMESH_EXPORT __attribute__((visibility("default")))
#else
#    define DESKMESH_EXPORT
#endif
