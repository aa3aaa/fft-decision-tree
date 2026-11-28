#!/usr/bin/env python3
"""Corpus for the differential test of the C++ Stockham lowering (tests/planner_test.cpp).

Writes, into OUT_DIR, the blobs tools/lowerings/lower_stockham.py builds, and index.tsv with one
line per blob:

    name  n  radices  inverse  in_place  tw  odd  generic_pass

radices is comma-separated ("-" for n = 1), tw is "in" or "out", odd is "inplace" or "copy", and
the flags are 0 or 1. The C++ planner, given the same arguments, must write the same bytes, except
in COMPLEX table data, where the two compute the twiddles differently and must agree to 1e-15.

The set: every 7-smooth n in [1, 512] with each of its distinct orderings (greedy largest-first,
smallest-first, primes ascending), both directions, both placements and both twiddle forms; odd
k under IN_PLACE with the COPY variant; the GENERIC variant of the twiddle-free pass; a generic
radix outside the fixed set on that pass; and a few large n.

    python3 -I tools/planner_corpus.py OUT_DIR
    python3 -I tools/planner_corpus.py --family FAMILY OUT_DIR

FAMILY is stockham (the default, the corpus above) or one of the M2 lowerings, goodthomas, rader
and bluestein, whose cases come from tools/corpus/FAMILY.py. Such a module has a function cases()
that yields (name, blob bytes, index fields): the blob is written to OUT_DIR/name.blob and
index.tsv gets the line "name<TAB>field<TAB>...", in the order cases() gives them. Each family's
C++ test reads its own columns, which its module documents.
"""
import importlib.util
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(1, os.path.join(HERE, "lowerings"))
import lower_stockham as LS  # noqa: E402


def cases():
    """(name pattern with two %d for inverse and in_place, n, radices, stockham() keywords)."""
    yield ("n1_%d%d", 1, [], None)
    for n in range(2, 513):
        if not LS.is_smooth(n):
            continue
        for name, radices in sorted(LS.orderings(n).items()):
            for tw in ("in", "out"):
                yield ("st%d_%s_%s" % (n, name, tw) + "_%d%d", n, radices, dict(tw=tw))
                if len(radices) % 2 == 1:
                    yield ("st%d_%s_%s_copy" % (n, name, tw) + "_%d%d", n, radices,
                           dict(tw=tw, odd="copy", only_in_place=True))
                yield ("st%d_%s_%s_gen" % (n, name, tw) + "_%d%d", n, radices,
                       dict(tw=tw, generic_pass=True))
    # A radix outside the fixed set, on the twiddle-free pass (first for DIT, last for DIF).
    for n, dit, dif in ((9, [9], [9]), (18, [9, 2], [2, 9]), (44, [11, 4], [4, 11]),
                        (192, [64, 3], [3, 64]), (343, [49, 7], [7, 49])):
        yield ("gen%d_in" % n + "_%d%d", n, dit, dict(tw="in"))
        yield ("gen%d_out" % n + "_%d%d", n, dif, dict(tw="out"))
    for n in (1024, 2048, 3000, 4096):
        for tw in ("in", "out"):
            yield ("large%d_%s" % (n, tw) + "_%d%d", n, LS.greedy_desc(n), dict(tw=tw))


FAMILIES = ("goodthomas", "rader", "bluestein")  # besides stockham, each in tools/corpus/
NAME_RE = re.compile(r"[A-Za-z0-9_.+-]+")


def load_family(family):
    """The module tools/corpus/<family>.py, loaded by path: only the names in FAMILIES."""
    path = os.path.join(HERE, "corpus", family + ".py")
    spec = importlib.util.spec_from_file_location("fcp_corpus_" + family, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def write_family(family, out):
    """Writes the cases of tools/corpus/<family>.py into out; returns the index.tsv lines."""
    rows, seen = [], set()
    for name, blob, fields in load_family(family).cases():
        fields = [str(f) for f in fields]
        if not NAME_RE.fullmatch(name) or name in seen:
            raise ValueError("%s corpus: bad or repeated case name %r" % (family, name))
        if any("\t" in f or "\n" in f or not f for f in fields):
            raise ValueError("%s corpus: case %s has an empty field or one with a tab or "
                             "newline" % (family, name))
        seen.add(name)
        with open(os.path.join(out, name + ".blob"), "wb") as f:
            f.write(bytes(blob))
        rows.append("\t".join([name] + fields) + "\n")
    return rows


def main(argv):
    args = argv[1:]
    family = "stockham"
    if len(args) == 3 and args[0] == "--family":
        family = args[1]
        args = args[2:]
    if len(args) != 1 or family not in ("stockham",) + FAMILIES:
        print(__doc__, file=sys.stderr)
        return 2
    out = args[0]
    os.makedirs(out, exist_ok=True)
    if family != "stockham":
        rows = write_family(family, out)
        with open(os.path.join(out, "index.tsv"), "w") as f:
            f.writelines(rows)
        print("planner corpus (%s): %d blobs in %s" % (family, len(rows), out))
        return 0
    rows = []
    for pattern, n, radices, kw in cases():
        kw = dict(kw or {})
        only_in_place = kw.pop("only_in_place", False)
        for inv in (False, True):
            for ip in (False, True):
                if only_in_place and not ip:
                    continue
                name = pattern % (inv, ip)
                b = LS.stockham(n, radices, inverse=inv, in_place=ip, **kw)
                with open(os.path.join(out, name + ".blob"), "wb") as f:
                    f.write(b.blob())
                rows.append("%s\t%d\t%s\t%d\t%d\t%s\t%s\t%d\n" % (
                    name, n, ",".join(map(str, radices)) or "-", inv, ip, kw.get("tw", "in"),
                    kw.get("odd", "inplace"), 1 if kw.get("generic_pass") else 0))
    with open(os.path.join(out, "index.tsv"), "w") as f:
        f.writelines(rows)
    print("planner corpus: %d blobs in %s" % (len(rows), out))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
