#!/bin/sh
# Clock diagnostic 2 (docs/clock-diag-2.md): one night, up to three passes of fcp_clockdiag2 into
# $D2_OUT (default results/dev/clock-diag-2): charging, then idle-1, then idle-2, then the reading.
#   D2_BIN  the pinned release build folder (required): fcp_clockdiag2, COMMIT, SHA256SUMS
# Before it: the 35 W adapter, Optimized Battery Charging off, the charge limit at 100%, the battery
# at 10 to 20% and plugged in, the lid open, the Claude app and Chrome quit. Then, from Terminal:
#   D2_BIN=$HOME/fft-decision-tree-review/clockdiag2-bin-bfc7689 \
#     /usr/bin/caffeinate -i -s ~/fft-decision-tree-review/diag2.sh
# The page's rules: at least 45 min with no pass before each pass, and 60 min after idle-1 before
# idle-2; the tool's own preflight with the 15-min load below 1.5; no pass starting from 06:00
# to 18:00 local time. A launch from 06:00 to 17:00 is refused (from 10-20% the battery would
# pass 80% before 18:00 and lose the charging pass); from 17:00 to 18:00 it waits for 18:00;
# after a night it ends at 06:00. A pass's exit: 0 done; 1 or 5 one more attempt into LABEL-2, 10 min later;
# 4 or 6 wait 2 min and retry; 2, 3, 7 or 8 stop. If the battery reaches 80% or full before the
# charging pass's first attempt starts, the night has no charging pass. The reading reads each pass's last attempt.
# It refuses to start unless the adapter reads 35 W.
# The battery is logged every 2 min outside the passes (a pass logs its own before each length).
set -u
cd "$HOME/fft-decision-tree" || exit 2
bin=${D2_BIN:?set D2_BIN to the pinned build folder}
out=${D2_OUT:-results/dev/clock-diag-2}
tool="$bin/fcp_clockdiag2"
# The page's waits, in seconds. Only the launcher's own test sets these; a night of record never does.
tick=${D2_TICK:-120} quiet=${D2_QUIET:-2700} gap=${D2_GAP:-3600} retry=${D2_RETRY:-600}
(cd "$bin" && shasum -a 256 -c SHA256SUMS >/dev/null) || { echo "pinned binaries do not match SHA256SUMS"; exit 2; }
commit=$(cat "$bin/COMMIT") || exit 2
git merge-base --is-ancestor "$commit" main || { echo "COMMIT $commit is not on main"; exit 2; }
if [ -e "$out" ]; then echo "$out exists; results are never overwritten"; exit 2; fi
# field NAME: the value after NAME in a --state line on stdin.
field() { awk -v k="$1" '{ for (i = 2; i < NF; i++) if ($i == k) { print $(i + 1); exit } }'; }
s0=$("$tool" --state 2>&1)
if [ "$(echo "$s0" | field adapter_w)" != 35 ] || [ "$(echo "$s0" | field external)" != 1 ]; then
    echo "the passes need the 35 W adapter connected; the battery now: $s0"
    exit 2
fi
t0=$((1$(date +%H%M) - 10000))
if [ "$t0" -ge 600 ] && [ "$t0" -lt 1700 ]; then
    echo "launch from 17:00, or at night: launched now, the battery passes 80% before 18:00 and the night has no charging pass"
    exit 2
fi
mkdir -p "$out" || exit 2
log="$out/launcher-log.txt"
blog="$out/battery-log.txt"

now() { date -u +%Y-%m-%dT%H:%M:%SZ; }
say() { echo "$(now) $*" >>"$log"; }
ge() { awk -v a="$1" -v b="$2" 'BEGIN { exit !(a != "" && a != "NA" && a + 0 >= b + 0) }'; }
quiet_load() { awk -v l="$1" 'BEGIN { exit !(l != "" && l != "NA" && l + 0 < 1.5) }'; }
morning() { t=$((1$(date +%H%M) - 10000)); [ "$t" -ge 600 ] && [ "$t" -lt 1800 ]; }
# closed STATE_LINE ATTEMPT: past the charging window. Before attempt 1, 80% or full closes it
# whatever the current; before attempt 2 (attempt 1 met the gate), only once the battery has also
# left the charging state.
closed() {
    st=${1%% *}
    { [ "$2" = 1 ] || [ "$st" != charging ]; } &&
        { [ "$(echo "$1" | field fully_charged)" = 1 ] || ge "$(echo "$1" | field capacity)" 80; }
}

say "start: $(cat "$bin/COMMIT"), out $out; waits: tick $tick s, quiet $quiet s, idle-2 gap $gap s, retry $retry s"
last_end=$(date +%s) # the launch counts as the start of the quiet
dir_charging="" dir_idle1="" dir_idle2=""
stop=0
night=0 # set once the launcher has seen a time outside 06:00-18:00

# run_pass LABEL MODE QUIET_S: one pass into $out/LABEL, a second attempt into $out/LABEL-2.
# Sets pass_dir to the last attempt's directory if it ran. Returns 0 when the pass is over, 1 if it
# never started, 2 to stop the night.
run_pass() {
    label=$1 mode=$2 need=$3 attempt=1 pass_dir="" not_before=0
    dir="$out/$label"
    mkdir "$dir" || return 2
    while :; do
        s=$("$tool" --state 2>&1)
        echo "$(now) $s" >>"$blog"
        if morning; then
            if [ "$night" = 0 ]; then
                [ "$night" = 0 ] && [ -z "${said_day:-}" ] && { say "launched by day: waiting for 18:00"; said_day=1; }
                sleep "$tick" # launched by day: wait for 18:00
                continue
            fi
            say "$label: 06:00 passed; no pass starts"
            rmdir "$dir" 2>/dev/null
            return 1
        fi
        night=1
        if [ "$mode" = charging ] && closed "$s" "$attempt"; then
            if [ "$attempt" = 1 ]; then
                say "$label: the battery reached 80% or full before the first attempt ($s); no charging pass"
            else
                say "$label: the charging window closed before attempt 2 ($s); attempt 1 stands"
                last_end=$end1 # the quiet before the next pass counts from attempt 1's end
            fi
            rmdir "$dir" 2>/dev/null
            return 1
        fi
        t=$(date +%s)
        if [ $((t - last_end)) -lt "$need" ] || [ "$t" -lt "$not_before" ] || [ "${s%% *}" != "$mode" ] ||
            ! quiet_load "$(echo "$s" | field load15)"; then
            sleep "$tick"
            continue
        fi
        say "$label: attempt $attempt into $dir ($s)"
        "$tool" --battery "$mode" --out "$dir" --max-load15 1.5 >"$dir/.try.txt" 2>&1
        rc=$?
        say "$label: attempt $attempt exited $rc"
        case $rc in
        4 | 6)
            grep -E 'FAIL|^battery|gate' "$dir/.try.txt" | sed "s/^/  /" >>"$log"
            rm -f "$dir/.try.txt"
            sleep "$tick"
            ;;
        0)
            mv "$dir/.try.txt" "$dir/stdout.txt"
            pass_dir=$dir
            last_end=$(date +%s)
            return 0
            ;;
        1 | 5)
            mv "$dir/.try.txt" "$dir/stdout.txt"
            pass_dir=$dir
            if [ "$attempt" = 2 ]; then
                last_end=$(date +%s)
                return 0
            fi
            end1=$(date +%s)
            attempt=2
            dir="$out/$label-2"
            mkdir "$dir" || return 2
            not_before=$(($(date +%s) + retry))
            ;;
        *)
            mv "$dir/.try.txt" "$dir/stdout.txt"
            pass_dir=$dir
            return 2
            ;;
        esac
    done
}

run_pass charging charging "$quiet"
rc=$?
dir_charging=$pass_dir
[ "$rc" = 2 ] && stop=1
if [ "$stop" = 0 ]; then
    run_pass idle-1 idle "$quiet"
    rc=$?
    dir_idle1=$pass_dir
    [ "$rc" = 2 ] && stop=1
fi
if [ "$stop" = 0 ] && [ -n "$dir_idle1" ]; then
    run_pass idle-2 idle "$gap"
    rc=$?
    dir_idle2=$pass_dir
    [ "$rc" = 2 ] && stop=1
fi

# A pass for the reading: its last attempt's directory, if its pass.tsv has its data line.
pick() { if [ -n "$1" ] && awk 'END { exit !(NR >= 2) }' "$1/pass.tsv" 2>/dev/null; then echo "$1"; else echo -; fi; }
"$tool" --read "$(pick "$dir_charging")" "$(pick "$dir_idle1")" "$(pick "$dir_idle2")" >"$out/reading.txt" 2>&1
rrc=$?
say "reading of $(pick "$dir_charging") $(pick "$dir_idle1") $(pick "$dir_idle2"): $(tail -1 "$out/reading.txt")"
[ "$rrc" != 0 ] && { say "--read exited $rrc: no reading of record; this needs a look"; exit 3; }
[ "$stop" = 1 ] && { say "stopped on an exit that needs a look"; exit 3; }
exit 0
