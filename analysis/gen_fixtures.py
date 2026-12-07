#!/usr/bin/env python3
"""Writes the gate's three fixtures (docs/prereg.md section 5, docs/gate.md) into results/fixture/,
deterministically from SplitMix64 seeded 'FCPFIXT1'. Synthetic data: the lengths are 10^7 + k, no
length of results/prereg/lengths.tsv, and no time in them was measured. Only +, -, * and / of
doubles, no libm call, so every platform writes the same bytes.

    python3 -I analysis/gen_fixtures.py          writes the three files
    python3 -I analysis/gen_fixtures.py --check  exit 0 if the committed files are what it writes

- gate-shared.tsv: B1'-fit_f and B2_f share every plan, so T is equal and r = 0 exactly; the twin
  differs by up to 1%. Delta = -M < 0, so the gate must fail.
- gate-planted.tsv: B1'-fit_f is slower than B2_f by a factor e^0.1 * (1 + U(-0.015, 0.015)) in
  every row, so r is within 0.015 of 0.1, and the twin within 1%: Delta is about 0.095, so the gate
  must pass. Three lengths miss a cell in one
  session and leave the gate set.
- gate-bootstrap.tsv: r and a for 150 lengths across the six classes, for fcp_gate's bootstrap
  against analysis/bootstrap.py's.
"""

import os
import sys

SEED = 0x4643504649585431  # 'FCPFIXT1'
CLASSES = ["pow2", "smooth", "coprime", "prime_smooth", "prime_rough", "large_pf"]
PER_CLASS = [10, 28, 28, 28, 28, 28]  # 150
CANDIDATES = ["b1fit_1", "b1fit_2", "b1fit_3", "b2_1", "b2_2", "b2_3", "twin"]
MASK = (1 << 64) - 1
E_TENTH = 1.1051709180756477  # e^0.1, written out so that no libm call is made
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.dirname(HERE), "results", "fixture")


class SplitMix64:
    def __init__(self, seed):
        self.state = seed & MASK

    def next(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & MASK
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK
        return z ^ (z >> 31)

    def uniform(self):
        """In [0, 1), from the top 53 bits."""
        return (self.next() >> 11) * 2.0 ** -53


def lengths():
    out = []
    k = 1
    for cls, count in zip(CLASSES, PER_CLASS):
        for _ in range(count):
            out.append((10 ** 7 + k, cls))
            k += 1
    return out


def g17(v):
    return "%.17g" % v


def times_table(rng, comment, r_of, missing=()):
    """Rows n, class, session, then the seven T: B2_f's base times, B1'-fit_f's from r_of."""
    text = comment + "\t".join(["n", "class", "session"] + CANDIDATES) + "\n"
    for n, cls in lengths():
        size = 1000.0 * (1 + 99 * rng.uniform())
        for s in range(3):
            b2 = [size * (1 + 0.05 * rng.uniform()) for _ in range(3)]
            b1 = [b2[f] * r_of(rng) for f in range(3)]
            twin = b2[0] * (1 + 0.02 * (rng.uniform() - 0.5))
            cells = [g17(v) for v in b1 + b2 + [twin]]
            if (n, s) in missing:
                cells[6] = "NA"
            text += "\t".join([str(n), cls, "S%d" % (s + 1)] + cells) + "\n"
    return text


def shared(rng):
    comment = ("# Fixture 1 (docs/prereg.md section 5): B1'-fit_f and B2_f share every plan, so\n"
               "# r = 0 and Delta = -M < 0: the gate must fail. Synthetic, from analysis/"
               "gen_fixtures.py.\n")
    return times_table(rng, comment, lambda g: 1.0)


def planted(rng):
    comment = ("# Fixture 2 (docs/prereg.md section 5): r within 0.015 of 0.1, |a| below 0.01,\n"
               "# so Delta is about 0.095: the gate must pass. Three lengths miss the twin in\n"
               "# one session. Synthetic, from analysis/gen_fixtures.py.\n")
    missing = {(10 ** 7 + 5, 0), (10 ** 7 + 60, 1), (10 ** 7 + 140, 2)}
    return times_table(rng, comment, lambda g: E_TENTH * (1 + 0.03 * (g.uniform() - 0.5)),
                       missing)


def bootstrap(rng):
    comment = ("# Fixture 3 (docs/prereg.md section 5): r and a for 150 lengths across the six\n"
               "# classes, for fcp_gate's bootstrap against analysis/bootstrap.py's. Synthetic,\n"
               "# from analysis/gen_fixtures.py.\n")
    head = ["n", "class"] + ["a_S%d" % s for s in (1, 2, 3)]
    head += ["r_S%d_%d" % (s, f) for s in (1, 2, 3) for f in (1, 2, 3)]
    text = comment + "\t".join(head) + "\n"
    for c, (n, cls) in enumerate(lengths()):
        shift = 0.02 * CLASSES.index(cls) - 0.03
        a = [0.03 * (rng.uniform() - 0.5) for _ in range(3)]
        r = []
        for s in range(3):
            for f in range(3):
                v = shift + 0.01 * f + 0.08 * (rng.uniform() - 0.5)
                if rng.uniform() < 0.05:  # a heavy tail
                    v += 0.5 * (rng.uniform() - 0.5)
                r.append(v)
        text += "\t".join([str(n), cls] + [g17(v) for v in a + r]) + "\n"
    return text


def generate():
    rng = SplitMix64(SEED)
    return {"gate-shared.tsv": shared(rng), "gate-planted.tsv": planted(rng),
            "gate-bootstrap.tsv": bootstrap(rng)}


def main(argv):
    files = generate()
    if len(argv) == 2 and argv[1] == "--check":
        bad = 0
        for name, text in files.items():
            path = os.path.join(OUT, name)
            try:
                with open(path, encoding="utf-8") as fh:
                    same = fh.read() == text
            except OSError:
                same = False
            if not same:
                print("gen_fixtures: %s is not what the generator writes" % path)
                bad += 1
        return 1 if bad else 0
    if len(argv) != 1:
        print(__doc__, file=sys.stderr)
        return 2
    for name, text in files.items():
        with open(os.path.join(OUT, name), "w", encoding="utf-8") as fh:
            fh.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
