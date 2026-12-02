"""The Good-Thomas corpus for the differential test of the C++ lowering (tests/goodthomas_test.cpp).

tools/planner_corpus.py --family goodthomas OUT_DIR loads this file and writes what cases() yields:
(name, blob bytes, index fields), the blobs built by tools/lowerings/lower_goodthomas.py. Each
index.tsv line is

    name  group  form  n  n1  n2  p  q  variant  inverse  in_place

    group     sample: the numeric sample of the model's self-test; ct: its composition cases
    form      gt (lower_gt) or gtct (lower_gt_ct)
    n         the transform length, n1 * n2
    n1, n2    the two coprime factors; for gtct, n2 = p * q
    p, q      gtct: the two Cooley-Tukey radices of n2; 0 for gt
    variant   gt: scratch, direct or rotated; gtct: scratch (lower_gt_ct has one layout: the
              scratch lowering of section 5 with a Cooley-Tukey sub-plan,
              docs/lowerings/good-thomas.md section 7)
    inverse, in_place   0 or 1

The cases, in this order:
  - sample: every coprime split of every n in the model's numeric sample (sample_lengths: 110 n,
    286 splits), in the five modes the format accepts (MODES: scratch, scratch with IN_PLACE,
    direct, rotated, rotated with IN_PLACE) and both directions: 2860 cases;
  - ct: the four lower_gt_ct shapes of the self-test (_test_composition) and two with a generic
    p (CT_SHAPES), with and without IN_PLACE, both directions: 24 cases.
GROUP_COUNTS holds those counts, cases() checks them before it yields anything, and the C++ test
asserts them too, so an empty or short corpus cannot pass.

The corpus holds test lengths (docs/prereg.md section 2): the C++ test that reads it is one
aggregate case, which prints nothing per length.

Not named lower_*: the lint job runs every tools/lowerings/lower_*.py as a self-test, and this is
a case list, not a model.
"""

import lower_goodthomas as GT  # tools/lowerings, on sys.path through tools/planner_corpus.py

# The shapes (n1, p, q). First those of lower_goodthomas.py's _test_composition, each with a fixed
# p: fixed q with TW_IN (9 * 128, 3 * 256) and generic q with the twiddle CMUL (5 * 72, 7 * 100).
# Then two with a generic p, so the corpus holds the order lower_gt_ct makes the first pass's
# roots table in, before the twiddles: 4 * (11 * 7) = 308 with a fixed q, and 3 * (11 * 11) = 363
# with p = q generic, which makes two roots tables of radix 11. Both n, and every factor of
# them, are non-test lengths.
CT_SHAPES = ((9, 16, 8), (5, 8, 9), (3, 16, 16), (7, 4, 25), (4, 11, 7), (3, 11, 11))

GROUP_COUNTS = {"sample": 2860, "ct": 24}
SAMPLE_LENGTHS = 110


def _sample_cases():
    sample = GT.sample_lengths(GT.eligible_lengths())
    if len(sample) != SAMPLE_LENGTHS:
        raise ValueError("Good-Thomas corpus: the sample has %d n, not %d"
                         % (len(sample), SAMPLE_LENGTHS))
    for n in sample:
        for n1, n2 in GT.coprime_splits(n):
            for variant, in_place in GT.MODES:
                for inverse in (False, True):
                    name = "gt_%dx%d_%s_%d%d" % (n1, n2, variant, inverse, in_place)
                    b = GT.lower_gt(n1, n2, inverse, in_place, variant)
                    yield ("sample", name, b.blob(),
                           ["gt", n, n1, n2, 0, 0, variant, int(inverse), int(in_place)])


def _ct_cases():
    for n1, p, q in CT_SHAPES:
        for in_place in (False, True):
            for inverse in (False, True):
                name = "gtct_%dx%dx%d_%d%d" % (n1, p, q, inverse, in_place)
                b = GT.lower_gt_ct(n1, p, q, inverse, in_place)
                yield ("ct", name, b.blob(),
                       ["gtct", n1 * p * q, n1, p * q, p, q, "scratch", int(inverse),
                        int(in_place)])


def cases():
    """Yields (name, blob bytes, index fields after the name), in the order above. The whole list
    is built and its group counts checked first, so a short corpus writes nothing."""
    out = list(_sample_cases()) + list(_ct_cases())
    counts = {}
    for group, _, _, _ in out:
        counts[group] = counts.get(group, 0) + 1
    if counts != GROUP_COUNTS:
        raise ValueError("Good-Thomas corpus: group counts %r, not %r" % (counts, GROUP_COUNTS))
    for group, name, blob, fields in out:
        yield name, blob, [group] + fields
