"""The Rader corpus for the differential test of the C++ lowering (tests/rader_test.cpp).

tools/planner_corpus.py --family rader OUT_DIR loads this file and writes what cases() yields:
(name, blob bytes, index fields), the blobs built by tools/lowerings/lower_rader.py.

M2 PR P5 fills it, with the cases, the index columns they need and the exact count of each group
of cases, which its C++ test asserts so that an empty corpus cannot pass. Until then it has no
cases, and the ctest fixture planner_corpus_rader writes an empty index.tsv.

Not named lower_*: the lint job runs every tools/lowerings/lower_*.py as a self-test, and this is
a case list, not a model.
"""


def cases():
    """Yields (name, blob bytes, index fields after the name); none yet."""
    return iter(())
