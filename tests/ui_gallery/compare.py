#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compares the DTK reference dialog renders with the ddtk look-alike ones."""

import os
import sys

try:
    from PIL import Image, ImageChops
    import numpy as np
except ImportError as error:  # pragma: no cover - environment dependent
    print(f"skip: missing image dependency ({error})")
    sys.exit(0)

# Per-channel difference that still counts as "same pixel" (antialiasing).
PIXEL_TOLERANCE = 16
# Fraction of the image that may differ (text rasterization, animation phase).
MISMATCH_BUDGET = 0.02


def compare_pair(reference_path, candidate_path, diff_path):
    reference = Image.open(reference_path).convert("RGB")
    candidate = Image.open(candidate_path).convert("RGB")
    if reference.size != candidate.size:
        return False, f"size {reference.size} != {candidate.size}"

    ref = np.asarray(reference, dtype=np.int16)
    cand = np.asarray(candidate, dtype=np.int16)
    delta = np.abs(ref - cand).max(axis=2)
    mismatched = int((delta > PIXEL_TOLERANCE).sum())
    total = delta.size
    ratio = mismatched / total

    if mismatched:
        amplified = np.clip(delta * 6, 0, 255).astype(np.uint8)
        Image.fromarray(amplified).save(diff_path)

    ok = ratio <= MISMATCH_BUDGET
    return ok, f"mismatch {ratio:.2%} ({mismatched}/{total} px)"


def main(workdir):
    failures = 0
    for theme in ("dark", "light"):
        reference_dir = os.path.join(workdir, f"reference-{theme}")
        candidate_dir = os.path.join(workdir, f"candidate-{theme}")
        diff_dir = os.path.join(workdir, f"diff-{theme}")
        os.makedirs(diff_dir, exist_ok=True)

        names = sorted(
            name
            for name in os.listdir(reference_dir)
            if name.endswith(".png")
        )
        for name in names:
            reference_path = os.path.join(reference_dir, name)
            candidate_path = os.path.join(candidate_dir, name)
            if not os.path.exists(candidate_path):
                print(f"[{theme}] {name}: MISSING candidate")
                failures += 1
                continue
            diff_path = os.path.join(diff_dir, name)
            ok, detail = compare_pair(reference_path, candidate_path, diff_path)
            print(f"[{theme}] {name}: {'ok' if ok else 'DIFF'} - {detail}")
            if not ok:
                failures += 1

    print(f"\n{failures} dialog(s) outside the tolerance")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else "/tmp/ui_gallery"))
