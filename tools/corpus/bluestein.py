"""The Bluestein corpus for the differential test of the C++ lowering (tests/bluestein_test.cpp).

tools/planner_corpus.py --family bluestein OUT_DIR loads this file and writes what cases() yields:
(name, blob bytes, index fields), the blobs built by tools/lowerings/lower_bluestein.py. Each
index.tsv line is

    name  group  n  m  length  inner  inverse  in_place  kernels

    group     which cases (below)
    n         the plan's length
    m         the M the case asks for, or 0 for the default, the smallest 7-smooth length >= 2n - 1
              (the C++ option has the same convention)
    length    M itself, the length of the two transforms
    inner     auto, generic or stockham, as the model's `inner`
    inverse, in_place   0 or 1
    kernels   the plan's kernel table, as "id:len"

The kernel table is the one whose values the model computes with its own FFT (kernel_spectrum) and
the C++ planner with kernel_fft, so the two agree to rounding in norm, not entry by entry to a few
ulps as the tables of roots do, and the C++ test needs to know which it is. The model does not say,
so _build records the id its builder gives the table that kernel_spectrum computed.

The cases, in this order:
  - the plans of the model's self-test (_selftest), in its groups: small (n = 2..300, both
    directions, M smallest and the power of two), large (509, 1000, 1031 and 2039, the same), n1
    (n = 1, the same), in_place (n = 2..64, both directions, M smallest) and stockham (Stockham
    passes forced, M <= 64, n = 2..32, both directions and both M);
  - options (OPTION_CASES): what those groups never combine, for five n, each in both directions and
    both placements: an M that is neither the smallest nor a power of two, the inner transform asked
    for by name, IN_PLACE with every M and every inner, and n = 1 with each of them.
GROUP_COUNTS holds the counts, cases() checks them before it yields anything, and the C++ test
asserts them too, so an empty or short corpus cannot pass.

The corpus holds test lengths (docs/prereg.md section 2): the C++ test that reads it is one
aggregate case, which prints nothing per length.

Not named lower_*: the lint job runs every tools/lowerings/lower_*.py as a self-test, and this is
a case list, not a model.
"""

import lower_bluestein as LB  # tools/lowerings, on sys.path through tools/planner_corpus.py

GROUP_COUNTS = {"small": 1196, "large": 16, "n1": 4, "in_place": 126, "stockham": 124,
                "options": 136}

LARGE = (509, 1000, 1031, 2039)  # lower_bluestein.py's _selftest
BOTH = (False, True)

# options: (n, the Ms (0: the default), the inner transforms). The default M is 1, 3, 54, 70 and
# 270. Both parities of k, the passes of one transform, occur at M <= 64 (54 = 3*3*3*2, 56 = 8*7,
# 60 = 5*4*3, 63 = 7*3*3, 64 = 16*4) and above (70 = 7*5*2, 81 = 3*3*3*3, 128 = 16*8,
# 270 = 5*3*3*3*2, 343 = 7*7*7, 486 = 3*3*3*3*3*2, 512 = 16*16*2): the kernel CMUL is in place on
# one buffer for an odd k and on the other for an even k.
EVERY = ("auto", "generic", "stockham")
OPTION_CASES = ((1, (0,), EVERY), (2, (0, 4), EVERY), (27, (0, 56, 60, 63, 64), EVERY),
                (33, (0, 81, 128), ("auto", "stockham")), (129, (0, 343, 486, 512), ("auto",)))


def _requests():
    """(group, n, the m of the index, the keywords of build_bluestein not at their defaults)."""
    def both_ms(n):
        yield 0, {}
        yield LB.choose_m(n, "pow2"), dict(choice="pow2")

    for group, lengths in (("small", range(2, 301)), ("large", LARGE), ("n1", (1,))):
        for inv in BOTH:
            for n in lengths:
                for m, kw in both_ms(n):
                    yield group, n, m, dict(kw, inverse=inv)
    for inv in BOTH:
        for n in range(2, 65):
            yield "in_place", n, 0, dict(in_place=True, inverse=inv)
    for inv in BOTH:
        for n in range(2, 33):
            for m, kw in both_ms(n):
                yield "stockham", n, m, dict(kw, inner="stockham", inverse=inv)
    for n, ms, inners in OPTION_CASES:
        for m in ms:
            for inner in inners:
                for in_place in BOTH:
                    for inv in BOTH:
                        yield "options", n, m, dict(M=m or None, inner=inner, in_place=in_place,
                                                    inverse=inv)


class _Spectrum(list):
    """What kernel_spectrum returned, so that the builder call that stores it can be told apart."""


def _build(n, **kw):
    """The model's builder and info for one request, and the id of its kernel table."""
    ids = []
    spectrum, complex_table = LB.kernel_spectrum, LB.fm.Builder.complex_table

    def recorded(self, values):
        table = complex_table(self, values)
        if isinstance(values, _Spectrum):
            ids.append(table)
        return table

    LB.kernel_spectrum = lambda *args: _Spectrum(spectrum(*args))
    LB.fm.Builder.complex_table = recorded
    try:
        b, info = LB.build_bluestein(n, **kw)
    finally:
        LB.kernel_spectrum = spectrum
        LB.fm.Builder.complex_table = complex_table
    if len(ids) != 1:
        raise ValueError("Bluestein corpus: n = %d has %d kernel tables, not 1" % (n, len(ids)))
    return b, info, ids[0]


def _case(group, n, m, kw):
    b, info, kernel = _build(n, **kw)
    inner = kw.get("inner", "auto")
    inverse, in_place = kw.get("inverse", False), kw.get("in_place", False)
    name = "bluestein_%s_%d_m%d_%s_%d%d" % (group, n, m, inner, inverse, in_place)
    return name, b.blob(), [group, n, m, info["M"], inner, int(inverse), int(in_place),
                            "%d:%d" % (kernel, info["M"])]


def cases():
    """Yields (name, blob bytes, index fields after the name), in the order above. The group counts
    are checked before any plan is built, so a short corpus writes nothing."""
    requests = list(_requests())
    counts = {}
    for group, _, _, _ in requests:
        counts[group] = counts.get(group, 0) + 1
    if counts != GROUP_COUNTS:
        raise ValueError("Bluestein corpus: group counts %r, not %r" % (counts, GROUP_COUNTS))
    for request in requests:
        yield _case(*request)
