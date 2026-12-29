# Stockham autosort Cooley-Tukey: the lowering on paper

Status: **on paper and in the model, and in C++ (M1).** It was written against plan format v1 while
that was a draft; the format is frozen since M2 (`docs/format.md`), and §9 says where the two met.
The model is `tools/lowerings/lower_stockham.py`. It builds every plan below through
`tools/fmt_model.py`, verifies it, runs it, and checks the cost formulas in §7 against each plan.
The C++ is `planner/stockham.cpp` (API in `include/fcp/planner.hpp`), and `tests/planner_test.cpp`
holds it to the model.

## 1. What is lowered

- **Input.** A transform length n = r₁·r₂·…·r_k with every r_p ∈ {2, 3, 4, 5, 7, 8, 16}, so n
  is 7-smooth. The planner chooses the order of the radices.
- **Output.** k DFT ops, one per pass, that read IN in natural order and leave X in natural
  order in OUT. There is no transpose or bit-reversal op. Each pass writes its output already
  sorted for the next pass (the "autosort").
- **Notation.** ω_N = exp(s·2πi/N), where s = −1 forward and +1 with INVERSE, as in format §3.
  The transforms are unnormalised. L_p = r₁⋯r_p is the product of the first p radices
  (L₀ = 1, L_k = n). Pass p has
  - l = L_{p−1} (the length already transformed),
  - r = r_p,
  - m = n / L_p (the length still to come),
  - so n = l·r·m. Pass 1 has l = 1 and pass k has m = 1.

**The format in four lines** (format §2.4 and §3):

- A DFT op of radix r runs one invocation per point of the loop nest. The loops' counts are
  `counts[0..ndims)`, at most 4.
- Invocation i = (i₀, i₁, …) reads r SRC elements at addresses `off + Σ_d i_d·strides[d] + j·inner`
  for j < r, and writes r DST elements, addressed by the same formula with DST's own fields.
- With TW_IN, input j is multiplied by AUX element j before the butterfly. With TW_OUT, output k
  is multiplied by AUX element k after it. AUX is addressed the same way, inside a COMPLEX
  table.
- The verifier (format §6) proves the addressing is safe. It never checks the numbers.

## 2. The math

### DIT form (TW_IN)

**Invariant.** Before pass p, the array A holds the l-point DFTs of the n/l decimated
subsequences of x:

  A[b + l·c] = Σ_{t<l} x[c + (n/l)·t]·ω_l^{t·b},  for b < l and c < n/l.

At the start l = 1, so A = x. At the end l = n, so A = X.

**One pass.** Write c = a + m·j (a < m, j < r) and the new index b′ = b + l·k (b < l, k < r).
The new array A′ must hold the (l·r)-point DFTs of the m subsequences x[a + m·t′], for t′ < l·r.
Split t′ = j + r·t. Because n/l = r·m, x[a + m·j + m·r·t] = x[(a + m·j) + (n/l)·t], so

  A′[b + l·k + l·r·a] = Σ_{j<r} ω_{lr}^{j·(b+lk)} · Σ_{t<l} x[(a+mj) + (n/l)t]·ω_l^{t·b}
                      = Σ_{j<r} ( A[b + l·a + l·m·j] · ω_{lr}^{j·b} ) · ω_r^{j·k}.

This uses ω_{lr}^{j·l·k} = ω_r^{j·k} and ω_l^{t·(b+lk)} = ω_l^{t·b}. So for each (b, a), the
pass is one r-point DFT:

- its inputs x_j = A[b + l·a + l·m·j] are twiddled by ω_{lr}^{j·b} (TW_IN);
- its outputs y_k go to A′[b + l·k + l·r·a].

With l = 1, every twiddle is 1, so pass 1 has none.

### DIF form (TW_OUT)

**Invariant.** For each b < l, B[b + l·c] = z_b[c] (c < M = n/l) is a sequence with
X[b + l·K] = Σ_{c<M} z_b[c]·ω_M^{c·K}. At the start B = x (l = 1, z₀ = x). At the end M = 1, so
B[b] = z_b[0] = X[b].

**One pass.** Split c = a + m·j and K = k + r·K′. Then
ω_M^{c·K} = ω_{rm}^{a·k} · ω_m^{a·K′} · ω_r^{j·k}, which gives the new sequences

  z′_{b+lk}[a] = ω_{rm}^{a·k} · Σ_{j<r} z_b[a + m·j]·ω_r^{j·k}.

These are stored at B′[(b + l·k) + l·r·a]. The SRC and DST addresses are the same as in DIT. The
twiddle ω_{rm}^{a·k} multiplies output k after the butterfly (TW_OUT). With m = 1 every twiddle
is 1, so pass k has none.

## 3. One pass as an op

Pass p is one DFT op of radix r. It runs over the loops (b, a), with counts (l, m). The source
and destination buffers src_p and dst_p are fixed by §5.

| Slot | kind | target | off | inner | stride along b | stride along a | elements of invocation (b, a) |
|---|---|---|---|---|---|---|---|
| SRC | AFFINE | src_p | 0 | l·m | 1 | l | x_j = A[b + l·a + l·m·j] |
| DST | AFFINE | dst_p | 0 | l | 1 | l·r | y_k → A′[b + l·k + l·r·a] |
| AUX, DIT (p ≥ 2) | AFFINE | T | base_p | l | 1 | 0 | a_j = ω_{lr}^{j·b} |
| AUX, DIF (p ≤ k−1) | AFFINE | T | base_p | m | 0 | 1 | a_k = ω_{rm}^{a·k} |
| AUX, GENERIC pass | AFFINE | R | 0 | 1 | 0 | 0 | a_q = ω_g^q (the roots) |

**op_flags.**

- DIT: pass 1 has 0, and passes 2…k have TW_IN.
- DIF: passes 1…k−1 have TW_OUT, and pass k has 0.
- The twiddle-free pass (1 for DIT, k for DIF) takes no AUX: its AUX slot is NONE.

**Canonical form** (format §2). A loop with count 1 is dropped, and the remaining loops are
renumbered from dimension 0:

- Pass 1 (l = 1) keeps the single loop a, with SRC (inner m, stride 1) and DST (inner 1,
  stride r).
- Pass k (m = 1) keeps the single loop b, with SRC (inner l, stride 1) and DST (inner l,
  stride 1). Apart from the target, these two slots are identical (§5).
- With k = 1 no loop is left: SRC and DST both have inner 1. The op is a single r-point DFT.
- A middle pass keeps both loops, so ndims = 2.
- inner is never zeroed, because r ≥ 2.

**SIMD note** (for the cost model, not the verifier). The loop b has stride 1 in SRC, DST and
DIT AUX. Pass 1 has no b, so its only batch loop a has SRC stride 1 but DST stride r. This is
Stockham's transposing first pass.

**GENERIC.** A radix g ∉ {2, 3, 4, 5, 7, 8, 16} (with 2 ≤ g ≤ 64) is allowed only on the
twiddle-free pass. Format §3 does not allow GENERIC together with TW_IN or TW_OUT (§9, gap 1).
That pass then uses the generic DFT with the roots table R.

### Example ops

**n = 12, radices [4, 3], DIT, not IN_PLACE.** T has 12 entries, T[4·j + b] = ω₁₂^{j·b}.

| op | DFT | counts | DST | SRC | AUX |
|---|---|---|---|---|---|
| 0 | r 4, flags 0 | (3) | S, inner 1, strides (4) | IN, inner 3, strides (1) | NONE |
| 1 | r 3, TW_IN | (4) | OUT, inner 4, strides (1) | S, inner 4, strides (1) | T, off 0, inner 4, strides (1) |

**n = 8, radices [2, 2, 2], DIT, IN_PLACE.** k is odd, so the last pass runs in place. Every
slot on the shared memory names buffer 1 (§5). T is [ω₄^{j·b}]_{j<2, b<2} followed by
[ω₈^{j·b}]_{j<2, b<4}: 12 entries.

| op | DFT | counts | DST | SRC | AUX |
|---|---|---|---|---|---|
| 0 | r 2, flags 0 | (4) | S, inner 1, strides (2) | buffer 1, inner 4, strides (1) | NONE |
| 1 | r 2, TW_IN | (2, 2) | buffer 1, inner 2, strides (1, 4) | S, inner 4, strides (1, 2) | T, off 0, inner 2, strides (1, 0) |
| 2 | r 2, TW_IN | (4) | buffer 1, inner 4, strides (1) | buffer 1, inner 4, strides (1) | T, off 4, inner 4, strides (1) |

## 4. Tables

There is one COMPLEX twiddle table T, holding one segment per twiddled pass. The planner
computes the values, and the verifier never reads them. Having one table instead of k − 1 keeps
the plan at ≤ 2 tables, so it fits within the 64-table limit when it is composed into other
lowerings.

- **DIT:** pass p ≥ 2 has a segment of L_p = l·r entries at base_p = Σ_{q=2}^{p−1} L_q, with
  T[base_p + j·l + b] = ω_{lr}^{j·b} for j < r and b < l.
- **DIF:** pass p ≤ k−1 has a segment of n/L_{p−1} = r·m entries at
  base_p = Σ_{q=1}^{p−1} n/L_{q−1}, with T[base_p + k·m + a] = ω_{rm}^{a·k} for k < r and a < m.
- **The roots table R** exists only with a GENERIC pass: R[q] = ω_g^q for q < g.
- When k = 1, T does not exist.
- There are no INDEX_U32 tables, so T3, T4, O4 and D2 have nothing to check.

## 5. The schedule: which buffer each pass reads and writes

**Buffers.**

- IN is buffer 0 and OUT is buffer 1.
- S is buffer 2: one SCRATCH of n elements at work_off 0. It exists when k ≥ 2, or when the
  COPY variant is used.
- Pass p reads the buffer that pass p − 1 wrote. Pass 1 reads IN, or buffer 1 under IN_PLACE.

**Not IN_PLACE.** Pass p writes OUT when k − p is even, and S otherwise. Parity picks the first
destination: pass 1 writes OUT when k is odd and S when k is even. The last pass always lands
in OUT. No COPY is ever needed, because pass 1 reads IN, which is neither of the two ping-pong
buffers. For example, k = 3 runs IN→OUT, OUT→S, S→OUT.

**IN_PLACE.** IN and OUT are one memory, and the plan names it only as buffer 1 (format §4: D3
rejects any slot on buffer 0). Buffer 1 starts full for reads, so pass 1 reads it. A Stockham
pass reads and writes with different addressing (SRC strides (1, l) against DST strides
(1, l·r)), so pass 1 cannot write the memory it reads: A1 rejects it. Pass 1 therefore writes S,
and pass p writes OUT when p is even. An even k ends in OUT. For an odd k:

- **(a) In-place last pass (the default).** With m = 1, the last pass's SRC and DST are both
  `AFFINE(buffer 1, off 0, inner l, strides (1))`, so the slot is the same and the op runs in
  place (format §4). The schedule is OUT→S, S→OUT, …, OUT→S, S→OUT, OUT→OUT. The plan needs no
  extra op and no extra memory. For k = 1 the whole plan is one in-place DFT on buffer 1.
- **(b) COPY.** The last pass writes S, and op k + 1 is `COPY OUT[q] ← S[q]`, with counts (n)
  and strides 1. This costs one more op and n more element-steps.
- **(c) A second scratch S₂** (not implemented): OUT→S, S→S₂, S₂→OUT, then ping-pong between OUT
  and S. It has the same W as (a) and needs 2n of scratch, so (a) dominates it.

**n = 1.** No radix applies, and the DFT of length 1 is the identity. The plan is one COPY
OUT ← IN with no loops. With IN_PLACE it is the in-place COPY buffer 1 ← buffer 1.

## 6. Rule-by-rule argument for every op

There are five kinds of op:

- **P1:** pass 1.
- **Pm:** a middle pass.
- **Pk:** the last pass, out of place.
- **Pk°:** the last pass, in place.
- **C:** the COPY of variant (b), or the n = 1 COPY.

**O1, O2 (schema and canonical form)**

- Every DFT has a fixed radix with flags 0, TW_IN or TW_OUT, or is GENERIC with flags GENERIC
  alone.
- Every loop that is kept has count ≥ 2, and dropped loops have count 1 and stride 0.
- SRC and DST are AFFINE buffer slots. AUX is NONE on the twiddle-free pass, and otherwise an
  AFFINE slot into a COMPLEX table. The GENERIC AUX has strides 0.
- C has a NONE AUX and inner 0 in both slots, which are one element each.

**O3 (max corner below the target's length).** Every off is 0 except the AUX's base_p.

- SRC: (l−1)·1 + (m−1)·l + (r−1)·l·m = n − 1 < n.
- DST: (l−1) + (m−1)·l·r + (r−1)·l = n − 1 < n.
- DIT AUX: base_p + (l−1) + (r−1)·l = base_p + l·r − 1. This is the last entry of segment p, so
  it is below len T.
- DIF AUX: base_p + (m−1) + (r−1)·m = base_p + r·m − 1, also below len T.
- GENERIC AUX: g − 1 < g.
- C: n − 1 (or 0 for n = 1).

**D1 (DST is a dense tiling).** Sort the DST (stride, count) pairs over the loops with count > 1,
plus (inner, r):

| Op | pairs, sorted | why they tile |
|---|---|---|
| Pm (l, m ≥ 2) | (1, l), (l, r), (l·r, m) | 1·l = l, l·r = l·r; the strides are distinct because l, r ≥ 2 |
| P1 (l = 1) | (1, r), and (r, m) when m ≥ 2 | inner = l = 1, then 1·r = r |
| Pk, Pk° (m = 1) | (1, l), (l, r) | the a loop is dropped |
| k = 1 | (1, r) | |
| C | (1, n) | for n = 1 the list is empty (§9, gap 3) |

In every case the extent is l·r·m = n and off = 0. So the image is exactly [0, n), and each
address is written once.

**D2, O4.** No slot is INDEXED.

**D3.** Every DST is OUT or S, never IN. With IN_PLACE no slot names buffer 0 at all: the shared
memory is read and written as buffer 1.

**A1 (SRC against DST)**

- P1, Pm and Pk always have src_p ≠ dst_p by the schedule.
- In a plan without IN_PLACE, IN and OUT are different memory.
- With IN_PLACE, no slot names buffer 0 (D3), so different buffer ids are different memory. P1
  reads buffer 1 and writes S.
- So every out-of-place op has disjoint memory, not just disjoint hulls.
- Pk° has SRC equal to DST in all 32 bytes, which makes it an in-place op. Each invocation b
  reads and writes the same r addresses b + l·j, and D1 makes those sets disjoint across
  invocations. So the single-pointer codelet is correct, and invocation order does not matter.
- An in-place C (n = 1, IN_PLACE) is also the same slot.

**A2.** No op has a buffer AUX (only ADDB does), so A2 does not apply. A table AUX cannot alias
a buffer.

**I1 (everything read is written first)**

- P1 reads [0, n) of IN, which starts full. With IN_PLACE it reads buffer 1, which I1 starts
  full for reads.
- Pm, Pk and Pk° read [0, n) of the buffer that the previous pass wrote completely (D1: one
  interval [0, n)).
- With k = 1 and IN_PLACE, Pk° is the first op and reads buffer 1. This is allowed because I1
  starts buffer 1 full under IN_PLACE (§9, gap 2).
- C reads [0, n) of S, written by pass k. For n = 1 it reads IN, or buffer 1 under IN_PLACE.

**F1.** The last op, Pk, Pk° or C, writes [0, n) of OUT.

**W1.**

- W(P) = Σ_ops (Π counts)·s (format §5): a pass of radix r has n/r invocations, and s = r for a
  codelet, so every fixed-radix pass costs n. The GENERIC pass of radix g has s = g², so it costs
  g·n. W(P) = k·n, or (k − 1 + g)·n with a GENERIC pass, plus n with the COPY.
- Since every radix is ≥ 2, k ≤ log₂ n ≤ 28. Without a GENERIC pass, W(P) ≤ 29·2^28 < 2^33,
  below the 2^34 cap for every legal n.
- With one, k − 1 ≤ log₂(n/g) ≤ 27 and g ≤ 64, so W(P) ≤ 92·n, which passes 2^34 only for
  n > 2^34/92 (about 1.87·10^8). W1 still never binds for a plan that gets to it. With k ≥ 2 the
  twiddle table holds at least n COMPLEX entries of 16 bytes (§7: L_k = n for DIT, n/L_0 = n for
  DIF), so a blob within `FCP_MAX_BLOB_BYTES` = 2^31 has n < 2^27 and W(P) < 92·2^27 < 2^34;
  `fcp_load` rejects a larger blob with `FCP_E_BLOB_SIZE` before any rule runs
  (`docs/known-gaps.md`, "Blob cap"). With k = 1, n = g ≤ 64. For example, n = 2^28 with
  g = 64, five radix-16 passes and one radix-4 pass has W(P) = 70·2^28 > 2^34, but its blob is
  over 2^32 bytes.
- Every prereg length has n ≤ 2^20, so W(P) ≤ 92·2^20 < 2^27 with or without a GENERIC pass.

## 7. Resources

| Quantity | Value |
|---|---|
| n_ops | k, or k + 1 with the COPY; 1 for n = 1 |
| work_elems | n when k ≥ 2 or with the COPY, else 0 |
| n_buffers | 3 with S, else 2 |
| n_tables | [k ≥ 2] + [a GENERIC pass] |
| twiddle entries, DIT | Σ_{p=2}^{k} L_p = n·(1 + 1/r_k + 1/(r_k·r_{k−1}) + …) < 2n |
| twiddle entries, DIF | Σ_{p=1}^{k−1} n/L_{p−1} = n·(1 + 1/r₁ + 1/(r₁·r₂) + …) < 2n |
| W(P) | k·n, or (k − 1 + g)·n with a GENERIC pass of radix g (+ n with the COPY) |
| blob bytes | 64 + 16·n_buffers + 24·n_tables + 128·n_ops + 16·entries |

These numbers come from `python3 -I tools/lowerings/lower_stockham.py --stats`. They are for
plans that are not IN_PLACE. IN_PLACE with the in-place last pass has the same ops, work_elems
and W.

| n | ordering | k | ops | work_elems | twiddle entries (DIT / DIF) | W(P) | blob bytes (DIT) |
|---|---|---|---|---|---|---|---|
| 8 | [8] | 1 | 1 | 0 | 0 / 0 | 8 | 224 |
| 8 | [2, 2, 2] | 3 | 3 | 8 | 12 / 12 | 24 | 712 |
| 12 | [4, 3] | 2 | 2 | 12 | 12 / 12 | 24 | 584 |
| 60 | [5, 4, 3] | 3 | 3 | 60 | 80 / 72 | 180 | 1800 |
| 512 | [16, 16, 2] | 3 | 3 | 512 | 768 / 544 | 1536 | 12808 |
| 512 | [2] × 9 | 9 | 9 | 512 | 1020 / 1020 | 4608 | 17608 |
| 3000 | [8, 5, 5, 5, 3] | 5 | 5 | 3000 | 4240 / 3465 | 15000 | 68616 |
| 3000 | [2, 2, 2, 3, 5, 5, 5] | 7 | 7 | 3000 | 3756 / 5775 | 21000 | 61128 |
| 4096 | [16, 16, 16] | 3 | 3 | 4096 | 4352 / 4352 | 12288 | 70152 |

The twiddles cost 16 bytes per entry, so the blob is about 16·n·(1 + 1/r + …) bytes: the same
order as one split buffer of n elements. For n near 2^28 the blob passes 4 GiB, and `fcp_load`
copies it into the arena.

## 8. TW_IN or TW_OUT

Both forms are implemented (`tw="in"` and `tw="out"`), and they share SRC and DST. They differ in
three ways:

- **Where the twiddles go.** DIT twiddles depend on (b, j): AUX has stride 1 along b and 0 along
  a. DIF twiddles depend on (a, k): AUX has stride 0 along b, so it is a broadcast in a codelet
  vectorised over b, and stride 1 along a.
- **Which pass is twiddle-free.** In DIT it is pass 1, the pass that reads the caller's IN. In
  DIF it is pass k, the pass that writes OUT, and the one that runs in place for odd k under
  IN_PLACE. That pass then needs only the plain in-place codelet, with no twiddled in-place
  variant.
- **Table size.** DIT is small when the last radices are large. DIF is small when the first
  radices are large, as with greedy largest-first: 544 against 768 entries for n = 512, and
  3465 against 4240 for n = 3000.

**The default is TW_IN.** It is the textbook Stockham form. Its twiddle stream runs unit-stride
along the same loop b as SRC and DST, so a codelet vectorised over b loads twiddles exactly as it
loads data, which matches plan.md §3's "innermost batch stride 1". Its twiddle-free pass is the
one reading cold caller memory. TW_OUT stays an equal candidate: the choice is the cost model's,
per plan, and the lowering offers both.

## 9. Where this lowering meets the format as drafted

1. **GENERIC cannot be fused with twiddles** (format §3: "neither with GENERIC").
   - A pass with a radix outside the fixed set can only be the twiddle-free pass. Otherwise it
     must be followed by a separate CMUL pass, which reads and writes all n elements a second
     time.
   - This does not block the fixed-radix lowering. It does make 9, 25, 27 and 49 unusable as
     middle radices, and the same holds for any prime radix from 11 to 61 on a twiddled pass.
   - It is also why n ∈ {2, 3, 5, 7, 9, 25, 27, 49, 81, 125, 243, 343} has only one
     fixed-radix ordering. The test's second lowering for those n puts one GENERIC radix ≤ 64
     on the twiddle-free pass.
   - The change proposed was GENERIC with one TW flag, the AUX slot's `index` byte naming a
     COMPLEX table of the r roots. **Rejected for v1:** a lowering applies a generic pass's
     twiddles with a CMUL.
2. **The first op of an IN_PLACE plan, run in place** (k = 1, or n = 1, under IN_PLACE).
   - The draft §4 named the shared memory buffer 0 for reads before it is first written. An
     in-place op needs "exactly the same slot", and D3 forbids DST = buffer 0, so a plan whose
     first op works in place on the shared memory could not be written.
   - **Resolved:** IN_PLACE plans name the shared memory only as buffer 1. D3 rejects any slot on
     buffer 0, and buffer 1 starts full for reads. Pk° and the n = 1 COPY name buffer 1 in both
     slots, and P1 reads buffer 1.
3. **The empty D1 list** (n = 1). The single COPY has no loop and one element. D1's "the
   smallest stride is 1" has nothing to test. **Adopted:** an empty D1 list is dense.
4. **Loop order is not stated.** §2.4 does not say which dimension is innermost. The result does
   not depend on it (A1 and D1 make invocations independent), but the SIMD claim in plan.md §3
   does. **Resolved** as a non-normative executor note: dimension 0 is innermost.
5. **A table-length cap would split T.** A cap "len ≤ 2^28" on T1 would split the one twiddle
   table once n·(1 + 1/r_k + …) > 2^28: for n above about 2^27 when the last radix is 2. **No
   table-length cap is adopted.** O1 caps every count, slot stride and inner at 2^28 instead,
   which makes the §5 address bound hold, so T stays one table for every legal n.

## 10. Test

`python3 -I tools/lowerings/lower_stockham.py` runs all of the following and exits 1 on any
failure. Each plan is built, verified (`verify == OK`), round-tripped
(`encode(decode(blob)) == blob`), and checked against the cost formulas of §7. The plan the
verifier parsed is then run, and the result must match `dft_naive` with relative error
< 10⁻¹².

- **small:** every 7-smooth n in [2, 512] (105 values). Each n runs with every distinct
  ordering among greedy largest-first, the same radices smallest-first, and prime factors
  ascending (2 or 3 orderings for 93 of the n). Each ordering runs forward and inverse, without
  and with IN_PLACE, and in both DIT and DIF.
- **single:** the 12 n with only one ordering, with the GENERIC variant of gap 1.
- **copy:** IN_PLACE with odd k, using variant (b).
- **large:** n ∈ {1024, 2048, 3000, 4096}, greedy largest-first.
- **n = 1:** the single COPY plan.
- **controls:** 9 injected planner bugs.
  - Seven must be rejected, each by the rule named: pass 1 writing OUT under IN_PLACE (A1), pass 1
    reading the input as buffer 0 under IN_PLACE (D3), an in-place middle pass (A1), a wrong DST
    stride (D1), a dropped first pass (I1), never writing OUT (F1), and a twiddle offset one too
    far (O3).
  - Two must verify and give a wrong answer: wrong ping-pong parity, and twiddles for the other
    direction. These show the error check can fail, and illustrate format §7: a plan that
    verifies can still compute the wrong transform.
