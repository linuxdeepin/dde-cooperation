#!/bin/sh
# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Usage: compare.sh <dtk-gallery> <ddtk-gallery> <workdir>
set -eu

DTK_BIN="$1"
DDTK_BIN="$2"
WORKDIR="$3"

mkdir -p "$WORKDIR/reference-dark" "$WORKDIR/reference-light" \
         "$WORKDIR/candidate-dark" "$WORKDIR/candidate-light"

# The DTK palette type is stored session wide; restore it when done.
ORIGINAL_PALETTE=$("$DTK_BIN" --print-palette 2>/dev/null | tail -1)
restore_palette() {
    if [ -n "$ORIGINAL_PALETTE" ]; then
        "$DTK_BIN" --palette "$ORIGINAL_PALETTE" >/dev/null 2>&1 || true
    fi
}
trap restore_palette EXIT
trap 'restore_palette; exit 130' INT TERM

for theme in dark light; do
    GALLERY_THEME=$theme "$DTK_BIN" --output "$WORKDIR/reference-$theme"
    GALLERY_THEME=$theme "$DDTK_BIN" --output "$WORKDIR/candidate-$theme"
done

python3 "$(dirname "$0")/compare.py" "$WORKDIR"
