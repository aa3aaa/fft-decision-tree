#!/usr/bin/env python3
"""The M4 gate's bootstrap (docs/prereg.md section 5), written separately from fcp_gate
(analysis/gate.cpp) in stdlib Python, so that CI can hold the one to the other (fixture 3,
docs/gate.md).

    python3 -I analysis/bootstrap.py --ra FILE
        prints, for each session and fit, the 500th, 9,501st, 250th and 9,751st replicate values
        of Delta, as fcp_gate --ra prints them;
    python3 -I analysis/bootstrap.py --check FCP_GATE FILE
        runs FCP_GATE --ra FILE and checks that every value matches this one's to a relative
        1e-12. Exit 0 if so, 1 if not, 2 on a usage or input error.

Every mean is a sum in the order the rows or draws come, divided by their number, as in gate.cpp.
"""

import subprocess
import sys

SEED = 0x4643504253545231  # 'FCPBSTR1'
REPLICATES = 10000
CLASSES = ["pow2", "smooth", "coprime", "prime_smooth", "prime_rough", "large_pf"]
SESSIONS = 3
FITS = 3
MASK = (1 << 64) - 1


class SplitMix64:
    """As tools/gen_lengths.py and ref/rng.hpp have it."""

    def __init__(self, seed):
        self.state = seed & MASK

    def next(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & MASK
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK
        return z ^ (z >> 31)

    def below(self, n):
        rem = (1 << 64) % n
        while True:
            x = self.next()
            if x < (1 << 64) - rem:
                return x % n


def header():
    h = ["n", "class"] + ["a_S%d" % s for s in range(1, SESSIONS + 1)]
    for s in range(1, SESSIONS + 1):
        for f in range(1, FITS + 1):
            h.append("r_S%d_%d" % (s, f))
    return h


def read_ra(path):
    """Rows (n, class, a[s], r[s][f]) of the r and a table."""
    rows = []
    seen = False
    with open(path, encoding="utf-8") as fh:
        for number, line in enumerate(fh, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            fields = line.split("\t")
            if not seen:
                if fields != header():
                    raise ValueError("line %d: not the table's header" % number)
                seen = True
                continue
            if len(fields) != len(header()):
                raise ValueError("line %d: %d columns" % (number, len(fields)))
            if fields[1] not in CLASSES:
                raise ValueError("line %d: class %s" % (number, fields[1]))
            values = [float(v) for v in fields[2:]]
            a = values[:SESSIONS]
            r = [values[SESSIONS + s * FITS:SESSIONS + (s + 1) * FITS] for s in range(SESSIONS)]
            rows.append((int(fields[0]), fields[1], a, r))
    if not seen:
        raise ValueError("no header")
    if len({row[0] for row in rows}) != len(rows):
        raise ValueError("a length twice")
    return rows


def quantiles(rows, replicates=REPLICATES):
    """[(session, fit, lower, upper, two_lo, two_hi)] for the bootstrap of Delta."""
    by_class = [sorted((row for row in rows if row[1] == c), key=lambda row: row[0])
                for c in CLASSES]
    rng = SplitMix64(SEED)
    values = [[[] for _ in range(FITS)] for _ in range(SESSIONS)]
    for _ in range(replicates):
        sample = []
        for members in by_class:
            nc = len(members)
            for _ in range(nc):
                sample.append(members[rng.below(nc)])
        count = float(len(sample))
        for s in range(SESSIONS):
            total = 0.0
            for row in sample:
                total += abs(row[2][s])
            m = total / count
            for f in range(FITS):
                total = 0.0
                for row in sample:
                    total += row[3][s][f]
                values[s][f].append(total / count - m)
    k = replicates
    out = []
    for s in range(SESSIONS):
        for f in range(FITS):
            v = sorted(values[s][f])
            out.append(("S%d" % (s + 1), f + 1, v[k // 20 - 1], v[19 * k // 20], v[k // 40 - 1],
                        v[39 * k // 40]))
    return out


def lines(qs):
    return "".join("%s %d %.17g %.17g %.17g %.17g\n" % q for q in qs)


def close(x, y):
    return abs(x - y) <= 1e-12 * max(abs(x), abs(y))


def check(binary, path):
    ours = quantiles(read_ra(path))
    theirs = subprocess.run([binary, "--ra", path], check=True, capture_output=True,
                            text=True).stdout.split("\n")
    theirs = [t.split() for t in theirs if t]
    if len(theirs) != len(ours):
        print("bootstrap: fcp_gate gave %d lines, not %d" % (len(theirs), len(ours)))
        return 1
    bad = 0
    for q, t in zip(ours, theirs):
        if t[0] != q[0] or int(t[1]) != q[1]:
            print("bootstrap: line order differs: %s %s" % (t[0], t[1]))
            return 1
        for name, x, y in zip(["lower", "upper", "two_lo", "two_hi"], q[2:],
                              [float(v) for v in t[2:]]):
            if not close(x, y):
                print("bootstrap: %s fit %d %s: python %.17g, fcp_gate %.17g" % (q[0], q[1], name,
                                                                                  x, y))
                bad += 1
    if bad:
        return 1
    print("bootstrap: fcp_gate matches the Python bootstrap on %d values" % (4 * len(ours)))
    return 0


def main(argv):
    try:
        if len(argv) == 3 and argv[1] == "--ra":
            sys.stdout.write(lines(quantiles(read_ra(argv[2]))))
            return 0
        if len(argv) == 4 and argv[1] == "--check":
            return check(argv[2], argv[3])
    except (OSError, ValueError, subprocess.CalledProcessError) as e:
        print("bootstrap: %s" % e, file=sys.stderr)
        return 2
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
