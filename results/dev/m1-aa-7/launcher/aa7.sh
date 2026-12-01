#!/bin/sh
# m1-aa-7, the one further fresh A/A that deviation entry 4 allows, under deviation entry 5
# (docs/prereg-deviations.md). Waits up to AA_WAIT_HOURS (default 8 h, entry 5) for fcp_preflight
# to pass, then runs fcp_aa into results/dev/m1-aa-7 (fixed; no other folder).
#   AA_BIN   the pinned release build (required): fcp_aa, fcp_preflight, COMMIT, SHA256SUMS
# Entry 5: m1-aa-7 is the first launch of fcp_aa that reaches its first length, that is, whose
# power.tsv holds a length_start row; whatever happens after that, that launch is m1-aa-7. A launch
# that stops before its first length (system checks, QoS, its files, config.tsv, the sentinel
# batches or entry 4's reference guard) has not passed its preflight: it is logged, everything it
# left is moved into stopped-N/, and the launcher waits and launches again. It launches again only
# when the launch's output shows one of those stops and no failed power.tsv write; otherwise it
# stops with exit 4 and the author decides from stdout.txt whether that launch reached its first
# length. No launch starts once the wait is over.
# Exits (the launcher prints its last line and the code, and logs both):
#   fcp_aa's own code  that launch reached its first length: it is m1-aa-7, passed or failed
#   2  a refusal: nothing was launched by this start
#   3  the wait ran out; no launch reached its first length, so no A/A ran
#   4  the launcher could not tell whether the last launch reached its first length
#   5  the folder changed under the launcher, or it could not keep or name what a launch left
#   6  a signal (Ctrl-C, the Terminal closed, a logout): the launcher stopped at once if no launch
#      was running, or else after sorting that launch as above, and launched nothing after it
# One launcher at a time: results/dev/m1-aa-7/.aa7.lock, removed when the launcher ends. A lock
# left behind (the Mac stopped mid-run) refuses the next start; the author looks first.
# Run steps (not checked): Optimized Battery Charging off, the charge limit at 100%, the 35 W
# adapter with nothing in its other port, the lid open, the Claude app and Chrome quit, and the Mac
# left alone. Then, from Terminal:
#   AA_BIN=$HOME/fft-decision-tree-review/aa-bin-9cdd9a1 \
#     /usr/bin/caffeinate -i -s ~/fft-decision-tree-review/aa7.sh; echo "aa7.sh exit $?"
set -u
cd "$HOME/fft-decision-tree" || exit 2
out=results/dev/m1-aa-7
bin=${AA_BIN:-}
hours=${AA_WAIT_HOURS:-8}
tick=${AA_TICK:-120} # seconds between tries; only the launcher's own test sets it
refuse() { echo "aa7.sh: $1; nothing launched (exit 2)"; exit 2; }
[ -n "$bin" ] || refuse "set AA_BIN to the pinned build folder"
for v in "$hours" "$tick"; do
    case $v in '' | *[!0-9]*) refuse "AA_WAIT_HOURS and AA_TICK must be whole numbers" ;; esac
done
(cd "$bin" && shasum -a 256 -c SHA256SUMS >/dev/null) || refuse "the pinned binaries do not match SHA256SUMS"
commit=$(cat "$bin/COMMIT") || refuse "no COMMIT in $bin"
git merge-base --is-ancestor "$commit" main || refuse "COMMIT $commit is not on main"
git show "$commit:docs/prereg-deviations.md" | grep -q '^## 5\. ' ||
    refuse "COMMIT $commit does not hold deviation entry 5"
outputs='ledger.tsv summary.tsv config.tsv power.tsv stdout.txt .stdout.txt'
# held FILE...: the first of these names that exists in $out, a dangling link included
held() {
    for f in "$@"; do
        if [ -e "$out/$f" ] || [ -L "$out/$f" ]; then
            echo "$f"
            return 0
        fi
    done
    return 1
}
mkdir -p "$out" || refuse "cannot make $out"
mkdir "$out/.aa7.lock" 2>/dev/null ||
    refuse "$out/.aa7.lock exists: another launcher is running, or one ended without removing it; look at $out before removing the lock"
trap 'rm -f "$out/.preflight.txt"; rmdir "$out/.aa7.lock" 2>/dev/null' EXIT
# A signal is noted, not acted on at once: a running fcp_aa still gets it (children start with
# the default action), and the launcher sorts that launch before it stops.
sig=
trap 'sig=INT' INT
trap 'sig=TERM' TERM
trap 'sig=HUP' HUP
# shellcheck disable=SC2086 # outputs is a list of plain names
if f=$(held $outputs); then
    refuse "$out already holds $f from an earlier launch; results are never overwritten"
fi
log="$out/preflight-wait-log.txt"
now() { date -u +%Y-%m-%dT%H:%M:%SZ; }
finish() { # CODE MESSAGE: log it, say it, exit with CODE
    echo "$(now) $2 (exit $1)" >>"$log"
    echo "aa7.sh: $2 (exit $1); log $log"
    exit "$1"
}
signalled() { # WHERE: stop with 6 if a signal came
    if [ -n "$sig" ]; then finish 6 "SIG$sig $1: the launcher stops and launches nothing more"; fi
}
# name_stdout WHAT: rename .stdout.txt to stdout.txt, never over an existing name
name_stdout() {
    if f=$(held stdout.txt); then
        finish 5 "$1, but $out already holds stdout.txt, which this launcher did not write; the launch's output stays in .stdout.txt"
    fi
    mv "$out/.stdout.txt" "$out/stdout.txt" ||
        finish 5 "$1, but .stdout.txt could not be renamed to stdout.txt"
}
echo "$(now) start: release build of $commit (pinned copy), out $out, wait up to $hours h, tick $tick s" >>"$log"
deadline=$(($(date +%s) + hours * 3600))
tries=0
launches=0
# fcp_aa's own messages for a stop before its first length (bench/aa_main.cpp): the system
# checks, QoS, creating its files, writing config.tsv, the sentinel batches, entry 4's guard.
stops='^fcp_aa: preflight failed; nothing timed$
^fcp_aa: could not set QOS_CLASS_USER_INTERACTIVE$
^fcp_aa: cannot create .*; nothing timed$
^fcp_aa: cannot write .*/config\.tsv; nothing timed$
^fcp_aa: a sentinel batch stayed flagged in the preflight$
\(deviation 4.s guard\); no length timed$'
while :; do
    # The deadline comes first, so no launch starts after it (a sleep of the Mac included).
    if [ "$(date +%s)" -ge "$deadline" ]; then
        finish 3 "the $hours h wait is over after $tries tries and $launches launches; no launch reached its first length, so no A/A ran"
    fi
    tries=$((tries + 1))
    if "$bin/fcp_preflight" --max-load15 1.5 >"$out/.preflight.txt" 2>&1; then
        rm -f "$out/.preflight.txt"
        signalled "after a passing preflight, before launch $((launches + 1))"
        # shellcheck disable=SC2086
        if f=$(held $outputs); then
            finish 5 "before launch $((launches + 1)), $out holds $f, which this launcher did not leave there; nothing launched"
        fi
        launches=$((launches + 1))
        echo "$(now) preflight passed after $tries tries; fcp_aa starts (launch $launches)" >>"$log"
        {
            echo "fcp_aa --out $out --max-load15 1.5 (dev; release build of $commit, pinned copy; deviation 5)"
            "$bin/fcp_aa" --out "$out" --max-load15 1.5
        } >"$out/.stdout.txt" 2>&1
        rc=$?
        note=
        if [ -n "$sig" ]; then note=" (the launcher got SIG$sig during it)"; fi
        if [ -f "$out/power.tsv" ] && awk -F '\t' '$2 == "length_start" { found = 1; exit } END { exit !found }' "$out/power.tsv"; then
            what="fcp_aa exited $rc$note: launch $launches reached its first length, so it is m1-aa-7"
            name_stdout "$what"
            finish "$rc" "$what"
        fi
        if grep -q 'power\.tsv failed' "$out/.stdout.txt" || ! grep -Eq "$stops" "$out/.stdout.txt"; then
            what="fcp_aa exited $rc$note with no read before a length in power.tsv, but its output shows no stop before its first length, or a failed power.tsv write: the launcher cannot tell whether launch $launches is m1-aa-7, so it launches no more (entry 5); the author decides from stdout.txt"
            name_stdout "$what"
            finish 4 "$what"
        fi
        # It stopped before its first length: not the fresh A/A (entry 5). Keep what it left.
        n=1
        while [ -e "$out/stopped-$n" ] || [ -L "$out/stopped-$n" ]; do n=$((n + 1)); done
        keep="$out/stopped-$n"
        mkdir "$keep" || finish 5 "launch $launches stopped before its first length (exit $rc), but stopped-$n/ could not be made; its files stay in $out"
        for f in ledger.tsv summary.tsv config.tsv power.tsv; do
            if [ -e "$out/$f" ] || [ -L "$out/$f" ]; then
                mv "$out/$f" "$keep/$f" || finish 5 "launch $launches stopped before its first length (exit $rc), but $f could not be moved into stopped-$n/"
            fi
        done
        mv "$out/.stdout.txt" "$keep/stdout.txt" ||
            finish 5 "launch $launches stopped before its first length (exit $rc), but its output could not be moved into stopped-$n/"
        echo "$(now) fcp_aa exited $rc$note before its first length (launch $launches, kept in stopped-$n/): not the fresh A/A; waiting" >>"$log"
        signalled "after launch $launches stopped before its first length"
    else
        { echo "$(now)"; grep FAIL "$out/.preflight.txt"; } >>"$log"
        signalled "during the preflight wait"
    fi
    sleep "$tick"
    signalled "during the wait between tries"
done
