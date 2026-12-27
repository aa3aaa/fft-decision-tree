#!/usr/bin/env python3
"""eval/reports.py on made-up sets, with the real fcp_gate, fcp_outcomes and tools/plot.py.

    python3 -I tests/eval_reports_test.py FCP_GATE FCP_OUTCOMES

The sets are tests/plot_test.py's: no time in them was measured. Each report must be, byte for byte,
what the command that this test spells out prints. fcp_outcomes runs behind a wrapper that gives it
fewer replicates, for speed.
"""

import importlib.util
import os
import random
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
spec = importlib.util.spec_from_file_location("plot_test",
                                              os.path.join(ROOT, "tests", "plot_test.py"))
sets = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sets)

ATTEMPTS = "slot\tattempt\toutcome\tlengths\tcompleted\tmissing\tlogical_batches\tstill_flagged\t" \
    "batches_not_run\tstatistics\twhy\n"
SESSIONS = "session\tattempt\tlengths\tlengths_missing\tlogical_batches\tstill_flagged\t" \
    "batches_not_run\twritten_lengths_missing\twritten_still_flagged\twritten_batches_not_run\t" \
    "as_written\n"
FEW = ["--replicates", "400"]
TOOL = os.path.join(ROOT, "eval", "reports.py")
problems = []


def expect(ok, what):
    if not ok:
        problems.append(what)


def write(path, text):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def judged(d, letter, own=(), written="computed", whole=True):
    """sessions.tsv and attempts.tsv: three valid sessions, and the attempts of own beside them."""
    if whole:
        write(os.path.join(d, "sessions.tsv"), SESSIONS + "".join(
            "%s%d\t%d\t36\t0\t9000\t12\t0\t0\t12\t0\t%s\n" % (letter, k, k, written)
            for k in (1, 2, 3)))
    rows = ["%s%d\t%d\tvalid\t36\t36\t0\t9000\t12\t0\tthe set's\t-" % (letter, k, k)
            for k in (1, 2, 3)] if whole else []
    rows += ["%s\t%s\tvoid\t36\t20\t0\t9000\t12\t0\t%s\t(d) a restart" %
             (*name.split("-"), statistics) for name, statistics in own]
    write(os.path.join(d, "attempts.tsv"), ATTEMPTS + "\n".join(rows) + "\n")


def some_lengths(path, to, keep):
    """The table again with some lengths only, as an attempt that was cut off has it."""
    lines = [x for x in read(path).split("\n") if not x.startswith("#")]
    write(to, "\n".join([lines[0]] + [x for x in lines[1:] if x and int(x.split("\t")[0]) in keep])
          + "\n")


def main(argv):
    gate, outcomes = (os.path.abspath(a) for a in argv)
    rng = random.Random(1)
    lengths = sets.made_up_lengths(24, rng)
    first = {n for n, _ in lengths[:16]}
    with tempfile.TemporaryDirectory() as tmp:
        bins = os.path.join(tmp, "bin")
        os.mkdir(bins)
        for name, real, more in (("fcp_gate", gate, ""),
                                 ("fcp_outcomes", outcomes, " " + " ".join(FEW))):
            path = os.path.join(bins, name)
            write(path, "#!/bin/sh\nexec '%s' \"$@\"%s\n" % (real, more))
            os.chmod(path, 0o755)

        def run(d, *more, bin_dir=bins):
            r = subprocess.run([sys.executable, "-I", "-B", TOOL, "--bin", bin_dir] + list(more) +
                               [d], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
            return r.returncode, r.stdout.decode()

        def made(what, d, want, *more, says=()):
            """The run makes exactly want: a report's name -> the command that prints it."""
            before = set(os.listdir(d))
            code, said = run(d, *more)
            expect(code == 0, "%s: exit %d, %s" % (what, code, said))
            now = set(os.listdir(d)) - before
            expect(now == set(want), "%s: made %s, not %s" % (what, sorted(now), sorted(want)))
            texts = [read(os.path.join(d, name)) for name in now]
            expect(len(set(texts)) == len(texts), what + ": two reports are the same")
            for words in list(says) + sorted(want):
                expect(words in said, "%s: does not say %r: %s" % (what, words, said))
            for name in now & set(want):
                c = want[name]
                r = subprocess.run(c + (FEW if c[0] == outcomes else []), stdout=subprocess.PIPE,
                                   check=False)
                expect(r.returncode == 0 and read(os.path.join(d, name)) == r.stdout.decode(),
                       "%s: %s is not what its command prints" % (what, name))
            for verdict in ("gate pass", "gate fail", "G = "):
                expect(verdict not in said, "%s: prints an outcome: %s" % (what, said))

        def refused(what, says, d, *more, bin_dir=bins):
            before = sorted(os.listdir(d))
            code, said = run(d, *more, bin_dir=bin_dir)
            expect(code == 1 and says in said and "Traceback" not in said, "%s: exit %d, %s" %
                   (what, code, said))
            expect(sorted(os.listdir(d)) == before, what + ": the directory changed")

        def path(*parts):
            return os.path.join(tmp, *parts)

        # S, with a void attempt that has statistics of its own.
        os.makedirs(path("S"))
        planted = os.path.join(sets.FIXTURES, "gate-planted.tsv")
        there = sorted({int(x.split("\t")[0]) for x in read(planted).split("\n")
                        if x[:1].isdigit()})
        out_of_it = there[0]
        # Each table lacks other lengths, so no report can pass for another's.
        for name, lost in (("gate-times.tsv", 0), ("gate-times-written.tsv", 1),
                           ("S2-4.gate-times.tsv", 9)):
            some_lengths(planted, path("S", name), set(there[:len(there) - lost]))
        for name in ("excluded.tsv", "S2-4.excluded.tsv"):
            write(path("S", name), "n\treason\n%d\taccuracy: made up\n" % out_of_it)
        judged(path("S"), "S", [("S2-4", "S1-1 S2-4 S3-3")])
        whole_s = path("S again")
        shutil.copytree(path("S"), whole_s)

        def of_gate(d, times="gate-times.tsv", excluded="excluded.tsv", more=()):
            return [gate, "--times", path(d, times), "--excluded", path(d, excluded)] + list(more)

        made("S", path("S"), {
            "gate.txt": of_gate("S"), "gate-above-64.txt": of_gate("S", more=["--above-64"]),
            "gate-written.txt": of_gate("S", "gate-times-written.tsv"),
            "gate-written-above-64.txt": of_gate("S", "gate-times-written.tsv",
                                                 more=["--above-64"]),
            "S2-4.gate.txt": of_gate("S", "S2-4.gate-times.tsv", "S2-4.excluded.tsv")})
        refused("S again", "no report is written over", path("S"))

        # E, whose outcomes as written cannot be computed for test-B's confirmation to use.
        sets.a_set(path("E"), "E", lengths, 4, rng)
        os.makedirs(path("E0"))
        shutil.move(path("E", "planning.tsv"), path("E0", "planning.tsv"))
        for name in ("plans.tsv", "times.tsv"):
            some_lengths(path("E", name), path("E", "E1-7." + name), first)
        judged(path("E"), "E", [("E1-7", "E1-7 E2-2 E3-3")], "not computed: E2 lost 20 lengths")
        bare_e = path("E again")
        shutil.copytree(path("E"), bare_e)

        def of_outcomes(d, plans="plans.tsv", times="times.tsv", more=()):
            planning = ["--planning", path(d[0] + "0", "planning.tsv")]
            return [outcomes, "--plans", path(d, plans), "--times", path(d, times)] + planning + \
                list(more)

        e0 = ["--planning", path("E0", "planning.tsv")]
        refused("E without E0's planning times", "E0's planning.tsv", path("E"))
        made("E", path("E"), {
            "outcomes.txt": of_outcomes("E"),
            "E1-7.outcomes.txt": of_outcomes("E", "E1-7.plans.tsv", "E1-7.times.tsv")}, *e0,
             says=["no report as the pre-registration is written"])

        # T: both kinds, every variant, both versions, a void attempt.
        sets.a_set(path("T"), "T", lengths, 4, rng)
        os.makedirs(path("T0"))
        shutil.move(path("T", "planning.tsv"), path("T0", "planning.tsv"))
        sets.gate_table(path("T", "gate-times.tsv"), lengths, rng)
        write(path("T", "excluded.tsv"), "n\treason\n")
        for name in ("times", "gate-times"):
            some_lengths(path("T", name + ".tsv"), path("T", name + "-written.tsv"),
                         {n for n, _ in lengths[:-1]})
        for name in ("plans.tsv", "times.tsv", "gate-times.tsv", "excluded.tsv"):
            some_lengths(path("T", name), path("T", "T3-9." + name), first)
        judged(path("T"), "T", [("T3-9", "T1-1 T2-2 T3-9")])
        t0 = ["--planning", path("T0", "planning.tsv")]
        confirm = ["--test-a-plans", path("E", "plans.tsv"),
                   "--test-a-times", path("E", "times.tsv")]
        want = {"T3-9.gate.txt": of_gate("T", "T3-9.gate-times.tsv", "T3-9.excluded.tsv"),
                "T3-9.outcomes.txt": of_outcomes("T", "T3-9.plans.tsv", "T3-9.times.tsv")}
        for v in ("", "-written"):
            for name, more in (("", []), ("-n8", ["--without", "n8"]),
                               ("-root18", ["--without", "root18"]), ("-above-64", ["--above-64"])):
                want["gate%s%s.txt" % (v, name)] = of_gate("T", "gate-times%s.tsv" % v, more=more)
                if name != "-above-64":
                    want["outcomes%s%s.txt" % (v, name)] = of_outcomes(
                        "T", times="times%s.tsv" % v, more=(confirm if v == "" else []) + more)
        refused("T without E", "--test-a is missing", path("T"), *t0)
        made("T", path("T"), want, *t0, "--test-a", path("E"),
             says=["test-A has no times-written.tsv, so outcomes-written.txt has no confirmation"])

        # E0 ended early: no planning time.
        sets.a_set(path("early"), "E", lengths, 4, rng, ended_early=True)
        judged(path("early"), "E", written="not computed: E2 lost 20 lengths")
        refused("planning times of an E0 that ended early", "E0 ended early", path("early"), *e0)
        made("E0 ended early", path("early"), {"outcomes.txt": [
            outcomes, "--plans", path("early", "plans.tsv"),
            "--times", path("early", "times.tsv")]},
             says=["E0 ended early, so no report has planning times"])

        # A slot that ended without a session: each attempt's own reports, and none of the set.
        os.makedirs(path("none"))
        for name in ("gate-times.tsv", "excluded.tsv"):
            shutil.copy(os.path.join(whole_s, name), path("none", "S1-1." + name))
        judged(path("none"), "S", [("S1-1", "S1-1 S1-1 S1-1")], whole=False)
        made("a slot with no session", path("none"),
             {"S1-1.gate.txt": of_gate("none", "S1-1.gate-times.tsv", "S1-1.excluded.tsv")},
             says=["a slot ended without a session"])
        os.makedirs(path("nothing"))
        judged(path("nothing"), "S", [("S1-1", "none: it completed no length")], whole=False)
        made("no length completed", path("nothing"), {}, says=["0 reports"])

        # Refusals leave the directory as it was.
        def worse(d, name, change):
            to = tempfile.mkdtemp(dir=tmp)
            shutil.copytree(d, to, dirs_exist_ok=True)
            if change is None:
                os.remove(os.path.join(to, name))
            else:
                write(os.path.join(to, name), change(read(os.path.join(to, name))))
            return to

        for name in ("gate-times.tsv", "excluded.tsv", "attempts.tsv", "sessions.tsv",
                     "S2-4.gate-times.tsv"):
            refused("no " + name, name + " is missing", worse(whole_s, name, None))
        refused("a times table cut short", "fcp_gate ended with exit 2",
                worse(whole_s, "gate-times.tsv", lambda s: s[:len(s) // 2]))
        refused("a report that plot.py does not take", "tools/plot.py does not take the reports",
                worse(whole_s, "sessions.tsv", lambda s: s.replace("computed", "not computed: x")))
        refused("attempts of two sets", "the attempts of one set",
                worse(whole_s, "attempts.tsv", lambda s: s.replace("S1\t", "T1\t")))
        refused("B3m's plans at some lengths and NA at others", "NA at others",
                worse(bare_e, "plans.tsv", lambda s: s.replace("\tb3m\tb3m\t", "\tb3m\tNA\t", 1)),
                *e0)
        refused("S with planning times", "--planning is for E and T", whole_s, *e0)
        refused("E with test-A", "--test-a is for T", bare_e, *e0, "--test-a", path("E"))
        refused("no such file", "is missing", bare_e, "--planning", path("nowhere"))
        only = os.path.join(tmp, "bin2")
        os.mkdir(only)
        write(os.path.join(only, "fcp_gate"), "#!/bin/sh\nexit 0\n")
        os.chmod(os.path.join(only, "fcp_gate"), 0o755)
        refused("a program that prints nothing", "ended with exit 0", whole_s, bin_dir=only)
        for args in ([], ["--bin", bins], ["--bin", bins, "--bin", bins, whole_s],
                     ["--what", "x", whole_s], [whole_s]):
            r = subprocess.run([sys.executable, "-I", "-B", TOOL] + args, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, check=False)
            expect(r.returncode == 2 and b"usage" in r.stdout, "%s: exit %d" % (args, r.returncode))
    for p in problems:
        print("eval_reports_test: " + p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
