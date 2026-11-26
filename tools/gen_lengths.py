#!/usr/bin/env python3
"""Generate the pre-registered transform lengths and their train / test-A / test-B split.

The output, results/prereg/lengths.tsv, is committed and frozen by the prereg tag before anything
is timed (docs/prereg.md). The script uses only the standard library and its own PRNG
(SplitMix64) and shuffle, so the same seed gives the same file on any Python 3.

    tools/gen_lengths.py            write results/prereg/lengths.tsv
    tools/gen_lengths.py --check    exit 1 unless the committed file is, byte for byte, what this
                                    script makes, and docs/prereg.md states its SHA-256
"""

import hashlib
import os
import sys
from array import array

SEED = 0x46435050_52454731  # "FCPPREG1"
LO, HI = 8, 1 << 20
PER_CLASS = 76  # every class but pow2, which has exactly 18 members in [8, 2^20]
LABELS = ["train", "train", "testA", "testA", "testB"]  # one block of 5: 40 / 40 / 20
# The stress dev set (docs/plan.md section 4): never in train or test.
STRESS = [509, 1019, 2039, 4079, 1031, 4095, 4097, 65537]
CLASSES = ["pow2", "smooth", "coprime", "prime_smooth", "prime_rough", "large_pf"]
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "results", "prereg", "lengths.tsv")
PREREG = os.path.join(HERE, "..", "docs", "prereg.md")  # must state OUT's sha256 in backticks
MASK = (1 << 64) - 1


class SplitMix64:
    def __init__(self, seed):
        self.state = seed & MASK

    def next(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & MASK
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK
        return z ^ (z >> 31)

    def below(self, n):
        """Uniform in [0, n), by rejection (no modulo bias)."""
        limit = (1 << 64) - ((1 << 64) % n)
        while True:
            x = self.next()
            if x < limit:
                return x % n

    def shuffle(self, xs):
        """Fisher-Yates, in place."""
        for i in range(len(xs) - 1, 0, -1):
            j = self.below(i + 1)
            xs[i], xs[j] = xs[j], xs[i]


def smallest_prime_factors(n):
    spf = array("I", [0]) * (n + 1)
    for i in range(2, n + 1):
        if spf[i] == 0:
            for j in range(i, n + 1, i):
                if spf[j] == 0:
                    spf[j] = i
    return spf


def distinct_primes(n, spf):
    ps = []
    while n > 1:
        p = spf[n]
        ps.append(p)
        while n % p == 0:
            n //= p
    return ps


def classify(n, spf):
    """The six classes of docs/prereg.md, tested in this order."""
    if n & (n - 1) == 0:
        return "pow2"
    if spf[n] == n:
        return "prime_smooth" if max(distinct_primes(n - 1, spf)) <= 7 else "prime_rough"
    ps = distinct_primes(n, spf)
    if max(ps) > 7:
        return "large_pf"
    return "coprime" if len(ps) >= 3 else "smooth"


def octave(n):
    return n.bit_length() - 1  # floor(log2 n)


def pick(members, quota, rng):
    """Spread the quota evenly over the octaves that have members, then sample inside each."""
    by_oct = {}
    for n in members:
        by_oct.setdefault(octave(n), []).append(n)
    if len(members) <= quota:
        return sorted(members)
    octs = sorted(by_oct)
    want = {o: 0 for o in octs}
    left = quota
    # Round-robin one at a time, smallest octave first, skipping full octaves: even spread,
    # and an octave with too few members gives its share to the others.
    while left > 0:
        progressed = False
        for o in octs:
            if left == 0:
                break
            if want[o] < len(by_oct[o]):
                want[o] += 1
                left -= 1
                progressed = True
        if not progressed:
            break
    chosen = []
    for o in octs:
        pool = sorted(by_oct[o])
        rng.shuffle(pool)
        chosen.extend(pool[: want[o]])
    return sorted(chosen)


def split(chosen, rng):
    """Blocks of 5 consecutive lengths (by size) each get a shuffled copy of LABELS, so every
    size range is split 40 / 40 / 20; a final partial block takes the first labels of its
    shuffle."""
    out = []
    for b in range(0, len(chosen), 5):
        labels = list(LABELS)
        rng.shuffle(labels)
        for n, lab in zip(chosen[b : b + 5], labels):
            out.append((n, lab))
    return out


def generate():
    spf = smallest_prime_factors(HI)
    members = {c: [] for c in CLASSES}
    stress = set(STRESS)
    for n in range(LO, HI + 1):
        if n not in stress:
            members[classify(n, spf)].append(n)
    rng = SplitMix64(SEED)
    rows = []
    for c in CLASSES:
        quota = len(members[c]) if c == "pow2" else PER_CLASS
        for n, lab in split(pick(members[c], quota, rng), rng):
            rows.append((n, c, lab))
    for n in STRESS:
        rows.append((n, classify(n, spf), "stress"))
    rows.sort()
    lines = [
        "# Pre-registered transform lengths (docs/prereg.md). Generated by tools/gen_lengths.py;",
        "# do not edit. seed=0x%016x range=[%d, %d] per_class=%d" % (SEED, LO, HI, PER_CLASS),
        "n\tclass\tsplit\toctave",
    ]
    lines += ["%d\t%s\t%s\t%d" % (n, c, lab, octave(n)) for n, c, lab in rows]
    return "\n".join(lines) + "\n"


def main(argv):
    # Bytes throughout: text mode would turn CR and CRLF into LF on reading (so a changed file
    # could pass) and write CRLF on Windows (so the file would differ by platform).
    data = generate().encode("ascii")
    digest = hashlib.sha256(data).hexdigest()
    if argv[1:] == ["--check"]:
        try:
            with open(OUT, "rb") as f:
                committed = f.read()
            with open(PREREG, "rb") as f:
                prereg = f.read().decode("utf-8")
        except (OSError, UnicodeDecodeError) as e:
            print("gen_lengths: %s" % e, file=sys.stderr)
            return 1
        if committed != data:
            print("gen_lengths: %s differs from what tools/gen_lengths.py generates" % OUT)
            return 1
        if ("`%s`" % digest) not in prereg:
            print("gen_lengths: docs/prereg.md does not state sha256 %s" % digest)
            return 1
        print(
            "ok   results/prereg/lengths.tsv matches its generator and docs/prereg.md (sha256 %s)"
            % hashlib.sha256(committed).hexdigest()
        )
        return 0
    if argv[1:]:
        print(__doc__, file=sys.stderr)
        return 2
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "wb") as f:
        f.write(data)
    print("wrote results/prereg/lengths.tsv (sha256 %s)" % digest)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
