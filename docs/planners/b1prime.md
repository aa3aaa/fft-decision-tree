# B1': the op-count DP with exact counts

Status: **in C++ (M2).** `include/fcp/planner/b1prime.hpp` is the API, `planner/b1prime.cpp` the
counts and the DP, `planner/candidates.cpp` the enumeration it shares with the planners that come
next. Trees are written as `to_text` writes them (`fcp/planner/tree.hpp`).

B1' is the baseline of `docs/plan.md` §4 that minimises operation counts: over the candidates of §3,
the tree whose plan has the least `add + mul + 2*fma`, counting what the core executes and not
textbook formulas. It knows nothing of time. Costs are integers, and a fixed order breaks ties, so
every run and every build gives the same tree.

## 1. The count of a tree

`tree_count(t)` is what `lower(t)` executes for one vector, without writing the plan. With C = the
count, n = the node's length, and per element of a CMUL (2 add, 4 mul), of an ADDB (2 add), per term
of a direct DFT (4 add, 4 mul):

| node | its count |
|---|---|
| `codelet r` | the codelet's own count (`codelet_counts`) |
| `direct n` | n² terms; `direct 1` is a COPY and counts 0 |
| `stockham n [r_1 ... r_k]` | the sum of (n / r_i) · pass_i. The twiddle-free pass (the first under DIT, the last under DIF) counts C(its tree). Any other counts the twiddled codelet's own count if it is a codelet, else C(its tree) + r_i CMULs |
| `gt`, any variant | the sum of (n / n_i) · C(factor_i). Index maps and rotations count 0 |
| `rader p`, (a) and (b) | C(first) + C(second) + p ADDBs + M CMULs. With `fuse` there are no CMULs, and pass 1 of the second transform counts as a twiddled pass |
| `bluestein n` | C(first) + C(second) + (2n + M) CMULs |
| `adapter` | C(child) |

- COPY and ZERO count 0: the gathers, the zero padding, the copy of x_0, the in-place endings.
- **Where a node stands changes only which twiddles are folded into it.** Every op of a node that
  runs on V vectors has loop counts that are a multiple of V, so there it executes V · C. On top of
  that come the twiddles that its parent folds into its codelets, (0, 2r, 2r) per invocation: of a
  codelet on a twiddled pass, and of pass 1 of the second transform of a Rader node with `fuse`. The
  table counts them in the parent. Placement, temporaries and shared tables change buffers, the work
  bound W and the size of the plan, never a count.
- Direction changes nothing either: the forward and inverse rows of the codelet table are equal, and
  so are the twiddles-in and twiddles-out rows.

In rehearsal mode (`docs/prereg.md` §2) an op count stands in for the time of a node whose length is
a test length. It is that of the run that is not timed: V · C, with the folded twiddles if that run
has them. For example, in `stockham 64 dit [4 16]` the codelet 16 runs on 4 vectors and costs
4 · 168 in the objective on its own, but 4 · (168 + 96) on this pass.

**The twiddles of a codelet cost what CMULs do.** For each of the seven radices, the twiddled
codelet executes the codelet's own operations and (0, 2r, 2r) more. In the objective that is 6r, the
same as r CMULs, (2r, 4r, 0). So in the objective (not in the triple of adds, multiplications and
FMAs) fused and separate twiddles, `fuse` or not, DIT and DIF, any order of the passes, and nested
or flat splits all cost the same. That is a fact about the codelets as they are, not a law. §2 needs
it, so a `count_dp` checks it when it is built, and throws if a codelet has changed it.

## 2. The DP, and why it is exact

In the objective, with C now a number, §1 becomes

- split of k passes, DIT or DIF: the sum of (n / r_i) · C(r_i), and 6n(k - 1);
- Good-Thomas: the sum of (n / n_i) · C(n_i);
- Rader: C(first) + C(second) + 6M + 2p, fused or not;
- Bluestein: C(first) + C(second) + 6(2n + M);
- adapter: C(child).

1. Each is context-free and increases with the cost of every child. So every child can be the
   cheapest tree of its length, both transforms of a convolution can be the same tree, and **the
   length alone is the state**: one entry per N.
2. A split on a pass of a split costs the same as the flat split: the inner one's 6r(m - 1), run n/r
   times, is what the m - 1 more passes cost in the flat one. The same holds for Good-Thomas in
   Good-Thomas, without that term. So both can be taken as [first factor, the best of the rest].
3. Hence the least cost F(N) over **all** trees of the candidates is the least of

   | candidate | cost |
   |---|---|
   | leaves | the codelet; 8N² for a direct DFT, N ≤ 64 (0 for N = 1) |
   | split, N = ab | b F(a) + a F(b) + 6N |
   | Good-Thomas, N = ab coprime | b F(a) + a F(b) |
   | Rader (a), N an odd prime | 2 F(N-1) + 6(N-1) + 2N |
   | Rader (b), N a prime above 7, M 7-smooth in [2N-3, next power of two] | 2 F(M) + 6M + 2N |
   | Bluestein, N with a prime factor above 7, M 7-smooth in [2N-1, next power of two] | 2 F(M) + 6(2N + M) |

   There is no cycle: a split and Good-Thomas go to proper divisors, Rader (a) to N - 1, and a
   padded length M is 7-smooth, so that it has no padded candidate itself.
4. `lower()` takes two kinds of node that are no candidates, and F(N) is the minimum over the trees
   with those too. An adapter costs what its child costs. A padded node at a 7-smooth N costs more
   than F(N) even over the cheapest transforms: the cheapest one costs at least 2.47 F(N) at each of
   the 3,625 such N up to 2^27, and above that its M would be over 2^28, which no plan holds. Now
   take a smallest tree that costs less than F at its own length. None of its subtrees does, so by
   3. its root is one of these two nodes. It can be neither, so there is no such tree.

**What is kept per N** is the best of each of four groups: leaf, split, Good-Thomas, convolution.
Any of the tied trees would do for the minimum; the groups are there to return a flat one:

- a pass of a split is any tree but a split. There may be none: a power of 2, 3, 5 or 7 above 64
  has only splits;
- the later passes of a split are one such pass, or a split again, which is spliced in;
- the first factor of Good-Thomas is any tree but a Good-Thomas, and the rest is any tree, spliced
  in if it is one.

The tree is then read off the choices. `b1prime_tree` counts it with `tree_count` and throws if its
objective is not the cost the DP gave it, so a wrong term in either cannot pass quietly.

F(N) ignores the caps of format v1 (§4), so it is the minimum over a superset of the trees that have
a plan. What else `lower()` refuses, Good-Thomas in the variants `direct` and `rotated` inside a
tree, costs the same as `scratch`, which it does not refuse. So where the chosen tree has a plan, no
tree that has one is cheaper.

## 3. The order that breaks ties

Ties are everywhere (§1), so the order decides the shape of most plans. The first of the cheapest is
taken, in this order:

1. the candidates as `docs/plan.md` §3 numbers them: codelet, direct, split, Good-Thomas, Rader (a),
   Rader (b), Bluestein. An adapter only ever ties with its child, DIF with DIT, and Good-Thomas
   `direct` and `rotated` with `scratch`, so these are never made;
2. splits: the largest first radix first, and the same for the rest, one pass before several;
3. Good-Thomas: the smallest first factor first;
4. Rader: the kernel folded into the second transform where that is possible. Rader (b) and
   Bluestein: the smallest M first.

Among the orders tried, this one gives the least work bound W(P), and fewer tables than the other
order with the same W. The objective is the same under all of them. The plans of the general emitter
(`docs/lowerings/composition.md` §6), out of place, summed over the N up to 4096:

| order | W | ops | tables |
|---|---|---|---|
| chosen | 159,457,352 | 89,809 | 37,935 |
| Good-Thomas largest first | 159,457,352 | 89,809 | 43,034 |
| splits smallest first | 165,912,925 | 92,401 | 37,698 |
| both of these | 165,916,786 | 92,402 | 41,852 |
| the last of the cheapest, not the first | 163,063,315 | 91,126 | 44,345 |

No timing entered the choice. A second key, W, was not added: it would be a second cost with its own
proof.

Examples (the counts are the objective):

| N | tree | count |
|---|---|---|
| 10368 | `stockham 10368 dit [12 12 12 6]`, each 12 a `gt` of 3 and 4, the 6 of 2 and 3 | 552,960 |
| 839 | `rader 839 b M=1680`, both transforms a `gt` of 3, 5, 7 and 16 | 143,294 |
| 257 | `rader 257 a M=256 fuse`, both transforms `stockham 256 dit [16 16]` | 15,874 |
| 2209 | `bluestein 2209 M=4608`, the only tree up to 4096 with Bluestein in it | 456,588 |

## 4. The caps of format v1

A cap holds for a whole plan, whose nodes share tables and buffers, so the DP cannot skip a
candidate for one and stay exact. `b1prime` does not look for a second best: if the plan of its tree
passes a cap, it throws `unlowerable` with that cap, and the caller counts it.

For N ≤ 2^20 this does not happen: `lowerable()` accepts the trees of all 1,048,576 of them, in both
placements. The sizes of their plans as the general emitter writes them:

| | ops | tables | buffers | work area | W(P) | blob bytes |
|---|---|---|---|---|---|---|
| the largest | 121 | 33 | 6 | 7,310,850 | 79,960,644 | 153,568,992 |
| the cap | 4096 | 64 | 16 | 2^28 | 2^34 | 2^31 |

So B1' promises, for N ≤ 2^20, the minimum over all trees that have a plan. For N ≤ 2^28 it promises
the minimum over all trees whose convolution lengths are at most 2^28 (a longer M is no length of
format v1, and this leaves something out only above 2^27), or `unlowerable`: 2^28 itself has a tree,
but its twiddles alone are more than 2^31 bytes.

## 5. How it is checked

`tests/b1prime_test.cpp`:

- `tree_count` against `op_counts` of the lowered plan, field by field: every node kind, every
  N ≤ 4096, the 20 lengths that B0 is pinned on, and every tree of the enumerations below that has a
  plan. One that has none, because of a Good-Thomas in the variant `direct` or `rotated`, must count
  what it counts with `scratch`. Each rule of §1 made one add too high is seen.
- The minimum against three enumerations. They use neither the DP nor `candidates.cpp`. All
  they share with those is the number theory underneath (`smooth7_in`, `next_pow2`, `is_prime`),
  which `tests/numtheory_test.cpp` checks on its own:
  - every tree of the candidates for 11 small N, 12,138 that have a plan;
  - every shape of a node over the cheapest children, each lowered and counted, for N ≤ 64, and for
    N ≤ 128 in an exit-full case;
  - §2's table as plain arithmetic, for N ≤ 4096.
- The padded nodes that are no candidates cost more than the minimum (§2, point 4).
- The trees against a Python model of the DP, written before the C++: the sum of the counts and the
  SHA-256 of the 4096 trees for N ≤ 4096, the 93 trees and counts in `tests/b1prime_structure.inc`,
  and two longer ones for the rules of §3 that decide nothing up to 4096 (one pass before several,
  and the smallest M). Only these see a change of the tie order, since no count does.
- The bytes of those 93 plans, all but the values of their twiddles and kernels. Those are pinned as
  the C++ first wrote them, so they only show a later change.
- The same tree from any order of calls, and in the plans of every direction and placement; no
  padded node for any 7-smooth N up to 2^20.
- A plan for every pre-registered length. The routine case asks `lowerable()`, in both placements;
  four exit-full cases plan and load all 406.

No routine preset runs the five exit-full cases. CI runs them in the job `linux-exit`, on demand, and
`ctest --preset dev-exit-full -R B1primeExitFull` runs them here. None of these cases runs a plan:
the exit sweep (`tests/exit_test.cpp`) runs the plans of `b1prime` for every N from 2 to 4096 and the
stress lengths. It checks that each plan is the lowering of the tree reported with it, and its error
against the bound of that tree.

The cases over all N ≤ 4096 and over the pre-registered lengths have test lengths among their roots.
They are fixed aggregates that build plans, run none, and report counts, never a length
(`docs/prereg-deviations.md`, deviation 1).

## 6. What other planners can take from it

- `proper_divisors`, `offers_padded` and `convolution_lengths` are the candidates of `docs/plan.md`
  §3 and hold for every planner.
- The `join_` functions make the trees of §3 here: every split DIT, every Good-Thomas flat and in
  the variant `scratch`, one tree for both transforms, the kernel folded in where it can be. B1 can
  use them as they are. B0 pins a binary Good-Thomas, which `join_gt` would flatten, so it takes
  `gt_node` for that. Under the fitted model these choices no longer tie, so its DP has to add DIF,
  every order of the passes and the adapters.
- `count_dp` is B1' alone: it rests on each node costing the sum of its children's counts, and on
  the ties of §1. B1's formulas need have neither, and under a model with a cost per op the length
  is no longer the whole state.
