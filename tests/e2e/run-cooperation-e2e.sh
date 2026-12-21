#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Cooperation (clipboard / input edge switching) and file-transfer E2E test.
#
# Usage:
#   tests/e2e/run-cooperation-e2e.sh --local [options]
#   tests/e2e/run-cooperation-e2e.sh --remote USER@HOST [options]
#
# Modes:
#   --local          Run both endpoints on this host over loopback with two
#                    isolated profiles and two private Xvfb displays.
#   --remote USER@HOST
#                    Run the server (cooperation listening side and file
#                    sender) on HOST via SSH/SCP and the client/receiver
#                    locally, exercising the local -> remote TCP path.
#
# Options:
#   --helper PATH        Path to the cooperation_e2e helper executable.
#   --workdir DIR        Artifact directory (default: ~/tmp/cooperation-e2e-<ts>).
#   --scenario NAME      Run one scenario: file-transfer, clipboard, input.
#                        Default: all three.
#   --file-port N        File-transfer port (default: 52680 or $E2E_FILE_PORT).
#   --keep-remote        Keep the remote temporary directory after a pass.
#   --help               Show this help.
#
# Environment:
#   E2E_SSH_PASS         Password for ssh/scp (uses sshpass -e when set).
#   E2E_TARGET_IP        Override the target IP used by the client/receiver.
#   E2E_SSH_EXTRA_OPTS   Extra options appended to ssh/scp commands.
#
# Exit codes:
#   0  E2E-PASS
#   1  E2E-FAIL
#   2  E2E-SKIP (preflight/environment problem)
#
# Scenarios (real ServerSession/ClientSession/EdgeSwitchController +
# deskmesh X11 backend + TransferWorker/FileServer/FileClient + TLS):
#   file-transfer: server sends notes.txt + payload.bin over TLS; receiver
#                  verifies both files by size and sha256.
#   clipboard:     server active-screen text clipboard reaches client; client
#                  text clipboard returns to server; both directions verified.
#   input:         pointer crosses the linked right edge, server grabs and
#                  forwards relative motion + key 'a' + button 1; client
#                  monitor and pointer state confirm injection; moving back
#                  through the left edge leaves the remote screen.

set -u -o pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"

MODE=""
REMOTE=""
HELPER=""
WORKDIR=""
SCENARIOS="file-transfer clipboard input"
FILE_PORT="${E2E_FILE_PORT:-52680}"
KEEP_REMOTE=0
SSH_PASS="${E2E_SSH_PASS:-}"
SSH_EXTRA_OPTS="${E2E_SSH_EXTRA_OPTS:-}"
TARGET_IP_OVERRIDE="${E2E_TARGET_IP:-}"

XVFB_W=1280
XVFB_H=800
STAMP="$(date +%Y%m%d-%H%M%S)-$$"
RWORK=""
TARGET_IP=""
SERVER_XDG=""
SERVER_CACHE=""
CLIENT_XDG=""
CLIENT_CACHE=""
SERVER_PROFILE=""
CLIENT_PROFILE=""
SERVER_FP=""
CLIENT_FP=""
REMOTE_READY=0
REMOTE_DONE_OK=0
CLEANUP_DONE=0

LOCAL_PIDS=()
REMOTE_PIDS=()
LOCAL_XVFB_PIDS=()
REMOTE_XVFB_PIDS=()

usage()
{
    sed -n '4,48p' "$0" | sed 's/^# \{0,1\}//'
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
        --local)
            MODE="local"; shift ;;
        --remote)
            [[ $# -ge 2 ]] || die_usage "--remote requires USER@HOST"
            MODE="remote"; REMOTE="$2"; shift 2 ;;
        --helper)
            [[ $# -ge 2 ]] || die_usage "--helper requires a path"
            HELPER="$2"; shift 2 ;;
        --workdir)
            [[ $# -ge 2 ]] || die_usage "--workdir requires a path"
            WORKDIR="$2"; shift 2 ;;
        --scenario)
            [[ $# -ge 2 ]] || die_usage "--scenario requires a name"
            SCENARIOS="$2"; shift 2 ;;
        --file-port)
            [[ $# -ge 2 ]] || die_usage "--file-port requires a number"
            FILE_PORT="$2"; shift 2 ;;
        --keep-remote)
            KEEP_REMOTE=1; shift ;;
        -h|--help)
            usage; exit 0 ;;
        *)
            echo "E2E-SKIP: unknown argument: $1" >&2; exit 2 ;;
    esac
done

if [[ -z "$MODE" ]]; then
    die_usage "one of --local or --remote USER@HOST is required"
fi
for scenario in $SCENARIOS; do
    case "$scenario" in
        file-transfer|clipboard|input) ;;
        *) echo "E2E-SKIP: unknown scenario '$scenario' (expected file-transfer|clipboard|input)" >&2; exit 2 ;;
    esac
done

if [[ -z "$HELPER" ]]; then
    if [[ -x "$REPO_DIR/build-rmcompat/tests/e2e/cooperation_e2e" ]]; then
        HELPER="$REPO_DIR/build-rmcompat/tests/e2e/cooperation_e2e"
    elif [[ -x "$REPO_DIR/build/tests/e2e/cooperation_e2e" ]]; then
        HELPER="$REPO_DIR/build/tests/e2e/cooperation_e2e"
    fi
fi

[[ -n "$HELPER" && -x "$HELPER" ]] || fail_preflight "helper executable not found/executable: ${HELPER:-<unset>} (build tests/e2e/cooperation_e2e first or pass --helper)"
[[ "$FILE_PORT" =~ ^[0-9]+$ && "$FILE_PORT" -ge 1 && "$FILE_PORT" -le 65535 ]] || fail_preflight "invalid --file-port: $FILE_PORT"
for tool in timeout grep sed awk cat mkdir rm kill sha256sum Xvfb xdotool; do
    command -v "$tool" >/dev/null 2>&1 || fail_preflight "missing required local tool: $tool"
done

if [[ -z "$WORKDIR" ]]; then
    WORKDIR="$HOME/tmp/cooperation-e2e-$(date +%Y%m%d-%H%M%S)"
fi
mkdir -p "$WORKDIR" || fail_preflight "cannot create workdir: $WORKDIR"
WORKDIR="$(cd "$WORKDIR" && pwd)"

ssh_run()
{
    if [[ -n "$SSH_PASS" ]]; then
        SSHPASS="$SSH_PASS" sshpass -e ssh -o ConnectTimeout=10 \
            -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null \
            $SSH_EXTRA_OPTS "$REMOTE" "$@"
    else
        ssh -o BatchMode=yes -o ConnectTimeout=10 $SSH_EXTRA_OPTS "$REMOTE" "$@"
    fi
}

scp_run()
{
    if [[ -n "$SSH_PASS" ]]; then
        SSHPASS="$SSH_PASS" sshpass -e scp -o ConnectTimeout=10 \
            -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null \
            $SSH_EXTRA_OPTS "$@"
    else
        scp -o BatchMode=yes -o ConnectTimeout=10 $SSH_EXTRA_OPTS "$@"
    fi
}

fetch_remote_file()
{
    local remote_path="$1" local_path="$2"
    ssh_run "cat '$remote_path' 2>/dev/null" >"$local_path" 2>/dev/null || true
}

stop_local_pid()
{
    local pid="$1"
    [[ -n "$pid" ]] || return 0
    if kill -0 "$pid" 2>/dev/null; then
        kill -TERM "$pid" 2>/dev/null || true
        for _ in $(seq 1 40); do
            kill -0 "$pid" 2>/dev/null || break
            sleep 0.05
        done
        kill -KILL "$pid" 2>/dev/null || true
    fi
    wait "$pid" 2>/dev/null || true
}

stop_remote_pid()
{
    local pid="$1"
    [[ -n "$pid" ]] || return 0
    ssh_run "kill -TERM '$pid' 2>/dev/null || true" >/dev/null 2>&1 || true
    for _ in $(seq 1 40); do
        if ! ssh_run "kill -0 '$pid' 2>/dev/null" >/dev/null 2>&1; then
            return 0
        fi
        sleep 0.05
    done
    ssh_run "kill -KILL '$pid' 2>/dev/null || true" >/dev/null 2>&1 || true
}

stop_local_groups()
{
    local pid
    for pid in "${LOCAL_PIDS[@]}"; do
        stop_local_pid "$pid"
    done
    for pid in "${LOCAL_XVFB_PIDS[@]}"; do
        stop_local_pid "$pid"
    done
    LOCAL_PIDS=()
    LOCAL_XVFB_PIDS=()
}

stop_remote_groups()
{
    local pid
    for pid in "${REMOTE_PIDS[@]}"; do
        stop_remote_pid "$pid"
    done
    for pid in "${REMOTE_XVFB_PIDS[@]}"; do
        stop_remote_pid "$pid"
    done
    REMOTE_PIDS=()
    REMOTE_XVFB_PIDS=()
}

cleanup()
{
    [[ "$CLEANUP_DONE" -eq 1 ]] && return
    CLEANUP_DONE=1
    stop_local_groups
    if [[ "$MODE" == "remote" ]]; then
        stop_remote_groups
        if [[ "$REMOTE_READY" -eq 1 && "$KEEP_REMOTE" -eq 0 && "$REMOTE_DONE_OK" -eq 1 ]]; then
            ssh_run "find '$RWORK' -depth -delete" >/dev/null 2>&1 || true
        fi
    fi
}
trap cleanup EXIT

field_from_line()
{
    local file="$1" pattern="$2" key="$3"
    grep -m1 "$pattern" "$file" 2>/dev/null \
        | sed -n "s/.*${key}=\"\\([^\"]*\\)\".*/\\1/p" | head -1
}

count_matches()
{
    local file="$1" pattern="$2"
    grep -c "$pattern" "$file" 2>/dev/null || true
}

assert_grep()
{
    local scenario="$1" file="$2" pattern="$3" what="$4"
    if ! grep -q "$pattern" "$file" 2>/dev/null; then
        fail_scenario "$scenario" "$what (missing pattern: $pattern)" "$file"
        return 1
    fi
    return 0
}

assert_no_grep()
{
    local scenario="$1" file="$2" pattern="$3" what="$4"
    if grep -q "$pattern" "$file" 2>/dev/null; then
        fail_scenario "$scenario" "$what (unexpected pattern: $pattern)" "$file"
        return 1
    fi
    return 0
}

assert_eq()
{
    local scenario="$1" actual="$2" expected="$3" what="$4" log="$5"
    if [[ "$actual" != "$expected" ]]; then
        fail_scenario "$scenario" "$what: expected '$expected', got '$actual'" "$log"
        return 1
    fi
    return 0
}

assert_ge()
{
    local scenario="$1" actual="$2" minimum="$3" what="$4" log="$5"
    if ! [[ "$actual" =~ ^-?[0-9]+$ ]] || [[ "$actual" -lt "$minimum" ]]; then
        fail_scenario "$scenario" "$what: expected >= $minimum, got '$actual'" "$log"
        return 1
    fi
    return 0
}

SCENARIO_FAILED=0
FAIL_REASON=""

fail_scenario()
{
    SCENARIO_FAILED=1
    FAIL_REASON="$2"
    echo "  FAIL [$1]: $2" >&2
    if [[ -f "$3" ]]; then
        echo "  --- $3 (tail) ---" >&2
        tail -n 30 "$3" >&2 || true
    fi
}

wait_local_marker()
{
    local file="$1" pattern="$2" timeout_tenths="${3:-200}"
    local i
    for ((i = 0; i < timeout_tenths; ++i)); do
        if grep -q "$pattern" "$file" 2>/dev/null; then
            return 0
        fi
        sleep 0.1
    done
    return 1
}

wait_remote_marker()
{
    local remote_log="$1" pattern="$2" local_log="$3" timeout_tenths="${4:-200}"
    local i
    for ((i = 0; i < timeout_tenths; ++i)); do
        if ssh_run "grep -q '$pattern' '$remote_log' 2>/dev/null"; then
            fetch_remote_file "$remote_log" "$local_log"
            return 0
        fi
        sleep 0.2
    done
    fetch_remote_file "$remote_log" "$local_log"
    return 1
}

# Start a private Xvfb. `remote_flag` is 0 for local and 1 for remote.
# Sets STARTED_DISPLAY (number only) and STARTED_PID.
start_xvfb()
{
    local remote_flag="$1" logfile="$2" pidfile="$3"
    local attempt candidate pid
    for attempt in $(seq 1 30); do
        candidate=$((200 + RANDOM % 600))
        if [[ "$remote_flag" -eq 0 ]]; then
            if [[ -e "/tmp/.X${candidate}-lock" || -e "/tmp/.X11-unix/X${candidate}" ]]; then
                continue
            fi
            Xvfb ":$candidate" -screen 0 "${XVFB_W}x${XVFB_H}x24" -nolisten tcp -ac >"$logfile" 2>&1 &
            pid=$!
            for _ in $(seq 1 40); do
                if DISPLAY=":$candidate" xdotool getdisplaygeometry >/dev/null 2>&1; then
                    STARTED_DISPLAY="$candidate"
                    STARTED_PID="$pid"
                    LOCAL_XVFB_PIDS+=("$pid")
                    return 0
                fi
                kill -0 "$pid" 2>/dev/null || break
                sleep 0.05
            done
            kill -KILL "$pid" 2>/dev/null || true
            wait "$pid" 2>/dev/null || true
        else
            local rlog="$RWORK/$logfile" rpid="$RWORK/$pidfile" rc
            ssh_run "if [ -e /tmp/.X${candidate}-lock ] || [ -e /tmp/.X11-unix/X${candidate} ]; then exit 3; fi; mkdir -p \"\$(dirname '$rlog')\"; nohup Xvfb :$candidate -screen 0 ${XVFB_W}x${XVFB_H}x24 -nolisten tcp -ac >'$rlog' 2>&1 </dev/null & p=\$!; echo \$p > '$rpid'; for i in \$(seq 1 40); do if DISPLAY=:$candidate xdotool getdisplaygeometry >/dev/null 2>&1; then echo READY; exit 0; fi; kill -0 \$p 2>/dev/null || break; sleep 0.05; done; kill -KILL \$p 2>/dev/null; exit 1" >/dev/null 2>&1
            rc=$?
            if [[ "$rc" -eq 0 ]]; then
                pid="$(ssh_run "cat '$rpid' 2>/dev/null" 2>/dev/null | tr -d '[:space:]')"
                if [[ -n "$pid" ]]; then
                    STARTED_DISPLAY="$candidate"
                    STARTED_PID="$pid"
                    REMOTE_XVFB_PIDS+=("$pid")
                    return 0
                fi
            fi
            [[ "$rc" -eq 3 ]] && continue
            sleep 0.1
        fi
    done
    return 1
}

start_remote_helper()
{
    local key="$1"; shift
    local args="$*"
    local rlog="$RWORK/scenarios/$key.log"
    local rpid="$RWORK/scenarios/$key.pid"
    ssh_run "nohup env XDG_CONFIG_HOME='$SERVER_XDG' XDG_CACHE_HOME='$SERVER_CACHE' $args >'$rlog' 2>&1 </dev/null & echo \$! > '$rpid'" >/dev/null 2>&1
    local pid
    pid="$(ssh_run "cat '$rpid' 2>/dev/null" 2>/dev/null | tr -d '[:space:]')"
    if [[ -n "$pid" ]]; then
        REMOTE_PIDS+=("$pid")
    fi
    echo "$pid"
}

# Prepares client certificate/trust locally, then server certificate/trust on
# the remote host (or locally in --local mode), and cross-pins fingerprints.
setup_profiles()
{
    mkdir -p "$WORKDIR/profiles" "$WORKDIR/caches/client" \
        "$WORKDIR/profiles/client-config" "$WORKDIR/profiles/server-config"
    CLIENT_XDG="$WORKDIR/profiles/client-config"
    CLIENT_CACHE="$WORKDIR/caches/client"
    SERVER_XDG="$WORKDIR/profiles/server-config"
    SERVER_CACHE="$WORKDIR/caches/server"

    local client_init="$WORKDIR/profiles/client-init.log"
    if ! env XDG_CONFIG_HOME="$CLIENT_XDG" XDG_CACHE_HOME="$CLIENT_CACHE" \
        "$HELPER" profile-init >"$client_init" 2>&1; then
        fail_preflight "client profile-init failed"
        tail -n 10 "$client_init" >&2 || true
        exit 2
    fi
    CLIENT_FP="$(field_from_line "$client_init" '^E2E_PROFILE ' 'fingerprint')"
    CLIENT_PROFILE="$(field_from_line "$client_init" '^E2E_PROFILE ' 'profile')"
    [[ -n "$CLIENT_FP" && -n "$CLIENT_PROFILE" ]] || fail_preflight "client profile-init did not emit fingerprint/profile"
    if [[ "$CLIENT_PROFILE" != "$CLIENT_XDG/deepin/dde-cooperation" ]]; then
        fail_preflight "client profile path mismatch: '$CLIENT_PROFILE' (expected '$CLIENT_XDG/deepin/dde-cooperation')"
    fi

    local server_init="$WORKDIR/profiles/server-init.log"
    if [[ "$MODE" == "local" ]]; then
        if ! env XDG_CONFIG_HOME="$SERVER_XDG" XDG_CACHE_HOME="$SERVER_CACHE" \
            "$HELPER" profile-init >"$server_init" 2>&1; then
            fail_preflight "server profile-init failed"
            tail -n 10 "$server_init" >&2 || true
            exit 2
        fi
        SERVER_PROFILE="$(field_from_line "$server_init" '^E2E_PROFILE ' 'profile')"
    else
        mkdir -p "$WORKDIR/remote-profiles"
        local rinit="$RWORK/profiles/server-init.log"
        if ! ssh_run "mkdir -p '$RWORK/profiles' '$RWORK/caches/server' '$RWORK/scenarios' && env XDG_CONFIG_HOME='$RWORK/profiles/server-config' XDG_CACHE_HOME='$RWORK/caches/server' '$RWORK/cooperation_e2e' profile-init > '$rinit' 2>&1"; then
            fail_preflight "remote server profile-init failed"
            fetch_remote_file "$rinit" "$server_init"
            tail -n 10 "$server_init" >&2 || true
            exit 2
        fi
        fetch_remote_file "$rinit" "$server_init"
        SERVER_PROFILE="$(field_from_line "$server_init" '^E2E_PROFILE ' 'profile')"
    fi
    SERVER_FP="$(field_from_line "$server_init" '^E2E_PROFILE ' 'fingerprint')"
    [[ -n "$SERVER_FP" && -n "$SERVER_PROFILE" ]] || fail_preflight "server profile-init did not emit fingerprint/profile"
    if [[ "$MODE" == "local" ]]; then
        [[ "$SERVER_PROFILE" == "$SERVER_XDG/deepin/dde-cooperation" ]] || fail_preflight "server profile path mismatch: '$SERVER_PROFILE'"
    else
        [[ "$SERVER_PROFILE" == "$RWORK/profiles/server-config/deepin/dde-cooperation" ]] || fail_preflight "remote server profile path mismatch: '$SERVER_PROFILE'"
        SERVER_XDG="$RWORK/profiles/server-config"
        SERVER_CACHE="$RWORK/caches/server"
    fi
    if [[ "$SERVER_FP" == "$CLIENT_FP" ]]; then
        fail_preflight "client and server profiles reused the same certificate"
    fi

    # Client trusts the server fingerprint (TrustedServers).
    local client_trust_log="$WORKDIR/profiles/client-trust.log"
    if ! env XDG_CONFIG_HOME="$CLIENT_XDG" XDG_CACHE_HOME="$CLIENT_CACHE" \
        "$HELPER" profile-trust --role client --fingerprint "$SERVER_FP" \
        >"$client_trust_log" 2>&1; then
        fail_preflight "client profile-trust failed"
        tail -n 10 "$client_trust_log" >&2 || true
        exit 2
    fi
    local client_trust_db="$CLIENT_PROFILE/SSL/Fingerprints/TrustedServers.txt"
    grep -qF "$SERVER_FP" "$client_trust_db" || fail_preflight "client TrustedServers missing server fingerprint"

    # Server trusts the client fingerprint (TrustedClients).
    local server_trust_log="$WORKDIR/profiles/server-trust.log"
    if [[ "$MODE" == "local" ]]; then
        if ! env XDG_CONFIG_HOME="$SERVER_XDG" XDG_CACHE_HOME="$SERVER_CACHE" \
            "$HELPER" profile-trust --role server --fingerprint "$CLIENT_FP" \
            >"$server_trust_log" 2>&1; then
            fail_preflight "server profile-trust failed"
            tail -n 10 "$server_trust_log" >&2 || true
            exit 2
        fi
        grep -qF "$CLIENT_FP" "$SERVER_PROFILE/SSL/Fingerprints/TrustedClients.txt" \
            || fail_preflight "server TrustedClients missing client fingerprint"
    else
        if ! ssh_run "env XDG_CONFIG_HOME='$SERVER_XDG' XDG_CACHE_HOME='$SERVER_CACHE' '$RWORK/cooperation_e2e' profile-trust --role server --fingerprint '$CLIENT_FP' > '$RWORK/profiles/server-trust.log' 2>&1"; then
            fetch_remote_file "$RWORK/profiles/server-trust.log" "$server_trust_log"
            fail_preflight "remote server profile-trust failed"
            tail -n 10 "$server_trust_log" >&2 || true
            exit 2
        fi
        if ! ssh_run "grep -qF '$CLIENT_FP' '$RWORK/profiles/server-config/deepin/dde-cooperation/SSL/Fingerprints/TrustedClients.txt' 2>/dev/null"; then
            fail_preflight "remote server TrustedClients missing client fingerprint"
        fi
    fi
    echo "profiles ready: server_fp=$SERVER_FP client_fp=$CLIENT_FP"
}

run_file_transfer()
{
    local scenario="file-transfer"
    local dir="$WORKDIR/$scenario"
    mkdir -p "$dir/payload" "$dir/received"
    printf 'coop-e2e-file-%s\n' "$STAMP" > "$dir/payload/notes.txt"
    head -c 262144 /dev/urandom > "$dir/payload/payload.bin"
    local notes_sha bin_sha
    notes_sha="$(sha256sum "$dir/payload/notes.txt" | awk '{print $1}')"
    bin_sha="$(sha256sum "$dir/payload/payload.bin" | awk '{print $1}')"
    echo "=== scenario: $scenario ==="

    local server_log="$dir/server.log"
    local client_log="$dir/client.log"
    local savedir="$dir/received"
    local remote_scen="$RWORK/scenarios/$scenario"
    local send_notes send_bin
    local server_pid=""

    if [[ "$MODE" == "local" ]]; then
        mkdir -p "$dir/send"
        cp "$dir/payload/notes.txt" "$dir/payload/payload.bin" "$dir/send/"
        send_notes="$dir/send/notes.txt"
        send_bin="$dir/send/payload.bin"
        env XDG_CONFIG_HOME="$SERVER_XDG" XDG_CACHE_HOME="$SERVER_CACHE" \
            "$HELPER" file-send --port "$FILE_PORT" \
            --file "$send_notes" --file "$send_bin" --run-ms 40000 \
            >"$server_log" 2>&1 &
        server_pid=$!
        LOCAL_PIDS+=("$server_pid")
        if ! wait_local_marker "$server_log" '^E2E_FILE_SERVER_READY ' 150; then
            fail_scenario "$scenario" "local file sender did not become ready" "$server_log"
            return
        fi
    else
        ssh_run "rm -rf '$remote_scen'; mkdir -p '$remote_scen/send'" >/dev/null 2>&1 \
            || fail_scenario "$scenario" "cannot create remote scenario dir" "$server_log"
        [[ "$SCENARIO_FAILED" -eq 0 ]] || return
        scp_run "$dir/payload/notes.txt" "$dir/payload/payload.bin" \
            "$REMOTE:$remote_scen/send/" >/dev/null 2>&1 \
            || fail_scenario "$scenario" "cannot copy payloads to remote" "$server_log"
        [[ "$SCENARIO_FAILED" -eq 0 ]] || return
        send_notes="$remote_scen/send/notes.txt"
        send_bin="$remote_scen/send/payload.bin"
        server_pid="$(start_remote_helper "$scenario" "DISPLAY='' '$RWORK/cooperation_e2e' file-send --port '$FILE_PORT' --file '$send_notes' --file '$send_bin' --run-ms 40000")"
        if ! wait_remote_marker "$remote_scen.log" '^E2E_FILE_SERVER_READY ' "$server_log" 150; then
            fail_scenario "$scenario" "remote file sender did not become ready" "$server_log"
            stop_remote_pid "$server_pid"
            return
        fi
    fi

    local token
    token="$(field_from_line "$server_log" '^E2E_FILE_SERVER_READY ' 'token')"
    if [[ -z "$token" ]]; then
        fail_scenario "$scenario" "sender did not emit token" "$server_log"
        [[ "$MODE" == "local" ]] && stop_local_pid "$server_pid" || stop_remote_pid "$server_pid"
        return
    fi

    local recv_rc=0
    timeout 45 env XDG_CONFIG_HOME="$CLIENT_XDG" XDG_CACHE_HOME="$CLIENT_CACHE" \
        "$HELPER" file-recv --peer "$TARGET_IP" --port "$FILE_PORT" \
        --token "$token" --name notes.txt --name payload.bin \
        --savedir "$savedir" --run-ms 40000 \
        >"$client_log" 2>&1 || recv_rc=$?

    if [[ "$MODE" == "local" ]]; then
        wait_local_marker "$server_log" '^E2E_FILE_SEND_DONE ' 50 || true
        stop_local_pid "$server_pid"
    else
        wait_remote_marker "$remote_scen.log" '^E2E_FILE_SEND_DONE ' "$server_log" 50 || true
        stop_remote_pid "$server_pid"
    fi

    if [[ "$recv_rc" -ne 0 ]]; then
        fail_scenario "$scenario" "receiver exited with rc=$recv_rc" "$client_log"
        return
    fi
    assert_grep "$scenario" "$client_log" '^E2E_FILE_RECV_DONE finished="1" exception="0"' "receiver finished cleanly" || return
    assert_grep "$scenario" "$server_log" '^E2E_FILE_SEND_DONE finished="1" exception="0"' "sender finished cleanly" || return
    assert_no_grep "$scenario" "$client_log" '^E2E_ERROR ' "no receiver error marker" || return
    assert_no_grep "$scenario" "$server_log" '^E2E_ERROR ' "no sender error marker" || return

    local name
    for name in notes.txt payload.bin; do
        local got="$savedir/$name"
        if [[ ! -f "$got" ]]; then
            fail_scenario "$scenario" "received file missing: $name" "$client_log"
            return
        fi
    done
    local got_notes_sha got_bin_sha got_notes_size got_bin_size
    got_notes_sha="$(sha256sum "$savedir/notes.txt" | awk '{print $1}')"
    got_bin_sha="$(sha256sum "$savedir/payload.bin" | awk '{print $1}')"
    got_notes_size="$(stat -c %s "$savedir/notes.txt")"
    got_bin_size="$(stat -c %s "$savedir/payload.bin")"
    assert_eq "$scenario" "$got_notes_sha" "$notes_sha" "notes.txt sha256" "$client_log" || return
    assert_eq "$scenario" "$got_bin_sha" "$bin_sha" "payload.bin sha256" "$client_log" || return
    assert_eq "$scenario" "$got_notes_size" "$(stat -c %s "$dir/payload/notes.txt")" "notes.txt size" "$client_log" || return
    assert_eq "$scenario" "$got_bin_size" 262144 "payload.bin size" "$client_log" || return
    echo "  PASS: notes.txt + payload.bin sha256 verified (port=$FILE_PORT, receiver=$TARGET_IP)"
}

run_clipboard()
{
    local scenario="clipboard"
    local dir="$WORKDIR/$scenario"
    mkdir -p "$dir"
    echo "=== scenario: $scenario ==="
    local server_log="$dir/server.log"
    local client_log="$dir/client.log"
    local tag="clip$STAMP"
    local s2c="COOP-E2E-CLIPBOARD-${tag}-S2C"
    local c2s="COOP-E2E-CLIPBOARD-${tag}-C2S"

    if [[ "$MODE" == "local" ]]; then
        start_xvfb 0 "$dir/server-xvfb.log" "" \
            || { fail_scenario "$scenario" "cannot start local server Xvfb" "$dir/server-xvfb.log"; return; }
        local srv_disp="$STARTED_DISPLAY"
        start_xvfb 0 "$dir/client-xvfb.log" "" \
            || { fail_scenario "$scenario" "cannot start local client Xvfb" "$dir/client-xvfb.log"; return; }
        local cli_disp="$STARTED_DISPLAY"
        DISPLAY=":$srv_disp" DESKMESH_BACKEND=x11 \
            XDG_CONFIG_HOME="$SERVER_XDG" XDG_CACHE_HOME="$SERVER_CACHE" \
            "$HELPER" mesh-server --port 0 --clipboard-test --tag "$tag" --run-ms 40000 \
            >"$server_log" 2>&1 &
        local server_pid=$!
        LOCAL_PIDS+=("$server_pid")
        if ! wait_local_marker "$server_log" '^E2E_MESH_READY role="server"' 150; then
            fail_scenario "$scenario" "server helper did not become ready" "$server_log"
            return
        fi
        DISPLAY=":$cli_disp" DESKMESH_BACKEND=x11 \
            XDG_CONFIG_HOME="$CLIENT_XDG" XDG_CACHE_HOME="$CLIENT_CACHE" \
            "$HELPER" mesh-client --peer "$TARGET_IP" --port "$(field_from_line "$server_log" '^E2E_MESH_READY ' 'port')" \
            --clipboard-test --tag "$tag" --run-ms 40000 \
            >"$client_log" 2>&1 &
        local client_pid=$!
        LOCAL_PIDS+=("$client_pid")
    else
        local srv_disp cli_disp
        start_xvfb 1 "scenarios/xvfb-server.log" "scenarios/xvfb-server.pid" \
            || { fail_scenario "$scenario" "cannot start remote server Xvfb" "$dir/server.log"; return; }
        srv_disp="$STARTED_DISPLAY"
        start_xvfb 0 "$dir/client-xvfb.log" "" \
            || { fail_scenario "$scenario" "cannot start local client Xvfb" "$dir/client-xvfb.log"; return; }
        cli_disp="$STARTED_DISPLAY"
        local server_pid
        server_pid="$(start_remote_helper "$scenario" "DISPLAY=':$srv_disp' DESKMESH_BACKEND=x11 '$RWORK/cooperation_e2e' mesh-server --port 0 --clipboard-test --tag '$tag' --run-ms 40000")"
        if ! wait_remote_marker "$RWORK/scenarios/$scenario.log" '^E2E_MESH_READY role="server"' "$server_log" 200; then
            fail_scenario "$scenario" "remote server helper did not become ready" "$server_log"
            return
        fi
        local port
        port="$(field_from_line "$server_log" '^E2E_MESH_READY ' 'port')"
        DISPLAY=":$cli_disp" DESKMESH_BACKEND=x11 \
            XDG_CONFIG_HOME="$CLIENT_XDG" XDG_CACHE_HOME="$CLIENT_CACHE" \
            "$HELPER" mesh-client --peer "$TARGET_IP" --port "$port" \
            --clipboard-test --tag "$tag" --run-ms 40000 \
            >"$client_log" 2>&1 &
        local client_pid=$!
        LOCAL_PIDS+=("$client_pid")
    fi

    if ! wait_local_marker "$client_log" '^E2E_MESH_CONNECTED role="client"' 200; then
        if [[ "$MODE" == "remote" ]]; then
            fetch_remote_file "$RWORK/scenarios/$scenario.log" "$server_log"
        fi
        fail_scenario "$scenario" "client did not connect" "$client_log"
        stop_local_groups
        stop_remote_groups
        return
    fi
    if [[ "$MODE" == "local" ]]; then
        wait_local_marker "$server_log" '^E2E_MESH_CLIENT_CONNECTED role="server"' 100 || true
    else
        wait_remote_marker "$RWORK/scenarios/$scenario.log" '^E2E_MESH_CLIENT_CONNECTED role="server"' "$server_log" 100 || true
    fi

    local got=0
    if [[ "$MODE" == "local" ]]; then
        if wait_local_marker "$server_log" '^E2E_CLIPBOARD_RECV role="server"' 200; then
            got=1
        fi
    else
        if wait_remote_marker "$RWORK/scenarios/$scenario.log" '^E2E_CLIPBOARD_RECV role="server"' "$server_log" 200; then
            got=1
        fi
    fi
    sleep 0.2
    # Stop client first so its final markers are flushed; then the server.
    stop_local_pid "$client_pid"
    if [[ "$MODE" == "local" ]]; then
        stop_local_pid "$server_pid"
    else
        stop_remote_pid "$server_pid"
        fetch_remote_file "$RWORK/scenarios/$scenario.log" "$server_log"
    fi

    if [[ "$got" -ne 1 ]]; then
        fail_scenario "$scenario" "server did not receive client clipboard payload" "$server_log"
        return
    fi
    assert_grep "$scenario" "$server_log" "^E2E_CLIPBOARD_WRITE role=\"server\" text=\"$s2c\"" "server wrote S2C clipboard" || return
    assert_grep "$scenario" "$client_log" "^E2E_CLIPBOARD_RECV role=\"client\" text=\"$s2c\"" "client received S2C clipboard" || return
    assert_grep "$scenario" "$client_log" "^E2E_CLIPBOARD_WRITE role=\"client\" text=\"$c2s\"" "client wrote C2S clipboard" || return
    assert_grep "$scenario" "$server_log" "^E2E_CLIPBOARD_RECV role=\"server\" text=\"$c2s\"" "server received C2S clipboard" || return
    assert_grep "$scenario" "$server_log" '^E2E_MESH_STOP role="server" clipboard_done="1"' "server clipboard completion" || return
    assert_no_grep "$scenario" "$client_log" '^E2E_ERROR ' "no client error marker" || return
    assert_no_grep "$scenario" "$server_log" '^E2E_ERROR ' "no server error marker" || return
    assert_no_grep "$scenario" "$client_log" 'E2E_CLIPBOARD_TIMEOUT' "no client clipboard timeout" || return
    assert_no_grep "$scenario" "$server_log" 'E2E_CLIPBOARD_TIMEOUT' "no server clipboard timeout" || return
    echo "  PASS: clipboard server->client and client->server verified"
}

run_input()
{
    local scenario="input"
    local dir="$WORKDIR/$scenario"
    mkdir -p "$dir"
    echo "=== scenario: $scenario ==="
    local server_log="$dir/server.log"
    local client_log="$dir/client.log"
    local server_pid="" client_pid=""

    if [[ "$MODE" == "local" ]]; then
        start_xvfb 0 "$dir/server-xvfb.log" "" \
            || { fail_scenario "$scenario" "cannot start local server Xvfb" "$dir/server-xvfb.log"; return; }
        local srv_disp="$STARTED_DISPLAY"
        start_xvfb 0 "$dir/client-xvfb.log" "" \
            || { fail_scenario "$scenario" "cannot start local client Xvfb" "$dir/client-xvfb.log"; return; }
        local cli_disp="$STARTED_DISPLAY"
        DISPLAY=":$srv_disp" DESKMESH_BACKEND=x11 \
            XDG_CONFIG_HOME="$SERVER_XDG" XDG_CACHE_HOME="$SERVER_CACHE" \
            "$HELPER" mesh-server --port 0 --input-test --run-ms 40000 \
            >"$server_log" 2>&1 &
        server_pid=$!
        LOCAL_PIDS+=("$server_pid")
        if ! wait_local_marker "$server_log" '^E2E_MESH_READY role="server"' 150; then
            fail_scenario "$scenario" "server helper did not become ready" "$server_log"
            return
        fi
        local port
        port="$(field_from_line "$server_log" '^E2E_MESH_READY ' 'port')"
        DISPLAY=":$cli_disp" DESKMESH_BACKEND=x11 \
            XDG_CONFIG_HOME="$CLIENT_XDG" XDG_CACHE_HOME="$CLIENT_CACHE" \
            "$HELPER" mesh-client --peer "$TARGET_IP" --port "$port" \
            --input-monitor --run-ms 40000 >"$client_log" 2>&1 &
        client_pid=$!
        LOCAL_PIDS+=("$client_pid")
    else
        local srv_disp cli_disp
        start_xvfb 1 "scenarios/xvfb-server.log" "scenarios/xvfb-server.pid" \
            || { fail_scenario "$scenario" "cannot start remote server Xvfb" "$dir/server.log"; return; }
        srv_disp="$STARTED_DISPLAY"
        start_xvfb 0 "$dir/client-xvfb.log" "" \
            || { fail_scenario "$scenario" "cannot start local client Xvfb" "$dir/client-xvfb.log"; return; }
        cli_disp="$STARTED_DISPLAY"
        server_pid="$(start_remote_helper "$scenario" "DISPLAY=':$srv_disp' DESKMESH_BACKEND=x11 '$RWORK/cooperation_e2e' mesh-server --port 0 --input-test --run-ms 40000")"
        if ! wait_remote_marker "$RWORK/scenarios/$scenario.log" '^E2E_MESH_READY role="server"' "$server_log" 200; then
            fail_scenario "$scenario" "remote server helper did not become ready" "$server_log"
            return
        fi
        local port
        port="$(field_from_line "$server_log" '^E2E_MESH_READY ' 'port')"
        DISPLAY=":$cli_disp" DESKMESH_BACKEND=x11 \
            XDG_CONFIG_HOME="$CLIENT_XDG" XDG_CACHE_HOME="$CLIENT_CACHE" \
            "$HELPER" mesh-client --peer "$TARGET_IP" --port "$port" \
            --input-monitor --run-ms 40000 >"$client_log" 2>&1 &
        client_pid=$!
        LOCAL_PIDS+=("$client_pid")
    fi

    if ! wait_local_marker "$client_log" '^E2E_MESH_CONNECTED role="client"' 200; then
        if [[ "$MODE" == "remote" ]]; then
            fetch_remote_file "$RWORK/scenarios/$scenario.log" "$server_log"
        fi
        fail_scenario "$scenario" "client did not connect" "$client_log"
        stop_local_groups
        stop_remote_groups
        return
    fi
    if [[ "$MODE" == "local" ]]; then
        wait_local_marker "$server_log" '^E2E_MESH_CLIENT_CONNECTED role="server"' 100 || true
    else
        wait_remote_marker "$RWORK/scenarios/$scenario.log" '^E2E_MESH_CLIENT_CONNECTED role="server"' "$server_log" 100 || true
    fi

    local driver_ok=0
    if [[ "$MODE" == "local" ]]; then
        if wait_local_marker "$server_log" '^E2E_INPUT_DRIVER_DONE ' 250; then
            if grep -q '^E2E_INPUT_DRIVER_DONE role="server" left="1"' "$server_log"; then
                driver_ok=1
            fi
        fi
    else
        if wait_remote_marker "$RWORK/scenarios/$scenario.log" '^E2E_INPUT_DRIVER_DONE ' "$server_log" 250; then
            if grep -q '^E2E_INPUT_DRIVER_DONE role="server" left="1"' "$server_log"; then
                driver_ok=1
            fi
        fi
    fi
    sleep 0.5
    # Stop the client first so it emits its final monitor summary; then stop
    # the server to capture its final forwarded-input counters.
    stop_local_pid "$client_pid"
    if [[ "$MODE" == "local" ]]; then
        stop_local_pid "$server_pid"
    else
        stop_remote_pid "$server_pid"
        fetch_remote_file "$RWORK/scenarios/$scenario.log" "$server_log"
    fi

    if [[ "$driver_ok" -ne 1 ]]; then
        fail_scenario "$scenario" "input driver did not enter and leave remote screen" "$server_log"
        return
    fi
    assert_grep "$scenario" "$server_log" '^E2E_INPUT_ENTER role="server"' "server entered remote screen" || return
    assert_grep "$scenario" "$server_log" '^E2E_INPUT_LEAVE role="server"' "server left remote screen" || return
    assert_grep "$scenario" "$server_log" '^E2E_INPUT_DRIVER_DONE role="server" left="1"' "input driver completed" || return

    local client_summary
    client_summary="$(grep -m1 '^E2E_INPUT_CLIENT ' "$client_log" 2>/dev/null || true)"
    if [[ -z "$client_summary" ]]; then
        fail_scenario "$scenario" "missing client input summary" "$client_log"
        return
    fi
    local keys_down keys_up buttons_down buttons_up motions pointer_x pointer_y pointer_max_x
    keys_down="$(echo "$client_summary" | sed -n 's/.*keys_down="\([0-9]*\)".*/\1/p')"
    keys_up="$(echo "$client_summary" | sed -n 's/.*keys_up="\([0-9]*\)".*/\1/p')"
    buttons_down="$(echo "$client_summary" | sed -n 's/.*buttons_down="\([0-9]*\)".*/\1/p')"
    buttons_up="$(echo "$client_summary" | sed -n 's/.*buttons_up="\([0-9]*\)".*/\1/p')"
    motions="$(echo "$client_summary" | sed -n 's/.*motions="\([0-9]*\)".*/\1/p')"
    pointer_x="$(echo "$client_summary" | sed -n 's/.*pointer_x="\(-\{0,1\}[0-9]*\)".*/\1/p')"
    pointer_y="$(echo "$client_summary" | sed -n 's/.*pointer_y="\(-\{0,1\}[0-9]*\)".*/\1/p')"
    pointer_max_x="$(echo "$client_summary" | sed -n 's/.*pointer_max_x="\(-\{0,1\}[0-9]*\)".*/\1/p')"
    assert_ge "$scenario" "$keys_down" 1 "client key presses injected" "$client_log" || return
    assert_ge "$scenario" "$keys_up" 1 "client key releases injected" "$client_log" || return
    assert_ge "$scenario" "$buttons_down" 1 "client button presses injected" "$client_log" || return
    assert_ge "$scenario" "$buttons_up" 1 "client button releases injected" "$client_log" || return
    assert_ge "$scenario" "$motions" 1 "client pointer motions injected" "$client_log" || return
    assert_ge "$scenario" "$pointer_max_x" 20 "client pointer moved into peer screen" "$client_log" || return

    local server_stop
    server_stop="$(grep -m1 '^E2E_MESH_STOP role="server"' "$server_log" 2>/dev/null || true)"
    if [[ -z "$server_stop" ]]; then
        fail_scenario "$scenario" "missing server input summary" "$server_log"
        return
    fi
    local enters leaves s_keys s_buttons s_motions s_driver
    enters="$(echo "$server_stop" | sed -n 's/.*enters="\([0-9]*\)".*/\1/p')"
    leaves="$(echo "$server_stop" | sed -n 's/.*leaves="\([0-9]*\)".*/\1/p')"
    s_keys="$(echo "$server_stop" | sed -n 's/.*keys="\([0-9]*\)".*/\1/p')"
    s_buttons="$(echo "$server_stop" | sed -n 's/.*buttons="\([0-9]*\)".*/\1/p')"
    s_motions="$(echo "$server_stop" | sed -n 's/.*motions="\([0-9]*\)".*/\1/p')"
    s_driver="$(echo "$server_stop" | sed -n 's/.*driver_done="\([0-9]*\)".*/\1/p')"
    assert_ge "$scenario" "$enters" 1 "server enter count" "$server_log" || return
    assert_ge "$scenario" "$leaves" 1 "server leave count" "$server_log" || return
    assert_ge "$scenario" "$s_keys" 2 "server forwarded key events" "$server_log" || return
    assert_ge "$scenario" "$s_buttons" 2 "server forwarded button events" "$server_log" || return
    assert_ge "$scenario" "$s_motions" 1 "server forwarded motions" "$server_log" || return
    assert_eq "$scenario" "$s_driver" 1 "server driver done" "$server_log" || return
    assert_no_grep "$scenario" "$client_log" '^E2E_ERROR ' "no client error marker" || return
    assert_no_grep "$scenario" "$server_log" '^E2E_ERROR ' "no server error marker" || return
    assert_no_grep "$scenario" "$server_log" '^E2E_INPUT_ERROR ' "no input error marker" || return
    echo "  PASS: edge enter/leave + motion/key/button injection verified (keys=$keys_down buttons=$buttons_down motions=$motions pointer_max_x=$pointer_max_x)"
}

# Preflight SSH and prepare the remote helper/profile dirs.
if [[ "$MODE" == "remote" ]]; then
    command -v ssh >/dev/null 2>&1 || fail_preflight "missing ssh"
    command -v scp >/dev/null 2>&1 || fail_preflight "missing scp"
    if [[ -n "$SSH_PASS" ]]; then
        command -v sshpass >/dev/null 2>&1 || fail_preflight "E2E_SSH_PASS is set but sshpass is missing"
    fi
    if ! ssh_run "true" >/dev/null 2>&1; then
        fail_preflight "cannot connect to remote $REMOTE with non-interactive ssh (set E2E_SSH_PASS or ssh key)"
    fi
    for tool in Xvfb xdotool grep mkdir find; do
        if ! ssh_run "command -v $tool >/dev/null 2>&1"; then
            fail_preflight "missing required remote tool: $tool"
        fi
    done
    REMOTE_HOME="$(ssh_run 'printf %s "$HOME"' 2>/dev/null | tr -d '\r\n')"
    [[ -n "$REMOTE_HOME" ]] || fail_preflight "cannot determine remote home directory"
    RWORK="$REMOTE_HOME/tmp/cooperation-e2e-${STAMP}-remote"
    if ! ssh_run "mkdir -p '$RWORK/profiles' '$RWORK/scenarios' '$RWORK/caches/server' && chmod 700 '$RWORK'" >/dev/null 2>&1; then
        fail_preflight "cannot create remote workdir $RWORK"
    fi
    if ! ssh_run "test -e /tmp/.X11-unix" >/dev/null 2>&1; then
        ssh_run "mkdir -p /tmp/.X11-unix" >/dev/null 2>&1 || true
    fi
    REMOTE_READY=1
    if ! scp_run "$HELPER" "$REMOTE:$RWORK/cooperation_e2e" >/dev/null 2>&1; then
        fail_preflight "failed to copy helper to remote $REMOTE"
    fi
    if ! ssh_run "chmod +x '$RWORK/cooperation_e2e' && test -x '$RWORK/cooperation_e2e'" >/dev/null 2>&1; then
        fail_preflight "remote helper is not executable"
    fi
    if [[ -n "$TARGET_IP_OVERRIDE" ]]; then
        TARGET_IP="$TARGET_IP_OVERRIDE"
    else
        TARGET_IP="${REMOTE#*@}"
    fi
else
    TARGET_IP="127.0.0.1"
fi
if [[ -n "$TARGET_IP_OVERRIDE" && "$MODE" == "local" ]]; then
    TARGET_IP="$TARGET_IP_OVERRIDE"
fi

setup_profiles

TOTAL_SCENARIOS=0
PASSED_SCENARIOS=0
for scenario in $SCENARIOS; do
    TOTAL_SCENARIOS=$((TOTAL_SCENARIOS + 1))
    SCENARIO_FAILED=0
    FAIL_REASON=""
    case "$scenario" in
        file-transfer) run_file_transfer ;;
        clipboard) run_clipboard ;;
        input) run_input ;;
    esac
    # Stop everything from this scenario before the next one.
    stop_local_groups
    if [[ "$MODE" == "remote" ]]; then
        stop_remote_groups
    fi
    if [[ "$SCENARIO_FAILED" -eq 0 ]]; then
        PASSED_SCENARIOS=$((PASSED_SCENARIOS + 1))
    fi
done

echo "Artifacts: $WORKDIR"
if [[ "$MODE" == "remote" && -n "$RWORK" ]]; then
    echo "Remote workdir: $RWORK"
fi
if [[ "$SCENARIO_FAILED" -ne 0 || "$PASSED_SCENARIOS" -ne "$TOTAL_SCENARIOS" ]]; then
    echo "E2E-FAIL: $((TOTAL_SCENARIOS - PASSED_SCENARIOS))/$TOTAL_SCENARIOS scenario(s) failed: $FAIL_REASON"
    exit 1
fi

if [[ "$MODE" == "remote" ]]; then
    REMOTE_DONE_OK=1
fi
echo "E2E-PASS: $PASSED_SCENARIOS/$TOTAL_SCENARIOS scenarios passed (mode=$MODE target=$TARGET_IP file_port=$FILE_PORT)"
exit 0
