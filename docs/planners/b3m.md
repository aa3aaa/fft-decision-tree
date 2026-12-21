# B3m: the measured baseline

Status: **the DP, a piece's plan, the in-context timer and rehearsal mode, pieces of PR D of M4.**
B3m's DP (§1 to §5), the plan of each piece (§6), the timer that runs them on the harness (§7) and
rehearsal mode (§8), all tested on a fake clock; E0's parts in `fcp_slot` run them (§9). Sources:
`docs/prereg.md` §6 (B3m), `docs/prereg-deviations.md` entries 9 to 11 and 14, and the choices D1 to
D6 the author agreed on 9 Dec (pr-d-e-design.md, Part 1). Code:
`planner/dp_costs.hpp`, `planner/b2.cpp` (the DP), `planner/b3m.*`, `planner/piece_plans.*`,
`emit_piece` in `planner/compose.cpp` and `bench/in_context.*`; tests in `tests/b3m_test.cpp`,
`tests/piece_plans_test.cpp` and `tests/in_context_test.cpp`.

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
root with one sum, the tie goes to B2's order (entry 14).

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
are those that hold it; they are not listed one by one, since there can be millions (§10).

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

## 7. The in-context timer

`bench/in_context.hpp`'s `timer` is the `piece_timer` B3m and B4 run with on the harness. It times
a piece through its plan (§6), and a tree whole through `lower(t, inverse, in_place)`, as entry 9
says:
- **One plan, timed** (`time_plan`). The harness's probe (`probe_after_pause`) sets m, the smallest
  power of two whose batch takes 100 µs; then 3 batches (`build_and_time`). Each of the four is
  built afresh after one untimed call; `docs/prereg.md` §3's Memory rule places the buffers each
  time.
  - **A piece**, or a tree B3m times whole at the root: no spin; flags 1, 2, 3 and 5. Flag 2 since
    entry 15: its 10% keeps the low clock level, 0.916 of the reference, that a batch with no spin
    runs at, and catches a batch under it. Before entry 15 a piece took flags 1, 3 and 5. Each
    part's start record names its pieces' flags (`timer_piece_flags`).
  - **A plan of B4's**, timed whole: entry 4's 100 ms spins, in the probe and before each batch;
    flags 1, 2, 3 and 5 (D5).
  - A flagged batch is re-run at once, after a fresh untimed call, up to 3 times.
  - **The time** is per call, over the batches not still flagged: of 3 the middle one, of 2 their
    mean, of 1 that one. The DP takes it in ps, rounded. With no batch left, or no m (no batch of
    the probe reached 100 µs), the plan has no time (§4).
- **Other programs' work** (entry 16), for every plan the timer times, not one it rehearses. When
  its last batch ends, host load is read as flag 4's is (`load_history`): from the latest sample at
  or before its probe that is at least 1 s before that end. The timer takes a sample at each probe
  and as each plan it runs ends, so a timing of 1 s or more is read over itself. It opens as the
  harness opens a length, with a sample and a spin of 1 s, before B3m's clock starts. h is the
  session's (`max_host_load` in the start record), and the ledger writes a load with as many
  decimals as reading it back needs to give the value the timer judged. Over h (0.5 cores), or
  with no batch left, the plan is timed again from its probe after a wait (`spin_until_quiet`):
  the timer spins in windows of 1 s until 5 in a row are at or under h, or for 30 minutes. A plan
  is timed at most 3 times, and its last timing gives its time, even with flag 4. Each timing is a
  ledger line with its host load, the wait before it and whether it counts. Each window of a wait
  beats the watchdog's heartbeat and checks the part's time limit. The values are in the start
  record (`timer_load_window_s`, `timer_wait_window_s`, `timer_quiet_windows`, `timer_wait_max_s`,
  `timer_timings`).
- **Before a piece runs**, its plan's own ops must have the shapes the DP costs (`same_shapes`).
  If not, the timer throws: the DP and the plan would disagree, which is a bug, not a piece with
  no time. A piece with no plan (`unlowerable`) has no time.
- **Once per length** (entry 9). A timer serves one length and direction. A piece is timed once
  per list of op shapes, over every `b3m()` and `b4()` call it serves, so B4 does not time B3m's
  pieces again. A tree whole is timed once per placement and procedure (`set_wholes`: B3m's root
  trees as pieces are, B4's plans with spins).
- **The ledger** (entry 9): one line per piece or tree the timer ran, timed or rehearsed, and one
  per piece with no plan (`ledger_header`, `ledger_text`). Its columns: the length; what was timed
  (`piece`, `root` for B3m's trees whole, `whole` for B4's plans); the piece and its arguments, or
  the tree's text; the context and the maps; the plan's hash (FNV-1a of its bytes), header n, op
  count and ZEROs; why it was rehearsed; m and the probe's doublings; the time per call and in ps;
  every batch try with its time, flags and clock frequency; and why there is no time.

The tests (`tests/in_context_test.cpp`) run on a fake clock: nothing is timed. They check the order
of the calls, the spins, the flags and re-runs, the combination, the ps, the ledger's text, that a
rehearsed plan reads no clock, and B3m and then B4 planning a train length through the timer, the
untimed calls running the plans in the core.

## 8. Rehearsal mode

Before `model-v1`, B3m and B4 plan train lengths only, in rehearsal mode (`docs/prereg.md` §2); the
timer refuses any other length. In eval mode it is the reverse: it plans test lengths only, and
rehearses nothing. In a rehearsal, a plan is **rehearsed** when one of
these is a test length (test-A or test-B):
- **its node** (entry 9): the piece's context length; for a kernel pass also its Rader node's q, and
  for a Rader or Bluestein piece also its convolution's M, whose ops the piece runs;
- **the radix of a DFT op** it runs (entry 9), for a piece;
- **its header n** (entries 9 and 10).

A tree timed whole is a plan of n, and a train plan is timed whole whatever its nodes
(`docs/prereg.md` §2), so it is rehearsed only when n or its header is a test length: never in a
rehearsal.

**A rehearsed plan** runs as a timed one would, with no clock or counter read (`rehearse_plan`):
the probe's untimed call and its doublings of m up to the m at which the plan's expected time per
call reaches 100 µs, then 3 batches of m calls, each after its untimed call. No spin, which only
serves a measurement; no flag, so no re-run. Its time is its **B1′ count** (`op_counts`,
`objective`, over the plan's ops) **times D4's constant**.
- **D4's constant** (agreed 9 Dec: "from θ0: the arithmetic coefficients' weighted mean"):
  0.037039344683345424 ns per unit of count, `kRehearsalNsPerCount`. θ0's arithmetic coefficients
  are the 21 codelets', `generic.terms`, `cmul` and `cadd`. Each, divided by the B1′ count of one
  unit of its feature, is ns per unit of count; their mean weighted by those counts is the sum of
  the 24 coefficients over the sum of the 24 counts, 65.485561 / 1768. `generic.elems` has no count
  and is left out. A test recomputes it from `results/dev/stage-a-prior/theta0.txt`.
- **The expected time** that sets a rehearsed plan's m is θ0's prediction of its ops, a hook the
  tool fills. B1′'s count leaves out memory and dispatch, so m from it would run a COPY, whose count
  is 0, without end.

## 9. The E0 step

The launcher runs B3m and B4 in its E0 and T0 step (PR E; the author's call on 16 Dec), rather
than a tool of their own. PR E's first piece, `fcp_slot` ([../slot.md](../slot.md)), times the S,
E and T slots. Its third piece runs one part of E0 or T0 (`fcp_slot --slot E0`,
[../slot.md](../slot.md) §9). It gives each length's timer:
- the session's preflight reference, for flag 2 on B4's plans;
- a file of its own for each plan (`blob_dir::transient`), read before each batch
  (`docs/prereg.md` §3's Memory rule) and removed after the plan's last one. Until 20 Dec a part
  kept every file to its end: 76 GB at 216091, the smallest of E0's rehearsal lengths, and 1.2 TB
  at 966056 ([../rehearsals.md](../rehearsals.md) §4);
- θ0's prediction as `estimate_ns`, for a rehearsed plan's m;
- the ledger, written as it goes, split below 50 MB a file as `fcp_slot` splits its own.

There is one timer per length and direction: `set_wholes(procedure::piece)` for `b3m()`, then
`set_wholes(procedure::whole)` for `b4()`, so the two share their pieces. A part plans forward and
out of place. Running the parts of E0's rehearsal in order is the launcher's
([launch.md](../launch.md) §4; `docs/prereg.md` §2, "Rehearsals").

B4 (entries 9 and 11) runs on the same DP: [b4.md](b4.md).

## 10. Readings

Settled on 19 Dec 2026, by the review that [../outcomes.md](../outcomes.md) §9 describes. All ten
stay as they were. Readings 1 and 3 depart from what entries 6 and 9 of the deviation log say, so
they have an entry of their own there, entry 14, whose wording the author approved the same day.

1. **Ties at the root** (§2). Between the root's families and the trees timed whole, the smaller
   plan bytes; inside a family built from pieces, B2's order. Comparing every tied root candidate
   by bytes would need each of them built and lowered, and with measured times in ps an exact tie
   inside a family is rare: in 2 200 made-up runs with times on the clock's 24 MHz tick, 10 had a
   tie, and each of them went to the smaller bytes anyway. E0 does not record whether an N had such
   a tie, and the report has to say so (entry 14).
2. **"The smaller plan bytes"** is the lexicographic order of the serialized plan, as §6 says for
   the held-out best.
3. **Listing what a piece with no time leaves out** (§4): the piece, once, and not each candidate
   that holds it. A part's `end.tsv` counts the pieces and trees with no time, and B4's choices that
   have no plan ([../slot.md](../slot.md) §9).
4. **"The first parent reaching this state"** (D2 (a); §6). The DP fills a context's categories
   when a parent first asks for each, so different categories can be filled under different
   parents. B3m takes the maps of the parent that reached the context first for all of them.
5. **A first factor's map** (§6). Its parent's rest is not fixed where the DP costs it, so it is
   taken as one factor. Either choice is a real Good-Thomas node's map.
6. **The ops added are ZEROs** (§6): the fewest writes that meet I1 and F1. Timed with the piece,
   they add a pass over what a Rader or Bluestein piece reads of its transforms' output.
7. **A piece's node lengths** (§8): its context's length, and a kernel pass's q or a convolution
   piece's M. Entry 9 says "the length of its node"; the second length is the cautious reading.
8. **D4's weights** (§8): each coefficient's own count. The agreed text names the coefficients, not
   the weights.
9. **A rehearsed plan's m** (§8) from θ0's prediction. `docs/prereg.md` §2 says a rehearsed node
   runs "exactly as it would be timed", and without a clock the probe needs an estimate.
10. **B3m and B4 share their pieces at a length** (§7). Entry 9 times a piece "once per length in a
    rehearsal".
