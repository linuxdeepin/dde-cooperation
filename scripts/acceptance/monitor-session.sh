#!/usr/bin/env bash
# Sample process count, CPU and RSS for the cooperation process during an idle
# or soak session (T13 stability checks).
#
# Usage:
#   scripts/acceptance/monitor-session.sh [--seconds N] [--interval S]
#                                         [--out DIR] [--app NAME]
#
# Output: <out>/monitor.csv and <out>/summary.txt
# Default output: ~/tmp/barrier-acceptance/monitor-<timestamp>
# The script exits 1 if a barriers/barrierc child process appears.
set -uo pipefail

APP_NAME="dde-cooperation"
RUN_SECONDS=1800
INTERVAL=5
OUT_DIR=""

usage()
{
    sed -n '2,9p' "$0" | sed 's/^# /#/'
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --seconds) RUN_SECONDS="${2:-1800}"; shift 2 ;;
        --interval) INTERVAL="${2:-5}"; shift 2 ;;
        --out) OUT_DIR="${2:-}"; shift 2 ;;
        --app) APP_NAME="${2:-}"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
    esac
done

if [[ -z "$OUT_DIR" ]]; then
    OUT_DIR="$HOME/tmp/barrier-acceptance/monitor-$(date +%Y%m%d-%H%M%S)"
fi
mkdir -p "$OUT_DIR" || exit 1
OUT_DIR="$(cd "$OUT_DIR" && pwd)"

CSV="$OUT_DIR/monitor.csv"
echo "timestamp,pid,comm,cpu_percent,rss_kb,barrier_children,app_processes" > "$CSV"

start="$(date +%s)"
end=$((start + RUN_SECONDS))
last_report=$start
barrier_seen=0

while [[ "$(date +%s)" -lt "$end" ]]; do
    now="$(date +%s)"
    timestamp="$(date --iso-8601=seconds)"

    barrier_children=0
    pgrep -x barriers >/dev/null 2>&1 && barrier_children=$((barrier_children + 1))
    pgrep -x barrierc >/dev/null 2>&1 && barrier_children=$((barrier_children + 1))
    [[ $barrier_children -gt 0 ]] && barrier_seen=1

    app_processes=0
    while read -r pid comm cpu rss; do
        [[ -z "${pid:-}" ]] && continue
        app_processes=$((app_processes + 1))
        echo "$timestamp,$pid,$comm,$cpu,$rss,$barrier_children,$app_processes" >> "$CSV"
    done < <(ps -eo pid=,comm=,%cpu=,rss= | awk -v app="$APP_NAME" \
        'substr($2, 1, 15) == substr(app, 1, 15) { print $1, $2, $3, $4 }')

    if [[ $app_processes -eq 0 ]]; then
        echo "$timestamp,0,none,0,0,$barrier_children,0" >> "$CSV"
    fi

    if [[ $((now - last_report)) -ge 60 ]]; then
        echo "monitoring: $((now - start))s elapsed, app processes: $app_processes, barrier children: $barrier_children"
        last_report=$now
    fi

    sleep "$INTERVAL"
done

# ---- summary ---------------------------------------------------------------
awk -F, '
    NR == 1 { next }
    $2 == 0 { next }
    {
        samples[$1] = 1
        total[$1] += $5
        count[$1] += 1
        if ($5 > max_rss) max_rss = $5
        total_rows += 1
    }
    END {
        n = 0
        for (t in samples) {
            n += 1
            if (total[t] > max_total) max_total = total[t]
            sum_total += total[t]
        }
        printf "samples: %d\n", n
        printf "process rows: %d\n", total_rows
        printf "max process RSS: %d kB\n", max_rss
        if (n > 0) {
            printf "avg total RSS: %d kB\n", sum_total / n
            printf "max total RSS: %d kB\n", max_total
        }
    }
' "$CSV" > "$OUT_DIR/summary.txt"

{
    echo
    echo "duration: $(( $(date +%s) - start ))s"
    echo "interval: ${INTERVAL}s"
    echo "app: $APP_NAME"
    echo
    echo "The CSV samples ps %cpu (process lifetime average, not instantaneous)."
    echo "RSS is in kB. Barrier child check is present on every row."
} >> "$OUT_DIR/summary.txt"

cat "$OUT_DIR/summary.txt"
echo "monitor data written to $OUT_DIR"

if [[ $barrier_seen -eq 1 ]]; then
    echo "FAIL: barriers/barrierc child process observed" >&2
    exit 1
fi
