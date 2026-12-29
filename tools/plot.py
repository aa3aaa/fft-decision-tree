#!/usr/bin/env python3
"""The evaluation's figures and tables (docs/figures.md): SVG and Markdown, stdlib only.

    python3 -I tools/plot.py --out OUT DIR...

Each DIR holds one set's reports and tables: fcp_gate's and fcp_outcomes's output, saved under the
names docs/figures.md gives, beside what fcp_read wrote. OUT must not exist. It gets each figure for
light and for dark pages, tables.md, and the complete claims tables, claims-*.md.

This code works out no outcome. Every outcome is read from a report. Two figures need a value per
length, which no report has: those come from the times table, and the sums the report does have are
worked out again from the same values and must agree with it. Exit status: 0 done, 1 the inputs do
not agree or do not parse, 2 a usage error.
"""

import math
import os
import re
import sys
import textwrap
from xml.sax.saxutils import escape, quoteattr

CLASSES = ["pow2", "smooth", "coprime", "prime_smooth", "prime_rough", "large_pf"]
CLASS_NAMES = {
    "pow2": "powers of two",
    "smooth": "7-smooth, 1 or 2 primes",
    "coprime": "7-smooth, 3 or 4 primes",
    "prime_smooth": "prime, N − 1 is 7-smooth",
    "prime_rough": "prime, N − 1 is not 7-smooth",
    "large_pf": "composite, a prime above 7",
}
GROUP_NAMES = {"all": "all lengths", "n>64": "N > 64"}
GROUP_NAMES.update(("class " + c, words) for c, words in CLASS_NAMES.items())
GROUP_NAMES.update({
    "prime_smooth lpf<=64": "prime N ≤ 64, N − 1 is 7-smooth",
    "prime_smooth lpf>64": "prime N > 64, N − 1 is 7-smooth",
    "prime_rough lpf<=64": "prime N ≤ 64, N − 1 is not 7-smooth",
    "prime_rough lpf>64": "prime N > 64, N − 1 is not 7-smooth",
    "large_pf lpf<=64": "composite, largest prime from 11 to 64",
    "large_pf lpf>64": "composite, largest prime > 64",
})
NAMES = {
    "b0": "B0", "b1": "B1", "b1prime": "B1′", "b1fit_1": "B1′-fit (1)", "b1fit_2": "B1′-fit (2)",
    "b1fit_3": "B1′-fit (3)", "b2_1": "B2 (1)", "b2_2": "B2 (2)", "b2_3": "B2 (3)",
    "b2minus": "B2⁻", "b3m": "B3m", "b4": "B4", "b4_own": "B4 less B3m", "vdsp": "vDSP",
}
SHORT = dict(NAMES, b1fit_1="B1′-fit", b2_1="B2")  # where only fit 1 is meant
PAIRS = ["b1fit_1", "b2minus", "b3m", "vdsp"]  # each against b2_1 (docs/prereg.md section 6)
ROUNDS = 31
SETS = {"S": "test-A", "E": "test-A", "T": "test-B"}
VERSIONS = {"-written": "as written in the pre-registration", "": "with the deviations"}
VARIANTS = {"": "every length", "-above-64": "N > 64", "-n8": "without N = 8",
            "-root18": "without deviation 10's 18 lengths"}
RATIOS = [1, 2, 0.5, 5, 0.2, 10, 0.1, 20, 50, 100, 0.05, 200, 500, 1000, 1.5, 3, 0.7, 1.2, 0.8, 1.1,
          0.9, 1.05, 0.95, 1.02, 0.98, 1.01, 0.99]  # an axis's ticks, the first ones first
CLOCKS = {"measured": "as measured", "less_spins": "less the spins", "less_waits": "less the waits"}


class Refused(Exception):
    pass


def number(s):
    """A report's number: NA is None, and inf and never are infinities."""
    if s == "NA":
        return None
    if s == "never":
        return math.inf
    try:
        return float(s)
    except ValueError:
        raise Refused("not a number: %r" % s) from None


def whole(s):
    if not re.fullmatch(r"[0-9]{1,18}", s):
        raise Refused("not a whole number: %r" % s)
    return int(s)


def fields(f, want, line):
    if len(f) != want:
        raise Refused("a line of %d fields, not %d: %s" % (len(f), want, line))
    return f


# ---- The reports ------------------------------------------------------------------------------


def parse_gate(text):
    """fcp_gate's report (analysis/gate.cpp, report)."""
    g = {"classes": [], "dropped": [], "left_out": [], "rows": [], "pass": None, "set": None,
         "without": ""}
    for line in text.splitlines():
        f = line.split("\t")
        if line == "# above 64" or line.startswith("# without "):  # fcp_gate's own option
            if g["without"]:
                raise Refused("a gate report with two choices of lengths: " + line)
            g["without"] = "above-64" if line == "# above 64" else line[len("# without "):]
        elif f[0] == "gate_set":
            g["lengths"] = whole(fields(f, 2, line)[1])
        elif f[0] == "class":
            g["classes"].append((fields(f, 3, line)[1], whole(f[2])))
        elif f[0] == "dropped":
            g["dropped"].append((fields(f, 3, line)[1], whole(f[2])))
        elif f[0] == "left_out":
            g["left_out"].append((whole(fields(f, 7, line)[1]), f[2], f[3],
                                  [number(v) for v in f[4:]]))
        elif f[0] == "session":
            if f[2:] != ["D", "M", "delta", "lower_95", "upper_95", "two_sided_lo", "two_sided_hi"]:
                raise Refused("the gate report's columns are not the ones known: " + line)
        elif re.fullmatch(r"[ST][123]", f[0]):
            keys = ["D", "M", "delta", "lower", "upper", "lo", "hi"]
            row = dict(zip(keys, [number(v) for v in fields(f, 9, line)[2:]]))
            row.update(session=f[0], fit=whole(f[1]))
            g["rows"].append(row)
        elif f[0] == "conditions":
            g["conditions"] = whole(fields(f, 4, line)[1])
        elif line in ("gate pass", "gate fail"):
            g["pass"] = line == "gate pass"
        else:
            raise Refused("a line that no gate report has: " + line)
    g["set"] = g["rows"][0]["session"][0] if g["rows"] else None
    want = [("%s%d" % (g["set"], s), k) for s in (1, 2, 3) for k in (1, 2, 3)]
    if g["pass"] is None or [(r["session"], r["fit"]) for r in g["rows"]] != want:
        raise Refused("the gate report is not whole")
    above = sum(1 for r in g["rows"] if r["lower"] is not None and r["lower"] > 0)
    if above != g["conditions"] or g["pass"] != (above == 9 and g["lengths"] > 0):
        raise Refused("the gate report's verdict is not what its lower bounds give")
    return g


def parse_outcomes(text):
    """fcp_outcomes's report (analysis/outcomes.cpp, report)."""
    o = {"set": None, "without": "", "G": {}, "G_session": {}, "left_out": [], "confirm": None,
         "regret": {}, "group_regret": {}, "planning": [], "break_even": [], "calibration": [],
         "claims": {}, "family": {}, "not": {}}
    for line in text.splitlines():
        f = line.split("\t")
        kind = f[0]
        if line.startswith("# without "):
            o["without"] = line[len("# without "):]
        elif line.startswith("#"):
            continue
        elif kind == "set":
            o["set"] = {"test-A (E1 to E3)": "E", "test-B (T1 to T3)": "T"}.get(
                fields(f, 3, line)[1])
            o["lengths"] = whole(f[2].split(" ")[0])
        elif kind in ("G", "regret", "planning", "break_even", "confirm_G", "claims") and \
                f[-1].startswith("not computed"):
            o["not"]["\t".join(f[:-1])] = f[-1]
        elif kind == "G":
            if f[-1] == "no lengths":
                o["G"][(fields(f, 5, line)[1], f[2])] = {"lengths": 0}
                continue
            keys = ["num", "den", "G", "lo", "hi", "guard", "guard_lower"]
            row = dict(zip(keys, [number(v) for v in fields(f, 12, line)[4:11]]))
            row.update(lengths=whole(f[3]), reported=f[11] == "reported")
            o["G"][(f[1], f[2])] = row
        elif kind == "G_session":
            o["G_session"][(fields(f, 7, line)[1], f[2], f[3])] = [number(v) for v in f[4:]]
        elif kind == "left_out":
            o["left_out"].append((whole(fields(f, 7, line)[1]), f[2], f[3],
                                  [number(v) for v in f[4:]]))
        elif kind == "confirm_G":
            o["confirm"] = (number(fields(f, 4, line)[1]), number(f[2]), f[3])
        elif kind == "regret":
            fields(f, 7, line)
            if f[1] in NAMES:
                row = [whole(f[2])] + [number(v) for v in f[3:6]] + [f[6]]
                o["regret"][f[1]] = dict(zip(["lengths", "geo", "p95", "max", "max_n"], row))
            else:
                row = [whole(f[3])] + [number(v) for v in f[4:7]]
                o["group_regret"][(f[1], f[2])] = dict(zip(["lengths", "geo", "p95", "max"], row))
        elif kind == "tau_b":
            v = [x.split(" ") for x in fields(f, 7, line)[1:]]
            o["tau"] = {"lengths": whole(v[0][0]), "skipped": whole(v[1][0]),
                        "median": number(v[2][1]), "lo": number(v[3][1]), "hi": number(v[3][2]),
                        "ref": number(v[4][2]), "ref_lo": number(v[5][1]),
                        "ref_hi": number(v[5][2])}
        elif kind == "prediction_error":
            o["error"] = {"count": whole(fields(f, 4, line)[1]),
                          "median": number(f[2].split(" ")[1]), "p95": number(f[3].split(" ")[1])}
        elif kind == "planning":
            row = [f[1], f[2], whole(fields(f, 8, line)[3])] + [number(v) for v in f[4:]]
            o["planning"].append(dict(zip(["clock", "planner", "lengths", "median", "lo", "hi",
                                           "p95"], row)))
        elif kind == "break_even":
            row = f[1:4] + [whole(v) for v in fields(f, 13, line)[4:9]] + \
                [number(v) for v in f[9:]]
            o["break_even"].append(dict(zip(["clock", "pair", "plans", "lengths", "zero", "finite",
                                             "never", "no_time", "median", "lo", "hi", "p95"],
                                            row)))
        elif kind == "calibration":
            o["calibration"].append((whole(fields(f, 7, line)[1]), whole(f[2]), whole(f[3]),
                                     number(f[4]), number(f[5]), f[6]))
        elif kind == "claim":
            pair = fields(f, 10, line)[1].split(" vs ")[0]
            o["claims"].setdefault(pair, []).append(
                (whole(f[2]), f[3], [number(v) for v in f[4:7]], [number(v) for v in f[7:]]))
        elif kind == "claims":
            o["family"][fields(f, 4, line)[1].split(" vs ")[0]] = (
                whole(f[2].split(" ")[1]), whole(f[3].split(" ")[1]))
        else:
            raise Refused("a line that no outcomes report has: " + line)
    if o["set"] is None or "tau" not in o or "error" not in o or len(o["calibration"]) != 4:
        raise Refused("the outcomes report is not whole")
    for pair in PAIRS:
        made = sum(1 for c in o["claims"].get(pair, []) if c[1] != "withheld")
        if pair in o["family"] and o["family"][pair][1] != made:
            raise Refused("the claims of %s are not all in the report" % pair)
    return o


# ---- The tables a length at a time --------------------------------------------------------------


def table(path, header):
    """The rows of one of fcp_read's tables, as dicts."""
    with open(path, encoding="utf-8") as fh:
        lines = [x.rstrip("\n").split("\t") for x in fh if x.strip() and not x.startswith("#")]
    if not lines or lines[0][:len(header)] != header:
        raise Refused("%s does not open with its header" % path)
    for x in lines[1:]:
        if len(x) != len(lines[0]):
            raise Refused("%s: a line of %d columns, not %d" % (path, len(x), len(lines[0])))
    return [dict(zip(lines[0], x)) for x in lines[1:]]


def rank(values, q):
    """The ceil(q n / 100)-th smallest, as analysis/outcomes.cpp has it."""
    v = sorted(values)
    return v[max(1, (q * len(v) + 99) // 100) - 1]


def lengths_of(plans_path, times_path, letter, leave=()):
    """Per length: its class, each role's key, B2_1's predictions, and ln T by (session, key)."""
    out = {}
    for r in table(plans_path, ["n", "class", "role", "key", "order", "predicted"]):
        n = whole(r["n"])
        x = out.setdefault(n, {"class": r["class"], "key": {}, "predicted": {}, "ln": {}})
        x["key"][r["role"]] = r["key"]
        if r["predicted"] != "NA" and r["key"] != "-":
            x["predicted"][r["key"]] = float(r["predicted"])
    for r in table(times_path, ["n", "session", "key", "t01"]):
        if r["session"][0] != letter:
            raise Refused("%s holds session %s, not set %s's" % (times_path, r["session"], letter))
        t = [r["t%02d" % k] for k in range(1, ROUNDS + 1)]
        if "NA" not in t:
            out[whole(r["n"])]["ln"][(int(r["session"][1]), r["key"])] = \
                math.log(sorted(float(v) for v in t)[ROUNDS // 2])
    return {n: x for n, x in sorted(out.items()) if n not in leave}


def present(x, key):
    return key not in (None, "-", "NA") and all((s, key) in x["ln"] for s in (1, 2, 3))


def ratios(data, role):
    """n to the mean over the sessions of ln T(role) − ln T(b2_1), where all six cells are there."""
    out = {}
    for n, x in data.items():
        a = "vdsp" if role == "vdsp" else x["key"].get(role)
        b = x["key"].get("b2_1")
        if present(x, a) and present(x, b):
            out[n] = sum(x["ln"][(s, a)] - x["ln"][(s, b)] for s in (1, 2, 3)) / 3
    return out


def in_gap_set(x):
    return all(present(x, k) for k in (x["key"].get("b1fit_1"), x["key"].get("b2_1"), "twin"))


def errors(data):
    """n to {key: [ln predicted − ln T_s]} for B2_1's plan, first, and the audit plans."""
    out = {}
    for n, x in data.items():
        if not in_gap_set(x):
            continue
        own = x["key"]["b2_1"]
        keys = [own] + [k for r, k in sorted(x["key"].items()) if r.startswith("audit_")]
        out[n] = {k: [math.log(x["predicted"][k]) - x["ln"][(s, k)] for s in (1, 2, 3)]
                  for k in dict.fromkeys(keys) if k in x["predicted"] and present(x, k)}
    return out


def same(what, mine, theirs):
    if theirs is None or abs(mine - theirs) > 1e-5 * max(abs(mine), abs(theirs)) + 1e-12:
        raise Refused("%s: the tables give %.6g and the report has %s" % (what, mine, theirs))


def check(o, data):
    """The report is this times table's: its sums come out again from the per-length values."""
    for pair, (family, _) in o["family"].items():
        if len(ratios(data, pair)) != family:
            raise Refused("%s: the tables have %d lengths and the report's family %d" %
                          (pair, len(ratios(data, pair)), family))
    g = o["G"].get(("all", "fit 1"))
    if g is not None:
        r = [v for n, v in ratios(data, "b1fit_1").items() if in_gap_set(data[n])]
        if len(r) != g["lengths"]:
            raise Refused("G: the tables have %d lengths, the report %d" % (len(r), g["lengths"]))
        if r:
            same("G's numerator", sum(r), g["num"])
    e = [abs(v) for plans in errors(data).values() for es in plans.values() for v in es]
    if len(e) != o["error"]["count"]:
        raise Refused("the prediction error: the tables have %d values, the report %d" %
                      (len(e), o["error"]["count"]))
    if e:
        same("the prediction error's median", rank(e, 50), o["error"]["median"])
        same("the prediction error's p95", rank(e, 95), o["error"]["p95"])


# ---- SVG ----------------------------------------------------------------------------------------

THEMES = {
    "": {"surface": "#ffffff", "ink": "#191919", "ink2": "#666666", "grid": "#e7e7e7",
         "axis": "#c2c2c2", "accent": "#257de0", "muted": "#8a8a8a"},
    "-dark": {"surface": "#191919", "ink": "#efefef", "ink2": "#9c9c9c", "grid": "#303030",
              "axis": "#474747", "accent": "#338ced", "muted": "#7d7d7d"},
}
WIDTH = 760
FONT = "system-ui, -apple-system, 'Segoe UI', sans-serif"


def text_width(s, size):
    return 0.56 * size * len(s)


class Svg:
    """Marks in the order drawn. A colour is a role, @ink for one, which each theme fills in."""

    def __init__(self, title, subtitle, legend=()):
        self.title, self.items = title, []
        self.label(20, 28, title, size=15, fill="@ink", weight=600)
        y = 48
        for line in textwrap.wrap(subtitle, 106):
            self.label(20, y, line)
            y += 16
        self.desc = subtitle
        x = 20
        for kind, accent, words in legend:
            wide = 24 + text_width(words, 12) + 18
            if x + wide > WIDTH - 10:
                x, y = 20, y + 18
            self.mark(kind, x + 8, y + 2, accent)
            self.label(x + 22, y + 6, words)
            x += wide
        self.top = y + (22 if legend else 6)
        self.bottom = self.top

    def add(self, tag, tip=None, words=None, **attrs):
        a = "".join(" %s=%s" % (k.replace("_", "-"),
                                quoteattr("%.1f" % v if isinstance(v, float) else str(v)))
                    for k, v in attrs.items())
        inner = ("<title>%s</title>" % escape(tip) if tip else "") + escape(words or "")
        self.items.append("<%s%s>%s</%s>" % (tag, a, inner, tag) if inner else
                          "<%s%s/>" % (tag, a))

    def label(self, x, y, words, size=12, fill="@ink2", anchor="start", weight=400, **more):
        self.add("text", words=words, x=float(x), y=float(y), font_size=size, fill=fill,
                 text_anchor=anchor, font_weight=weight, **more)

    def over(self, x, y, words, **more):
        """A label that may cross a grid line."""
        self.label(x, y, words, paint_order="stroke", stroke="@surface", stroke_width=4,
                   stroke_linejoin="round", **more)

    def line(self, x1, y1, x2, y2, stroke, width=1, **more):
        self.add("line", x1=float(x1), y1=float(y1), x2=float(x2), y2=float(y2), stroke=stroke,
                 stroke_width=width, **more)

    def mark(self, kind, x, y, accent=False, tip=None):
        c = "@accent" if accent else "@muted"
        if kind == "dot":  # with a ring of the page's colour, where dots may overlap
            self.add("circle", tip, cx=float(x), cy=float(y), r=4.5, fill=c, stroke="@surface",
                     stroke_width=1.5)
        elif kind == "point":
            self.add("circle", tip, cx=float(x), cy=float(y), r=4.5, fill=c)
        elif kind == "ring":
            self.add("circle", tip, cx=float(x), cy=float(y), r=3.5, fill="@surface", stroke=c,
                     stroke_width=1.5)
        elif kind == "tick":
            self.add("line", tip, x1=float(x), y1=y - 7.0, x2=float(x), y2=y + 7.0, stroke=c,
                     stroke_width=2)
        elif kind == "cross":
            self.add("path", tip, d="M%.1f %.1fl7 7m0 -7l-7 7" % (x - 3.5, y - 3.5), stroke=c,
                     stroke_width=1.5, fill="none")
        elif kind == "span":
            self.line(x - 8, y, x + 8, y, c, 2, stroke_linecap="round")
        elif kind == "upright":
            self.line(x, y - 8, x, y + 8, c, 1.5, stroke_opacity=0.6)
        else:
            raise ValueError(kind)

    def render(self, theme):
        body = "\n".join(self.items)
        svg = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" width="%d" height="%d" '
               'role="img" font-family=%s>\n<title>%s</title>\n<desc>%s</desc>\n'
               '<rect width="100%%" height="100%%" fill="@surface"/>\n%s\n</svg>\n' %
               (WIDTH, self.bottom, WIDTH, self.bottom, quoteattr(FONT), escape(self.title),
                escape(self.desc), body))
        return re.sub(r'"@([a-z0-9]+)"', lambda m: '"%s"' % THEMES[theme][m.group(1)], svg)


class Scale:
    """Data to pixels, on a linear or a logarithmic axis."""

    def __init__(self, lo, hi, a, b, log=False):
        self.f = math.log if log else float
        self.lo, self.hi, self.a, self.b, self.log = lo, hi, a, b, log

    def __call__(self, v):
        lo, hi = self.f(self.lo), self.f(self.hi)
        return self.a + (self.f(v) - lo) / (hi - lo) * (self.b - self.a)

    def clip(self, v):
        return min(max(v, self.lo), self.hi)


def linear_ticks(lo, hi, about=6):
    raw = (hi - lo) / about
    p = 10.0 ** math.floor(math.log10(raw))
    step = next(p * k for k in (1, 2, 2.5, 5, 10) if p * k >= raw * 0.999)
    first = math.ceil(lo / step - 1e-9)
    return [round(k * step, 12) for k in range(first, int(math.floor(hi / step + 1e-9)) + 1)]


def ratio_ticks(scale, room):
    """Factors on a log axis, 1 among them, at least `room` pixels apart."""
    kept = []
    for v in RATIOS:
        if scale.lo <= v <= scale.hi and all(abs(scale(v) - scale(k)) >= room for k in kept):
            kept.append(v)
    return sorted(kept)


def times_text(v):
    return ("%g" % v if v < 1000 else "{:,.0f}".format(v)) + "×"


def duration(ns, digits=3):
    for unit, size in (("s", 1e9), ("ms", 1e6), ("µs", 1e3)):
        if ns >= size * 0.9995:
            v = ns / size
            return ("{:,.0f}".format(v) if v >= 1000 else "%.*g" % (digits, v)) + " " + unit
    return "%.*g ns" % (digits, ns)


def minus(words):
    """A number's text with a real minus sign, and none before a zero."""
    return words.lstrip("-") if float(words) == 0 else words.replace("-", "−")


def percent(v, digits=1):
    if v is None:
        return "NA"
    if math.isinf(v):
        return "+∞" if v > 0 else "−∞"
    return minus("%.*f" % (digits, 100 * v)) + "%"


def bound(v):
    """An interval's end. One that is not 0 does not read as 0, since its sign is what counts."""
    for digits in range(1, 7):
        if v and float("%.*f" % (digits, 100 * v)) != 0:
            return percent(v, digits)
    return percent(v)


def signed(v, digits=4):
    if v is None:
        return "NA"
    if math.isinf(v):
        return "+∞" if v > 0 else "−∞"
    return minus("%.*f" % (digits, v))


def rows_figure(svg, rows, scale, ticks, tick_text, x_title, base, reference=None):
    """One row per line: a name, a count, a span and its marks. None leaves a gap."""
    left, y = scale.a, svg.top + 8
    height = sum(24 if r else 10 for r in rows)
    end = y + height + (14 if reference else 0)
    y += 14 if reference else 0
    for t in ticks:
        svg.line(scale(t), y, scale(t), end, "@axis" if t == base else "@grid")
        svg.label(scale(t), end + 16, tick_text(t), anchor="middle")
    svg.label((scale.a + scale.b) / 2, end + 36, x_title, anchor="middle")
    if reference:
        at, words = reference
        svg.line(scale(at), y - 4, scale(at), end, "@ink2", 1.5, stroke_dasharray="6 4")
        half = text_width(words, 12) / 2
        svg.label(min(max(scale(at), 20 + half), WIDTH - 10 - half), y - 9, words, anchor="middle")
    for r in rows:
        if r is None:
            y += 10
            continue
        y += 12
        strong = r.get("accent", False)
        svg.label(20, y + 4, r["name"], fill="@ink" if strong else "@ink2",
                  weight=600 if strong else 400)
        if "count" in r:
            svg.label(left - 14, y + 4, r["count"], anchor="end")
        if r.get("note"):
            svg.label(left + 6, y + 4, r["note"], font_style="italic")
        if r.get("span"):
            lo, hi = r["span"]
            color = "@accent" if strong else "@muted"
            svg.line(scale(scale.clip(lo)), y, scale(scale.clip(hi)), y, color, 2,
                     stroke_linecap="round")
            for v, edge, d in ((lo, scale.lo, -1), (hi, scale.hi, 1)):
                if (v - edge) * d > 0:  # past the axis: an arrow head
                    svg.add("path", d="M%.1f %.1fl%d 4l%d 4" % (scale(edge) - 5 * d, y - 4, 5 * d,
                                                                -5 * d),
                            stroke=color, stroke_width=2, fill="none")
        for v, kind, tip in r.get("marks", []):
            if v is not None and scale.lo <= v <= scale.hi:
                svg.mark(kind, scale(v), y, strong, tip)
        y += 12
    svg.bottom = int(end + 50)


# ---- The figures --------------------------------------------------------------------------------


def where(r, version):
    """The last sentence under a title: the slots, the lengths' set and the version."""
    return "Slots %s1 to %s3 (%s), %s" % (r["set"], r["set"], SETS[r["set"]], VERSIONS[version])


def gate_figure(g, version):
    verdict = "the gate passes" if g["pass"] else "the gate does not pass"
    svg = Svg("The gate: B2 against fitted operation counts, less the noise floor",
              "Δ is the mean of ln(time of B1′-fit's plan ÷ time of B2's plan) over %d lengths, "
              "less the mean |ln| between two copies of one plan. The gate passes if all nine "
              "lower bounds are above 0. %d of 9 are, so %s. %s." %
              (g["lengths"], g["conditions"], verdict, where(g, version)),
              [("point", True, "Δ"), ("tick", True, "its one-sided 95% lower bound, which decides"),
               ("span", True, "two-sided 95% interval")])
    values = [v for r in g["rows"] for v in (r["lo"], r["hi"], r["lower"]) if v is not None]
    if not values:
        raise Refused("the gate has no length, so there is no figure")
    lo, hi = min(values + [0]), max(values + [0])
    pad = 0.06 * ((hi - lo) or 0.01)
    scale = Scale(lo - pad, hi + pad, 130, WIDTH - 30)
    rows = []
    for r in g["rows"]:
        if r["fit"] == 1 and rows:
            rows.append(None)
        rows.append({"name": "%s, fit %d" % (r["session"], r["fit"]), "accent": True,
                     "span": (r["lo"], r["hi"]),
                     "marks": [(r["lower"], "tick", "lower bound %s" % signed(r["lower"])),
                               (r["delta"], "point", "Δ = %s" % signed(r["delta"]))]})
    rows_figure(svg, rows, scale, linear_ticks(scale.lo, scale.hi),
                lambda t: signed(t, 3 if hi - lo < 0.05 else 2),
                "Δ, in units of ln (0.1 is about 10%)", 0.0)
    return svg


def gap_row(o, group, name, fit="fit 1", **more):
    g = o["G"][(group, fit)]
    row = dict(name=name, count="%d" % g["lengths"], **more)
    if g["lengths"] == 0:
        row["note"] = "no lengths"
    elif not g["reported"]:
        row["note"] = "no gap to close"
    else:
        row.update(span=(g["lo"], g["hi"]), marks=[(g["G"], "point", "G = " + percent(g["G"]))])
    return row


def gap_figure(o, version):
    g = o["G"][("all", "fit 1")]
    said = "G is %s, from %s to %s" % (percent(g["G"]), bound(g["lo"]), bound(g["hi"])) \
        if g["lengths"] and g["reported"] else "There is no gap to close"
    svg = Svg("How much of the gap to the best plan found does the model close?",
              "0%% is as fast as the plans of fitted operation counts (B1′-fit), 100%% as fast as "
              "the best plan any planner or the audit sample found. %s, over %d lengths. %s." %
              (said, g["lengths"], where(o, version)),
              [("point", True, "G, the headline"),
               ("point", False, "G of another fit, one session or a group"),
               ("span", False, "two-sided 95% interval")])
    rows = [gap_row(o, "all", "All lengths, fit 1", accent=True)]
    rows += [gap_row(o, "all", "All lengths, fit %d" % f, "fit %d" % f) for f in (2, 3)]
    rows.append(None)
    for s in (1, 2, 3):
        name = "%s%d" % (o["set"], s)
        cell = o["G_session"].get(("all", "fit 1", name))
        row = {"name": "Session %s alone" % name, "count": "%d" % g["lengths"]}
        if cell and None not in cell:
            row.update(span=(cell[1], cell[2]),
                       marks=[(cell[0], "point", "G = " + percent(cell[0]))])
        rows.append(row)
    rows.append(None)
    for k, (group, name) in enumerate(GROUP_NAMES.items()):
        if group != "all":
            rows.append(gap_row(o, group, name[0].upper() + name[1:]))
        if k in (1, 7):
            rows.append(None)
    seen = [v for r in rows if r and "span" in r for v in r["span"] if not math.isinf(v)] + [0, 1]
    lo, hi = max(min(seen), -1.0), min(max(seen), 2.0)
    pad = 0.04 * (hi - lo)
    scale = Scale(lo - pad, hi + pad, 270, WIDTH - 30)
    rows_figure(svg, rows, scale, linear_ticks(scale.lo, scale.hi), lambda t: percent(t, 0),
                "G, the share of the gap closed (each row's lengths are beside its name)", 0.0,
                (1.0, "the best plan found, 100%"))
    return svg


def regret_figure(o, version):
    svg = Svg("How much slower than the best plan found is each planner's plan?",
              "The time of the planner's plan over that of the best plan found in the other two "
              "sessions, per length, over the lengths each has. (1) to (3) are the fits. %s." %
              where(o, version),
              [("point", True, "geometric mean"), ("tick", True, "95th percentile"),
               ("ring", True, "the largest"), ("point", False, "the other planners, marked alike")])
    rows, seen = [], [1.0]
    for p in ("b0", "b1", "b1prime", None, "b1fit_1", "b1fit_2", "b1fit_3", None, "b2minus", "b2_1",
              "b2_2", "b2_3", None, "b3m", "b4", None, "vdsp"):
        if p is None:
            rows.append(None)
            continue
        r = o["regret"].get(p)
        row = {"name": NAMES[p], "accent": p == "b2_1", "count": "%d" % (r["lengths"] if r else 0)}
        if r and r["lengths"]:
            geo, p95, top = (1 + r[k] for k in ("geo", "p95", "max"))
            seen += [geo, p95, top]
            row.update(span=(min(geo, p95), top),
                       marks=[(top, "ring", "%s at N = %s" % (times_text(round(top, 3)),
                                                              r["max_n"])),
                              (p95, "tick", "p95 " + times_text(round(p95, 3))),
                              (geo, "point", "mean " + times_text(round(geo, 3)))])
        else:
            row["note"] = "no plan at any of these lengths"
        rows.append(row)
    lo, hi = min(seen), max(seen)
    pad = (hi / lo) ** 0.03 if hi > lo else 1.05
    scale = Scale(lo / pad, hi * pad, 170, WIDTH - 30, log=True)
    rows_figure(svg, rows, scale, ratio_ticks(scale, 44), times_text,
                "time over the best plan's, log scale (each planner's lengths are beside its name)",
                1.0)
    return svg


def n_ticks(scale, step):
    sup = str.maketrans("0123456789", "⁰¹²³⁴⁵⁶⁷⁸⁹")
    first = math.ceil(math.log2(scale.lo) / step) * step
    return [(2.0 ** k, "2" + str(k).translate(sup))
            for k in range(first, int(math.log2(scale.hi)) + 1, step)]


def n_range(ns):
    return min([8] + list(ns)) / 1.25, max([1 << 20] + list(ns)) * 1.25


def ratio_range(values):
    """Bounds of a log axis that holds every ratio, and 1 with some room on both sides."""
    top = math.log(max([1.02] + values))
    low = math.log(min([1 / 1.02] + values))
    pad = 0.08 * (top - low)
    return math.exp(low - pad), math.exp(top + pad)


def ratio_figure(o, data, role, version):
    """Small multiples, one class each: the ratio of times against N."""
    r = ratios(data, role)
    if not r:
        raise Refused("no length has both")
    declared = {c[0] for c in o["claims"].get(role, []) if c[1] != "withheld"}
    svg = Svg("%s against B2, length by length" % SHORT[role],
              "Each dot is one of the %d lengths where both were timed: %s's time over B2's (%s), "
              "the geometric mean of the three sessions. Above 1×, B2's plan is faster. A claim is "
              "made only where the pre-registered sign tests hold in all three sessions. %s." %
              (len(r), SHORT[role], "fit 1 of each" if role == "b1fit_1" else "fit 1",
               where(o, version)),
              [("dot", True, "one of the two is declared slower"), ("ring", False, "no claim")])
    lo, hi = ratio_range([math.exp(v) for v in r.values()])
    wide, tall, left, top = 212, 150, 58, svg.top + 22
    for i, c in enumerate(CLASSES):
        x0, y0 = left + (i % 3) * (wide + 24), top + (i // 3) * (tall + 56)
        xs = Scale(*n_range(r), x0, x0 + wide, log=True)
        ys = Scale(lo, hi, y0 + tall, y0, log=True)
        inside = [n for n in r if data[n]["class"] == c]
        svg.label(x0, y0 - 8, "%s (%d)" % (CLASS_NAMES[c], len(inside)), fill="@ink")
        for t in ratio_ticks(ys, 26):
            svg.line(x0, ys(t), x0 + wide, ys(t), "@axis" if t == 1 else "@grid")
            if i % 3 == 0:
                svg.label(x0 - 8, ys(t) + 4, times_text(t), anchor="end", size=11)
        for t, words in n_ticks(xs, 4):
            svg.label(xs(t), y0 + tall + 16, words, anchor="middle", size=11)
        if not inside:
            svg.label(x0 + wide / 2, y0 + tall / 2 - 8, "none", anchor="middle",
                      font_style="italic")
        for n in sorted(inside, key=lambda n: n in declared):  # the claims on top
            svg.mark("dot" if n in declared else "ring", xs(n), ys(math.exp(r[n])), n in declared,
                     "N = %d: %s" % (n, times_text(round(math.exp(r[n]), 3))))
    bottom = top + 2 * tall + 56
    svg.label((left + WIDTH - 20) / 2, bottom + 36, "N, log scale", anchor="middle")
    svg.bottom = int(bottom + 50)
    return svg


def prediction_figure(o, data, version):
    e = {n: v for n, v in errors(data).items() if v}
    if not e:
        raise Refused("no length has a prediction")
    svg = Svg("How well does the model predict a plan's time?",
              "Predicted time over measured time at each of %d lengths, for the plan that B2 "
              "(fit 1) chose and for the audit sample's plans there. The median |ln| error over "
              "all %s values is %s, the 95th percentile %s. %s." %
              (len(e), "{:,}".format(o["error"]["count"]), signed(o["error"]["median"], 3),
               signed(o["error"]["p95"], 3), where(o, version)),
              [("dot", True, "the plan B2 chose"), ("cross", False, "the audit plans' median"),
               ("upright", False, "their middle half")])
    own, audit = {}, {}
    for n, plans in e.items():
        mine = data[n]["key"]["b2_1"]
        v = [math.exp(sum(es) / 3) for k, es in plans.items() if k != mine]
        if mine in plans:
            own[n] = math.exp(sum(plans[mine]) / 3)
        if v:
            audit[n] = [rank(v, q) for q in (25, 50, 75)]
    lo, hi = ratio_range(list(own.values()) + [x for v in audit.values() for x in v])
    top, tall = svg.top + 24, 300
    svg.label(20, svg.top + 10, "predicted over measured, log scale")
    xs, ys = Scale(*n_range(e), 58, WIDTH - 24, log=True), Scale(lo, hi, top + tall, top, log=True)
    for t in ratio_ticks(ys, 30):
        svg.line(xs.a, ys(t), xs.b, ys(t), "@axis" if t == 1 else "@grid")
        svg.label(xs.a - 8, ys(t) + 4, times_text(t), anchor="end")
    for t, words in n_ticks(xs, 2):
        svg.label(xs(t), top + tall + 18, words, anchor="middle")
    svg.label((xs.a + xs.b) / 2, top + tall + 38, "N, log scale", anchor="middle")
    for n, (q1, mid, q3) in audit.items():
        svg.line(xs(n), ys(q1), xs(n), ys(q3), "@muted", 1.5, stroke_opacity=0.6)
        svg.mark("cross", xs(n), ys(mid), tip="N = %d: audit median %s" %
                 (n, times_text(round(mid, 3))))
    for n, v in own.items():
        svg.mark("dot", xs(n), ys(v), True, "N = %d: %s" % (n, times_text(round(v, 3))))
    svg.bottom = int(top + tall + 52)
    return svg


def planning_figure(o, version):
    """Planning time against how close the plans come to the best. One dot a planner."""
    at = {p["planner"]: p["median"] for p in o["planning"]
          if p["clock"] == "measured" and p["lengths"]}
    dots = {p: (at[p], 1 + o["regret"][p]["geo"]) for p in at
            if p in o["regret"] and o["regret"][p]["lengths"] and p[-2:] not in ("_2", "_3")}
    if not dots:
        raise Refused("no planner has a planning time")
    svg = Svg("What does planning time buy?",
              "Each planner's median time to plan one length, as measured, against the geometric "
              "mean of its plan's time over the best plan's. B1′-fit and B2 are fit 1's. %s." %
              where(o, version))
    x, y = [v[0] for v in dots.values()], [v[1] for v in dots.values()]
    lo, hi = ratio_range(y)
    top, tall = svg.top + 24, 300
    svg.label(20, svg.top + 10, "time over the best plan's, log scale")
    xs = Scale(10.0 ** math.floor(math.log10(min(x)) - 0.1),
               10.0 ** math.ceil(math.log10(max(x)) + 0.1), 66, WIDTH - 40, log=True)
    ys = Scale(lo, hi, top + tall, top, log=True)
    for t in ratio_ticks(ys, 34):
        svg.line(xs.a, ys(t), xs.b, ys(t), "@axis" if t == 1 else "@grid")
        svg.label(xs.a - 8, ys(t) + 4, times_text(t), anchor="end")
    decades = range(round(math.log10(xs.lo)), round(math.log10(xs.hi)) + 1)
    for k in decades[::max(1, math.ceil(len(decades) / 9))]:
        svg.label(xs(10.0 ** k), top + tall + 18, duration(10.0 ** k), anchor="middle")
    svg.label((xs.a + xs.b) / 2, top + tall + 38, "median planning time, log scale",
              anchor="middle")
    dots = dict(sorted(dots.items(), key=lambda d: d[0] == "b2_1"))  # B2 on top
    boxes = [(xs(a) - 6, ys(b) - 6, xs(a) + 6, ys(b) + 6) for a, b in dots.values()]
    for p, (a, b) in dots.items():
        svg.mark("dot", xs(a), ys(b), p == "b2_1", "%s: %s, %s" % (SHORT[p], duration(a),
                                                                   times_text(round(b, 3))))
    for p, (a, b) in dots.items():
        w = text_width(SHORT[p], 12)
        places = []
        for dx, dy, anchor in ((9, 4, "start"), (-9, 4, "end"), (0, -11, "middle"),
                               (0, 20, "middle"), (9, -9, "start"), (9, 17, "start"),
                               (-9, -9, "end"), (-9, 17, "end"), (0, -25, "middle"),
                               (0, 34, "middle")):
            x0 = xs(a) + dx - {"start": 0, "middle": w / 2, "end": w}[anchor]
            box = (x0, ys(b) + dy - 10, x0 + w, ys(b) + dy + 3)
            free = xs.a <= box[0] and box[2] <= WIDTH - 6 and top <= box[1] and \
                box[3] <= top + tall + 6 and all(box[2] < q[0] or box[0] > q[2] or
                                                 box[3] < q[1] or box[1] > q[3] for q in boxes)
            places.append((not free, len(places), dx, dy, anchor, box))
        _, _, dx, dy, anchor, box = min(places)
        boxes.append(box)
        svg.over(xs(a) + dx, ys(b) + dy, SHORT[p], anchor=anchor,
                 fill="@ink" if p == "b2_1" else "@ink2", weight=600 if p == "b2_1" else 400)
    svg.bottom = int(top + tall + 52)
    return svg


# ---- The Markdown tables ------------------------------------------------------------------------


def md(head, rows, left=1):
    """A Markdown table: the first `left` columns to the left, the rest to the right."""
    cells = [[str(c).replace("|", "\\|") for c in r] for r in [head] + rows]
    rule = ["---"] * left + ["---:"] * (len(head) - left)
    return "\n".join("| " + " | ".join(r) + " |" for r in [cells[0], rule] + cells[1:]) + "\n"


def gate_text(g):
    return "%s: %d of 9 conditions, %d lengths" % ("pass" if g["pass"] else "fail",
                                                   g["conditions"], g["lengths"])


def gap_text(o):
    if "G\tall\tfit 1" in o["not"]:
        return o["not"]["G\tall\tfit 1"]
    g = o["G"][("all", "fit 1")]
    if not g["lengths"]:
        return "no lengths"
    if not g["reported"]:
        return "no gap to close, %d lengths" % g["lengths"]
    return "%s [%s, %s], %d lengths" % (percent(g["G"]), bound(g["lo"]), bound(g["hi"]),
                                        g["lengths"])


def confirm_text(o):
    if o["confirm"] is None:
        return o["not"].get("confirm_G", "no report")
    lo, hi, verdict = o["confirm"]
    return verdict if lo is None or hi is None else \
        "%s: the difference from test-A is in [%s, %s]" % (verdict, bound(lo), bound(hi))


def claim_text(o, pair):
    slower = [c[1] for c in o["claims"].get(pair, [])]
    if pair not in o["family"]:
        return [NAMES[pair], o["not"].get("claims\t%s vs b2_1" % pair, "no report"), "", "", ""]
    return [NAMES[pair], o["family"][pair][0], slower.count(pair), slower.count("b2_1"),
            slower.count("withheld")]


def gate_tables(g):
    s = "Gate set: %d lengths (%s).\n\n" % (
        g["lengths"], ", ".join("%s %d" % c for c in g["classes"]))
    s += md(["Session", "Fit", "D", "M (floor)", "Δ", "Lower bound", "Two-sided 95%"],
            [[r["session"], r["fit"]] + [signed(r[k]) for k in ("D", "M", "delta", "lower")] +
             ["[%s, %s]" % (signed(r["lo"]), signed(r["hi"]))] for r in g["rows"]], 2)
    return s + left_out_table(g["left_out"], g["set"])


def left_out_table(rows, letter):
    if not rows:
        return "\nNo length was left out.\n"
    head = ["Left out: N", "Class", "Why"] + ["ln ratio, %s%d" % (letter, k) for k in (1, 2, 3)]
    return "\n" + md(head, [[n, c, why] + [signed(v) for v in r] for n, c, why, r in rows], 3)


def outcome_tables(o):
    letter, s = o["set"], ""
    if o["G"]:
        rows = []
        for (group, fit), g in o["G"].items():
            name = GROUP_NAMES[group] + (", " + fit if group == "all" else "")
            if not g["lengths"]:
                rows.append([name, 0, "no lengths", "", ""])
                continue
            each = [o["G_session"][(group, fit, "%s%d" % (letter, k))][0] for k in (1, 2, 3)]
            rows.append([name, g["lengths"],
                         percent(g["G"]) if g["reported"] else "no gap to close",
                         "[%s, %s]" % (bound(g["lo"]), bound(g["hi"])) if g["reported"] else "",
                         " / ".join(percent(v) for v in each)])
        s += "**G, the share of the gap closed**\n\n" + md(
            ["Lengths", "How many", "G", "Two-sided 95%",
             "%s1 / %s2 / %s3 alone" % (letter, letter, letter)], rows)
    else:
        s += "**G**: %s.\n" % o["not"]["G\tall\tfit 1"]
    s += left_out_table(o["left_out"], letter)
    if o["regret"]:
        s += "\n**Regret: the time over the best plan's, less 1**\n\n" + md(
            ["Planner", "Lengths", "Geometric mean", "p95", "Largest", "at N"],
            [[NAMES[p], r["lengths"], percent(r["geo"]), percent(r["p95"]), percent(r["max"]),
              r["max_n"]] for p, r in o["regret"].items()])
        groups = list(dict.fromkeys(g for g, _ in o["group_regret"]))
        cell = o["group_regret"]
        s += "\nIts geometric mean by group (B2's p95 last):\n\n" + md(
            ["Group"] + [NAMES[p] for p in o["regret"]] + ["B2 (1), p95"],
            [[GROUP_NAMES[g]] +
             [percent(cell[(g, p)]["geo"]) if (g, p) in cell else "NA" for p in o["regret"]] +
             [percent(cell[(g, "b2_1")]["p95"])] for g in groups])
    else:
        s += "\n**Regret**: %s.\n" % o["not"].get("regret", "no report")
    t, e = o["tau"], o["error"]
    s += "\n**The model's order and its error**\n\n" + md(
        ["Outcome", "Median", "Other quantiles", "Over"],
        [["Kendall τ_b, predicted against measured", signed(t["median"], 3),
          "IQR %s to %s" % (signed(t["lo"], 3), signed(t["hi"], 3)),
          "%d lengths (%d skipped)" % (t["lengths"], t["skipped"])],
         ["Kendall τ_b, session against session", signed(t["ref"], 3),
          "IQR %s to %s" % (signed(t["ref_lo"], 3), signed(t["ref_hi"], 3)), "the same"],
         ["Prediction error, |ln|", signed(e["median"], 3), "p95 " + signed(e["p95"], 3),
          "%d values" % e["count"]]])
    if o["planning"]:
        some = [p for p in o["planning"] if p["lengths"]]
        s += "\n**Planning time**\n\n" + md(
            ["Clock", "Planner", "Lengths", "Median", "IQR", "p95"],
            [[CLOCKS[p["clock"]], NAMES[p["planner"]], p["lengths"], duration(p["median"]),
              "%s to %s" % (duration(p["lo"]), duration(p["hi"])), duration(p["p95"])]
             for p in some], 2)

        def calls(v):
            return "NA" if v is None else "never" if math.isinf(v) else \
                "{:,.0f}".format(v) if v < 1e7 else "%.2g" % v
        s += "\n**Break-even calls**\n\n" + md(
            ["Clock", "Pair", "Plans", "Lengths", "0", "Finite", "Never", "No time", "Median",
             "IQR", "p95"],
            [[CLOCKS[b["clock"]], " over ".join(NAMES[x] for x in b["pair"].split(" over ")),
              b["plans"], b["lengths"], b["zero"], b["finite"], b["never"], b["no_time"],
              calls(b["median"]), "%s to %s" % (calls(b["lo"]), calls(b["hi"])), calls(b["p95"])]
             for b in o["break_even"]], 3)
    else:
        s += "\n**Planning time and break-even calls**: %s.\n" % o["not"].get("planning",
                                                                                "no report")
    bands = ["[8, 2⁸)", "[2⁸, 2¹²)", "[2¹², 2¹⁶)", "[2¹⁶, 2²⁰]"]
    s += "\n**Per-length claims against B2, fit 1** (complete tables in the claims files)\n\n" + \
        md(["X", "Family", "X slower", "B2 slower", "Withheld"],
           [claim_text(o, p) for p in PAIRS])
    s += "\nTheir calibration, on the twin:\n\n" + md(
        ["Band of N", "Pairs", "Fired", "Expected share", "P(as many or more)", "Claims"],
        [[bands[b], pairs, fired, percent(p0), "%.3g" % tail, claims]
         for b, pairs, fired, p0, tail, claims in o["calibration"]])
    return s


def claims_file(o, version):
    letter = o["set"]
    s = "# The per-length claims, %s1 to %s3, %s\n\n" % (letter, letter, VERSIONS[version])
    s += ("<!-- Made by tools/plot.py. Do not edit. -->\n\nOne complete table per pair, as "
          "`docs/prereg.md` §6 asks: every length of the family where one of the two is declared "
          "slower, or would be if its band's calibration allowed claims (withheld). At every other "
          "length of the family no claim is made.\n")
    for p in PAIRS:
        s += "\n## %s against B2 (1)\n\n" % NAMES[p]
        if p not in o["family"]:
            s += o["not"].get("claims\t%s vs b2_1" % p, "no report") + ".\n"
            continue
        s += "Family: %d lengths. Claims made: %d.\n" % o["family"][p]
        if o["claims"].get(p):
            s += "\n" + md(["N", "Slower"] + ["p (Holm), %s%d" % (letter, k) for k in (1, 2, 3)] +
                           ["Median ln ratio, %s%d" % (letter, k) for k in (1, 2, 3)],
                           [[n, NAMES.get(slower, slower)] + ["%.2g" % v for v in ps] +
                            [signed(v) for v in med] for n, slower, ps, med in o["claims"][p]], 2)
    return s


# ---- One set's directory ------------------------------------------------------------------------


def read(path):
    with open(path, encoding="utf-8") as fh:
        return fh.read()


def report_in(path, parse):
    try:
        return parse(read(path))
    except Refused as why:
        raise Refused("%s: %s" % (path, why)) from None


def variant_of(r):
    """Which lengths a report was made without, as the variant's name."""
    return "-" + r["without"] if r["without"] else ""


def load_attempts(d, x):
    """attempts.tsv, and the reports of each attempt that has statistics of its own."""
    path = os.path.join(d, "attempts.tsv")
    x["attempts"], x["beside"] = [], []
    if not os.path.exists(path):
        return
    x["attempts"] = table(path, ["slot", "attempt", "outcome"])
    for a in x["attempts"]:
        if not re.fullmatch(r"([SET][123]-[0-9]+ ?){3}", a["statistics"]):
            continue
        who = "%s-%s" % (a["slot"], a["attempt"])
        own = {"who": who, "with": a["statistics"]}
        for kind, parse, letters in (("gate", parse_gate, "ST"),
                                     ("outcomes", parse_outcomes, "ET")):
            if a["slot"][0] in letters:
                own[kind] = report_in(os.path.join(d, "%s.%s.txt" % (who, kind)), parse)
                if own[kind]["set"] != a["slot"][0] or variant_of(own[kind]):
                    raise Refused("%s: %s's %s report is another one's" % (d, who, kind))
        x["beside"].append(own)


def load(d):
    """Every report in d by (version, variant), and what goes with them."""
    x = {"dir": d, "gate": {}, "outcomes": {}, "text": {}, "written_why": None, "data": {}}
    load_attempts(d, x)
    for version in VERSIONS:
        for variant in VARIANTS:
            for kind, parse in (("gate", parse_gate), ("outcomes", parse_outcomes)):
                path = os.path.join(d, kind + version + variant + ".txt")
                if kind == "outcomes" and variant == "-above-64" or not os.path.exists(path):
                    continue
                r = report_in(path, parse)
                if variant_of(r) != variant:  # the report must be the one its name says
                    raise Refused("%s holds the report of another choice of lengths: %s" %
                                  (path, VARIANTS.get(variant_of(r), variant_of(r))))
                x[kind][(version, variant)] = r
                x["text"][(kind, version, variant)] = read(path)
    if not x["gate"] and not x["outcomes"] and x["attempts"] and \
            all(a["statistics"] != "the set's" for a in x["attempts"]):
        x["set"] = x["attempts"][0]["slot"][0]  # a slot ended without a session
        return x
    letters = {r["set"] for kind in ("gate", "outcomes") for r in x[kind].values()}
    main = [k for k in ("gate", "outcomes") if ("", "") in x[k]]
    if len(letters) != 1 or not main:
        raise Refused("%s: not the reports of one set, gate.txt or outcomes.txt among them" % d)
    x["set"] = letters.pop()
    if main != {"S": ["gate"], "E": ["outcomes"], "T": ["gate", "outcomes"]}[x["set"]]:
        raise Refused("%s: set %s needs %s" % (d, x["set"], {"S": "gate.txt", "E": "outcomes.txt",
                                                             "T": "gate.txt and outcomes.txt"}
                                               [x["set"]]))
    path = os.path.join(d, "sessions.tsv")
    if os.path.exists(path):
        x["sessions"] = table(path, ["session", "attempt"])
        why = ["%s: %s" % (r["session"], r["as_written"].split(": ", 1)[-1])
               for r in x["sessions"] if r["as_written"] != "computed"]
        x["written_why"] = "not computed: " + "; ".join(why) if why else None
        has = any(v == "-written" for k in ("gate", "outcomes") for v, _ in x[k])
        if bool(why) == has:
            raise Refused("%s: sessions.tsv says the outcomes as written %s be computed, and their "
                          "reports are %s" % (d, *(("cannot", "there") if why else
                                                   ("can", "missing"))))
    for (version, variant), o in x["outcomes"].items():
        plans, times = (os.path.join(d, "plans.tsv"), os.path.join(d, "times%s.tsv" % version))
        if variant:
            continue
        for path in (plans, times):
            if not os.path.exists(path):
                raise Refused("%s is missing" % path)
        x["data"][version] = lengths_of(plans, times, x["set"])
        try:
            check(o, x["data"][version])
        except Refused as why:
            raise Refused("%s: %s" % (d, why)) from None
    return x


def versions_of(x):
    """The versions to show: as written first, and once only when the two are the same."""
    kinds = [k for k in ("gate", "outcomes") if ("", "") in x[k]]
    if not kinds:
        return []
    if any(("-written", "") not in x[k] for k in kinds):
        return [""]
    return ["-written"] if all(x["text"][(k, "-written", "")] == x["text"][(k, "", "")]
                               for k in kinds) else ["-written", ""]


def figures(x, say):
    """Name to Svg, for every figure that x's reports give."""
    out = {}
    for version in versions_of(x):
        end = "-%s%s" % (x["set"], version)
        o = x["outcomes"].get((version, ""))
        jobs = []
        if (version, "") in x["gate"]:
            jobs.append(("gate", lambda v=version: gate_figure(x["gate"][(v, "")], v)))
        if o is not None:
            data = x["data"][version]
            if o["G"]:
                jobs += [("gap", lambda o=o, v=version: gap_figure(o, v)),
                         ("regret", lambda o=o, v=version: regret_figure(o, v))]
            else:
                say("%s: no G or regret figure: %s" % (end[1:], o["not"]["G\tall\tfit 1"]))
            if o["planning"]:
                jobs.append(("planning", lambda o=o, v=version: planning_figure(o, v)))
            else:
                say("%s: no planning figure: %s" % (end[1:], o["not"].get("planning")))
            jobs.append(("prediction", lambda o=o, d=data, v=version: prediction_figure(o, d, v)))
            for role in PAIRS:
                if role in o["family"]:
                    jobs.append(("ratio-" + role, lambda o=o, d=data, r=role, v=version:
                                 ratio_figure(o, d, r, v)))
        for name, draw in jobs:
            try:
                out[name + end] = draw()
            except Refused as why:
                say("%s: no %s figure: %s" % (end[1:], name, why))
    return out


def headline(sets):
    """The first table: each verdict as written, then with the deviations."""
    rows = []

    def row(x, kind, variant, what, words):
        now, then = x[kind].get(("", variant)), x[kind].get(("-written", variant))
        if now is None:
            return
        same_text = then is not None and x["text"][(kind, "-written", variant)] == \
            x["text"][(kind, "", variant)]
        first = words(then) if then is not None else x["written_why"] or "no report as written"
        name = what if not variant else "%s (%s)" % (what, VARIANTS[variant])
        rows.append([name, first, "the same" if same_text else words(now)])

    for x in sets:
        s = x["set"]
        if not versions_of(x):
            for letters, what, said in (
                    ("ST", "The gate" if s == "S" else "The gate on test-B", "does not pass"),
                    ("ET", "G, the share of the gap closed, " + SETS[s], "not computed")):
                if s in letters:
                    rows.append([what, said + ": a slot ended without a session", "the same"])
        for variant in VARIANTS:
            row(x, "gate", variant, "The gate" if s == "S" else "The gate on test-B", gate_text)
        for variant in VARIANTS:
            row(x, "outcomes", variant, "G, the share of the gap closed, " + SETS[s], gap_text)
            if s == "T":
                row(x, "outcomes", variant, "Does test-B confirm G?", confirm_text)
    return md(["Outcome", "As written in `prereg-v1`", "With the deviations"], rows, 3)


def beside_table(own):
    """The attempts that are no session, each in its own slot's place (docs/reader.md section 6)."""
    rows = []
    for a in own:
        row = [a["who"], a["with"], "", "", ""]
        if "gate" in a:
            low = [r["lower"] for r in a["gate"]["rows"] if r["lower"] is not None]
            row[2] = "%d of 9 above 0 (%s to %s), %d lengths" % (
                a["gate"]["conditions"], signed(min(low)), signed(max(low)),
                a["gate"]["lengths"]) if low else "no lengths"
        if "outcomes" in a:
            regret = a["outcomes"]["regret"].get("b2_1")
            row[3] = gap_text(a["outcomes"])
            row[4] = percent(regret["geo"]) if regret and regret["lengths"] else "NA"
        rows.append(row)
    return ("\nThe attempts with statistics of their own. These are descriptive: no verdict comes "
            "from them.\n\n" + md(["Attempt", "Read with", "The gate's lower bounds", "G",
                             "B2 (1)'s regret"], rows, 5))


def tables_file(sets):
    s = ("# The evaluation's tables\n\n<!-- Made by tools/plot.py. Do not edit. -->\n\n"
         "Every number comes from the reports of `fcp_gate` and `fcp_outcomes`, rounded. Intervals "
         "are two-sided and 95%. `docs/figures.md` says what each planner is.\n\n## Headline\n\n")
    s += headline(sets)
    for x in sets:
        s += "\n## Slots %s1 to %s3: %s\n" % (x["set"], x["set"], SETS[x["set"]])
        if "sessions" in x:
            s += "\n" + md(["Session", "Attempt", "Lengths", "Missing", "Batches", "Still flagged",
                            "Not run", "As written"],
                           [[r[k] for k in ("session", "attempt", "lengths", "lengths_missing",
                                            "logical_batches", "still_flagged", "batches_not_run",
                                            "as_written")] for r in x["sessions"]])
        if x["attempts"]:
            s += "\nEvery attempt:\n\n" + md(
                ["Slot", "Attempt", "Outcome", "Completed", "Missing", "Its statistics", "Why"],
                [[r[k] for k in ("slot", "attempt", "outcome", "completed", "missing", "statistics",
                                 "why")] for r in x["attempts"]], 7)
        if x["beside"]:
            s += beside_table(x["beside"])
        shown = versions_of(x)
        for version in shown:
            title = VERSIONS[version]
            if shown == ["-written"]:
                title += ", and the same with the deviations"
            s += "\n### %s\n" % (title[0].upper() + title[1:])
            if (version, "") in x["gate"]:
                s += "\n" + gate_tables(x["gate"][(version, "")])
            if (version, "") in x["outcomes"]:
                s += "\n" + outcome_tables(x["outcomes"][(version, "")])
    return s


def main(argv):
    if len(argv) < 3 or argv[0] != "--out" or any(a.startswith("-") for a in argv[2:]):
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    out, dirs = argv[1], argv[2:]
    if os.path.lexists(out):
        print("plot.py: %s exists" % out, file=sys.stderr)
        return 2
    try:
        sets = [load(d) for d in dirs]
        letters = [x["set"] for x in sets]
        if len(set(letters)) != len(letters):
            raise Refused("two directories of one set")
        sets.sort(key=lambda x: "SET".index(x["set"]))
        files = {"tables.md": tables_file(sets)}
        for x in sets:
            for name, svg in figures(x, lambda words: print("plot.py: " + words)).items():
                for theme in THEMES:
                    files[name + theme + ".svg"] = svg.render(theme)
            for version in versions_of(x):
                if (version, "") in x["outcomes"]:
                    files["claims-%s%s.md" % (x["set"], version)] = \
                        claims_file(x["outcomes"][(version, "")], version)
    except (Refused, OSError, KeyError, UnicodeDecodeError) as why:
        said = "no %s where one was expected" % why if isinstance(why, KeyError) else why
        print("plot.py: %s" % said, file=sys.stderr)
        return 1
    os.makedirs(out)
    for name, text in files.items():
        with open(os.path.join(out, name), "w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)
    print("plot.py: %d files in %s" % (len(files), out))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
