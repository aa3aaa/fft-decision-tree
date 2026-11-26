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
"""
import os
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


def main(argv):
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    out = argv[1]
    os.makedirs(out, exist_ok=True)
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
