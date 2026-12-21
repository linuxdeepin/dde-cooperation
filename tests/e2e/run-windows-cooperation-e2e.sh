#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# True UI-level UOS <-> Windows cooperation + clipboard + file-transfer E2E.
#
# Companion of run-ui-cooperation-e2e.sh (UOS <-> UOS). The local UOS app runs
# under an isolated Xvfb display and the remote Windows app runs on the real
# interactive desktop; both are operated through their real UI:
#   1. type the Windows IP into the local search box and accept the IP direct
#      prompt on Windows;
#   2. verify both endpoints pinned the peer certificate in both TLS role
#      databases;
#   3. connect the device row and accept the cooperation notification;
#   4. verify clipboard UOS -> Windows and Windows -> UOS;
#   5. click Send files, choose a payload through the real file dialog, accept
#      the Windows transfer notification and verify size + sha256 of the result.
#
# Windows UI operations go through a small PowerShell agent that runs in the
# interactive desktop session (a scheduled task) and executes command scripts
# dropped over SSH, because UIAutomation cannot reach the interactive desktop
# from an SSH (session 0) shell. All Windows controls are located through UIA
# AutomationId/Name properties, so the script is independent of screen
# resolution, DPI scaling and window placement. The local X11 side uses
# window-relative coordinates and measures dialog geometry at run time like
# the UOS <-> UOS script.
#
# Usage:
#   tests/e2e/run-windows-cooperation-e2e.sh --windows USER@HOST --windows-pass PASS [options]
#
# Options:
#   --windows USER@HOST    Windows host (required).
#   --windows-pass PASS    SSH password for the Windows host.
#   --windows-app PATH     Windows dde-cooperation.exe (auto-detected if omitted).
#   --local-app PATH       Local UOS application binary.
#   --local-ip IP          Override the local IPv4 address reported to Windows.
#   --windows-user USER    Windows account that owns the desktop session
#                          (default: the SSH user).
#   --workdir DIR          Artifact directory (default ~/tmp/win-cooperation-e2e-*).
#   --resolution WxH       Local Xvfb resolution (default 1280x900).
#   --keep-windows         Keep the Windows temporary directory after a pass.
#   --keep-agent           Leave the helper agent task running after the run.
#   --help                 Show this help.
#
# Environment:
#   E2E_WINDOWS_PASS       Same as --windows-pass.
#   E2E_SSH_EXTRA_OPTS     Extra options appended to ssh/scp commands.
#   E2E_AGENT_TASK         Windows scheduled task name for the UIA agent
#                          (default DDE-E2E-Agent).
#   E2E_APP_TASK           Windows scheduled task name for the app launcher
#                          (default DDE-E2E-App).
#
# Requirements:
#   Local: Xvfb, xdotool, xclip, scrot, xwininfo, dbus-daemon, python3 with
#   python3-dbus + python3-gi, openssh-client plus either sshpass or expect.
#   Windows: OpenSSH server, PowerShell 5.1, an unlocked interactive desktop
#   session and a built dde-cooperation (Release output directory).
#
# Exit codes:
#   0  E2E-PASS
#   1  E2E-FAIL
#   2  E2E-SKIP (preflight/environment problem)

set -u -o pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"
MOCK_SCRIPT="$SCRIPT_DIR/mock_notifications.py"

WIN_TARGET=""
WIN_PASS="${E2E_WINDOWS_PASS:-}"
WIN_APP=""
WIN_USER=""
LOCAL_APP=""
LOCAL_IP_OVERRIDE=""
WORKDIR=""
KEEP_WINDOWS=0
KEEP_AGENT=0
RESOLUTION="1280x900"
SSH_EXTRA_OPTS="${E2E_SSH_EXTRA_OPTS:-}"
AGENT_TASK="${E2E_AGENT_TASK:-DDE-E2E-Agent}"
APP_TASK="${E2E_APP_TASK:-DDE-E2E-App}"

STAMP="$(date +%Y%m%d-%H%M%S)-$$"
TAG="$(date +%H%M%S)-$$"
RUN=""
LDISPLAY=""
LBUS=""
LMAIN=""
LOCAL_XVFB_PID=""
LOCAL_BUS_PID=""
LOCAL_MOCK_PID=""
LOCAL_APP_PID=""
LOCAL_PIDS=()
WIN_READY=0
WIN_DONE_OK=0
CLEANUP_DONE=0
WHOME=""
WTMP=""
AGENT_DIR=""
WIN_FP=""
WIN_LOG=""
WIN_DL=""
FP_BACKED_UP=0
ACCEPTS=0

usage()
{
    sed -n '5,64p' "$0" | sed 's/^# \{0,1\}//'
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
        --windows) [[ $# -ge 2 ]] || die_usage "--windows requires USER@HOST"; WIN_TARGET="$2"; shift 2 ;;
        --windows-pass) [[ $# -ge 2 ]] || die_usage "--windows-pass requires a value"; WIN_PASS="$2"; shift 2 ;;
        --windows-app) [[ $# -ge 2 ]] || die_usage "--windows-app requires a path"; WIN_APP="$2"; shift 2 ;;
        --windows-user) [[ $# -ge 2 ]] || die_usage "--windows-user requires a value"; WIN_USER="$2"; shift 2 ;;
        --local-app) [[ $# -ge 2 ]] || die_usage "--local-app requires a path"; LOCAL_APP="$2"; shift 2 ;;
        --local-ip) [[ $# -ge 2 ]] || die_usage "--local-ip requires an address"; LOCAL_IP_OVERRIDE="$2"; shift 2 ;;
        --workdir) [[ $# -ge 2 ]] || die_usage "--workdir requires a path"; WORKDIR="$2"; shift 2 ;;
        --resolution) [[ $# -ge 2 ]] || die_usage "--resolution requires WxH"; RESOLUTION="$2"; shift 2 ;;
        --keep-windows) KEEP_WINDOWS=1; shift ;;
        --keep-agent) KEEP_AGENT=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) die_usage "unknown argument: $1" ;;
    esac
done

[[ -n "$WIN_TARGET" && "$WIN_TARGET" == *@* ]] || die_usage "--windows USER@HOST is required"
WIN_HOST="${WIN_TARGET#*@}"
WIN_SSH_USER="${WIN_TARGET%@*}"
[[ -n "$WIN_USER" ]] || WIN_USER="$WIN_SSH_USER"

if [[ -z "$LOCAL_APP" ]]; then
    for cand in \
        "$REPO_DIR/build-local/src/apps/dde-cooperation/dde-cooperation" \
        "$REPO_DIR/build/src/apps/dde-cooperation/dde-cooperation" \
        "/usr/bin/dde-cooperation"; do
        if [[ -x "$cand" ]]; then LOCAL_APP="$cand"; break; fi
    done
fi
[[ -n "$LOCAL_APP" && -x "$LOCAL_APP" ]] || fail_preflight "local application binary not found/executable (pass --local-app)"
[[ -x "$MOCK_SCRIPT" ]] || fail_preflight "missing helper: $MOCK_SCRIPT"

for tool in timeout grep sed awk cat mkdir rm kill sha256sum scrot Xvfb xdotool \
            xclip xwininfo dbus-daemon gdbus python3 ssh scp find tr; do
    command -v "$tool" >/dev/null 2>&1 || fail_preflight "missing required local tool: $tool"
done
if [[ -n "$WIN_PASS" ]]; then
    if ! command -v sshpass >/dev/null 2>&1 && ! command -v expect >/dev/null 2>&1; then
        fail_preflight "password authentication needs sshpass or expect"
    fi
fi
python3 -c 'import dbus, gi; from gi.repository import GLib' >/dev/null 2>&1 \
    || fail_preflight "local python3 lacks python3-dbus/python3-gi"

if [[ -z "$WORKDIR" ]]; then
    WORKDIR="$HOME/tmp/win-cooperation-e2e-$STAMP"
fi
mkdir -p "$WORKDIR" || fail_preflight "cannot create workdir: $WORKDIR"
WORKDIR="$(cd "$WORKDIR" && pwd)"
RUN="$WORKDIR/run-$STAMP"
mkdir -p "$RUN/home/Downloads" "$RUN/xdg-config" "$RUN/xdg-cache" "$RUN/xdg-data" \
         "$RUN/runtime" "$RUN/shots" "$RUN/payload" "$RUN/local" || fail_preflight "cannot create run dir: $RUN"
chmod 700 "$RUN/runtime"

# ---------------------------------------------------------------------------
# SSH/SCP helpers (password via sshpass or expect, key authentication without).
# ---------------------------------------------------------------------------
if [[ -n "$WIN_PASS" ]] && ! command -v sshpass >/dev/null 2>&1; then
    cat >"$RUN/win_ssh.exp" <<'EXP'
#!/usr/bin/expect -f
set timeout 900
set pw $env(WINPW)
set opts {}
catch { set opts [split $env(WIN_SSH_OPTS)] }
log_user 0
spawn ssh -o StrictHostKeyChecking=accept-new -o ConnectTimeout=15 {*}$opts $env(WIN_TARGET) [lindex $argv 0]
expect {
  -re "(?i)password" { send -- "$pw\r" }
  timeout { puts "TIMEOUT waiting for password prompt"; exit 2 }
  eof { puts "SSH-FAILED before password prompt"; exit 3 }
}
log_user 1
expect eof
catch wait result
exit [lindex $result 3]
EXP
    cat >"$RUN/win_scp.exp" <<'EXP'
#!/usr/bin/expect -f
set timeout 900
set pw $env(WINPW)
set opts {}
catch { set opts [split $env(WIN_SSH_OPTS)] }
spawn scp -o StrictHostKeyChecking=accept-new {*}$opts [lindex $argv 0] $env(WIN_TARGET):[lindex $argv 1]
expect {
  -re "(?i)password" { send -- "$pw\r" }
  timeout { puts "TIMEOUT waiting for password prompt"; exit 2 }
  eof { puts "SCP-FAILED before password prompt"; exit 3 }
}
expect eof
catch wait result
exit [lindex $result 3]
EXP
    chmod +x "$RUN/win_ssh.exp" "$RUN/win_scp.exp"
fi

win_ssh()
{
    local cmd="$1"
    if [[ -n "$WIN_PASS" ]]; then
        if command -v sshpass >/dev/null 2>&1; then
            SSHPASS="$WIN_PASS" sshpass -e ssh -o ConnectTimeout=15 -o LogLevel=ERROR \
                -o StrictHostKeyChecking=accept-new $SSH_EXTRA_OPTS "$WIN_TARGET" "$cmd"
        else
            WINPW="$WIN_PASS" WIN_SSH_OPTS="$SSH_EXTRA_OPTS" WIN_TARGET="$WIN_TARGET" \
                expect "$RUN/win_ssh.exp" "$cmd"
        fi
    else
        ssh -o BatchMode=yes -o ConnectTimeout=15 -o LogLevel=ERROR $SSH_EXTRA_OPTS "$WIN_TARGET" "$cmd"
    fi
}

win_scp()
{
    local src="$1" dst="$2"
    if [[ -n "$WIN_PASS" ]]; then
        if command -v sshpass >/dev/null 2>&1; then
            SSHPASS="$WIN_PASS" sshpass -e scp -o ConnectTimeout=15 -o LogLevel=ERROR \
                -o StrictHostKeyChecking=accept-new $SSH_EXTRA_OPTS "$src" "$WIN_TARGET:$dst"
        else
            WINPW="$WIN_PASS" WIN_SSH_OPTS="$SSH_EXTRA_OPTS" WIN_TARGET="$WIN_TARGET" \
                expect "$RUN/win_scp.exp" "$src" "$dst"
        fi
    else
        scp -o BatchMode=yes -o ConnectTimeout=15 -o LogLevel=ERROR $SSH_EXTRA_OPTS "$src" "$WIN_TARGET:$dst"
    fi
}

# Enqueue a PowerShell command for the agent (asynchronous). The agent
# executes one command at a time from AGENT_DIR; agent_wait collects the
# result. Acceptors must be started before the action that raises the UI.
agent_start()
{
    local name="$1" content="$2"
    printf '%s\n' "$content" >"$RUN/agent-cmd.ps1"
    win_scp "$RUN/agent-cmd.ps1" "$AGENT_DIR/cmd.ps1.tmp" >"$RUN/agent-scp.log" 2>&1 \
        || fail_step "cannot upload agent command $name"
    # Keep each cmd.exe invocation simple: complex compound one-liners are
    # parsed unreliably by cmd.
    win_ssh "del \"$AGENT_DIR\\result.txt\" 2>nul" >/dev/null 2>&1 || true
    win_ssh "move /y \"$AGENT_DIR\\cmd.ps1.tmp\" \"$AGENT_DIR\\cmd.ps1\"" >/dev/null 2>&1 \
        || fail_step "cannot enqueue agent command $name"
}

agent_wait()
{
    local name="$1" timeout_s="$2" i
    for ((i = 0; i < timeout_s * 2; ++i)); do
        if win_ssh "if exist \"$AGENT_DIR\\result.txt\" (type \"$AGENT_DIR\\result.txt\") else (echo __PENDING__)" 2>/dev/null \
            | tr -d '\r' >"$RUN/agent-result.txt"; then
            if ! grep -q '__PENDING__' "$RUN/agent-result.txt"; then
                # The agent writes UTF-8 with a BOM (not always on line 1);
                # strip it for pattern checks.
                sed -i 's/\xEF\xBB\xBF//g' "$RUN/agent-result.txt" 2>/dev/null || true
                cat "$RUN/agent-result.txt"
                return 0
            fi
        fi
        sleep 0.5
    done
    fail_step "agent command $name timed out after ${timeout_s}s"
}

# Run a command and wait for its result (used for clipboard operations).
agent_cmd()
{
    local name="$1" timeout_s="$2" content="$3"
    agent_start "$name" "$content"
    agent_wait "$name" "$timeout_s"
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

restore_windows_state()
{
    [[ "$WIN_READY" -eq 1 ]] || return 0
    if [[ "$FP_BACKED_UP" -eq 1 ]]; then
        win_ssh "copy /y \"$AGENT_DIR\\fp\\TrustedServers.txt\" \"$WIN_FP\\TrustedServers.txt\" >nul & copy /y \"$AGENT_DIR\\fp\\TrustedClients.txt\" \"$WIN_FP\\TrustedClients.txt\" >nul" >/dev/null 2>&1 || true
    fi
    win_ssh "taskkill /f /im dde-cooperation.exe >nul 2>&1 & schtasks /end /tn \"$AGENT_TASK\" >nul 2>&1" >/dev/null 2>&1 || true
}

cleanup()
{
    [[ "$CLEANUP_DONE" -eq 1 ]] && return
    CLEANUP_DONE=1
    kill_local_pids
    restore_windows_state
    if [[ "$WIN_READY" -eq 1 && "$WIN_DONE_OK" -eq 1 && "$KEEP_WINDOWS" -eq 0 ]]; then
        win_ssh "rmdir /s /q \"$WTMP\" 2>nul" >/dev/null 2>&1 || true
    fi
}

trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

fail_step()
{
    echo "E2E-FAIL: $*" >&2
    if [[ -n "$RUN" && -f "$RUN/local-app.log" ]]; then
        echo "--- local app log (tail) ---" >&2
        tail -n 25 "$RUN/local-app.log" >&2 || true
    fi
    if [[ "$WIN_READY" -eq 1 ]]; then
        echo "--- windows app log (tail) ---" >&2
        win_ssh "powershell -c \"Get-Content '$WIN_LOG' -Tail 25\"" >&2 2>/dev/null || true
    fi
    exit 1
}

# ---------------------------------------------------------------------------
# Local X11 helpers.
# ---------------------------------------------------------------------------
local_win_id()
{
    DISPLAY=":$LDISPLAY" xwininfo -root -tree 2>/dev/null \
        | awk -v g="$1+" 'index($0,g){print $1; exit}'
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

local_visible_ids()
{
    DISPLAY=":$LDISPLAY" xwininfo -root -tree 2>/dev/null \
        | sed -n 's/^ *\(0x[0-9a-f][0-9a-f]*\) .* [0-9][0-9]*x[0-9][0-9]*+.*/\1/p'
}

local_shot()
{
    DISPLAY=":$LDISPLAY" scrot "$RUN/shots/$1.png" >/dev/null 2>&1 || true
}

local_clip_set()
{
    local value="$1"
    ( printf '%s' "$value" | DISPLAY=":$LDISPLAY" xclip -selection clipboard -i >"$RUN/xclip.log" 2>&1 & )
}

wait_local_clip()
{
    local expected="$1" i value
    for ((i = 0; i < 100; ++i)); do
        value="$(DISPLAY=":$LDISPLAY" timeout 1 xclip -selection clipboard -o 2>/dev/null | tr -d '\r\n')"
        [[ "$value" == "$expected" ]] && return 0
        sleep 0.1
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

# ---------------------------------------------------------------------------
# Preflight: Windows connectivity, tools, app binary, free single-instance.
# ---------------------------------------------------------------------------
if ! win_ssh "echo __WIN_OK__" 2>"$RUN/ssh.log" | tr -d '\r\n' | grep -q '__WIN_OK__'; then
    fail_preflight "cannot connect to Windows $WIN_TARGET (pass --windows-pass or set up an ssh key)"
fi

WHOME="$(win_ssh 'echo %USERPROFILE%' 2>/dev/null | tr -d '\r\n')"
[[ -n "$WHOME" ]] || fail_preflight "cannot determine Windows user profile directory"
WHOME="${WHOME//\\//}"
WIN_FP="$WHOME/AppData/Local/deepin/dde-cooperation/SSL/Fingerprints"
WIN_LOG="$WHOME/AppData/Local/cache/deepin/dde-cooperation/dde-cooperation.log"
WIN_DL="$WHOME/Downloads"

if [[ -z "$WIN_APP" ]]; then
    for cand in \
        "$WHOME/dde-coop-build/output/dde-cooperation/Release/dde-cooperation.exe" \
        "$WHOME/AppData/Local/Programs/dde-cooperation/dde-cooperation.exe" \
        "C:/Program Files/dde-cooperation/dde-cooperation.exe"; do
        if win_ssh "if exist \"${cand//\//\\}\" (exit 0) else (exit 1)" >/dev/null 2>&1; then
            WIN_APP="$cand"; break
        fi
    done
fi
[[ -n "$WIN_APP" ]] || fail_preflight "Windows dde-cooperation.exe not found (pass --windows-app)"
WIN_APP_W="${WIN_APP//\//\\}"
WIN_APP_DIR_W="$(dirname "$WIN_APP")"
WIN_APP_DIR_W="${WIN_APP_DIR_W//\//\\}"

if ! win_ssh "where powershell >nul 2>&1" >/dev/null 2>&1; then
    fail_preflight "PowerShell is not available on Windows"
fi
if win_ssh "tasklist | findstr /i dde-cooperation" 2>/dev/null | grep -qi dde-cooperation; then
    fail_preflight "a dde-cooperation process is already running on Windows; left untouched"
fi
if ! win_ssh "powershell -c \"if (Get-Process explorer -ErrorAction SilentlyContinue) { echo __DESKTOP__ }\"" 2>/dev/null | grep -q '__DESKTOP__'; then
    fail_preflight "no unlocked interactive desktop session on Windows (the UIA agent needs one)"
fi

if pgrep -x dde-cooperation >/dev/null 2>&1; then
    fail_preflight "a dde-cooperation process is already running on this host; UI E2E needs a free single-instance slot"
fi

show_winlog_tail()
{
    win_ssh "powershell -c \"Get-Content '$WIN_LOG' -Tail ${1:-25}\"" 2>/dev/null | tr -d '\r' || true
}

# ---------------------------------------------------------------------------
# Windows agent setup: interactive scheduled task polling for command files.
# ---------------------------------------------------------------------------
WTMP="$WHOME/tmp/dde-e2e-$STAMP"
AGENT_DIR="$WTMP/agent"
win_ssh "mkdir \"${WTMP//\//\\}\" 2>nul & mkdir \"${AGENT_DIR//\//\\}\" 2>nul & mkdir \"${AGENT_DIR//\//\\}\\fp\" 2>nul" >/dev/null 2>&1 \
    || fail_preflight "cannot create Windows temporary directory $WTMP"
WIN_READY=1

cat >"$RUN/agent.ps1" <<'AGENT'
$base = Split-Path -Parent $MyInvocation.MyCommand.Path
while ($true) {
    $cmd = Join-Path $base 'cmd.ps1'
    if (Test-Path $cmd) {
        $run = Join-Path $base 'cmd_running.ps1'
        Move-Item -Force $cmd $run
        $out = Join-Path $base 'result.txt'
        $tmp = Join-Path $base 'result.txt.tmp'
        try {
            & $run *>&1 | Out-File $tmp -Encoding UTF8
        } catch {
            "ERROR: $_" | Out-File $tmp -Encoding UTF8
        }
        # Publish the result atomically so pollers never see a partial file.
        Move-Item -Force $tmp $out
        Remove-Item -Force $run
    }
    Start-Sleep -Milliseconds 300
}
AGENT

cat >"$RUN/setup_tasks.ps1" <<'SETUP'
param([string]$AgentDir, [string]$AgentTask, [string]$AppBat, [string]$AppTask, [string]$WinUser)
$agentAction = New-ScheduledTaskAction -Execute 'powershell.exe' `
    -Argument ('-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "' + $AgentDir + '\agent.ps1"')
$principal = New-ScheduledTaskPrincipal -UserId $WinUser -LogonType Interactive -RunLevel Highest
Register-ScheduledTask -TaskName $AgentTask -Action $agentAction -Principal $principal -Force | Out-Null
$appAction = New-ScheduledTaskAction -Execute $AppBat
Register-ScheduledTask -TaskName $AppTask -Action $appAction -Principal $principal -Force | Out-Null
Start-ScheduledTask -TaskName $AgentTask
Write-Output 'tasks-ready'
SETUP

# The deployed output directory carries most runtime DLLs, but the IP direct
# prompt needs the rest of the usual runtime search path (OpenSSL, zlib, Qt).
cat >"$RUN/start_app.bat" <<BAT
@echo off
set PATH=$WIN_APP_DIR_W;%PATH%
if exist "C:\\Program Files\\OpenSSL-Win64\\bin" set PATH=C:\\Program Files\\OpenSSL-Win64\\bin;%PATH%
if exist "%USERPROFILE%\\zlib-install\\bin" set PATH=%USERPROFILE%\\zlib-install\\bin;%PATH%
for /d %%d in (C:\\Qt6\\*) do for /d %%e in ("%%d\\msvc*_64") do if exist "%%e\\bin" set PATH=%%e\\bin;%PATH%
start "" "$WIN_APP_W"
BAT

win_scp "$RUN/agent.ps1" "$AGENT_DIR/agent.ps1" >/dev/null 2>&1 || fail_preflight "cannot upload agent"
win_scp "$RUN/setup_tasks.ps1" "$WTMP/setup_tasks.ps1" >/dev/null 2>&1 || fail_preflight "cannot upload task setup"
win_scp "$RUN/start_app.bat" "$WTMP/start_app.bat" >/dev/null 2>&1 || fail_preflight "cannot upload app launcher"

win_ssh "powershell -NoProfile -ExecutionPolicy Bypass -File \"${WTMP//\//\\}\\setup_tasks.ps1\" -AgentDir \"${AGENT_DIR//\//\\}\" -AgentTask \"$AGENT_TASK\" -AppBat \"${WTMP//\//\\}\\start_app.bat\" -AppTask \"$APP_TASK\" -WinUser \"$WIN_USER\"" 2>&1 | tr -d '\r' | grep -q 'tasks-ready' \
    || fail_preflight "cannot register the Windows helper tasks (an interactive session of $WIN_USER is required)"

# Back up and clear the peer trust databases so the run exercises a fresh
# IP direct pairing. Restored on exit.
if win_ssh "if exist \"$WIN_FP\\TrustedServers.txt\" (copy /y \"$WIN_FP\\TrustedServers.txt\" \"$AGENT_DIR\\fp\\TrustedServers.txt\" >nul) & if exist \"$WIN_FP\\TrustedClients.txt\" (copy /y \"$WIN_FP\\TrustedClients.txt\" \"$AGENT_DIR\\fp\\TrustedClients.txt\" >nul) & type nul > \"$WIN_FP\\TrustedServers.txt\" & type nul > \"$WIN_FP\\TrustedClients.txt\"" >/dev/null 2>&1; then
    FP_BACKED_UP=1
fi

# ---------------------------------------------------------------------------
# Start the local isolated session bus, notification mock, Xvfb and app.
# ---------------------------------------------------------------------------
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

env -i PATH="$PATH" LANG="${LANG:-C.UTF-8}" HOME="$RUN/home" USER="${USER:-$(id -un)}" \
    DISPLAY=":$LDISPLAY" DESKMESH_BACKEND=x11 \
    XDG_CONFIG_HOME="$RUN/xdg-config" XDG_CACHE_HOME="$RUN/xdg-cache" \
    XDG_DATA_HOME="$RUN/xdg-data" XDG_RUNTIME_DIR="$RUN/runtime" \
    DBUS_SESSION_BUS_ADDRESS="$LBUS" QT_QPA_PLATFORM=xcb \
    "$LOCAL_APP" >"$RUN/local-app.log" 2>&1 &
LOCAL_APP_PID=$!
LOCAL_PIDS+=("$LOCAL_APP_PID")

win_ssh "schtasks /run /tn \"$APP_TASK\"" >/dev/null 2>&1 || fail_step "cannot start the Windows application task"
for ((i = 0; i < 100; ++i)); do
    if win_ssh "tasklist | findstr /i dde-cooperation" 2>/dev/null | grep -qi dde-cooperation; then break; fi
    sleep 0.1
done
win_ssh "tasklist | findstr /i dde-cooperation" 2>/dev/null | grep -qi dde-cooperation \
    || fail_step "Windows application did not start"

# The Windows IP direct prompt is only reliable once the app has finished its
# background startup (observed empirically); give it a settle period.
SETTLE_SECONDS="${E2E_WINDOWS_SETTLE_SECONDS:-25}"
echo "Waiting ${SETTLE_SECONDS}s for the Windows application to settle..."
sleep "$SETTLE_SECONDS"

echo "Waiting for the local application main window..."
LMAIN="$(wait_local_win "500x630" 300)" || fail_step "local application main window did not appear"
sleep 0.4
dismiss_local_feature || fail_step "could not dismiss the local first-run feature dialog"
sleep 0.2
local_shot "01-local-main"

# The local endpoint address used for pairing/transfer.
LOCAL_IP="${LOCAL_IP_OVERRIDE:-$(ip -4 route get "$WIN_HOST" 2>/dev/null | awk '{for (i=1;i<=NF;i++) if ($i=="src") {print $(i+1); exit}}')}"
[[ -n "$LOCAL_IP" ]] || fail_preflight "cannot determine the local IPv4 address reaching $WIN_HOST"

# ---------------------------------------------------------------------------
# 1. Pairing: search the Windows IP locally, accept the prompt on Windows.
# ---------------------------------------------------------------------------
echo "Pairing with $WIN_HOST through the IP direct prompt..."
agent_start "accept-ipdirect" "Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
\$p = Get-Process dde-cooperation -ErrorAction Stop | Select-Object -First 1
\$cond = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty, \$p.Id)
\$deadline = (Get-Date).AddSeconds(120)
while ((Get-Date) -lt \$deadline) {
    \$wins = [System.Windows.Automation.AutomationElement]::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children, \$cond)
    foreach (\$win in \$wins) {
        \$btns = \$win.FindAll([System.Windows.Automation.TreeScope]::Descendants, (New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ControlTypeProperty, [System.Windows.Automation.ControlType]::Button)))
        foreach (\$b in \$btns) {
            try { \$nm = \$b.Current.Name; \$aid = \$b.Current.AutomationId } catch { continue }
            if (\$nm -eq 'Accept' -and \$aid -match 'IpDirectAccept') {
                \$b.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
                Write-Output 'ACCEPTED-IPDIRECT'
                exit
            }
        }
    }
    Start-Sleep -Milliseconds 300
}
\$final = [System.Windows.Automation.AutomationElement]::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children, \$cond)
foreach (\$win in \$final) { Write-Output ('WINDOW: ' + \$win.Current.Name + ' | ' + \$win.Current.ClassName) }
Write-Output 'DEADLINE'"

DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 250 83 click 1
sleep 0.15
DISPLAY=":$LDISPLAY" xdotool type --delay 20 "$WIN_HOST"
sleep 0.15
DISPLAY=":$LDISPLAY" xdotool key Return

agent_wait "accept-ipdirect" 150 | grep -q 'ACCEPTED-IPDIRECT' \
    || fail_step "the Windows IP direct prompt was not accepted"

# Wait for the trust databases to be populated on both sides.
for ((i = 0; i < 200; ++i)); do
    if [[ -s "$RUN/xdg-config/deepin/dde-cooperation/SSL/Fingerprints/TrustedServers.txt" \
       && -s "$RUN/xdg-config/deepin/dde-cooperation/SSL/Fingerprints/TrustedClients.txt" ]]; then
        break
    fi
    sleep 0.1
done
LFP="$RUN/xdg-config/deepin/dde-cooperation/SSL/Fingerprints"
[[ -s "$LFP/TrustedServers.txt" && -s "$LFP/TrustedClients.txt" ]] \
    || fail_step "local trust database was not populated after pairing"
cmp -s "$LFP/TrustedServers.txt" "$LFP/TrustedClients.txt" \
    || fail_step "local peer certificate is not pinned for both TLS roles"
WSRV="$(win_ssh "type \"$WIN_FP\\TrustedServers.txt\"" 2>/dev/null | tr -d '\r\n')"
WCLI="$(win_ssh "type \"$WIN_FP\\TrustedClients.txt\"" 2>/dev/null | tr -d '\r\n')"
[[ -n "$WSRV" && -n "$WCLI" ]] \
    || fail_step "Windows trust database was not populated after pairing (servers='$WSRV' clients='$WCLI')"
[[ "$WSRV" == "$WCLI" ]] \
    || fail_step "Windows peer certificate is not pinned for both TLS roles"
echo "Pairing verified: both endpoints pinned the peer for both TLS roles"

wait_local_log "Added1devices successfully" 150 \
    || wait_local_log "Device inserted" 150 \
    || fail_step "device row was not added to the local UI after IP direct confirmation"
sleep 0.4

# ---------------------------------------------------------------------------
# 2. Cooperation: connect the device row, accept the Windows notification.
# ---------------------------------------------------------------------------
echo "Connecting the device row and accepting the cooperation notification..."
agent_start "accept-cooperation" "Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
\$p = Get-Process dde-cooperation -ErrorAction Stop | Select-Object -First 1
\$cond = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty, \$p.Id)
\$deadline = (Get-Date).AddSeconds(120)
while ((Get-Date) -lt \$deadline) {
    \$wins = [System.Windows.Automation.AutomationElement]::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children, \$cond)
    foreach (\$win in \$wins) {
        \$btns = \$win.FindAll([System.Windows.Automation.TreeScope]::Descendants, (New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ControlTypeProperty, [System.Windows.Automation.ControlType]::Button)))
        foreach (\$b in \$btns) {
            try { \$nm = \$b.Current.Name; \$aid = \$b.Current.AutomationId } catch { continue }
            if (\$nm -eq 'Accept' -and \$aid -match 'DNotification') {
                \$b.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
                Write-Output 'ACCEPTED-COOPERATION'
                exit
            }
        }
    }
    Start-Sleep -Milliseconds 300
}
Write-Output 'DEADLINE'"

DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 430 374
sleep 0.25
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 427 374
sleep 0.15
DISPLAY=":$LDISPLAY" xdotool click 1

agent_wait "accept-cooperation" 150 | grep -q 'ACCEPTED-COOPERATION' \
    || fail_step "the Windows cooperation notification was not accepted"

wait_local_log "cooperation server state:connected" 250 \
    || fail_step "cooperation mesh session did not reach connected state"
CONNECTED_LOG_RE='cooperation client state:connected'
# cmd built-ins and findstr need backslash paths.
WIN_LOG_W="${WIN_LOG//\//\\}"
for ((i = 0; i < 100; ++i)); do
    if win_ssh "findstr /c:\"$CONNECTED_LOG_RE\" \"$WIN_LOG_W\"" 2>/dev/null | grep -q .; then break; fi
    sleep 0.1
done
win_ssh "findstr /c:\"$CONNECTED_LOG_RE\" \"$WIN_LOG_W\"" 2>/dev/null | grep -q . \
    || fail_step "the Windows cooperation client did not reach connected state"
sleep 0.4
local_shot "02-local-cooperating"

# ---------------------------------------------------------------------------
# 3. Clipboard both directions.
# ---------------------------------------------------------------------------
L2W_PAYLOAD="WIN-E2E-L2W-${TAG}"
W2L_PAYLOAD="WIN-E2E-W2L-${TAG}"

echo "Clipboard: UOS -> Windows..."
local_clip_set "$L2W_PAYLOAD"
agent_cmd "clip-wait-l2w" 60 "\$expected = '$L2W_PAYLOAD'
\$deadline = (Get-Date).AddSeconds(30)
while ((Get-Date) -lt \$deadline) {
    try { \$v = Get-Clipboard -Raw; if (\$v -and \$v.Trim() -eq \$expected) { Write-Output ('MATCH: [' + \$v + ']'); exit } } catch { }
    Start-Sleep -Milliseconds 300
}
try { \$v = Get-Clipboard -Raw } catch { \$v = '<unreadable>' }
Write-Output ('MISMATCH: [' + \$v + ']')" | grep -q 'MATCH:' \
    || fail_step "local clipboard did not propagate to the Windows clipboard"

echo "Clipboard: Windows -> UOS..."
agent_cmd "clip-set-w2l" 30 "Set-Clipboard -Value '$W2L_PAYLOAD'
Write-Output ('SET: ' + (Get-Clipboard -Raw))" >/dev/null
wait_local_clip "$W2L_PAYLOAD" \
    || fail_step "Windows clipboard did not propagate to the local clipboard"
echo "Clipboard verified in both directions"

# ---------------------------------------------------------------------------
# 4. File transfer UOS -> Windows through the real file dialog.
# ---------------------------------------------------------------------------
PAYLOAD_NAME="win-e2e-payload-${TAG}.txt"
LOCAL_PAYLOAD="$RUN/payload/$PAYLOAD_NAME"
{
    printf 'win-coop-ui-e2e payload %s\n' "$TAG"
    for line in $(seq 1 20); do
        printf 'line-%02d-%s\n' "$line" "0123456789abcdef0123456789abcdef"
    done
} >"$LOCAL_PAYLOAD"
PAYLOAD_SHA="$(sha256sum "$LOCAL_PAYLOAD" | awk '{print $1}')"
PAYLOAD_SIZE="$(stat -c %s "$LOCAL_PAYLOAD")"

echo "Clicking Send files and selecting $PAYLOAD_NAME..."
BASELINE_IDS=" $(local_visible_ids | tr '\n' ' ') "
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 430 374
sleep 0.3
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$LMAIN" 468 371
sleep 0.15
DISPLAY=":$LDISPLAY" xdotool click 1

FDW=""
for ((i = 0; i < 80; ++i)); do
    for id in $(local_visible_ids); do
        if [[ "$BASELINE_IDS" != *" $id "* ]]; then
            line="$(DISPLAY=":$LDISPLAY" xwininfo -root -tree 2>/dev/null | grep -F "$id " | head -1)"
            state="$(DISPLAY=":$LDISPLAY" xwininfo -id "$id" 2>/dev/null | sed -n 's/^ *Map State: //p' | head -1)"
            # The dialog title follows the UI language (Chinese or English).
            if [[ ( "$line" == *"跨端协同"* || "$line" == *"dde-cooperation"* ) && "$state" == "IsViewable" ]]; then
                FDW="$id"
                break
            fi
        fi
    done
    [[ -n "$FDW" ]] && break
    sleep 0.1
done
[[ -n "$FDW" ]] || fail_step "local file dialog did not open after clicking Send files"
sleep 0.25
local_shot "03-local-file-dialog"

read -r FDW_WIDTH FDW_HEIGHT <<<"$(DISPLAY=":$LDISPLAY" xwininfo -id "$FDW" 2>/dev/null | awk '/Width:/{w=$2} /Height:/{h=$2} END{print w" "h}')"
[[ -n "${FDW_WIDTH:-}" && -n "${FDW_HEIGHT:-}" && "$FDW_WIDTH" -gt 200 && "$FDW_HEIGHT" -gt 150 ]] \
    || fail_step "cannot determine local file dialog geometry"
FIELD_X=$((FDW_WIDTH / 2))
FIELD_Y=$((FDW_HEIGHT - 68))
DISPLAY=":$LDISPLAY" xdotool mousemove --window "$FDW" "$FIELD_X" "$FIELD_Y" click 1
sleep 0.15
DISPLAY=":$LDISPLAY" xdotool key --clearmodifiers ctrl+a
DISPLAY=":$LDISPLAY" xdotool type --delay 15 "$LOCAL_PAYLOAD"
sleep 0.2

echo "Sending the file and accepting the Windows transfer notification..."
agent_start "accept-transfer" "Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
\$p = Get-Process dde-cooperation -ErrorAction Stop | Select-Object -First 1
\$cond = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty, \$p.Id)
\$deadline = (Get-Date).AddSeconds(150)
while ((Get-Date) -lt \$deadline) {
    \$wins = [System.Windows.Automation.AutomationElement]::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children, \$cond)
    foreach (\$win in \$wins) {
        \$btns = \$win.FindAll([System.Windows.Automation.TreeScope]::Descendants, (New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ControlTypeProperty, [System.Windows.Automation.ControlType]::Button)))
        foreach (\$b in \$btns) {
            try { \$nm = \$b.Current.Name; \$aid = \$b.Current.AutomationId } catch { continue }
            if (\$nm -eq 'Accept' -and \$aid -match 'DNotification') {
                \$b.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
                Write-Output 'ACCEPTED-TRANSFER'
                exit
            }
        }
    }
    Start-Sleep -Milliseconds 300
}
Write-Output 'DEADLINE'"

DISPLAY=":$LDISPLAY" xdotool key Return

agent_wait "accept-transfer" 200 | grep -q 'ACCEPTED-TRANSFER' \
    || fail_step "the Windows transfer notification was not accepted"

RECEIVED=""
for ((i = 0; i < 300; ++i)); do
    RECEIVED="$(win_ssh "powershell -c \"(Get-ChildItem -Path '$WIN_DL' -Recurse -Filter '$PAYLOAD_NAME' -ErrorAction SilentlyContinue | Select-Object -First 1).FullName\"" 2>/dev/null | tr -d '\r\n')"
    [[ -n "$RECEIVED" ]] && break
    sleep 0.1
done
[[ -n "$RECEIVED" ]] || fail_step "received file did not appear under the Windows Downloads folder"
RECEIVED_SHA="$(win_ssh "powershell -c \"(Get-FileHash -Path '$RECEIVED' -Algorithm SHA256).Hash.ToLower()\"" 2>/dev/null | tr -d '\r\n')"
RECEIVED_SIZE="$(win_ssh "powershell -c \"(Get-Item -Path '$RECEIVED').Length\"" 2>/dev/null | tr -d '\r\n')"
[[ "$RECEIVED_SHA" == "$PAYLOAD_SHA" ]] || fail_step "received file sha256 mismatch (expected $PAYLOAD_SHA got $RECEIVED_SHA)"
[[ "$RECEIVED_SIZE" == "$PAYLOAD_SIZE" ]] || fail_step "received file size mismatch (expected $PAYLOAD_SIZE got $RECEIVED_SIZE)"
local_shot "04-local-after-transfer"
echo "File transfer UOS -> Windows: $PAYLOAD_NAME ($PAYLOAD_SIZE bytes, sha256 $PAYLOAD_SHA) received at $RECEIVED"

WIN_DONE_OK=1
echo "Artifacts: $RUN"
echo "Windows workdir: $WTMP"
echo "E2E-PASS: UOS <-> Windows UI cooperation (IP direct pairing with prompt accept, cooperation accept, clipboard both ways, file transfer with real dialogs and sha256 verification) passed (windows=$WIN_TARGET local_ip=$LOCAL_IP)"
exit 0
