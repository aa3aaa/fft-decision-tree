#!/usr/bin/env python3
"""tools/plot.py on made-up sets, whose reports come from the real fcp_gate and fcp_outcomes.

    python3 -I tests/plot_test.py FCP_GATE FCP_OUTCOMES [--keep DIR] [--lengths K] [--audit K]

No time here was measured. The lengths are ones that results/prereg/lengths.tsv does not list, in
classes that they need not belong to. --keep leaves the sets and the figures in DIR, to look at.
"""

import importlib.util
import math
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
spec = importlib.util.spec_from_file_location("plot", os.path.join(ROOT, "tools", "plot.py"))
plot = importlib.util.module_from_spec(spec)
spec.loader.exec_module(plot)

FIXTURES = os.path.join(ROOT, "results", "fixture")
PLANNERS = [p for p in plot.NAMES if p not in ("vdsp", "b4_own")]
# How much slower than the best plan each planner's plan is, per class, before the noise.
SLOWER = {"b0": 0.9, "b1": 0.45, "b1prime": 0.3, "b1fit_1": 0.22, "b1fit_2": 0.23, "b1fit_3": 0.21,
          "b2_1": 0.05, "b2_2": 0.055, "b2_3": 0.045, "b2minus": 0.09, "b3m": 0.02, "b4": 0.0}
PLANNING = {"b0": 5e3, "b1": 9e3, "b1prime": 1.2e4, "b1fit_1": 7e4, "b1fit_2": 7e4, "b1fit_3": 7e4,
            "b2_1": 8e4, "b2_2": 8e4, "b2_3": 8e4, "b2minus": 7.5e4, "b3m": 2e12, "b4": 5e12,
            "b4_own": 3e12, "vdsp": 9e2}
problems = []


def expect(ok, what):
    if not ok:
        problems.append(what)


def write(path, text):
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)


def made_up_lengths(count, rng):
    """(n, class), n unlisted, spread over [8, 2^20] on a log scale."""
    with open(os.path.join(ROOT, "results", "prereg", "lengths.tsv"), encoding="utf-8") as fh:
        listed = {int(w) for line in fh for w in re.findall(r"[0-9]+", line.split("\t")[0])}
    small = next(n for n in range(16, 65) if n not in listed)  # one that --above-64 drops
    out = {small: "smooth"}
    while len(out) < count:
        n = int(math.exp(rng.uniform(math.log(16), math.log(1 << 20))))
        if n not in listed:
            out.setdefault(n, plot.CLASSES[len(out) % 6])
    return sorted(out.items())


def a_set(d, letter, lengths, audit, rng, ended_early=False):
    """plans.tsv, times.tsv and planning.tsv, as fcp_read writes them."""
    os.makedirs(d)
    plans = ["n\tclass\trole\tkey\torder\tpredicted"]
    times = ["n\tsession\tkey\t" + "\t".join("t%02d" % r for r in range(1, plot.ROUNDS + 1))]
    planning = ["n\tclass\trole\tsha256\tmeasured_ns\tspins\tless_spins_ns\twait_ms\tless_waits_ns"
                "\tnote"]
    for n, cls in lengths:
        best = math.log(0.4 * n * math.log2(n))
        hard = 0.4 + 0.35 * plot.CLASSES.index(cls)
        cost, keys = {}, {}
        for p in PLANNERS:
            share = p == "b2minus" and rng.random() < 0.5
            keys[p] = keys["b2_1"] if share else p
            if not share:
                cost[p] = best + abs(rng.gauss(1, 0.5)) * SLOWER[p] * hard
        for k in range(audit):
            keys["audit_%02d" % k] = "a%02d" % k
            cost["a%02d" % k] = best + rng.expovariate(2.5) * hard + 0.02
        for i, (role, key) in enumerate(sorted(keys.items())):
            if ended_early and role in ("b3m", "b4"):
                plans.append("%d\t%s\t%s\tNA\tNA\tNA" % (n, cls, role))
                continue
            guess = math.exp(cost[key] + rng.gauss(0.03, 0.12)) \
                if role == "b2_1" or role.startswith("audit") else None
            plans.append("%d\t%s\t%s\t%s\t%d\t%s" % (
                n, cls, role, key, sorted(set(keys.values())).index(key),
                "NA" if guess is None else "%.17g" % guess))
        cost["twin"] = cost["b2_1"]
        if cls in ("pow2", "smooth"):
            cost["vdsp"] = best - 0.6 + rng.gauss(0, 0.2)
        for s in (1, 2, 3):
            for key, c in cost.items():
                if ended_early and key in ("b3m", "b4"):
                    continue
                cell = ["%.6f" % math.exp(c + rng.gauss(0, 0.004))
                        for _ in range(plot.ROUNDS)]
                if n == lengths[3][0] and s == 2 and key == "twin":
                    cell = ["NA"] * plot.ROUNDS
                times.append("%d\t%s%d\t%s\t%s" % (n, letter, s, key, "\t".join(cell)))
        for role, ns in PLANNING.items():
            if role == "vdsp" and "vdsp" not in cost:
                continue
            ns *= (n / 4096) ** 0.8 if ns < 1e9 else (n / 4096) ** 0.4
            key = "-" if role == "vdsp" else keys["b4" if role == "b4_own" else role]
            slow = role in ("b3m", "b4", "b4_own")
            planning.append("%d\t%s\t%s\t%s\t%.3f\t%d\t%.3f\t%d\t%.3f\t-" % (
                n, cls, role, key, ns, 7 * slow, ns * (0.8 if slow else 1), 1000 * slow,
                ns * (0.9 if slow else 1)))
    write(os.path.join(d, "plans.tsv"), "\n".join(plans) + "\n")
    write(os.path.join(d, "times.tsv"), "\n".join(times) + "\n")
    if not ended_early:
        write(os.path.join(d, "planning.tsv"), "\n".join(planning) + "\n")


def gate_table(path, lengths, rng):
    """A gate times table of T sessions, N <= 64 among its lengths."""
    rows = ["n\tclass\tsession\tb1fit_1\tb1fit_2\tb1fit_3\tb2_1\tb2_2\tb2_3\ttwin"]
    for n, cls in lengths:
        for s in (1, 2, 3):
            t = [100 * n * math.exp(x + rng.gauss(0, 0.01))
                 for x in (0.03, 0.02, 0.012, 0, 0, 0, 0)]
            rows.append("%d\t%s\tT%d\t%s" % (n, cls, s, "\t".join("%.6f" % v for v in t)))
    write(path, "\n".join(rows) + "\n")


def report(path, *command):
    r = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
    if r.returncode != 0:
        raise SystemExit("plot_test: %s: %s" % (command, r.stderr.decode()))
    write(path, r.stdout.decode())


def run(out, *dirs):
    r = subprocess.run([sys.executable, "-I", "-B", os.path.join(ROOT, "tools", "plot.py"), "--out",
                        out] + list(dirs), stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       check=False)
    return r.returncode, r.stdout.decode()


def refused(tmp, what, says, *dirs):
    out = os.path.join(tmp, "refused")
    code, said = run(out, *dirs)
    expect(code == 1 and says in said and not os.path.exists(out),
           "%s: exit %d, %s" % (what, code, said.strip()))


def copy_of(d, tmp, change=None, remove=()):
    """d again, with (file, old, new) changed in it once and some files gone."""
    to = tempfile.mkdtemp(dir=tmp)
    shutil.copytree(d, to, dirs_exist_ok=True)
    for name in remove:
        os.remove(os.path.join(to, name))
    if change:
        name, old, new = change
        text = plot.read(os.path.join(to, name))
        expect(old in text, "%s has no %r to change" % (name, old))
        write(os.path.join(to, name), text.replace(old, new, 1))
    return to


def check_svg(path):
    """Well formed, every colour filled in, and every mark and label inside the picture."""
    text = plot.read(path)
    root = ET.fromstring(text)
    wide, tall = (float(v) for v in root.get("viewBox").split()[2:])
    expect('"@' not in text and "nan" not in text and "inf" not in text, path + ": a value left")
    ns = "{http://www.w3.org/2000/svg}"
    for e in root:
        at = [(float(e.get(a)), float(e.get(b))) for a, b in
              (("x", "y"), ("cx", "cy"), ("x1", "y1"), ("x2", "y2")) if e.get(a) is not None]
        for x, y in at:
            expect(0 <= x <= wide and 0 <= y <= tall, "%s: a mark at %g, %g" % (path, x, y))
        if e.tag == ns + "text":
            w = plot.text_width(e.text, float(e.get("font-size")))
            x = at[0][0] - {"start": 0, "middle": w / 2, "end": w}[e.get("text-anchor")]
            expect(x >= 0 and x + w <= wide + 1, "%s: a label past the edge: %s" % (path, e.text))
    return root


def tips(root, start):
    """(cx, cy, tip) of the round marks whose tip starts so, in the order drawn."""
    ns = "{http://www.w3.org/2000/svg}"
    return [(float(e.get("cx")), float(e.get("cy")), e.find(ns + "title").text)
            for e in root.iter(ns + "circle")
            if e.find(ns + "title") is not None and e.find(ns + "title").text.startswith(start)]


def on_a_line(what, values, pixels, up=False):
    """The pixels are one straight-line function of the values, rising, or falling if up."""
    lo, hi = values.index(min(values)), values.index(max(values))
    slope = (pixels[hi] - pixels[lo]) / (values[hi] - values[lo])
    off = max(abs(pixels[lo] + slope * (v - values[lo]) - p) for v, p in zip(values, pixels))
    expect(off < 0.2 and (slope < 0) == up, "%s: a mark is %.2f px off" % (what, off))


def marks(root):
    """How many filled and hollow round marks have a tip: the legend's have none."""
    ns = "{http://www.w3.org/2000/svg}"
    tipped = [e for e in root.iter(ns + "circle") if e.find(ns + "title") is not None]
    return (sum(1 for e in tipped if e.get("r") == "4.5"),
            sum(1 for e in tipped if e.get("r") == "3.5"))


def main(argv):
    options = {"--keep": None, "--lengths": "36", "--audit": "6"}
    while len(argv) > 2 and argv[-2] in options:
        options[argv[-2]] = argv[-1]
        argv = argv[:-2]
    gate, outcomes = argv
    rng = random.Random(1)
    lengths = made_up_lengths(int(options["--lengths"]), rng)
    with tempfile.TemporaryDirectory() as tmp:
        s, e, t, early = (os.path.join(tmp, k) for k in ("S", "E", "T", "early"))
        few = [] if options["--keep"] else ["--replicates", "400"]
        audit = int(options["--audit"])

        def outcomes_of(d, name="outcomes.txt", times="times.tsv", more=()):
            planned = os.path.join(d, "planning.tsv")
            report(os.path.join(d, name), outcomes, "--plans", os.path.join(d, "plans.tsv"),
                   "--times", os.path.join(d, times), *few, *more,
                   *(["--planning", planned] if os.path.exists(planned) else []))

        # S: the planted fixture, the same as written. E: a written table that lacks one length.
        os.makedirs(s)
        planted = os.path.join(FIXTURES, "gate-planted.tsv")
        for name in ("gate.txt", "gate-written.txt"):
            report(os.path.join(s, name), gate, "--times", planted)
        a_set(e, "E", lengths, audit, rng)
        lost = "%d\tE1\t" % lengths[5][0]
        write(os.path.join(e, "times-written.tsv"), "".join(
            line for line in open(os.path.join(e, "times.tsv"), encoding="utf-8")
            if not line.startswith(lost)))
        outcomes_of(e)
        outcomes_of(e, "outcomes-written.txt", "times-written.tsv")
        head = "session\tattempt\tlengths\tlengths_missing\tlogical_batches\tstill_flagged\t" \
            "batches_not_run\twritten_lengths_missing\twritten_still_flagged\t" \
            "written_batches_not_run\tas_written\n"
        write(os.path.join(e, "sessions.tsv"), head + "".join(
            "E%d\t%d\t36\t0\t9000\t12\t0\t1\t12\t0\tcomputed\n" % (k, k + 3) for k in (1, 2, 3)))
        # T: both reports, the confirmation of G, a variant, and no outcome as written.
        a_set(t, "T", lengths, audit, rng)
        confirm = ["--test-a-plans", os.path.join(e, "plans.tsv"), "--test-a-times",
                   os.path.join(e, "times.tsv")]
        outcomes_of(t, more=confirm)
        outcomes_of(t, "outcomes-n8.txt", more=["--without", "n8"])
        gate_table(os.path.join(t, "gate-times.tsv"), lengths, rng)
        report(os.path.join(t, "gate.txt"), gate, "--times", os.path.join(t, "gate-times.tsv"))
        report(os.path.join(t, "gate-above-64.txt"), gate, "--above-64", "--times",
               os.path.join(t, "gate-times.tsv"))
        # No length here is 8, so --without n8 takes none out: the report must still say it was
        # asked to.
        expect(all(n != 8 for n, _ in lengths), "the set has N = 8")
        report(os.path.join(t, "gate-n8.txt"), gate, "--without", "n8", "--times",
               os.path.join(t, "gate-times.tsv"))
        why = "not computed: T2 lost 20 of 80 lengths"
        write(os.path.join(t, "sessions.tsv"), head + "".join(
            "T%d\t%d\t36\t0\t9000\t12\t0\t0\t12\t0\t%s\n" %
            (k, k + 9, why if k == 2 else "computed") for k in (1, 2, 3)))
        # T1's first attempt was void, and has statistics of its own beside the set's.
        columns = "slot\tattempt\toutcome\tlengths\tcompleted\tmissing\tlogical_batches\t" \
            "still_flagged\tbatches_not_run\tstatistics\twhy\n"
        write(os.path.join(t, "attempts.tsv"), columns +
              "T1\t9\tvoid\t36\t20\t0\t9000\t12\t0\tT1-9 T2-11 T3-12\t(d) a restart\n"
              "T1\t10\tvalid\t36\t36\t0\t9000\t12\t0\tthe set's\t-\n")
        for kind in ("gate", "outcomes"):
            shutil.copy(os.path.join(t, kind + ".txt"), os.path.join(t, "T1-9.%s.txt" % kind))

        out = os.path.join(tmp, "out")
        code, said = run(out, t, s, e)
        expect(code == 0, "the three sets: exit %d, %s" % (code, said))
        if code != 0:
            raise SystemExit("plot_test: " + said)
        each = ["gap", "regret", "planning", "prediction"] + ["ratio-" + p for p in plot.PAIRS]
        want = {"gate-S-written", "gate-T"} | {k + v for k in each for v in
                                               ("-E", "-E-written", "-T")}
        names = set(os.listdir(out))
        expect(names == {w + theme + ".svg" for w in want for theme in plot.THEMES} |
               {"tables.md", "claims-E.md", "claims-E-written.md", "claims-T.md"},
               "the files are %s" % sorted(names))
        roots = {n: check_svg(os.path.join(out, n)) for n in names if n.endswith(".svg")}

        # What is drawn is what the report says.
        for letter, d, version in (("E", e, ""), ("E", e, "-written"), ("T", t, "")):
            o = plot.parse_outcomes(plot.read(os.path.join(d, "outcomes%s.txt" % version)))
            for p in plot.PAIRS:
                family, made = o["family"][p]
                got = marks(roots["ratio-%s-%s%s.svg" % (p, letter, version)])
                expect(got == (made, family - made), "ratio-%s-%s%s: %s marks, claims %d of %d" %
                       (p, letter, version, got, made, family))
            expect(o["family"]["b1fit_1"][1] > 0, "no claim to draw in set " + letter)
            end = "-%s%s.svg" % (letter, version)
            # In the figure's order: the three fits, the three sessions, then the groups.
            rows = [o["G"][("all", "fit %d" % f)] for f in (1, 2, 3)]
            each = [o["G_session"][("all", "fit 1", "%s%d" % (letter, k))][0] for k in (1, 2, 3)]
            rows += [o["G"][(group, "fit 1")] for group in plot.GROUP_NAMES if group != "all"]
            rows = [g["G"] for g in rows if g["lengths"] and g["reported"]]
            rows[3:3] = each
            drawn = tips(roots["gap" + end], "G = ")
            expect([d[2] for d in drawn] == ["G = " + plot.percent(v) for v in rows],
                   "gap%s: its marks are not the report's" % end)
            on_a_line("gap" + end, rows, [d[0] for d in drawn])
            planners = [o["regret"][p]["geo"] for p in (
                "b0", "b1", "b1prime", "b1fit_1", "b1fit_2", "b1fit_3", "b2minus", "b2_1", "b2_2",
                "b2_3", "b3m", "b4", "vdsp")]
            on_a_line("regret" + end, [math.log1p(v) for v in planners],
                      [d[0] for d in tips(roots["regret" + end], "mean ")])
            data = plot.lengths_of(os.path.join(d, "plans.tsv"),
                                   os.path.join(d, "times%s.tsv" % version), letter)
            ratio = plot.ratios(data, "b1fit_1")
            by_class = {}
            for cx, cy, tip in tips(roots["ratio-b1fit_1" + end], "N = "):
                n = int(tip[4:].split(":")[0])
                by_class.setdefault(data[n]["class"], []).append((n, cx, cy))
            expect(sum(map(len, by_class.values())) == len(ratio), "ratio%s: a length lost" % end)
            for c, at in by_class.items():
                on_a_line("ratio%s, %s, N" % (end, c), [math.log(n) for n, _, _ in at],
                          [cx for _, cx, _ in at])
                on_a_line("ratio%s, %s" % (end, c), [ratio[n] for n, _, _ in at],
                          [cy for _, _, cy in at], up=True)
            text = plot.read(os.path.join(out, "tables.md"))
            expect(plot.gap_text(o) in text, "tables.md lacks %s" % plot.gap_text(o))
            claims = plot.read(os.path.join(out, "claims-%s%s.md" % (letter, version)))
            rows = sum(1 for line in claims.splitlines() if re.match(r"\| [0-9]", line))
            expect(rows == sum(len(c) for c in o["claims"].values()), "claims-%s: %d rows" %
                   (letter, rows))
        for words in ("| The gate | pass: 9 of 9 conditions, 147 lengths | the same |",
                      "| not computed: T2: T2 lost 20 of 80 lengths | fail: ",
                      "| T1-9 | T1-9 T2-11 T3-12 | 7 of 9 above 0 (", "(d) a restart |",
                      "Does test-B confirm G?", "N > 64", "| less the waits | B3m |",
                      "missing in E2"):
            expect(words in text, "tables.md lacks %r" % words)

        g = plot.parse_gate(plot.read(os.path.join(t, "gate.txt")))
        drawn = tips(roots["gate-T.svg"], "Δ = ")
        on_a_line("gate-T.svg", [r["delta"] for r in g["rows"]], [d[0] for d in drawn])
        expect([d[2] for d in drawn] == ["Δ = " + plot.signed(r["delta"]) for r in g["rows"]],
               "gate-T.svg: its marks are not the report's")

        # E0 ended early: no G, regret or planning time, and the rest as before.
        a_set(early, "E", lengths, audit, rng, ended_early=True)
        outcomes_of(early)
        code, said = run(os.path.join(tmp, "out-early"), early)
        expect(code == 0 and "no G or regret figure: not computed: E0 ended early" in said and
               "no planning figure: not computed" in said, "E0 ended early: %d, %s" % (code, said))
        names = os.listdir(os.path.join(tmp, "out-early"))
        expect(sorted(n for n in names if not n.endswith("-dark.svg")) ==
               ["claims-E.md", "prediction-E.svg", "ratio-b1fit_1-E.svg", "ratio-b2minus-E.svg",
                "ratio-vdsp-E.svg", "tables.md"], "E0 ended early: the files are %s" % names)

        # A slot that ended without a session: the gate does not pass, and nothing is drawn.
        none = os.path.join(tmp, "none")
        os.makedirs(none)
        write(os.path.join(none, "attempts.tsv"), columns + "".join(
            "S1\t%d\tvoid\t158\t0\tNA\tNA\tNA\tNA\tnone: it completed no length\t(d)\n" % k
            for k in (1, 2, 3)))
        code, said = run(os.path.join(tmp, "out-none"), none)
        expect(code == 0 and os.listdir(os.path.join(tmp, "out-none")) == ["tables.md"] and
               "| The gate | does not pass: a slot ended without a session |" in
               plot.read(os.path.join(tmp, "out-none", "tables.md")), "no session: " + said)

        # Refusals. The report and the tables must be of one another.
        n = lengths[0][0]
        row = next(line for line in plot.read(os.path.join(e, "times.tsv")).splitlines()
                   if line.startswith("%d\tE1\tb1fit_1\t" % n))
        slower = "\t".join(row.split("\t")[:3] + ["%.6f" % (2 * float(v))
                                                  for v in row.split("\t")[3:]])
        refused(tmp, "a time changed", "G's numerator", copy_of(e, tmp, ("times.tsv", row, slower)))
        refused(tmp, "a cell gone", "family", copy_of(e, tmp, ("times.tsv", row + "\n", "")))
        guess = next(line for line in plot.read(os.path.join(e, "plans.tsv")).splitlines()
                     if "\tb2_1\t" in line)
        refused(tmp, "a prediction gone", "prediction error", copy_of(
            e, tmp, ("plans.tsv", guess, "\t".join(guess.split("\t")[:5] + ["NA"]))))
        text = plot.read(os.path.join(e, "outcomes.txt"))
        claim = next(line for line in text.splitlines() if line.startswith("claim\t"))
        expect(not claim.split("\t")[3].startswith("withheld"), "the first claim is withheld")
        refused(tmp, "a claim gone", "claims", copy_of(e, tmp, ("outcomes.txt", claim + "\n", "")))
        refused(tmp, "a line unknown", "a line that no", copy_of(
            e, tmp, ("outcomes.txt", "tau_b\t", "tau_c\t")))
        refused(tmp, "a verdict changed", "verdict", copy_of(
            s, tmp, ("gate.txt", "gate pass", "gate fail")))
        refused(tmp, "a variant under another name", "holds the report of", copy_of(
            t, tmp, ("outcomes-n8.txt", "# without n8", "# without root18")))
        refused(tmp, "a gate's variant under another name", "holds the report of", copy_of(
            t, tmp, ("gate-n8.txt", "# without n8", "# above 64")))
        refused(tmp, "a gate's variant that does not say so", "holds the report of", copy_of(
            t, tmp, ("gate-above-64.txt", "# above 64\n", "")))
        refused(tmp, "a gate's report with two choices", "two choices", copy_of(
            t, tmp, ("gate-n8.txt", "# without n8", "# without n8\n# above 64")))
        refused(tmp, "no report as written", "sessions.tsv", copy_of(
            e, tmp, remove=["outcomes-written.txt"]))
        refused(tmp, "a set without its gate", "needs", copy_of(t, tmp, remove=[
            "gate.txt", "gate-above-64.txt", "gate-n8.txt"]))
        refused(tmp, "a void attempt without its report", "T1-9.gate.txt", copy_of(
            t, tmp, remove=["T1-9.gate.txt"]))
        refused(tmp, "a report cut short", "not whole", copy_of(
            t, tmp, ("gate.txt", "gate fail\n", "")))
        both = copy_of(e, tmp)
        shutil.copy(os.path.join(t, "gate.txt"), both)
        refused(tmp, "two sets in one directory", "reports of one set", both)
        refused(tmp, "one set twice", "two directories", s, copy_of(s, tmp))
        code, said = run(out, s)
        expect(code == 2 and "exists" in said, "OUT there already: %d, %s" % (code, said))
        code, said = run("--help")
        expect(code == 2, "no directory: %d, %s" % (code, said))

        if options["--keep"]:
            shutil.copytree(tmp, options["--keep"], dirs_exist_ok=True)
    for p in problems:
        print("plot_test: " + p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
