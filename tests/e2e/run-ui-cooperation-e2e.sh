#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: GPL-3.0-or-later
#
# True UI-level cross-machine cooperation + file-transfer E2E.
#
# Unlike run-cooperation-e2e.sh (which drives real protocol/session/backend
# objects headlessly), this script launches the real dde-cooperation GUI on
# two hosts under private Xvfb displays and operates both application windows
# via X11 automation:
#   1. dismiss the first-run feature dialog on both apps;
#   2. type the target IP into the requester search box and press Enter;
#   3. click Accept in the target's IP Direct Connection confirmation dialog;
#   4. hover the discovered device row and click Connect in the requester;
#   5. accept the target's collaboration request notification action;
#   6. verify clipboard sharing both ways with xclip;
#   7. drive the requester pointer through its right screen edge with direct
#      XTest input, verify remote cursor/key/button injection via a focused
#      xev window, then return through the edge;
#   8. click Disconnect in the requester, verify the session tears down, click
#      Connect again and verify trusted reconnect without another IP direct
#      prompt;
#   9. click the target's "Send files" button, choose a file through the real
#      file dialog, accept the receiver's transfer notification action, and
#      verify the received file content;
#  10. click the requester's "Send files" button, choose a local file through
#      the real file dialog, accept the receiver's notification on the target,
#      and verify the file content on the target.
#
# The incoming-consent UI on the desktop is an org.freedesktop.Notifications
# bubble. Isolated Xvfb has no desktop shell, so mock_notifications.py serves
# that D-Bus interface on each endpoint's private session bus and the script
# invokes the same ActionInvoked signal a user click would emit.
#
# Usage:
#   E2E_SSH_PASS=... tests/e2e/run-ui-cooperation-e2e.sh --remote USER@HOST [options]
#
# Options:
#   --remote USER@HOST     Remote app host (GUI target; file transfer is
#                          verified in both directions). Both hosts must have
#                          no other running dde-cooperation instance
#                          (single-instance socket).
#   --local-app PATH       Local requester/receiver app binary.
#   --remote-app PATH      Remote app binary (default /usr/bin/dde-cooperation).
#   --remote-ip IP         Override remote IPv4 address used in the search box.
#   --workdir DIR          Artifact directory (default ~/tmp/ui-cooperation-e2e-*).
#   --keep-remote          Keep the remote temporary directory after a pass.
#   --help                 Show this help.
#
# Environment:
#   E2E_SSH_PASS           Password for ssh/scp (uses sshpass -e when set).
#   E2E_REMOTE_IP          Same as --remote-ip.
#   E2E_SSH_EXTRA_OPTS     Extra options appended to ssh/scp commands.
#
# Requirements:
#   Local+remote: Xvfb, xdotool, xclip, scrot, dbus-daemon, gdbus, python3
#   with python3-dbus + python3-gi; remote additionally xev. Both endpoints
#   must run a build that contains the current cross-process file-transfer
#   token parsing fix (the script tests file transfer in both directions).
#   The local app is launched with a minimal environment like the remote SSH
#   session so Qt uses its plain file dialog instead of the DDE native dialog
#   helper (which needs a dde-file-manager D-Bus service absent on the
#   private test bus).
#   The script temporarily sets local/remote cooperation.transfer.mode=1
#   and local/remote cooperation.ipdirect.mode=0 in the real DConfig service
#   and restores the previous values in its EXIT/INT/TERM cleanup.
#
# Exit codes:
#   0  E2E-PASS
#   1  E2E-FAIL
#   2  E2E-SKIP (preflight/environment problem)

set -u -o pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"
MOCK_SCRIPT="$SCRIPT_DIR/mock_notifications.py"
INPUT_DRIVER="$SCRIPT_DIR/x11_input_driver.py"

MODE=""
REMOTE=""
LOCAL_APP=""
REMOTE_APP="/usr/bin/dde-cooperation"
WORKDIR=""
REMOTE_IP_OVERRIDE="${E2E_REMOTE_IP:-}"
KEEP_REMOTE=0
SSH_PASS="${E2E_SSH_PASS:-}"
SSH_EXTRA_OPTS="${E2E_SSH_EXTRA_OPTS:-}"
RESOLUTION="1280x900"

TARGET_IP=""
RUN=""
RWORK=""
STAMP="$(date +%Y%m%d-%H%M%S)-$$"
TAG="$(date +%H%M%S)-$$"
REMOTE_READY=0
REMOTE_DONE_OK=0
CLEANUP_DONE=0

LDISPLAY=""
RDISPLAY=""
LBUS=""
RBUS=""
LMAIN=""
RMAIN=""
LOCAL_XVFB_PID=""
LOCAL_MOCK_PID=""
LOCAL_BUS_PID=""
LOCAL_APP_PID=""
LOCAL_PIDS=()

LOCAL_TRANSFER_ORIG=""
LOCAL_IPDIRECT_ORIG=""
REMOTE_TRANSFER_ORIG=""
REMOTE_IPDIRECT_ORIG=""

usage()
{
    sed -n '4,60p' "$0" | sed 's/^# \{0,1\}//'
}

die_usage()
{
    echo "E2E-SKIP: $*" >&2
    exit 2
}

fail_preflight()
{
    echo "E2E-SKIP: $*" >&2
    exit 2
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --remote)
            [[ $# -ge 2 ]] || die_usage "--remote requires USER@HOST"
            MODE="remote"; REMOTE="$2"; shift 2 ;;
        --local-app)
            [[ $# -ge 2 ]] || die_usage "--local-app requires a path"
            LOCAL_APP="$2"; shift 2 ;;
        --remote-app)
            [[ $# -ge 2 ]] || die_usage "--remote-app requires a path"
            REMOTE_APP="$2"; shift 2 ;;
        --remote-ip)
            [[ $# -ge 2 ]] || die_usage "--remote-ip requires an address"
            REMOTE_IP_OVERRIDE="$2"; shift 2 ;;
        --workdir)
            [[ $# -ge 2 ]] || die_usage "--workdir requires a path"
            WORKDIR="$2"; shift 2 ;;
        --keep-remote)
            KEEP_REMOTE=1; shift ;;
        -h|--help)
            usage; exit 0 ;;
        --local)
            echo "E2E-SKIP: UI E2E requires two hosts because dde-cooperation enforces a host-wide single-instance socket; use --remote USER@HOST" >&2
            exit 2 ;;
        *)
            echo "E2E-SKIP: unknown argument: $1" >&2; exit 2 ;;
    esac
done

[[ "$MODE" == "remote" ]] || die_usage "--remote USER@HOST is required for UI E2E"
[[ "$REMOTE" == *@* && -n "${REMOTE#*@}" && -n "${REMOTE%@*}" ]] || die_usage "--remote must be USER@HOST"

if [[ -z "$LOCAL_APP" ]]; then
    for cand in \
        "$REPO_DIR/build-rmcompat/src/apps/dde-cooperation/dde-cooperation" \
        "$REPO_DIR/build/src/apps/dde-cooperation/dde-cooperation" \
        "/usr/bin/dde-cooperation"; do
        if [[ -x "$cand" ]]; then LOCAL_APP="$cand"; break; fi
    done
fi
[[ -n "$LOCAL_APP" && -x "$LOCAL_APP" ]] || fail_preflight "local application binary not found/executable (pass --local-app): ${LOCAL_APP:-<unset>}"
[[ -x "$MOCK_SCRIPT" ]] || fail_preflight "missing helper: $MOCK_SCRIPT"
[[ -x "$INPUT_DRIVER" ]] || fail_preflight "missing helper: $INPUT_DRIVER"

for tool in timeout grep sed awk cat mkdir rm kill sha256sum scrot Xvfb xdotool xclip \
            dbus-daemon gdbus dde-dconfig python3 ssh scp find tr; do
    command -v "$tool" >/dev/null 2>&1 || fail_preflight "missing required local tool: $tool"
done
if [[ -n "$SSH_PASS" ]]; then
    command -v sshpass >/dev/null 2>&1 || fail_preflight "E2E_SSH_PASS is set but sshpass is missing"
fi
python3 -c 'import dbus, gi; from gi.repository import GLib' >/dev/null 2>&1 \
    || fail_preflight "local python3 lacks python3-dbus/python3-gi"

if [[ -z "$WORKDIR" ]]; then
    WORKDIR="$HOME/tmp/ui-cooperation-e2e-$STAMP"
fi
mkdir -p "$WORKDIR" || fail_preflight "cannot create workdir: $WORKDIR"
WORKDIR="$(cd "$WORKDIR" && pwd)"
RUN="$WORKDIR/run-$STAMP"
mkdir -p "$RUN/home/Downloads" "$RUN/xdg-config" "$RUN/xdg-cache" "$RUN/xdg-data" \
         "$RUN/runtime" "$RUN/shots" "$RUN/payload" || fail_preflight "cannot create run dir: $RUN"
chmod 700 "$RUN/runtime"

ssh_run()
{
    if [[ -n "$SSH_PASS" ]]; then
        SSHPASS="$SSH_PASS" sshpass -e ssh -o ConnectTimeout=10 -o LogLevel=ERROR \
            -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null \
            $SSH_EXTRA_OPTS "$REMOTE" "$@"
    else
        ssh -o BatchMode=yes -o ConnectTimeout=10 -o LogLevel=ERROR $SSH_EXTRA_OPTS "$REMOTE" "$@"
    fi
}

scp_run()
{
    if [[ -n "$SSH_PASS" ]]; then
        SSHPASS="$SSH_PASS" sshpass -e scp -o ConnectTimeout=10 -o LogLevel=ERROR \
            -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null \
            $SSH_EXTRA_OPTS "$@"
    else
        scp -o BatchMode=yes -o ConnectTimeout=10 -o LogLevel=ERROR $SSH_EXTRA_OPTS "$@"
    fi
}

kill_local_pids()
{
    local pid
    for pid in "${LOCAL_PIDS[@]:-}"; do
        [[ -n "$pid" ]] || continue
        kill -TERM "$pid" 2>/dev/null || true
    done
    sleep 0.2
    for pid in "${LOCAL_PIDS[@]:-}"; do
        [[ -n "$pid" ]] || continue
        kill -KILL "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    done
    LOCAL_PIDS=()
}

kill_remote_pids()
{
    [[ "$REMOTE_READY" -eq 1 ]] || return 0
    ssh_run "for f in app.pid xev.pid xclip.pid mock.pid bus.pid xvfb.pid; do
        if [ -f '$RWORK/'\$f ]; then kill -TERM \$(cat '$RWORK/'\$f) 2>/dev/null || true; fi
    done; sleep 0.2; for f in app.pid xev.pid xclip.pid mock.pid bus.pid xvfb.pid; do
        if [ -f '$RWORK/'\$f ]; then kill -KILL \$(cat '$RWORK/'\$f) 2>/dev/null || true; fi
    done" >/dev/null 2>&1 || true
}

restore_dconfig()
{
    if [[ -n "$LOCAL_TRANSFER_ORIG" ]]; then
        dde_dconfig_set_local "cooperation.transfer.mode" "$LOCAL_TRANSFER_ORIG" || true
    fi
    if [[ -n "$LOCAL_IPDIRECT_ORIG" ]]; then
        dde_dconfig_set_local "cooperation.ipdirect.mode" "$LOCAL_IPDIRECT_ORIG" || true
    fi
    if [[ -n "$REMOTE_TRANSFER_ORIG" && "$REMOTE_READY" -eq 1 ]]; then
        dde_dconfig_set_remote "cooperation.transfer.mode" "$REMOTE_TRANSFER_ORIG" || true
    fi
    if [[ -n "$REMOTE_IPDIRECT_ORIG" && "$REMOTE_READY" -eq 1 ]]; then
        dde_dconfig_set_remote "cooperation.ipdirect.mode" "$REMOTE_IPDIRECT_ORIG" || true
    fi
}

cleanup()
{
    [[ "$CLEANUP_DONE" -eq 1 ]] && return
    CLEANUP_DONE=1
    kill_local_pids
    kill_remote_pids
    restore_dconfig
    if [[ "$REMOTE_READY" -eq 1 && "$REMOTE_DONE_OK" -eq 1 && "$KEEP_REMOTE" -eq 0 ]]; then
        ssh_run "find '$RWORK' -depth -delete" >/dev/null 2>&1 || true
    fi
}

trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

dde_dconfig_get_local()
{
    timeout 8 dde-dconfig get -a org.deepin.dde.cooperation \
        -r org.deepin.dde.cooperation -k "$1" 2>/dev/null \
        | tr -d '"\r\n' | tail -c 64
}

dde_dconfig_set_local()
{
    timeout 8 dde-dconfig set -a org.deepin.dde.cooperation \
        -r org.deepin.dde.cooperation -k "$1" -v "$2" >/dev/null 2>&1
}

dde_dconfig_get_remote()
{
    ssh_run "dde-dconfig get -a org.deepin.dde.cooperation -r org.deepin.dde.cooperation -k '$1' 2>/dev/null" 2>/dev/null \
        | tr -d '"\r\n' | tail -c 64
}

dde_dconfig_set_remote()
{
    ssh_run "dde-dconfig set -a org.deepin.dde.cooperation -r org.deepin.dde.cooperation -k '$1' -v '$2' >/dev/null 2>&1" >/dev/null 2>&1
}

# Preflight remote environment and copy helper scripts.
if ! ssh_run "true" >/dev/null 2>&1; then
    fail_preflight "cannot connect to remote $REMOTE (set E2E_SSH_PASS or ssh key)"
fi
for tool in Xvfb xdotool xclip xev scrot dbus-daemon gdbus python3 sha256sum find mkdir; do
    if ! ssh_run "command -v $tool >/dev/null 2>&1"; then
        fail_preflight "missing required remote tool: $tool"
    fi
done
if ! ssh_run "python3 -c 'import dbus, gi; from gi.repository import GLib' >/dev/null 2>&1"; then
    fail_preflight "remote python3 lacks python3-dbus/python3-gi"
fi
if ! ssh_run "test -x '$REMOTE_APP'"; then
    fail_preflight "remote application binary not found/executable: $REMOTE_APP"
fi
if [[ -z "$REMOTE_IP_OVERRIDE" ]]; then
    TARGET_IP="${REMOTE#*@}"
else
    TARGET_IP="$REMOTE_IP_OVERRIDE"
fi
if ! [[ "$TARGET_IP" =~ ^[0-9]{1,3}(\.[0-9]{1,3}){3}$ ]]; then
    fail_preflight "remote host must be an IPv4 address (or pass --remote-ip): '$TARGET_IP'"
fi

if pgrep -x dde-cooperation >/dev/null 2>&1; then
    fail_preflight "a dde-cooperation process is already running on this host; UI E2E needs a free single-instance slot"
fi
if ssh_run "pgrep -x dde-cooperation >/dev/null 2>&1"; then
    fail_preflight "a dde-cooperation process is already running on $REMOTE; left untouched"
fi

REMOTE_HOME="$(ssh_run 'printf %s "$HOME"' 2>/dev/null | tr -d '\r\n')"
[[ -n "$REMOTE_HOME" ]] || fail_preflight "cannot determine remote home directory"
RWORK="$REMOTE_HOME/tmp/ui-cooperation-e2e-$STAMP-remote"
if ! ssh_run "mkdir -p '$RWORK/home/Downloads' '$RWORK/xdg-config' '$RWORK/xdg-cache' '$RWORK/xdg-data' '$RWORK/runtime' '$RWORK/shots' && chmod 700 '$RWORK/runtime'" >/dev/null 2>&1; then
    fail_preflight "cannot create remote workdir $RWORK"
fi
REMOTE_READY=1
if ! scp_run "$MOCK_SCRIPT" "$INPUT_DRIVER" "$REMOTE:$RWORK/" >/dev/null 2>&1; then
    fail_preflight "failed to copy helper scripts to $REMOTE"
fi
if ! ssh_run "chmod +x '$RWORK/mock_notifications.py' '$RWORK/x11_input_driver.py'" >/dev/null 2>&1; then
    fail_preflight "cannot chmod remote helpers"
fi

# Save and set DConfig test preconditions. The local receiver advertises
# "only connected peers may send files" so the remote sender shows the Send
# files button; IP direct consent must be allowed on both endpoints.
LOCAL_TRANSFER_ORIG="$(dde_dconfig_get_local "cooperation.transfer.mode")"
LOCAL_IPDIRECT_ORIG="$(dde_dconfig_get_local "cooperation.ipdirect.mode")"
REMOTE_TRANSFER_ORIG="$(dde_dconfig_get_remote "cooperation.transfer.mode")"
REMOTE_IPDIRECT_ORIG="$(dde_dconfig_get_remote "cooperation.ipdirect.mode")"
if [[ -z "$LOCAL_TRANSFER_ORIG" || -z "$REMOTE_TRANSFER_ORIG" ]]; then
    fail_preflight "cannot read DConfig cooperation.transfer.mode (local=$LOCAL_TRANSFER_ORIG remote=$REMOTE_TRANSFER_ORIG)"
fi
dde_dconfig_set_local "cooperation.transfer.mode" "1" || fail_preflight "cannot set local transfer mode"
dde_dconfig_set_remote "cooperation.transfer.mode" "1" || fail_preflight "cannot set remote transfer mode"
if [[ -n "$LOCAL_IPDIRECT_ORIG" ]]; then
    dde_dconfig_set_local "cooperation.ipdirect.mode" "0" || fail_preflight "cannot set local IP direct mode"
fi
if [[ -n "$REMOTE_IPDIRECT_ORIG" ]]; then
    dde_dconfig_set_remote "cooperation.ipdirect.mode" "0" || fail_preflight "cannot set remote IP direct mode"
fi
[[ "$(dde_dconfig_get_local "cooperation.transfer.mode")" == "1" ]] \
    || fail_preflight "local DConfig transfer mode did not become 1"
[[ "$(dde_dconfig_get_remote "cooperation.transfer.mode")" == "1" ]] \
    || fail_preflight "remote DConfig transfer mode did not become 1"
if [[ -n "$LOCAL_IPDIRECT_ORIG" && "$(dde_dconfig_get_local "cooperation.ipdirect.mode")" != "0" ]]; then
    fail_preflight "local DConfig IP direct mode did not become 0"
fi
if [[ -n "$REMOTE_IPDIRECT_ORIG" && "$(dde_dconfig_get_remote "cooperation.ipdirect.mode")" != "0" ]]; then
    fail_preflight "remote DConfig IP direct mode did not become 0"
fi

echo "UI E2E setup: remote=$REMOTE target_ip=$TARGET_IP local_app=$LOCAL_APP remote_app=$REMOTE_APP"

fail_step()
{
    echo "E2E-FAIL: $*" >&2
    if [[ -n "$RUN" && -f "$RUN/local-app.log" ]]; then
        echo "--- local app log (tail) ---" >&2
        tail -n 25 "$RUN/local-app.log" >&2 || true
    fi
    if [[ "$REMOTE_READY" -eq 1 ]]; then
        echo "--- remote app log (tail) ---" >&2
        ssh_run "tail -n 25 '$RWORK/app.log' 2>/dev/null" >&2 || true
    fi
    exit 1
}

local_win_id()
{
    DISPLAY=":$LDISPLAY" xwininfo -root -tree 2>/dev/null \
        | awk -v g="$1+" 'index($0,g){print $1; exit}'
}

remote_win_id()
{
    ssh_run "DISPLAY=:$RDISPLAY xwininfo -root -tree 2>/dev/null | grep -F '$1+' | head -1 | awk '{print \$1}'" 2>/dev/null \
        | tr -d '\r\n'
}

wait_local_win()
{
    local geometry="$1" timeout_tenths="${2:-200}" i id
    for ((i = 0; i < timeout_tenths; ++i)); do
        id="$(local_win_id "$geometry")"
        if [[ -n "$id" ]]; then echo "$id"; return 0; fi
        sleep 0.1
    done
    return 1
}

wait_remote_win()
{
    local geometry="$1" timeout_tenths="${2:-200}" i id
    for ((i = 0; i < timeout_tenths; ++i)); do
        id="$(remote_win_id "$geometry")"
        if [[ -n "$id" ]]; then echo "$id"; return 0; fi
        sleep 0.1
    done
    return 1
}

wait_local_log()
{
    local pattern="$1" timeout_tenths="${2:-150}" i
    for ((i = 0; i < timeout_tenths; ++i)); do
        if grep -qi -- "$pattern" "$RUN/local-app.log" 2>/dev/null; then
            return 0
        fi
        sleep 0.1
    done
    return 1
}

wait_remote_log()
{
    local pattern="$1" timeout_tenths="${2:-150}" i
    for ((i = 0; i < timeout_tenths; ++i)); do
        if ssh_run "grep -qi -- '$pattern' '$RWORK/app.log' 2>/dev/null"; then
            return 0
        fi
        sleep 0.15
    done
    return 1
}

dismiss_local_feature()
{
    local fid i
    fid="$(local_win_id "820x620")"
    [[ -n "$fid" ]] || return 0
    DISPLAY=":$LDISPLAY" xdotool windowfocus "$fid" 2>/dev/null || true
    sleep 0.1
    DISPLAY=":$LDISPLAY" xdotool key Escape 2>/dev/null || true
    for ((i = 0; i < 15; ++i)); do
        [[ -z "$(local_win_id "820x620")" ]] && return 0
        sleep 0.1
    done
    DISPLAY=":$LDISPLAY" xdotool mousemove --window "$fid" 628 117 click 1 2>/dev/null || true
    for ((i = 0; i < 15; ++i)); do
        [[ -z "$(local_win_id "820x620")" ]] && return 0
        sleep 0.1
    done
    return 1
}

dismiss_remote_feature()
{
    local fid i
    fid="$(remote_win_id "820x620")"
    [[ -n "$fid" ]] || return 0
    ssh_run "DISPLAY=:$RDISPLAY xdotool windowfocus '$fid' 2>/dev/null || true; sleep 0.1; DISPLAY=:$RDISPLAY xdotool key Escape 2>/dev/null || true" >/dev/null 2>&1 || true
    for ((i = 0; i < 15; ++i)); do
        [[ -z "$(remote_win_id "820x620")" ]] && return 0
        sleep 0.1
    done
    ssh_run "DISPLAY=:$RDISPLAY xdotool mousemove --window '$fid' 628 117 click 1 2>/dev/null || true" >/dev/null 2>&1 || true
    for ((i = 0; i < 15; ++i)); do
        [[ -z "$(remote_win_id "820x620")" ]] && return 0
        sleep 0.1
    done
    return 1
}

start_local_xvfb()
{
    local attempt n pid i
    for attempt in $(seq 1 30); do
        n=$((200 + RANDOM % 600))
        [[ -e "/tmp/.X${n}-lock" || -e "/tmp/.X11-unix/X${n}" ]] && continue
        Xvfb ":$n" -screen 0 "${RESOLUTION}x24" -nolisten tcp -ac >"$RUN/local-xvfb.log" 2>&1 &
        pid=$!
        for ((i = 0; i < 30; ++i)); do
            if DISPLAY=":$n" xdotool getdisplaygeometry >/dev/null 2>&1; then
                LDISPLAY="$n"
                LOCAL_XVFB_PID="$pid"
                LOCAL_PIDS+=("$pid")
                return 0
            fi
            kill -0 "$pid" 2>/dev/null || break
            sleep 0.05
        done
        kill -KILL "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    done
    return 1
}

start_remote_xvfb()
{
    local attempt n pid i
    for attempt in $(seq 1 30); do
        n=$((200 + RANDOM % 600))
        if ssh_run "test -e /tmp/.X${n}-lock || test -e /tmp/.X11-unix/X${n}" >/dev/null 2>&1; then
            continue
        fi
        if ! ssh_run "nohup Xvfb :$n -screen 0 ${RESOLUTION}x24 -nolisten tcp -ac >'$RWORK/xvfb.log' 2>&1 </dev/null & echo \$! > '$RWORK/xvfb.pid'" >/dev/null 2>&1; then
            continue
        fi
        pid="$(ssh_run "cat '$RWORK/xvfb.pid' 2>/dev/null" | tr -d '[:space:]')"
        for ((i = 0; i < 30; ++i)); do
            if ssh_run "DISPLAY=:$n xdotool getdisplaygeometry >/dev/null 2>&1"; then
                RDISPLAY="$n"
                return 0
            fi
            if [[ -n "$pid" ]] && ! ssh_run "kill -0 '$pid' 2>/dev/null"; then
                break
            fi
            sleep 0.05
        done
        [[ -n "$pid" ]] && ssh_run "kill -KILL '$pid' 2>/dev/null || true" >/dev/null 2>&1 || true
    done
    return 1
}

remote_clip_set()
{
    local value="$1"
    ssh_run "nohup sh -c \"printf '%s' '$value' | DISPLAY=:$RDISPLAY xclip -selection clipboard -i\" >'$RWORK/xclip.log' 2>&1 </dev/null & echo \$! > '$RWORK/xclip.pid'" >/dev/null 2>&1
}

local_clip_set()
{
    local value="$1"
    ( printf '%s' "$value" | DISPLAY=":$LDISPLAY" xclip -selection clipboard -i >"$RUN/xclip.log" 2>&1 & )
}

wait_local_clip()
{
    local expected="$1" i value
    for ((i = 0; i < 80; ++i)); do
        value="$(DISPLAY=":$LDISPLAY" timeout 1 xclip -selection clipboard -o 2>/dev/null | tr -d '\r\n')"
        [[ "$value" == "$expected" ]] && return 0
        sleep 0.1
    done
    return 1
}

wait_remote_clip()
{
    local expected="$1" i value
    for ((i = 0; i < 80; ++i)); do
        value="$(ssh_run "DISPLAY=:$RDISPLAY timeout 1 xclip -selection clipboard -o 2>/dev/null" 2>/dev/null | tr -d '\r\n')"
        [[ "$value" == "$expected" ]] && return 0
        sleep 0.1
    done
    return 1
}

remote_pointer_field()
{
    local field="$1"
    ssh_run "DISPLAY=:$RDISPLAY xdotool getmouselocation --shell 2>/dev/null" 2>/dev/null \
        | tr -d '\r' | sed -n "s/^${field}=\\([-0-9]*\\).*/\\1/p" | head -1
}

remote_visible_ids()
{
    ssh_run "DISPLAY=:$RDISPLAY xwininfo -root -tree 2>/dev/null | sed -n 's/^ *\\(0x[0-9a-f][0-9a-f]*\\) .* [0-9][0-9]*x[0-9][0-9]*+.*/\\1/p'" 2>/dev/null \
        | tr -d '\r'
}

local_visible_ids()
{
    DISPLAY=":$LDISPLAY" xwininfo -root -tree 2>/dev/null \
        | sed -n 's/^ *\(0x[0-9a-f][0-9a-f]*\) .* [0-9][0-9]*x[0-9][0-9]*+.*/\1/p'
}

local_shot()
{
    DISPLAY=":$LDISPLAY" scrot "$RUN/shots/$1.png" >/dev/null 2>&1 || true
}

remote_shot()
{
    ssh_run "DISPLAY=:$RDISPLAY scrot '$RWORK/shots/$1.png'" >/dev/null 2>&1 || true
    scp_run "$REMOTE:$RWORK/shots/$1.png" "$RUN/shots/$1.png" >/dev/null 2>&1 || true
}

# ---------------------------------------------------------------------------
# 1. Start isolated session buses, mock notification services, Xvfb and apps.
# ---------------------------------------------------------------------------
# Run a private copy of dbus-daemon: the system binary is protected by the
# platform security module and cannot be signalled by the test cleanup, while
# a private copy exits cleanly when its owning script terminates it.
cp "$(command -v dbus-daemon)" "$RUN/dbus-daemon"
chmod +x "$RUN/dbus-daemon"
"$RUN/dbus-daemon" --session --nofork --nopidfile --print-address=1 >"$RUN/local-bus.info" 2>"$RUN/local-bus.log" &
LOCAL_BUS_PID=$!
LOCAL_PIDS+=("$LOCAL_BUS_PID")
LBUS=""
for ((i = 0; i < 30; ++i)); do
    LBUS="$(sed -n '1p' "$RUN/local-bus.info" 2>/dev/null | tr -d '\r\n')"
    [[ -n "$LBUS" ]] && break
    sleep 0.05
done
[[ -n "$LBUS" ]] || fail_step "cannot start local private session bus"
DBUS_SESSION_BUS_ADDRESS="$LBUS" python3 "$MOCK_SCRIPT" "$RUN/notifications.jsonl" >"$RUN/mock.log" 2>&1 &
LOCAL_MOCK_PID=$!
LOCAL_PIDS+=("$LOCAL_MOCK_PID")

start_local_xvfb || fail_step "cannot start local Xvfb"

ssh_run "cp /usr/bin/dbus-daemon '$RWORK/dbus-daemon' && chmod +x '$RWORK/dbus-daemon'" >/dev/null 2>&1 \
    || fail_step "cannot prepare remote private dbus-daemon"
ssh_run "nohup '$RWORK/dbus-daemon' --session --nofork --nopidfile --print-address=1 >'$RWORK/bus.info' 2>'$RWORK/bus.log' </dev/null & echo \$! > '$RWORK/bus.pid'" >/dev/null 2>&1 \
    || fail_step "cannot start remote private session bus"
RBUS=""
for ((i = 0; i < 30; ++i)); do
    RBUS="$(ssh_run "sed -n '1p' '$RWORK/bus.info' 2>/dev/null" 2>/dev/null | tr -d '\r\n')"
    [[ -n "$RBUS" ]] && break
    sleep 0.05
done
[[ -n "$RBUS" ]] || fail_step "cannot read remote bus address"
ssh_run "DBUS_SESSION_BUS_ADDRESS='$RBUS' nohup python3 '$RWORK/mock_notifications.py' '$RWORK/notifications.jsonl' >'$RWORK/mock.log' 2>&1 </dev/null & echo \$! > '$RWORK/mock.pid'" >/dev/null 2>&1 \
    || fail_step "cannot start remote mock notification service"
for ((i = 0; i < 20; ++i)); do
    ssh_run "grep -q '\"kind\": \"ready\"' '$RWORK/notifications.jsonl' 2>/dev/null" && break
    sleep 0.1
done
ssh_run "grep -q '\"kind\": \"ready\"' '$RWORK/notifications.jsonl' 2>/dev/null" \
    || fail_step "remote mock notification service did not start"

start_remote_xvfb || fail_step "cannot start remote Xvfb"

# Start with a clean environment like the remote SSH session. Inheriting the
# developer desktop's XDG_CURRENT_DESKTOP=DDE makes Qt load the DDE native file
# dialog helper, which expects a dde-file-manager DBus service that does not
# exist on the private test bus; the plain Qt dialog used on the remote host
# works under bare Xvfb without a file manager.
env -i PATH="$PATH" LANG="${LANG:-C.UTF-8}" HOME="$RUN/home" USER="${USER:-$(id -un)}" \
    DISPLAY=":$LDISPLAY" DESKMESH_BACKEND=x11 \
    XDG_CONFIG_HOME="$RUN/xdg-config" XDG_CACHE_HOME="$RUN/xdg-cache" \
    XDG_DATA_HOME="$RUN/xdg-data" XDG_RUNTIME_DIR="$RUN/runtime" \
    DBUS_SESSION_BUS_ADDRESS="$LBUS" QT_QPA_PLATFORM=xcb \
    "$LOCAL_APP" >"$RUN/local-app.log" 2>&1 &
LOCAL_APP_PID=$!
LOCAL_PIDS+=("$LOCAL_APP_PID")

ssh_run "HOME='$RWORK/home' DISPLAY=':$RDISPLAY' DESKMESH_BACKEND=x11 XDG_CONFIG_HOME='$RWORK/xdg-config' XDG_CACHE_HOME='$RWORK/xdg-cache' XDG_DATA_HOME='$RWORK/xdg-data' XDG_RUNTIME_DIR='$RWORK/runtime' DBUS_SESSION_BUS_ADDRESS='$RBUS' QT_QPA_PLATFORM=xcb nohup '$REMOTE_APP' >'$RWORK/app.log' 2>&1 </dev/null & echo \$! > '$RWORK/app.pid'" >/dev/null 2>&1 \
    || fail_step "cannot launch remote application"

echo "Waiting for both application main windows..."
LMAIN="$(wait_local_win "500x630" 200)" || fail_step "local application main window did not appear"
RMAIN="$(wait_remote_win "500x630" 200)" || fail_step "remote application main window did not appear"
sleep 0.4

# ---------------------------------------------------------------------------
# 2. UI flow: dismiss feature tips, search remote IP, accept IP direct prompt.
# ---------------------------------------------------------------------------
dismiss_local_feature || fail_step "could not dismiss local first-run feature dialog"
dismiss_remote_feature || fail_step "could not dismiss remote first-run feature dialog"
sleep 0.2
local_shot "01-local-main"
remote_shot "01-remote-main"

echo "Searching target IP $TARGET_IP in local UI..."
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 250 83 click 1
sleep 0.15
DISPLAY=":$LDISPLAY" xdotool type --delay 20 "$TARGET_IP"
sleep 0.15
DISPLAY=":$LDISPLAY" xdotool key Return

RPW="$(wait_remote_win "400x300" 100)" || fail_step "remote IP Direct prompt dialog did not appear"
LW="$(wait_local_win "400x300" 50)" || fail_step "local IP Direct waiting dialog did not appear"
remote_shot "02-remote-ip-direct-prompt"
echo "Clicking Accept in remote IP Direct prompt ($RPW)..."
ssh_run "DISPLAY=:$RDISPLAY xdotool mousemove --window '$RPW' 296 273 click 1" >/dev/null 2>&1 \
    || fail_step "failed to click remote IP Direct Accept button"

wait_local_log "Added1devices successfully" 150 \
    || fail_step "device row was not added to the local UI after IP direct confirmation"
sleep 0.4

echo "Hovering device row and clicking Connect in local UI..."
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 430 374
sleep 0.25
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 464 374
sleep 0.15
DISPLAY=":$LDISPLAY" xdotool click 1
local_shot "03-local-connect-wait"

RNID=""
for ((i = 0; i < 80; ++i)); do
    RNID="$(ssh_run "python3 '$RWORK/mock_notifications.py' --latest-accept '$RWORK/notifications.jsonl'" 2>/dev/null | tr -d '\r\n')" || RNID=""
    [[ -n "$RNID" ]] && break
    sleep 0.1
done
[[ -n "$RNID" ]] || fail_step "remote share request notification did not appear (send button/connect click failed?)"
echo "Accepting remote share request notification id=$RNID..."
ssh_run "DBUS_SESSION_BUS_ADDRESS='$RBUS' gdbus call --session --dest org.freedesktop.Notifications --object-path /org/freedesktop/Notifications --method org.example.MockNotifications.EmitAction '$RNID' accept >/dev/null" \
    >/dev/null 2>&1 || fail_step "failed to emit remote share accept action"

wait_local_log "cooperation server state:connected" 250 \
    || fail_step "cooperation mesh session did not reach connected state"
sleep 0.4
local_shot "04-local-cooperating"
remote_shot "04-remote-cooperating"

# ---------------------------------------------------------------------------
# 3. Cooperation: clipboard remote -> local, input edge switching, clipboard
#    local -> remote while remote screen is active, then leave remote.
# ---------------------------------------------------------------------------
R2L_PAYLOAD="UI-CLIP-R2L-${TAG}"
L2R_PAYLOAD="UI-CLIP-L2R-${TAG}"

echo "Clipboard: remote -> local..."
remote_clip_set "$R2L_PAYLOAD"
wait_local_clip "$R2L_PAYLOAD" || fail_step "remote clipboard did not propagate to local UI clipboard"

echo "Starting remote xev observer and entering remote screen via right edge..."
ssh_run "DISPLAY=:$RDISPLAY nohup xev -geometry 300x200+20+380 -event keyboard -event button >'$RWORK/xev.log' 2>&1 </dev/null & echo \$! > '$RWORK/xev.pid'" >/dev/null 2>&1 \
    || fail_step "failed to start remote xev observer"
XEV_WID=""
for ((i = 0; i < 50; ++i)); do
    XEV_WID="$(ssh_run "DISPLAY=:$RDISPLAY xdotool search --name 'Event Tester' 2>/dev/null | head -1" 2>/dev/null | tr -d '\r\n')"
    [[ -n "$XEV_WID" ]] && break
    sleep 0.1
done
[[ -n "$XEV_WID" ]] || fail_step "remote xev window did not appear"
ssh_run "DISPLAY=:$RDISPLAY xdotool windowfocus '$XEV_WID'" >/dev/null 2>&1 || fail_step "cannot focus remote xev window"
sleep 0.2

DISPLAY=":$LDISPLAY" python3 "$INPUT_DRIVER" motion 1100 450
sleep 0.15
DISPLAY=":$LDISPLAY" python3 "$INPUT_DRIVER" motion 1240 450
sleep 0.15
DISPLAY=":$LDISPLAY" python3 "$INPUT_DRIVER" motion 1279 450
wait_local_log "entered remote screen" 80 \
    || fail_step "local pointer at right edge did not enter remote screen (deskmesh capture/mesh)"

sleep 0.35
ENTRY_X=""
for ((i = 0; i < 30; ++i)); do
    ENTRY_X="$(remote_pointer_field X)"
    [[ -n "$ENTRY_X" ]] && (( ENTRY_X <= 16 )) && break
    sleep 0.1
done
[[ -n "$ENTRY_X" ]] || fail_step "cannot read remote pointer position after enter"
if (( ENTRY_X > 16 )); then
    fail_step "remote pointer did not move to peer's left edge on enter (X=$ENTRY_X)"
fi

DISPLAY=":$LDISPLAY" python3 "$INPUT_DRIVER" rel 4 0 30 15
AFTER_X=""
for ((i = 0; i < 30; ++i)); do
    AFTER_X="$(remote_pointer_field X)"
    [[ -n "$AFTER_X" ]] && (( AFTER_X >= ENTRY_X + 50 )) && break
    sleep 0.1
done
[[ -n "$AFTER_X" ]] || fail_step "cannot read remote pointer after relative motion"
if (( AFTER_X < ENTRY_X + 50 )); then
    fail_step "remote pointer did not follow forwarded motion (entry X=$ENTRY_X after X=$AFTER_X)"
fi

DISPLAY=":$LDISPLAY" python3 "$INPUT_DRIVER" key 0x61 tap
sleep 0.15
DISPLAY=":$LDISPLAY" python3 "$INPUT_DRIVER" button 1 tap
sleep 0.4
if ! ssh_run "grep -a 'keysym 0x61, a' '$RWORK/xev.log' >/dev/null 2>&1"; then
    fail_step "remote xev did not observe injected key 'a'"
fi
if ! ssh_run "grep -a 'ButtonPress event' '$RWORK/xev.log' >/dev/null 2>&1 && grep -a 'button 1' '$RWORK/xev.log' >/dev/null 2>&1"; then
    fail_step "remote xev did not observe injected mouse button 1"
fi
echo "Input: enter + relative motion ($ENTRY_X -> $AFTER_X) + key 'a' + button 1 verified"

local_shot "05-local-remote-active"
remote_shot "05-remote-xev"

echo "Clipboard: local -> remote while remote screen active..."
local_clip_set "$L2R_PAYLOAD"
wait_remote_clip "$L2R_PAYLOAD" || fail_step "local clipboard did not propagate to remote UI clipboard"

DISPLAY=":$LDISPLAY" python3 "$INPUT_DRIVER" rel -4 0 80 15
wait_local_log "left remote screen" 80 \
    || fail_step "returning through the left edge did not leave remote screen"
sleep 0.2
echo "Edge switch: entered and left remote screen verified"

# ---------------------------------------------------------------------------
# 3b. Disconnect and trusted reconnect through the real UI.
# ---------------------------------------------------------------------------
STOP_COUNT_BEFORE="$(grep -ci "Stopping cooperation service" "$RUN/local-app.log" 2>/dev/null || true)"
CONNECTED_COUNT_BEFORE="$(grep -ci "cooperation server state:connected" "$RUN/local-app.log" 2>/dev/null || true)"
IPDIRECT_COUNT_BEFORE="$(grep -ci "trying IP direct request" "$RUN/local-app.log" 2>/dev/null || true)"
echo "Clicking Disconnect in local UI..."
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 430 374
sleep 0.25
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 427 374
sleep 0.15
DISPLAY=":$LDISPLAY" xdotool click 1
for ((i = 0; i < 80; ++i)); do
    now="$(grep -ci "Stopping cooperation service" "$RUN/local-app.log" 2>/dev/null || true)"
    (( now > STOP_COUNT_BEFORE )) && break
    sleep 0.1
done
now="$(grep -ci "Stopping cooperation service" "$RUN/local-app.log" 2>/dev/null || true)"
(( now > STOP_COUNT_BEFORE )) || fail_step "clicking Disconnect did not stop cooperation service"
wait_remote_log "cooperation client state:closed" 80 \
    || fail_step "remote UI did not tear down its session after disconnect"
sleep 0.5
echo "Disconnect verified; clicking Connect again for trusted reconnect..."
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 430 374
sleep 0.25
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 464 374
sleep 0.15
DISPLAY=":$LDISPLAY" xdotool click 1

RECONNECT_RNID=""
for ((i = 0; i < 100; ++i)); do
    id="$(ssh_run "python3 '$RWORK/mock_notifications.py' --latest-accept '$RWORK/notifications.jsonl'" 2>/dev/null | tr -d '\r\n')" || id=""
    if [[ -n "$id" && "$id" != "$RNID" ]]; then
        RECONNECT_RNID="$id"
        break
    fi
    sleep 0.1
done
[[ -n "$RECONNECT_RNID" ]] || fail_step "no new share request notification after reconnect click"
echo "Accepting reconnect share request notification id=$RECONNECT_RNID..."
ssh_run "DBUS_SESSION_BUS_ADDRESS='$RBUS' gdbus call --session --dest org.freedesktop.Notifications --object-path /org/freedesktop/Notifications --method org.example.MockNotifications.EmitAction '$RECONNECT_RNID' accept >/dev/null" \
    >/dev/null 2>&1 || fail_step "failed to emit reconnect share accept action"
for ((i = 0; i < 250; ++i)); do
    now="$(grep -ci "cooperation server state:connected" "$RUN/local-app.log" 2>/dev/null || true)"
    (( now > CONNECTED_COUNT_BEFORE )) && break
    sleep 0.1
done
now="$(grep -ci "cooperation server state:connected" "$RUN/local-app.log" 2>/dev/null || true)"
(( now > CONNECTED_COUNT_BEFORE )) || fail_step "trusted reconnect did not reach connected state"
IPDIRECT_COUNT_AFTER="$(grep -ci "trying IP direct request" "$RUN/local-app.log" 2>/dev/null || true)"
[[ "$IPDIRECT_COUNT_AFTER" == "$IPDIRECT_COUNT_BEFORE" ]] \
    || fail_step "reconnect unexpectedly fell back to a new IP direct request ($IPDIRECT_COUNT_BEFORE -> $IPDIRECT_COUNT_AFTER)"
RECONNECT_CLIP="UI-RECONNECT-${TAG}"
remote_clip_set "$RECONNECT_CLIP"
wait_local_clip "$RECONNECT_CLIP" || fail_step "clipboard did not work after trusted reconnect"
echo "Trusted reconnect verified (no new IP direct prompt/request, clipboard works)"
local_shot "06-local-reconnected"

# ---------------------------------------------------------------------------
# 4. File transfer through the real UI: remote -> local and local -> remote,
#    each using the real file dialog, receiver notification Accept and hash
#    verification.
# ---------------------------------------------------------------------------
PAYLOAD_NAME="ui-payload-${TAG}.txt"
LOCAL_PAYLOAD="$RUN/payload/$PAYLOAD_NAME"
{
    printf 'coop-ui-e2e payload %s\n' "$TAG"
    for line in $(seq 1 24); do
        printf 'line-%02d-%s\n' "$line" "0123456789abcdef0123456789abcdef"
    done
} >"$LOCAL_PAYLOAD"
PAYLOAD_SHA="$(sha256sum "$LOCAL_PAYLOAD" | awk '{print $1}')"
PAYLOAD_SIZE="$(stat -c %s "$LOCAL_PAYLOAD")"
scp_run "$LOCAL_PAYLOAD" "$REMOTE:$RWORK/$PAYLOAD_NAME" >/dev/null 2>&1 \
    || fail_step "cannot copy file-transfer payload to remote"
REMOTE_PAYLOAD_SHA="$(ssh_run "sha256sum '$RWORK/$PAYLOAD_NAME'" 2>/dev/null | awk '{print $1}')"
[[ "$REMOTE_PAYLOAD_SHA" == "$PAYLOAD_SHA" ]] || fail_step "remote payload copy hash mismatch"

echo "Clicking Send files on remote device row..."
BASELINE_IDS=" $(remote_visible_ids | tr '\n' ' ') "
ssh_run "DISPLAY=:$RDISPLAY xdotool mousemove --window '$RMAIN' 430 374" >/dev/null 2>&1
sleep 0.3
ssh_run "DISPLAY=:$RDISPLAY xdotool mousemove --window '$RMAIN' 464 374" >/dev/null 2>&1
sleep 0.15
ssh_run "DISPLAY=:$RDISPLAY xdotool click 1" >/dev/null 2>&1

FDW=""
for ((i = 0; i < 60; ++i)); do
    for id in $(remote_visible_ids); do
        if [[ "$BASELINE_IDS" != *" $id "* ]]; then
            line="$(ssh_run "DISPLAY=:$RDISPLAY xwininfo -root -tree 2>/dev/null | grep -F '$id ' | head -1" 2>/dev/null | tr -d '\r')"
            state="$(ssh_run "DISPLAY=:$RDISPLAY xwininfo -id '$id' 2>/dev/null | sed -n 's/^ *Map State: //p' | head -1" 2>/dev/null | tr -d '\r')"
            if [[ "$line" == *"跨端协同"* && "$state" == "IsViewable" ]]; then
                FDW="$id"
                break
            fi
        fi
    done
    [[ -n "$FDW" ]] && break
    sleep 0.1
done
[[ -n "$FDW" ]] || fail_step "remote file dialog did not open after clicking Send files"
sleep 0.25
remote_shot "06-remote-file-dialog"

read -r FDW_WIDTH FDW_HEIGHT <<<"$(ssh_run "DISPLAY=:$RDISPLAY xwininfo -id '$FDW' 2>/dev/null | awk '/Width:/{w=\$2} /Height:/{h=\$2} END{print w\" \"h}'" 2>/dev/null | tr -d '\r')"
[[ -n "${FDW_WIDTH:-}" && -n "${FDW_HEIGHT:-}" && "$FDW_WIDTH" -gt 200 && "$FDW_HEIGHT" -gt 150 ]] \
    || fail_step "cannot determine remote file dialog geometry"
FIELD_X=$((FDW_WIDTH / 2))
FIELD_Y=$((FDW_HEIGHT - 68))
echo "Selecting remote payload $RWORK/$PAYLOAD_NAME in file dialog ($FDW ${FDW_WIDTH}x${FDW_HEIGHT})..."
ssh_run "DISPLAY=:$RDISPLAY xdotool mousemove --window '$FDW' $FIELD_X $FIELD_Y click 1" >/dev/null 2>&1
sleep 0.15
ssh_run "DISPLAY=:$RDISPLAY xdotool key --clearmodifiers ctrl+a" >/dev/null 2>&1
ssh_run "DISPLAY=:$RDISPLAY xdotool type --delay 15 '$RWORK/$PAYLOAD_NAME'" >/dev/null 2>&1
sleep 0.2
ssh_run "DISPLAY=:$RDISPLAY xdotool key Return" >/dev/null 2>&1

TNID=""
for ((i = 0; i < 120; ++i)); do
    TNID="$(python3 "$MOCK_SCRIPT" --latest-accept "$RUN/notifications.jsonl" 2>/dev/null)" || TNID=""
    [[ -n "$TNID" ]] && break
    sleep 0.1
done
[[ -n "$TNID" ]] || fail_step "local incoming-file transfer notification did not appear (file dialog selection failed?)"
echo "Accepting local file-transfer notification id=$TNID..."
DBUS_SESSION_BUS_ADDRESS="$LBUS" gdbus call --session --dest org.freedesktop.Notifications \
    --object-path /org/freedesktop/Notifications \
    --method org.example.MockNotifications.EmitAction "$TNID" accept >/dev/null 2>&1 \
    || fail_step "failed to emit local transfer accept action"

RECEIVED=""
for ((i = 0; i < 200; ++i)); do
    RECEIVED="$(find "$RUN/home/Downloads" -type f -name "$PAYLOAD_NAME" 2>/dev/null | head -1)"
    [[ -n "$RECEIVED" ]] && break
    sleep 0.1
done
[[ -n "$RECEIVED" ]] || fail_step "received file did not appear under local Downloads"
RECEIVED_SHA="$(sha256sum "$RECEIVED" | awk '{print $1}')"
RECEIVED_SIZE="$(stat -c %s "$RECEIVED")"
[[ "$RECEIVED_SHA" == "$PAYLOAD_SHA" ]] || fail_step "received file sha256 mismatch (expected $PAYLOAD_SHA got $RECEIVED_SHA)"
[[ "$RECEIVED_SIZE" == "$PAYLOAD_SIZE" ]] || fail_step "received file size mismatch (expected $PAYLOAD_SIZE got $RECEIVED_SIZE)"
wait_local_log "Transfer completed successfully" 100 \
    || fail_step "local app did not log transfer completion"
local_shot "07-local-after-transfer"
remote_shot "07-remote-after-transfer"

echo "File transfer remote->local: $PAYLOAD_NAME ($PAYLOAD_SIZE bytes, sha256 $PAYLOAD_SHA) received at $RECEIVED"

L2R_NAME="local-to-remote-${TAG}.txt"
LOCAL_TO_REMOTE="$RUN/payload/$L2R_NAME"
{
    printf 'coop-ui-e2e local-to-remote %s\n' "$TAG"
    for line in $(seq 1 16); do
        printf 'reverse-%02d-%s\n' "$line" "abcdef0123456789abcdef0123456789"
    done
} >"$LOCAL_TO_REMOTE"
L2R_SHA="$(sha256sum "$LOCAL_TO_REMOTE" | awk '{print $1}')"
L2R_SIZE="$(stat -c %s "$LOCAL_TO_REMOTE")"

echo "Clicking Send files on local device row (reverse direction)..."
LOCAL_BASELINE_IDS=" $(local_visible_ids | tr '\n' ' ') "
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 430 374
sleep 0.3
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 464 374
sleep 0.15
DISPLAY=":$LDISPLAY" xdotool click 1
LFDW=""
for ((i = 0; i < 60; ++i)); do
    for id in $(local_visible_ids); do
        if [[ "$LOCAL_BASELINE_IDS" != *" $id "* ]]; then
            line="$(DISPLAY=":$LDISPLAY" xwininfo -root -tree 2>/dev/null | grep -F "$id " | head -1)"
            state="$(DISPLAY=":$LDISPLAY" xwininfo -id "$id" 2>/dev/null | sed -n 's/^ *Map State: //p' | head -1)"
            if [[ "$line" == *"跨端协同"* && "$state" == "IsViewable" ]]; then
                LFDW="$id"
                break
            fi
        fi
    done
    [[ -n "$LFDW" ]] && break
    sleep 0.1
done
[[ -n "$LFDW" ]] || fail_step "local file dialog did not open after clicking local Send files"
sleep 0.25
local_shot "08-local-file-dialog"
read -r LFDW_WIDTH LFDW_HEIGHT <<<"$(DISPLAY=":$LDISPLAY" xwininfo -id "$LFDW" 2>/dev/null | awk '/Width:/{w=$2} /Height:/{h=$2} END{print w" "h}')"
[[ -n "${LFDW_WIDTH:-}" && -n "${LFDW_HEIGHT:-}" && "$LFDW_WIDTH" -gt 200 && "$LFDW_HEIGHT" -gt 150 ]] \
    || fail_step "cannot determine local file dialog geometry"
LFIELD_X=$((LFDW_WIDTH / 2))
LFIELD_Y=$((LFDW_HEIGHT - 68))
echo "Selecting local payload $LOCAL_TO_REMOTE in local file dialog ($LFDW ${LFDW_WIDTH}x${LFDW_HEIGHT})..."
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LFDW" "$LFIELD_X" "$LFIELD_Y" click 1
sleep 0.15
DISPLAY=":$LDISPLAY" xdotool key --clearmodifiers ctrl+a
DISPLAY=":$LDISPLAY" xdotool type --delay 15 "$LOCAL_TO_REMOTE"
sleep 0.2
DISPLAY=":$LDISPLAY" xdotool key Return

RTRANS_NID=""
for ((i = 0; i < 120; ++i)); do
    id="$(ssh_run "python3 '$RWORK/mock_notifications.py' --latest-accept '$RWORK/notifications.jsonl'" 2>/dev/null | tr -d '\r\n')" || id=""
    if [[ -n "$id" && "$id" != "$RECONNECT_RNID" ]]; then
        RTRANS_NID="$id"
        break
    fi
    sleep 0.1
done
[[ -n "$RTRANS_NID" ]] || fail_step "remote incoming-file transfer notification did not appear (local file dialog selection failed?)"
echo "Accepting remote file-transfer notification id=$RTRANS_NID..."
ssh_run "DBUS_SESSION_BUS_ADDRESS='$RBUS' gdbus call --session --dest org.freedesktop.Notifications --object-path /org/freedesktop/Notifications --method org.example.MockNotifications.EmitAction '$RTRANS_NID' accept >/dev/null" \
    >/dev/null 2>&1 || fail_step "failed to emit remote transfer accept action"

REMOTE_RECEIVED=""
for ((i = 0; i < 200; ++i)); do
    REMOTE_RECEIVED="$(ssh_run "find '$RWORK/home/Downloads' -type f -name '$L2R_NAME' 2>/dev/null | head -1" 2>/dev/null | tr -d '\r\n')"
    [[ -n "$REMOTE_RECEIVED" ]] && break
    sleep 0.1
done
[[ -n "$REMOTE_RECEIVED" ]] || fail_step "local->remote received file did not appear on remote"
REMOTE_RECV_SHA="$(ssh_run "sha256sum '$REMOTE_RECEIVED'" 2>/dev/null | awk '{print $1}' | tr -d '\r')"
REMOTE_RECV_SIZE="$(ssh_run "stat -c %s '$REMOTE_RECEIVED'" 2>/dev/null | tr -d '\r\n')"
[[ "$REMOTE_RECV_SHA" == "$L2R_SHA" ]] || fail_step "local->remote file sha256 mismatch (expected $L2R_SHA got $REMOTE_RECV_SHA)"
[[ "$REMOTE_RECV_SIZE" == "$L2R_SIZE" ]] || fail_step "local->remote file size mismatch (expected $L2R_SIZE got $REMOTE_RECV_SIZE)"
local_shot "09-local-after-two-way-transfer"
remote_shot "09-remote-after-two-way-transfer"
echo "File transfer local->remote: $L2R_NAME ($L2R_SIZE bytes, sha256 $L2R_SHA) received at $REMOTE_RECEIVED"

REMOTE_DONE_OK=1
echo "Artifacts: $RUN"
echo "Remote workdir: $RWORK"
echo "E2E-PASS: real UI cooperation (IP direct accept, share accept, clipboard both ways, edge input motion/key/button, disconnect + trusted reconnect) and bidirectional file transfer (remote->local + local->remote with file dialogs, transfer accepts and sha256) passed (remote=$REMOTE target_ip=$TARGET_IP)"
exit 0
