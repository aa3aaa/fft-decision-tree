#!/usr/bin/env python3
"""eval/open_set.py: the sets opened one after the other in a made-up checkout, and every fault.

    python3 -I tests/eval_open_set_test.py FCP_GATE FCP_OUTCOMES

The reports, figures and README are made by the real tools, on tests/plot_test.py's sets: no time in
them was measured. fcp_read, fcp_slotlist and fcp_launch are stand-ins that keep their arguments.
The dry run of docs/eval.md section 11 has the real ones.
"""

import fcntl
import hashlib
import importlib.util
import os
import random
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
spec = importlib.util.spec_from_file_location("eval_reports_test",
                                              os.path.join(ROOT, "tests", "eval_reports_test.py"))
reports = importlib.util.module_from_spec(spec)
spec.loader.exec_module(reports)
sets, write, read = reports.sets, reports.write, reports.read

LISTS = {"E0": ("E1", "e-slots.tsv"), "T0": ("T1", "t-slots.tsv")}
README = "# Made up\n\n" \
    "<!-- results: written by eval/readme.py from results/eval/, not by hand -->\n" \
    "\nold words\n\n<!-- end of results -->\n\nBy hand.\n"
# The second version, with fcp_outcomes's few replicates.
RECHECK = """import subprocess, sys
args = sys.argv[1:] + (%r if sys.argv[1] == "outcomes" else [])
sys.exit(subprocess.run([sys.executable, "-I", "-B", %r] + args, check=False).returncode)
""" % (reports.FEW, os.path.join(ROOT, "eval", "recheck.py"))
STAND_INS = {
    "fcp_read": 'echo "ok   $2: made up"; echo "fcp_read: $4/attempts.tsv"; cp -R "$SETS/$2" "$4"',
    "fcp_slotlist": 'for last; do :; done; echo "noise"; echo "the list for $3" >"$last"',
    "fcp_launch": 'grep -q "for $3" "$5" && echo "ok   $3 takes the list"',
}
problems = []


def expect(ok, what):
    if not ok:
        problems.append(what)


def finish():
    for p in problems:
        print("FAIL " + p)
    print("eval_open_set_test: %s" % ("%d problems" % len(problems) if problems else "ok"))
    sys.exit(1 if problems else 0)


def tree(d):
    """Every file under d and what is in it, git's own aside."""
    out = {}
    for at, dirs, files in os.walk(d):
        if ".git" in dirs:
            dirs.remove(".git")
        for name in files + dirs:
            path = os.path.join(at, name)
            out[os.path.relpath(path, d)] = None if os.path.isdir(path) else read(path)
    return out


def script(path, text):
    write(path, "#!/bin/sh\n" + text + "\n")
    os.chmod(path, 0o755)


class Checkout:
    def __init__(self, tmp, gate, outcomes):
        self.repo, self.build, self.sets = (os.path.join(tmp, k) for k in ("repo", "build", "sets"))
        self.log, self.lock = os.path.join(tmp, "log"), os.path.join(tmp, "lock")
        self.path = os.path.join(tmp, "path")
        for d in ("eval", "tools", "docs", "results/prereg"):
            os.makedirs(os.path.join(self.repo, d))
        for name in ("eval/open_set.py", "eval/provenance.py", "eval/reports.py", "eval/readme.py",
                     "tools/plot.py"):
            shutil.copy(os.path.join(ROOT, name), os.path.join(self.repo, name))
        write(os.path.join(self.repo, "eval", "recheck.py"), RECHECK)
        write(os.path.join(self.repo, "docs", "figures.md"), "made up\n")
        write(os.path.join(self.repo, "README.md"), README)
        for d in ("bench", "analysis"):
            os.makedirs(os.path.join(self.build, d))
        os.makedirs(self.path)
        script(os.path.join(self.path, "ps"), 'echo "$FAKE_PS"')
        for name, what in STAND_INS.items():
            self.tool("bench/" + name, what)
        self.tool("analysis/fcp_gate", "exec '%s' \"$@\"" % gate)
        self.tool("analysis/fcp_outcomes",
                  "exec '%s' \"$@\" %s" % (outcomes, " ".join(reports.FEW)))
        write(os.path.join(self.build, "bench", "fcp_slot"), "a made-up binary\n")
        self.builds(hashlib.sha256(b"a made-up binary\n").hexdigest())
        self.git("init", "-q")
        origin = os.path.join(tmp, "origin")
        self.git("init", "-q", "--bare", origin)
        self.git("remote", "add", "origin", origin)
        self.commit()

    def git(self, *args):
        settings = ("user.name=t", "user.email=t@example.org", "core.hooksPath=/dev/null",
                    "commit.gpgsign=false")
        subprocess.run(["git", "-C", self.repo, *(x for s in settings for x in ("-c", s)), *args],
                       check=True, stdout=subprocess.PIPE)

    def commit(self, pushed=True):
        """Commits everything, and with pushed the made-up origin's main has it."""
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "made up")
        if pushed:
            self.git("push", "-q", "origin", "HEAD:main")

    def builds(self, sha):
        write(os.path.join(self.repo, "results", "prereg", "builds.tsv"),
              "binary\tbuild\tsha256\tclang\tsdk\nfcp_slot\t1\t%s\tc\ts\nfcp_slot\t2\t%s\tc\ts\n" %
              (sha, "0" * 64))

    def tool(self, name, what):
        script(os.path.join(self.build, name),
               'echo "%s $*" >>"$LOG"\n%s' % (os.path.basename(name), what))

    def run(self, name, ps="", build=None):
        write(self.log, "")
        env = dict(os.environ, SETS=self.sets, LOG=self.log, FCP_BENCH_LOCK=self.lock, FAKE_PS=ps,
                   PATH=self.path + os.pathsep + os.environ["PATH"])
        r = subprocess.run([sys.executable, "-I", "-B",
                            os.path.join(self.repo, "eval", "open_set.py"), "--bin",
                            build or self.build, name],
                           env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        return r.returncode, r.stdout.decode()

    def refused(self, what, says, name, code=1, **how):
        """It stops, and the checkout is as it was, with no folder left behind."""
        before = tree(self.repo)
        got, said = self.run(name, **how)
        expect(got == code and says in said and "Traceback" not in said,
               "%s: exit %d, %s" % (what, got, said))
        expect(tree(self.repo) == before, what + ": the checkout changed")

    def broken(self, what, says, name, tool, how="echo it broke; exit 1"):
        """The same with one tool that fails."""
        path = os.path.join(self.build, tool)
        good = read(path)
        self.tool(tool, how)
        self.refused(what, says, name)
        write(path, good)

    def opened(self, name, differ=()):
        """It works, and puts there what docs/eval.md section 10 says, and nothing else. The second
        version does not agree with the reports differ."""
        before = tree(self.repo)
        code, said = self.run(name)
        expect(code == (3 if differ else 0), "%s: exit %d, %s" % (name, code, said))
        now = tree(self.repo)
        own = "results/eval/" + name
        want = [own, "results/eval/" + LISTS[name][1]] if name in LISTS else \
            [own, "results/eval/figures", "README.md"]
        expect("In one commit: " + " ".join(want) in said, "%s: %s" % (name, said))
        changed = {p for p in set(before) | set(now)
                   if p not in before or p not in now or before[p] != now[p]} - {"results/eval"}
        stray = [p for p in changed if not any(p == w or p.startswith(w + "/") for w in want)]
        expect(not stray, "%s: also changed %s" % (name, stray))
        for w in want:
            expect(any(p == w or p.startswith(w + "/") for p in changed), name + ": no new " + w)
        for word in ("noise", "attempts.tsv", ".open-", "gate pass", "gate fail", "G = "):
            expect(word not in said, "%s: prints %r: %s" % (name, word, said))
        expect(("ok   %s: made up" % name) in said, name + ": fcp_read's lines are not shown")
        for args in [x.split(" ", 1) for x in read(self.log).splitlines()]:
            expect(self.repo not in args[1] or "/.open-" in args[1],
                   "%s: %s worked in the checkout itself" % (name, args[0]))
        if name not in LISTS:
            self.rechecked(name, now, said, differ)
        if problems:  # what follows builds on this set
            finish()
        return now, read(self.log)


    @staticmethod
    def rechecked(name, now, said, differ):
        """recheck.txt has the second version's answer to every report."""
        at = "results/eval/%s/" % name
        made = {p[len(at):] for p in now if p.startswith(at) and
                os.path.basename(p).split("-")[0].split(".")[0] in ("gate", "outcomes") and
                p.endswith(".txt")}
        text = now.get(at + "recheck.txt", "")
        agrees = {x.split(": ")[1] for x in text.split("\n") if ": the two versions agree on" in x}
        expect(made and agrees == made - set(differ), "%s: recheck.txt is on %s, not %s" %
               (name, sorted(agrees), sorted(made)))
        expect(("agrees with all %d reports" % len(made) in said) == (not differ) and
               ("WARNING" in said and ", ".join(sorted(differ)) in said) == bool(differ),
               "%s: what it says of the second version: %s" % (name, said))
        expect(name == "S" or not agrees or "# largest regret, " in text or
               "E0 ended early" in now[at + "outcomes.txt"], name + ": no N of a largest regret")


def make_sets(d):
    """What fcp_read would write for each set."""
    rng = random.Random(1)
    lengths = sets.made_up_lengths(24, rng)

    def path(*parts):
        return os.path.join(d, *parts)

    os.makedirs(path("S"))
    planted = os.path.join(sets.FIXTURES, "gate-planted.tsv")
    for name in ("gate-times.tsv", "gate-times-written.tsv"):
        shutil.copy(planted, path("S", name))
    write(path("S", "excluded.tsv"), "n\treason\n")
    for k in "ET":
        sets.a_set(path(k), k, lengths, 4, rng)
        shutil.copy(path(k, "times.tsv"), path(k, "times-written.tsv"))
        os.makedirs(path(k + "0"))
        shutil.move(path(k, "planning.tsv"), path(k + "0", "planning.tsv"))
        write(path(k + "0", "choices.tsv"), "made up\n")
    sets.gate_table(path("T", "gate-times.tsv"), lengths, rng)
    shutil.copy(path("T", "gate-times.tsv"), path("T", "gate-times-written.tsv"))
    write(path("T", "excluded.tsv"), "n\treason\n")
    for k in "SET":
        reports.judged(path(k), k)
    # E0 that ended early, and the E that follows it.
    sets.a_set(path("early", "E"), "E", lengths, 4, rng, ended_early=True)
    shutil.copy(path("early", "E", "times.tsv"), path("early", "E", "times-written.tsv"))
    reports.judged(path("early", "E"), "E")
    os.makedirs(path("early", "E0"))
    write(path("early", "E0", "attempts.tsv"), "made up\n")


def main(argv):
    gate, outcomes = (os.path.abspath(a) for a in argv)
    with tempfile.TemporaryDirectory() as tmp:
        c = Checkout(tmp, gate, outcomes)
        make_sets(c.sets)

        c.refused("no such set", "usage:", "S1", code=2)
        c.refused("E0 before S", "results/eval/S is missing", "E0")
        c.refused("a slot at work", "fcp_slot is running", "S", ps="/x/bench/fcp_slot")
        with open(c.lock, "w", encoding="utf-8") as f:
            fcntl.flock(f, fcntl.LOCK_EX)
            c.refused("the bench lock held", "the bench lock is held", "S")
        c.refused("no build there", "fcp_slot is missing", "S", build=os.path.join(tmp, "path"))
        right = read(os.path.join(c.repo, "results", "prereg", "builds.tsv"))
        c.builds("1" * 64)
        c.refused("another build", "is not the build", "S")
        write(os.path.join(c.repo, "results", "prereg", "builds.tsv"), right)
        c.broken("fcp_read stops", "fcp_read ended with exit 1: it broke", "S", "bench/fcp_read")
        c.broken("fcp_gate fails", "reports.py ended with exit 1", "S", "analysis/fcp_gate")
        page = os.path.join(c.repo, "README.md")
        write(page, "no markers\n")
        c.refused("a README without its markers", "readme.py ended with exit 1", "S")
        write(page, README)

        now, _ = c.opened("S")
        expect("**The gate passed**" in now["README.md"] and "old words" not in now["README.md"] and
               now["README.md"].endswith("By hand.\n"), "S: the README: " + now["README.md"])
        expect("results/eval/S/gate-written-above-64.txt" in now, "S: no reports")
        c.refused("S twice", "results/eval/S is there already", "S")
        c.refused("E before E0", "results/eval/E0 is missing", "E")

        for what, says, then in (
                ("files that are not committed", "tracked files have changes",
                 lambda: c.commit(pushed=False)),
                ("a commit on another branch alone", "not on origin's main",
                 lambda: c.git("push", "-q", "origin", "HEAD:main")),
                ("no origin", "cannot fetch", lambda: c.git("remote", "rename", "o", "origin"))):
            if what == "a commit on another branch alone":
                c.git("push", "-q", "origin", "HEAD:refs/heads/other")
            if what == "no origin":
                c.git("remote", "rename", "origin", "o")
            c.refused(what, says, "E0")
            expect(read(c.log) == "", "%s: it ran %s" % (what, read(c.log)))
            then()
        c.broken("the list cannot be made", "fcp_slotlist ended with exit 2", "E0",
                 "bench/fcp_slotlist", "exit 2")
        c.broken("a slot would not take the list", "fcp_launch ended with exit 1", "E0",
                 "bench/fcp_launch")
        now, log = c.opened("E0")
        lines = log.splitlines()
        expect(len(lines) == 3 and lines[1].startswith("fcp_slotlist --eval --slot E1 --choices ")
               and "/E0/choices.tsv --out " in lines[1] and
               lines[2].startswith("fcp_launch --eval --slot E1 --check-list "), "E0: ran " + log)
        expect(now["results/eval/e-slots.tsv"] == "the list for E1\n", "E0: another list")

        old = now
        c.broken("fcp_outcomes fails", "reports.py ended with exit 1", "E", "analysis/fcp_outcomes")
        now, _ = c.opened("E")
        expect("results/eval/figures/gate-S.svg" in now or
               "results/eval/figures/gate-S-written.svg" in now, "E: S's figures went")
        expect(now["results/eval/figures/tables.md"] != old["results/eval/figures/tables.md"],
               "E: the figures are still S's")
        expect("planning\tmeasured" in now["results/eval/E/outcomes.txt"], "E: no planning times")

        c.commit()
        now, log = c.opened("T0")
        expect(now["results/eval/t-slots.tsv"] == "the list for T1\n", "T0: another list")
        now, log = c.opened("T")
        expect(any("--test-a-plans" in x for x in log.splitlines()), "T: no confirmation")
        check = subprocess.run([sys.executable, "-I", "-B",
                                os.path.join(c.repo, "eval", "readme.py"), "--check"], check=False,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        expect(check.returncode == 0, "the README at the end: " + check.stdout.decode())

        # E0 ended early: the list is made without --choices, and E has no planning times.
        for name in ("E", "E0", "T", "T0", "e-slots.tsv", "t-slots.tsv"):
            path = os.path.join(c.repo, "results", "eval", name)
            shutil.rmtree(path) if os.path.isdir(path) else os.remove(path)
        c.sets = os.path.join(c.sets, "early")
        c.commit()
        now, log = c.opened("E0")
        expect("--choices" not in log, "E0 ended early: ran " + log)
        now, _ = c.opened("E")
        expect("planning\tmeasured" not in now["results/eval/E/outcomes.txt"],
               "E0 ended early: E has planning times")

        # The second version does not agree, or has no answer: the set opens all the same.
        def again():
            for d in ("E", "figures"):
                shutil.rmtree(os.path.join(c.repo, "results", "eval", d))
            write(page, README)

        good = read(os.path.join(c.build, "analysis", "fcp_outcomes"))
        both = ["outcomes-written.txt", "outcomes.txt"]
        again()
        c.tool("analysis/fcp_outcomes", "'%s' \"$@\" %s | sed '/^tau_b/s/median [0-9.e-]*/"
               "median 0.123456/'" % (outcomes, " ".join(reports.FEW)))
        now, _ = c.opened("E", differ=both)
        expect("the report says  tau_b" in now["results/eval/E/recheck.txt"],
               "a report with another tau_b: " + now["results/eval/E/recheck.txt"])
        write(os.path.join(c.build, "analysis", "fcp_outcomes"), good)
        again()
        write(os.path.join(c.repo, "eval", "recheck.py"), "raise RuntimeError('it broke')\n")
        now, _ = c.opened("E", differ=both)
        expect(now["results/eval/E/recheck.txt"].count("it broke") >= 2,
               "a second version that fails: " + now["results/eval/E/recheck.txt"])
        again()
        write(os.path.join(c.repo, "eval", "recheck.py"), "raise SystemExit(2)\n")
        now, _ = c.opened("E", differ=both)
        expect("outcomes.txt: no answer" in now["results/eval/E/recheck.txt"], "no answer at all")

    finish()


if __name__ == "__main__":
    main(sys.argv[1:])
