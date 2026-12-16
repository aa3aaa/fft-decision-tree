# B3m: the measured baseline

Status: **the DP and a piece's plan, pieces of PR D of M4.** B3m's DP, run by a stand-in timer, and
the plan the in-context timer will run for each piece (§6); the timer, rehearsal mode and the
ledger come next (§7). Sources: `docs/prereg.md` §6 (B3m), `docs/prereg-deviations.md` entries 9 to
11, and the choices D1 to D6 the author agreed on 9 Dec (pr-d-e-design.md, Part 1). Code:
`planner/dp_costs.hpp`, `planner/b2.cpp` (the DP), `planner/b3m.*`, `planner/piece_plans.*` and
`emit_piece` in `planner/compose.cpp`; tests in `tests/b3m_test.cpp` and
`tests/piece_plans_test.cpp`.

B3m is **B2's DP over contexts** (`docs/planners/b2.md` §4 and §5) **with every cost that B2
predicts measured instead** (entry 9). It times the pieces of B2's candidates in their contexts, and
at the root the trees that `good_thomas()`, `good_thomas_ct()` and `rader()` write, whole. A
candidate's time is the sum of its pieces' times and of its children's, each child's being B3m's
best in its context. B3m's choice is the tree of least summed time.

## 1. One DP, two kinds of cost

The DP in `planner/b2.cpp` no longer holds θ. It asks a `dp_costs` (`planner/dp_costs.hpp`) for two
things:
- **a piece**: what one `node_ops.hpp` call writes, with its arguments in a `piece_ref`, and its op
  shapes;
- **a whole tree** at the root, by its plan `lower(t, inverse, in_place)`.

B2, B2⁻ and B1′-fit use `theta_costs`, Σ θ_f·φ_f of the ops, exactly as before: their tests
(`tests/model_test.cpp`, `tests/plan_space_test.cpp`, `tests/top_plans_test.cpp`) are unchanged and
pass. B3m uses the times its timer gives.

The pieces are those of entry 9, one `piece_kind` each:

| Kind | The piece | Its ops |
|---|---|---|
| `leaf` | a leaf | `leaf_ops` |
| `codelet_dit`, `codelet_dif` | a codelet pass with its twiddles | `codelet_dit`, `codelet_dif` |
| `cmul_dit`, `cmul_dif` | the CMUL before or after a pass that is not a codelet | `cmul_dit`, `cmul_dif` |
| `kernel_pass` | the fused kernel pass of a Rader node | `codelet_kernel` |
| `rader`, `bluestein` | a Rader or Bluestein node's pre, mid and post ops together | `rader_*`, `bluestein_*` |
| `adapter_copy` | an adapter's COPY | `adapter_copy` |
| `m1_pass` | at the root, a pass of an M1 tree | `m1_pass` |

`other` marks what only B2 costs: B2⁻'s trees where they run, the bound on `rader()`'s trees, and
the top-plans bounds. B3m's timer is never asked about one.

## 2. Where B3m's DP departs from B2's

`dp_rules` holds four switches, all off for B2 and on for B3m (`b3m_rules`); the fourth,
`map_paths`, only carries each piece's maps to the timer (§6) and changes no cost:
- **Convolution lengths** (`docs/prereg.md` §6). For padded Rader and Bluestein, B3m takes the 4
  smallest 7-smooth M of the candidate range and the smallest power of two in it, or all of them if
  there are fewer: `b3m_lengths()`. Unpadded Rader keeps its one M. The same lengths go into the
  trees `rader()` writes at the root ("its padded M as §6 chooses them", entry 9). Over the 160
  train lengths the rule leaves out at least a thousand (kind, M) pairs.
- **`rader()`'s trees are timed whole, with no bound.** B2 skips one whose ops other than COPY
  already cost too much; B3m times each.
- **Ties at the root go to the smaller plan bytes.** Below the root they go to B2's fixed order
  (b2.md §4), as entry 9 says.

**What "at the root" compares.** The root compares, in B2's order: a leaf of each kind, M1's best
tree, the best split, each tree `good_thomas()` and `good_thomas_ct()` write, the best Good-Thomas
node, the best convolution, each tree `rader()` writes, and the best adapter. A tie among these goes
to the plan whose bytes, `serialize(lower(t, inverse, in_place))` with K recorded, are
lexicographically smaller: the order of §6's held-out best (`docs/outcomes.md`). A tree `lower()`
refuses loses every tie. Inside a family that the DP builds from pieces, such as two splits at the
root with one sum, the tie goes to B2's order. This is a reading (§8).

## 3. Timed once per list of op shapes

B3m asks its timer about each distinct list of op shapes once in a call, and about each root tree
once (entry 9: "a piece is timed once in each E0 or T0 part, and once per length in a rehearsal").
The list is the key, field by field (`shapes_key`): B2's cost of a piece depends on it alone, and
the time stands wherever the same list occurs. One call of `b3m()` plans one length, so nothing is
shared between lengths or parts (D6).

## 4. A piece with no time

A timer may give a piece no time: it has no plan, or no batch of it stays unflagged (entry 9). The
piece's cost is then none, so the DP leaves out every candidate whose pieces include the same list.
A root tree with no time is left out the same way. Each such piece or tree is listed once in
`b3m_result::untimed`, in the order the DP met it, with its `piece_ref`. The candidates it left out
are those that hold it; they are not listed one by one, since there can be millions (§8).

B3m has **no plan at N** when no candidate at the root has a time, or when `lowerable()` refuses the
tree of least time. Like B2 (entry 6), it looks for no second best.

## 5. Tests

`tests/b3m_test.cpp` runs B3m under a stand-in timer whose time for a piece or a root tree is B2's
prediction of its ops under a random θ. B3m's minimum is then an exact oracle:
- **The lengths.** `b3m_lengths` at 11 by hand, and the rule at every train length.
- **Every plan.** At small lengths whose plans can all be listed, B3m's minimum is the least
  prediction over every plan, in both placements, and its tree is one of them with that cost.
- **Drawn plans.** Where B3m's lengths cut B2's (11, 19, 23 and the train lengths up to 20 000 with
  a prime factor above 7), no plan drawn uniformly from the plan space with B3m's lengths costs
  less than B3m's minimum.
- **No time.** With every list holding a CMUL refused, B3m's minimum is the least over the plans
  with no CMUL; with every list holding a DIF codelet refused, no drawn plan without one costs
  less. Each refused list is listed once. With everything refused, there is no plan.
- **Once per list.** The timer is asked about each list and each root tree once, and never about a
  piece that only B2 costs.
- **The DP itself.** B3m's tree and minimum equal the DP's with `theta_costs` and B3m's rules, and
  equal B2's minimum where no convolution in B2's tree has more lengths than B3m takes (79 of the
  86 train lengths up to 6 000). Elsewhere B3m's minimum is never below B2's.
- **Ties.** With every cost 0, B3m's plan bytes are no larger than those of any tree it timed whole,
  or of B2's choice, in both directions and placements.

`tests/piece_plans_test.cpp` checks a piece's plan (§6):
- **Every piece the DP asks about** at the train lengths 10 to 256, in both placements, and at 35,
  42 and 43 inverse: its plan loads in the core and runs, its ops after the ZEROs have the DP's
  shapes, and a ZERO is there only for a Rader or Bluestein piece or a map wider than the extent.
  Every kind of piece occurs, some with maps.
- **The maps** compose as the emitter composes them: a Rader node as a Good-Thomas node's first
  factor reads through both maps, and a last factor writes through Good-Thomas's output map, as in
  `emit_general`'s plans.
- **The ZEROs** by hand: two for an unpadded Rader node, one padded, one for Bluestein, one of OUT
  for a wide map, none for a leaf or a CMUL (which is IN_PLACE).
- **The DP is as it was.** With `map_paths` on or off, the DP's tree and minimum under θ costs are
  the same.
- **Malformed pieces** are refused: a map on a side the piece does not read through, a dst map that
  is not a permutation, a pass whose radices do not make its n, a kernel pass with no Rader node.

## 6. A piece's plan

Entry 9: "the plan of a piece holds the piece's ops: the region they read first is IN, the region
they write last OUT ... Where the ops alone break load rule I1 or F1, the ops added to meet it are
fixed in `docs/planners/b3m.md` before E0's rehearsal." These are those rules, and D2 (a)'s
instance. `plan_of(p, inverse)` (`planner/piece_plans.hpp`) writes the plan the in-context timer
runs for piece p; it calls `emit_piece` in `planner/compose.cpp`.

- **The ops** are the general emitter's own at that place. `compose.cpp` runs the node's code in
  piece mode, where a Rader or Bluestein node emits no transform, so they are the ops `lower()`
  writes for the piece. A test holds them, op for op, to the shapes the DP costs (`node_ops.hpp`).
- **The buffers.** What the ops read first is IN, through the src's map where the context has one
  and the piece reads through it; what they write last is OUT, through the dst's map likewise. The
  emitter's transients are SCRATCH, laid out as it lays them out.
  - **One place.** A piece that reads and writes the same place is an IN_PLACE plan on OUT: the
    CMUL of a pass (`cmul_dit`, `cmul_dif`), an M1 pass that reads and writes OUT, and at the root
    of an IN_PLACE plan a leaf, a Rader node or a Bluestein node.
  - An adapter's COPY is always from IN to OUT. At an IN_PLACE root the emitter's COPY reads OUT
    and writes a transient; on one place it would be an in-place COPY, another shape.
- **The header n** is the context's extent n·B·m, or the span of the src map's entries where that
  is wider. The map is first shifted down by its least entry: the same pattern at a constant
  offset, which D2 (a) allows. A Rader child's map reads positions V to q·V, and so fits.
- **The ops added (I1, F1).** Before the piece's ops, a ZERO of each interval of a buffer that an op
  reads before the ops have written it, with the hulls rule I1 takes (an INDEXED read reads
  [0, bound)); then a ZERO of each interval of OUT that the ops leave unwritten (F1). They are
  timed with the piece. Which pieces need them:
  - **Rader**: the first transform's output, which A_0's COPY reads (and the kernel CMUL,
    unfused); unpadded, also the second transform's output, which the ADDB reads. Padded, the
    emitter puts the second transform's output in the transient that held the padded input, which
    the piece wrote, so it needs no ZERO.
  - **Bluestein**: the first transform's output, which the kernel CMUL reads. The second's is the
    transient that held the chirped input.
  - **A src map that reads wider than the extent**: OUT past the extent.
  - No other piece.
- **The tables** are the real ones: twiddles, roots, Rader kernels, Bluestein's chirp and kernel,
  and the maps' index tables. A kernel pass's context, (M, V, 1), does not name its Rader node: its
  kernel is that of the node (q, M) whose second transform the DP is costing when it first asks
  for the piece.
- **Which map (D2 (a)).** The map a mapped side has when the DP first reaches the context.
  - When `child()` first reaches a context, the DP records its src's and dst's maps, composed along
    its call stack: each side either keeps its parent's place, or composes a node's own map on it
    (Good-Thomas's input map on its first factor, its output map on its last, Rader's input map on
    its first transform, unpadded), or is a transient.
  - Every category of the context, whenever it is filled, and every piece in it, takes those maps.
    A piece asked about again with the same op shapes is not timed again (§3), so its first ask
    decides.
  - A Good-Thomas node on the stack has the factors the stack fixes. At its last factor that is all
    of them. At its first factor the DP has not fixed the rest (`gt_best` costs a first factor once
    for every rest), so the rest are taken as one factor, their product.
  - **What this gives in practice.** Splits are costed before Good-Thomas nodes, so a factor's
    context is mostly first reached through a node of two factors in a split's pass, and keeps
    that node's map. A map that reads wider than its extent is then rare.
- **No plan.** A piece whose plan passes format v1's caps (`unlowerable`) has no plan, so no time
  (§4).

The test run (§5) checks every piece the DP asks about at the train lengths 10 to 256, in both
placements: its plan loads in the core, runs, and has the DP's ops after its ZEROs.

## 7. Still to come

In the order of work of pr-d-e-design.md (steps 2 to 5):
1. **The in-context timer**: a probe and 3 batches, each after one untimed call and no spin; flags
   1, 3 and 5, a flagged batch re-run up to 3 times; the time over the batches left (the middle of
   3, the mean of 2, or the one). Times in ps. Before it times a piece it checks that the piece's
   ops are the DP's (`same_shapes`).
2. **Rehearsal mode**: a piece whose node length, any DFT radix or header n is a test length runs
   untimed, its B1′ count times the constant of D4 standing in.
3. **The ledger**, one line per timed piece, and the tool that runs B3m and B4 on the harness.

B4 (entries 9 and 11) runs on the same DP: [b4.md](b4.md).

## 8. Readings for the author

1. **Ties at the root** (§2). Between the root's families and the trees timed whole, the smaller
   plan bytes; inside a family built from pieces, B2's order. Comparing every tied root candidate
   by bytes would need each of them built and lowered, and with measured times in ps an exact tie
   inside a family is rare.
2. **"The smaller plan bytes"** is the lexicographic order of the serialized plan, as §6 says for
   the held-out best.
3. **Listing what a piece with no time leaves out** (§4): the piece, once, and not each candidate
   that holds it.
4. **"The first parent reaching this state"** (D2 (a); §6). The DP fills a context's categories
   when a parent first asks for each, so different categories can be filled under different
   parents. B3m takes the maps of the parent that reached the context first for all of them.
5. **A first factor's map** (§6). Its parent's rest is not fixed where the DP costs it, so it is
   taken as one factor. Either choice is a real Good-Thomas node's map.
6. **The ops added are ZEROs** (§6): the fewest writes that meet I1 and F1. Timed with the piece, they
   add a pass over what a Rader or Bluestein piece reads of its transforms' output.
