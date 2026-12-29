#!/usr/bin/env python3
"""eval/readme.py: the README's results, on made-up sets and on made-up verdicts.

    python3 -I tests/eval_readme_test.py FCP_GATE FCP_OUTCOMES

First the whole command, on tests/plot_test.py's sets with the reports of the real fcp_gate and
fcp_outcomes: no time in them was measured. Then each sentence, on reports changed by hand, so that
every verdict of docs/prereg.md sections 5 and 6 is met, whatever the made-up sets give.
"""

import copy
import importlib.util
import math
import os
import random
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, "eval", "readme.py")


def module(name, *parts):
    spec = importlib.util.spec_from_file_location(name, os.path.join(ROOT, *parts))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


sets = module("plot_test", "tests", "plot_test.py")
readme = module("readme", "eval", "readme.py")
plot = readme.plot
HEAD = "session\tattempt\tlengths\tlengths_missing\tlogical_batches\tstill_flagged\t" \
    "batches_not_run\twritten_lengths_missing\twritten_still_flagged\twritten_batches_not_run\t" \
    "as_written\n"
FEW = ["--replicates", "400"]
BEFORE = "# A made-up README\n\nBy hand, above.\n\n"
AFTER = "\nBy hand, below.\n"
problems = []


def expect(ok, what):
    if not ok:
        problems.append(what)


def has(what, text, *words):
    """The text has the words, wherever its lines are broken."""
    text = " ".join(text.split())
    for w in words:
        expect(w in text, "%s: no %r in: %s" % (what, w, text))


def lacks(what, text, *words):
    text = " ".join(text.split())
    for w in words:
        expect(w not in text, "%s: %r in: %s" % (what, w, text))


def sessions(d, letter, why="computed"):
    sets.write(os.path.join(d, "sessions.tsv"), HEAD + "".join(
        "%s%d\t%d\t36\t0\t9000\t12\t0\t0\t12\t0\t%s\n" %
        (letter, k, k, why if k == 2 else "computed") for k in (1, 2, 3)))


def whole_command(tmp, gate, outcomes):
    """--write and --check as the sets are opened, one after the other. Returns the loaded sets."""
    root = os.path.join(tmp, "repo")
    made = os.path.join(root, "results", "eval")
    page = os.path.join(root, "README.md")
    os.makedirs(os.path.join(root, "docs"))
    sets.write(os.path.join(root, "docs", "figures.md"), "made up\n")
    sets.write(page, BEFORE + readme.BEGIN + "old words\n" + readme.END + AFTER)

    def run(option):
        r = subprocess.run([sys.executable, "-I", "-B", TOOL, option, "--root", root],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        return r.returncode, r.stdout.decode()

    def refused(what, says, option="--write"):
        text = plot.read(page)
        code, said = run(option)
        expect(code == 1 and says in said and "Traceback" not in said, "%s: exit %d, %s" %
               (what, code, said))
        expect(plot.read(page) == text, what + ": the README changed")

    def written(what):
        """The section after --write. What stands around it stays, and --check then agrees."""
        refused(what + ", --check before --write", "not what results/eval/ gives", "--check")
        code, said = run("--write")
        expect(code == 0, "%s: exit %d, %s" % (what, code, said))
        text = plot.read(page)
        expect(text.startswith(BEFORE + readme.BEGIN) and text.endswith(readme.END + AFTER),
               what + ": what stands around the section changed")
        code, said = run("--check")
        expect(code == 0 and "up to date" in said, "%s: --check: %d, %s" % (what, code, said))
        return text[len(BEFORE + readme.BEGIN):-len(readme.END + AFTER)]

    def draw():
        shutil.rmtree(os.path.join(made, "figures"), ignore_errors=True)
        code, said = sets.run(os.path.join(made, "figures"),
                              *(os.path.join(made, k) for k in "SET"
                                if os.path.isdir(os.path.join(made, k))))
        expect(code == 0, "plot.py: " + said)

    expect(written("no set") == "\n" + readme.NONE_YET + "\n", "no set: other words")

    rng = random.Random(1)
    lengths = sets.made_up_lengths(24, rng)
    s, e, t = (os.path.join(made, k) for k in "SET")

    # S: the planted fixture, the same as registered.
    os.makedirs(s)
    planted = os.path.join(sets.FIXTURES, "gate-planted.tsv")
    for name in ("gate.txt", "gate-written.txt"):
        sets.report(os.path.join(s, name), gate, "--times", planted)
    sets.report(os.path.join(s, "gate-above-64.txt"), gate, "--times", planted, "--above-64")
    sessions(s, "S")
    refused("S without its figures", "tables.md is missing")
    draw()
    text = written("S")
    has("S", text, "| The gate | pass: 9 of 9 conditions, 147 lengths | the same |",
        "- **The gate passed**: all 9 conditions held, on 147 lengths.",
        'src="results/eval/figures/gate-S-written.svg"', "gate-S-written-dark.svg",
        "Still to come: G (slots E1 to E3), and test-B")
    lacks("S", text, "N > 64", "As registered:", "gap closed, test")

    # E: as registered it lacks one length, so its numbers differ.
    sets.a_set(e, "E", lengths, 6, rng)
    lost = "%d\tE1\t" % lengths[5][0]
    sets.write(os.path.join(e, "times-written.tsv"), "".join(
        line + "\n" for line in plot.read(os.path.join(e, "times.tsv")).splitlines()
        if not line.startswith(lost)))
    for v in ("", "-written"):
        sets.report(os.path.join(e, "outcomes%s.txt" % v), outcomes, "--plans",
                    os.path.join(e, "plans.tsv"), "--times", os.path.join(e, "times%s.tsv" % v),
                    "--planning", os.path.join(e, "planning.tsv"), *FEW)
    sessions(e, "E")
    refused("E with S's figures", "not made from these reports")
    draw()
    text = written("E")
    o = {v: plot.parse_outcomes(plot.read(os.path.join(e, "outcomes%s.txt" % v)))
         for v in ("", "-written")}
    first, second = (o[v]["G"][readme.MAIN] for v in ("-written", ""))
    has("E", text, "- As registered: **B2 closes %s of the gap** (95%% interval %s to %s, %d "
        "lengths)." % (*(plot.percent(first[k]) for k in ("G", "lo", "hi")), first["lengths"]),
        "- With the deviations: **B2 closes %s of the gap** (95%% interval %s to %s, %d lengths)." %
        (*(plot.percent(second[k]) for k in ("G", "lo", "hi")), second["lengths"]),
        'src="results/eval/figures/gap-E-written.svg"',
        "Still to come: test-B (slots T1 to T3).")
    expect(first["lengths"] + 1 == second["lengths"], "E: the two versions have the same lengths")
    flat = " ".join(text.split())
    expect(-1 < flat.find("As registered: **B2") < flat.find("With the deviations: **B2"),
           "E: the registered version is not first")

    # T: nothing as registered, a gate that fails, and the confirmation of G.
    sets.a_set(t, "T", lengths, 6, rng)
    sets.report(os.path.join(t, "outcomes.txt"), outcomes, "--plans", os.path.join(t, "plans.tsv"),
                "--times", os.path.join(t, "times.tsv"), "--planning",
                os.path.join(t, "planning.tsv"), "--test-a-plans", os.path.join(e, "plans.tsv"),
                "--test-a-times", os.path.join(e, "times.tsv"), *FEW)
    sets.gate_table(os.path.join(t, "gate-times.tsv"), lengths, rng)
    sets.report(os.path.join(t, "gate.txt"), gate, "--times", os.path.join(t, "gate-times.tsv"))
    sessions(t, "T", "not computed: T2 lost 20 of 80 lengths")
    draw()
    text = written("T")
    has("T", text, "- As registered, the gate's condition on test-B was not computed: T2: T2 lost "
        "20 of 80 lengths. With the deviations: **On test-B the gate's condition does not hold**: ",
        "- As registered, G on test-B was not computed: ",
        "So test-B does not confirm the gate.", "**On test-B, B2 closes ",
        "Its difference from test-A's G has a 95% interval of ",
        "| Does test-B confirm G? | not computed: T2: T2 lost 20 of 80 lengths | ")
    lacks("T", text, "Still to come")
    for line in text.splitlines():
        expect(len(line) <= 100 or line[:1] in "|<" or "src" in line, "a long line: " + line)

    loaded = readme.opened(root)
    os.rename(e, e + "-away")
    refused("T without E", "opened in the order S, E, T")
    os.rename(e + "-away", e)
    os.rename(os.path.join(made, "figures", "gap-E-written-dark.svg"), os.path.join(tmp, "dark"))
    refused("a figure gone", "gap-E-written-dark.svg, which is not there")
    os.rename(os.path.join(tmp, "dark"), os.path.join(made, "figures", "gap-E-written-dark.svg"))
    good = plot.read(page)
    for what, bad in (("a marker gone", good.replace(readme.END, "")),
                      ("a marker twice", good + readme.BEGIN),
                      ("the markers the wrong way round", readme.END + readme.BEGIN)):
        sets.write(page, bad)
        refused(what, "two markers")
    expect("does not confirm" in good, "no words to change by hand")
    sets.write(page, good.replace("does not confirm", "does confirm"))
    refused("a word changed by hand", "not what results/eval/ gives", "--check")
    for bad in ("--help", "--root"):
        expect(run(bad)[0] == 2, "%s is not refused as usage" % bad)
    return loaded


def each_sentence(loaded):
    """Every verdict's words. The reports are the made-up sets', with the verdicts changed."""
    s, e, t = loaded

    def gate_of(x, conditions, d=0.02):
        """x's gate report with that many conditions held and every D about d."""
        g = copy.deepcopy(x["gate"][("", "")])
        for k, r in enumerate(g["rows"]):
            r["D"], r["lower"] = d + 0.001 * k, 0.01 if k < conditions else -0.01
        g.update({"conditions": conditions, "pass": conditions == 9, "lengths": 100})
        return g

    good, bad = gate_of(s, 9), gate_of(s, 8, -0.03)
    has("a pass", readme.gate_words(good), "**The gate passed**: all 9 conditions held, on 100 ",
        "was 1.020 to 1.028 across the nine.")
    text = readme.gate_words(bad)
    has("a fail", text, "**The gate failed**: 8 of its 9 conditions held, on 100 lengths",
        "does not show", "was 0.970 to 0.978 across the nine.")
    lacks("a fail", text, "passed", "were faster")
    level = copy.deepcopy(good)
    for r in level["rows"]:
        r["D"] = 0.02
    has("nine equal ratios", readme.gate_words(level), "was 1.020 in all nine.")
    empty = dict(gate_of(s, 0), lengths=0)
    has("no length", readme.gate_words(empty), "**The gate failed**: no length")
    has("no length on test-B", readme.gate_b_words(empty, True), "does not hold**: no length")
    for on_a, on_b, words in ((True, good, "holds**: 9 of 9, on 100 lengths. So test-B confirms"),
                              (True, bad, "does not hold**: 8 of 9, on 100 lengths. So test-B "
                               "does not confirm the gate."),
                              (False, good, "holds**: 9 of 9, on 100 lengths. The gate has still "
                               "failed"),
                              (False, bad, "does not hold**: 8 of 9, on 100 lengths. The gate had "
                               "failed on test-A too."),
                              (None, good, "Test-A's gate was not computed this way.")):
        has("test-B's gate, %s" % on_a, readme.gate_b_words(on_b, on_a), words)

    def gap_of(x, **more):
        o = copy.deepcopy(x["outcomes"][("", "")])
        o["G"][readme.MAIN].update({"G": 0.6, "lo": 0.5, "hi": 0.7, "lengths": 90,
                                    "reported": True}, **more)
        return o

    text = readme.gap_words(gap_of(e))
    expect(text == "**B2 closes 60.0% of the gap** (95% interval 50.0% to 70.0%, 90 lengths).",
           "G: " + text)
    has("G from 0", readme.gap_words(gap_of(e, lo=0.0)), "**B2 closes 60.0% of the gap**",
        "The interval reaches 0, so it may close none of it.")
    text = readme.gap_words(gap_of(e, G=-0.12, lo=-0.3, hi=0.1))
    has("G below 0", text, "**B2 closes none of the gap**: G is −12.0% (95% interval −30.0% to ",
        "no faster than B1′-fit's.")
    has("G without an end", readme.gap_words(gap_of(e, lo=-float("inf"))), "−∞ to 70.0%")
    text = readme.gap_words(gap_of(e, reported=False))
    has("no gap", text, "**There was no gap to close**, on 90 lengths", "G is not reported")
    lacks("no gap", text, "%")
    has("no lengths", readme.gap_words(gap_of(e, lengths=0)), "**G was not computed**: no length")
    early = gap_of(e)
    early["not"]["G\tall\tfit 1"] = "not computed: E0 ended early"
    text = readme.gap_words(early)
    expect(text == "**G was not computed**: E0 ended early.", "E0 ended early: " + text)
    has("test-B's G", readme.gap_words(gap_of(t)), "**On test-B, B2 closes 60.0% of the gap**")
    has("test-B, no gap", readme.gap_words(gap_of(t, reported=False)),
        "**On test-B, there was no gap to close**")

    def confirms(confirm, why=None):
        o = gap_of(t)
        o["confirm"] = confirm
        if why:
            o["not"]["confirm_G"] = why
        return readme.confirm_words(o)

    for confirm, words in (((-0.1, 0.2, "confirmed"), "contains 0, so test-B confirms G."),
                           ((0.1, 0.2, "not confirmed"), "does not contain 0, so test-B does not "),
                           ((-0.2, -0.1, "not confirmed"), "does not contain 0, so test-B does "),
                           ((-0.1, 0.2, "not confirmed"), "contains 0. Test-B's own G is not "),
                           ((-0.000966, -0.000101, "not confirmed"),
                            "interval of −0.1% to −0.01%, which does not contain 0,"),
                           ((None, None, "not confirmed"), "no difference to compute"),
                           ((-0.1, 0.2, "no verdict"), "nothing to confirm"),
                           (None, "Test-A's G was not computed, so there is nothing to confirm")):
        has("confirmation %s" % (confirm,), confirms(confirm), words)
    got = [plot.bound(v) for v in (0.0, None, math.inf, -0.25, 0.0004, 0.00004, 1e-7, -3e-9)]
    want = ["0.0%", "NA", "+∞", "−25.0%", "0.04%", "0.004%", "0.00001%", "0.0%"]
    expect(got == want, "an interval's ends: %s, not %s" % (got, want))
    has("T0 ended early", confirms(None, "not computed: T0 ended early"),
        "Whether it confirms test-A's G was not computed: T0 ended early.")
    for wrong in ((0.1, 0.2, "confirmed"), (-0.1, 0.2, "yes")):
        try:
            confirms(wrong)
            expect(False, "%s is not refused" % (wrong,))
        except readme.Stop:
            pass

    # A slot without a session, and the verdict that test-B's gate is then held against.
    def none(letter):
        return {"set": letter, "dir": letter, "gate": {}, "outcomes": {}, "text": {},
                "written_why": None, "data": {}, "beside": [], "attempts": []}

    text = readme.results([none("S")])
    has("S without a session", text, "- **The gate does not pass**: a slot ended without",
        "| The gate | does not pass: a slot ended without a session | the same |")
    lacks("S without a session", text, "<picture>")
    text = readme.results([none("S"), none("E"), t])
    has("E without a session", text, "- **G was not computed**: a slot ended without a session.",
        "The gate had failed on test-A too.")
    text = readme.results([s, e, none("T")])
    has("T without a session", text, "- **Test-B has no result**: a slot ended without a session.")
    try:
        readme.results([dict(s, gate={("", ""): good}, written_why=None)])
        expect(False, "no report as registered, and no reason: not refused")
    except readme.Stop:
        pass
    # Both versions in words that are the same, from reports that differ: said once.
    other = dict(good, rows=[dict(r, upper=9.0) for r in good["rows"]])
    text = readme.results([dict(s, gate={("", ""): good, ("-written", ""): other}, text={
        ("gate", "", ""): "one", ("gate", "-written", ""): "other"})])
    expect(text.count("**The gate passed**") == 1 and "As registered:" not in text,
           "the same words twice: " + text)


def main(argv):
    gate, outcomes = (os.path.abspath(a) for a in argv)
    with tempfile.TemporaryDirectory() as tmp:
        loaded = whole_command(tmp, gate, outcomes)
        if not problems:
            each_sentence(loaded)
    for p in problems:
        print("eval_readme_test: " + p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
