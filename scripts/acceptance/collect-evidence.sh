#!/usr/bin/env bash
# Collect environment, process, certificate/trust and log evidence for the
# Barrier replacement acceptance matrix (T10/T12/T13).
#
# Usage:
#   scripts/acceptance/collect-evidence.sh [--out DIR] [--app NAME] [--org NAME]
#
# Default output: ~/tmp/barrier-acceptance/<timestamp>
# The certificate is listed but never copied: Barrier.pem contains the private
# key. Trust databases and the configuration file are copied.
set -uo pipefail

APP_NAME="dde-cooperation"
ORG_NAME="deepin"
OUT_DIR=""

usage()
{
    sed -n '2,8p' "$0" | sed 's/^# /#/'
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --out) OUT_DIR="${2:-}"; shift 2 ;;
        --app) APP_NAME="${2:-}"; shift 2 ;;
        --org) ORG_NAME="${2:-}"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
    esac
done

if [[ -z "$OUT_DIR" ]]; then
    OUT_DIR="$HOME/tmp/barrier-acceptance/$(date +%Y%m%d-%H%M%S)"
fi
mkdir -p "$OUT_DIR" || exit 1
OUT_DIR="$(cd "$OUT_DIR" && pwd)"

PROFILE_DIR="$HOME/.config/$ORG_NAME/$APP_NAME"
LOG_DIR="$HOME/.cache/$ORG_NAME/$APP_NAME"
REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"

have()
{
    command -v "$1" >/dev/null 2>&1
}

pkg_version="$(dpkg-query -W -f='${Version}' "$APP_NAME" 2>/dev/null || true)"
git_head=""
git_branch=""
git_dirty=""
if git -C "$REPO_DIR" rev-parse --git-dir >/dev/null 2>&1; then
    git_head="$(git -C "$REPO_DIR" rev-parse --short HEAD)"
    git_branch="$(git -C "$REPO_DIR" rev-parse --abbrev-ref HEAD)"
    git_dirty="$(git -C "$REPO_DIR" status --porcelain | wc -l | tr -d ' ')"
fi

# ---- environment -----------------------------------------------------------
{
    echo "# Barrier acceptance evidence"
    echo
    echo "- generated: $(date --iso-8601=seconds)"
    echo "- host: $(hostname)"
    if [[ -r /etc/os-release ]]; then
        # shellcheck disable=SC1091
        . /etc/os-release
        echo "- os: ${PRETTY_NAME:-unknown}"
    fi
    echo "- kernel: $(uname -srm)"
    echo "- session: ${XDG_SESSION_TYPE:-unknown}"
    echo "- DISPLAY: ${DISPLAY:-<unset>}"
    echo "- WAYLAND_DISPLAY: ${WAYLAND_DISPLAY:-<unset>}"
    echo "- app: $APP_NAME (org: $ORG_NAME)"
    echo "- package version: ${pkg_version:-unknown}"
    echo "- git: ${git_branch:-<not a repo>} ${git_head:-} (dirty files: ${git_dirty:-0})"
    echo "- profile: $PROFILE_DIR"
    echo "- logs: $LOG_DIR"
    if have xdpyinfo && [[ -n "${DISPLAY:-}" ]]; then
        echo "- display info: $(xdpyinfo 2>/dev/null | awk '/dimensions:/{print $0}')"
    fi
    if have xrandr && [[ -n "${DISPLAY:-}" ]]; then
        echo "- resolution:"
        xrandr --current 2>/dev/null | awk '/ connected /{print "  - "$0}'
    fi
} > "$OUT_DIR/environment.md"

# ---- processes -------------------------------------------------------------
{
    echo "## Matching processes"
    ps -eo pid,ppid,comm,args | awk 'NR==1 || /dde-cooperation|deepin-data-transfer|barriers|barrierc/' | grep -v 'barrier-acceptance'
} > "$OUT_DIR/processes.txt" 2>&1

barrier_children=0
pgrep -x barriers >/dev/null 2>&1 && barrier_children=$((barrier_children + 1))
pgrep -x barrierc >/dev/null 2>&1 && barrier_children=$((barrier_children + 1))

if [[ $barrier_children -gt 0 ]]; then
    echo "FAIL: barriers/barrierc child process present" > "$OUT_DIR/processes-check.txt"
else
    echo "PASS: no barriers/barrierc process" > "$OUT_DIR/processes-check.txt"
fi

# ---- profile and trust -----------------------------------------------------
mkdir -p "$OUT_DIR/profile"
if [[ -d "$PROFILE_DIR" ]]; then
    find "$PROFILE_DIR" -maxdepth 3 -type f \
        -printf '%TY-%Tm-%Td %TH:%TM %10s %p\n' 2>/dev/null | sort \
        > "$OUT_DIR/profile/files.txt"
    for name in Local.txt TrustedServers.txt TrustedClients.txt; do
        path="$PROFILE_DIR/SSL/Fingerprints/$name"
        [[ -f "$path" ]] && cp "$path" "$OUT_DIR/profile/$name"
    done
    for name in barrier.sgc .barrier.conf; do
        path="$PROFILE_DIR/$name"
        [[ -f "$path" ]] && cp "$path" "$OUT_DIR/profile/$name"
    done
    printf 'certificate listed but not copied (contains the private key): %s\n' \
        "$PROFILE_DIR/SSL/Barrier.pem" > "$OUT_DIR/profile/README.txt"
else
    echo "profile directory missing: $PROFILE_DIR" > "$OUT_DIR/profile/README.txt"
fi

# ---- logs ------------------------------------------------------------------
mkdir -p "$OUT_DIR/logs"
if [[ -d "$LOG_DIR" ]]; then
    newest="$(find "$LOG_DIR" -maxdepth 1 -type f \( -name '*.log' -o -name '*.log.*' \) \
        -printf '%T@ %p\n' 2>/dev/null | sort -nr | head -1 | cut -d' ' -f2-)"
    if [[ -n "$newest" ]]; then
        cp "$newest" "$OUT_DIR/logs/"
        grep -aE 'peer fingerprint|barrier session|deskmesh|clipboard|TLS|plaintext' \
            "$newest" 2>/dev/null | tail -300 > "$OUT_DIR/logs/signals.txt"
        grep -a 'peer fingerprint' "$newest" 2>/dev/null > "$OUT_DIR/logs/fingerprints.txt"
        echo "copied: $newest" > "$OUT_DIR/logs/README.txt"
    else
        echo "no *.log file under $LOG_DIR" > "$OUT_DIR/logs/README.txt"
    fi
else
    echo "log directory missing: $LOG_DIR" > "$OUT_DIR/logs/README.txt"
fi

# ---- summary ---------------------------------------------------------------
cat > "$OUT_DIR/summary.md" <<EOF
# Acceptance evidence

- Output: $OUT_DIR
- Generated: $(date --iso-8601=seconds)
- Host: $(hostname)
- Package: ${APP_NAME} ${pkg_version:-unknown}
- Git: ${git_branch:-<not a repo>} ${git_head:-}
- Profile: $PROFILE_DIR
- Logs: $LOG_DIR

## Files

- environment.md: machine, display, versions
- processes.txt / processes-check.txt: process list and barrier-child check
- profile/: trust databases and config (certificate intentionally not copied)
- logs/: newest log, signals.txt, fingerprints.txt

## Manual checks to fill

| Check | Result | Notes |
|---|---|---|
| No barriers/barrierc child | $(cat "$OUT_DIR/processes-check.txt") | |
| Peer fingerprint line present | $(if [[ -s "$OUT_DIR/logs/fingerprints.txt" ]]; then echo "Yes"; else echo "No"; fi) | |
| Trust database matches peer | Pending | |
| Text clipboard both directions | Pending | |
| Image clipboard both directions | Pending | |
| Input/clipboard errors in log | Pending | see logs/signals.txt |

Attach this directory to the corresponding row in
docs/barrier-replacement-acceptance.md.
EOF

echo "evidence written to $OUT_DIR"
[[ $barrier_children -eq 0 ]] || exit 1
