#!/usr/bin/env python3
"""Check that what README.md and docs/ point at is there.

    tools/check_docs.py              check README.md and every docs/**/*.md that git tracks
    tools/check_docs.py --selftest   a control that must pass, and planted faults that must not

Four kinds of reference are checked against the files that git tracks. So a file that is only in
this working tree does not count, nor does a name whose case is wrong on a Mac's disk.

- link: the target of a relative link is a file or a directory.
- anchor: the part after # is the anchor that GitHub gives to a heading of that document.
- section: "§N" after the name of a document, as in "[eval.md](eval.md) §4", "`docs/eval.md` §4 and
  §5" or "eval.md §4", is the number of a heading there.
- path: a name in backticks, or a word of a command in backticks or in a fenced block, that starts
  with a directory of the repository, or that is in backticks and ends like a source file
  (SOURCE), is there. A source file may be named without its first directories, as `load.c`. A name
  with * or a placeholder, as <K>, must match something.

It does not check links to other sites, a "§N" that has no document's name before it, the bare names
of tables that a run writes (`cells.tsv`), or whether what a document says is true.
"""

import fnmatch
import os
import re
import subprocess
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
SOURCE = (".c", ".h", ".inc", ".cpp", ".hpp", ".py", ".sh", ".md", ".yml", ".txt.in")

# Names that are right though git tracks no such file: (the document that may use it, or a pattern,
# the name as it writes it, why). A name that ends in / covers what is below it. An entry that no
# document names any more is an error, so the list cannot outlive its reasons. One whose file has come
# since is not: a run's files come and go with the branch.
EXCEPTIONS = [
    ("docs/*.md", "results/raw/", "an attempt's records, on `main` once its set may be read"),
    ("docs/*.md", "results/eval/", "the evaluation's reports, made once a set may be read"),
    ("docs/figures.md", "tables.md", "tools/plot.py writes it"),
    ("docs/figures.md", "claims-SET.md", "tools/plot.py writes one for each set"),
    ("docs/prereg.md", "bench/micro", "frozen text, older than what it names: bench/micro.cpp"),
    ("docs/prereg-deviations.md", "tests/accuracy_test.cpp", "entry 1 is about that file"),
]

FENCE = re.compile(r"^ *(```+|~~~+).*?^ *\1 *$", re.M | re.S)
CODE = re.compile(r"(?<!`)(`+)(?!`)((?:(?!\n[ \t]*\n).)+?)(?<!`)\1(?!`)", re.S)
LINK = re.compile(r"\[(?:[^\[\]]|\[[^\[\]]*\])*\]\(\s*<?([^()\s<>]*)>?(?:\s+\"[^\"]*\")?\s*\)")
HEADING = re.compile(r"^ {0,3}#{1,6}[ \t]+(.*?)[ \t]*#*[ \t]*$", re.M)
SECTION = r"§(\d+(?:\.\d+)*)"
SECTIONS = re.compile(
    r"([\w.\-/]+\.md)(?:#[\w\-]*)?[`)\]]*,?\s+"  # the name, as a link, in backticks or plain
    r"(" + SECTION + r"(?:(?:,|,? and|,? or| to|–|-)\s*" + SECTION + r")*)"
)


def blank(text, pattern):
    """The text with each match turned into spaces, so that offsets still give the line."""
    return pattern.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), text)


def slug(heading):
    """The anchor GitHub gives a heading: its text in small letters, without punctuation."""
    text = LINK.sub(lambda m: m.group(0)[1 : m.group(0).index("](")], heading)
    text = re.sub(r"[^\w\- ]", "", text.replace("`", "").replace("*", "").lower())
    return text.replace(" ", "-")


class Document:
    def __init__(self, text):
        self.text = text
        self.unfenced = blank(text, FENCE)
        self.prose = blank(self.unfenced, CODE)
        self.anchors, self.sections, seen = set(), set(), {}
        for m in HEADING.finditer(self.unfenced):
            base = slug(m.group(1))
            count = seen.get(base, 0)
            seen[base] = count + 1
            self.anchors.add("%s-%d" % (base, count) if count else base)
            number = re.match(r"§?(\d+(?:\.\d+)*)\.?(?:\s|$)", m.group(1))
            if number:
                self.sections.add(number.group(1))


class Tree:
    """The files git tracks, and the directories they are in."""

    def __init__(self, files):
        self.files = set(files)
        self.dirs = set()
        for path in files:
            while "/" in path:
                path = path.rpartition("/")[0]
                self.dirs.add(path)
        self.top = {d for d in self.dirs if "/" not in d}

    def has(self, path):
        path = path.rstrip("/")
        if "*" in path:
            return any(fnmatch.fnmatchcase(p, path) for p in self.files | self.dirs)
        return path in self.files or path in self.dirs

    def ending_with(self, name):
        """The tracked files whose path ends with this one, by whole components."""
        if "*" in name:
            return [p for p in self.files if fnmatch.fnmatchcase("/" + p, "*/" + name)]
        return [p for p in self.files if ("/" + p).endswith("/" + name)]


def resolve(doc, target):
    """The path that a link in doc leads to; None when it leaves the repository."""
    path = os.path.normpath(os.path.join(os.path.dirname(doc), target))
    return None if path.startswith("..") else path


def braces(word):
    """`a/{b,c}.d` as a/b.d and a/c.d."""
    m = re.search(r"\{([^{}]*,[^{}]*)\}", word)
    if not m:
        return [word]
    before, after = word[: m.start()], word[m.end() :]
    return [w for part in m.group(1).split(",") for w in braces(before + part + after)]


def named_paths(document):
    """(offset, word, whether it is all of its backticks) for each word of code."""
    found = []
    for m in FENCE.finditer(document.text):
        for w in re.finditer(r"\S+", m.group(0)):
            found.append((m.start() + w.start(), w.group(0), False))
    for m in CODE.finditer(document.unfenced):
        words = list(re.finditer(r"\S+", m.group(2)))
        for w in words:
            found.append((m.start(2) + w.start(), w.group(0), len(words) == 1))
    return found


def check(texts, files, exceptions):
    """The faults in the documents `texts` (path to text), when git tracks `files`."""
    tree = Tree(files)
    documents = {path: Document(text) for path, text in texts.items()}
    faults, used = [], set()

    def fault(doc, offset, kind, text):
        line = documents[doc].text.count("\n", 0, offset) + 1
        faults.append((doc, line, kind, text))

    def excepted(doc, word):
        hit = False
        for i, (who, name, _) in enumerate(exceptions):
            same = word == name or (name.endswith("/") and (word + "/").startswith(name))
            if same and fnmatch.fnmatchcase(doc, who):
                used.add(i)
                hit = True
        return hit

    for doc, d in documents.items():
        for m in LINK.finditer(d.prose):
            # The prose has blanks for code, and a target may not hold any.
            target, _, anchor = m.group(1).partition("#")
            if re.match(r"[a-z][a-z0-9+.\-]*:", target):
                continue
            path = resolve(doc, target) if target else doc
            if path is None or not tree.has(path):
                fault(doc, m.start(1), "link", "no file %s" % target)
            elif anchor and path not in documents:
                fault(doc, m.start(1), "anchor", "the headings of %s are not read" % target)
            elif anchor and anchor not in documents[path].anchors:
                fault(doc, m.start(1), "anchor", "no heading #%s in %s" % (anchor, path))

        for m in SECTIONS.finditer(d.unfenced):
            near, root = resolve(doc, m.group(1)), os.path.normpath(m.group(1))
            path = near if near in documents else root if root in documents else None
            if path is None:
                ends = [p for p in tree.ending_with(m.group(1)) if p in documents]
                path = ends[0] if len(ends) == 1 else None
            if path is None:
                known = excepted(doc, m.group(1))
                if not (near and tree.has(near)) and not known:
                    text = "%s: no such document, or more than one" % m.group(1)
                    fault(doc, m.start(1), "section", text)
                continue
            for number in re.findall(SECTION, m.group(2)):
                if number not in documents[path].sections:
                    fault(doc, m.start(2), "section", "no §%s in %s" % (number, path))

        for offset, word, alone in named_paths(d):
            word = word.strip("\"',;:()[]")
            for name in braces(word):
                name = re.sub(r"<[^<>]*>", "*", re.sub(r"^\./|:\d+$", "", name))
                in_tree = name.partition("/")[0] in tree.top and "/" in name
                source = alone and name.endswith(SOURCE) and name[0] not in ".~/*"
                if not in_tree and not source:
                    continue
                known = excepted(doc, name)
                if tree.has(name) or tree.has(resolve(doc, name) or name):
                    continue
                if source and tree.ending_with(name):
                    continue
                if not known:
                    fault(doc, offset, "path", "no file %s" % name)

    for i, (who, name, _) in enumerate(exceptions):
        if i not in used:
            text = "%s is not named by %s any more" % (name, who)
            faults.append(("tools/check_docs.py", 0, "exception", text))
    return faults


def tracked():
    git = subprocess.run(["git", "ls-files", "-z"], cwd=ROOT, stdout=subprocess.PIPE, check=True)
    return [p for p in git.stdout.decode().split("\0") if p]


def is_document(path):
    return path == "README.md" or (path.startswith("docs/") and path.endswith(".md"))


# The self-test: a small repository that passes, and one planted fault after another in it.
TEST_FILES = [
    "README.md",
    "docs/a.md",
    "docs/sub/b.md",
    "core/load.c",
    "results/dev/run-1/cells.tsv",
]
TEST_TEXTS = {
    "README.md": """# Top

See [a](docs/a.md) §2 and §2.1, [here](#top) and [b's `x`](docs/sub/b.md#two-words-1).
`core/load.c`, `load.c`, `core/*.c`, `docs/{a,sub/b}.md` and `results/dev/run-<K>/`;
[far](https://x.org/#y).

```
python3 core/load.c out/new.py [no link](gone.md)
```
""",
    "docs/a.md": """# A

## 1. One

## 2. Two

### 2.1 Three

In [b](sub/b.md), `docs/a.md` §1, b.md
§3. `cells.tsv` and `[no link](gone.md)`.
""",
    "docs/sub/b.md": """## Two words

## Two: `words`

## 3. C

Up to [a](../a.md) and [the core](../../core).
""",
}
TEST_EXCEPTIONS = [("docs/*.md", "results/raw/", "made later")]
TEST_FAULTS = [
    # (what is planted, the document, its text, the kinds of fault it must give)
    ("a link to a file that is not there", "docs/a.md", "[x](gone.md)", ["link"]),
    ("a link that is right from the root only", "docs/a.md", "[x](docs/sub/b.md)", ["link"]),
    ("a link in another case", "docs/a.md", "[x](sub/B.md)", ["link"]),
    ("a link out of the repository", "README.md", "[x](../other/a.md)", ["link"]),
    ("an anchor with no heading", "README.md", "[x](docs/a.md#four)", ["anchor"]),
    ("an anchor with no heading in its own document", "docs/a.md", "[x](#four)", ["anchor"]),
    ("an anchor one past the last such", "docs/a.md", "[x](sub/b.md#two-words-2)", ["anchor"]),
    ("a section that is not there, beside a link", "README.md", "[a](docs/a.md) §4", ["section"]),
    ("the second section of a pair", "README.md", "[a](docs/a.md) §1 and §4", ["section"]),
    ("a section on the next line", "README.md", "[a](docs/a.md)\n§2.2", ["section"]),
    ("a section beside a name in backticks", "README.md", "`docs/a.md` §4", ["section"]),
    ("a section of a document that is not there", "docs/a.md", "gone.md §1", ["section"]),
    ("a path in backticks", "docs/a.md", "`core/gone.c`", ["path"]),
    ("a source file without its directory", "docs/a.md", "`gone.c`", ["path"]),
    ("a path in a command", "docs/a.md", "`python3 core/gone.c x`", ["path"]),
    ("a path in a fenced block", "docs/a.md", "```\npython3 core/gone.c\n```", ["path"]),
    ("a pattern that matches nothing", "docs/a.md", "`core/exec.*`", ["path"]),
    ("a placeholder that matches nothing", "docs/a.md", "`results/dev/walk-<K>/`", ["path"]),
    ("one of two names in braces", "docs/a.md", "`core/load.{c,h}`", ["path"]),
    ("an exception of another document", "README.md", "`results/raw/S1-1/`", ["path"]),
]


def selftest():
    def kinds(texts, exceptions, files=TEST_FILES):
        return [f[2] for f in check(texts, files, exceptions)]

    def planted(doc, text):
        return dict(TEST_TEXTS, **{doc: TEST_TEXTS[doc] + "\n" + text + "\n"})

    excepted = planted("docs/a.md", "`results/raw/S1-1/`")
    come = TEST_FILES + ["results/raw/S1-1/void.tsv"]
    cases = [
        ("control: every reference is right", kinds(TEST_TEXTS, []), []),
        ("control: a path that is an exception", kinds(excepted, TEST_EXCEPTIONS), []),
        ("control: an exception whose file has come", kinds(excepted, TEST_EXCEPTIONS, come), []),
        ("an exception that no document uses", kinds(TEST_TEXTS, TEST_EXCEPTIONS), ["exception"]),
    ]
    for name, doc, text, want in TEST_FAULTS:
        texts = planted(doc, text)
        texts["docs/a.md"] += "\n`results/raw/`\n"  # the exception is in use, whatever is planted
        cases.append((name, kinds(texts, TEST_EXCEPTIONS), want))
    bad = 0
    for name, got, want in cases:
        if got != want:
            print("FAIL %s: %s, not %s" % (name, got or "no fault", want or "none"))
            bad += 1
    if bad:
        return 1
    print("ok   check_docs: %d self-tests" % len(cases))
    return 0


def main(argv):
    if argv[1:] == ["--selftest"]:
        return selftest()
    if argv[1:]:
        print(__doc__, file=sys.stderr)
        return 2
    files = tracked()
    texts = {}
    for path in filter(is_document, files):
        with open(os.path.join(ROOT, path), encoding="utf-8") as f:
            texts[path] = f.read()
    faults = check(texts, files, EXCEPTIONS)
    for doc, line, kind, text in sorted(faults):
        print("%s:%d: %s: %s" % (doc, line, kind, text))
    if faults:
        print("check_docs: %d faults" % len(faults))
        return 1
    print("ok   the references in %d documents" % len(texts))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
