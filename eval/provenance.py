#!/usr/bin/env python3
"""The rows of docs/prereg-provenance.md for the evaluation's attempts, made from GitHub.

    python3 -I eval/provenance.py                  what main's page on GitHub still lacks
    python3 -I eval/provenance.py --check PAGE     the same for a page here
    python3 -I eval/provenance.py --write PAGE     add what it lacks

docs/prereg.md section 0: within a day of each push of a start record or an attempt's files, its
commit and GitHub's time for the push are added to the page, never while an attempt runs. E0 and T0
alone have 238 parts, each with two pushes.

Everything comes from GitHub, through its command line gh: the branches raw/<slot>, their commits,
which the launcher names by attempt, and the activity log. A commit's time is that of the first push
that had it, as the launcher reads it (docs/eval.md section 4). A row already on the page must be
the one that GitHub gives. Nothing is guessed: what does not fit stops the command with its reason,
and the page is left as it was.

--write also stops while an attempt may be running on this Mac: when the bench lock is held, or a
launcher or fcp_slot runs.

Times are blind until a set opens (docs/prereg.md section 3), and two pushes give an attempt's
length. So the times go to the page, which must have them, and are never printed.

--repo OWNER/NAME reads another repository. Exit status: 0 the page has every row, 1 stopped, 2 a
usage error, 3 rows are missing.
"""

import calendar
import collections
import fcntl
import json
import os
import re
import subprocess
import sys
import time

REPO = "aa3aaa/fft-decision-tree"
PAGE = "docs/prereg-provenance.md"
PREFIX = "raw/"
SLOTS = ("S1", "S2", "S3", "E0", "E1", "E2", "E3", "T0", "T1", "T2", "T3")
# The launcher's commit messages (bench/launch.cpp, bench/settle.cpp).
SUBJECT = re.compile(r"fcp_launch: eval ([SET][0-3])-([1-9][0-9]*), "
                     r"(start record|its files|its files \(--push-record\)|settled)")
HEADING = "**The evaluation's records.**"
COLUMNS = "| Attempt | Start record | Pushed | Its files | Pushed |"
RULE = "|---|---|---|---|---|"
NONE = "—"
DAY = 24 * 3600

Push = collections.namedtuple("Push", "slot attempt kind commit pushed")


class Stop(Exception):
    pass


def gh(path):
    """GitHub's answer, as a list: gh gives one JSON array per page."""
    try:
        r = subprocess.run(["gh", "api", "--paginate", path], stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, check=False)
    except FileNotFoundError:
        raise Stop("gh, GitHub's command line, is not there") from None
    if r.returncode != 0:
        why = r.stderr.decode(errors="replace").strip().splitlines() or ["no reason given"]
        raise Stop("gh cannot read %s: %s" % (path.split("?")[0], why[-1]))
    text, out, at = r.stdout.decode(), [], 0
    decoder = json.JSONDecoder()
    while True:
        while at < len(text) and text[at].isspace():
            at += 1
        if at == len(text):
            return out
        try:
            part, at = decoder.raw_decode(text, at)
        except ValueError:
            raise Stop("GitHub's answer to %s is not JSON" % path.split("?")[0]) from None
        if not isinstance(part, list):
            raise Stop("GitHub's answer to %s is not a list" % path.split("?")[0])
        out += part


def github_page(repo):
    r = subprocess.run(["gh", "api", "-H", "Accept: application/vnd.github.raw",
                        "repos/%s/contents/%s?ref=main" % (repo, PAGE)], stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE, check=False)
    if r.returncode != 0:
        raise Stop("gh cannot read main's " + PAGE)
    return r.stdout.decode()


def seconds(stamp):
    try:
        return calendar.timegm(time.strptime(stamp, "%Y-%m-%dT%H:%M:%SZ"))
    except (TypeError, ValueError):
        raise Stop("a time in GitHub's log is not written as its times are") from None


def record_branches(repo):
    """slot -> the commit its record branch is at."""
    out = {}
    for ref in gh("repos/%s/git/matching-refs/heads/%s" % (repo, PREFIX)):
        slot = ref["ref"][len("refs/heads/" + PREFIX):]
        if slot not in SLOTS:
            raise Stop("the branch %s%s is no slot's" % (PREFIX, slot))
        out[slot] = ref["object"]["sha"]
    return out


def chain(repo, slot, head):
    """The launcher's commits on the slot's branch, oldest first, as (commit, attempt, kind)."""
    found, commit, page = [], head, 1
    while True:
        got = {c["sha"]: c for c in gh_page(repo, head, page)}
        while commit in got:
            c = got[commit]
            subject = c["commit"]["message"].split("\n")[0]
            m = SUBJECT.fullmatch(subject)
            if m is None:
                if not found:
                    raise Stop("%s%s ends with a commit that is not the launcher's" %
                               (PREFIX, slot))
                if subject.startswith("fcp_launch: "):
                    raise Stop("%s%s has a commit of the launcher's that is no eval attempt's: %s" %
                               (PREFIX, slot, commit))
                return found[::-1]
            if m.group(1) != slot:
                raise Stop("%s%s has a commit of %s's: %s" % (PREFIX, slot, m.group(1), commit))
            if len(c["parents"]) != 1:
                raise Stop("%s%s has a merge among its records: %s" % (PREFIX, slot, commit))
            found.append((commit, int(m.group(2)), m.group(3)))
            commit = c["parents"][0]["sha"]
        if not got:
            raise Stop("%s%s: GitHub's list of its commits stops at %s" % (PREFIX, slot, commit))
        page += 1


def gh_page(repo, head, page):
    """One page of the commits from head. Not --paginate: main's whole history lies below."""
    r = subprocess.run(["gh", "api", "repos/%s/commits?sha=%s&per_page=100&page=%d" %
                        (repo, head, page)], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       check=False)
    if r.returncode != 0:
        raise Stop("gh cannot read the commits from " + head)
    return json.loads(r.stdout.decode())


def pushes(repo, slot, head):
    """Every push of the slot's records, oldest first, with GitHub's time of it."""
    ref = "refs/heads/%s%s" % (PREFIX, slot)
    commits = chain(repo, slot, head)
    place = {c[0]: i for i, c in enumerate(commits)}
    log = []
    for e in gh("repos/%s/activity?per_page=100&ref=%s" % (repo, ref)):
        if e["ref"] != ref:
            raise Stop("GitHub listed %s for %s" % (e["ref"], ref))
        if e["activity_type"] not in ("push", "branch_creation"):
            raise Stop("GitHub's log has a %s of %s: a record branch only grows" %
                       (e["activity_type"], ref))
        if e["after"] not in place:
            raise Stop("GitHub's log of %s has a push of %s, which is not on it" %
                       (ref, e["after"]))
        log.append((place[e["after"]], seconds(e["timestamp"]), e["timestamp"],
                    e["activity_type"]))
    if [e[3] for e in log].count("branch_creation") != 1:
        raise Stop("GitHub's log of %s does not have its creation once" % ref)
    if max(e[0] for e in log) != len(commits) - 1:
        raise Stop("GitHub's log of %s is behind the branch: try again in a minute" % ref)
    out = []
    for i, (commit, attempt, kind) in enumerate(commits):
        first = min((e for e in log if e[0] >= i), key=lambda e: e[1])
        out.append(Push(slot, attempt, kind.split(" (")[0], commit, first[2]))
    return out


def rows_of(all_pushes):
    """attempt number (and whether it is a settlement) -> (its row, its pushes)."""
    by = {}
    for p in all_pushes:
        by.setdefault((p.attempt, p.kind == "settled"), []).append(p)
    rows = {}
    for (attempt, settled), of in sorted(by.items()):
        if len({p.slot for p in of}) != 1 or (settled and (attempt, False) not in by):
            raise Stop("attempt %d is not one slot's" % attempt)
        cells = ["%s-%d%s" % (of[0].slot, attempt, " settled" if settled else "")]
        start = [p for p in of if p.kind == "start record"]
        files = [p for p in of if p.kind != "start record"]
        if len(start) > 1 or (start and of[0] is not start[0]) or (settled and len(files) != 1):
            raise Stop("%s's pushes are not a start record and then its files" % cells[0])
        # With no push of its own, a start record came with the files (the first push failed).
        for part, no in ((start, NONE), (files, "not pushed")):
            cells += [", ".join("`%s`" % p.commit for p in part) or no,
                      ", ".join(p.pushed for p in part) or NONE]
        rows[(attempt, settled)] = ("| " + " | ".join(cells) + " |", of)
    return rows


def split_page(text):
    """The page before the table's rows, the rows, and the page after them."""
    lines = text.split("\n")
    heads = [i for i, line in enumerate(lines) if line.startswith(HEADING)]
    if len(heads) != 1:
        raise Stop("the page does not have the part %s once" % HEADING)
    at = heads[0]
    while at < len(lines) and lines[at] != COLUMNS:
        at += 1
    if lines[at + 1:at + 2] != [RULE]:
        raise Stop("the page's part %s does not have its table" % HEADING)
    end = at + 2
    while end < len(lines) and lines[end].startswith("|"):
        end += 1
    return lines[:at + 2], lines[at + 2:end], lines[end:]


def compare(have, rows):
    """The keys of the rows that the page lacks, or has from before the files were pushed."""
    names = {row.split(" | ")[0]: key for key, (row, _) in rows.items()}
    seen = {}
    for line in have:
        key = names.get(line.split(" | ")[0])
        if key is None:
            raise Stop("the page has a row that GitHub has no attempt for: " +
                       line.split(" | ")[0].strip("| "))
        if key in seen:
            raise Stop("the page has two rows for " + line.split(" | ")[0].strip("| "))
        seen[key] = line
    lacks = []
    for key, (row, _) in rows.items():
        if key not in seen:
            lacks.append(key)
        elif seen[key] != row:
            old, new = seen[key].split(" | "), row.split(" | ")
            if len(old) != 5 or old[:3] != new[:3] or old[3] != "not pushed":
                raise Stop("the page's row for %s is not what GitHub gives" % new[0].strip("| "))
            lacks.append(key)
    return lacks


def running():
    """Why an attempt may be running on this machine, or ""."""
    path = os.environ.get("FCP_BENCH_LOCK") or os.path.join(os.environ.get("HOME") or "/tmp",
                                                            ".fcp-bench.lock")
    if os.path.exists(path):
        with open(path, "a+", encoding="utf-8") as f:
            try:
                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except OSError:
                return "the bench lock is held"
    r = subprocess.run(["ps", "-axo", "comm="], stdout=subprocess.PIPE, check=True)
    names = {os.path.basename(line.strip())
             for line in r.stdout.decode(errors="replace").split("\n")}
    for name in ("fcp_slot", "fcp_launch"):
        if name in names:
            return name + " is running"
    return ""


def main(argv):
    repo, page, mode = REPO, None, "look"
    while argv:
        a = argv.pop(0)
        if a == "--repo" and argv and re.fullmatch(r"[\w.-]+/[\w.-]+", argv[0]):
            repo = argv.pop(0)
        elif a in ("--check", "--write") and mode == "look" and argv:
            mode, page = a[2:], argv.pop(0)
        else:
            print("usage: provenance.py [--check PAGE | --write PAGE] [--repo OWNER/NAME]",
                  file=sys.stderr)
            return 2
    if mode == "write":
        why = running()
        if why:
            raise Stop("%s, and no row is added while an attempt runs" % why)
    if page is None:
        text = github_page(repo)
    else:
        with open(page, encoding="utf-8") as f:
            text = f.read()
    found = []
    for slot, head in record_branches(repo).items():
        found += pushes(repo, slot, head)
    rows = rows_of(found)
    numbers = sorted(k for k, settled in rows if not settled)
    if numbers != list(range(1, len(numbers) + 1)):
        raise Stop("the attempts on GitHub are not numbered 1 to %d: a record is lost" %
                   len(numbers))
    before, have, after = split_page(text)
    lacks = compare(have, rows)
    where = page or "main's page"
    if not lacks:
        print("%s has every push of the %d attempts on GitHub" % (where, len(numbers)))
        return 0
    # What a row on the page has already is not new, so its time does not count again.
    known = "\n".join(have)
    new = [p for key in lacks for p in rows[key][1] if p.commit not in known]
    age = time.time() - min(seconds(p.pushed) for p in new)
    names = [rows[key][0].split(" | ")[0].strip("| ") for key in lacks]
    said = ", ".join(names if len(names) <= 6 else names[:3] + ["..."] + names[-2:])
    late = ["%s-%d (%s)" % (p.slot, p.attempt, p.kind) for p in new
            if time.time() - seconds(p.pushed) > DAY]
    if mode == "write":
        with open(page + ".new", "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(before + [rows[key][0] for key in sorted(rows)] + after))
        os.replace(page + ".new", page)
        print("%s: %d rows written (%s), with %d pushes" % (page, len(names), said, len(new)))
    else:
        print("%s lacks %d pushes, in %d rows (%s)" % (where, len(new), len(names), said))
        if not late:
            print("the oldest must be there within %d h" % ((DAY - age) // 3600))
    if late:
        print("more than a day old, so late (docs/prereg.md section 0): " + ", ".join(late))
    return 0 if mode == "write" else 3


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except Stop as e:
        print("provenance.py: %s" % e, file=sys.stderr)
        sys.exit(1)
