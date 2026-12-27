#!/usr/bin/env python3
"""Every report of one set of the evaluation, from the tables that fcp_read --eval wrote.

    python3 -I eval/reports.py --bin DIR [--planning FILE] [--test-a DIR] SET

SET is a set's directory: S, E or T (docs/reader.md sections 3 and 6). DIR holds model-v1's fcp_gate
and fcp_outcomes, such as build/release/analysis. The reports go into SET under the names of
docs/figures.md section 1:
- the gate for S and T, and again without N <= 64;
- the outcomes for E and T, with FILE, the planning.tsv of E0 (for E) or T0 (for T);
- for T, both again without N = 8 and without deviation 10's lengths, and the confirmation of
  test-A's G from E's directory, --test-a;
- each of these from the tables as the pre-registration is written, when fcp_read wrote them;
- each attempt's own, when it has statistics of its own.

It works out nothing itself and prints no outcome. It says what it had to leave out, and refuses to
guess: --planning may be missing only when E0 or T0 ended early, and --test-a only when E has no
tables. The reports are left in SET only if every one is made and tools/plot.py takes them all, and
none is ever written over.

Exit status: 0 done, 1 stopped, 2 a usage error.
"""

import concurrent.futures
import csv
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PLOT = os.path.join(ROOT, "tools", "plot.py")
VERSIONS = ("", "-written")
WITHOUT = ("n8", "root18")
OWN = re.compile(r"([SET][123]-[0-9]+ ?){3}")  # attempts.tsv: three sessions, so its own tables


class Stop(Exception):
    pass


def table(path):
    if not os.path.exists(path):
        raise Stop("%s is missing" % path)
    with open(path, encoding="utf-8", newline="") as f:
        rows = list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))
    if not rows or None in rows[0] or None in rows[0].values():
        raise Stop("%s is not a table with a header and rows" % path)
    return rows


def ended_early(plans):
    """Whether E0 (T0) ended early: B3m and B4 then have the key NA (docs/outcomes.md section 1)."""
    keys = {r["key"] == "NA" for r in table(plans) if r["role"] in ("b3m", "b4")}
    if len(keys) > 1:
        raise Stop("%s has B3m's and B4's plans at some lengths and NA at others" % plans)
    return keys == {True}


def wanted(d, planning, test_a, note):
    """The set's letter, and each report's name with the command that makes it."""

    def at(name):
        path = os.path.join(d, name)
        if not os.path.exists(path):
            raise Stop("%s is missing" % path)
        return path

    attempts = table(os.path.join(d, "attempts.tsv"))
    letters = {a["slot"][0] for a in attempts}
    if len(letters) != 1 or not letters <= set("SET"):
        raise Stop("%s is not the attempts of one set, S, E or T" % at("attempts.tsv"))
    letter = letters.pop()
    whole = os.path.exists(os.path.join(d, "sessions.tsv"))
    own = ["%s-%s" % (a["slot"], a["attempt"]) for a in attempts if OWN.fullmatch(a["statistics"])]
    if not whole:
        if any(a["statistics"] == "the set's" for a in attempts):
            raise Stop("%s is missing, and an attempt is one of its sessions" %
                       os.path.join(d, "sessions.tsv"))
        note("a slot ended without a session, so the set has no report, only each attempt's own")

    if letter == "S":
        if planning or test_a:
            raise Stop("--planning is for E and T, and --test-a for T")
    elif whole or own:
        early = {ended_early(at(name)) for name in
                 (["plans.tsv"] if whole else []) + [w + ".plans.tsv" for w in own]}
        if len(early) != 1:
            raise Stop("some plans tables have B3m and B4 and others do not")
        slot = letter + "0"
        if early == {True}:
            if planning:
                raise Stop("%s ended early, so there is no planning time to give" % slot)
            note(slot + " ended early, so no report has planning times")
        elif not planning:
            raise Stop("--planning is missing: %s's planning.tsv" % slot)
    if letter == "E" and test_a:
        raise Stop("--test-a is for T")

    out = {}
    plan = ["--planning", planning] if planning else []
    for v in VERSIONS if whole else ():
        if letter in "ST":
            times = os.path.join(d, "gate-times%s.tsv" % v)
            if v == "" or os.path.exists(times):
                base = ["fcp_gate", "--times", at("gate-times%s.tsv" % v), "--excluded",
                        at("excluded.tsv")]
                out["gate%s.txt" % v] = base
                out["gate%s-above-64.txt" % v] = base + ["--above-64"]
                for w in WITHOUT if letter == "T" else ():
                    out["gate%s-%s.txt" % (v, w)] = base + ["--without", w]
        if letter in "ET":
            times = os.path.join(d, "times%s.tsv" % v)
            if v == "" or os.path.exists(times):
                base = ["fcp_outcomes", "--plans", at("plans.tsv"), "--times",
                        at("times%s.tsv" % v)] + plan
                if letter == "T":
                    base += confirmation(test_a, v, note)
                out["outcomes%s.txt" % v] = base
                for w in WITHOUT if letter == "T" else ():
                    out["outcomes%s-%s.txt" % (v, w)] = base + ["--without", w]
    if whole and not any("-written" in name for name in out):
        note("no report as the pre-registration is written: sessions.tsv says why")
    for w in own:
        if letter in "ST":
            out[w + ".gate.txt"] = ["fcp_gate", "--times", at(w + ".gate-times.tsv"), "--excluded",
                                    at(w + ".excluded.tsv")]
        if letter in "ET":
            out[w + ".outcomes.txt"] = ["fcp_outcomes", "--plans", at(w + ".plans.tsv"), "--times",
                                        at(w + ".times.tsv")] + plan
    return letter, out


def confirmation(test_a, version, note):
    """fcp_outcomes's options for test-B's confirmation of test-A's G."""
    if not test_a:
        raise Stop("--test-a is missing: E's directory")
    if not os.path.exists(os.path.join(test_a, "attempts.tsv")):
        raise Stop("%s is not a set's directory" % test_a)
    plans, times = (os.path.join(test_a, n) for n in ("plans.tsv", "times%s.tsv" % version))
    if not os.path.exists(times):
        note("test-A has no times%s.tsv, so outcomes%s.txt has no confirmation of its G" %
             (version, version))
        return []
    return ["--test-a-plans", plans, "--test-a-times", times]


def make(d, bin_dir, commands):
    """Makes the reports beside links to the tables, has plot.py take them, then moves them in."""
    there = [name for name in commands if os.path.lexists(os.path.join(d, name))]
    if there:
        raise Stop("%s has %s already, and no report is written over" % (d, ", ".join(there)))

    def one(name):
        c = commands[name]
        r = subprocess.run([os.path.join(bin_dir, c[0])] + c[1:], stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, check=False)
        if r.returncode != 0 or not r.stdout:
            raise Stop("%s: %s ended with exit %d: %s" %
                       (name, c[0], r.returncode, r.stderr.decode(errors="replace").strip()))
        with open(os.path.join(work, name), "wb") as f:
            f.write(r.stdout)

    with tempfile.TemporaryDirectory(dir=d, prefix=".reports-") as tmp:
        work = os.path.join(tmp, "set")
        os.mkdir(work)
        for name in os.listdir(d):
            if name.endswith(".tsv"):
                os.symlink(os.path.abspath(os.path.join(d, name)), os.path.join(work, name))
        with concurrent.futures.ThreadPoolExecutor(min(4, os.cpu_count() or 1)) as pool:
            list(pool.map(one, commands))
        r = subprocess.run([sys.executable, "-I", "-B", PLOT, "--out", os.path.join(tmp, "figures"),
                            work], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        if r.returncode != 0:
            raise Stop("tools/plot.py does not take the reports: " +
                       r.stdout.decode(errors="replace").strip().replace(work, d))
        for name in commands:
            shutil.move(os.path.join(work, name), os.path.join(d, name))


def main(argv):
    given = {"--bin": None, "--planning": None, "--test-a": None}
    while len(argv) >= 2 and argv[0] in given and given[argv[0]] is None:
        given[argv[0]] = argv[1]
        argv = argv[2:]
    if len(argv) != 1 or argv[0].startswith("-") or given["--bin"] is None:
        print("usage: reports.py --bin DIR [--planning FILE] [--test-a DIR] SET", file=sys.stderr)
        return 2
    d = argv[0]
    notes = []
    for path in (given["--planning"], given["--test-a"], d):
        if path is not None and not os.path.exists(path):
            raise Stop("%s is missing" % path)
    letter, commands = wanted(d, given["--planning"], given["--test-a"],
                              lambda s: s in notes or notes.append(s))
    if commands:
        make(d, given["--bin"], commands)
    for n in notes:
        print("note: " + n)
    print("set %s: %d reports in %s, and tools/plot.py takes them%s" %
          (letter, len(commands), d, "".join("\n  " + name for name in sorted(commands))))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except Stop as e:
        print("reports.py: %s" % e, file=sys.stderr)
        sys.exit(1)
