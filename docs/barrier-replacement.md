+++
id = "barrier-replacement"
title = "Barrier Replacement Design and Operation Notes"
status = "draft"
doc_version = "1.0"
audience = ["developers", "testers", "maintainers"]
last_updated = "2026-12-04"
tags = ["cooperation", "barrier", "deskmesh", "protocol", "security"]
+++

# Barrier Replacement Design and Operation Notes

## 1. Background

`dde-cooperation` used to spawn the bundled `barriers` / `barrierc` executables and
communicate with them through Qt signals and process arguments. That design had three
main costs:

- an extra process boundary and lifecycle state for every sharing session;
- packaging and patching a third-party tree (`3rdparty/barrier`);
- a second input/clipboard implementation that diverged from the platform layer.

The replacement merges the Barrier wire protocol into the main process and uses the
self-developed `deskmesh` platform library for input, clipboard, screen layout and
input grabbing.

Scope decisions:

| Item | Decision |
|---|---|
| Process model | In-process `ShareCooperationService`; no `barriers` / `barrierc` child processes |
| Platform | Linux (X11) and Windows |
| Wire protocol | Barrier Protocol 1.6 only; older peers are rejected with `EICV` |
| Transport | TLS only, mutual certificate fingerprint verification |
| Legacy barrier tree | Removed; rollback is through git history |
| File drag/drop | Parsed and discarded; file transfer keeps using DTP2 |

## 2. Architecture

```
ShareHelper / NetworkUtil (Qt, existing API)
        |
ShareCooperationService (Qt facade, same public methods/signals)
        |
coop::share::barrier (Qt-free static library `coop-barrier`)
  ServerSession / ClientSession
  protocol codec, key map, clipboard codec/stream, config parser, edge switch
        |
deskmesh (Qt-free platform library)
  IInputCapture / IInputInjector / IInputGrabber / IClipboard / IScreenLayout
        |
X11 (Linux) or Win32 (Windows)
```

Responsibilities:

- `deskmesh` has no knowledge of the Barrier protocol. It only exposes platform
  capabilities.
- `coop::share::barrier` has no Qt dependency. It handles framing, TLS, sessions,
  clipboard streaming and the primary-side edge-switch state machine.
- `ShareCooperationService` is the only Qt glue layer. It keeps the historical
  `startBarrier` / `stopBarrier` / `restartBarrier` / `setServerConfig` /
  `setClientTarget*` / `setEnableCrypto` / `setBarrierProfile` API.

Source locations:

```
src/infrastructure/deskmesh/                  platform layer (vendored, modified in tree)
src/lib/cooperation/core/share/barrier/      protocol/session layer (`coop-barrier`)
src/lib/cooperation/core/share/sharecooperationservice.cpp
tests/barrier/                                protocol/session/edge unit tests
tests/coop/sharecooperationservice_test.cpp   in-process loopback integration tests
```

## 3. Protocol Compatibility

Implemented messages and behavior:

- stream framing matches legacy `PacketStreamFilter`: every packet, including
  Hello/HelloBack, carries a 4-byte big-endian payload length before the payload;
- handshake `Barrier` + major/minor, Hello/HelloBack with peer name;
- `QINF` / `DINF` / `CIAK` screen geometry exchange;
- `CINN` / `COUT` enter/leave plus lock-modifier mask;
- `DKDN` / `DKUP` / `DKRP`, `DMDN` / `DMUP`, `DMMV`, `DMRM`, `DMWM`;
- `CCLP` / `DCLP` clipboard availability and 32 KiB streaming chunks;
- `CALV` keepalive, `CBYE` close, `CROP`, `CSEC`;
- `DSOP` clipboard-sharing option;
- `DFTR` / `DDRG` are consumed according to their wire format and discarded.

Limits match Barrier:

- hello name: 1024 bytes;
- single message: 4 MiB;
- string/list length: 1 MiB.

Key mapping, clipboard marshalling (`format count + entries`), BMP DIB ↔ platform
image conversion and the 1.6 chunked clipboard stream live in the protocol layer, not
in the Qt facade.

Protocol 1.6 is the compatibility target. A client or server advertising an older
minor version is rejected; there is no fallback path.

## 4. Security Model

Encryption is mandatory and fail-closed:

- Both endpoints use TLS. The certificate is the existing
  `<profile>/SSL/Barrier.pem` generated/reused through `sslconf`.
- Trust databases remain `TrustedServers.txt` and `TrustedClients.txt` under the
  profile's `SSL/Fingerprints` directory.
- The peer certificate fingerprint is compared against the trust database on both
  sides. Certificate chains are not used for CA validation because Barrier uses
  self-signed certificates; the fingerprint is the trust anchor.
- A missing peer fingerprint, an untrusted peer, a missing certificate, or a
  fingerprint mismatch aborts the session.
- `setEnableCrypto(false)` is kept only for API compatibility. It returns failure and
  never opens a plaintext connection.
- `ShareHelper` rejects a connect request or acceptance that does not carry the peer
  fingerprint, and always enables encryption before starting a session. This closes
  the former V20-compat plaintext path.

The log line `peer fingerprint (SHA1): ... (SHA256): ...` is preserved for existing
diagnostics.

## 5. Runtime Behavior

### 5.1 Configuration

The existing Barrier configuration text is still written to
`<profile>/<configName>` (`barrier.sgc` on Windows, `.barrier.conf` on Linux) and
parsed in-process. Supported sections/options include `screens`, `links`, `aliases`,
`options`, `halfDuplex*`, `switchCorners`, `switchCornerSize`,
`relativeMouseMoves`, `screenSaverSync`, `win32KeepForeground` and
`clipboardSharing`.

The listening port defaults to 24802 and can be overridden through the existing
configuration. A tunnel-supplied client port is runtime-only and is not persisted.

### 5.2 Edge switching (primary/server)

1. Local capture reports a pointer at a linked screen edge.
2. `switchCorners` lock corners are honored.
3. The server grabs input, sends `CINN` with the lock mask and enters the remote
   screen.
4. Relative motion and key/button/wheel events are forwarded until the pointer
   leaves the client screen.
5. On return, `COUT` is sent and the pointer is warped back to the local edge used
   for entry, inside a small suppression margin to prevent immediate re-entry.
6. Session loss or stop releases all injected state and ungrabs input.

Capture callbacks only enqueue events. A dedicated pump thread performs protocol
writes so a platform callback never blocks on TLS I/O.

### 5.3 Clipboard

- Platform MIME `text/plain;charset=utf-8` maps to Barrier Text.
- Bitmap clipboard data is carried as Barrier BMP DIB. Windows reads and publishes
  native `image/bmp` (CF_DIB/CF_DIBV5), so screenshots work without a PNG round
  trip; X11 exposes only `image/png`, so the Linux side bridges the two with
  libpng. libpng is optional on Windows: the normal CF_DIB path does not need it.
  Only a Windows clipboard that offers nothing but the custom `PNG` format is
  skipped when libpng is absent, and text keeps working.
- HTML is forwarded only when the platform exposes `text/html`; otherwise that
  format is dropped without affecting text.
- Incoming 1.6 clipboard chunks are reassembled with a size limit and length check.
- Sequence handling follows Barrier: the primary announces sequence 0, the client
  echoes the sequence in `CINN`.

### 5.4 Client

The client start path is asynchronous (a blocking TCP connect must not freeze the
GUI thread). It verifies the server fingerprint before sending Hello, exchanges
screen information, injects remote input through `deskmesh`, and keeps the
clipboard bridge alive until stop. Stopping shuts the socket down before closing so
blocked reads wake promptly.

## 6. Build and Packaging Changes

- `3rdparty/barrier` and `modules/barrier.cmake` are gone.
- The V20 compatibility tree (`src/compat`), `modules/compat.cmake` and the
  compat backend daemon are removed. The local file-manager SlotIPC remains as
  local IPC only and does not expose a network listener.
- `debian/dde-cooperation.install` no longer ships `barriers` or `barrierc`.
- `debian/copyright` no longer contains the Barrier third-party stanza.
- The unused `CooConfig::barriersName()`, `barriercName()` and
  `barrierProgramDir()` helpers and the `EXECUTABLE_PROG_DIR` definition were
  removed.

`coop-barrier` is a static library linked into `cooperation-core`. `deskmesh` is a
static library linked by `coop-barrier`; no additional shared object or executable is
installed.

## 7. Verification

Automated coverage on Linux (2026-12-04):

- `barrier_tests`: 89 tests across 30 suites (protocol codec, TLS/trust, key map,
  clipboard codec/stream including DIB↔BMP-file and BI_BITFIELDS conversion,
  config parser, edge switch, client/server sessions).
- `coop_tests` / `coop_gui_tests`: in-process service lifecycle, fail-closed
  fingerprint handling, ShareHelper request/accept paths.
- Full CTest run: 17/17 test binaries passed.
- Full build passes with `DOTEST=ON`; no Barrier child binary is built or installed.
- Windows deskmesh backend cross-compiles cleanly with MinGW-w64 12.3.0
  (`x86_64-w64-mingw32-g++-posix`, `-Wall -Wextra -Wpedantic`); this is a
  build-confidence check, not a substitute for the MSVC build and real-machine
  acceptance.

Still required before release:

- T10: Windows build and real-machine acceptance of the deskmesh Win32 backend.
  Checklist and evidence requirements: [barrier-replacement-windows.md](barrier-replacement-windows.md).
- T12: two-machine interoperability matrix (new ↔ old Barrier 1.6, direct and
  tunnel, keyboard/mouse/clipboard). See
  [barrier-replacement-acceptance.md](barrier-replacement-acceptance.md).
- T13: replace this section's pending performance data with measured before/after
  numbers.

## 8. Performance and Stability Measurement Plan

The old process-based implementation is no longer built in this tree, so a fair
before/after comparison needs a retained old package or binary. Measure both builds
on the same two machines and network:

| Metric | Method |
|---|---|
| Idle CPU | 30-minute idle session, average CPU time of all dde-cooperation processes |
| Memory | RSS of the cooperation process (old: GUI + two children) |
| Input latency | Timestamp a key/pointer event at capture and at injection; report p50/p95 over 1000 events |
| Clipboard latency | 1 MiB text copy-to-remote-available, 20 repetitions |
| Edge switch time | Pointer crossing to first remote event, 50 repetitions |
| Stability | 8-hour session with periodic input/clipboard, count disconnects and leaked grabs |
| Reconnect | Kill the tunnel/network 20 times; verify clean `CBYE`/socket teardown and recovery |

Record process count and RSS as the primary structural gain: the replacement runs one
process instead of the GUI plus `barriers`/`barrierc` children, and removes Qt signal
marshalling plus pipe/socket forwarding between them.

Helper scripts:

- `scripts/acceptance/collect-evidence.sh` / `.ps1` capture machine, display,
  process, certificate/trust and log evidence for each matrix row.
- `scripts/acceptance/monitor-session.sh` / `.ps1` sample process count, CPU and
  RSS during idle/soak sessions and flag any `barriers`/`barrierc` child process.

## 9. Known Limitations

- Barrier Protocol 1.6 only. Old peers must be upgraded.
- No plaintext mode and no `--disable-crypto` equivalent.
- Linux input/clipboard support currently depends on X11. Wayland sessions have no
  capture/injection backend yet; a null backend is selected rather than silently
  injecting nowhere.
- Windows support is compiled from source but still needs the T10 real-machine
  acceptance. UIPI prevents injection into higher-integrity windows; coordinates
  follow the process DPI view. Windows key injection uses a US-layout virtual-key
  table, so non-US layouts can map shifted/punctuation keys differently.
- One client per server session.
- Barrier drag/drop file messages are intentionally ignored; DTP2 remains the file
  transfer path.
- macOS sources are retained in deskmesh but are outside this replacement's
  acceptance scope.
