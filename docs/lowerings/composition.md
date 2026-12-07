# Composition: lowering a whole tree

Status: **in C++ (M2).** `planner/compose.cpp` is the emitter, `planner/compose_size.cpp` the size
model and the choice between lowerings, and `include/fcp/planner/compose.hpp` the API. Unlike the
other four lowerings there is no Python model (§9 says why). Rule names (D1, A1, I1, ...) are those
of `docs/format.md` §6, and a tree is written as `to_text` writes it (`fcp/planner/tree.hpp`).

## 1. What is lowered

- `lower(tree, inverse, in_place)` gives the plan for a tree: any of `docs/plan.md` §3's eight
  candidate kinds at the root, and any of them at any node below it.
- `lowerable(tree, in_place)` says whether `lower` would, from the tree alone. The direction changes
  table values only, so it is no argument.
- `with_kernel_depths(tree)` records K, the depth of the planner's kernel FFT, in every Rader and
  Bluestein node, which `accuracy_depth` needs.

**A tree that an entry point names keeps that entry point's bytes.** `named()` works out the
arguments the function would need, builds its tree for them, and compares (K aside):

| Root | Entry point |
|---|---|
| `codelet`, or a plain split: at most the twiddle-free pass GENERIC, no nested transform | `stockham` |
| `direct` | `direct` |
| `gt` of the two leaves `good_thomas` takes for these factors | `good_thomas`, its variant |
| `gt ... scratch` of a leaf and the two-pass DIT split `good_thomas_ct` writes | `good_thomas_ct` |
| `rader ...` with the inner tree `rader_tree` gives, at every level | `rader` |
| `bluestein` with the inner tree `bluestein_tree` gives, twice | `bluestein` |

Every other tree goes to the general emitter (§2 to §5). So does a tree whose entry point cannot
hold it but the emitter can: `rader` gives each nesting level its own buffers and passes 14 SCRATCH
for the smallest p with seven levels, 34549, where the emitter needs four.

**Errors.** Both functions throw `std::invalid_argument` for a malformed tree (`validate_tree`'s
message), for an `in_place_by_copy` adapter at the root of an out-of-place request, and for a
recorded K other than the kernel FFT's. `lower` throws `unlowerable`, with the limit, for a correct
tree that it has no plan for (§7), and `lowerable` returns false for exactly those. So a search that
meets a refusal has not met its own bug. Both decide before any table is computed.

## 2. The contract of the general emitter

`emit(t, B, m, src, dst)` emits V = B·m DFTs of length n = t.n: B adjacent vectors, in m groups.

- **Source.** Element j of vector β (β < V) is *position* j·V + β of `src`.
- **Destination.** Output k of vector β = c + B·a (c < B, a < m) is *position* (k + n·a)·B + c of
  `dst`. This is what a Cooley-Tukey pass and a Good-Thomas stage want of the transform inside them.
- **A place** (`src`, `dst`) is a buffer and an optional map. Without a map, position i is element i.
  With one, it is element map[i].
- `src` and `dst` are different buffers, except at the root of an IN_PLACE plan, where both are OUT.
- `src` is dead when the call returns, and may be overwritten after its last read. Any of the first
  n·V elements of `dst`'s buffer may hold working data until the last op.
- **The last op writes all n·V positions of `dst`.**

The last line is what makes everything nest. A node that reorders its output hands its last child a
`dst` with a map, and the child's last op is then one INDEXED DST that covers its whole table, which
is rule D2. A node that reorders its input hands its first child a `src` with a map, in the same way.
Maps compose: a Rader block that reads through Good-Thomas's gather reads through one table, the
composition. No op is ever spent on an index map alone. In particular the extra COPY that
`good-thomas.md` §7 (rule 2) foresees for a sub-plan that ends in several ops is never needed, since
no node ends that way: Rader's block ends in one ADDB over all outputs (§4).

The root call is `emit(t, 1, 1, IN, OUT)`, or with OUT twice for IN_PLACE.

## 3. Buffers

**Transients.** T0, T1 and T2, made when first needed, each as long as its largest use. A step that
needs one takes the first that is neither of the two buffers it must keep. While a nested transform
runs, the only transient its callers still need is its source (anything else they keep is in the
cells below), so leaving out two buffers is enough at any depth, and three transients are enough
altogether.

**Cells.** One buffer for what a Rader block keeps across its transforms: x₀ and A₀, 2V elements.
Nested blocks stack theirs: a block takes the next 2V and gives them back at its end.

So a plan has at most four SCRATCH buffers, at any nesting depth.

**The step chain.** Cooley-Tukey and Good-Thomas are chains of K transforms over the same n·V
elements, from `src` to `dst`. The last writes `dst`. A step with an even, non-zero number of steps
after it writes `dst`'s buffer, unless it reads it; any other writes a transient. So the last step
never reads what it writes. Out of place, a chain of K ≥ 2 leaves takes one transient of n. IN_PLACE,
the first step reads OUT and so cannot write it: an even K still takes one transient, and an odd K
takes two. (`stockham` has another way out for a tree it names, an in-place last pass:
`stockham-ct.md` §5.)

## 4. The ops of each node

V = B·m throughout. A slot is written buffer, inner stride, (strides), and an offset only when it is
not 0. GEN is the GENERIC DFT, with its roots as AUX. A fixed radix is 2, 3, 4, 5, 7, 8 or 16.

**Leaf** (`codelet r`, `direct r`): one DFT, GEN for `direct`. counts (B, m); SRC inner V, (1, B); DST
inner B, (1, r·B). `direct 1` is a COPY of V elements.

**Cooley-Tukey**, pass i of radix r, with l = r₁···r_{i−1}, a = n/(l·r), e = l·B and M = a·m. Every
pass is `emit(child, e, M, ...)`, its child being a leaf where the tree gives none. What is left is
the twiddles, on every pass but the first under DIT and the last under DIF:

| The pass is | DIT | DIF |
|---|---|---|
| a codelet | TW_IN on its op, ω_{lr}^{jb} | TW_OUT on its op, ω_{ar}^{kb} |
| anything else | a CMUL in place on its input, before it: counts (B, l, M, r) | a CMUL in place on its output, after it: counts (e, r, m, a) |

The CMUL is there because format v1 has twiddles on fixed-radix DFT ops only. It always has a whole
real buffer to work on: the pass before a twiddled DIT pass, or after a twiddled DIF one, is in the
same chain. These CMULs are the only ops with four loops.

**Good-Thomas**, k ≥ 2 coprime factors n₁, ..., n_k, variant `scratch`. Nothing of its own: k stages,
stage i being `emit(child i, B·n₁···n_{i−1}, m·n_{i+1}···n_k, ...)`. The first reads through the map

  (j₁, ..., j_k), j₁ most significant → input Σ_i (n/n_i)·j_i mod n,

and the last writes through

  k₁ + n₁k₂ + n₁n₂k₃ + ... → output k, the residue mod n with k ≡ k_i mod n_i for every i.

With input index Σ (n/n_i) j_i, ω_n^{jk} = Π_i ω_{n_i}^{j_i k} = Π_i ω_{n_i}^{j_i k_i}, so there are
no twiddles (`good-thomas.md` §1 does the case k = 2).

**Rader** (`rader.md` §2), for a prime q with generator g and a correlation of length N (q − 1 in form
(a); M in form (b)). The gather takes position μ to input g^μ for μ < q − 1, and position q − 1 to input
0. The scatter is the same map on the outputs: D_μ, the correlation, belongs to output g^μ.

| # | Op | What it does |
|---|---|---|
| 1 | COPY V | x₀ into its cells, AFFINE if `src` has no map, else through the gather, offset (q − 1)·V |
| 2 | COPY (q − 1)·V, ZERO (N − q + 1)·V | form (b) only: gather and pad into a transient |
| 3 | `emit(first, V, 1, ...)` | A = DFT of length N, read through the gather in form (a) |
| 4 | COPY V | A₀ = the sum of the x_j, j ≥ 1, into its cells |
| 5 | CMUL (V, N) | by the kernel, in place; with `fuse`, the second transform's first pass has it as TW_IN instead |
| 6 | `emit(second, V, 1, ...)` | D, the correlation, of length N |
| 7 | COPY V | A₀ to position q − 1 of D |
| 8 | ADDB (V, q) | output g^μ = D_μ + x₀, output 0 = A₀ + x₀, all through the scatter |

After the x₀ copy only the first transform reads `src`, or in form (b) only the gather COPY. From the
last of those reads on, its buffer is free, so D can take its place. Steps 4 and 7 are what lets one
ADDB end the block.

**Bluestein** (`bluestein.md` §2) with a convolution length M: CMUL by the chirp into a transient,
ZERO of the M − n elements after it (if any), `emit(first, V, 1, ...)`, CMUL in place by the kernel,
`emit(second, V, 1, ...)`, and a CMUL by the chirp that reads the second transform's output reversed,
through a gather, and writes `dst` with counts (B, n, m).

**Adapters.** `to_scratch` is a COPY of n·V elements into a transient and the child from there.
`in_place_by_copy` is the child into a transient and a COPY to `dst`. Below the root it is legal in
any plan, as a plain copy.

**Tables** are made when an op first needs them, and shared by what they are: the twiddles of (l, r),
the roots of r, the kernel of (q, N) and so on, and an index map by its parameters and those of the
maps it is composed with. A gather is an index table, a scatter a PERM one.

## 5. Why every op passes the verifier

- **At most 4 loops.** B and m are numbers, not loops: a nested transform sees one batch (B, m)
  however deep it is. The CMULs of §4 have 4 and no other op has more than 3.
- **D1.** Sort a DST's loops by stride, its inner stride with its element count among them. A leaf has
  (1, B), (B, r), (rB, m); a DIT or DIF pass (1, e), (e, r), (re, M); the CMULs the same with one
  factor split in two; Rader's and Bluestein's ops (1, V), (V, N); Bluestein's last CMUL (1, B), (B, n),
  (nB, m). Each stride is the one before times its count, so each DST is an interval, from its offset.
- **D2.** An INDEXED DST is only ever the last op's of some node, which writes all its positions from
  0, through a map that is a bijection: the CRT, Rader's order, or a composition of these.
- **D3.** A transient or the cells are never IN, and `dst` at the root is OUT. IN_PLACE names OUT only.
- **A1, A2.** `src` and `dst` of an op are different buffers by §3, or the same slot (the in-place
  CMULs). A buffer AUX is only the ADDB's, the cells, which are no DST there.
- **I1.** Each transform writes all of what the next reads: Rader (b) and Bluestein pad with ZERO to N,
  and Rader (a)'s position q − 1 of D is step 7's. The reversal's bound is all of Bluestein's M·V, which
  the second transform wrote.
- **F1.** The root's last op writes all of OUT.
- **W1.** §6's W is the rule's own sum, so a plan over 2³⁴ is refused before it is written.
- **The unit-stream check** (`validate.hpp`). Every op that is not a DFT, and every AFFINE codelet op
  with a loop, has stride 1 on its first loop in SRC or DST: its B, its V, or, when that is 1 and the
  loop is gone, the next one. `lower` checks it on each composed plan.

## 6. Sizes

`general_size(tree, in_place)` gives a composed plan's ops, tables, buffers, work elements, W and blob
bytes exactly, without emitting anything. Per node, with the children's:

| Node | ops | W per vector |
|---|---|---|
| codelet r | 1 | r |
| direct r | 1 | r² (1 for r = 1) |
| Cooley-Tukey | Σ passes + 1 for each twiddled pass that is not a codelet | Σ (n/r)·W(pass) + n for each such CMUL |
| Good-Thomas | Σ children | Σ (n/n_i)·W(child i) |
| Rader, N | both transforms + 5, + 2 in form (b), − 1 with `fuse` | both transforms + 3 + q, + N in form (b), + N without `fuse` |
| Bluestein, M | both transforms + 3, + 1 if M > n | both transforms + n + 2M |
| adapter | child + 1 | child + n |

Tables and buffers are not sums over nodes, since they are shared, so the model walks the tree with the
emitter's arguments and collects table names and buffer lengths. It is written apart from the emitter,
and shares no code with it; `lower` compares the two on every composed plan, and so do the tests.
The tests also add up the table above over the tree alone, and hold the plan's ops and W against that.
`stockham` and `rader` have models of their own plans (`entry_size`), and no other entry point can pass
a cap that its tree function does not already check.

## 7. What v1 does not lower

**By shape**, one rule, `v1_limit::scope`: a Good-Thomas node of variant `direct` or `rotated` lowers
only as the plan `good_thomas` writes: at the root, with the two leaves `good_thomas_tree` gives it, and
`direct` only out of place. Anywhere else (three factors, a factor that is not a leaf, another leaf such
as the GENERIC DFT of 2, below another node or an adapter) the two variants are refused. In general they
need a DFT with rotated outputs, or a scatter in two steps, which only a leaf has. v1 could hold some of
the refused trees, such as `good_thomas`'s own plan under an adapter, but the emitter leaves them out.
No split of N is lost to this: the same split lowers as `scratch`. One thing is lost IN_PLACE: the
adapter `in_place_by_copy` over `gt ... direct` has no plan, so there the plan is `scratch`, whose work
area of n elements is the adapter's.

**By a cap**, on the plan of the whole tree, the general emitter's or the entry point's:

| Cap (`docs/format.md` §2, §5, §6) | `v1_limit` | The smallest excess the tests show |
|---|---|---|
| 4096 ops | `ops` | nine nested Rader blocks for 3 have 4089; seven adapters fit on top, eight do not |
| 64 tables | `tables` | nested Bluestein blocks from n = 2, all M different, reach 64; one more pass over them has 65 |
| 2²⁸ work elements | `work_elems` | `gt (direct 64) (bluestein 1048575 M=2097152 ...)` has 2²⁸; M = 2099520 does not fit |
| W ≤ 2³⁴ | `work` | `gt (direct 39) (bluestein 524287 ...)` over GENERIC passes of 64 fits, with 41 it does not |
| 2³¹ blob bytes | `blob_bytes` | `stockham` at 2²⁶ fits, at 2²⁷ it does not |

They are reported in the order of `first_over`: scope, ops, buffers, tables, work_elems, work,
blob_bytes. The caps on buffers (at most 6 of 16, §3), loops (§5) and indexed bases (an INDEXED slot has
an offset only in Rader's x₀ COPY, into the table) are out of reach.

**For every N ≤ 4096, every family N has is available.** `Compose.EveryNTo4096IsLowerableInEveryFamily`
pins it, in both placements, for one tree per family: Cooley-Tukey with nested Rader blocks for the
3531 composite N, Good-Thomas by prime powers for the 3491 with two primes or more, Rader in each form
for the 563 odd primes, and Bluestein at the smallest M for all 4095 from 2.

**The callers.**

- **Placement.** It is an argument of `lowerable` because the answer can depend on it: `gt ... direct`
  has no IN_PLACE form, and a chain's second transient (§3) can pass the work area's cap IN_PLACE alone.
- **B0, B1 and B1′.** A composed plan's ops and W add up over the tree, so a DP on operation counts is
  additive. The caps are not: they hold for the whole plan, and tables are shared, so a tree of lowerable
  parts need not be lowerable. A DP therefore builds only trees in scope (`scratch` for Good-Thomas) and
  calls `lowerable` on the tree it chose. If the answer is no, the planner has no plan at that N, which
  is reported: it neither looks for a second best nor passes the N over in silence. What such an N means
  for the comparisons of `docs/prereg.md` is in `docs/prereg-deviations.md`, entry 6. The one shape that
  lowers out of place and not IN_PLACE is the `gt ... direct` above; beyond it only a cap can differ,
  through a second transient.
- **The counting DP and the audit sample** (M4). Two things must be fixed before plans are counted. The
  grammar of well-formed trees is infinite (adapters on adapters, Bluestein for 2 over M = 4 over ...),
  so the count needs a finite one, such as `docs/plan.md` §3's, which offers padded candidates only for
  an N with a prime factor above 7. And caps are properties of whole trees, so a count of *lowerable*
  trees is no sum over states. So the grammar is counted without asking `lowerable`, and a drawn tree
  that it refuses is treated as `docs/prereg.md` §6 treats a plan that the loader rejects: it leaves the
  sample and is reported (`docs/prereg-deviations.md`, entry 6).

## 8. Worked examples

Sizes are ops / tables / buffers / work elements / W / blob bytes, and L is `accuracy_depth`.
`Compose.WorkedExamples` pins all of them, and runs each plan in both directions and placements against
the naive DFT. In the op lists a slot is buffer, inner stride, (strides), `[t]` for an index table.

### 8.1 Three factors

`gt 165 scratch (codelet 3) (codelet 5) (direct 11)`: 3 / 3 / 3 / 165 / 2145 / 2072, L = 8. T0 has 165
elements; t0 is the gather, t1 the scatter (PERM), t2 the roots of 11.

```
0 DFT3      [55]     OUT     inner 1   (3)      <- IN[t0]  inner 55  (1)
1 DFT5      [3,11]   T0      inner 3   (1,15)   <- OUT     inner 33  (1,3)
2 DFT11 GEN [15]     OUT[t1] inner 15  (1)      <- T0      inner 15  (1)      AUX t2
```

Stage 1 has two stages after it, an even number, so it writes OUT; stage 2 has one, so it writes T0.
Under `in_place_by_copy`, IN_PLACE, the plan is 4 / 3 / 4 / 330 / 2310 / 2216.

### 8.2 A Rader block under Good-Thomas

`gt 804 scratch (direct 12) (rader 67 a M=66 (stockham 66 dit [11 3 2]) (stockham 66 dit [11 3 2]))`:
12 / 8 / 5 / 1620 / 31872 / 14528, and L = 10 + 7 + 7 + 7 = 31. The block has V = B = 12. T0 has 804
elements, W (the cells) 24, T1 792. t0 is the gather of 804, t2 the block's gather, t6 the kernel, and t7
the block's scatter composed with the CRT.

```
 0 DFT12 GEN   [67]       T0       inner 1    (12)         <- IN[t0]  inner 67   (1)         AUX t1
 1 COPY        [12]       W                   (1)          <- T0                 (1)
 2 DFT11 GEN   [12,6]     T1       inner 12   (1,132)      <- T0[t2]  inner 72   (1,12)      AUX t3
 3 DFT3 TW_IN  [12,11,2]  T0       inner 132  (1,12,396)   <- T1      inner 264  (1,12,132)  AUX t4 (0,3,0)
 4 DFT2 TW_IN  [12,33]    T1       inner 396  (1,12)       <- T0      inner 396  (1,12)      AUX t5 (0,2)
 5 COPY        [12]       W off 12            (1)          <- T1                 (1)
 6 CMUL        [12,66]    T1                  (1,12)       <- T1                 (1,12)      AUX t6 (0,1)
 7 DFT11 GEN   [12,6]     T0       inner 12   (1,132)      <- T1      inner 72   (1,12)      AUX t3
 8 DFT3 TW_IN  [12,11,2]  T1       inner 132  (1,12,396)   <- T0      inner 264  (1,12,132)  AUX t4 (0,3,0)
 9 DFT2 TW_IN  [12,33]    T0       inner 396  (1,12)       <- T1      inner 396  (1,12)      AUX t5 (0,2)
10 COPY        [12]       T0 off 792          (1)          <- W off 12           (1)
11 ADDB        [12,67]    OUT[t7]             (1,12)       <- T0                 (1,12)      AUX W (1,0)
```

Op 3 writes over T0, the block's source: op 1 and op 2 have read it. With the block first
(`gt 804 scratch (rader 67 ...) (direct 12)`) the plan is 12 / 8 / 6 / 2424 / 31872 / 14544, and the x₀
COPY, op 0 there, reads through the gather, since the block's source is IN through Good-Thomas's map.
With form (b) at M = 135 it is 16 / 8 / 6 / 4884 / 26688 / 17136, or with the kernel folded into the
second transform's first pass 15 / 8 / 6 / 4884 / 25068 / 17008, and L = 34.

### 8.3 A Rader block on a DIF pass

`stockham 268 dif [4 67] (rader 67 a M=66 ...)`, the same block: 12 / 7 / 5 / 540 / 7676 / 11096, L = 30.
The twiddle-free pass of a DIF split is its last, so the block has B = 4 and m = 1, and op 0 is
`DFT4 TW_OUT [67] T0 inner 1 (4) <- IN inner 67 (1)`. Ops 1 to 11 are those of §8.2 with V = 4.

### 8.4 Bluestein under Good-Thomas

`gt 92 scratch (codelet 4) (bluestein 23 M=45 (stockham 45 dit [5 3 3]) (stockham 45 dit [5 3 3]))`:
11 / 7 / 4 / 360 / 1624 / 4856, L = 25. V = 4, and T0 and T1 have 180 elements. t1 is the chirp, t4 the
kernel, t5 the reversal, t6 the CRT scatter.

```
 0 DFT4        [23]      T0       inner 1   (4)         <- IN[t0]  inner 23  (1)
 1 CMUL        [4,23]    T1                 (1,4)       <- T0                (1,4)      AUX t1 (0,1)
 2 ZERO        [88]      T1 off 92          (1)
 3 DFT5        [4,9]     T0       inner 4   (1,20)      <- T1      inner 36  (1,4)
 4 DFT3 TW_IN  [4,5,3]   T1       inner 20  (1,4,60)    <- T0      inner 60  (1,4,20)   AUX t2 (0,3,0)
 5 DFT3 TW_IN  [4,15]    T0       inner 60  (1,4)       <- T1      inner 60  (1,4)      AUX t3 (0,3)
 6 CMUL        [4,45]    T0                 (1,4)       <- T0                (1,4)      AUX t4 (0,1)
 7 to 9                  as 3 to 5, with T0 and T1 exchanged
10 CMUL        [4,23]    OUT[t6]            (1,4)       <- T1[t5]            (1,4)      AUX t1 (0,1)
```

### 8.5 Twiddles on a pass that is no codelet

`stockham 143 dit [13 11]`: 3 / 3 / 3 / 143 / 3575 / 3240, L = 8. No entry point writes it: `stockham`
takes a GENERIC pass only where there are no twiddles.

```
0 DFT13 GEN  [11]      T0    inner 1   (13)    <- IN    inner 11  (1)      AUX t0
1 CMUL       [13,11]   T0              (1,13)  <- T0              (1,13)   AUX t1 (11,1)
2 DFT11 GEN  [13]      OUT   inner 13  (1)     <- T0    inner 13  (1)      AUX t2
```

A Rader block on a twiddled pass is the same with its ops for op 2, such as both passes of
`stockham 4489 dit [67 67]`: 23 / 8 / 6 / 13534 / 252657 / 131816 IN_PLACE, L = 13 + 7 + 7 + 7 = 34.

## 9. Why there is no Python model, and what stands in for it

The four lowerings before this one were written in Python first, to find out what the format needs. The
composer asks nothing new of it: each op above is one that a modelled lowering already writes, batched.
What is new is the arithmetic of positions and the choice of buffers, and a model of that would be the
same recursion in another language. So the checks are of the plans themselves:

- **Two implementations of the sizes.** `general_size` against the plan's own sizes as `fcp_load` has
  them, over 19 531 trees of every non-test N ≤ 512 and 900 random ones; and the ops and W of the same
  plans against §6's table added up over the tree, so that most plans of some other tree show.
- **The core's verifier** on all of those plans.
- **The DFT itself**: composed plans of every kind against the double-double reference, within 8·u·L, for
  N ≤ 512 and the worked examples, and the train lengths 20813 and 555179.
- **Closed forms where there are any**: k-factor Good-Thomas's two maps against loops over the digits.
- **Negative controls**: plans with one thing wrong, which the verifier or the error bound must refuse.

`tests/compose_test.cpp` has them. A test length is the root of a tree in it only as one of all N ≤ 4096,
which are planned and loaded there and never run. As a node inside another length's plan it may appear,
and often does (`docs/prereg.md` §2, deviation 1).

## 10. A node on its own

B3m times each candidate of a node in the context its parent gives it (`docs/prereg.md` §2): V
transforms of length n in the layout of §2, from a place to a place. Format v1 has no root batch
count. IN and OUT are exactly the plan's n long, and nothing in a plan says it computes one DFT. So a
node runs on its own as a plan whose n is its context's **extent**, n·V:

```
emit_in_context(t, B, m, src_map, dst_map)  =  emit(t, B, m, IN [through src_map], OUT [through dst_map])
```

on a builder of length n·B·m. This is the root's call of §2 with B and m kept, and a map on either side
when the context has one. The maps are given: which map a context's instance uses is B3m's choice, not
the emitter's.

- **What it is.** Its ops are the ones the emitter writes for t at that place in any parent, with
  other buffer and table ids and offsets. Inside a parent, `src` may be a transient. Here it is IN, so
  the node's own transients are the lowest free ones. Each op's shape (`planner/features.hpp`) is the
  same either way: `shapes_in(t, c)` of `planner/node_ops.hpp`, the list B2's DP costs.
- **Why it loads.** §5 holds as it does for the root:
  - I1: IN starts written, and every position the node reads is below n·V.
  - F1: the node's last op writes all n·V positions of `dst`, here all of OUT.
  - D2: a given `dst_map` is a permutation of [0, n·V), so OUT through it is a PERM table that the
    last op covers.
  - D3: IN is never written, since only a transient is ever overwritten after its last read.
- **What it is not.**
  - A Rader node's second transform with the kernel folded in has no plan of its own. Its first pass
    reads the kernel table, so it runs inside its Rader node.
  - An IN_PLACE root is `emit_general`'s alone: no other context is in place.
  - With B = m = 1 and no maps, the plan is `emit_general(t, inverse, false)`, byte for byte.
- **Lengths.** A context's extent is the root's N through splits and Good-Thomas nodes. Under a
  convolution it is V·M, which can be a test length although the tree's N is not. A test that runs a
  node on its own checks both n and n·V with `require_non_test`.

`tests/model_test.cpp` checks, on random trees of train and unlisted lengths:
- the shapes against `shapes_in` in all four mapped and unmapped contexts;
- that the core loads every such plan;
- the outputs against the double-double reference, through the layout of §2;
- the root case against `emit_general`, byte for byte.
