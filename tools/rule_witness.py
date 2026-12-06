#!/usr/bin/env python3
"""Switch off one test of fcp_load at a time, and ask the access monitor what the blobs that its rule rejects
do then (docs/rule-witnesses.tsv).

A test is a condition of core/load.c that makes fcp_load return a rule's status: `if (COND) { return
FCP_E_<rule>; }`, where each operand of a || in COND is a test of its own, or `return COND ? FCP_OK :
FCP_E_<rule>;` (or the other way round). Every return of a rule's status must be one of these, or the tool
stops. A test is switched off with the mutant of tools/mutation_sweep.py that keeps it from firing: "never
true" of the test, or of the first operand of an &&; "always true" of the condition of FCP_OK ? : <rule>.

The broken core is built into the access monitor (core_tests/access_monitor.c), which then checks each
golden blob (core_tests/golden/MANIFEST.tsv) whose status is that rule. A blob's outcome is the worst of
the monitor's violations, if there are any: the first, in the order of BREAKS, of the kinds it reports.
Otherwise it is a crash, the status of another rule, "ran clean" (it loaded and ran, and the monitor saw
nothing wrong), or that it loaded and is too big for the monitor to run. Without a
mutant each of those blobs must still be rejected by its rule, or the tool fails.

The column `breaks` says what a violation breaks (BREAKS): a part of the guarantee (docs/guarantee.md), that
is `load` (fcp_load touches memory it was not given, or works too long), `reads`, `writes`, `W(P)` or `OUT`;
or `format`, a rule of docs/format.md section 5 that the monitor checks and the guarantee does not state,
such as an op that reads IN outside its SRC, or an element that another buffer wrote last. It says `crash`
or `no end` for those, and `-` for the rest. Each of these but `-` is a witness: without the test, fcp_load
accepts a plan that the monitor shows to be wrong. A blob that runs clean shows only that this one blob does
not need the rule.

The table has a row for each test and each blob of its rule that the rule no longer rejects, and a row with
the blob "-" for a test that every blob of its rule still meets in some other test of the rule. Without
--write the tool fails if the table is not today's.

Usage: python3 -I tools/rule_witness.py BUILD_DIR [--jobs N] [--write]
       BUILD_DIR  a configured build directory without sanitizers, such as build/dev: its compile commands
                  include the core traced for the monitor (fcp_core_traced). Nothing in it is built.
       --write    write docs/rule-witnesses.tsv
"""
import argparse
import concurrent.futures
import difflib
import os
import re
import subprocess
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
import mutation_sweep as ms  # noqa: E402

ROOT = ms.ROOT
TABLE = os.path.join(ROOT, "docs", "rule-witnesses.tsv")
GOLDEN = os.path.join(ROOT, "core_tests", "golden")
MONITOR = "core_tests/access_monitor.c"
HEADER = "rule\tfunction\tcode\tmutation\tblob\tbreaks\toutcome\n"
TIMEOUT = 60  # seconds for one blob; each takes well under one

# The mutants of mutation_sweep.py read the mutant's number from a global. The monitor reports any access of
# the traced core to memory that is not the blob's, the arena's or the stack's, so the number comes from a
# function that is not traced.
SELECT_H = """unsigned fcp_mutant_value(void);
#define FCP_MUTATE(number, broken, code) (fcp_mutant_value() == (number) ? (broken) : (code))
"""
SELECT_C = """#include <stdlib.h>
static unsigned mutant;
__attribute__((constructor)) static void pick(void)
{
    const char *s = getenv("FCP_MUTANT");
    if (s != NULL)
        mutant = (unsigned)strtoul(s, NULL, 10);
}
unsigned fcp_mutant_value(void);
unsigned fcp_mutant_value(void)
{
    return mutant;
}
"""

RULE = rb"FCP_E_([A-Z][0-9])_\w*"
GAP = rb"(?:\s|/\*.*?\*/)*"  # white space and comments


# ---- the tests -------------------------------------------------------------------------------------

def stop(text, at, why):
    sys.exit("rule_witness: line %d of %s: %s" % (text.count(b"\n", 0, at) + 1, ms.LOAD, why))


def close_quote(text, at):
    """The index of the quote that closes the character or string literal at `at`."""
    ch, i = text[at:at + 1], at + 1
    while text[i:i + 1] != ch:
        i += 2 if text[i:i + 1] == b"\\" else 1
    return i


def close_of(text, at):
    """The index of the ) that closes the ( at `at`."""
    depth, i = 0, at
    while i < len(text):
        ch = text[i:i + 1]
        if ch in (b"'", b'"'):
            i = close_quote(text, i)
        elif ch == b"(":
            depth += 1
        elif ch == b")":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    stop(text, at, "a ( that is not closed")


def strip(text, b, e):
    """[b, e) without the white space and the parentheses around it."""
    while True:
        while text[b:b + 1].isspace():
            b += 1
        while text[e - 1:e].isspace():
            e -= 1
        if text[b:b + 1] != b"(" or close_of(text, b) != e - 1:
            return b, e
        b, e = b + 1, e - 1


def split(text, b, e, operator):
    """The operands of `operator` (|| or &&) in [b, e), outside parentheses: [(b, e), ...]."""
    parts, depth, i, start = [], 0, b, b
    while i < e:
        ch = text[i:i + 1]
        if ch in (b"'", b'"'):
            i = close_quote(text, i)
        elif ch == b"(":
            depth += 1
        elif ch == b")":
            depth -= 1
        elif depth == 0 and text[i:i + 2] == operator:
            parts.append(strip(text, start, i))
            start = i = i + 2
            continue
        i += 1
    return parts + [strip(text, start, e)]


def leaf(text, b, e):
    """Is [b, e) one condition of mutation_sweep.py: no && or || outside parentheses, nor !( ... ) of one?"""
    if len(split(text, b, e, b"||")) > 1 or len(split(text, b, e, b"&&")) > 1:
        return False
    return leaf(text, *strip(text, b + 1, e)) if text[b:b + 1] == b"!" else True


def off_switches(text, b, e):
    """The conditions whose "never true" mutant switches off the test [b, e), or one test of it each."""
    b, e = strip(text, b, e)
    either = split(text, b, e, b"||")
    if len(either) > 1:
        return [r for part in either for r in off_switches(text, *part)]
    both = split(text, b, e, b"&&")
    if not leaf(text, *both[0]):
        stop(text, b, "no one mutant switches off the test %r" % text[b:e].decode())
    return [both[0]]


def rule_tests(text):
    """Each test of a rule in the C source `text` (bytes), in order: [(begin, end, rule, mutation), ...]."""
    found, covered = [], []
    for m in re.finditer(rb"\bif\s*\(", text):
        close = close_of(text, m.end() - 1)
        r = re.compile(rb"%s\{%sreturn %s;%s\}" % (GAP, GAP, RULE, GAP), re.S).match(text, close + 1)
        if r:
            found += [(b, e, r.group(1).decode(), "never true") for b, e in off_switches(text, m.end(), close)]
            covered.append((m.start(), r.end()))
    ternary = rb"\breturn\s+([^;?]*?)\s*\?\s*(?:FCP_OK\s*:\s*%s|%s\s*:\s*FCP_OK)\s*;" % (RULE, RULE)
    for m in re.finditer(ternary, text):
        b, e = strip(text, m.start(1), m.end(1))
        if not leaf(text, b, e):
            stop(text, b, "no one mutant switches off the test %r" % text[b:e].decode())
        rule, mutation = (m.group(2), "always true") if m.group(2) else (m.group(3), "never true")
        found.append((b, e, rule.decode(), mutation))
        covered.append((m.start(), m.end()))
    for m in re.finditer(rb"\breturn\b[^;]*?\b" + RULE, text):
        if not any(b <= m.start() and m.end() <= e for b, e in covered):
            stop(text, m.start(), "a return of a rule's status that is not a test this tool knows")
    return sorted(found)


def tests_of(commands, keys):
    """Each test of a rule in core/load.c: [(rule, the mutant's number, its key), ...]. `keys` are the keys of
    mutation_sweep.write_mutants, whose numbers start with core/load.c's."""
    f = ms.SourceFile(ms.LOAD)
    f.add_conditions(commands[ms.LOAD])
    f.add_by_hand()
    f.finish(1)
    number = {(b, e, m.mutation): n for n, (b, _, e, m, _) in enumerate(f.mutants, 1)}
    tests = []
    for b, e, rule, mutation in rule_tests(f.bytes):
        n = number.get((b, e, mutation))
        if n is None:
            stop(f.bytes, b, "mutation_sweep.py has no %s mutant of %r" % (mutation, f.bytes[b:e].decode()))
        key = keys[n - 1]
        if key.file != ms.LOAD or key.mutation != mutation or key.code.split(" #")[0] != " ".join(
                f.bytes[b:e].decode().split()):
            sys.exit("rule_witness: mutant %d is %s, not %r" % (n, key, f.bytes[b:e].decode()))
        tests.append((rule, n, key))
    return tests


# ---- the build -------------------------------------------------------------------------------------

def build_monitor(build, out, jobs, select=(SELECT_H, SELECT_C)):
    """Builds the access monitor with the broken core, in `out`. Returns (the monitor, the tests). `select` is
    the header and the source that say which mutants are on (tools/planner_bugs.py has its own)."""
    plain = ms.compile_commands(build)
    traced = ms.compile_commands(build, lambda args: "-fsanitize=thread" in args)
    core = sorted(p for p in traced if p.startswith("core/"))
    if ms.LOAD not in core or MONITOR not in plain:
        sys.exit("rule_witness: %s has no access monitor; configure it without sanitizers" % build)
    keys = ms.write_mutants(plain, out)
    for name, text in zip(("select.h", "select.c"), select):
        with open(os.path.join(out, name), "w") as g:
            g.write(text)
    steps = [ms.compile_step(traced, p, out) for p in core] + [ms.compile_step(plain, MONITOR, out)]
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        list(pool.map(ms.run, [s for s, _ in steps]))
    monitor = os.path.join(out, "access_monitor")
    # Without -fsanitize=thread, as CMake links it: the monitor supplies what the runtime would.
    ms.run([plain[MONITOR][0], os.path.join(out, "select.c")] + [o for _, o in steps] + ["-lm", "-o", monitor])
    return monitor, tests_of(plain, keys)


# ---- the runs --------------------------------------------------------------------------------------

def outcome(code, said, timed_out):
    """What happened to a blob, from the exit code and the output of `access_monitor --one`."""
    lines = said.splitlines()
    found = [line for line in lines if line.startswith("violation: ")]
    if found:  # min keeps the first of equals
        order = [part for part, _ in BREAKS] + ["format"]
        return min(found, key=lambda line: order.index(breaks(line)))
    if timed_out:
        return "no end in %d s" % TIMEOUT
    if code is not None and code > 1:
        sys.exit("rule_witness: the access monitor exited with %d:\n%s" % (code, said))
    status = [re.match(r"(FCP_\w+), (run|not run|above the limits)$", line) for line in lines]
    status = [s for s in status if s]
    if code is None or code < 0 or not status:
        return "crash"
    name, what = status[-1].groups()
    if name != "FCP_OK":
        return "rejected: " + name
    return "ran clean" if what == "run" else "loaded, too big for the monitor to run"


# What a violation breaks, tried in order; any other violation breaks the format only. A blob's outcome is
# its violation that comes first in this order.
BREAKS = [
    ("load", r"of the blob|outside the blob, the arena and the stack|loads of intervals"),
    ("writes", r"a store of \d+ bytes outside the arrays|a store to byte \d+ of the arena|"
               r"the store of element \d+ of IN \w+ is outside DST's buffer"),
    ("reads", r"a load of \d+ bytes outside the arrays|a load from the record of op|and in no other table$|"
              r"reads an element that nothing has written$"),
    ("W(P)", r"element-steps, and W\(P\) is|^violation: \d+ ops ran$"),
    ("OUT", r"no op has written element \d+ of OUT$"),
]


def breaks(said):
    """What an outcome breaks: a part of the guarantee, the format only, "crash", "no end", or "-"."""
    if said == "crash" or said.startswith("no end"):
        return said.split(" in ")[0]
    if not said.startswith("violation: "):
        return "-"
    return next((part for part, pattern in BREAKS if re.search(pattern, said)), "format")


def check(monitor, number, blob):
    env = dict(os.environ, FCP_MUTANT=str(number))
    try:
        r = subprocess.run([monitor, "--one", GOLDEN, blob], capture_output=True, text=True, errors="replace",
                           env=env, timeout=TIMEOUT)
    except subprocess.TimeoutExpired as e:
        said = e.stdout.decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or "")
        return outcome(None, said, True)
    return outcome(r.returncode, r.stdout + r.stderr, False)


def golden_blobs():
    """{rule: [(file, status), ...]} for the golden blobs that a rule rejects."""
    blobs = {}
    with open(os.path.join(GOLDEN, "MANIFEST.tsv")) as f:
        rows = [line.rstrip("\n").split("\t") for line in f]
    name = rows[0].index("name")
    for row in rows[1:]:
        m = re.match(r"FCP_E_([A-Z][0-9])_", row[name])
        if m:
            blobs.setdefault(m.group(1), []).append((row[0], row[name]))
    return blobs


def table(tests, blobs, results):
    rows = [HEADER]
    for rule, number, key in tests:
        said = [(blob, results[number, blob], status) for blob, status in blobs.get(rule, [])]
        past = [(blob, what) for blob, what, status in said if what != "rejected: " + status]
        for blob, what in past or [("-", "every blob of the rule is still rejected by it")]:
            rows.append("\t".join((rule, key.function, key.code, key.mutation, blob, breaks(what), what)) + "\n")
    return rows


def witness(row, guarantee=False):
    """Does this row of the table show a plan that the monitor finds wrong? With `guarantee`, one that breaks
    the guarantee itself, not only the format."""
    part = row.split("\t")[5]
    return part != "-" and not (guarantee and part == "format")


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("build")
    p.add_argument("--jobs", type=int, default=2)
    p.add_argument("--write", action="store_true")
    args = p.parse_args()
    monitor, tests = build_monitor(os.path.abspath(args.build), os.path.join(os.path.abspath(args.build),
                                                                              "rule-witness"), args.jobs)
    blobs = golden_blobs()
    rules = sorted({rule for rule, _, _ in tests})
    runs = [(0, blob) for rule in rules for blob, _ in blobs.get(rule, [])]
    runs += [(n, blob) for rule, n, _ in tests for blob, _ in blobs.get(rule, [])]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = dict(zip(runs, pool.map(lambda r: check(monitor, *r), runs)))

    failed = 0
    for rule in rules:  # the control: no mutant, and each blob is rejected by its rule
        for blob, status in blobs.get(rule, []):
            if results[0, blob] != "rejected: " + status:
                print("FAIL %s without a mutant: %s, and the manifest says %s" % (blob, results[0, blob], status))
                failed += 1
    rows = table(tests, blobs, results)
    for rule in rules:
        mine = [r for r in rows[1:] if r.startswith(rule + "\t")]
        print("# %s: %d tests, %d blobs; %d tests with a witness, %d that break the guarantee" % (
            rule, sum(t[0] == rule for t in tests), len(blobs.get(rule, [])),
            len({r.split("\t")[2] for r in mine if witness(r)}),
            len({r.split("\t")[2] for r in mine if witness(r, True)})))
    if args.write:
        with open(TABLE, "w") as f:
            f.writelines(rows)
        print("wrote %s: %d rows" % (os.path.relpath(TABLE, ROOT), len(rows) - 1))
    else:
        with open(TABLE) as f:
            old = f.readlines()
        if old != rows:
            sys.stdout.writelines(difflib.unified_diff(old, rows, "committed", "today", n=0))
            print("FAIL %s is not today's: if the change is meant, rerun with --write" % os.path.relpath(TABLE, ROOT))
            failed += 1
    witnessed = sorted({r.split("\t")[0] for r in rows[1:] if witness(r)})
    broken = sorted({r.split("\t")[0] for r in rows[1:] if witness(r, True)})
    print("%s rule witnesses: %d tests of %d rules, %d runs; a witness for %d rules (%s), %d of which break the "
          "guarantee (%s)" % ("ok" if failed == 0 else "FAIL", len(tests), len(rules), len(runs), len(witnessed),
                              " ".join(witnessed), len(broken), " ".join(broken)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
