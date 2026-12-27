#!/usr/bin/env python3
"""eval/provenance.py against a stand-in for GitHub's command line gh.

    python3 -I tests/eval_provenance_test.py

The stand-in answers from a file: a repository with 130 commits on main and the launcher's record
branches, so that a branch's commits come in more than one page. Nothing here reads the network.
"""

import fcntl
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, "eval", "provenance.py")
PAGE = os.path.join(ROOT, "docs", "prereg-provenance.md")
GH = '''#!%s -I
import json, os, re, sys
world = json.load(open(os.environ["FAKE_GH"], encoding="utf-8"))
path = sys.argv[-1]
if path.endswith("/contents/docs/prereg-provenance.md?ref=main"):
    sys.stdout.write(world["page"])
elif "/git/matching-refs/heads/raw/" in path:
    print(json.dumps([{"ref": "refs/heads/" + b, "object": {"sha": c[-1]}}
                      for b, c in world["branches"].items()]))
elif "/activity?" in path:
    log = world["log"][path.split("ref=refs/heads/")[1]]
    # Two arrays, one after the other, as --paginate gives two pages.
    print(json.dumps(log[:3]) + json.dumps(log[3:]))
else:
    sha, page = re.fullmatch(r".*/commits\\?sha=(\\w+)&per_page=100&page=(\\d+)", path).groups()
    line = []
    while sha:
        c = world["commits"][sha]
        line.append({"sha": sha, "commit": {"message": c[0]},
                     "parents": [{"sha": p} for p in c[1]]})
        sha = c[1][0] if c[1] else ""
    print(json.dumps(line[100 * int(page) - 100:100 * int(page)]))
''' % sys.executable
problems = []


def expect(ok, what):
    if not ok:
        problems.append(what)


def stamp(t):
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(t))


class World:
    """GitHub, with main and the record branches."""

    def __init__(self):
        self.commits, self.branches, self.log = {}, {}, {}
        self.main = ""
        self.now = int(time.time()) - 20 * 3600
        for k in range(130):
            self.main = self.commit("Commit %d of main" % k, [self.main] if self.main else [])

    def commit(self, message, parents):
        sha = hashlib.sha1(("%s %s" % (message, parents)).encode()).hexdigest()
        self.commits[sha] = [message, parents]
        return sha

    def push(self, slot, *what, after=300):
        """One push to raw/<slot>, with a commit for each message given."""
        self.now += after
        b = "raw/" + slot
        new = b not in self.branches
        line = self.branches.setdefault(b, [self.main])
        for w in what:
            line.append(self.commit("fcp_launch: eval " + w + "\n\nmore", [line[-1]]))
        self.log.setdefault(b, []).insert(0, {
            "activity_type": "branch_creation" if new else "push", "ref": "refs/heads/" + b,
            "after": line[-1], "timestamp": stamp(self.now)})
        return line[-1], stamp(self.now)

    def attempt(self, name):
        a = self.push(name.split("-")[0], name + ", start record")
        return a + self.push(name.split("-")[0], name + ", its files")


def row(name, *cells):
    return "| %s | %s |" % (name, " | ".join("`%s`" % c if len(c) == 40 else c for c in cells))


class Bench:
    """A directory with the stand-in, a page and a lock of its own."""

    def __init__(self, tmp):
        self.tmp = tmp
        self.page = os.path.join(tmp, "page.md")
        self.lock = os.path.join(tmp, "lock")
        for name, text in (("gh", GH),
                           ("ps", "#!/bin/sh\necho /sbin/launchd\necho \"$FAKE_PS\"\n")):
            path = os.path.join(tmp, name)
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            os.chmod(path, 0o755)
        with open(PAGE, encoding="utf-8") as f:
            text = f.read().split("\n")
        # The repository's page without the rows that the evaluation has added by now.
        at = next(i for i, x in enumerate(text) if x.startswith("**The evaluation's records.**"))
        at = text.index("|---|---|---|---|---|", at) + 1
        end = next(i for i in range(at, len(text)) if not text[i].startswith("|"))
        self.head, self.tail = "\n".join(text[:at]), "\n".join(text[end:])
        self.write_page([])

    def write_page(self, rows):
        with open(self.page, "w", encoding="utf-8") as f:
            f.write("\n".join([self.head] + rows + [self.tail]))

    def read_page(self):
        with open(self.page, encoding="utf-8") as f:
            return f.read()

    def rows(self):
        text = self.read_page()
        if not (text.startswith(self.head) and text.endswith("\n" + self.tail)):
            return "the page changed outside its table"
        middle = text[len(self.head):len(text) - len(self.tail)].strip("\n")
        return middle.split("\n") if middle else []

    def run(self, world, *args, ps=""):
        state = os.path.join(self.tmp, "world.json")
        with open(state, "w", encoding="utf-8") as f:
            json.dump({"commits": world.commits, "branches": world.branches, "log": world.log,
                       "page": self.read_page()}, f)
        env = dict(os.environ, FAKE_GH=state, FAKE_PS=ps, FCP_BENCH_LOCK=self.lock,
                   PATH=self.tmp + os.pathsep + os.environ["PATH"])
        r = subprocess.run([sys.executable, "-I", "-B", TOOL] + list(args), env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        said = r.stdout.decode()
        # Blind: no push time, nor its time of day, is ever printed.
        for log in world.log.values():
            for e in log:
                expect(e["timestamp"] not in said and e["timestamp"][11:16] not in said,
                       "a push time is printed: " + said)
        return r.returncode, said

    def refused(self, what, says, world, rows=(), mode="--write", ps=""):
        self.write_page(list(rows))
        before = self.read_page()
        code, said = self.run(world, mode, self.page, ps=ps)
        expect(code == 1 and says in said and "Traceback" not in said, "%s: exit %d, %s" %
               (what, code, said.strip()))
        expect(self.read_page() == before and not os.path.exists(self.page + ".new"),
               what + ": the page changed")


def main():
    with tempfile.TemporaryDirectory() as tmp:
        b = Bench(tmp)
        w = World()
        code, said = b.run(w, "--write", b.page)
        expect(code == 0 and b.rows() == [], "no attempt yet: %d, %s" % (code, said))

        # Two sessions, a void part, and parts over more than one page of commits.
        want = [row("S1-1", *w.attempt("S1-1")), row("S2-2", *w.attempt("S2-2"))]
        code, said = b.run(w)
        expect(code == 3 and "lacks 4 pushes, in 2 rows (S1-1, S2-2)" in said and
               "within 4 h" in said, "what main's page lacks: %d, %s" % (code, said))
        code, said = b.run(w, "--write", b.page)
        expect(code == 0 and b.rows() == want, "two sessions: %d, %s\n%s" % (code, said, b.rows()))
        for k in range(3, 63):
            want.append(row("E0-%d" % k, *w.attempt("E0-%d" % k)))
        code, said = b.run(w, "--check", b.page)
        expect(code == 3 and "120 pushes, in 60 rows (E0-3, E0-4, E0-5, ..., E0-61, E0-62)" in
               said and len(b.rows()) == 2, "60 parts to add: %d, %s" % (code, said))
        code, said = b.run(w, "--write", b.page)
        expect(code == 0 and b.rows() == want and "late" not in said, "60 parts: %d, %s" %
               (code, said))
        for args in ((), ("--check", b.page), ("--write", b.page)):
            code, said = b.run(w, *args)
            expect(code == 0 and b.rows() == want and "of the 62 attempts" in said,
                   "all there: %d, %s" % (code, said))

        # An attempt cut off: its start record has a row, and its files and its settlement follow.
        start = w.push("E1", "E1-63, start record")
        code, said = b.run(w, "--write", b.page)
        expect(code == 0 and b.rows() == want + [row("E1-63", *start, "not pushed", "—")],
               "a start record alone: %d, %s\n%s" % (code, said, b.rows()[-1]))
        files = w.push("E1", "E1-63, its files (--push-record)")
        settled = w.push("E1", "E1-63, settled")
        code, said = b.run(w)
        expect(code == 3 and "2 pushes, in 2 rows (E1-63, E1-63 settled)" in said,
               "its files and settlement to add: %d, %s" % (code, said))
        code, said = b.run(w, "--write", b.page)
        want += [row("E1-63", *start, *files), row("E1-63 settled", "—", "—", *settled)]
        expect(code == 0 and b.rows() == want, "then its files and settlement: %d, %s\n%s" %
               (code, said, b.rows()[-2:]))
        # A push that failed: the start record of one attempt came with its files, and the files of
        # another with the next start record.
        alone = w.push("E1", "E1-64, its files")
        both = w.push("E1", "E1-65, start record")
        w.now += 60
        at = w.push("E1", "E1-65, its files", "E1-66, start record")
        mid = w.branches["raw/E1"][-2]
        last = w.push("E1", "E1-66, its files")
        code, said = b.run(w, "--write", b.page)
        want += [row("E1-64", "—", "—", *alone), row("E1-65", *both, mid, at[1]),
                 row("E1-66", *at, *last)]
        expect(code == 0 and b.rows() == want, "pushes that failed: %d, %s\n%s" %
               (code, said, b.rows()[-3:]))

        # Late: more than a day after the push.
        old = World()
        old.now -= 6 * 3600
        old.attempt("S1-1")
        b.write_page([])
        code, said = b.run(old)
        expect(code == 3 and "so late" in said and "within" not in said and
               "S1-1 (start record), S1-1 (its files)" in said, "late: %d, %s" % (code, said))
        code, said = b.run(old, "--write", b.page)
        expect(code == 0 and "so late" in said and len(b.rows()) == 1, "late, written: " + said)
        code, said = b.run(old)
        expect(code == 0 and "late" not in said, "late, but there: " + said)

        # What it refuses, each time leaving the page as it was.
        one = World()
        first = one.attempt("S1-1")
        good = row("S1-1", *first)
        with open(b.lock, "a+", encoding="utf-8") as f:
            fcntl.flock(f, fcntl.LOCK_EX)
            b.refused("the lock held", "the bench lock is held", one)
            b.write_page([])
            code, said = b.run(one)
            expect(code == 3, "a look while an attempt runs: %d, %s" % (code, said))
        b.refused("the launcher at work", "fcp_launch is running", one, ps="/x/bench/fcp_launch")
        b.refused("a slot at work", "fcp_slot is running", one, ps="/x/bench/fcp_slot")
        b.refused("a time changed", "not what GitHub gives", one, [good.replace("Z |", "0Z |", 1)])
        b.refused("a row twice", "two rows for S1-1", one, [good, good])
        b.refused("a row of no attempt", "no attempt for: S1-2", one,
                  [good, good.replace("S1-1", "S1-2")])
        b.refused("a commit changed", "not what GitHub gives", one,
                  [good.replace(first[2], first[0])], mode="--check")

        def worse(what, says, change):
            w = World()
            w.attempt("S1-1")
            change(w)
            b.refused(what, says, w)

        def log_of(w):
            return w.log["raw/S1"]

        worse("a forced push", "only grows",
              lambda w: log_of(w)[0].update(activity_type="force_push"))
        worse("a second creation", "its creation once",
              lambda w: log_of(w)[0].update(activity_type="branch_creation"))
        worse("a push not listed yet", "behind the branch", lambda w: log_of(w).pop(0))
        worse("a push of another commit", "which is not on it",
              lambda w: log_of(w)[0].update(after="0" * 40))
        worse("a commit by hand on top", "not the launcher's",
              lambda w: w.commits[w.branches["raw/S1"][-1]].__setitem__(0, "By hand"))
        worse("another slot's commit", "a commit of S2's",
              lambda w: w.push("S1", "S2-2, its files"))
        worse("a rehearsal's commit", "no eval attempt's",
              lambda w: w.commits[w.branches["raw/S1"][-2]].__setitem__(
                  0, "fcp_launch: rehearsal S1-1, start record"))
        worse("a number left out", "a record is lost", lambda w: w.attempt("S1-3"))
        worse("two start records", "a start record and then its files",
              lambda w: w.push("S1", "S1-1, start record"))
        worse("a branch of no slot", "is no slot's",
              lambda w: w.branches.update({"raw/S4": w.branches["raw/S1"]}))
        worse("not a time", "is not written as",
              lambda w: log_of(w)[0].update(timestamp="2026-12-27 03:04:05"))
        b.head = b.head.replace("| Attempt | Start record |", "| Attempt | Record |")
        with open(b.page, "w", encoding="utf-8") as f:
            f.write("no table\n")
        code, said = b.run(one, "--write", b.page)
        expect(code == 1 and "does not have the part" in said, "a page without the part: " + said)
        for args in (["--write"], ["--what"], ["--repo", "x"],
                     ["--check", b.page, "--write", b.page]):
            code, said = b.run(one, *args)
            expect(code == 2 and "usage" in said, "%s: %d, %s" % (args, code, said))
    for p in problems:
        print("eval_provenance_test: " + p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
