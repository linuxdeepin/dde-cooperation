+++
id = "barrier-replacement-windows"
title = "Barrier Replacement Windows Build and T10 Checklist"
status = "pending"
doc_version = "1.0"
audience = ["testers", "maintainers"]
last_updated = "2026-12-04"
tags = ["cooperation", "barrier", "deskmesh", "windows", "acceptance"]
+++

# Barrier Replacement Windows Build and T10 Checklist

This is the T10 exit checklist: a real MSVC build of the product and a desktop
session on Windows with the in-process sharing backend. Automated Linux loopback
tests and the MinGW cross-compile check do not replace it.

## 1. Build Prerequisites

- Visual Studio 2022 with the C++ desktop workload.
- Qt 6.8 MSVC 2022 64-bit build (the `qt5compat` module is required).
- CMake and vcpkg. The build script uses the `x64-windows-static-md` triplet.
- Optional: libpng in vcpkg (`vcpkg install libpng:x64-windows-static-md`).
  Windows uses native CF_DIB (`image/bmp`) and needs libpng only when the local
  clipboard offers nothing but the custom `PNG` format. Without it that edge
  case is skipped and text keeps working; the product still builds.

The existing Windows build entry point is `clean_build.bat` (see `README.md`).
No Barrier source tree or target is built anymore: `barriers.exe` and
`barrierc.exe` must not exist in `build/output` or in the installer.

## 2. Build Verification

Run from a VS developer prompt:

```bat
clean_build.bat <APP_VERSION>
```

Record and attach:

- the CMake and MSBuild output tail (warnings about `coop-barrier` or
  `deskmesh` included);
- `dir build\output\Release` (or the configured configuration) showing the
  product binaries and no `barriers*` / `barrierc*`;
- the generated installer file list (7z/Inno listing) showing the same;
- `coop-barrier` status line:
  `coop-barrier: PNG clipboard bridge enabled` or the
  `libpng not found` warning, and the libpng decision.

Build failures are code issues: collect the failing command, file and full
error text and return them for a fix.

## 3. Runtime Verification (Windows Machine)

Use `scripts/acceptance/collect-evidence.ps1` before and after each check; it
writes a `summary.md`, process list, profile/trust listing and log excerpts.

Paths used by the product on Windows:

- profile (`AppConfigLocation` + organization):
  `%LOCALAPPDATA%\deepin\dde-cooperation`
- certificate: `<profile>\SSL\Barrier.pem`
- trust databases: `<profile>\SSL\Fingerprints\TrustedServers.txt` and
  `TrustedClients.txt`
- configuration: `<profile>\barrier.sgc`
- logs (GenericCacheLocation + organization + application):
  `%LOCALAPPDATA%\cache\deepin\dde-cooperation`

Checks:

| # | Check | Expected evidence |
|---|---|---|
| W1 | Start the app, open sharing | Log contains backend selection `windows` (or `null` with a reason only in a non-interactive window station) |
| W2 | Pointer/keyboard capture on this desktop | `WH_KEYBOARD_LL` / `WH_MOUSE_LL` active, grab entered/left messages in the log; local input restored after stop |
| W3 | Clipboard text, both directions | Remote text pastes locally and vice versa; log has no clipboard conversion warning |
| W4 | Clipboard image, both directions | Image copied on Windows pastes on the peer; a peer image pastes in Paint/Word |
| W5 | Screen layout | Log/config `screens`/`links` names match `EnumDisplayMonitors` names; pointer crosses the configured edge only |
| W6 | DPI and multi-monitor | Coordinates land on the intended monitor at 100% and 125%/150% scaling |
| W7 | UIPI limitation | Injection into an elevated window fails with `PermissionDenied`/`Internal` and no stuck keys; normal windows work |
| W8 | No child Barrier process | `Get-Process barriers,barrierc` returns nothing during a connected session |
| W9 | Trust / fail-closed | Missing or mismatched fingerprint is refused; the log contains `peer fingerprint (SHA1): ... (SHA256): ...` for accepted peers |

W2, W4, W5 and W6 require a peer machine; record them together with the
corresponding T12 matrix row (M7/M8). W1, W3, W7, W8 and W9 can be exercised on
the Windows machine alone.

## 4. Evidence Package

Attach to T10:

1. Build log and binary/installer file lists (section 2).
2. `collect-evidence.ps1` output directory from the Windows machine.
3. Screenshots or short screen recordings for W2–W6.
4. The matching `docs/barrier-replacement-acceptance.md` rows with result,
   version/commit, OS, display, resolution, transport and log excerpts.

T10 is complete only when the build, W1–W9 and the T12 M7/M8 rows have results
and evidence. Any failure must reference the log line or screenshot that
demonstrates it.
