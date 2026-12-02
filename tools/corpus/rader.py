"""The Rader corpus for the differential test of the C++ lowering (tests/rader_test.cpp).

tools/planner_corpus.py --family rader OUT_DIR loads this file and writes what cases() yields:
(name, blob bytes, index fields), the blobs built by tools/lowerings/lower_rader.py. Each
index.tsv line is

    name  group  p  form  m  n2  fuse  child  inverse  in_place  kernels

    group     which cases (below)
    p         the plan's length, an odd prime
    form      a (unpadded) or b (padded)
    m         form b: the M the case asks for, or 0 for the default, the smallest 7-smooth length
              >= 2p - 3 (the C++ option has the same convention); form a: 0
    n2        the length of the two transforms: p - 1 in form a, M in form b
    fuse      0 or 1: the kernel CMUL folded into the second transform's first pass, at every
              level where that pass is a fixed radix (and nowhere else)
    child     a or b: the form of the nested blocks (no effect in form b, which never nests)
    inverse, in_place   0 or 1
    kernels   the plan's kernel tables, "id:len" for each, in id order, comma-separated

The kernel tables are the ones whose values the model computes with its own FFT (kernel_spectrum)
and the C++ planner with kernel_fft, so the two agree to rounding in norm, not entry by entry to a
few ulps as the tables of roots do, and the C++ test needs to know which they are. The model does
not say, so _build records the ids _Lowerer.kernel returns while the plan is lowered: there is one
for each nesting level of the plan.

The cases, in this order:
  - the 393 plans of the model's self-test (_selftest), in its groups: small (every odd prime
    p <= 257 in forms a and b, both directions), large (521 and 1031), fused, pow2 (form b at the
    power of two), in_place, p859 and p2663 (twiddle CMULs), chains_a and chains_b (nested blocks,
    down to six levels, with children of form a and of form b);
  - options (OPTION_CASES): what the self-test's groups never combine. Nested blocks with each of
    fuse, child, IN_PLACE and the direction: 167 = 2*83 + 1; 509 = 4*127 + 1, whose nested block
    is foldable in form a; 839 = 2*419 + 1, whose nested block on two vectors has a twiddle CMUL,
    the only op with four loops; 1607 = 2*11*73 + 1, a twiddle CMUL after the nested pass. Form a
    folded or not, and form b at the default M, at one that is neither the smallest nor a power
    of two, and at the power of two, each with fuse, IN_PLACE and the direction.
GROUP_COUNTS holds the counts, cases() checks them before it yields anything, and the C++ test
asserts them too, so an empty or short corpus cannot pass.

The corpus holds test lengths (docs/prereg.md section 2): the C++ test that reads it is one
aggregate case, which prints nothing per length.

Not named lower_*: the lint job runs every tools/lowerings/lower_*.py as a self-test, and this is
a case list, not a model.
"""

import lower_rader as LR  # tools/lowerings, on sys.path through tools/planner_corpus.py

GROUP_COUNTS = {"small": 216, "large": 8, "fused": 62, "pow2": 54, "in_place": 32, "p859": 4,
                "p2663": 2, "chains_a": 8, "chains_b": 7, "options": 96}

CHAINS = (509, 1019, 2039, 4079, 2879)  # lower_rader.py's _selftest
IN_PLACE = (3, 5, 17, 37, 67, 97, 167, 257)
BOTH = (False, True)

# options: (p, form, the Ms of form b (0: the default), the child forms).
OPTION_CASES = ((167, "a", (0,), "ab"), (509, "a", (0,), "ab"), (839, "a", (0,), "ab"),
                (1607, "a", (0,), "ab"), (127, "a", (0,), "a"), (89, "b", (0, 189, 256), "a"))


def _requests():
    """(group, p, form, the keywords of lower_rader that are not at their defaults)."""
    small = LR._primes(3, 257)
    for form in "ab":
        for inv in BOTH:
            for p in small:
                yield "small", p, form, dict(inverse=inv)
    for p in (521, 1031):
        for form in "ab":
            for inv in BOTH:
                yield "large", p, form, dict(inverse=inv)
    for p in small + [521, 1031]:
        for form in "ab":
            if LR.fusable(p - 1 if form == "a" else LR.padded_length(p)):
                yield "fused", p, form, dict(fuse=True)
    for p in small:
        yield "pow2", p, "b", dict(inverse=True, m=LR.padded_length(p, power_of_two=True))
    for p in IN_PLACE:
        for form in "ab":
            for inv in BOTH:
                yield "in_place", p, form, dict(in_place=True, inverse=inv)
    for inv in BOTH:
        for fuse in BOTH:
            yield "p859", 859, "a", dict(inverse=inv, fuse=fuse)
    for inv in BOTH:
        yield "p2663", 2663, "a", dict(inverse=inv)
    for p in CHAINS:
        for inv in BOTH:
            if p <= 2039 or not inv:
                yield "chains_a", p, "a", dict(inverse=inv)
    for p in CHAINS + (167, 1031):
        yield "chains_b", p, "a", dict(child="b")
    for p, form, ms, children in OPTION_CASES:
        for m in ms:
            for child in children:
                for fuse in BOTH:
                    for in_place in BOTH:
                        for inv in BOTH:
                            yield "options", p, form, dict(m=m or None, child=child, fuse=fuse,
                                                           in_place=in_place, inverse=inv)


def _build(p, form, **kw):
    """The model's builder for one request, and its kernel tables {id: length}."""
    kernels = {}
    lower_kernel = LR._Lowerer.kernel

    def recorded(self, q, g, n2):
        table = lower_kernel(self, q, g, n2)
        kernels[table] = n2
        return table

    LR._Lowerer.kernel = recorded
    try:
        return LR.lower_rader(p, form, **kw), kernels
    finally:
        LR._Lowerer.kernel = lower_kernel


def _case(group, p, form, kw):
    b, kernels = _build(p, form, **kw)
    m = kw.get("m") or 0
    n2 = p - 1 if form == "a" else (m or LR.padded_length(p))
    fuse, child = kw.get("fuse", False), kw.get("child", "a")
    inverse, in_place = kw.get("inverse", False), kw.get("in_place", False)
    name = "rader_%s_%d%s_m%d_%s%d%d%d" % (group, p, form, m, child, fuse, inverse, in_place)
    return name, b.blob(), [group, p, form, m, n2, int(fuse), child, int(inverse), int(in_place),
                            ",".join("%d:%d" % kv for kv in sorted(kernels.items()))]


def cases():
    """Yields (name, blob bytes, index fields after the name), in the order above. The group counts
    are checked before any plan is built, so a short corpus writes nothing."""
    requests = list(_requests())
    counts = {}
    for group, _, _, _ in requests:
        counts[group] = counts.get(group, 0) + 1
    if counts != GROUP_COUNTS:
        raise ValueError("Rader corpus: group counts %r, not %r" % (counts, GROUP_COUNTS))
    for request in requests:
        yield _case(*request)
