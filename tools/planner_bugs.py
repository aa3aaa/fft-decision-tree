#!/usr/bin/env python3
"""Put bugs into the planner's lowering one at a time, and ask the core what it makes of the plans
(docs/planner-bugs.tsv): docs/plan.md section 5's planner bug injection.

Each bug is one edit of a planner source (BUGS): an expression replaced by a wrong one, or a statement left
out. The tool writes a copy of each file it edits in which every edit is behind a switch that the harness
(tests/planner_bugs.cpp) sets at run time, `(FCP_PLANNER_BUG(n) ? (wrong) : (right))` or
`if (!FCP_PLANNER_BUG(n)) { statement }`, so that one build holds them all. The text an edit replaces must
occur exactly once in its file, with the context the edit gives, or the tool stops. Six more edits (CHECKS)
put the planner's own checks of a finished plan behind a second switch, FCP_PLANNER_CHECKS_OFF.

The harness lowers each request of its fixed list with one bug switched on: once with the planner's checks,
which says whether the planner refuses the plan (the column `planner`), and once without them. That blob goes
to the core (the column `core`): fcp_load rejects it, naming a rule, or loads it, and then the harness runs it
on the pre-registered accuracy inputs against the double-double reference. Its answer is right when its error
is within 8*u*L. The checks only throw, so a plan that passes them is the same blob.

The tool then runs each blob that loaded through the access monitor (core_tests/access_monitor.c), which
reports any access the guarantee (docs/guarantee.md) does not allow (the column `monitor`), and each blob that
a rule rejected through the monitor again with every test of that rule switched off, by the mutants of
tools/mutation_sweep.py (the column `rule off`): the positive control, which shows what the rule kept out.
The column `breaks` says what a violation there breaks, as tools/rule_witness.py reads the monitor (BREAKS):
a part of the guarantee (`reads`, `writes`, `W(P)`, `OUT`, `load`), or the format only.

The table has a row for each bug and each request whose outcome or blob the bug changes. The tool fails if:
  - without a bug (the control), a request does not plan, load, run within the bound and run clean under the
    monitor;
  - a blob that the core loaded trips the monitor, which would be a plan outside the guarantee;
  - a bug changes no request, so that nothing tests it;
  - one of bugs 1 to 20 has no row whose blob a rule rejects or whose answer is wrong: such a bug is no
    evidence for the core. Bugs 21 to 23 (EXTRA), beyond the plan's 20, sit where the planner's own checks
    might catch them, and need not reach the core;
  - the table is not today's (without --write).

Usage: python3 -I tools/planner_bugs.py BUILD_DIR [--jobs N] [--write]
       BUILD_DIR  a configured Ninja build directory without sanitizers, such as build/dev: the tool builds
                  the harness and the access monitor from its compile commands and the harness's link line
                  (`ninja -t commands`). Nothing in it is built.
       --write    write docs/planner-bugs.tsv
"""
import argparse
import collections
import concurrent.futures
import difflib
import os
import re
import shlex
import subprocess
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
import fuzz_control as fc  # noqa: E402
import mutation_sweep as ms  # noqa: E402
import rule_witness as rw  # noqa: E402

ROOT = ms.ROOT
TABLE = os.path.join(ROOT, "docs", "planner-bugs.tsv")
HARNESS = "tests/planner_bugs.cpp"
TARGET = "tests/fcp_planner_bugs"
CORE = ["core/status.c", "core/codelets/codelets.c", "core/load.c", "core/exec.c"]
REF = ["ref/reference.cpp"]
HEADER = "bug\tfile\tchange\trequest\tplanner\tcore\tmonitor\trule off\tbreaks\n"
TIMEOUT = 600  # seconds for one run of the harness, all its requests; each takes well under 60

# ---- the edits -------------------------------------------------------------------------------------

# number: the bug's, or "checks". wrong: None leaves the statement `target` out. before, after: context that
# must surround the target, to make it unique.
Edit = collections.namedtuple("Edit", "number file target wrong what before after")


def edit(number, file, target, wrong, what, before="", after=""):
    return Edit(number, file, target, wrong, what, before, after)


S = "planner/stockham.cpp"
GT = "planner/goodthomas.cpp"
PA = "planner/passes.cpp"
RA = "planner/rader.cpp"
BU = "planner/builder.cpp"
CO = "planner/compose.cpp"
BL = "planner/bluestein.cpp"

BUGS = [
    edit(1, S, "u32(std::uint64_t{p.l} * p.m)", "u32(std::uint64_t{p.l} * p.r)",
         "a pass's SRC reads its inputs l*r apart, not l*m"),
    edit(2, S, "u32(std::uint64_t{p.l} * p.r)", "p.l", "a pass's DST stride along a is l, not l*r"),
    edit(3, S, "i < passes.size()", "i + 1 < passes.size()", "the last pass is left out"),
    edit(4, S, "(k - p) % 2 == 0", "p % 2 == 0", "out of place, pass p writes OUT when p is even, not k - p"),
    edit(5, S, "b.scratch(n)", "b.scratch(n / 2)", "the SCRATCH buffer is half as long"),
    edit(6, S, "j * bb", "j * (bb + 1)", "a DIT twiddle is w^(j*(b+1)), not w^(j*b)"),
    edit(7, S, "aff(*table, *base, p.l, {1, 0})", "aff(*table, *base + 1, p.l, {1, 0})",
         "a DIT pass reads its twiddles one entry late"),
    edit(8, S, "in_place ? kOut : kIn", "kIn", "an IN_PLACE plan's first pass reads IN"),
    edit(9, S, "p == k && k % 2 == 1", "p == 1 && k % 2 == 1",
         "IN_PLACE with odd k, the first pass runs in place, not the last"),
    edit(10, GT, "(n2 * a + n1 * b) % n", "n2 * a + n1 * b", "the Ruritanian map without its mod n"),
    edit(11, GT, "e1 * a + e2 * b", "e1 * a + e1 * b", "the CRT map uses e1 for both factors"),
    edit(12, GT, "n2 * mod_inverse(n2, n1)", "n2", "the CRT map's e1 is n2, without its inverse mod n1"),
    edit(13, GT, "b.index_table(crt_map(n1, n2), perm)", "b.index_table(crt_map(n1, n2), n)",
         "the scratch variant's CRT table has no PERM flag", after=";\n        dft(b, n1, op0(aff(s))"),
    edit(14, PA, "aff(table, 0, 1, {0, r, 0})", "aff(table, 0, 1, {0, r, 1})",
         "a codelet pass's twiddles also step along m"),
    edit(15, PA, 'u32(l * B, "l*B")', 'u32(l, "l")', "a pass's SRC stride along m is l, not l*B",
         before="s_strides{1, s.B, "),
    edit(16, RA, "b_.zero(aff(r, live, 0, {1}), {static_cast<std::uint32_t>((n2 - len) * B)});", None,
         "form (b)'s zero padding is left out"),
    edit(17, RA, "at.src.table || in_place", "bool(at.src.table)",
         "IN_PLACE, x_0 is not copied out of the buffer that the ADDB writes"),
    edit(18, RA, "power[i - 1]", "power[i % (q - 1)]", "the output map is rotated by one place"),
    edit(19, BU, "plan_.work_elems", "0u", "every SCRATCH buffer laid out at once starts at work offset 0",
         before="{kBufScratch, len, "),
    edit(20, CO, "(M - pos / V) % M * V", "(M - pos / V) * V", "Bluestein's reversal map without its mod M"),
    edit(21, BL, "b.zero(aff(first, n32, 0, {1}), {M - n32});", None, "Bluestein's zero padding is left out"),
    edit(22, CO, "b_.copy(aff(d.buf, u32((q - 1) * V), 0, {1}), aff(*cells_, a0, 0, {1}), {V});", None,
         "a Rader block's A_0 is not copied behind D"),
    edit(23, CO, "left % 2 == 0 && cur.buf != dst.buf", "left % 2 == 0",
         "a chain's step may write the buffer it reads"),
]
EXTRA = {21, 22, 23}  # beyond docs/plan.md's 20: where the planner's own checks might catch a bug

CHECKS = [
    edit("checks", CO, "size_of(p) != general_size(t, in_place)", "false",
         "lower(): the plan's sizes are general_size's"),
    edit("checks", CO, "check_unit_streams(p);", None, "lower(): every innermost stream has stride 1"),
    edit("checks", S, "check_innermost_stride(p);", None, "plan(): every innermost stream has stride 1"),
    edit("checks", BL, "b.blob_bytes() != plan_bytes(n, c)", "false", "bluestein(): the blob's size"),
    edit("checks", RA, "size != v_parts_.at(level).size", "false", "rader(): the blocks of a level match"),
    edit("checks", BU, "need_[i] == 0", "false", "lay_out_scratch(): every deferred buffer was reserved"),
]


def switch(number):
    return "FCP_PLANNER_CHECKS_OFF" if number == "checks" else "FCP_PLANNER_BUG(%d)" % number


def switched(e):
    """The text that takes e.target's place in the tool's copy."""
    if e.wrong is None:
        if not e.target.endswith(";"):
            raise ValueError("%s: %r is left out, and it is not a statement" % (e.file, e.target))
        return "if (!%s) { %s }" % (switch(e.number), e.target)
    return "(%s ? (%s) : (%s))" % (switch(e.number), e.wrong, e.target)


def line_of(text, at):
    return text.count("\n", 0, at) + 1


def find(text, e):
    """The offset of e.target in text: the one place where before + target + after occurs."""
    whole = e.before + e.target + e.after
    at = [m.start() for m in re.finditer("(?=%s)" % re.escape(whole), text)]
    if len(at) != 1:
        raise ValueError("%s: %r occurs %d times, not once" % (e.file, whole, len(at)))
    return at[0] + len(e.before)


def patch(text, edits):
    """text with each edit behind its switch, and {edit: its line in text}."""
    spots = sorted(((find(text, e), e) for e in edits), key=lambda spot: spot[0])
    for (a, e), (b, _) in zip(spots, spots[1:]):
        if a + len(e.target) > b:
            raise ValueError("%s: two edits overlap at line %d" % (e.file, line_of(text, b)))
    out, last = [], 0
    for at, e in spots:
        out += [text[last:at], switched(e)]
        last = at + len(e.target)
    out.append(text[last:])
    return "".join(out), {e: line_of(text, at) for at, e in spots}


# ---- the build -------------------------------------------------------------------------------------

SELECT_HPP = """namespace fcp::planner_bugs {
unsigned active();
bool checks_off();
} // namespace fcp::planner_bugs
#define FCP_PLANNER_BUG(number) (::fcp::planner_bugs::active() == (number))
#define FCP_PLANNER_CHECKS_OFF (::fcp::planner_bugs::checks_off())
"""

# The monitor's core with any set of mutants on: FCP_MUTANTS is a list of their numbers, such as "12,13".
SELECT_H = """int fcp_mutant_on(unsigned number);
#define FCP_MUTATE(number, broken, code) (fcp_mutant_on(number) ? (broken) : (code))
"""
SELECT_C = """#include <stdlib.h>
static unsigned mutants[256];
static unsigned count;
__attribute__((constructor)) static void pick(void)
{
    const char *s = getenv("FCP_MUTANTS");
    while (s != NULL && *s != '\\0' && count < 256) {
        char *end;
        mutants[count++] = (unsigned)strtoul(s, &end, 10);
        s = *end == ',' ? end + 1 : NULL;
    }
}
int fcp_mutant_on(unsigned number);
int fcp_mutant_on(unsigned number)
{
    for (unsigned i = 0; i < count; ++i) {
        if (mutants[i] == number)
            return 1;
    }
    return 0;
}
"""


def run(command, cwd=ROOT):
    r = subprocess.run(command, capture_output=True, text=True, errors="replace", cwd=cwd)
    if r.returncode != 0:
        sys.exit("planner_bugs: %s\n%s" % (shlex.join(command), r.stderr[-4000:]))


def build_harness(build, out, jobs):
    """Builds the harness with the edited planner, in `out`. Returns (the harness, {edit: its line})."""
    commands = ms.compile_commands(build, lambda args: "-fsanitize=thread" not in args)
    # The planner is the fcp_planner library's sources; a program in planner/ (fcp_explain's main) is not.
    library = ms.compile_commands(
        build, lambda args: "-fsanitize=thread" not in args and any("/fcp_planner.dir/" in a for a in args))
    planner = sorted(p for p in library if p.startswith("planner/") and p.endswith(".cpp"))
    missing = [p for p in CORE + REF + [HARNESS] if p not in commands]
    if missing or not planner:
        sys.exit("planner_bugs: %s has no compile command for %s" % (build, " ".join(missing) or "the planner"))
    edits = BUGS + CHECKS
    lines = {}
    os.makedirs(os.path.join(out, "planner"), exist_ok=True)
    edited = sorted({e.file for e in edits})
    for path in edited:
        with open(os.path.join(ROOT, path)) as f:
            text = f.read()
        try:
            text, where = patch(text, [e for e in edits if e.file == path])
        except ValueError as e:
            sys.exit("planner_bugs: %s" % e)
        lines.update(where)
        with open(os.path.join(out, path), "w") as f:
            f.write(text)
    select = os.path.join(out, "select.hpp")
    with open(select, "w") as f:
        f.write(SELECT_HPP)

    steps, objects = [], []
    for path in CORE + REF + planner + [HARNESS]:
        cc = commands[path]
        made = os.path.join(out, path.replace("/", "_") + ".o")
        if path.startswith("planner/"):
            # -w: a switched edit may earn a warning that the real file does not. The copies include the
            # planner's own headers from planner/.
            source = os.path.join(out if path in edited else ROOT, path)
            steps.append([cc[0], "-include", select] + cc[1:] +
                         ["-w", "-I" + os.path.join(ROOT, "planner"), "-c", source, "-o", made])
        else:
            steps.append(cc + ["-c", os.path.join(ROOT, path), "-o", made])
        objects.append(made)
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        list(pool.map(run, steps))
    # The harness's link line, with these objects in place of its own and of the archives.
    r = subprocess.run(["ninja", "-C", build, "-t", "commands", TARGET], capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit("planner_bugs: ninja -t commands: %s" % r.stderr)
    link = [w for w in fc.link_flags(r.stdout.strip().split("\n")[-1]) if not w.endswith(".a")]
    harness = os.path.join(out, "fcp_planner_bugs")
    run(link[:1] + objects + link[1:] + ["-o", harness], cwd=build)
    return harness, lines


# ---- the runs --------------------------------------------------------------------------------------

Outcome = collections.namedtuple("Outcome", "planner core blob detail")


def harness_run(harness, number, out):
    """{request: Outcome} for one bug (0: none). The blob is its bytes, or None."""
    blobs = os.path.join(out, "blobs", str(number))
    os.makedirs(blobs, exist_ok=True)
    try:
        r = subprocess.run([harness, "--bug", str(number), "--blobs", blobs], capture_output=True, text=True,
                           errors="replace", timeout=TIMEOUT)
    except subprocess.TimeoutExpired:
        sys.exit("planner_bugs: the harness took more than %d s with bug %d" % (TIMEOUT, number))
    if r.returncode not in (0, 1) or (r.returncode == 1 and number != 0):
        sys.exit("planner_bugs: the harness exited with %d with bug %d:\n%s%s" % (
            r.returncode, number, r.stdout[-2000:], r.stderr[-2000:]))
    got = {}
    for line in r.stdout.splitlines():
        name, planner, core, blob, detail = line.split("\t")
        data = None
        if blob != "-":
            with open(os.path.join(blobs, blob), "rb") as f:
                data = f.read()
        got[name] = Outcome(planner, core, (blobs, blob, data) if blob != "-" else None, detail)
    return got


def blob_bytes(o):
    return o.blob[2] if o.blob else None


def changed(control, o):
    """Does the bug change this request's outcome or blob?"""
    return (o.planner, o.core, blob_bytes(o)) != (control.planner, control.core, blob_bytes(control))


def loaded(core):
    return core == "right" or core.startswith("wrong answer")


def rule_of(core):
    """The rule whose status rejected a blob, or None."""
    m = re.match(r"rejected: FCP_E_([A-Z][0-9])_", core)
    return m.group(1) if m else None


def evidence(core):
    """What a row shows of the core: "rule" (a rule rejects the blob), "wrong" (it loads and its answer is
    wrong), or None."""
    return "rule" if rule_of(core) else "wrong" if core.startswith("wrong answer") else None


def check(monitor, blob, mutants):
    """The access monitor's outcome for one blob, with these mutants of the core on."""
    directory, name, _ = blob
    env = dict(os.environ, FCP_MUTANTS=",".join(str(n) for n in mutants))
    try:
        r = subprocess.run([monitor, "--one", directory, name], capture_output=True, text=True,
                           errors="replace", env=env, timeout=rw.TIMEOUT)
    except subprocess.TimeoutExpired as e:
        said = e.stdout.decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or "")
        return rw.outcome(None, said, True)
    return rw.outcome(r.returncode, r.stdout + r.stderr, False)


CLEAN = ("ran clean", "loaded, too big for the monitor to run")


def table(rows):
    return [HEADER] + ["\t".join(row) + "\n" for row in rows]


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("build")
    p.add_argument("--jobs", type=int, default=2)
    p.add_argument("--write", action="store_true")
    args = p.parse_args()
    build = os.path.abspath(args.build)
    out = os.path.join(build, "planner-bugs")
    harness, lines = build_harness(build, out, args.jobs)
    monitor, tests = rw.build_monitor(build, os.path.join(out, "monitor"), args.jobs, select=(SELECT_H, SELECT_C))
    by_rule = {}
    for rule, number, _ in tests:
        by_rule.setdefault(rule, []).append(number)

    numbers = [0] + [e.number for e in BUGS]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = dict(zip(numbers, pool.map(lambda n: harness_run(harness, n, out), numbers)))
    control = results[0]

    # The monitor's runs: every blob of the control and every changed blob that loaded, as they are; every
    # changed blob that a rule rejected, with that rule switched off.
    runs = [(0, name, ()) for name, o in control.items() if o.blob]
    for e in BUGS:
        for name, o in results[e.number].items():
            if o.blob and changed(control[name], o):
                rule = rule_of(o.core)
                if loaded(o.core):
                    runs.append((e.number, name, ()))
                elif rule:
                    runs.append((e.number, name, tuple(by_rule.get(rule, ()))))
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        said = dict(zip(runs, pool.map(lambda r: check(monitor, results[r[0]][r[1]].blob, r[2]), runs)))

    failed = 0
    for name, o in control.items():
        clean = said.get((0, name, ()))
        if (o.planner, o.core, clean) != ("plan", "right", "ran clean"):
            print("FAIL the control: %s: %s; %s; under the monitor: %s" % (name, o.planner, o.core, clean))
            failed += 1
    rows = []
    for e in BUGS:
        mine = [(name, o) for name, o in results[e.number].items() if changed(control[name], o)]
        if not mine:
            print("FAIL bug %d: it changes no request, so nothing tests it" % e.number)
            failed += 1
        for name, o in mine:
            rule = rule_of(o.core)
            as_is = said.get((e.number, name, ())) if loaded(o.core) else None
            off = said.get((e.number, name, tuple(by_rule.get(rule, ())))) if rule and o.blob else None
            if as_is is not None and as_is not in CLEAN:
                print("FAIL bug %d, %s: the core loaded the blob, and the monitor says: %s" % (e.number, name, as_is))
                failed += 1
            rows.append((str(e.number), e.file, e.what, name, o.planner, o.core, as_is or "-", off or "-",
                         rw.breaks(off) if off else "-"))
        found = [(name, o) for name, o in mine if evidence(o.core)]
        kinds = collections.Counter(rule_of(o.core) or "wrong answer" for _, o in found)
        caught = sum(o.planner != "plan" for _, o in found)
        print("# bug %d (%s:%d, %s): %d requests changed; %s; the planner's checks refuse %d of those" % (
            e.number, e.file, lines[e], e.what, len(mine),
            ", ".join("%s %d" % kv for kv in sorted(kinds.items())) or "nothing reaches the core", caught))
        for name, o in found:
            if o.detail != "-":
                print("#     %s: %s" % (name, o.detail))
        if not found and e.number not in EXTRA:
            print("FAIL bug %d: no blob that a rule rejects or that runs to a wrong answer" % e.number)
            failed += 1
    for e in CHECKS:
        print("# the planner's check at %s:%d: %s" % (e.file, lines[e], e.what))

    rows = table(rows)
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

    live = [e.number for e in BUGS if any(evidence(o.core) for name, o in results[e.number].items()
                                          if changed(control[name], o))]
    hidden = [n for n in live if all(o.planner != "plan" for name, o in results[n].items()
                                     if changed(control[name], o) and evidence(o.core))]
    print("%s planner bugs: %d bugs on %d requests; %d reach the core (%s), and the planner's own checks hide %d "
          "of them (%s)" % ("ok" if failed == 0 else "FAIL", len(BUGS), len(control), len(live),
                            " ".join(map(str, live)), len(hidden), " ".join(map(str, hidden))))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
