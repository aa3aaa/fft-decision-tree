#!/usr/bin/env python3
"""Switch off one rule of fcp_load at a time, and see whether the fuzz target finds a blob that shows it.

A fuzzer that finds nothing says something about the core only if it would find a hole. This builds the
load-and-execute target (fuzz/load.c, fuzz/mutate.c) with the broken core of tools/mutation_sweep.py, and runs
it from the seed corpus once for each mutant of CONTROLS: the test of one rule, made "never true". Each run
must end in a crash within RUNS inputs. The same binary without a mutant must not crash in as many.

SLOW lists rules that the target finds too slowly to check here, and NOT_SEEN rules whose absence it does not
show in 2 million inputs: the blobs that break them make an op read or write memory that the plan owns,
in the same order in both of the target's runs, so neither a guard page, a sanitizer nor the two fills notice
it. --all runs both too, and reports without failing. The access monitor (core_tests/access_monitor.c) and the
golden blobs are what check those rules.

Usage: python3 -I tools/fuzz_control.py BUILD_DIR [--jobs N] [--runs N] [--all]
       BUILD_DIR  a fuzz build directory, such as build/fuzz, that has been built
       --runs N   the most inputs for each run (default: RUNS)
       --all      also the rules of SLOW and NOT_SEEN
"""
import argparse
import concurrent.futures
import os
import re
import shlex
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
import mutation_sweep as ms  # noqa: E402

RUNS = 400000

# (rule, function, code): the "never true" mutant of that code in core/load.c (docs/mutation-sweep.tsv).
CONTROLS = [
    ("S1", "load_buffers", "(uint64_t)b->work_off + b->len > pl->work_elems"),
    ("T2", "load_tables", "e->data != cursor"),
    ("T3", "load_tables", "load_u32(c, e->data + 4u * k) >= e->bound"),
    ("T4", "load_tables", "!ok"),
    ("O1", "load_o1", "op->counts[d] < 2u"),
    ("O2", "load_buffer_slot_ok", "s->target >= pl->n_buffers"),
    ("O2", "load_o2", "a->target >= pl->n_tables"),
    ("O3", "load_ops", "hi >= load_slot_limit(pl, slots[i], is_table)"),
    ("D2", "load_ops", "(t->flags & FCP_TAB_PERM) == 0u"),
    ("D3", "load_ops", "op->dst.target == FCP_BUF_IN"),
    ("I1", "load_ops", "!load_sets_covers(&sets, s->target, h.lo, h.hi + 1u)"),
    ("F1", "load_ops", "!load_sets_covers(&sets, LOAD_SET_OUT_WRITTEN, 0, pl->n)"),
]
# Found with seed 1 on the author's Mac after 1 051 277 and 80 434 inputs: past RUNS, or too near it to rely on
# with another platform's mutations.
SLOW = [
    ("O4", "load_ops", "pl->buffers[ds[i]->target].len < pl->tables[ds[i]->index].bound"),
    ("D1", "load_ops", "s != FCP_OK #3"),
]
NOT_SEEN = [
    ("S2", "load_buffers", "ai < aj + pl->buffers[j].len"),
    ("A1", "load_ops", "load_overlap(hd, hs)"),
    ("A2", "load_ops", "load_overlap(hd, ha)"),
    ("D3", "load_ops", "op->src.target == FCP_BUF_IN"),
]


def link_flags(line):
    """The target's link line (`ninja -t commands`) without its objects, the core's archive, its output and the
    linker's dependency file (CMake on Linux), so that it links the broken core instead. The paths left in it
    are relative to the build directory, where the link runs."""
    words, link, i = shlex.split(line), [], 0
    while i < len(words):
        w = words[i]
        if w == "-o" or (w == "-Xlinker" and words[i + 1:i + 2] and words[i + 1].startswith("--dependency-file")):
            i += 2
            continue
        i += 1
        if w not in (":", "&&", "core/libfcp_core.a") and not w.endswith(".o") \
                and not w.startswith("-Wl,--dependency-file"):
            link.append(w)
    return link


def build_target(build, out, jobs):
    """Builds fuzz_load with the broken core, in `out`. Returns (target, the mutants' keys)."""
    commands = ms.compile_commands(build)
    if "fuzz/load.c" not in commands or "fuzz/mutate.c" not in commands:
        sys.exit("fuzz_control: %s is not a fuzz build" % build)
    keys = ms.write_mutants(commands, out)
    paths = ["core/status.c", "core/codelets/codelets.c", "core/load.c", "core/exec.c", "fuzz/load.c",
             "fuzz/mutate.c"]
    steps, objects = zip(*(ms.compile_step(commands, p, out) for p in paths))
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        list(pool.map(ms.run, steps))
    # The link line of the real target, with these objects in place of its own and of the core's archive.
    r = subprocess.run(["ninja", "-C", build, "-t", "commands", "fuzz/fuzz_load"], capture_output=True,
                       text=True)
    if r.returncode != 0:
        sys.exit("fuzz_control: ninja -t commands: %s" % r.stderr)
    link = link_flags(r.stdout.strip().split("\n")[-1])
    target = os.path.join(out, "fuzz_load")
    command = link[:1] + [os.path.join(out, "select.c")] + list(objects) + link[1:] + ["-o", target]
    r = subprocess.run(command, capture_output=True, text=True, errors="replace", cwd=build)
    if r.returncode != 0:
        sys.exit("fuzz_control: %s\n%s" % (shlex.join(command), r.stderr[-4000:]))
    return target, keys


def fuzz(target, number, runs, out):
    """Runs the target with mutant `number`. Returns (the inputs until it crashed, or None; what it said)."""
    work = os.path.join(out, "work-%d" % number)
    shutil.rmtree(work, ignore_errors=True)  # libFuzzer reads the first directory as a corpus, and writes to it
    os.makedirs(work)
    env = dict(os.environ, FCP_MUTANT=str(number),
               ASAN_OPTIONS="detect_leaks=0:abort_on_error=0:symbolize=0:allocator_may_return_null=1",
               UBSAN_OPTIONS="halt_on_error=1:symbolize=0")
    r = subprocess.run([target, "-runs=%d" % runs, "-seed=1", "-max_len=16384", "-timeout=10",
                        "-rss_limit_mb=1024", "-print_final_stats=1", "-artifact_prefix=%s-" % work, work,
                        os.path.join(ms.ROOT, "fuzz/corpus/load")],
                       capture_output=True, text=True, errors="replace", env=env)
    if r.returncode == 0:
        return None, ""
    n = re.search(r"^stat::number_of_executed_units: *(\d+)", r.stderr, re.M)
    said = re.search(r"AddressSanitizer: \w[\w-]*|AddressSanitizer:DEADLYSIGNAL|runtime error: [^:\n]*"
                     r"|^fuzz_load: [^\n]*|libFuzzer: [^\n]*", r.stderr, re.M)
    return int(n.group(1)) if n else -1, said.group(0) if said else "exit code %d" % r.returncode


def main():
    ap = argparse.ArgumentParser(usage=__doc__.split("Usage: ")[1])
    ap.add_argument("build")
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--runs", type=int, default=RUNS)
    ap.add_argument("--all", action="store_true")
    args = ap.parse_args()
    build = os.path.abspath(args.build)
    out = os.path.join(build, "fuzz-control")
    target, keys = build_target(build, out, args.jobs)
    numbers = {tuple(k): n for n, k in enumerate(keys, 1)}

    # (mutant, rule, what, must crash)
    todo = [(0, "none", "the core as it is", False)]
    for rules, must in ((CONTROLS, True), (SLOW + NOT_SEEN if args.all else [], None)):
        for rule, function, code in rules:
            key = (ms.LOAD, function, code, "never true")
            if key not in numbers:
                sys.exit("fuzz_control: %s, `%s` is not a mutant of today's core" % (function, code))
            todo.append((numbers[key], rule, "%s, `%s` never true" % (function, code), must))
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = pool.map(lambda t: fuzz(target, t[0], args.runs, out), todo)
        for (number, rule, what, must), (runs, said) in zip(todo, results):
            ok = must is None or (runs is not None) == must
            bad += not ok
            print("%s %s off (%s): %s" % ("ok  " if ok else "FAIL", rule, what,
                                          "no crash in %d inputs" % args.runs if runs is None
                                          else "crash after %d inputs: %s" % (runs, said)), flush=True)
    print("%s fuzz control: %d rules switched off, each found within %d inputs; none without a mutant"
          % ("ok  " if bad == 0 else "FAIL", len(CONTROLS), args.runs))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
