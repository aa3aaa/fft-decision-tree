#!/usr/bin/env python3
"""A long run of the load-and-execute fuzz target: several processes, each with its own random seed.

Each worker starts from the seed corpus and keeps what it finds to itself. When all have ended, their new
inputs are merged into one corpus, and the access monitor (core_tests/access_monitor.c) runs on it, so every
kind of plan that the fuzzer found also has each of its loads and stores checked. The campaign fails if a
worker crashes or reports no counts, or if the monitor fails.

OUT_DIR gets worker-N.log, an input that crashed (worker-N-crash-...), corpus/ and summary.tsv: a row for each
worker, with the random seed, the CPU time, the runs, the plans that ran and how often fcp_load returned each
status. The CPU time is the process's own (clock(3)), not the time that passed.

It takes the bench lock first (tools/bench_lock.py), as tools/run_fuzzers.sh and tools/fuzz_control.py do,
and refuses to start while a timing run holds it.

Run tools/run_fuzzers.sh and tools/fuzz_control.py on the same build first: they check that the sanitizers are
on and that the target finds a hole.

Usage: python3 -I tools/fuzz_campaign.py BUILD_DIR MONITOR OUT_DIR --seconds N [--workers N] [--seed N]
       BUILD_DIR  a built fuzz build directory, such as build/fuzz
       MONITOR    the access_monitor program of a plain build
       OUT_DIR    a directory that does not exist yet
       --seed N   worker k gets the random seed N + k; the default is 1
"""
import argparse
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
import bench_lock  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SEEDS = os.path.join(ROOT, "fuzz/corpus/load")


def counts(path):
    """The figures at the end of a worker's log, from the target itself and from libFuzzer."""
    with open(path, errors="replace") as f:
        log = f.read()
    found = dict(re.findall(r"^stat(?:us)?::(\w+): +(\d+)$", log, re.M))
    missing = {"inputs", "plans_run", "cpu_seconds", "number_of_executed_units"} - set(found)
    return found, missing


def main():
    ap = argparse.ArgumentParser(usage=__doc__.split("Usage: ")[1])
    ap.add_argument("build")
    ap.add_argument("monitor")
    ap.add_argument("out")
    ap.add_argument("--seconds", type=int, required=True)
    ap.add_argument("--workers", type=int, default=2)
    ap.add_argument("--seed", type=int, default=1)
    args = ap.parse_args()
    lock = bench_lock.take("fuzz_campaign")  # held, with the workers, until main returns  # noqa: F841
    target = os.path.join(args.build, "fuzz", "fuzz_load")
    env = dict(os.environ, ASAN_OPTIONS="abort_on_error=0:detect_leaks=0",
               UBSAN_OPTIONS="abort_on_error=0:print_stacktrace=1:halt_on_error=1")
    os.makedirs(args.out)  # fails if it exists: an older corpus would change what is run

    workers = []
    for k in range(args.workers):
        name = os.path.join(args.out, "worker-%d" % k)
        os.mkdir(name)
        with open(name + ".log", "w") as log:
            workers.append(subprocess.Popen(
                [target, "-max_total_time=%d" % args.seconds, "-seed=%d" % (args.seed + k), "-timeout=10",
                 "-rss_limit_mb=1024", "-max_len=16384", "-print_final_stats=1",
                 "-artifact_prefix=%s-" % name, name, SEEDS], stdout=log, stderr=log, env=env))
    codes = [w.wait() for w in workers]

    bad, rows = [], []
    for k, code in enumerate(codes):
        found, missing = counts(os.path.join(args.out, "worker-%d.log" % k))
        if code != 0:
            bad.append("worker %d: exit code %d" % (k, code))
        if missing:
            bad.append("worker %d: its log has no %s" % (k, ", ".join(sorted(missing))))
        rows.append(dict(found, seed=args.seed + k, exit=code))
    columns = ["seed", "exit", "cpu_seconds", "inputs", "plans_run", "new_units_added"]
    columns += sorted({c for r in rows for c in r if c.startswith("FCP_")})
    with open(os.path.join(args.out, "summary.tsv"), "w") as f:
        f.write("\t".join(columns) + "\n")
        for r in rows:
            f.write("\t".join(str(r.get(c, "")) for c in columns) + "\n")

    corpus = os.path.join(args.out, "corpus")
    os.mkdir(corpus)
    found = [os.path.join(args.out, "worker-%d" % k) for k in range(args.workers)]
    with open(os.path.join(args.out, "merge.log"), "w") as log:
        if subprocess.run([target, "-merge=1", "-max_len=16384", "-rss_limit_mb=1024", corpus] + found,
                          stdout=log, stderr=log, env=env).returncode != 0:
            bad.append("the corpora do not merge (merge.log)")
    monitor = subprocess.run([args.monitor, os.path.join(ROOT, "core_tests/golden"), corpus],
                             capture_output=True, text=True, errors="replace")
    sys.stdout.write(monitor.stdout[-4000:] + monitor.stderr[-4000:])
    if monitor.returncode != 0:
        bad.append("the access monitor fails on the corpus")

    for b in bad:
        print("fuzz_campaign: " + b, file=sys.stderr)
    total = {c: sum(int(r.get(c, 0)) for r in rows) for c in ("cpu_seconds", "inputs", "plans_run")}
    print("%s fuzz campaign: %d workers, %.2f CPU-hours, %d inputs, %d plans run, %d inputs in the merged corpus"
          % ("FAIL" if bad else "ok  ", args.workers, total["cpu_seconds"] / 3600, total["inputs"],
             total["plans_run"], len(os.listdir(corpus))))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
