#!/usr/bin/env python3
"""Weaken one rule of fcp_load at a time, and see whether core_tests/field_sweep.c finds a plan that shows it.

The faults are those of FAULTS: each leaves the rule in place, and wrong for a few plans only. They are here
because the other tests of the core do not see them. On 29 December 2026 the C driver, with its golden
blobs, its geometry test and its corpus, passed with each of them, and so did the access monitor. The fuzz
target (fuzz/load.c, seeds 1 and 2, at most 400 000 inputs each) found five of the nine: O3's 32 bits, O1,
T4 and I1's AUX with both seeds, O3's AUX with one. It did not find the other four.

The sweep must fail for each fault, with the message that belongs to it. The same binary without a fault
must pass on every part of the sweep that a fault needed.

The core and the sweep are built with the commands of an existing build directory, all faults in one binary, as
in tools/mutation_sweep.py.

Usage: python3 -I tools/field_sweep_control.py BUILD_DIR [--jobs N]
       BUILD_DIR  a configured plain build directory, such as build/dev
"""
import argparse
import concurrent.futures
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
import mutation_sweep as ms  # noqa: E402

PARTS = 64  # a fault is looked for in part 0 of PARTS, then in part 1, and so on
SWEEP = "core_tests/field_sweep.c"
OUTSIDE = "an address outside its buffer or table"
LAST = "load_max_corner(op, slots[i], sh.e[i], &bad)"
SRC = "load_corner(op, &op->src, sh.e[1])"
AUX = "load_corner(op, &op->aux, sh.e[2])"
READ = "load_corner(op, s, read_e[i])"
FOURTH = " - (op->counts[3] - 1u) * (uint64_t)%s"  # the last address, without the fourth loop

# (rule, what is wrong, code in core/load.c, the broken code, what the sweep says). The code occurs once in the
# file. It is an expression, or the part of it between two @ is.
FAULTS = [
    ("O3", "the last address in 32 bits", "load_corner_u64(s->off, count, stride, bad)",
     "(uint32_t)load_corner_u64(s->off, count, stride, bad)", OUTSIDE),
    ("O3", "SRC without its fourth loop", LAST,
     LAST + FOURTH % "(i == 1u ? op->src.strides[3] : 0u)", OUTSIDE),
    ("O3", "AUX without its fourth loop", LAST,
     LAST + FOURTH % "(i == 2u ? op->aux.strides[3] : 0u)", OUTSIDE),
    ("O1", "a fourth loop of no iterations", "op->counts[d] < 2u",
     "op->counts[d] < 2u && !(d == 3u && op->counts[d] == 0u)", "a loop of no iterations"),
    ("T4", "a PERM table right after another is not checked", "(e->flags & FCP_TAB_PERM) == 0u",
     "(e->flags & FCP_TAB_PERM) == 0u || (t > 0u && (pl->tables[t - 1u].flags & FCP_TAB_PERM) != 0u)",
     "an element written twice by one op"),
    ("A1", "SRC without its fourth loop", SRC, SRC + FOURTH % "op->src.strides[3]",
     "a DST that overlaps SRC"),
    ("A2", "AUX without its fourth loop", AUX, AUX + FOURTH % "op->aux.strides[3]",
     "a DST that overlaps AUX"),
    ("I1", "SRC without its fourth loop", READ, READ + FOURTH % "(i == 0u ? s->strides[3] : 0u)",
     "a read of an element that nothing wrote"),
    ("I1", "AUX not checked where SRC has the same buffer", "@sh.aux == LOAD_AUX_BUFFER@}",
     "sh.aux == LOAD_AUX_BUFFER && op->src.target != op->aux.target",
     "an AUX read of an element that nothing wrote"),
]


def build_sweep(build, out, jobs):
    """Builds the sweep with every fault in its core, in `out`. Fault n is mutant n."""
    commands = ms.compile_commands(build, lambda args: any("fcp_core_swept.dir" in a for a in args))
    commands.update({SWEEP: c for p, c in ms.compile_commands(build).items() if p == SWEEP})
    if "core/load.c" not in commands or SWEEP not in commands:
        sys.exit("field_sweep_control: %s is not a plain build" % build)
    os.makedirs(out, exist_ok=True)
    ms.BY_HAND = [(ms.LOAD, "", code, [(rule + what, broken)])
                  for rule, what, code, broken, _ in FAULTS]
    order = []
    for path in ms.SOURCES:
        f = ms.SourceFile(path)
        f.add_by_hand()
        found, text = f.finish(len(order) + 1)
        order += [m.mutation for m in found]
        with open(os.path.join(out, os.path.basename(path)), "w", encoding="utf-8") as g:
            g.write(text)
    for name, text in (("select.h", ms.SELECT_H), ("select.c", ms.SELECT_C)):
        with open(os.path.join(out, name), "w") as g:
            g.write(text)
    steps, objects = zip(*(ms.compile_step(commands, p, out) for p in sorted(commands)))
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        list(pool.map(ms.run, steps))
    binary = os.path.join(out, "field_sweep")
    ms.run([commands[SWEEP][0], os.path.join(out, "select.c")] + list(objects) + ["-o", binary])
    return binary, order


def sweep(binary, number, part):
    """Runs one part with mutant `number`. Returns (whether it passed, the first thing that it found)."""
    r = subprocess.run([binary, os.path.join(ms.ROOT, "core_tests/golden"), str(part), str(PARTS)],
                       capture_output=True, text=True, errors="replace",
                       env=dict(os.environ, FCP_MUTANT=str(number)))
    said = re.search(r"^\w+, from .*|^control: .*", r.stdout, re.M)
    return r.returncode == 0, said.group(0) if said else "exit code %d: %s" % (r.returncode, r.stderr[-300:])


def first_part(binary, number):
    """The first part that fails with mutant `number`, and what it found. (None, "") if all pass."""
    for part in range(PARTS):
        ok, said = sweep(binary, number, part)
        if not ok:
            return part, said
    return None, ""


def main():
    ap = argparse.ArgumentParser(usage=__doc__.split("Usage: ")[1])
    ap.add_argument("build")
    ap.add_argument("--jobs", type=int, default=2)
    args = ap.parse_args()
    build = os.path.abspath(args.build)
    binary, order = build_sweep(build, os.path.join(build, "field-sweep-control"), args.jobs)

    bad, parts = 0, {0}
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        found = [pool.submit(first_part, binary, order.index(f[0] + f[1]) + 1) for f in FAULTS]
        for (rule, what, _, _, want), f in zip(FAULTS, found):
            part, said = f.result()
            ok = part is not None and said.endswith(": " + want)
            bad += not ok
            if part is not None:
                parts.add(part)
            print("%s %s, %s: %s" % ("ok  " if ok else "FAIL", rule, what, "not found" if part is None else
                                     "found in part %d of %d (%s)" % (part, PARTS, said)), flush=True)
        for part, (ok, said) in zip(sorted(parts), pool.map(lambda p: sweep(binary, 0, p), sorted(parts))):
            bad += not ok
            print("%s no fault, part %d: %s" % ("ok  " if ok else "FAIL", part, "passes" if ok else said))
    print("%s field sweep control: %d faults in fcp_load, %d wrong answers"
          % ("ok  " if bad == 0 else "FAIL", len(FAULTS), bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
