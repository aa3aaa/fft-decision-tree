# Good-Thomas lowering

Status: **on paper and in the model (M1), and ported to C++ (M2).** Every plan here is built by
`tools/lowerings/lower_goodthomas.py` with `tools/fmt_model.py` and checked by its verifier and
executor (§10). The port is `planner/goodthomas.cpp`, and `tests/goodthomas_test.cpp` holds it to
the model. Rule names (O3, D1, A1, ...) are those of `docs/format.md` §6; "the format" means
that document.

## 1. The algorithm

n = n1·n2 with gcd(n1, n2) = 1 and 2 ≤ n1, n2 ≤ 64, so each factor is one direct DFT op: a
fixed-radix codelet for r ∈ {2, 3, 4, 5, 7, 8, 16}, otherwise the generic DFT with its roots in
AUX. ω_r = exp(s·2πi/r) with s = −1 forward and +1 inverse (format §3).

Let u1 = n2⁻¹ mod n1, u2 = n1⁻¹ mod n2, e1 = n2·u1 and e2 = n1·u2. Then
CRT(a, b) = (e1·a + e2·b) mod n is the unique k < n with k ≡ a (mod n1) and k ≡ b (mod n2).
Index the input by the Ruritanian map and the output by the CRT map:

    j = (n2·j1 + n1·j2) mod n,        k = CRT(k1, k2),        j1, k1 < n1,  j2, k2 < n2.

Both maps are bijections from [0, n1) × [0, n2) onto [0, n). In jk, the cross terms carry
n2·e2 = n·u2 and n1·e1 = n·u1, so they vanish mod n, and jk ≡ n2·e1·j1·k1 + n1·e2·j2·k2. Because
e1 ≡ 1 (mod n1), ω_n^(n2·e1·m) = ω_n1^(e1·m) = ω_n1^m, and likewise for the second term. So

    X[CRT(k1, k2)] = Σ_j2 ω_n2^(j2·k2) · Σ_j1 ω_n1^(j1·k1) · x[(n2·j1 + n1·j2) mod n]

is a plain n1 × n2 two-dimensional DFT with no twiddles: n2 DFTs of length n1, then n1 DFTs of
length n2. The index maps do all the work that twiddles do in Cooley-Tukey, and the format
carries them as two INDEX_U32 tables.

## 2. The parts of the format this uses

- An op runs Π counts invocations i = (i0, ..., i3). The j-th element of a slot in invocation i
  has address q = off + Σ_d i_d·strides[d] + j·inner. An AFFINE slot names element q of its
  target buffer (or COMPLEX table). An INDEXED slot names element T[q] of its target buffer,
  where T is the slot's INDEX_U32 table.
- **D1**: the DST addresses are a dense tiling. Sort the (stride, count) pairs of the loops with
  count > 1, plus (inner, r); the smallest stride is 1 and each next stride is the previous
  stride × its count. The op then writes [off, off + extent) once each.
- **D2**: an INDEXED DST uses a PERM table with off = 0 and extent = the table's len, so it writes
  all of [0, len) of its target once each.
- **A1**: DST and SRC in the same memory have disjoint hulls, or are exactly the same slot (an
  in-place op). The hull of an INDEXED slot is [0, bound) of its target.
- **I1**: every read lies inside what earlier ops wrote; an INDEXED read needs [0, bound) written.
  **F1**: OUT is fully written at the end. **W(P)** = Σ over ops of Π counts × max(DST, SRC
  elements per invocation), with r² per invocation for a generic r-point DFT (format §5).

## 3. One grid layout

Every table, and the scratch, stores the n1 × n2 grid row-major: cell (a, b), a < n1, b < n2,
sits at position q = n2·a + b. The two ops walk the grid in the two directions:

| | does | loop (counts) | element index | q | off | strides | inner |
|---|---|---|---|---|---|---|---|
| op 0 | n1-point DFTs down the columns | i0 = j2, count n2 | j1 (read), k1 (written) | n2·j1 + j2 | 0 | [1] | n2 |
| op 1 | n2-point DFTs along the rows | i0 = k1, count n1 | j2 (read), k2 (written) | n2·k1 + j2 | 0 | [n2] | 1 |

Both patterns are **dense tilings of [0, n)**. Op 0's pairs are (1, n2) from its loop and
(n2, n1) from inner; op 1's are (1, n2) from inner and (n2, n1) from its loop. Sorted, both are
(1, n2), (n2, n1): the smallest stride is 1, the next is n2 = 1·n2, the two strides differ
(n2 ≥ 2), and the extent is n2·n1 = n. The largest address (max corner) is n − 1 in both. Unused
dimensions have count 1 and stride 0 (canonical form), so every op has ndims = 1.

Every D1 argument in §5 and §6 is this paragraph, whichever buffer or table the slot targets.

## 4. Tables

| Table | Kind | len | bound | Entry at q = n2·a + b |
|---|---|---|---|---|
| R | INDEX_U32 | n | n | (n2·a + n1·b) mod n: where input cell (a, b) is in IN |
| C | INDEX_U32, PERM | n | n | CRT(a, b) = (e1·a + e2·b) mod n: where output cell (a, b) goes in OUT |
| roots_r | COMPLEX | r | 0 | a_m = ω_r^m, one table per factor without a fixed codelet |

C must be PERM because it is an INDEXED DST (D2). R is a bijection as well, but it is only ever
read through (an INDEXED SRC), which needs no PERM flag, so the flag is left off and T4's cycle
walk is spared. So nothing checks that R is a bijection (and no rule could tell a wrong
permutation from the right one): a non-coprime split would give a memory-safe plan that
computes the wrong transform, so the lowering refuses non-coprime factors itself.

Example, n = 15 = 3 × 5 (u1 = 2, u2 = 2, e1 = 10, e2 = 6), rows a = 0, 1, 2:

    R = 0  3  6  9 12 |  5  8 11 14  2 | 10 13  1  4  7
    C = 0  6 12  3  9 | 10  1  7 13  4 |  5 11  2  8 14

## 5. The default lowering: `scratch`

Buffers: 0 IN, 1 OUT, 2 S = SCRATCH [0, n), so **work_elems = n**. Tables: T0 = R, T1 = C, then
roots_n1 and/or roots_n2 for each factor outside {2, 3, 4, 5, 7, 8, 16} (0 to 2 tables).
**Two ops.** Valid with and without IN_PLACE.

| Op | Opcode | counts | DST | SRC | AUX |
|---|---|---|---|---|---|
| 0 | DFT r = n1 | [n2] | AFFINE S; off 0, inner n2, strides [1] | INDEXED IN (buffer 1 with IN_PLACE) through R; off 0, inner n2, strides [1] | NONE, or roots_n1 (off 0, inner 1, strides [0]) |
| 1 | DFT r = n2 | [n1] | INDEXED OUT through C; off 0, inner 1, strides [n2] | AFFINE S; off 0, inner 1, strides [n2] | NONE, or roots_n2 (off 0, inner 1, strides [0]) |

Op 0 sets S[n2·k1 + j2] = Σ_j1 ω_n1^(j1·k1) x[R[n2·j1 + j2]], and op 1 sets
OUT[C[n2·k1 + k2]] = Σ_j2 ω_n2^(j2·k2) S[n2·k1 + j2], which is §1's formula.

**Op 0.**
- O3: the largest q is n − 1, below len R = n and len S = n; the roots slot's largest address is
  r − 1 < r. O4: len IN = n ≥ bound R = n.
- D1: §3, so it writes S[0, n) once each. D3: DST is S.
- A1: SRC is in IN and DST in S, different memory, also with IN_PLACE (S is never the shared
  memory). A2: no buffer AUX (A2 concerns ADDB's buffer AUX; tables are read-only blob data).
- I1: the INDEXED read of IN needs IN[0, n) written, and IN starts full. With IN_PLACE the read
  names buffer 1, the only name of the shared memory (format §4), which starts full for reads.

**Op 1.**
- O3: the largest q is n − 1 in S and in C. O4: len OUT = n ≥ bound C = n.
- D1: §3. D2: C is PERM, off = 0, extent n = len C, so it writes all of OUT[0, n) once each.
  D3: DST is OUT.
- A1: SRC is in S and DST in OUT. A2: no buffer AUX.
- I1: the AFFINE read's hull is S[0, n − 1], inside S[0, n) written by op 0.

**Initialisation trace** (written sets after each op):

| After | IN | S | OUT |
|---|---|---|---|
| start | [0, n) | ∅ | ∅ (with IN_PLACE: the shared memory, full for reads, nothing written by an op yet) |
| op 0 | [0, n) | [0, n) | ∅ |
| op 1 | [0, n) | [0, n) | [0, n) |

**F1**: op 1 writes OUT[0, n). **W(P)** = n2·s(n1) + n1·s(n2), where an r-point op costs
s(r) = r per invocation as a codelet and r² as a generic DFT. So W(P) = n·(c(n1) + c(n2)), with
c(r) = 1 for a codelet and r for a generic op: **2n** when both are codelets. Every element is
gathered once and scattered once.

## 6. Scratch-free lowerings

### 6.1 `direct`

OUT holds the intermediate grid. Buffers IN, OUT; **work_elems = 0**. Tables R, C, roots as in §5.
**Two ops. Not valid with IN_PLACE.**

| Op | Opcode | counts | DST | SRC |
|---|---|---|---|---|
| 0 | DFT n1 | [n2] | INDEXED OUT through C; off 0, inner n2, strides [1] | INDEXED IN through R; off 0, inner n2, strides [1] |
| 1 | DFT n2 | [n1] | INDEXED OUT through C; off 0, inner 1, strides [n2] | the same slot as DST |

AUX as in §5. Op 0 leaves cell (k1, j2) at OUT[C[n2·k1 + j2]]; op 1 reads it at that same table
position and overwrites it with X~[k1, k2] at OUT[C[n2·k1 + k2]].

- Op 0: D1 §3; D2 (C is PERM, off 0, extent n), so it writes OUT[0, n). A1: IN and OUT are
  different memory. With IN_PLACE both slots name buffer 1, both hulls are [0, n) and the slots
  differ (R against C), so A1 rejects it. That is right: an invocation would overwrite elements
  that later invocations still have to gather. I1: IN is full.
- Op 1: D1 §3; D2 as op 0. A1: SRC and DST are the same slot, so it is an in-place op. It is
  sound because the DST map is injective (D1 and PERM) and SRC = DST, so each invocation reads
  exactly the n2 elements it writes, and no other invocation touches them. I1: the INDEXED read
  needs OUT[0, n) written, which op 0 did.
- Trace: OUT is [0, n) after op 0 and stays so. F1 holds. W(P) as in §5.

### 6.2 `rotated`

Use the CRT map for the input too: j = CRT(j1, j2). Because e1² ≡ e1, e2² ≡ e2 and e1·e2 ≡ 0
(mod n), jk ≡ e1·j1·k1 + e2·j2·k2, and ω_n^(e1·m) = ω_n1^(u1·m). So

    X[CRT(k1, k2)] = Σ_j2 ζ2^(j2·k2) · Σ_j1 ζ1^(j1·k1) · x[CRT(j1, j2)],   ζ1 = ω_n1^u1,  ζ2 = ω_n2^u2.

It is the same two-stage structure, but each one-dimensional DFT is **rotated**: its root is
another primitive r-th root of unity. The generic DFT computes y_k = Σ_j x_j·a_((jk) mod r) with
a_m taken from AUX, so a roots table a_m = ω_r^(u·m) makes it the rotated DFT. A fixed codelet is
used only when u = 1 (r = 2, or 4 in 4 × 9, for example). For 3 × 5, u1 = u2 = 2 and both ops are
generic.

Because input and output use the same table, both ops can be in place. Buffers IN, OUT;
**work_elems = 0**; tables C and up to two rotated roots tables. **Two ops. Valid with and without
IN_PLACE.** Let src0 be IN without IN_PLACE and buffer 1 with it.

| Op | Opcode | counts | DST | SRC | AUX |
|---|---|---|---|---|---|
| 0 | DFT n1, generic unless u1 = 1 | [n2] | INDEXED OUT through C; off 0, inner n2, strides [1] | INDEXED src0 through C; same fields | roots a_m = ω_n1^(u1·m) |
| 1 | DFT n2, generic unless u2 = 1 | [n1] | INDEXED OUT through C; off 0, inner 1, strides [n2] | the same slot as DST | roots a_m = ω_n2^(u2·m) |

- Op 0: D1 §3, D2 C. Without IN_PLACE, A1 sees different memory and I1 sees a full IN. With
  IN_PLACE, SRC and DST are the same slot (both name buffer 1), so it is in place for the reason
  given in §6.1, and I1 holds because the shared memory starts full for reads.
- Op 1: as op 1 of §6.1.
- Trace, F1, W(P): as §6.1, with c(r) = r for each generic (rotated) op: 3 × 5 has 8n.

This lowering relies on three rules, all now adopted (§9, G1 to G3): an in-place slot match
includes `index`, IN_PLACE names the shared memory only as buffer 1, and the generic DFT uses its
AUX values as given.

### 6.3 Choosing between them

| | scratch | direct | rotated |
|---|---|---|---|
| work_elems | n | 0 | 0 |
| index tables | R, C (8n bytes) | R, C | C (4n bytes) |
| codelets | fixed where r has one | fixed where r has one | generic unless u = 1 |
| indexed element accesses | 2n (1 gather, 1 scatter) | 4n | 4n |
| IN_PLACE | yes | no (A1) | yes |

All three have 2 ops. W(P) (§5) is the same for `scratch` and `direct`, and higher for `rotated`
wherever u ≠ 1 turns a codelet into a generic op (3 × 5: 2n against 8n). Which is cheapest is the
cost model's question (its re-indexing feature and the codelet κ for fixed and generic radices),
not the format's.

**Batch stride.** `docs/plan.md` §3 asks lowerings to make the innermost batch stride 1: stride 1
along dimension 0, the loop a codelet is vectorised over, on SRC or on DST. The two ops of
`scratch` cannot both have it: op 0 writes S with batch stride s0, op 1 reads it with batch
stride s1, and D1 forces {s0, s1} = {1, n2} (or {n1, 1} in the transposed layout). This lowering
gives batch stride 1 to both slots of op 0 and contiguous elements (inner 1) to op 1, whose two
slots both step n2 per invocation. Whatever layout S has, one op walks it in memory with a batch
stride of n1 or n2.

The IR validator exempts that op (decision D15; `planner/validate.cpp`, `is_staged`). Op 1's DST
is INDEXED, the scatter through C, so the executor stages it: it gathers each invocation's
elements into a contiguous stage block, runs the codelet there and scatters the results
(`core/exec.c`, the condition `core/load.c` counts the stage blocks by). No codelet runs on op 1's
strides, so they cost nothing the rule is there to prevent. The exemption covers exactly the DFT
ops that are GENERIC or have an INDEXED DST or SRC: here op 1 of `scratch` (and op 0, which has
stride 1 anyway), both ops of `direct` and `rotated`, and in §7 the gather (op 0, stride 1
anyway), the scatter (the last op) and, when P has no codelet, the first Cooley-Tukey pass. An
AFFINE op the executor does not stage, a codelet or a CMUL, gets its stride-1 loop as dimension 0:
§7's first Cooley-Tukey pass when P has a codelet, and its twiddle CMUL. The lowering gives that
pass the same loop order when P is generic.

## 7. Composition: a factor above 64

Example n = 9 × 128 = 1152, implemented as `lower_gt_ct(9, 16, 8)`. The 128-point DFTs are a
two-pass Cooley-Tukey (DIT) sub-plan, 128 = P·Q with P = 16 and Q = 8, j2 = Q·ja + jb and
k2 = ka + P·kb, batched over k1 by one more loop:

| Op | Opcode | counts | DST | SRC | AUX |
|---|---|---|---|---|---|
| 0 | DFT 9, generic | [128] (j2) | AFFINE S; off 0, inner 128, strides [1] | INDEXED IN (buffer 1 with IN_PLACE) through R; off 0, inner 128, strides [1] | roots_9 |
| 1 | DFT 16 | [8, 9] (jb, k1) | AFFINE S; off 0, inner 8, strides [1, 128] | the same slot (in place) | NONE |
| 2 | DFT 8, TW_IN | [9, 16] (k1, ka) | INDEXED OUT through C; off 0, inner 16, strides [128, 1] | AFFINE S; off 0, inner 1, strides [128, 8] | TW; off 0, inner 1, strides [0, 8] |

R and C are §4's tables with n2 = 128, and TW[8·ka + jb] = ω_128^(ka·jb) (COMPLEX, len 128,
shared by every k1 through stride 0). Op 2 writes table position 128·k1 + ka + 16·kb =
128·k1 + k2: the natural Cooley-Tukey output order is exactly C's layout, so the Good-Thomas
scatter rides on the last pass at no cost.

Loop order (§6.3, Batch stride): op 1 is an AFFINE codelet (P = 16) the executor does not stage,
so its stride-1 loop jb is dimension 0, before k1. A P without a codelet makes op 1 GENERIC, which
the executor stages, and the lowering keeps the order (jb, k1) there too. Op 2 scatters through
C, so the executor stages it, and it keeps the order (k1, ka). Op 0 is §5's op 0.

- D1: op 0 §3. Op 1: (1, 8) from jb, (8, 16) from inner, (128, 9) from k1: dense, extent 1152.
  Op 2: (1, 16) from ka, (16, 8) from inner, (128, 9) from k1: dense, extent 1152 = len C (D2).
- A1: op 1 is in place (identical slots; its DST tiling is injective). Op 2: S and OUT differ.
- I1: op 0 writes S[0, n); op 1 reads and rewrites hull S[0, n − 1]; op 2 reads S[0, n − 1] and
  writes OUT[0, n). F1 holds.
- 3 ops, work_elems n, 4 tables, W(P) = 9n + n + n = 11n: op 0 is a generic 9-point DFT, 81
  element-steps for each of its 128 invocations.

If Q has no fixed codelet, the twiddles cannot be fused, because format §3 allows no TW flag with
GENERIC. An in-place CMUL on S then comes first (counts [Q, P, n1], loops (jb, ka, k1), slot AFFINE
S with off 0 and strides [1, Q, n2], AUX TW with strides [1, Q, 0]; D1 pairs (1, Q), (Q, P),
(n2, n1)), followed by the generic Q-point op: 4 ops and W(P) = (c(n1) + c(P) + 1 + Q)·n, with c
as in §5 (tested with 5 × 72, 12n, and 7 × 100, 28n). A CMUL is never staged, so its stride-1 loop
jb is dimension 0, like op 1's.

What the format allows in general:

1. **The gather fuses into whichever op reads IN first.** An INDEXED SRC needs neither PERM nor
   coverage, so its table is just R re-indexed in that op's address order. With the large factor
   first (128 × 9; described here, not implemented), the first Cooley-Tukey pass reads IN through
   such a table, and the 9-point stage scatters through C last.
2. **The scatter fuses into the last op only if that one op writes all n outputs.** D2 makes an
   INDEXED DST cover its whole PERM table, and the image is then all of [0, len) of OUT, so a
   scatter cannot be split between ops. Cooley-Tukey and Stockham passes and Good-Thomas stages
   qualify. A sub-plan whose last stage is several ops (Rader, say, with X_0 written separately)
   instead finishes in a SCRATCH in natural order and adds one COPY whose DST is INDEXED OUT
   through C: one more op and n more element-steps.
3. **Loop dimensions.** The Good-Thomas batch loop plus the two loops of a Cooley-Tukey or
   Stockham pass is 3 of the 4 dimensions. Deeper nesting (Good-Thomas inside Good-Thomas inside
   Cooley-Tukey) must merge loops whose strides chain (stride_b = stride_a × count_a) to fit.
4. **Scratch.** n elements for S. Making the middle pass in place keeps it at n.

## 8. Counts for some n

| n = n1 × n2 | codelets (op 0, op 1; g = generic) | scratch: work_elems, tables, blob bytes | direct: tables, bytes | rotated: codelets, tables, bytes | W(P): scratch and direct; rotated |
|---|---|---|---|---|---|
| 15 = 3 × 5 | 3, 5 | 15, 2, 544 | 2, 528 | 3g, 5g; 3, 616 | 2n; 8n |
| 36 = 4 × 9 | 4, 9g | 36, 3, 872 | 3, 856 | 4, 9g; 2, 688 | 10n; 10n |
| 112 = 7 × 16 | 7, 16 | 112, 2, 1312 | 2, 1296 | 7g, 16g; 3, 1240 | 2n; 23n |
| 144 = 9 × 16 | 9g, 16 | 144, 3, 1736 | 3, 1720 | 9g, 16g; 3, 1400 | 10n; 25n |
| 320 = 5 × 64 | 5, 64g | 320, 3, 4024 | 3, 4008 | 5g, 64g; 3, 2808 | 65n; 69n |
| 1023 = 31 × 33 | 31g, 33g | 1023, 4, 9680 | 4, 9664 | 31g, 33g; 3, 5544 | 64n; 64n |

Every flat lowering has 2 ops and W(P) = n·(c(n1) + c(n2)) (§5); `direct` and `rotated` have
work_elems 0. Swapping the factors (n1 ↔ n2) changes only which op is which. With a Cooley-Tukey
sub-plan: 9 × 128 = 1152 has 3 ops (9g, 16, 8 TW_IN), W(P) = 11n, 12000 bytes; 3 × 256 = 768 has
3 ops, W(P) = 3n; 5 × 72 = 360 and 7 × 100 = 700 have 4 ops (with a CMUL), W(P) = 12n and 28n.

## 9. Format observations

Each item says what the lowering needed and, where the text should change, the exact text.

- **G1. An in-place slot match must include `index`.** Format §4 lists the fields of "exactly the
  same slot" as (kind, target, off, inner, strides), without `index`. Read literally, an op that
  reads OUT through PERM C and writes it through a different PERM C2 with otherwise equal fields
  is "in place", although each invocation writes elements that other invocations read. It stays
  memory-safe, but its result depends on invocation order: at n = 15, running the invocations in
  reverse changed the output by up to 204. **Adopted:** all 32 slot bytes must match (kind,
  target, index, off, inner and strides), as `fmt_model.py` does (its ambiguity 8). `direct`
  op 1 and the `rotated` ops verify under either reading, because their two slots use the same
  index. Only the A1 negative tests (§10) depend on the index-inclusive match: op 1 reading
  through C and writing through another PERM, and `direct` built by hand under IN_PLACE, whose
  op 0 reads buffer 1 through R and writes it through C.
- **G2. An in-place first op on IN_PLACE memory. Resolved by the buffer-1-only rule.** The draft
  §4 named the shared memory "as buffer 0 for reads before it is first written and as buffer 1
  after". An in-place op that is the first to write it would then read buffer 0 and write
  buffer 1. Those slots differ, so A1 would reject it, and `rotated` could not run under
  IN_PLACE. The format now names the shared memory only as buffer 1: under IN_PLACE, D3 rejects
  any slot on buffer 0, and buffer 1 starts full for reads. `rotated` op 0 names buffer 1 in both
  slots, and `scratch` op 0 and §7's op 0 read the input as buffer 1.
- **G3. The generic DFT's roots are data.** §3 says GENERIC has "AUX the r roots of unity of the
  plan's direction", while its table row defines the result through ω_r^m = a_m. `rotated`
  supplies a_m = ω_r^(u·m). An executor that assumed, say, a_(r/4) = −i would compute a wrong
  (though safe) result. **Adopted:** the generic DFT uses its r AUX values exactly as given,
  and `rotated` relies on it. Text proposed for bit 2: "GENERIC: the generic direct DFT,
  y_k = Σ_j x_j·a_((jk) mod r), with the r AUX values used exactly as given. A planner normally
  supplies a_m = ω_r^m; a rotated DFT, a_m = ω_r^(u·m) with gcd(u, r) = 1, is also valid (an
  in-place Good-Thomas uses it), so an executor must not assume that any a_m has a particular
  value."
- **G4. In-place semantics for INDEXED slots.** §4 defines an in-place op as running "the
  single-pointer variant of the codelet", which has no meaning for an INDEXED slot. Proposed
  addition to §4, after the list: "Within one invocation an op reads every SRC and AUX element
  before it writes any DST element. The invocations of an in-place op touch disjoint elements
  (D1, D2), so their order does not matter. For INDEXED slots the executor gathers the
  invocation's elements through the table, runs the codelet on them and scatters the results
  through the same table." For the core: every op with an INDEXED slot, in place or not, needs
  per-invocation storage to gather into or scatter from. At r = 64 one split buffer is
  64 × 16 = 1024 bytes, the whole `-Wframe-larger-than=1024` budget, so it belongs in the arena
  (or the generator emits indexed codelet variants), not on the stack.
- **G5. A scatter is one op (no change proposed).** D2's image is always all of [0, len) of the
  target. That is what keeps I1 and F1 interval bookkeeping, so it should stay. Its cost is the
  extra COPY of §7 rule 2 when a sub-plan's last stage has more than one op.
- **G6. No twiddles on a generic DFT (no change proposed).** A Cooley-Tukey sub-plan with a
  generic second radix needs a separate CMUL pass (§7): one more op and n more element-steps.
- **Not a gap, but noted.** Both Good-Thomas maps are affine mod n (strides n2, n1 and e1, e2), so
  a slot kind whose address is reduced mod the target length would replace R and C (8n bytes of
  blob, T3 and T4 work, and an indirection per element). Its D1 would need a bijectivity check
  of a map into Z_n, which is more than v1 needs; it is out of scope.

## 10. Test

`python3 -I tools/lowerings/lower_goodthomas.py` (about 15 s, under 20 MB) checks:

- **every** ordered coprime split with 2 ≤ n1, n2 ≤ 64 and n ≤ 1024 (1364 splits of 506 n), in
  both directions and in all five accepted combinations (`scratch`, `scratch` + IN_PLACE,
  `direct`, `rotated`, `rotated` + IN_PLACE): verify is OK, `encode(decode(blob))` is the blob,
  the plan has 2 ops, the work_elems above and the W(P) of §5, and every op is staged or has
  stride 1 along dimension 0 on SRC or DST (§6.3, Batch stride; `unit_stream`);
- rel_err < 1e-12 against `dft_naive` for every split of 110 sampled n (all eligible n ≤ 128,
  15, 36, 112, 144, 320, the largest n 1023 and 24 more spread over (128, 1024]), in every
  combination and both directions;
- the composition of §7 for 9 × 128, 5 × 72, 3 × 256 and 7 × 100, with and without IN_PLACE,
  both directions, with the W(P) of §7 and the same stride rule;
- 11 planner-bug mutants, each rejected by its expected rule (D1, D2, D3, O3, O4, I1, F1, A1),
  among them `direct` built by hand under IN_PLACE (A1) and the same plan reading buffer 0 (D3);
- 3 null controls (C with two entries swapped, R replaced by the identity, `rotated` with
  unrotated roots), which verify OK and must fail the numerical check, so it has teeth.

`--show n1 n2` prints the five plans for one split.
