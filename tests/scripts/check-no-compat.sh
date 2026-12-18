#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: GPL-3.0-or-later
# Regression guard: V20 compatibility stack and its daemon must stay removed.
set -euo pipefail
cd "$(dirname "$0")/../.."
PATTERN='ENABLE_COMPAT|CompatWrapper|compatwrapper|compatstruct|compatLogin|handleCompat|compatSendStartShare|compatAppExit|updateCooperationStatus|compatTransJobStatusChanged|compatFileTransStatusChanged|registCompatAppInfo|startDiscoveryDevice|compatAddDeivces|compatRemoveDeivce|dde-cooperation-daemon|libdaemon-core|libzrpc|dde-cooperation-framework|protobuf-lite'
if rg -n "$PATTERN" src tests CMakeLists.txt modules --glob '!tests/scripts/check-no-compat.sh' 2>/dev/null; then
    echo "ERROR: V20 compatibility residue found" >&2
    exit 1
fi
test ! -e src/compat
test ! -e src/infrastructure/zrpc
test ! -e modules/compat.cmake
test ! -e tests/compat
test ! -e tests/daemon
echo "OK: no V20 compatibility residue"
