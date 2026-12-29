#!/usr/bin/env python3
"""Opens one set of the evaluation: docs/eval.md section 10, steps 5, 7 to 9, 11, 13, 14 and 16.

    python3 -I eval/open_set.py --bin BUILD SET

SET is S, E0, E, T0 or T. BUILD is model-v1's release build, with bench/ and analysis/ in it. Run it
in a checkout of main, whose results/eval/ it fills:
- S, E and T: fcp_read's tables, every report (eval/reports.py), what the second version of the
  statistics makes of each report (eval/recheck.py, into recheck.txt), the figures of every set
  opened so far in place of the last ones, and the README's results;
- E0 and T0: fcp_read's tables and the list of the next three slots, e-slots.tsv or t-slots.tsv,
  which fcp_launch then checks as a slot will. The checkout must be clean and on
  a commit of GitHub's main.

Everything is made in a folder beside results/eval/ and moved in at the end, so a step that fails
leaves the checkout as it was. It works out nothing, commits nothing and prints no time. BUILD must
be the build that results/prereg/builds.tsv lists, and nothing may be running on this Mac: reading a
set is heavy work, which an attempt would feel.

The reports of the frozen programs are the registered ones, whatever the second version says. So a
report that it does not agree with stops nothing: the set is opened, recheck.txt says where they
differ, and the exit status is 3.

Exit status: 0 done, 1 stopped, 2 a usage error, 3 done, but the second version does not agree.
"""

import concurrent.futures
import csv
import hashlib
import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def tool(name):
    """A tool of eval/ as a module."""
    spec = importlib.util.spec_from_file_location(name, os.path.join(ROOT, "eval", name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


provenance, reports = tool("provenance"), tool("reports")

LISTS = {"E0": ("E1", "e-slots.tsv"), "T0": ("T1", "t-slots.tsv")}
BEFORE = {"S": "", "E0": "S", "E": "S E0", "T0": "S E0 E", "T": "S E0 E T0"}
FIGURES = "figures"
RECHECK = "recheck.txt"


class Stop(Exception):
    pass


def run(stage, command, quiet=False):
    """Runs one step from the checkout, and shows what it says with the paths as they will be."""
    r = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       check=False)
    said = r.stdout.decode(errors="replace").strip().replace(stage + os.sep, "")
    name = os.path.basename(command[3] if command[0] == sys.executable else command[0])
    if r.returncode != 0:
        raise Stop("%s ended with exit %d: %s" % (name, r.returncode, said))
    for line in [] if quiet else said.split("\n"):
        if not line.startswith("fcp_read: "):  # a table's path
            print(line)


def listed_build(build):
    """Refuses a BUILD whose fcp_slot is not the first in builds.tsv, model-v1's own."""
    with open(os.path.join(ROOT, "results", "prereg", "builds.tsv"), encoding="utf-8") as f:
        want = [r["sha256"] for r in csv.DictReader(f, delimiter="\t") if r["build"] == "1"]
    path = os.path.join(build, "bench", "fcp_slot")
    if not os.path.isfile(path):
        raise Stop("%s is missing" % path)
    with open(path, "rb") as f:
        have = hashlib.sha256(f.read()).hexdigest()
    if want != [have]:
        raise Stop("%s is not the build that results/prereg/builds.tsv lists" % path)


def on_main():
    """Refuses a checkout that fcp_slotlist would refuse too, but only after the long read."""
    def git(*args):
        r = subprocess.run(["git", "-C", ROOT, *args], stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, check=False)
        return r.returncode, r.stdout.strip()

    if git("status", "--porcelain", "--untracked-files=no") != (0, b""):
        raise Stop("the checkout's tracked files have changes: commit or set them aside first")
    if git("fetch", "--quiet", "--no-tags", "origin", "main")[0] != 0:
        raise Stop("git cannot fetch origin's main")
    if git("merge-base", "--is-ancestor", "HEAD", "FETCH_HEAD")[0] != 0:
        raise Stop("the checkout's commit is not on origin's main: merge it first")


def recheck(new, planning, test_a):
    """Writes what the second version makes of every report in new, and gives those it does not
    agree with. It gets what the report's own program got."""
    _, commands = reports.wanted(new, planning, test_a, lambda note: None)

    def one(name):
        program, *args = commands[name]
        r = subprocess.run([sys.executable, "-I", "-B", os.path.join(ROOT, "eval", "recheck.py"),
                            program[len("fcp_"):], *args, "--check", os.path.join(new, name)],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        said = r.stdout.decode(errors="replace").strip().replace(new + os.sep, "")
        return r.returncode == 0, said or "recheck: %s: no answer" % name

    with concurrent.futures.ThreadPoolExecutor(min(4, os.cpu_count() or 1)) as pool:
        answers = dict(zip(commands, pool.map(one, commands)))
    with open(os.path.join(new, RECHECK), "w", encoding="utf-8", newline="\n") as f:
        f.write("# Each report against the second version of the statistics, eval/recheck.py"
                " (docs/outcomes.md section 10).\n")
        for name in sorted(answers):
            f.write("\n%s\n" % answers[name][1])
    return sorted(name for name, (agrees, _) in answers.items() if not agrees), len(answers)


def open_set(name, build, stage):
    """Makes everything in stage, laid out as the checkout is. Gives what is to be moved in, and the
    reports that the second version does not agree with."""
    at = os.path.join(stage, "results", "eval")
    new = os.path.join(at, name)
    os.makedirs(at)
    for other in BEFORE[name].split():
        os.symlink(os.path.join(ROOT, "results", "eval", other), os.path.join(at, other))

    def bench(tool, *args, quiet=False):
        run(stage, [os.path.join(build, "bench", tool), "--eval", *args], quiet)

    def python(tool, *args):
        run(stage, [sys.executable, "-I", "-B", os.path.join(ROOT, *tool.split("/")), *args])

    bench("fcp_read", name, "--out", new)
    if name in LISTS:
        slot, file = LISTS[name]
        path = os.path.join(at, file)
        choices = ["--choices", os.path.join(new, "choices.tsv")]
        if not os.path.exists(choices[1]):
            print("note: %s ended early, so the list has no B3m or B4 plan" % name)
            choices = []
        bench("fcp_slotlist", "--slot", slot, *choices, "--out", path, quiet=True)
        bench("fcp_launch", "--slot", slot, "--check-list", path)
        return ["results/eval/" + name, "results/eval/" + file], []
    more = []
    planning = os.path.join(at, name + "0", "planning.tsv")
    if os.path.exists(planning):  # without it, reports.py knows whether that is right
        more += ["--planning", planning]
    else:
        planning = None
    test_a = os.path.join(at, "E") if name == "T" else None
    if test_a:
        more += ["--test-a", test_a]
    python("eval/reports.py", "--bin", os.path.join(build, "analysis"), *more, new)
    differ, count = recheck(new, planning, test_a)
    if not differ:
        print("the second version agrees with all %d reports" % count)
    python("tools/plot.py", "--out", os.path.join(at, FIGURES),
           *(os.path.join(at, k) for k in "SET" if os.path.isdir(os.path.join(at, k))))
    shutil.copy(os.path.join(ROOT, "README.md"), stage)
    os.symlink(os.path.join(ROOT, "docs"), os.path.join(stage, "docs"))
    python("eval/readme.py", "--write", "--root", stage)
    return ["results/eval/" + name, "results/eval/" + FIGURES, "README.md"], differ


def main(argv):
    if len(argv) != 3 or argv[0] != "--bin" or argv[2] not in BEFORE:
        print("usage: open_set.py --bin BUILD S|E0|E|T0|T", file=sys.stderr)
        return 2
    build, name = os.path.abspath(argv[1]), argv[2]
    here = os.path.join(ROOT, "results", "eval")
    for other in BEFORE[name].split():
        if not os.path.isdir(os.path.join(here, other)):
            raise Stop("results/eval/%s is missing: it is opened before %s" % (other, name))
    for new in (name, LISTS.get(name, ("", ""))[1]):
        if new and os.path.lexists(os.path.join(here, new)):
            raise Stop("results/eval/%s is there already, and nothing is written over" % new)
    listed_build(build)
    if name in LISTS:
        on_main()
    busy = provenance.running()
    if busy:
        raise Stop("%s, and a set is opened only when nothing runs" % busy)
    os.makedirs(os.path.dirname(here), exist_ok=True)
    with tempfile.TemporaryDirectory(dir=os.path.dirname(here), prefix=".open-") as stage:
        made, differ = open_set(name, build, stage)
        os.makedirs(here, exist_ok=True)
        for path in made:
            to = os.path.join(ROOT, *path.split("/"))
            if path.endswith("/" + FIGURES) and os.path.isdir(to):
                os.rename(to, os.path.join(stage, "old-figures"))
            os.replace(os.path.join(stage, *path.split("/")), to)
    print("set %s is open. In one commit: %s" % (name, " ".join(made)))
    if differ:
        print("WARNING: the second version does not agree with %s: results/eval/%s/%s says where. "
              "Find out why before you believe either." % (", ".join(differ), name, RECHECK))
    return 3 if differ else 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except (Stop, provenance.Stop, reports.Stop, OSError, KeyError) as e:
        print("open_set.py: %s" % e, file=sys.stderr)
        sys.exit(1)
