# The top plans: an exact search for the cheapest plans of a length

Status: **PR C of M4, the sample's first part.** This is the search that picks Stage B's top 16
plans of each train length ([fit.md](../fit.md) §4): the 8 with the least B1′ op count, then the 8
with the least B2 prediction under the Stage A prior θ0. The sample's random plans
([random-plans.md](random-plans.md)) and neighbours ([neighbours.md](neighbours.md)) build on it.

- Code: `planner/top_plans.*` (the search, and B1′'s order), B2's order in `planner/b2.cpp`
  (`b2_ranking`, declared in `planner/b2_top.hpp`, beside the DP whose pieces it costs),
  `planner/b2_top.cpp` (the rule of fit.md §4) and `bench/top16_main.cpp` (`fcp_top16`).
- Tests: `tests/top_plans_test.cpp` (`fcp_top_plans_tests`).
- Trees are written as `to_text` writes them (`fcp/planner/tree.hpp`).

It times nothing. It runs B2 under a θ, a fitted planner, so it runs on train and unlisted lengths
only (`docs/prereg.md` §2): `fcp_top16` refuses any other length, and so do the tests.

## 1. What it returns

`top::least(space, n, ranking, count)` returns the `count` trees of n, out of place, with the least
cost under the ranking, in order of (cost, rank), where rank is `plan_space::rank`
([plan-space.md](plan-space.md) §3). It is exact: every tree of the space is returned, or costs more
than the last one returned, or costs the same and has a higher rank.

It passes over three kinds of tree, and counts each in its statistics:
- **a tree with no plan** in format v1 (`lowerable` is false);
- **a tree whose plan has the bytes of one returned before it**: two such trees are one plan, and
  `fcp_stageb` refuses a list with the same bytes twice at a length. The tree kept is the one of
  lower rank. Equal bytes mean equal ops, so the two cost the same under either ranking;
- **a tree the caller excludes**: B2's step of the top 16 excludes the plans B1′'s step took, by
  their bytes.

The search stops with an error after 200 000 steps, a step being a tree taken off its queue (section
2), rather than run on and fill the memory. No train length takes more than a few hundred (section
5).

## 2. The search

The search goes through the space one choice at a time, best first, as A* does.

**A partial tree** is a tree with places still open. Each open place is one of:
- any tree its place takes (a slot of plan-space.md §1: its length, what it is, its maps);
- a tree of one kind at a slot, not an adapter;
- the passes of a split after those chosen, with their product;
- the factors of a Good-Thomas node after those chosen, with their product;
- a convolution's second transform: any tree, or, for Rader, a fused one.

**Expanding** a partial tree fills its first open place, in the order of rank significance, in
every way. The ways come in plan-space.md §3's rank order:
- an open slot: the kinds 1 to 7, each as its own trees (a leaf, or the kind left open), then
  `to_scratch` and then `in_place_by_copy` around it, where offered;
- an open split: each first radix ascending, DIT then DIF, with pass 1 and the rest open;
- an open rest of passes: the next radix ascending, with its pass and the rest after it open;
- Good-Thomas nodes, convolutions and the rest of the factors in the same way;
- an open second transform: the unfused trees first, then each fused split.

Only ways with at least one tree are taken. The ways split a partial tree's completions between
them without overlap, so every tree of the space is reached once.

**The queue** holds partial and whole trees, and the least key comes off first:
- a whole tree's key is (its cost, its rank);
- a partial tree's key is (a lower bound on the cost of every tree that completes it, the rank of
  the tree that fills each open place with its first tree). That rank is the least of the ranks
  of its completions: in the mixed radix of the ranks, each open place's first tree is its least
  digit.

A whole tree comes off the queue only when no partial tree has a lower key. Every tree that has
not come off yet completes some partial tree still in the queue, so it has at least that key. So
whole trees come off in (cost, rank) order, which is what section 1 states. A bound that is too
low only makes the search slower. A bound that is too high would break the order, and the tests
would see it.

## 3. B1′'s order

`b1prime_ranking`: the cost of a tree is `add + mul + 2·fma` of `tree_count`, B1′'s count
([b1prime.md](b1prime.md) §1). The bound uses b1prime.md §2's closed forms with every open place at
its least: the least count at a length depends on its position (a pass takes no split, a factor no
Good-Thomas node) but not on its maps. So the bound is the least count over the completions,
exact up to the maps.

B1′ ties a great deal: DIT and DIF, and any order of the passes, cost the same. So its 8 plans at a
length are often a few factorisations of n in their orders of lowest rank. At 2^20 they are
[16 16 16 16 16] in DIT and in DIF, and six orders of [8 8 8 16 16].

## 4. B2's order

`b2_ranking`: the cost of a tree is the prediction of the plan `lower(t, false, false)` writes,
Σ q_f · φ_f in θ's fixed point (`docs/planners/b2.md`). The plan is the one an entry point writes
when it names the tree (`named`, `compose_size.hpp`), or else the general emitter's:
- **the general emitter's plan** is costed from the same pieces as B2's DP, each in its context,
  without lowering: a leaf's ops, a twiddled pass's codelet or CMUL, a convolution's own ops, an
  adapter's copy;
- **stockham()'s plan** is costed by M1's passes, as B2's `m1_best` costs them;
- **good_thomas()'s, good_thomas_ct()'s and rader()'s plans** are lowered once each.

The bound of a partial tree is the least of two:
- **the general emitter's cost**, least over the completions. Each chosen node costs its pieces;
  each open place costs what B2's DP finds best for it at its context (the best tree of the slot's
  categories, the best rest of a split's passes or of a Good-Thomas node's factors, the best
  fused or unfused second transform). An open kind takes its category, and the three
  convolutions share one, which is at most each of them;
- **at the root only, the named trees' cost**, least over those that may complete the partial
  tree: M1's DP held to the passes already chosen, and the few trees of good_thomas(),
  good_thomas_ct() and rader(), each lowered once per length.

A completion's plan is one of these two, so its cost is at least the least of them.

The tests hold the cost equal to the lowered plan's prediction for every tree with a plan at twelve
small lengths and three random θ, and for drawn trees at train lengths with a convolution. They hold
the order equal to a brute force at the twelve lengths for four θ. `stage_b_top` also checks every
plan it returns against its lowered plan (section 5).

## 5. Stage B's top 16

`model::stage_b_top(space, n, θ)` applies fit.md §4:
1. the 8 plans with the least B1′ count, ids t01 to t08;
2. the 8 plans with the least B2 prediction under θ among the plans that are not one of those 8
   (by bytes), ids t09 to t16;
3. ties go to the lower rank, in both.

It throws if a B1′ count differs from `op_counts` of the lowered plan, or a B2 cost from the
prediction of the lowered plan's features.

```
fcp_top16 --theta THETA_FILE --out FILE [--n N]...
```

B2's features use b2.md's constants (T₁, T₂, H, S_conf, S_page), as `fcp_prior` and `fcp_fit` do;
the θ file holds the coefficients only. Stage A could have moved T₁ and T₂, and did not
([fit.md](../fit.md) §2, "On run 1"), so the tool needs no others.

`fcp_top16` writes the 16 plans of every train length, or of the train lengths given with `--n`, as
a plan list that `fcp_stageb` reads ([stage-b.md](../stage-b.md) §2): comments with θ, the header
`n id tree`, then 16 lines per length. It refuses a length that is not a train length. It writes
nothing unless every length succeeds, and never over an existing file: it writes FILE.partial and
links it to FILE, which fails if FILE has appeared meanwhile. A line per length goes to
standard output: the steps of each search, the trees passed over and the seconds taken.

**Run with a stand-in θ** (every coefficient 1, `fcp_explain --theta-template`), release build,
all 160 train lengths: 370 s in all, and every length has its 16 plans. The searches are short: at
most 302 steps for B2 (at 1 237) and 144 for B1′, and no tree was passed over for having no plan
or a plan found before. The lengths with a large prime factor take the longest: 73 s at 604 801,
49 s at 785 033, 13 s at 172 439; 2^20 takes 0.9 s.

**The run on θ0** (15 Dec). θ0 is the θ file `fcp_prior` wrote from Stage A's run of record
(`results/dev/stage-a-prior/theta0.txt`, [fit.md](../fit.md) §2, "On run 1"). The release build of
main at 90ba70a wrote Stage B's top 16 in `results/dev/stage-b-top16`:
- `top16.tsv` is the plan list as `fcp_top16` wrote it, θ0 in its comments, and `run.tsv` its
  standard output, a line per length;
- every one of the 160 train lengths has its 16 plans, in 381 s;
- the searches took at most 144 steps for B1′ and 309 for B2 (at 121 501); no tree was passed
  over for having no plan, and 65 were passed over for the bytes of a plan found before, 6 of
  them at 555 179;
- the slowest lengths were again those with a large prime factor: 75 s at 604 801, 50 s at
  785 033, 37 s at 285 979.

θ0 prices a twiddled radix-16 pass at about six times a radix-8 one, and its 2-case and 3-case
radix-16 coefficients rest on little data (`docs/stage-a.md`, Run 1). Under θ0, B2's eight plans
put radix 16 in 654 twiddle-free passes and in 9 twiddled ones.
