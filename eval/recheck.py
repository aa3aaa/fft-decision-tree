#!/usr/bin/env python3
"""The outcomes of docs/prereg.md sections 5 and 6, worked out a second time.

    python3 -I -B eval/recheck.py gate --times FILE [--excluded FILE] [OPTIONS] [--check REPORT]
    python3 -I -B eval/recheck.py outcomes --plans FILE --times FILE [--planning FILE]
        [--test-a-plans FILE --test-a-times FILE] [OPTIONS] [--check REPORT]

OPTIONS are fcp_gate's and fcp_outcomes's own: --above-64 (the gate), --without n8|root18 (test-B),
--replicates K. This was written from the pre-registration and docs/, before its author had read
analysis/gate.cpp or analysis/outcomes.cpp, so that a mistake in one shows against the other.

It takes the tables that fcp_read writes and prints every outcome, one a line. With --check it
compares them with REPORT, the text that fcp_gate or fcp_outcomes printed for the same tables and
options, and stops at the first difference.

Exit status: 0 done, and with --check the two agree; 1 they differ; 2 a usage error or an input
that is not what docs/reader.md section 3 says.
"""

import math
import sys
from fractions import Fraction

CLASSES = ["pow2", "smooth", "coprime", "prime_smooth", "prime_rough", "large_pf"]
SPLIT_CLASSES = ["prime_smooth", "prime_rough", "large_pf"]
PLANNERS = ["b0", "b1", "b1prime", "b1fit_1", "b1fit_2", "b1fit_3", "b2_1", "b2_2", "b2_3",
            "b2minus", "b3m", "b4"]
AUDIT = ["audit_%02d" % k for k in range(64)]
GATE = ["b1fit_1", "b1fit_2", "b1fit_3", "b2_1", "b2_2", "b2_3", "twin"]
CLAIMS = ["b1fit_1", "b2minus", "b3m", "vdsp"]  # each against b2_1
PAIRS = [("b2_1", "b0"), ("b2_1", "b1"), ("b2_1", "b1prime"), ("b2_1", "b1fit_1"),
         ("b2_1", "b2minus"), ("b2_1", "vdsp"), ("b3m", "b2_1"), ("b4", "b2_1"),
         ("b4_own", "b2_1")]
WAYS = ["measured", "less_spins", "less_waits"]
BANDS = [(8, 1 << 8), (1 << 8, 1 << 12), (1 << 12, 1 << 16), (1 << 16, (1 << 20) + 1)]
# Deviation 10: the test-B lengths whose root candidates E0 times.
ROOT18 = {28, 50, 52, 84, 112, 120, 320, 504, 875, 1152, 3375, 4096, 9450, 32768, 122472, 122880,
          229376, 262144}
ROUNDS = 31
SEED = 0x4643504253545231  # 'FCPBSTR1'
SEED_DIFFERENCE = 0x4643504253545232  # 'FCPBSTR2'
MASK = (1 << 64) - 1
INF = math.inf
ALPHA = Fraction(1, 20)


class Refused(Exception):
    """An input that cannot be read as the table it should be."""


# ---- The tables

def rows_of(path, header):
    """The rows of a tab-separated table as dicts; its first line that is no comment is HEADER."""
    out, seen = [], False
    with open(path, encoding="utf-8") as fh:
        for number, line in enumerate(fh, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            fields = line.split("\t")
            if not seen:
                if fields != header:
                    raise Refused("%s: line %d is not the header %s" % (path, number, header[:6]))
                seen = True
                continue
            if len(fields) != len(header):
                raise Refused("%s: line %d has %d columns" % (path, number, len(fields)))
            out.append(dict(zip(header, fields)))
    if not seen:
        raise Refused("%s: no header" % path)
    return out


def positive(text, what):
    value = float(text)
    if not (0 < value < INF):
        raise Refused("%s: %s" % (what, text))
    return value


class Length:
    """What the tables say of one N."""

    def __init__(self, n, cls):
        if cls not in CLASSES:
            raise Refused("n %d: class %s" % (n, cls))
        self.n, self.cls = n, cls
        self.key = {}        # role -> the key of its plan
        self.order = {}      # key -> its place among n's plans, by bytes
        self.predicted = {}  # key -> B2_1's prediction, ns
        self.rounds = {}     # (key, s) -> the 31 times of a cell that is not missing
        self.lt = {}         # (key, s) -> ln T
        self.planning = {}   # role -> its planning time each of the three WAYS, ns

    def plan(self, role):
        """The key that times a role's plan, or None."""
        role = "b4" if role == "b4_own" else role
        if role in ("twin", "vdsp"):
            return role
        key = self.key.get(role, "-")
        return None if key in ("-", "NA") else key

    def there(self, key):
        """Present in all three sessions."""
        return key is not None and all((key, s) in self.lt for s in range(3))

    def has(self, *roles):
        return all(self.there(self.plan(role)) for role in roles)

    def ln_t(self, role, s):
        return self.lt[self.plan(role), s]


def set_cell(length, key, s, times):
    length.rounds[key, s] = times
    length.lt[key, s] = math.log(sorted(times)[ROUNDS // 2])


def session_of(text, letters, seen):
    """0 to 2, for E1 to E3 or T1 to T3 (S1 to S3): one letter in a table."""
    if len(text) != 2 or text[0] not in letters or text[1] not in "123":
        raise Refused("session %s" % text)
    seen.add(text[0])
    if len(seen) > 1:
        raise Refused("sessions of two sets in one table")
    return int(text[1]) - 1


def read_set(plans, times, planning=None):
    """(letter, whether E0 or T0 ended early, {n: Length}) of the outcomes' tables."""
    lengths, early = {}, set()
    for row in rows_of(plans, ["n", "class", "role", "key", "order", "predicted"]):
        n, role, key = int(row["n"]), row["role"], row["key"]
        if role not in PLANNERS and role not in AUDIT:
            raise Refused("n %d: role %s" % (n, role))
        at = lengths.setdefault(n, Length(n, row["class"]))
        if at.cls != row["class"] or role in at.key:
            raise Refused("n %d: %s twice, or two classes" % (n, role))
        at.key[role] = key
        if role in ("b3m", "b4"):
            early.add(key == "NA")
        if key in ("-", "NA"):
            continue
        order = int(row["order"])
        if at.order.setdefault(key, order) != order:
            raise Refused("n %d: two orders of one plan" % n)
        if row["predicted"] != "NA":
            at.predicted[key] = positive(row["predicted"], "n %d: predicted" % n)
    if len(early) == 2:
        raise Refused("b3m and b4 are NA at some lengths only")
    letter = set()
    header = ["n", "session", "key"] + ["t%02d" % r for r in range(1, ROUNDS + 1)]
    seen = set()
    for row in rows_of(times, header):
        n, key = int(row["n"]), row["key"]
        s = session_of(row["session"], "ET", letter)
        if n not in lengths:
            raise Refused("n %d has times and no plans" % n)
        at = lengths[n]
        if (n, key, s) in seen or key not in at.order and key not in ("twin", "vdsp"):
            raise Refused("n %d: a cell twice, or a key without a plan: %s" % (n, key))
        seen.add((n, key, s))
        cell = [row[h] for h in header[3:]]
        if all(t == "NA" for t in cell):
            continue
        set_cell(at, key, s, [positive(t, "n %d: a time" % n) for t in cell])
    for row in rows_of(planning, ["n", "class", "role", "sha256", "measured_ns", "spins",
                                  "less_spins_ns", "wait_ms", "less_waits_ns", "note"]) \
            if planning else []:
        n, role = int(row["n"]), row["role"]
        if role not in PLANNERS and role not in ("b4_own", "vdsp"):
            raise Refused("planning time of %s" % role)
        if n not in lengths or role in lengths[n].planning:
            raise Refused("n %d: planning time of %s twice, or no plans" % (n, role))
        at = lengths[n]
        if role != "vdsp" and row["sha256"] != at.key.get("b4" if role == "b4_own" else role, "-"):
            raise Refused("n %d: %s planned another plan" % (n, role))
        if row["measured_ns"] != "NA":
            at.planning[role] = [positive(row[w + "_ns"], "n %d: planning" % n) for w in WAYS]
    if not letter:
        raise Refused("%s: no times" % times)
    return letter.pop(), True in early, lengths


def read_gate(times, excluded=None):
    """(letter, {n: Length}, {n: reason}) of the gate's tables."""
    lengths, letter, seen = {}, set(), set()
    for row in rows_of(times, ["n", "class", "session"] + GATE):
        n, s = int(row["n"]), session_of(row["session"], "ST", letter)
        at = lengths.setdefault(n, Length(n, row["class"]))
        if at.cls != row["class"] or (n, s) in seen:
            raise Refused("n %d: a session twice, or two classes" % n)
        seen.add((n, s))
        for role in GATE:
            at.key[role] = role
            if row[role] != "NA":
                at.lt[role, s] = math.log(positive(row[role], "n %d: %s" % (n, role)))
    out = {}
    for row in rows_of(excluded, ["n", "reason"]) if excluded else []:
        out[int(row["n"])] = row["reason"]
    return letter.pop() if letter else "S", lengths, out


# ---- Small statistics

def rank(values, percent):
    """The ceil(percent/100 * n)-th smallest, worked out in whole numbers."""
    return sorted(values)[(percent * len(values) + 99) // 100 - 1]


def spread(values):
    """Median and IQR by that rule."""
    return rank(values, 50), rank(values, 25), rank(values, 75)


def mean(values):
    total = 0.0  # not sum(): from Python 3.12 on it corrects its rounding, and C++ does not
    for v in values:
        total += v
    return total / len(values)


def tau_b(x, y):
    """Kendall's tau_b, or None when one side is constant."""
    up = down = tied_x = tied_y = 0
    for i, (xi, yi) in enumerate(zip(x, y)):
        for xj, yj in zip(x[:i], y[:i]):
            dx, dy = (xi > xj) - (xi < xj), (yi > yj) - (yi < yj)
            tied_x += dx == 0
            tied_y += dy == 0
            up += dx * dy > 0
            down += dx * dy < 0
    pairs = len(x) * (len(x) - 1) // 2
    if tied_x == pairs or tied_y == pairs:
        return None
    return (up - down) / math.sqrt((pairs - tied_x) * (pairs - tied_y))


def sign_p(positive_count, negative_count):
    """The two-sided exact sign test, as a fraction."""
    m = positive_count + negative_count
    tail = sum(math.comb(m, k) for k in range(min(positive_count, negative_count) + 1))
    return min(Fraction(1), Fraction(2 * tail, 1 << m))


def null_firing(m):
    """The chance under the null that sign_p < 0.05 with m non-zero rounds."""
    return Fraction(sum(math.comb(m, k) for k in range(m + 1) if sign_p(k, m - k) < ALPHA), 1 << m)


def binomial_tail(n, p, x):
    """P(Bin(n, p) >= x), exactly."""
    return sum((math.comb(n, k) * p**k * (1 - p)**(n - k) for k in range(x, n + 1)), Fraction(0))


def holm(ps):
    """Holm's adjusted p-values, in the order given."""
    out, worst = [None] * len(ps), Fraction(0)
    for i, at in enumerate(sorted(range(len(ps)), key=lambda k: ps[k])):
        worst = max(worst, min(Fraction(1), ps[at] * (len(ps) - i)))
        out[at] = worst
    return out


def largest_prime_factor(n):
    best, p = 1, 2
    while p * p <= n:
        while n % p == 0:
            best, n = p, n // p
        p += 1
    return max(best, n)


# ---- The bootstrap of section 5

class SplitMix64:
    def __init__(self, seed):
        self.state = seed

    def below(self, n):
        limit = (1 << 64) - (1 << 64) % n
        while True:
            self.state = (self.state + 0x9E3779B97F4A7C15) & MASK
            z = self.state
            z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK
            z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK
            z ^= z >> 31
            if z < limit:
                return z % n


def class_order(members):
    return sorted(members, key=lambda at: (CLASSES.index(at.cls), at.n))


def resampled_sums(members, columns, replicates, seed=SEED):
    """For each replicate, the sum of each column over its resample. COLUMNS[i] belongs to
    MEMBERS[i], which are in class order."""
    strata = [[c for at, c in zip(members, columns) if at.cls == cls] for cls in CLASSES]
    rng = SplitMix64(seed)
    width = range(len(columns[0]))
    for _ in range(replicates):
        sums = [0.0] * len(columns[0])
        for stratum in strata:
            size = len(stratum)
            for _ in range(size):
                drawn = stratum[rng.below(size)]
                for i in width:
                    sums[i] += drawn[i]
        yield sums


def bounds(values):
    """One-sided lower and upper, then the two-sided interval: of 10 000 values the 500th, the
    9 501st, the 250th and the 9 751st."""
    v, k = sorted(values), len(values)
    return v[k // 20 - 1], v[19 * k // 20], v[k // 40 - 1], v[39 * k // 40]


# ---- Section 5: the gate

def gate(lengths, excluded, replicates):
    """The gate's set, its nine conditions and what left the set."""
    kept, out = [], []
    for at in class_order(lengths.values()):
        missing = [s for s in range(3) if any((role, s) not in at.lt for role in GATE)]
        if at.n in excluded or missing:
            r1 = [at.lt["b1fit_1", s] - at.lt["b2_1", s]
                  if ("b1fit_1", s) in at.lt and ("b2_1", s) in at.lt else None for s in range(3)]
            out.append((at.n, at.cls, excluded.get(at.n), missing, r1))
        else:
            kept.append(at)
    for n in sorted(set(excluded) - set(lengths)):
        out.append((n, None, excluded[n], [], [None] * 3))
    conditions = []
    if kept:
        columns = [[abs(at.lt["twin", s] - at.lt["b2_1", s]) for s in range(3)]
                   + [at.lt["b1fit_%d" % f, s] - at.lt["b2_%d" % f, s]
                      for s in range(3) for f in (1, 2, 3)] for at in kept]
        size = len(kept)
        values = [[] for _ in range(9)]
        for sums in resampled_sums(kept, columns, replicates):
            for c in range(9):
                values[c].append(sums[3 + c] / size - sums[c // 3] / size)
        for c in range(9):
            floor = mean([row[c // 3] for row in columns])
            effect = mean([row[3 + c] for row in columns])
            conditions.append((c // 3, c % 3 + 1, effect, floor, effect - floor)
                              + bounds(values[c]))
    passed = sum(c[5] > 0 for c in conditions)
    return {"set": kept, "out": out, "conditions": conditions, "passed": passed,
            "gate": len(conditions) == 9 and passed == 9}


# ---- Section 6: G

def candidates(at):
    """The plans that can be best at N: each planner's and the audit sample's, each key once."""
    return sorted({key for key in map(at.plan, PLANNERS + AUDIT) if at.there(key)},
                  key=lambda key: at.order[key])


def held_out_best(at, near=None):
    """ln T_s of best_N^(-s) in each session s. Ties go to the smaller plan bytes. NEAR collects
    the lengths where another plan comes within rounding of the best and is not tied with it."""
    out = []
    plans = candidates(at)
    for s in range(3):
        a, b = [x for x in range(3) if x != s]
        score = {key: at.lt[key, a] + at.lt[key, b] for key in plans}
        best = min(plans, key=lambda key: (score[key], at.order[key]))
        if near is not None:
            near += [(at.n, s) for key in plans
                     if 0 < score[key] - score[best] < 1e-13 * abs(score[best])]
        out.append(at.lt[best, s])
    return out


def ratio(num, den):
    if den > 0:
        return num / den
    return INF if num > 0 else -INF


def gap_set(lengths, f):
    return class_order(at for at in lengths.values()
                       if at.has("b1fit_%d" % f, "b2_%d" % f, "b2_1", "twin"))


def gap(members, f, best, replicates, seed=SEED):
    """G of fit f over MEMBERS: the pooled one with its interval and guard, each session's, and
    the replicates of the pooled one."""
    if not members:
        return None
    columns = []
    for at in members:
        x = [at.ln_t("b1fit_%d" % f, s) - at.ln_t("b2_%d" % f, s) for s in range(3)]
        y = [at.ln_t("b1fit_%d" % f, s) - best[at.n][s] for s in range(3)]
        null = mean([at.lt["twin", s] - at.ln_t("b2_1", s) for s in range(3)])
        columns.append([mean(x), mean(y), abs(null)] + x + y)
    size = len(members)
    pooled, guards, single = [], [], [[], [], []]
    for sums in resampled_sums(members, columns, replicates, seed):
        pooled.append(ratio(sums[0], sums[1]))
        guards.append(sums[1] / size - sums[2] / size)
        for s in range(3):
            single[s].append(ratio(sums[3 + s], sums[6 + s]))
    point = [mean([c[i] for c in columns]) for i in range(9)]
    guard = bounds(guards)[0]
    return {"lengths": size, "num": point[0], "den": point[1], "null": point[2],
            "g": ratio(point[0], point[1]), "interval": bounds(pooled)[2:], "guard": guard,
            "reported": guard > 0 and point[1] > 0, "replicates": pooled,
            "sessions": [(ratio(point[3 + s], point[6 + s]),) + bounds(single[s])[2:]
                         for s in range(3)]}


def confirmation(test_a, test_b, test_b_again):
    """G(test-B) - G(test-A). TEST_B_AGAIN has test-B's replicates from 'FCPBSTR2'."""
    if test_a is None or not test_a["reported"]:
        return {"verdict": "no verdict"}
    if test_b is None:
        return {"verdict": "not confirmed"}

    def less(b, a):
        return 0.0 if b == a else b - a

    pairs = zip(test_b_again["replicates"], test_a["replicates"])
    interval = bounds([less(b, a) for b, a in pairs])[2:]
    good = test_b["reported"] and interval[0] <= 0 <= interval[1]
    return {"verdict": "confirmed" if good else "not confirmed",
            "difference": less(test_b["g"], test_a["g"]), "interval": interval}


# ---- Section 6: the descriptive outcomes

def regret(members, role, best):
    """The regret of one planner over the members where its plan is present."""
    logs = [(mean([at.ln_t(role, s) - best[at.n][s] for s in range(3)]), at.n)
            for at in members if at.has(role)]
    if not logs:
        return None
    worst = max(v for v, _ in logs)
    return {"lengths": len(logs), "mean": math.exp(mean([v for v, _ in logs])) - 1,
            "p95": math.exp(rank([v for v, _ in logs], 95)) - 1, "max": math.exp(worst) - 1,
            "at": min(n for v, n in logs if v == worst)}


def rank_correlation(members):
    """tau_b between B2_1's prediction and T over the audit plans, and between sessions."""
    model, reference, skipped = [], [], 0
    for at in members:
        plans = [key for key in sorted(set(map(at.plan, AUDIT)) - {None})
                 if at.there(key) and key in at.predicted]
        times = [[at.lt[key, s] for key in plans] for s in range(3)]
        with_model = [tau_b([at.predicted[key] for key in plans], t) for t in times]
        between = [tau_b(times[a], times[b]) for a, b in ((0, 1), (0, 2), (1, 2))]
        if None in with_model + between:
            skipped += 1
            continue
        model.append(mean(with_model))
        reference.append(mean(between))
    return {"lengths": len(model), "skipped": skipped, "model": model, "reference": reference}


def prediction_error(members):
    """|ln T predicted - ln T| pooled over (N, s, plan), for B2_1's plan and the audit plans."""
    out = []
    for at in members:
        for key in set(map(at.plan, ["b2_1"] + AUDIT)):
            if at.there(key) and key in at.predicted:
                out += [abs(math.log(at.predicted[key]) - at.lt[key, s]) for s in range(3)]
    return out


# ---- Planning time and break-even calls (docs/outcomes.md section 4)

def calls_to_break_even(cost_x, time_x, cost_y, time_y):
    if cost_x <= cost_y and time_x <= time_y:
        return 0
    if cost_x > cost_y and time_x < time_y:
        return float(math.ceil((cost_x - cost_y) / (time_y - time_x)))
    return INF


def planning_times(members, role, way):
    return [at.planning[role][way] for at in members if at.has(role) and role in at.planning]


def break_even(members, x, y, way, differ):
    """K of X over Y at each N, and how many N have no planning time."""
    calls, no_time = [], 0
    for at in members:
        if not at.has(x, y) or differ and at.plan(x) == at.plan(y):
            continue
        if x not in at.planning or y not in at.planning:
            no_time += 1
            continue
        t = [math.exp(mean([at.ln_t(role, s) for s in range(3)])) for role in (x, y)]
        calls.append(calls_to_break_even(at.planning[x][way], t[0], at.planning[y][way], t[1]))
    return calls, no_time


# ---- Per-length claims

def signs(at, x, y, s):
    """The sign of d in each round of session s: +1 where X is slower."""
    return [(a > b) - (a < b) for a, b in zip(at.rounds[x, s], at.rounds[y, s])]


def calibration(lengths):
    """Per size band: the twin's pairs, how many fire, p0, the probability, and the verdict."""
    out = []
    for low, high in BANDS:
        fired, chances = 0, []
        for at in lengths.values():
            for s in range(3):
                own = at.plan("b2_1")
                if low <= at.n < high and ("twin", s) in at.lt and (own, s) in at.lt:
                    d = signs(at, "twin", own, s)
                    fired += sign_p(d.count(1), d.count(-1)) < ALPHA
                    chances.append(null_firing(d.count(1) + d.count(-1)))
        p0 = sum(chances, Fraction(0)) / len(chances) if chances else Fraction(0)
        tail = binomial_tail(len(chances), p0, fired)
        out.append({"low": low, "high": high, "pairs": len(chances), "fired": fired,
                    "p0": float(p0), "p": float(tail), "allowed": tail > ALPHA})
    return out


def claims(lengths, x, bands):
    """The family of X against B2_1, and every N where one is declared slower."""
    family = [at for _, at in sorted(lengths.items()) if at.has(x, "b2_1")]
    ps, medians = [], []
    for s in range(3):
        d = [signs(at, at.plan(x), at.plan("b2_1"), s) for at in family]
        ps.append(holm([sign_p(v.count(1), v.count(-1)) for v in d]))
        medians.append([sorted(v)[ROUNDS // 2] for v in d])
    out = []
    for i, at in enumerate(family):
        side = {medians[s][i] for s in range(3)}
        if len(side) == 1 and 0 not in side and all(ps[s][i] <= ALPHA for s in range(3)):
            allowed = next(b["allowed"] for b in bands if b["low"] <= at.n < b["high"])
            out.append((at.n, x if side == {1} else "b2_1", allowed,
                        [float(ps[s][i]) for s in range(3)]))
    return {"family": len(family), "slower": out}


# ---- The breakdowns

def groups_of(members):
    out = [(cls, [at for at in members if at.cls == cls]) for cls in CLASSES]
    for cls in SPLIT_CLASSES:
        for name, small in (("lpf<=64", True), ("lpf>64", False)):
            out.append(("%s %s" % (cls, name), [
                at for at in members
                if at.cls == cls and (largest_prime_factor(at.n) <= 64) == small]))
    return out + [("n>64", [at for at in members if at.n > 64])]


def outcomes(data, replicates, test_a=None):
    """Every outcome of section 6 for one set, as {name: value}."""
    letter, early, lengths = data
    out = {"letter": letter, "early": early, "near": []}
    members = gap_set(lengths, 1)
    out["members"] = members
    out["left_out"] = []
    for n in sorted(set(lengths) - {at.n for at in members}):
        at = lengths[n]
        r1 = []
        for s in range(3):
            both = [(at.plan(role), s) for role in ("b1fit_1", "b2_1")]
            r1.append(at.lt[both[0]] - at.lt[both[1]] if all(b in at.lt for b in both) else None)
        out["left_out"].append((at, r1))
    out["tau"] = rank_correlation(members)
    out["error"] = prediction_error(members)
    out["calibration"] = calibration(lengths)
    out["claims"] = {x: None if early and x == "b3m" else claims(lengths, x, out["calibration"])
                     for x in CLAIMS}
    if early:
        return out
    best = {n: held_out_best(at, out["near"]) for n, at in lengths.items() if candidates(at)}
    out["g"] = {f: gap(gap_set(lengths, f), f, best, replicates) for f in (1, 2, 3)}
    out["regret"] = {role: regret(members, role, best) for role in PLANNERS + ["vdsp"]}
    out["groups"] = [(name, gap(of, 1, best, replicates),
                      {role: regret(of, role, best) for role in PLANNERS + ["vdsp"]}, len(of))
                     for name, of in groups_of(members)]
    if any(at.planning for at in lengths.values()):
        roles = PLANNERS + ["b4_own", "vdsp"]
        out["planning"] = {(way, role): planning_times(members, role, w)
                           for w, way in enumerate(WAYS) for role in roles}
        out["break_even"] = {(way, x, y, which): break_even(members, x, y, w, which == "differ")
                             for w, way in enumerate(WAYS) for x, y in PAIRS
                             for which in ("all", "differ")}
    if test_a is not None:
        if test_a[1]:
            out["confirmation"] = None
        else:
            best_a = {n: held_out_best(at) for n, at in test_a[2].items() if candidates(at)}
            out["confirmation"] = confirmation(
                gap(gap_set(test_a[2], 1), 1, best_a, replicates), out["g"][1],
                gap(members, 1, best, replicates, SEED_DIFFERENCE))
    return out
