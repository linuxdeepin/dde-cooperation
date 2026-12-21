#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: GPL-3.0-or-later
#
# IP direct pairing / trusted-certificate-login end-to-end test.
#
# Usage:
#   tests/e2e/run-ipdirect-e2e.sh --local [options]
#   tests/e2e/run-ipdirect-e2e.sh --remote USER@HOST [options]
#
# Modes:
#   --local          Run two helper processes on this host over loopback with
#                    isolated profiles (two distinct self-signed certificates).
#   --remote USER@HOST
#                    Run the target helper on HOST (via SSH/SCP) and the
#                    requester helper locally, exercising the one-way
#                    requester -> target TCP path with real network endpoints.
#
# Options:
#   --helper PATH        Path to the ipdirect_e2e helper executable.
#   --workdir DIR        Artifact directory (default: ~/tmp/ipdirect-e2e-<ts>).
#   --scenario NAME      Run one scenario: accept, reject, policy, timeout.
#                        Default: all four scenarios.
#   --direct-port N      IP direct port (default: 52596 or $E2E_DIRECT_PORT).
#   --session-port N     Session TLS port (default: 52598 or $E2E_SESSION_PORT).
#   --keep-remote        Keep the remote temporary directory after a pass.
#   --help               Show this help.
#
# Environment:
#   E2E_SSH_PASS         Password for ssh/scp (uses sshpass -e when set).
#                        Otherwise key-based non-interactive SSH is required.
#   E2E_TARGET_IP        Override the target IP used by the requester.
#   E2E_SSH_EXTRA_OPTS   Extra options appended to ssh/scp commands.
#
# Exit codes:
#   0  E2E-PASS
#   1  E2E-FAIL
#   2  E2E-SKIP (preflight/environment problem)
#
# Assertions (real IpDirect::Coordinator + SessionManager/SessionWorker +
# ProtoServer/ProtoClient + SslCertConf, distinct certificates per endpoint):
#   accept:  target prompt contains source IP/device name/6-digit SAS matching
#            requester challenge; accepting pins both fingerprints; normal
#            strict TLS certificate login succeeds; disconnect + reconnect
#            succeeds with no second IP direct prompt.
#   reject:  target rejects; requester receives UserRejected; no trust pinned.
#   policy:  target policy disabled rejects without prompting (PolicyDisabled).
#   timeout: target ignores prompt; requester gets Timeout; no trust pinned.

set -u -o pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"

MODE=""
REMOTE=""
HELPER=""
WORKDIR=""
SCENARIOS="accept reject policy timeout"
DIRECT_PORT="${E2E_DIRECT_PORT:-52596}"
SESSION_PORT="${E2E_SESSION_PORT:-52598}"
KEEP_REMOTE=0
SSH_PASS="${E2E_SSH_PASS:-}"
SSH_EXTRA_OPTS="${E2E_SSH_EXTRA_OPTS:-}"
TARGET_IP_OVERRIDE="${E2E_TARGET_IP:-}"

RWORK=""
ACTIVE_LOCAL_PID=""
ACTIVE_REMOTE_PID=""
CLEANUP_DONE=0
REMOTE_READY=0
REMOTE_DONE_OK=0

usage()
{
    sed -n '4,46p' "$0" | sed 's/^# \{0,1\}//'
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
        --direct-port)
            [[ $# -ge 2 ]] || die_usage "--direct-port requires a number"
            DIRECT_PORT="$2"; shift 2 ;;
        --session-port)
            [[ $# -ge 2 ]] || die_usage "--session-port requires a number"
            SESSION_PORT="$2"; shift 2 ;;
        --keep-remote)
            KEEP_REMOTE=1; shift ;;
        -h|--help)
            usage; exit 0 ;;
        *)
            echo "E2E-SKIP: unknown argument: $1" >&2
            exit 2 ;;
    esac
done

if [[ -z "$MODE" ]]; then
    die_usage "one of --local or --remote USER@HOST is required"
fi

if [[ -z "$HELPER" ]]; then
    if [[ -x "$REPO_DIR/build-rmcompat/tests/e2e/ipdirect_e2e" ]]; then
        HELPER="$REPO_DIR/build-rmcompat/tests/e2e/ipdirect_e2e"
    elif [[ -x "$REPO_DIR/build/tests/e2e/ipdirect_e2e" ]]; then
        HELPER="$REPO_DIR/build/tests/e2e/ipdirect_e2e"
    fi
fi

[[ -n "$HELPER" && -x "$HELPER" ]] || fail_preflight "helper executable not found/executable: ${HELPER:-<unset>} (build tests/e2e/ipdirect_e2e first or pass --helper)"
[[ "$DIRECT_PORT" =~ ^[0-9]+$ && "$DIRECT_PORT" -ge 1 && "$DIRECT_PORT" -le 65535 ]] || fail_preflight "invalid --direct-port: $DIRECT_PORT"
[[ "$SESSION_PORT" =~ ^[0-9]+$ && "$SESSION_PORT" -ge 1 && "$SESSION_PORT" -le 65535 ]] || fail_preflight "invalid --session-port: $SESSION_PORT"
[[ "$DIRECT_PORT" != "$SESSION_PORT" ]] || fail_preflight "--direct-port and --session-port must differ"
for tool in timeout grep sed awk cat mkdir rm kill; do
    command -v "$tool" >/dev/null 2>&1 || fail_preflight "missing required tool: $tool"
done

if [[ -z "$WORKDIR" ]]; then
    WORKDIR="$HOME/tmp/ipdirect-e2e-$(date +%Y%m%d-%H%M%S)"
fi
mkdir -p "$WORKDIR" || fail_preflight "cannot create workdir: $WORKDIR"
WORKDIR="$(cd "$WORKDIR" && pwd)"
STAMP="$(date +%Y%m%d-%H%M%S)"
LOCAL_IP=""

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

cleanup()
{
    [[ "$CLEANUP_DONE" -eq 1 ]] && return
    CLEANUP_DONE=1
    if [[ -n "$ACTIVE_LOCAL_PID" ]]; then
        kill -TERM "$ACTIVE_LOCAL_PID" 2>/dev/null || true
        sleep 0.2
        kill -KILL "$ACTIVE_LOCAL_PID" 2>/dev/null || true
        ACTIVE_LOCAL_PID=""
    fi
    if [[ "$MODE" == "remote" && -n "$ACTIVE_REMOTE_PID" ]]; then
        ssh_run "kill -TERM $ACTIVE_REMOTE_PID 2>/dev/null || true" >/dev/null 2>&1 || true
        ACTIVE_REMOTE_PID=""
    fi
    if [[ "$MODE" == "remote" && "$REMOTE_READY" -eq 1 && "$KEEP_REMOTE" -eq 0 && "$REMOTE_DONE_OK" -eq 1 ]]; then
        ssh_run "rm -rf '$RWORK'" >/dev/null 2>&1 || true
    fi
}
trap cleanup EXIT

if [[ "$MODE" == "remote" ]]; then
    command -v ssh >/dev/null 2>&1 || fail_preflight "missing ssh"
    command -v scp >/dev/null 2>&1 || fail_preflight "missing scp"
    if [[ -n "$SSH_PASS" ]]; then
        command -v sshpass >/dev/null 2>&1 || fail_preflight "E2E_SSH_PASS is set but sshpass is missing"
    fi
    if ! ssh_run "true" >/dev/null 2>&1; then
        fail_preflight "cannot connect to remote $REMOTE with non-interactive ssh (set E2E_SSH_PASS or ssh key)"
    fi
    REMOTE_HOME="$(ssh_run 'printf %s "$HOME"' 2>/dev/null | tr -d '\r\n')"
    [[ -n "$REMOTE_HOME" ]] || fail_preflight "cannot determine remote home directory"
    RWORK="$REMOTE_HOME/tmp/ipdirect-e2e-${STAMP}-remote"
    if ! ssh_run "mkdir -p '$RWORK' && chmod 700 '$RWORK'" >/dev/null 2>&1; then
        fail_preflight "cannot create remote workdir $RWORK"
    fi
    REMOTE_READY=1
    if ! scp_run "$HELPER" "$REMOTE:$RWORK/ipdirect_e2e" >/dev/null 2>&1; then
        fail_preflight "failed to copy helper to remote $REMOTE"
    fi
    if ! ssh_run "chmod +x '$RWORK/ipdirect_e2e' && test -x '$RWORK/ipdirect_e2e'" >/dev/null 2>&1; then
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

compute_local_ip()
{
    if [[ "$MODE" == "local" ]]; then
        echo "127.0.0.1"
        return
    fi
    if command -v ip >/dev/null 2>&1; then
        local src
        src="$(ip -4 route get "$TARGET_IP" 2>/dev/null | awk '{for (i=1;i<=NF;i++) if ($i=="src") {print $(i+1); exit}}')"
        if [[ -n "$src" ]]; then
            echo "$src"
            return
        fi
    fi
    if command -v hostname >/dev/null 2>&1; then
        hostname -I 2>/dev/null | awk '{print $1; exit}'
        return
    fi
    echo "unknown"
}
LOCAL_IP="$(compute_local_ip)"

field_from_line()
{
    # field_from_line FILE PATTERN KEY  -> unquoted value of key="value"
    local file="$1" pattern="$2" key="$3"
    grep -m1 "$pattern" "$file" 2>/dev/null \
        | sed -n "s/.*${key}=\"\\([^\"]*\\)\".*/\\1/p" | head -1
}

count_matches()
{
    local file="$1" pattern="$2"
    grep -c "$pattern" "$file" 2>/dev/null || true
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
        tail -n 25 "$3" >&2 || true
    fi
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

assert_trust_absent()
{
    local scenario="$1" dir="$2" label="$3"
    local f
    for f in "$dir/SSL/Fingerprints/TrustedServers.txt" "$dir/SSL/Fingerprints/TrustedClients.txt"; do
        if [[ -f "$f" ]]; then
            fail_scenario "$scenario" "$label must not have pinned trust: $f" "$f"
            return 1
        fi
    done
    return 0
}

fetch_remote_file()
{
    local remote_path="$1" local_path="$2"
    ssh_run "cat '$remote_path' 2>/dev/null" >"$local_path" 2>/dev/null || true
}

stop_target()
{
    local local_pid="$1"
    if [[ "$MODE" == "local" ]]; then
        if [[ -n "$local_pid" ]]; then
            kill -TERM "$local_pid" 2>/dev/null || true
            for _ in $(seq 1 30); do
                kill -0 "$local_pid" 2>/dev/null || break
                sleep 0.1
            done
            kill -KILL "$local_pid" 2>/dev/null || true
        fi
        ACTIVE_LOCAL_PID=""
    elif [[ -n "$ACTIVE_REMOTE_PID" ]]; then
        ssh_run "kill -TERM $ACTIVE_REMOTE_PID 2>/dev/null || true" >/dev/null 2>&1 || true
        for _ in $(seq 1 30); do
            if ! ssh_run "kill -0 $ACTIVE_REMOTE_PID 2>/dev/null" >/dev/null 2>&1; then
                break
            fi
            sleep 0.1
        done
        ssh_run "kill -KILL $ACTIVE_REMOTE_PID 2>/dev/null || true" >/dev/null 2>&1 || true
        ACTIVE_REMOTE_PID=""
    fi
}

run_scenario()
{
    local scenario="$1"
    local local_scen="$WORKDIR/$scenario"
    local target_log="$local_scen/target.log"
    local requester_log="$local_scen/requester.log"
    local local_target_xdg="$local_scen/target-config"
    local local_req_xdg="$local_scen/requester-config"
    local local_target_cache="$local_scen/target-cache"
    local local_req_cache="$local_scen/requester-cache"
    local remote_scen="$RWORK/$scenario"
    local remote_target_xdg="$remote_scen/target-config"
    local remote_target_cache="$remote_scen/target-cache"
    local target_pid=""
    local policy="allow"
    local prompt_mode="accept"
    local prompt_timeout_ms=20000
    local req_rc=1

    mkdir -p "$local_scen" "$local_target_xdg" "$local_req_xdg" \
        "$local_target_cache" "$local_req_cache"

    case "$scenario" in
        accept)
            ;;
        reject)
            prompt_mode="reject"
            ;;
        policy)
            policy="deny"
            prompt_timeout_ms=20000
            ;;
        timeout)
            prompt_mode="ignore"
            prompt_timeout_ms=1500
            ;;
        *)
            echo "E2E-SKIP: unknown scenario '$scenario' (expected accept|reject|policy|timeout)" >&2
            exit 2
            ;;
    esac

    echo "=== scenario: $scenario ==="
    if [[ "$MODE" == "local" ]]; then
        XDG_CONFIG_HOME="$local_target_xdg" \
        XDG_CACHE_HOME="$local_target_cache" \
        XDG_DATA_HOME="$local_scen/target-data" \
        "$HELPER" --role target \
            --direct-port "$DIRECT_PORT" --session-port "$SESSION_PORT" \
            --device-name "E2E-Target" --policy "$policy" --prompt "$prompt_mode" \
            --prompt-timeout-ms "$prompt_timeout_ms" --run-ms 30000 \
            >"$target_log" 2>&1 &
        target_pid=$!
        ACTIVE_LOCAL_PID="$target_pid"
        local target_xdg_dir="$local_target_xdg/deepin/dde-cooperation"
    else
        ssh_run "rm -rf '$remote_scen'; mkdir -p '$remote_target_xdg' '$remote_target_cache' '$remote_scen/data'" >/dev/null 2>&1 \
            || fail_scenario "$scenario" "cannot create remote scenario dirs" "$target_log"
        ssh_run "XDG_CONFIG_HOME='$remote_target_xdg' XDG_CACHE_HOME='$remote_target_cache' XDG_DATA_HOME='$remote_scen/data' nohup '$RWORK/ipdirect_e2e' --role target --direct-port '$DIRECT_PORT' --session-port '$SESSION_PORT' --device-name 'E2E-Target' --policy '$policy' --prompt '$prompt_mode' --prompt-timeout-ms '$prompt_timeout_ms' --run-ms 30000 >'$remote_scen/target.log' 2>&1 </dev/null & echo \$! > '$remote_scen/target.pid'" >/dev/null 2>&1 \
            || fail_scenario "$scenario" "cannot start remote target helper" "$target_log"
        ACTIVE_REMOTE_PID="$(ssh_run "cat '$remote_scen/target.pid' 2>/dev/null" 2>/dev/null | tr -d '[:space:]')"
        local target_xdg_dir="$remote_target_xdg/deepin/dde-cooperation"
    fi

    if [[ "$SCENARIO_FAILED" -eq 1 ]]; then
        return
    fi

    # Wait until the target helper has both listeners/logging ready.
    local ready=0
    for _ in $(seq 1 100); do
        if [[ "$MODE" == "local" ]]; then
            if grep -q '^E2E_TARGET_READY ' "$target_log" 2>/dev/null; then
                ready=1
                break
            fi
            if [[ -n "$target_pid" ]] && ! kill -0 "$target_pid" 2>/dev/null; then
                break
            fi
        else
            if ssh_run "grep -q '^E2E_TARGET_READY ' '$remote_scen/target.log' 2>/dev/null" >/dev/null 2>&1; then
                ready=1
                break
            fi
        fi
        sleep 0.1
    done
    if [[ "$ready" -ne 1 ]]; then
        if [[ "$MODE" == "remote" ]]; then
            fetch_remote_file "$remote_scen/target.log" "$target_log"
        fi
        fail_scenario "$scenario" "target helper did not become ready" "$target_log"
        stop_target "$target_pid"
        return
    fi
    sleep 0.2

    XDG_CONFIG_HOME="$local_req_xdg" \
    XDG_CACHE_HOME="$local_req_cache" \
    XDG_DATA_HOME="$local_scen/requester-data" \
    timeout 30 "$HELPER" --role requester --peer "$TARGET_IP" \
        --direct-port "$DIRECT_PORT" --session-port "$SESSION_PORT" \
        --device-name "E2E-Requester" --scenario "$scenario" \
        --operation-timeout-ms 12000 --prompt-timeout-ms 3000 \
        >"$requester_log" 2>&1
    req_rc=$?

    # Give the target a brief moment to flush resolved/login markers, then stop it.
    sleep 0.3
    if [[ "$MODE" == "remote" ]]; then
        fetch_remote_file "$remote_scen/target.log" "$target_log"
    fi
    stop_target "$target_pid"
    if [[ "$MODE" == "remote" ]]; then
        fetch_remote_file "$remote_scen/target.log" "$target_log"
    fi

    if [[ "$req_rc" -ne 0 ]]; then
        fail_scenario "$scenario" "requester exited with rc=$req_rc" "$requester_log"
        return
    fi

    if ! grep -q '^E2E_INFO role=target ' "$target_log" 2>/dev/null; then
        fail_scenario "$scenario" "missing target helper INFO/READY output" "$target_log"
        return
    fi
    if ! grep -q '^E2E_INFO role=requester ' "$requester_log" 2>/dev/null; then
        fail_scenario "$scenario" "missing requester helper INFO output" "$requester_log"
        return
    fi

    local target_fp requester_fp
    target_fp="$(field_from_line "$target_log" '^E2E_INFO role=target ' 'fingerprint')"
    requester_fp="$(field_from_line "$requester_log" '^E2E_INFO role=requester ' 'fingerprint')"
    if [[ -z "$target_fp" || -z "$requester_fp" ]]; then
        fail_scenario "$scenario" "missing local certificate fingerprints" "$requester_log"
        return
    fi
    if [[ "$target_fp" == "$requester_fp" ]]; then
        fail_scenario "$scenario" "target and requester must use distinct certificates" "$requester_log"
        return
    fi

    local target_prompt_count challenge_sas result_sas prompt_source prompt_device server_device
    target_prompt_count="$(count_matches "$target_log" '^E2E_TARGET_PROMPT ')"
    challenge_sas="$(field_from_line "$requester_log" '^E2E_REQ_CHALLENGE ' 'sas')"
    result_sas="$(field_from_line "$requester_log" '^E2E_REQ_RESULT ' 'sas')"
    server_device="$(field_from_line "$requester_log" '^E2E_REQ_RESULT ' 'server_device')"

    case "$scenario" in
        accept)
            assert_eq "$scenario" "$target_prompt_count" 1 "target prompt count" "$target_log" || return
            assert_eq "$scenario" "$server_device" "E2E-Target" "requester sees target device" "$requester_log" || return
            assert_eq "$scenario" "$(field_from_line "$requester_log" '^E2E_REQ_CHALLENGE ' 'server_device')" "E2E-Target" "challenge server device" "$requester_log" || return
            prompt_source="$(field_from_line "$target_log" '^E2E_TARGET_PROMPT ' 'source_ip')"
            prompt_device="$(field_from_line "$target_log" '^E2E_TARGET_PROMPT ' 'device_name')"
            assert_eq "$scenario" "$prompt_source" "$LOCAL_IP" "prompt source IP" "$target_log" || return
            assert_eq "$scenario" "$prompt_device" "E2E-Requester" "prompt device name" "$target_log" || return
            [[ "$challenge_sas" =~ ^[0-9]{6}$ ]] || { fail_scenario "$scenario" "SAS is not 6 digits: '$challenge_sas'" "$requester_log"; return; }
            assert_eq "$scenario" "$(field_from_line "$target_log" '^E2E_TARGET_PROMPT ' 'sas')" "$challenge_sas" "target/requester SAS match" "$target_log" || return
            assert_eq "$scenario" "$result_sas" "$challenge_sas" "result SAS match" "$requester_log" || return
            assert_grep "$scenario" "$target_log" '^E2E_TARGET_RESOLVED .* accepted=1 ' "target accepted" || return
            assert_grep "$scenario" "$requester_log" '^E2E_REQ_DONE scenario=accept accepted=1 challenges=1 sas_match=1$' "requester done marker" || return
            assert_grep "$scenario" "$requester_log" '^E2E_REQ_CONNECT rc=0$' "initial trusted login" || return
            assert_grep "$scenario" "$requester_log" '^E2E_REQ_RECONNECT rc=0$' "trusted reconnect" || return
            assert_grep "$scenario" "$requester_log" '^E2E_REQ_LOGIN index=1 success=1' "first login response" || return
            assert_grep "$scenario" "$requester_log" '^E2E_REQ_LOGIN index=2 success=1' "reconnect login response" || return
            local target_logins
            target_logins="$(count_matches "$target_log" '^E2E_TARGET_LOGIN .* success=1 ')"
            if [[ "$target_logins" -lt 2 ]]; then
                fail_scenario "$scenario" "target expected >=2 successful logins, got $target_logins" "$target_log"
                return
            fi
            # Trust files are role-isolated and pinned after accept.
            local target_trust="$target_xdg_dir/SSL/Fingerprints/TrustedClients.txt"
            local req_trust="$local_req_xdg/deepin/dde-cooperation/SSL/Fingerprints/TrustedServers.txt"
            if [[ "$MODE" == "remote" ]]; then
                local remote_trust_content
                remote_trust_content="$(ssh_run "cat '$target_trust' 2>/dev/null" 2>/dev/null || true)"
                if [[ "$remote_trust_content" != *"$requester_fp"* ]]; then
                    fail_scenario "$scenario" "target TrustedClients does not contain requester fingerprint" "$target_log"
                    return
                fi
            else
                if [[ ! -f "$target_trust" ]] || ! grep -qF "$requester_fp" "$target_trust"; then
                    fail_scenario "$scenario" "target TrustedClients does not contain requester fingerprint" "$target_log"
                    return
                fi
            fi
            if [[ ! -f "$req_trust" ]] || ! grep -qF "$target_fp" "$req_trust"; then
                fail_scenario "$scenario" "requester TrustedServers does not contain target fingerprint" "$requester_log"
                return
            fi
            ;;
        reject)
            assert_eq "$scenario" "$target_prompt_count" 1 "target prompt count" "$target_log" || return
            assert_grep "$scenario" "$requester_log" '^E2E_REQ_RESULT accepted=0 reason="UserRejected"' "requester UserRejected result" || return
            assert_grep "$scenario" "$target_log" '^E2E_TARGET_RESOLVED .* accepted=0 reason="UserRejected"' "target UserRejected resolution" || return
            assert_eq "$scenario" "$(count_matches "$target_log" '^E2E_TARGET_LOGIN .* success=1 ')" 0 "no target login on reject" "$target_log" || return
            if [[ "$MODE" == "remote" ]]; then
                if ssh_run "test -f '$target_xdg_dir/SSL/Fingerprints/TrustedClients.txt' || test -f '$target_xdg_dir/SSL/Fingerprints/TrustedServers.txt'" >/dev/null 2>&1; then
                    fail_scenario "$scenario" "target pinned trust despite rejection" "$target_log"
                    return
                fi
            else
                assert_trust_absent "$scenario" "$target_xdg_dir" "target" || return
            fi
            assert_trust_absent "$scenario" "$local_req_xdg/deepin/dde-cooperation" "requester" || return
            ;;
        policy)
            assert_eq "$scenario" "$target_prompt_count" 0 "target prompt count" "$target_log" || return
            assert_grep "$scenario" "$requester_log" '^E2E_REQ_RESULT accepted=0 reason="PolicyDisabled"' "requester PolicyDisabled result" || return
            assert_eq "$scenario" "$(count_matches "$target_log" '^E2E_TARGET_LOGIN .* success=1 ')" 0 "no target login on policy deny" "$target_log" || return
            if [[ "$MODE" == "remote" ]]; then
                if ssh_run "test -f '$target_xdg_dir/SSL/Fingerprints/TrustedClients.txt' || test -f '$target_xdg_dir/SSL/Fingerprints/TrustedServers.txt'" >/dev/null 2>&1; then
                    fail_scenario "$scenario" "target pinned trust despite policy deny" "$target_log"
                    return
                fi
            else
                assert_trust_absent "$scenario" "$target_xdg_dir" "target" || return
            fi
            assert_trust_absent "$scenario" "$local_req_xdg/deepin/dde-cooperation" "requester" || return
            ;;
        timeout)
            assert_eq "$scenario" "$target_prompt_count" 1 "target prompt count" "$target_log" || return
            assert_grep "$scenario" "$requester_log" '^E2E_REQ_RESULT accepted=0 reason="Timeout"' "requester Timeout result" || return
            assert_grep "$scenario" "$target_log" '^E2E_TARGET_RESOLVED .* accepted=0 reason="Timeout"' "target Timeout resolution" || return
            assert_eq "$scenario" "$(count_matches "$target_log" '^E2E_TARGET_LOGIN .* success=1 ')" 0 "no target login on timeout" "$target_log" || return
            if [[ "$MODE" == "remote" ]]; then
                if ssh_run "test -f '$target_xdg_dir/SSL/Fingerprints/TrustedClients.txt' || test -f '$target_xdg_dir/SSL/Fingerprints/TrustedServers.txt'" >/dev/null 2>&1; then
                    fail_scenario "$scenario" "target pinned trust despite timeout" "$target_log"
                    return
                fi
            else
                assert_trust_absent "$scenario" "$target_xdg_dir" "target" || return
            fi
            assert_trust_absent "$scenario" "$local_req_xdg/deepin/dde-cooperation" "requester" || return
            ;;
    esac
}

TOTAL_SCENARIOS=0
PASSED_SCENARIOS=0
for scenario in $SCENARIOS; do
    TOTAL_SCENARIOS=$((TOTAL_SCENARIOS + 1))
    SCENARIO_FAILED=0
    FAIL_REASON=""
    run_scenario "$scenario"
    if [[ "$SCENARIO_FAILED" -eq 0 ]]; then
        PASSED_SCENARIOS=$((PASSED_SCENARIOS + 1))
    fi
done

echo "Artifacts: $WORKDIR"
if [[ "$MODE" == "remote" && -n "$RWORK" ]]; then
    echo "Remote workdir: $RWORK"
fi
if [[ "$SCENARIO_FAILED" -ne 0 || "$PASSED_SCENARIOS" -ne "$TOTAL_SCENARIOS" ]]; then
    echo "E2E-FAIL: $((TOTAL_SCENARIOS - PASSED_SCENARIOS))/$TOTAL_SCENARIOS scenario(s) failed:$FAIL_REASON"
    exit 1
fi

# All scenarios passed: allow the cleanup trap to remove remote temp dir.
if [[ "$MODE" == "remote" ]]; then
    REMOTE_READY=1
    REMOTE_DONE_OK=1
fi
echo "E2E-PASS: $PASSED_SCENARIOS/$TOTAL_SCENARIOS scenarios passed (mode=$MODE target=$TARGET_IP requester_ip=$LOCAL_IP)"
exit 0
