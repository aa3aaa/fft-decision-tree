#!/usr/bin/env python3
"""The tables of docs/architecture-notes.md, from Stage A's run of record and a release build.

  codelets  each vectorised codelet loop's instructions, the cycles they need at least on the
            published execution units, and the cycles Stage A measured (needs an arm64 library and
            llvm-objdump; the counts belong to the compiler that built it)
  sets      the stride sweeps, with the L1 lines one inner loop puts in one set
  chase     the pointer chase, with the pages it covers
  bounds    what -fbounds-safety costs, from the cells.tsv of a session over bench/bounds_plans.tsv

Nothing here times anything.

Usage: python3 -I tools/arch_notes.py codelets LIBFCP_CORE_A [OBJDUMP]
       python3 -I tools/arch_notes.py sets | chase
       python3 -I tools/arch_notes.py bounds CELLS_TSV
"""
import collections
import csv
import math
import os
import re
import subprocess
import sys

CASES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "results", "dev",
                     "stage-a-1", "cases.tsv")
LINE = 128  # bytes, and
SETS = 128  # sets: a 128 KiB L1 of 8 ways
PAGE = 16384
UNITS = {"fp": 4, "mem": 4, "load": 3, "store": 2}  # docs/architecture-notes.md, "The machine"


def cases():
    with open(CASES, encoding="utf-8") as f:
        rows = list(csv.reader((x for x in f if not x.startswith("#")), delimiter="\t"))
    return {r[0]: dict(zip(rows[0], r)) for r in rows[1:]}


def number(row, key):
    return None if row["status"] != "timed" else float(row[key])


def vector_loop(lib, objdump, name):
    """The instruction mix of the codelet's loop over contiguous blocks: its first innermost loop
    whose loads and stores are all 128 bits wide."""
    text = subprocess.run([objdump, "-d", "--no-show-raw-insn", "--disassemble-symbols=_" + name,
                           lib], capture_output=True, text=True, check=True).stdout
    ins = [(int(m[1], 16), m[2], m[3]) for m in
           (re.match(r"\s*([0-9a-f]+):\s+(\S+)\s*(.*)", x) for x in text.splitlines()) if m]
    at = {a: i for i, (a, _, _) in enumerate(ins)}
    for i, (a, op, arg) in enumerate(ins):
        m = re.search(r"0x([0-9a-f]+)", arg) if op.startswith("b.") else None
        if not m or at.get(int(m[1], 16), i) >= i:
            continue
        mix = collections.Counter()
        scalar = False
        for _, o, g in ins[at[int(m[1], 16)]:i + 1]:
            mix["all"] += 1
            if re.match(r"f(add|sub|mul|neg|mla|mls)\.2d$", o):
                mix["fp"] += 1
                mix[o[:-3]] += 1
            elif re.match(r"(ld|st)[rp]$", o):
                scalar |= not g.startswith("q")
                mix["load" if o[0] == "l" else "store"] += 2 if o[2] == "p" else 1
            elif re.match(r"ld|st|f", o):
                scalar = True
        if mix["fp"] and not scalar:
            return mix
    raise SystemExit("%s: no vector loop found in %s" % (name, lib))


def codelets(lib, objdump):
    table = cases()
    # One call of a plan of one op: chain.e3.k1 less its three elements at the L1 copy's rate.
    call = (number(table["chain.e3.k1"], "cycles_unit") -
            3 * number(table["stride.read.L1.s1"], "cycles_unit"))
    print("# one call and its op: %.1f cycles" % call)
    print("| Codelet | FP | of them `fneg` | Loads | Stores | All | Bound | Measured | Loop | "
          "Loop / bound |")
    print("|---|---|---|---|---|---|---|---|---|---|")
    for kind, suffix, label in (("notw", "none", ""), ("twin", "in", ", twiddles in")):
        for r in (2, 3, 4, 5, 7, 8):
            mix = vector_loop(lib, objdump, "fcp_dft%d_fwd_%s" % (r, suffix))
            # Two butterflies a pass.
            bound = max(mix["fp"] / UNITS["fp"], (mix["load"] + mix["store"]) / UNITS["mem"],
                        mix["load"] / UNITS["load"], mix["store"] / UNITS["store"]) / 2
            total, blocks, count = {}, {}, {}
            for b in (16, 64):
                row = table["codelet.r%d.%s.vec.L1.B%d" % (r, kind, b)]
                count[b] = int(row["n"]) // r
                blocks[b] = count[b] // b
                total[b] = number(row, "cycles_unit") * count[b] - call
            # total = blocks * per_block + count * loop, at the two block lengths.
            det = blocks[16] * count[64] - blocks[64] * count[16]
            loop = (blocks[16] * total[64] - blocks[64] * total[16]) / det
            print("| %d%s | %d | %d | %d | %d | %d | %.2f | %.2f | %.2f | %.2f |" % (
                r, label, mix["fp"], mix["fneg"], mix["load"], mix["store"], mix["all"], bound,
                (total[64] + call) / count[64], loop, loop / bound))


def lines_per_set(stride, steps):
    """The most lines of one array that one inner loop puts in one L1 set, its elements 8 bytes
    each: the array begins on a line, and the first element at any of the line's 16 places."""
    most = 0
    for first in range(16):
        lines = {(8 * (first + i * stride)) // LINE for i in range(steps)}
        most = max(most, max(collections.Counter(x % SETS for x in lines).values()))
    return most


def sets():
    """From stride 16, a line, up: there every step is on a new line."""
    table = cases()
    print("| s | steps | lines | in one set | write | read |")
    print("|---|---|---|---|---|---|")
    rows = []
    for row in table.values():
        if row["id"].startswith("stride.write.L2.") and int(row["stride"]) >= 16:
            s = int(row["stride"])
            c = int(row["n"]) // s
            read = table["stride.read.L2.s%d" % s]
            rows.append((lines_per_set(s, c), number(row, "cycles_unit"), s, c,
                         number(read, "cycles_unit")))
    for most, write, s, c, read in sorted(rows):
        print("| %d | %d | %d | %d | %.2f | %.2f |" % (s, c, 2 * c, most, write, read))


def chase():
    """From half the L1 up."""
    print("| Nodes | Size (KiB) | Pages | Cycles per step |")
    print("|---|---|---|---|")
    for row in cases().values():
        nodes = int(row["id"].split("L")[1]) if row["id"].startswith("chase.") else 0
        if nodes >= 512:
            pages = -(-nodes * 128 // PAGE)
            print("| %d | %d | %d | %.1f |" % (nodes, nodes // 8, pages,
                                               number(row, "cycles_unit")))


def bounds(path):
    """Each length's run and load, without the checks and as a ratio with them. A length with one of
    its four times missing has NA for the ratios that need it, and is left out of their means."""
    works = ("run", "run-checked", "load", "load-checked")
    times = {}
    with open(path, encoding="utf-8") as f:
        for row in csv.DictReader(f, delimiter="\t"):
            if row["id"] not in works or not row["tree"].startswith("bounds:%s " % row["id"]):
                raise SystemExit("%s: n = %s, %s is not a line of bench/bounds_plans.tsv" % (
                    path, row["n"], row["id"]))
            at = times.setdefault(int(row["n"]), {})
            if row["id"] in at:
                raise SystemExit("%s: n = %s, %s twice" % (path, row["n"], row["id"]))
            at[row["id"]] = float(row["T_ns"]) if row["status"] == "timed" else None
    if not times:
        raise SystemExit("%s: no cells" % path)
    pairs = (("run-checked", "run"), ("load-checked", "load"), ("load", "run"))
    kept = {p: [] for p in pairs}
    print("| N | Run (ns) | with checks | Load (ns) | with checks | Load / run |")
    print("|---|---|---|---|---|---|")
    for n, at in sorted(times.items()):
        ratio = {}
        for top, bottom in pairs:
            known = at.get(top) and at.get(bottom)
            ratio[top, bottom] = at[top] / at[bottom] if known else None
            if known:
                kept[top, bottom].append(ratio[top, bottom])
        cell = [("%.0f" % at[w]) if at.get(w) else "NA" for w in ("run", "load")]
        r = [("%.2f" % ratio[p]) if ratio[p] else "NA" for p in pairs]
        print("| %d | %s | %s | %s | %s | %s |" % (n, cell[0], r[0], cell[1], r[1], r[2]))
    mean = ["%.2f" % math.exp(sum(map(math.log, v)) / len(v)) if v else "NA"
            for v in kept.values()]
    print("| geometric mean | | %s | | %s | %s |" % tuple(mean))
    print("# lengths in the means: %s" % ", ".join(str(len(v)) for v in kept.values()))


def main(argv):
    if len(argv) in (3, 4) and argv[1] == "codelets":
        codelets(argv[2], argv[3] if len(argv) == 4 else "llvm-objdump")
    elif argv[1:] == ["sets"]:
        sets()
    elif argv[1:] == ["chase"]:
        chase()
    elif len(argv) == 3 and argv[1] == "bounds":
        bounds(argv[2])
    else:
        sys.exit(__doc__.split("\n\n")[-1])


if __name__ == "__main__":
    main(sys.argv)
