#!/usr/bin/env python3
"""eval/recheck.py against the real fcp_gate and fcp_outcomes, on sets with planted properties.

    python3 -I tests/eval_recheck_test.py FCP_GATE FCP_OUTCOMES [--sets K] [--seed S]

Every report of the two programs must agree with the second version, and a report with one number
changed must be refused. --sets K adds K random sets to the fixed ones. No time here was measured
but the null control's, which is of train lengths. The other sets are made up, classes and times,
even where an N is one of the study's lengths.
"""

import argparse
import contextlib
import importlib.util
import io
import math
import os
import random
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def load(name, *path):
    spec = importlib.util.spec_from_file_location(name, os.path.join(ROOT, *path))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


recheck = load("recheck", "eval", "recheck.py")
plot_test = load("plot_test", "tests", "plot_test.py")
ROLES = recheck.PLANNERS + ["audit_%02d" % k for k in range(8)]
problems = []


def expect(ok, what):
    if not ok:
        problems.append(what)


# ---- Made-up sets

def a_length(rng, n, cls, **how):
    """{key: ln cost} and {role: key} at one made-up N. Few plans for many roles, so roles share."""
    plans = ["p%d" % k for k in range(how.get("plans", 9))]
    cost = {key: rng.uniform(0, how.get("spread", 0.4)) for key in plans}
    keys = {role: "-" if rng.random() < how.get("no_plan", 0.03) else rng.choice(plans)
            for role in ROLES}
    for role, gap in how.get("fixed", {}).items():  # a plan of its own, at a set distance
        keys[role], cost[role] = role, gap
    for role, other in how.get("shared", {}).items():
        keys[role] = keys[other]
    return cost, keys


def a_set(rng, letter, lengths, **how):
    """(plans, times, planning) as tables. HOW plants the properties:
    grid: times are whole multiples of 1/grid, so that a small one gives ties;
    lost: the chance that a cell is missing; lost_cells, no_times, no_e0: those that surely are;
    twin: the twin's ln T less B2_1's, for each session; noise; early: E0 ended early."""
    grid, noise, lost = how.get("grid", 4), how.get("noise", 0.02), how.get("lost", 0.02)
    plans, times, planning = [], [], []
    for n, cls in lengths:
        cost, keys = a_length(rng, n, cls, **how)
        order = list(cost)
        rng.shuffle(order)
        for role, key in keys.items():
            gone = how.get("early") and role in ("b3m", "b4")
            if gone or key == "-":
                plans.append([n, cls, role, "NA" if gone else "-", "NA", "NA"])
                continue
            guess = "NA"
            if role == "b2_1" or role.startswith("audit"):  # one prediction a key, some tied
                guess = "%.17g" % (40 * math.exp(round(cost[key] * 1.2, 1)))
            plans.append([n, cls, role, key, order.index(key), guess])
        used = {key for role, key in keys.items()
                if key != "-" and not (how.get("early") and role in ("b3m", "b4"))}
        cells = {key: cost[key] for key in sorted(used)}
        if keys["b2_1"] != "-":
            cells["twin"] = cost[keys["b2_1"]]
        if n % 3:
            cells["vdsp"] = rng.uniform(-0.3, 0.3)
        for s in range(3) if n not in how.get("no_times", ()) else ():
            for key, c in cells.items():
                if key == "twin":
                    c += how.get("twin", (0, 0, 0))[s]
                cell = [max(1, round(40 * grid * math.exp(c + rng.gauss(0, noise)))) / grid
                        for _ in range(recheck.ROUNDS)]
                if rng.random() < lost or (n, s, key) in how.get("lost_cells", ()):
                    cell = ["NA"] * recheck.ROUNDS
                times.append([n, "%s%d" % (letter, s + 1), key] + cell)
        for role in recheck.PLANNERS + ["b4_own", "vdsp"]:
            key = "-" if role == "vdsp" else keys["b4" if role == "b4_own" else role]
            if n in how.get("no_e0", ()) or role == "vdsp" and "vdsp" not in cells:
                continue
            ns = rng.choice([500, 1000, 1000, 2500]) * (1 << 20 if role in ("b3m", "b4") else 1)
            row = [ns, 0, ns, 0, ns] if role != "b4" else [ns, 7, ns - 7e2, 1, ns - 3e2]
            planning.append([n, cls, role, key] + (["NA"] * 5 if rng.random() < 0.05 else row)
                            + ["-"])

    def table(header, rows):
        return "\n".join("\t".join(map(str, row)) for row in [header] + rows) + "\n"

    rounds = ["t%02d" % r for r in range(1, recheck.ROUNDS + 1)]
    return (table(["n", "class", "role", "key", "order", "predicted"], plans),
            table(["n", "session", "key"] + rounds, times),
            table(["n", "class", "role", "sha256", "measured_ns", "spins", "less_spins_ns",
                   "wait_ms", "less_waits_ns", "note"], planning))


def a_gate_table(rng, letter, lengths, effect, noise, lost):
    rows = [["n", "class", "session"] + recheck.GATE]
    for n, cls in lengths:
        for s in range(3):
            if rng.random() < lost / 2:
                continue  # a session without a row
            t = [50 * math.exp(e + rng.gauss(0, noise)) for e in [effect] * 3 + [0] * 4]
            rows.append([n, cls, "%s%d" % (letter, s + 1)]
                        + ["NA" if rng.random() < lost / 9 else "%.3f" % v for v in t])
    return "\n".join("\t".join(map(str, row)) for row in rows) + "\n"


def some_lengths(rng, count, small=8):
    """(n, class) over every class and size band, in no order."""
    out = {}
    while len(out) < count:
        n = int(math.exp(rng.uniform(math.log(small), math.log(1 << 20))))
        out.setdefault(n, recheck.CLASSES[len(out) % 6])
    return list(out.items())


# ---- The comparison

class Bench:
    """Runs the two programs and the second version on the same files."""

    def __init__(self, gate, outcomes, tmp):
        self.programs = {"gate": gate, "outcomes": outcomes}
        self.tmp, self.count, self.reports = tmp, 0, 0

    def file(self, text):
        self.count += 1
        path = os.path.join(self.tmp, "%d.tsv" % self.count)
        plot_test.write(path, text)
        return path

    def report(self, what, args):
        r = subprocess.run([self.programs[what]] + args, stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, check=False)
        return r.returncode, r.stdout.decode(), r.stderr.decode()

    def second(self, what, args, report):
        """recheck.py's exit status and what it printed."""
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            status = recheck.main(["recheck.py", what] + args + ["--check", self.file(report)])
        return status, out.getvalue()

    def agree(self, name, what, args):
        """The report, which the two versions must agree on."""
        code, report, said = self.report(what, args)
        expect(code == 0, "%s: %s: exit %d: %s" % (name, what, code, said))
        status, said = self.second(what, args, report)
        expect(status == 0, "%s: %s" % (name, said))
        self.reports += 1
        return report

    def set_of(self, tables, planning=True):
        plans, times, planned = map(self.file, tables)
        return ["--plans", plans, "--times", times] + (["--planning", planned] if planning else [])


def has(report, what, name):
    """The report shows the planted property: a set that does not would prove nothing."""
    expect(re.search(what, report, re.M) is not None, "%s: no line matches %r" % (name, what))


def fixed_sets(bench):
    rng = random.Random(20261229)
    lengths = some_lengths(rng, 26)
    quick = ["--replicates", "400"]
    gap = {"b1fit_1": 0.25, "b1fit_2": 0.22, "b1fit_3": 0.2, "b2_1": 0.12, "b2_2": 0.1,
           "b2_3": 0.11}
    good = {"fixed": gap, "no_plan": 0, "lost": 0, "spread": 0.5}

    def outcomes(name, letter, more=(), planning=True, of=lengths, **how):
        tables = bench.set_of(a_set(rng, letter, of, **how), planning)
        return tables, bench.agree(name, "outcomes", tables + quick + list(more))

    e, report = outcomes("a gap", "E", **good)
    has(report, r"^G\tall\tfit 1\t26\t.*\treported$", "a gap")
    test_a = ["--test-a-plans", e[1], "--test-a-times", e[3]]
    full = bench.agree("10 000 replicates", "outcomes", e)
    expect(full != report, "10 000 replicates: as with 400")

    _, r = outcomes("ties", "E", grid=0.1, noise=0.05, **good)
    has(r, r"^tau_b\t.*", "ties")
    of = [n for n, _ in lengths]
    _, r = outcomes("lost cells", "E", lost_cells={(of[0], 1, "twin"), (of[1], 2, "b2_1"),
                                                   (of[2], 0, "b1fit_2")},
                    no_times={of[3]}, no_e0={of[4]}, **good)
    has(r, r"^left_out\t%d\t\w+\tmissing in E2\t0" % of[0], "a missing cell")
    has(r, r"^left_out\t%d\t\w+\tmissing in E1\tNA\tNA\tNA$" % of[3], "a missing length")
    has(r, r"^break_even\tmeasured\tb2_1 over b1\tall\t\d+\t\d+\t\d+\t\d+\t[1-9]", "no E0 part")
    _, r = outcomes("no gap set", "E", lost_cells={(n, 1, "twin") for n in of}, **good)
    has(r, r"^G\tall\tfit 1\t0\tno lengths$", "no gap set")
    has(r, r"^tau_b\t0 lengths\t0 skipped\tmedian NA", "no gap set")
    early, r = outcomes("E0 ended early", "E", planning=False, early=True, **good)
    has(r, r"^G\tall\tfit 1\tnot computed: E0 ended early$", "E0 ended early")
    _, r = outcomes("one plan for all", "E", shared={"b1fit_1": "b2_1", "b2minus": "b2_1",
                                                     "b3m": "b2_1", "b4": "audit_00"}, **good)
    has(r, r"^claims\tb3m vs b2_1\tfamily 26\tmade 0$", "one plan for all")
    best = dict(good, fixed=dict(gap, b1fit_1=-0.2, b2_1=-0.1))
    _, r = outcomes("no gap to close", "E", **best)
    has(r, r"^G\tall\tfit 1\t.*\tno gap to close$", "no gap to close")
    equal = dict(good, fixed=dict.fromkeys(gap, -0.2), noise=0.05)  # every gap is noise
    _, r = outcomes("denominators of both signs", "E", **equal)
    has(r, r"^G.*\t-inf(\t|$)", "a denominator <= 0 and a numerator <= 0")
    has(r, r"^G.*\tinf(\t|$)", "a denominator <= 0 and a numerator > 0")
    has(r, r"^G\t.*\t-0\.\d+\t-?inf\t", "a denominator < 0")
    _, r = outcomes("a twin that is slower", "E", twin=(0.1, 0.1, 0.1), **good)
    has(r, r"^claim\tb1fit_1 vs b2_1\t\d+\twithheld", "a twin that is slower")
    outcomes("some of everything", "E", no_plan=0.1, lost=0.05, grid=1)
    edges = [(n, "pow2") for n in (8, 64, 256, 4096, 65536, 1 << 20)]  # of the bands and N > 64
    edges += [(n, "smooth") for n in (63, 65, 255, 4095, 65535)]
    edges += [(p, "prime_smooth") for p in (61, 67)] + [(p, "prime_rough") for p in (59, 71)]
    edges += [(2 * p, "large_pf") for p in (59, 61, 67)]  # largest prime factor 64 or less, or more
    _, r = outcomes("the edges of the groups", "E", of=edges, **good)
    has(r, r"^calibration\t1\t6\t", "the band from 256 to 4095")
    has(r, r"^G\tlarge_pf lpf<=64\tfit 1\t2\t", "the largest prime factors 59 and 61")

    _, r = outcomes("test-B, confirmed", "T", test_a, **good)
    has(r, r"^confirm_G\t-0\.\d+\t0\.\d+\tconfirmed$", "test-B, confirmed")
    other = dict(good, fixed=dict(gap, b2_1=0.02))
    b, r = outcomes("test-B, another G", "T", test_a, **other)
    has(r, r"^confirm_G\t.*\tnot confirmed$", "test-B, another G")
    outcomes("test-B, no gap", "T", test_a, **best)
    a = bench.set_of(a_set(rng, "E", lengths, **best), False)
    best_a = ["--test-a-plans", a[1], "--test-a-times", a[3]]
    r = bench.agree("no verdict", "outcomes", b + quick + best_a)
    has(r, r"^confirm_G\t.*\tno verdict$", "no verdict")
    _, r = outcomes("infinities of one sign", "T", best_a, **best)  # every replicate is -inf
    has(r, r"^confirm_G\t0\t0\tno verdict$", "infinities of one sign")
    _, r = outcomes("test-B's own guard", "T", test_a, **equal)  # the interval has 0 in it
    has(r, r"^confirm_G\t-inf\tinf\tnot confirmed$", "test-B's own guard")
    r = bench.agree("test-A's E0 ended early", "outcomes", b + quick + [
        "--test-a-plans", early[1], "--test-a-times", early[3]])
    has(r, r"^confirm_G\tnot computed: E0 ended early$", "test-A's E0 ended early")
    with_eight = [(8, "pow2"), (28, "smooth"), (1152, "smooth")] + lengths[:14]
    for which, left in (("n8", 16), ("root18", 15)):
        _, r = outcomes("--without " + which, "T", ["--without", which] + test_a, of=with_eight,
                        **good)
        has(r, r"^# without %s\nset\t.*\t%d lengths$" % (which, left), "--without " + which)
    return report


NO_INTERVAL = "confirm_G\t0\t0\t"  # what fcp_outcomes prints for an N_G that is empty


def random_sets(bench, count, seed):
    """Sets with every property at random, small ones above all: that is where the edges are."""
    for k in range(count):
        rng = random.Random("%d %d" % (seed, k))

        def some():
            how = {"plans": rng.choice([2, 5, 12]), "spread": rng.choice([0.02, 0.1, 0.5]),
                   "noise": rng.choice([0, 0.003, 0.03]), "grid": rng.choice([0.1, 1, 1000]),
                   "lost": rng.choice([0, 0, 0.02, 0.1]), "no_plan": rng.choice([0, 0.02, 0.2]),
                   "twin": [rng.choice([0, 0, 0.02]) for _ in range(3)],
                   "early": rng.random() < 0.1}
            if rng.random() < 0.7:
                how["fixed"] = {role: rng.uniform(-0.1, 0.3) for role in recheck.PLANNERS[3:9]
                                if rng.random() < 0.8}
            return how

        lengths = some_lengths(rng, rng.choice([1, 2, 5, 12, 40]))
        name, letter, how = "random set %d" % k, rng.choice("ET"), some()
        args = bench.set_of(a_set(rng, letter, lengths, **how),
                            not how["early"] and rng.random() < 0.8)
        args += ["--replicates", str(rng.choice([40, 200, 1000]))]
        if letter == "T" and rng.random() < 0.8:
            a = bench.set_of(a_set(rng, "E", some_lengths(rng, len(lengths)), **some()), False)
            args += ["--test-a-plans", a[1], "--test-a-times", a[3]]
        code, report, said = bench.report("outcomes", args)
        expect(code == 0, "%s: exit %d: %s" % (name, code, said))
        status, said = bench.second("outcomes", args, report)
        if "and this version  confirm_G\tNA\tNA" in said:  # known_gaps() pins it
            report = report.replace(NO_INTERVAL, "confirm_G\tNA\tNA\t")
            status, said = bench.second("outcomes", args, report)
        expect(status == 0, "%s: %s" % (name, said))
        bench.reports += 1


def gates(bench):
    rng = random.Random(7)
    fixtures = os.path.join(ROOT, "results", "fixture")
    control = os.path.join(ROOT, "results", "prereg", "null-control")
    lengths = some_lengths(rng, 24)
    for name in ("gate-shared.tsv", "gate-planted.tsv"):
        report = bench.agree(name, "gate", ["--times", os.path.join(fixtures, name)])
    excluded = bench.file("n\treason\n%d\taccuracy: b2_2\n%d\tno plan: b1fit_1\n"
                          % (lengths[0][0], lengths[1][0]))
    table = bench.file(a_gate_table(rng, "T", lengths + [(8, "pow2"), (28, "smooth")], 0.02, 0.03,
                                    0.05))
    for more in ([], ["--above-64"], ["--without", "n8"], ["--without", "root18", "--above-64"]):
        r = bench.agree("a gate %s" % more, "gate", ["--times", table, "--excluded", excluded]
                        + more)
        has(r, r"^dropped\taccuracy: b2_2\t1$", "a gate")
    empty = a_gate_table(rng, "S", lengths[:4], 0.1, 0.01, 0).replace("S2", "S3x")
    status, _ = bench.second("gate", ["--times", bench.file(empty)], report)
    expect(status == 2, "an unknown session: exit %d" % status)
    # Measured, at train lengths (docs/gate.md section 6), and the committed report.
    with open(os.path.join(control, "gate.txt"), encoding="utf-8") as fh:
        said = fh.read()
    status, text = bench.second("gate", ["--times", os.path.join(control, "gate-times.tsv")], said)
    expect(status == 0, "the null control: %s" % text)
    return report


def planted_faults(name, lines, report):
    """Each number of the report in turn is changed in its last printed digit, or by one."""
    expect(recheck.first_difference(lines, report) is None, "%s: the control differs" % name)
    said = [line for line in report.split("\n") if line and line[0] != "#"]
    changed = 0
    for i, line in enumerate(said):
        for found in re.finditer(r"(?<![\w.<>=-])-?\d+(\.\d+)?(e[+-]\d+)?(?![\w.])", line):
            value = found.group()
            digits = re.sub(r"e.*|[.-]", "", value).lstrip("0")
            if found.group(1) is None and "e" not in value or not digits:
                other = str(int(value) + 1) if "." not in value and "e" not in value else "0.1"
            else:  # two units of the sixth digit, which rounding cannot explain
                size = math.floor(math.log10(abs(float(value))))
                other = "%.6g" % (float(value) + 2 * 10.0**(size - 5))
            bad = line[:found.start()] + other + line[found.end():]
            expect(recheck.first_difference(lines[i:i + 1], bad) is not None,
                   "%s: %s: %s for %s is let through" % (name, line, other, value))
            changed += 1
    for bad, what in ((said[:-1], "a line cut off"), (said + said[-1:], "a line too many"),
                      ([x.replace("reported", "no gap to close") for x in said], "a verdict"),
                      ([x.replace("gate pass", "gate fail") for x in said], "a gate's verdict")):
        if bad != said:
            expect(recheck.first_difference(lines, "\n".join(bad)) is not None,
                   "%s: %s is let through" % (name, what))
    return changed


def known_gaps(bench):
    """Where the two programs print a number that does not exist, or leave a length out. No verdict
    depends on it (docs/outcomes.md section 10), and the comparison does not allow for it."""
    rng = random.Random(3)
    lengths = some_lengths(rng, 6)
    table = bench.file(a_gate_table(rng, "S", lengths, 0.1, 0.01, 0))
    args = ["--times", table, "--excluded", bench.file("n\treason\n999999\tno plan: b2_1\n")]
    code, report, _ = bench.report("gate", args)
    status, said = bench.second("gate", args, report)
    expect(code == 0 and "999999" not in report and status == 1 and "no plan: b2_1" in said,
           "an excluded length with no times: %s" % said)
    r = bench.agree("the control", "gate", ["--times", table])
    has(r, "^S1\t1\t0\\.", "the control")
    args = ["--times", bench.file(re.sub(r"\t[\d.]+\n", "\tNA\n", plot_test.plot.read(table)))]
    code, report, _ = bench.report("gate", args)
    status, said = bench.second("gate", args, report)
    expect(code == 0 and "S1\t1\t0\t0\t0\t0\t0\t0\t0\n" in report and "gate fail" in report
           and status == 1 and "S1\t1\tNA\tNA" in said, "no gate set: %s" % said)
    lost = {(n, 0, "twin") for n, _ in lengths}
    b = bench.set_of(a_set(rng, "T", lengths, lost_cells=lost), False)
    a = bench.set_of(a_set(rng, "E", lengths), False)
    args = b + ["--test-a-plans", a[1], "--test-a-times", a[3], "--replicates", "40"]
    code, report, _ = bench.report("outcomes", args)
    status, said = bench.second("outcomes", args, report)
    expect(code == 0 and NO_INTERVAL in report and status == 1 and "confirm_G\tNA\tNA" in said,
           "no gap set on test-B: %s" % said)


def mistakes(bench, report):
    """Wrong inputs and the command line's exit status."""
    rng = random.Random(4)
    lengths = some_lengths(rng, 6)
    plans, times, planning = a_set(rng, "E", lengths, no_plan=0, lost=0)
    row = plans.split("\n")[1]
    for what, bad in (("a header", (plans.replace("role", "rule", 1), times, planning)),
                      ("a role twice", (plans + row + "\n", times, planning)),
                      ("two sets", (plans, times.replace("E2", "T2"), planning)),
                      ("a time of 0", (plans, re.sub(r"\t[\d.]+\n", "\t0\n", times, count=1),
                                       planning)),
                      ("a cell in part NA", (plans, re.sub(r"\t[\d.]+\n", "\tNA\n", times,
                                                           count=1), planning)),
                      ("another plan", (plans, times, re.sub(r"\tp\d\t", "\tp99\t", planning)))):
        code = bench.report("outcomes", bench.set_of(bad))[0]
        status, said = bench.second("outcomes", bench.set_of(bad), report)
        expect(code == 2 and status == 2, "%s: exit %d and %d: %s" % (what, code, status, said))
    path = bench.file(report)
    fixture = os.path.join(ROOT, "results", "fixture", "gate-planted.tsv")
    for args, code in ((["--check", path], 1), ([], 0)):
        r = subprocess.run([sys.executable, "-I", "-B", os.path.join(ROOT, "eval", "recheck.py"),
                            "gate", "--times", fixture, "--replicates", "40"] + args,
                           stdout=subprocess.DEVNULL, check=False)
        expect(r.returncode == code, "the command line with %s: exit %d" % (args[:1],
                                                                            r.returncode))


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument("gate")
    parser.add_argument("outcomes")
    parser.add_argument("--sets", type=int, default=25)
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args(argv[1:])
    with tempfile.TemporaryDirectory() as tmp:
        bench = Bench(args.gate, args.outcomes, tmp)
        report = fixed_sets(bench)
        gates(bench)
        # The sets of tests/plot_test.py.
        rng = random.Random(1)
        of = plot_test.made_up_lengths(24, rng)
        for letter in "ET":
            d = os.path.join(tmp, letter)
            plot_test.a_set(d, letter, of, 12, rng)
            tables = [w for t in ("plans", "times", "planning")
                      for w in ("--" + t, os.path.join(d, t + ".tsv"))]
            if letter == "T":
                e = os.path.join(tmp, "E")
                tables += ["--test-a-plans", os.path.join(e, "plans.tsv"), "--test-a-times",
                           os.path.join(e, "times.tsv")]
            bench.agree("plot_test's %s" % letter, "outcomes", tables + ["--replicates", "400"])
        random_sets(bench, args.sets, args.seed)
        known_gaps(bench)
        mistakes(bench, report)

        fixture = os.path.join(ROOT, "results", "fixture", "gate-planted.tsv")
        letter, lengths, _ = recheck.read_gate(fixture)
        changed = planted_faults("the gate", recheck.gate_lines(
            letter, recheck.gate(lengths, {}, 10000)), bench.report("gate", ["--times",
                                                                             fixture])[1])
        paths = [os.path.join(tmp, "T", t + ".tsv") for t in ("plans", "times", "planning")]
        test_a = recheck.read_set(*[os.path.join(tmp, "E", t) for t in ("plans.tsv", "times.tsv")])
        lines = recheck.outcome_lines(recheck.outcomes(recheck.read_set(*paths), 400, test_a), True,
                                      False)
        changed += planted_faults("the outcomes", lines, bench.report(
            "outcomes", tables + ["--replicates", "400"])[1])
    for p in problems[:20]:
        print("eval_recheck_test: %s" % p)
    if problems:
        return 1
    print("eval_recheck_test: %d reports agree, and %d changed numbers were refused"
          % (bench.reports, changed))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
