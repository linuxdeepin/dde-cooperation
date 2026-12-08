+++
id = "barrier-replacement-acceptance"
title = "Barrier Replacement Two-Machine Acceptance Record"
status = "pending"
doc_version = "1.0"
audience = ["testers", "maintainers"]
last_updated = "2026-12-04"
tags = ["cooperation", "barrier", "acceptance", "interop"]
+++

# Barrier Replacement Two-Machine Acceptance Record

This record is the T12 exit evidence. It must be filled with real two-machine runs.
Automated loopback tests are necessary but do not replace this matrix.

## 1. Prerequisites

- Two machines on the same LAN, both reachable directly (or through the product's
  tunnel), with a working display session.
- Machine A: build or package under test (`new`).
- Machine B: either the same `new` build, or the old Barrier build speaking Protocol
  1.6 (`old`). The bundled reference is Barrier 2.4.0 (the version removed from
  `3rdparty/barrier`), or a pre-change `dde-cooperation` package built from `master`
  before the deskmesh replacement. Record the exact version/package.
- Both sides use the same profile directory that the product uses in production:

  | OS | Profile (`Barrier.pem`, `SSL/Fingerprints`, config) | Logs |
  |---|---|---|
  | Linux | `~/.config/deepin/dde-cooperation` | `~/.cache/deepin/dde-cooperation` |
  | Windows | `%LOCALAPPDATA%\deepin\dde-cooperation` | `%LOCALAPPDATA%\cache\deepin\dde-cooperation` |

  Certificate: `<profile>/SSL/Barrier.pem`; trust:
  `<profile>/SSL/Fingerprints/TrustedServers.txt` and `TrustedClients.txt`.
- Capture logs from both sides for every row; include the
  `peer fingerprint (SHA1): ... (SHA256): ...` line.
- For each row, record: date/time, commit or package version, OS, display server,
  screen resolution, transport (direct/tunnel), and result.
- Before testing, run `scripts/acceptance/collect-evidence.sh` on Linux or
  `scripts/acceptance/collect-evidence.ps1` on Windows. The script records the
  machine, display, versions, processes (including a `barriers`/`barrierc` check),
  certificate/trust listings and log excerpts into a report directory; attach that
  directory to each matrix row.

## 2. Automated Precheck

Run before the matrix; all must pass.

```bash
cmake --build build -j"$(nproc)"
ctest --test-dir build -R 'coop_tests|barrier_tests' --output-on-failure
```

Expected: both suites pass, `barrier_tests` reports 89 tests, and no
`barriers`/`barrierc` process is started by the service tests.

Recorded result:

| Item | Result | Evidence |
|---|---|---|
| Full build | Pending | |
| `barrier_tests` | Pending | |
| `coop_tests` (share/security subset) | Pending | |

## 3. Pairing and Trust

For every new pairing:

1. Start the server side and open the connect/accept dialog.
2. Start the client side and request connection.
3. Confirm the fingerprint shown by the UI matches the peer certificate.
4. Accept on both sides.
5. Verify only the expected fingerprint line exists in the trust database.
6. Verify both logs contain the peer SHA256 line.

Negative cases (must fail closed):

| Case | Expected | Result | Evidence |
|---|---|---|---|
| Trust database missing the peer fingerprint | Connection refused, no plaintext fallback | Pending | |
| Trust entry belongs to a different certificate | Connection refused | Pending | |
| `setEnableCrypto(false)` / legacy plaintext request | Session not started, error logged | Pending | |
| Peer advertises Protocol 1.5 | Rejected with `EICV`, session closed | Pending | |

## 4. Interoperability Matrix

Legend: `N` = new in-process implementation, `O` = old Barrier 1.6.
Use `N ↔ N`, `N(server) ↔ O(client)` and `O(server) ↔ N(client)`; run direct first,
then through the product tunnel if the tunnel is part of the release path.

| ID | Server | Client | Transport | Pointer enter/return | Keyboard + modifiers | Wheel | Text clipboard | Image clipboard | Status | Evidence |
|---|---|---|---|---|---|---|---|---|---|---|
| M1 | N | N | Direct | Pending | Pending | Pending | Pending | Pending | Pending | |
| M2 | N | N | Tunnel | Pending | Pending | Pending | Pending | Pending | Pending | |
| M3 | N | O | Direct | Pending | Pending | Pending | Pending | Pending | Pending | |
| M4 | N | O | Tunnel | Pending | Pending | Pending | Pending | Pending | Pending | |
| M5 | O | N | Direct | Pending | Pending | Pending | Pending | Pending | Pending | |
| M6 | O | N | Tunnel | Pending | Pending | Pending | Pending | Pending | Pending | |
| M7 | N (Windows) | N (Linux) | Direct | Pending | Pending | Pending | Pending | Pending | Blocked by T10 | |
| M8 | N (Linux) | N (Windows) | Direct | Pending | Pending | Pending | Pending | Pending | Blocked by T10 | |

Per-row checks:

- Pointer crosses only linked edges; locked `switchCorners` do not switch.
- Returning to the local edge lands inside it and does not immediately re-enter.
- Held modifiers, CapsLock/NumLock/ScrollLock and half-duplex options behave as
  configured; no stuck key after leaving the remote screen.
- Wheel direction and detent count match the old implementation.
- Text clipboard works in both directions, including non-ASCII text and newlines.
- Image clipboard works in both directions (Barrier BMP DIB on the wire; Windows
  uses native `image/bmp`/CF_DIB and X11 uses `image/png`), or the format is safely
  dropped with text still working if the platform does not expose it.
- No plaintext connection appears in either log.
- Disconnecting the client releases the grab and injected keys immediately.

Per-row sequence:

1. Copy a short traceable token on the server, paste on the client; repeat in the
   opposite direction. Include one non-ASCII line and one multi-line text.
2. Copy a small picture from a native application on each side and paste it on the
   peer. On Windows use Paint or Snipping Tool (CF_DIB); on Linux use an image
   viewer that publishes `image/png`.
3. Cross the linked edge with the pointer; type in a text editor, hold Shift/Ctrl,
   press CapsLock/NumLock, scroll a few detents, then return to the local edge and
   type locally. Confirm no stuck key or grabbed pointer.
4. Check both logs: expected `peer fingerprint (SHA1) ... (SHA256) ...`, the
   `CINN`/`COUT` transitions and no `plaintext` or conversion errors.
5. Run the evidence collector on both machines and attach the output directory.
   Fill the row with date, build/package, OS, display server, resolution and
   transport.

## 5. Stability Checks

Run `scripts/acceptance/monitor-session.sh` (Linux) or
`scripts/acceptance/monitor-session.ps1` (Windows) alongside the long-session
check. It samples process count, CPU and RSS, and fails if a `barriers`/`barrierc`
child appears.

| Check | Method | Expected | Result | Evidence |
|---|---|---|---|---|
| Long session | 8 hours connected, periodic input/clipboard | No disconnect, no leaked grab, stable RSS | Pending | |
| Network interruption | Drop the link 20 times | Clean teardown, reconnect succeeds, no stuck modifier | Pending | |
| Client restart | Stop/start client 20 times | Server accepts each new session, no stale state | Pending | |
| Server stop | Stop while client is active | Client shows disconnect, local input restored | Pending | |
| Clipboard size | 1 MiB text both directions | Completes, no truncation, no UI freeze | Pending | |

## 6. Appendix: Standalone Barrier 2.4.0 baseline (`old`)

The previous `dde-cooperation` 1.5.5 package ships Barrier 2.4.0, which reports
`Protocol version 1.6`; its certificate and fingerprint database format
(`<profile>/SSL/Barrier.pem`, `v2:sha256:...` trust lines) is the same one the new
implementation reads. The binaries can therefore be used as the `old` side without
reinstalling the old GUI.

Before replacing the installed package, copy the old binaries (already done on the
development machine at `~/tmp/dde-cooperation/old-baseline/libexec/`):

```bash
mkdir -p ~/tmp/barrier-old
cp /usr/libexec/dde-cooperation/barriers /usr/libexec/dde-cooperation/barrierc \
   ~/tmp/barrier-old/
```

Run the old side against the same profile directory:

```bash
PROFILE="$HOME/.config/deepin/dde-cooperation"

# old server (Protocol 1.6, crypto enabled by default)
~/tmp/barrier-old/barriers -f --no-tray --debug INFO \
  --name "$(hostname)" --profile-dir "$PROFILE" --address :24802

# old client
~/tmp/barrier-old/barrierc -f --no-tray --debug INFO \
  --name "<client-screen-name>" --profile-dir "$PROFILE" <server-ip>:24802
```

Keep `--enable-crypto` (the default); `--disable-crypto` must not be used. If the
client asks for fingerprint confirmation, accept it once; the trust file then
contains the `v2:sha256:` line shared with the new implementation.

## 7. Sign-off

| Role | Name | Date | Result |
|---|---|---|---|
| Tester | | | |
| Reviewer | | | |

A row is complete only when it has a result, logs/screenshots, and the exact
build/version identifiers. Any failure must reference the log line or screenshot that
demonstrates it; do not mark the matrix passed from loopback tests alone.
