#!/usr/bin/env python3
"""The README's results, written from the evaluation's reports.

    python3 -I eval/readme.py --check [--root DIR]    is README.md what the reports give?
    python3 -I eval/readme.py --write [--root DIR]    writes it

DIR is the repository, this one unless given. The sets opened so far are the directories S, E and T
of results/eval/, each with its reports (eval/reports.py), and results/eval/figures/ is what
tools/plot.py made of all of them. Only the lines between the README's two markers are written.

Every sentence that can appear is below, for a result of either sign. They were committed before
any evaluation length was timed, so that the words do not depend on the numbers. Which sentence is
used follows from the reports alone, as docs/prereg.md sections 5 and 6 define the outcomes, and
each outcome comes first as registered (section 0). No number is worked out here except the
geometric means of the gate, which are exp of its D.

Exit status: 0 done, or the README is up to date; 1 stopped, or it is not; 2 a usage error.
"""

import importlib.util
import math
import os
import sys
import textwrap

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
spec = importlib.util.spec_from_file_location("plot", os.path.join(HERE, "tools", "plot.py"))
plot = importlib.util.module_from_spec(spec)
spec.loader.exec_module(plot)

BEGIN = "<!-- results: written by eval/readme.py from results/eval/, not by hand -->\n"
END = "<!-- end of results -->\n"
FIGURES = "results/eval/figures"
MAIN = ("all", "fit 1")  # the G that is the headline (docs/prereg.md section 6)

NONE_YET = "None yet: no set of evaluation times has been opened.\n"
WHAT = """\
The cost model's planner is **B2**. It is judged against **B1′-fit**, the same search with fitted
operation counts alone, on lengths that the fit never saw.

- **The gate** asks whether B2's plans are faster than B1′-fit's by more than the noise, which is
  how far two timings of one plan differ. Its 9 conditions are three sessions by three fits of the
  model, each at 95% confidence, and all 9 must hold.
- **G**, the headline, is the share of the gap between B1′-fit's plans and the best plan found that
  B2 closes: 0% is no better than B1′-fit, and 100% is as fast as the best plan found.
- **Test-A** decides. **Test-B**, other lengths timed after the analysis was frozen, only confirms.
"""
TO_COME = {
    "S": "Still to come: G (slots E1 to E3), and test-B (T1 to T3).",
    "SE": "Still to come: test-B (slots T1 to T3).",
    "SET": "",
}


class Stop(Exception):
    pass


# ---- The sentences ------------------------------------------------------------------------------


def ratio_words(g):
    low, high = ("%.3f" % math.exp(f(r["D"] for r in g["rows"])) for f in (min, max))
    return "B1′-fit's time over B2's, as a geometric mean over the lengths, was %s." % (
        "%s in all nine" % low if low == high else "%s to %s across the nine" % (low, high))


def gate_words(g):
    if not g["lengths"]:
        return "**The gate failed**: no length was left to judge it on."
    if g["pass"]:
        return ("**The gate passed**: all 9 conditions held, on %d lengths. In each session, and "
                "for each fit, B2's plans were faster than B1′-fit's by more than the noise. %s" %
                (g["lengths"], ratio_words(g)))
    return ("**The gate failed**: %d of its 9 conditions held, on %d lengths, and all 9 were "
            "needed. So this evaluation does not show that a model of memory traffic, strides and "
            "dispatch picks faster plans than fitted operation counts alone. %s" %
            (g["conditions"], g["lengths"], ratio_words(g)))


def gate_b_words(g, passed_on_a):
    """Test-B's gate; passed_on_a is test-A's verdict in the same version, or None without one."""
    if not g["lengths"]:
        return "**On test-B the gate's condition does not hold**: no length was left."
    then = {
        (True, True): "So test-B confirms the gate.",
        (True, False): "So test-B does not confirm the gate.",
        (False, True): "The gate has still failed: no decision depends on test-B.",
        (False, False): "The gate had failed on test-A too.",
    }.get((passed_on_a, g["pass"]), "Test-A's gate was not computed this way.")
    return "**On test-B the gate's condition %s**: %d of 9, on %d lengths. %s %s" % (
        "holds" if g["pass"] else "does not hold", g["conditions"], g["lengths"], then,
        ratio_words(g))


def gap_words(o):
    on = "" if o["set"] == "E" else "On test-B, "

    def bold(words):
        return "**%s%s**" % (on, words if on else words[0].upper() + words[1:])

    if "G\t%s\t%s" % MAIN in o["not"]:
        return "%s: %s." % (bold("G was not computed"),
                            o["not"]["G\t%s\t%s" % MAIN][len("not computed: "):])
    g = o["G"][MAIN]
    if not g["lengths"]:
        return bold("G was not computed") + ": no length was left."
    if not g["reported"]:
        return ("%s, on %d lengths: the best plan found was not shown to beat B1′-fit's by more "
                "than the noise, so G is not reported." % (bold("there was no gap to close"),
                                                           g["lengths"]))
    given = "95%% interval %s to %s, %d lengths" % (plot.percent(g["lo"]), plot.percent(g["hi"]),
                                                    g["lengths"])
    if g["G"] <= 0:
        return ("%s: G is %s (%s), so its plans were on average no faster than B1′-fit's." %
                (bold("B2 closes none of the gap"), plot.percent(g["G"]), given))
    return "%s (%s).%s" % (
        bold("B2 closes %s of the gap" % plot.percent(g["G"])), given,
        " The interval reaches 0, so it may close none of it." if g["lo"] <= 0 else "")


def confirm_words(o):
    """Whether test-B confirms test-A's G."""
    if o["confirm"] is None:
        why = o["not"].get("confirm_G")
        return "Whether it confirms test-A's G was %s." % why if why else \
            "Test-A's G was not computed, so there is nothing to confirm."
    lo, hi, verdict = o["confirm"]
    if verdict == "no verdict":
        return "Test-A's G was not reported, so there is nothing to confirm."
    if verdict not in ("confirmed", "not confirmed"):
        raise Stop("a verdict on test-B's G that is not known: " + verdict)
    if lo is None or hi is None:
        return "Test-B does not confirm G: there is no difference to compute."
    inside = lo <= 0 <= hi
    if verdict == "confirmed" and not inside:
        raise Stop("test-B's G is confirmed, and the interval of the difference leaves out 0")
    return "Its difference from test-A's G has a 95%% interval of %s to %s, which %s 0%s." % (
        plot.percent(lo), plot.percent(hi), "contains" if inside else "does not contain",
        ", so test-B confirms G" if verdict == "confirmed" else
        ". Test-B's own G is not reported, so it does not confirm G" if inside else
        ", so test-B does not confirm G")


NO_SESSION = {
    "S": "**The gate does not pass**: a slot ended without a session.",
    "E": "**G was not computed**: a slot ended without a session.",
    "T": "**Test-B has no result**: a slot ended without a session. No decision depends on it.",
}


# ---- The section --------------------------------------------------------------------------------


def bullet(words):
    return textwrap.fill("- " + words, 100, subsequent_indent="  ", break_long_words=False,
                         break_on_hyphens=False) + "\n"


def told(x, kind, what, words):
    """What words says of a report, as registered and then with the deviations."""
    now, then = x[kind][("", "")], x[kind].get(("-written", ""))
    if then is None:
        if not x["written_why"]:
            raise Stop("%s has no report as registered, and sessions.tsv does not say why" %
                       x["dir"])
        return bullet("As registered, %s was %s. With the deviations: %s" % (
            what, x["written_why"], words(now, "")))
    first, second = words(then, "-written"), words(now, "")
    if first == second:
        return bullet(first)
    return bullet("As registered: " + first) + bullet("With the deviations: " + second)


def results(sets):
    """What stands between the markers, for the sets opened so far, in the order S, E, T."""
    if not sets:
        return NONE_YET
    by = {x["set"]: x for x in sets}
    # The main rows of the figures' own first table: the other choices of lengths are in tables.md.
    main = [dict(x, gate={k: r for k, r in x["gate"].items() if not k[1]},
                 outcomes={k: r for k, r in x["outcomes"].items() if not k[1]}) for x in sets]
    s = WHAT + "\n" + plot.headline(main) + "\n"

    def on_a(version):
        if not plot.versions_of(by["S"]):
            return False  # a slot without a session: the gate does not pass
        g = by["S"]["gate"].get((version, ""))
        return g["pass"] if g else None

    for x in sets:
        if not plot.versions_of(x):
            s += bullet(NO_SESSION[x["set"]])
        elif x["set"] == "S":
            s += told(x, "gate", "the gate", lambda g, _: gate_words(g))
        elif x["set"] == "E":
            s += told(x, "outcomes", "G", lambda o, _: gap_words(o))
        else:
            s += told(x, "gate", "the gate's condition on test-B",
                      lambda g, version: gate_b_words(g, on_a(version)))
            s += told(x, "outcomes", "G on test-B",
                      lambda o, _: gap_words(o) + " " + confirm_words(o))
    s += picture(sets)
    s += ("\nEvery other outcome is in [the complete tables](%s/tables.md),\nwith the figures "
          "beside them. [docs/figures.md](docs/figures.md) says what each one shows.\n" % FIGURES)
    more = TO_COME["".join(by)]
    return s + ("\n%s\n" % more if more else "")


def picture(sets):
    """The headline's figure: G on test-A, or the gate's until there is one."""
    for letter, name, alt in (
            ("E", "gap", "G, the share of the gap closed, with its 95% intervals"),
            ("S", "gate", "The gate's nine conditions, each with its interval and lower bound")):
        for x in sets:
            shown = plot.versions_of(x)
            if x["set"] != letter or not shown:
                continue
            if letter == "E" and not x["outcomes"][(shown[0], "")]["G"]:
                continue  # not computed, so not drawn
            path = "%s/%s-%s%s" % (FIGURES, name, letter, shown[0])
            return ('\n<picture>\n  <source media="(prefers-color-scheme: dark)" srcset="%s-dark'
                    '.svg">\n  <img alt="%s" src="%s.svg">\n</picture>\n' % (path, alt, path))
    return ""


def opened(root):
    """The sets under results/eval/, once their figures are known to be made from them."""
    at = os.path.join(root, "results", "eval")
    there = "".join(k for k in "SET" if os.path.isdir(os.path.join(at, k)))
    if there and there not in TO_COME:
        raise Stop("results/eval has set %s, and the sets are opened in the order S, E, T" %
                   " and ".join(there))
    sets = []
    for k in there:
        x = plot.load(os.path.join(at, k))
        if x["set"] != k:
            raise Stop("results/eval/%s holds set %s" % (k, x["set"]))
        sets.append(x)
    if sets:
        path = os.path.join(root, *FIGURES.split("/"), "tables.md")
        if not os.path.exists(path):
            raise Stop("%s is missing: tools/plot.py makes it" % path)
        if plot.read(path) != plot.tables_file(sets):
            raise Stop("%s is not made from these reports: run tools/plot.py again" % path)
    return sets


def main(argv):
    root = HERE
    if len(argv) == 3 and argv[1] == "--root":
        root, argv = argv[2], argv[:1]
    if argv not in (["--check"], ["--write"]):
        print("usage: readme.py --check|--write [--root DIR]", file=sys.stderr)
        return 2
    readme = os.path.join(root, "README.md")
    text = plot.read(readme)
    if text.count(BEGIN) != 1 or text.count(END) != 1 or text.index(BEGIN) > text.index(END):
        raise Stop("%s does not have the two markers, once each and in order" % readme)
    head, rest = text.split(BEGIN)
    old, tail = rest.split(END)
    new = "\n%s\n" % results(opened(root))
    for name in set(part.split('"')[0].split(")")[0] for lead in ('src="', 'srcset="', "](")
                    for part in new.split(lead)[1:]):
        if not os.path.exists(os.path.join(root, name)):
            raise Stop("the section would point at %s, which is not there" % name)
    if old == new:
        print("readme.py: the README's results are up to date")
        return 0
    if argv == ["--check"]:
        raise Stop("the README's results are not what results/eval/ gives: run it with --write")
    with open(readme, "w", encoding="utf-8", newline="\n") as f:
        f.write(head + BEGIN + new + END + tail)
    print("readme.py: the README's results are written")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except (Stop, plot.Refused, OSError, KeyError, UnicodeDecodeError) as e:
        print("readme.py: %s" % e, file=sys.stderr)
        sys.exit(1)
