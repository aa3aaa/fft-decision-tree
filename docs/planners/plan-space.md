# The plan space: counting, ranks and uniform draws

Status: **PR C of M4, first part.** This is the counting DP, plan enumeration by rank and the
uniform draw that `docs/plan.md` §3 (Stage B's random plans) and `docs/prereg.md` §6 (B4's plan
count, the audit sample) need. Stage B's sample ([sample.md](sample.md)), its timing tool
([stage-b.md](../stage-b.md)) and the fits ([fit.md](../fit.md)) were built on it.

- Code: `planner/natural.*` (an unsigned integer of any size) and `planner/plan_space.*`.
- Tests: `tests/plan_space_test.cpp`.
- Trees are written as `to_text` writes them (`fcp/planner/tree.hpp`).

None of this depends on the model: it reads no θ and times nothing. So it may run on any length,
test lengths included (`docs/prereg.md` §2, "Untimed work on test lengths": "the counting DP, plan
enumeration and the audit sampler"). The tests that run B2 against it use train and unlisted
lengths only.

## 1. What is counted

**The plans of a length** are the trees B2 searches at its root (`docs/planners/b2.md` §4 and §5).
Each tree lowers to exactly one plan for a given direction and placement. B2, B2⁻, B1′-fit, B3m and
B4 search the same trees, so this one space serves all of them.

**Which trees a place takes** depends on four things, all fixed by where the place sits in the tree:
- its length n;
- what it is:
  - any tree: the root, or a convolution's two transforms;
  - a split's pass: anything but a split;
  - a Good-Thomas factor: anything but a Good-Thomas node;
- whether its source is mapped, and whether its destination is mapped;
- whether it is the root of an IN_PLACE plan.

Strides do not matter: they change what a tree costs, not which trees there are. So the count has
far less state than B2's DP, which works over exact contexts.

**The kinds of tree** (`docs/plan.md` §3, candidates 1 to 8) at a place of length n:

| Kind | Trees |
|---|---|
| 1 codelet | `codelet n`, for n in {2, 3, 4, 5, 7, 8, 16} |
| 2 direct | `direct n`, for 1 ≤ n ≤ 64 |
| 3 split | every ordered split [r₁ … r_k], k ≥ 2, DIT and DIF, with one tree per pass. Pass 1 reads the place's source and the last pass writes its destination; every other source and destination is unmapped. A pass takes the trees a split's pass takes. Not offered in a pass |
| 4 Good-Thomas | variant scratch; every ordered sequence of k ≥ 2 pairwise coprime factors. Factor 1 reads through the input map (its source is mapped), the last factor writes through the output map (its destination is mapped), and any factor between has neither. Not offered as a factor |
| 5, 6 Rader | (a) with M = p − 1, (b) with each M of `convolution_lengths`. The first transform's source is mapped in form (a) only. The second transform is any tree, or, fused, a DIT split whose pass 1 is the codelet of a fixed radix |
| 7 Bluestein | each M of `convolution_lengths`; both transforms take any tree |
| 8 adapter | around a tree of kind 1 to 7 that the place takes, with the place's maps (below) |

**The adapters follow B2's rule.** `to_scratch` is offered only where the source is mapped or the
root is in place, and its child has an unmapped source. `in_place_by_copy` is offered only where the
destination is mapped or the root is in place, and its child has an unmapped destination. Anywhere
else, B2 leaves the adapter out because it never costs less than its child (θ ≥ 0), so the space
leaves it out too.

## 2. The counting DP

The count at a place is the sum over the seven kinds of three terms: the trees of that kind; the
`to_scratch` adapters around them, if offered; and the `in_place_by_copy` adapters around them, if
offered. Each kind's count is a product over its children's places:

- **Split** of n, at a place whose source is s and destination d: twice (DIT and DIF) the sum over
  each first radix a of T_pass(a; s, –) · R_d(n/a).
  - Here T_pass is the count at a pass, with the source and destination given, unmapped where "–".
  - R_d(b) is the count for the passes after the first, whose radices multiply to b:
    R_d(b) = Σ_{p | b, p < b} T_pass(p; –, –) · R_d(b/p) + T_pass(b; –, d).
  - Under DIF, pass 1 is twiddled and the last pass is free. Under DIT it is the other way round.
    The set of trees a pass takes is the same either way, so the DIT and DIF counts are equal.
- **Good-Thomas** of n: Σ over each first factor a with gcd(a, n/a) = 1 of
  T_factor(a; mapped, –) · G(n/a).
  - G(b) is the count for the remaining factors, which multiply to b:
    G(b) = Σ_{a | b, a < b, gcd(a, b/a) = 1} T_factor(a; –, –) · G(b/a) + T_factor(b; –, mapped).
- **Rader** of p, with M: T_any(M; mapped in form (a), –) · (T_any(M; –, –) + F(M)).
  - F(M) is the count of fused second transforms: Σ over each fixed radix a | M, a < M, of R_–(M/a).
- **Bluestein** with M: T_any(M; –, –)².

The recursion has no cycle: a convolution length is 7-smooth, so it never offers the padded
candidates itself (`docs/plan.md` §3). Counts outgrow 64 bits at small lengths, so they are
`natural`s. The DP memoises each count together with the blocks it sums (one per first radix,
factor or M), so taking a rank apart only compares and subtracts.

Some small counts, checked by hand in the tests (out of place / in place):

| n | Plans |
|---|---|
| 1 | 1 / 3 |
| 2 | 2 / 6 |
| 3 | 10 / 30 |
| 4 | 10 / 30 |
| 6 | 241 / 723 |
| 10 | 8 113 / 24 339 |

Their sources:
- **n = 3:** the codelet, the direct DFT, and 8 Rader (a) trees.
- **n = 6:** the direct DFT, 80 splits and 160 Good-Thomas trees.

## 3. Rank order

At every place, trees come in order of their kind, 1 to 7. An adapter takes its child's kind and
comes after the other trees of that kind: first the `to_scratch` adapters, then the
`in_place_by_copy` adapters. So at the root, each stratum of the audit sample is a run of
consecutive ranks. `plan_space::first_rank` gives where each run starts, and `count(n, in_place, k)`
gives its length.

Within a kind, trees come in B2's order of candidates:

- **Splits:**
  1. the first radix, ascending;
  2. DIT before DIF;
  3. then pass 1's tree;
  4. then the remaining passes in the same way (next radix ascending, its tree, the rest).
- **Good-Thomas:**
  1. the first factor, ascending;
  2. its tree;
  3. then the remaining factors in the same way.
- **Convolutions:**
  1. M, ascending;
  2. then the first transform's tree;
  3. then the second transform's tree: the unfused ones first, then the fused ones (Rader only).

Mixed radix throughout: in each product, the earlier child is the more significant digit.

`plan_space::at(n, in_place, r)` builds the tree of rank r. It records no `kernel_depth`, because
lowering records it. `plan_space::rank(t, in_place)` is the inverse, and ignores `kernel_depth`.

`rank` refuses anything outside the space with `std::invalid_argument`, for example:
- a split as a split's pass;
- a Good-Thomas node of another variant, or one as a Good-Thomas factor;
- an adapter where B2 offers none;
- a split not in the canonical form `tree.hpp` gives it;
- a convolution length that plan §3 does not offer.

## 4. The uniform draw

`uniform_below(c, next)` draws a rank below c as `docs/prereg.md` §6 draws the audit sample's ranks:
1. Let k be the number of 64-bit words needed to hold c − 1, at least 1.
2. Take k words from the generator, the first the least significant, to form x.
3. Keep x if x < 2^(64k) − (2^(64k) mod c); the rank is then x mod c.
4. Otherwise take k new words and repeat.

With k = 1 this is exactly `ref::SplitMix64::below`: a test checks the same rank and the same
number of words drawn. So a uniformly random plan of n is `at(n, in_place, uniform_below(count(n,
in_place), next))`. The audit sample (PR D) draws this way within a stratum, and
Stage B's random plans (seeds FCPFIT01..03) within a root kind ([random-plans.md](random-plans.md)).

## 5. Sizes

Counting all 160 train lengths in both placements takes 0.04 s. The plan counts are very large:

- 51 of the 160 counts fit in 64 bits.
- The widest is 1 977 bits, at 27239 (`prime_rough`): each nested Rader level multiplies the count.
- Only three train lengths have at most 3 000 plans out of place: 12 (2 729), 16 (106) and 64 (961).

So B4's exhaustive rule, every plan for an N with at most 5 000 plans (`docs/prereg.md` §6), covers
only the smallest lengths. Above that, B4 is restricted-exhaustive, as the prereg already provides.

A uniformly drawn plan is far from a good one. In 400 draws at every fourth train length (out of
place, untimed):
- 78% lowered; the rest exceed format v1's caps;
- the lowered plans had a median of 84 ops (p90 254, max 461);
- that is 8.3 times the ops of B1′'s plan at the same length (p90 10.5).

The roots were splits in 175 draws, Good-Thomas in 66, Rader (a) in 70, Rader (b) in 38 and
Bluestein in 51. Stage B's random plans (20% of its sample) will therefore be the slowest to time.

## 6. Tests

All in `tests/plan_space_test.cpp`. Every length passes `require_non_test`.

- **`natural`:**
  - it agrees with 128-bit arithmetic on 2 000 random pairs;
  - wide division holds a = q·b + r with r < b, at up to 30 words;
  - decimal text reads back, with known values;
  - it refuses a negative difference, division by 0 and bad digits.
- **The draw:**
  - with one word it is `SplitMix64::below` on 2 000 random c;
  - with two words it keeps and drops draws as the prereg's rule says.
- **Counts:**
  - the small lengths above match their hand counts;
  - at every train length and in both placements, the strata sum to the count and each stratum's
    first and last rank have its kind.
- **Enumeration:**
  - a brute force written straight from b2.md §4 (every ordered split, every coprime sequence,
    every M, every adapter where offered, with no counting) gives exactly the trees `at` gives for
    every rank: 1, 2, 3, 4, 5, 6, 10, 12, 16, 27, 64 and 256, in both placements, 3 to 25 728 plans
    each;
  - `rank(at(r)) == r` and `validate_tree` holds for every one of them, and for the first, the last
    and 20 drawn ranks at every train length in both placements;
  - trees outside the space are refused.
- **B2 is exact over its whole space.** At the same twelve lengths, in both placements, for six
  random θ:
  - B2's minimum equals the least prediction over every plan, each plan lowered and costed from its
    ops;
  - B1′-fit's minimum equals the least prediction under its θ;
  - B2⁻'s cost is never below the minimum;
  - B2's and B2⁻'s trees both have ranks.
  This is the exhaustive check that b2.md §6 left to this PR.
- **At larger train lengths** (every eighth, up to 20 000), no uniformly drawn plan predicts less
  than B2's choice.

They take 2 s in a release build and 28 s in a Debug build (the slowest test 9.8 s).
