# Bluestein (chirp-z): the lowering on paper

Status: **on paper and in the model (M1), and ported to C++ (M2).** It was written against plan
format v1 as drafted, which M2 froze (`docs/format.md`). The model is
`tools/lowerings/lower_bluestein.py`. It builds every plan below through `tools/fmt_model.py`,
verifies it, decodes it, runs the decoded plan and compares the result with a naive DFT. It also
checks the closed forms of §6 against every plan it builds. The port is `planner/bluestein.cpp` (API
in `fcp/planner/bluestein.hpp`). `tests/bluestein_test.cpp` holds its bytes to the model's, up to
the rounding of the COMPLEX table values, and its results to the error bound 8uL of `docs/plan.md`
§3.

## 1. What is lowered

- **Input.** Any length n ≥ 1 whose plan fits the format (every n ≤ 2^24, and none above
  23 059 204: §8, G4) and a convolution length M ≥ 2n − 1. The planner is to choose M by cost
  among the 7-smooth lengths from 2n − 1 to the next power of two, and the C++ lowering takes any
  of these, by default the smallest. The model's test uses two choices: the smallest 7-smooth
  M ≥ 2n − 1, and the next power of two ≥ 2n − 1.
- **Output.** 2k + 4 ops. One CMUL (op 0) and one ZERO (op 1) prepare the chirped, zero-padded
  input. Two length-M DFTs of k ops each sit around a CMUL by the kernel spectrum. A last CMUL
  writes X to OUT in natural order. A length-M DFT is one generic DFT op when M ≤ 64 (k = 1), and
  otherwise k fixed-radix Stockham passes, one per factor of M = r₀·r₁·…·r_{k−1} with every
  r_p ∈ {2, 3, 4, 5, 7, 8, 16}. Both the model and the C++ can be asked for the passes at M ≤ 64
  too.
- **Notation.** s = −1 forward and +1 with INVERSE, the header's direction, and
  ω_N = exp(s·2πi/N), as in format §3. F is the length-M DFT of direction s,
  (F z)_k = Σ_m z_m·ω_M^{mk}. The transforms are unnormalised. "mod" is the non-negative
  remainder.

**The format in five lines** (format §2.4 and §3):

- An op runs one invocation per point i of its loop nest, `counts[0..ndims)`, at most 4 loops.
- In invocation i, a slot touches the elements at the addresses q = off + Σ_d i_d·strides[d] +
  j·inner, for j below the op's element count (r for a radix-r DFT, 1 for CMUL and ZERO).
- An AFFINE slot touches element q of its target. An INDEXED slot touches element `table[q]` of
  its target buffer, through an INDEX_U32 table: a gather when it is SRC.
- CMUL computes y₀ = x₀·a₀, ZERO computes y₀ = 0, and DFT computes y_k = Σ_j x′_j·ω_r^{jk}. With
  TW_IN, x′_j = x_j·a_j; otherwise x′_j = x_j. A generic DFT takes ω_r^m from its AUX roots table.
- Every DFT op runs in the header's direction s. No op field selects a direction.

## 2. The math

**Chirp identity.** Since jk = (j² + k² − (k − j)²)/2,

  ω_n^{jk} = c_j · c_k · b_{k−j},  with c_j = exp(s·πi·j²/n) and b_m = conj(c_m) = exp(−s·πi·m²/n).

So, with a_j = x_j·c_j,

  X_k = c_k · y_k,  y_k = Σ_{j<n} a_j · b_{k−j}  (k < n).

c is the conjugate chirp and b the chirp. b is even (b_{−m} = b_m), and c_j depends only on
j² mod 2n, because exp(s·πi·e/n) has period 2n in e. The planner reduces j² mod 2n in exact
integer arithmetic before the exponential, so large j lose no angle bits.

**Linear convolution as a cyclic one.** y is a linear convolution with lags k − j in
(−n, n). Pad a with zeros to u (u_j = a_j for j < n, u_j = 0 for n ≤ j < M) and lay the chirp out
cyclically:

  h_m = b_m for 0 ≤ m < n,  h_{M−m} = b_m for 1 ≤ m < n,  h_m = 0 otherwise.

Because M ≥ 2n − 1, the tail starts at M − (n − 1) ≥ n, so the two runs do not overlap. For
k, j < n, (k − j) mod M lands in the head when k ≥ j and in the tail when k < j, and h holds
b_{k−j} in both cases. So (u ⊛ h)_k = y_k for k < n, where ⊛ is the cyclic convolution of
length M.

**Both transforms in the header's direction.** The convolution theorem F(u ⊛ h) = F(u)·F(h)
holds for either sign. Applying F twice reverses the index:

  F(F(z))_k = Σ_m ω_M^{mk} Σ_j z_j ω_M^{jm} = Σ_j z_j Σ_m ω_M^{m(j+k)} = M · z_{(−k) mod M}.

So with the kernel spectrum Ĥ = F(h)/M,

  Z = F( F(u) · Ĥ ) satisfies Z_m = (u ⊛ h)_{(−m) mod M},

so y_k = Z_{rev_k} with rev_k = (M − k) mod M, and X_k = c_k · Z_{rev_k}. Both length-M transforms run in the header's direction, so the plan
never needs an op of the other direction (§7). They also share their twiddle or root tables. The
1/M of the inverse transform is folded into Ĥ, so the first and last CMUL share one chirp table.

**Stockham pass (decimation in time).** For M = r₀·…·r_{k−1}, pass p has radix r = r_p,
l = r₀·…·r_{p−1} (the length already transformed; l = 1 for p = 0) and m = M/(l·r) (the length
still to come; m = 1 for the last pass). Before pass p the array V holds the l-point DFTs of the
M/l decimated subsequences of the transform's input z:

  V[b + l·c] = Σ_{t<l} z[c + (M/l)·t] · ω_l^{tb},  b < l, c < M/l.

At p = 0 (l = 1) this is V = z, and after the last pass (l = M) it is V = F z in natural order.
Write c = a + m·j (a < m, j < r) and t′ = j + r·t. Then M/l = r·m, ω_{lr}^{j·l·k} = ω_r^{jk} and
ω_l^{t(b+lk)} = ω_l^{tb}, so one pass is, for every b < l and a < m, one radix-r DFT:

  V′[b + l·k + l·r·a] = Σ_{j<r} ( V[b + l·a + l·m·j] · ω_{lr}^{j·b} ) · ω_r^{jk},  k < r.

The inputs are twiddled by ω_{lr}^{jb} (TW_IN). At p = 0 every twiddle is 1, so pass 0 has no
TW flag and no AUX.

## 3. Buffers and tables

| Id | Kind | len | work_off | Holds |
|---|---|---|---|---|
| 0 | IN | n | 0 | x |
| 1 | OUT | n | 0 | X |
| 2 | SCRATCH A | M | 0 | u, then the ping-pong buffer |
| 3 | SCRATCH B | M | M | the other ping-pong buffer |

work_elems = 2M. (For n = 1, M = 1, there is no DFT op and no buffer B, so work_elems = 1.)

| Table | Kind | len | bound | Entry |
|---|---|---|---|---|
| t0 | COMPLEX | n | 0 | c_j = exp(s·πi·(j² mod 2n)/n) |
| t1 | COMPLEX | M | 0 | Ĥ_m = (F h)_m / M |
| t2 | INDEX_U32, not PERM | n | M | rev_k = (M − k) mod M |
| t3 | COMPLEX (generic, M ≤ 64) | M | 0 | the roots ω_M^e, e < M, of the plan's direction |
| t(2+p), p = 1..k−1 | COMPLEX (Stockham pass p) | l·r | 0 | entry b·r + j = ω_{lr}^{j·b}, b < l, j < r |

t2's bound is M (for n ≥ 2 that is also its largest entry + 1). I1 then asks for all of the
source buffer to be written, which it is (§5, last op). The planner computes Ĥ with its own FFT,
which builds every root from one exactly reduced table ω_M^e. The verifier checks no table value
(format §7).

Table count: 4 (generic) or k + 2 (Stockham; pass 0 has no table). Table data:
16n (t0) + 16M (t1) + 4n padded to a multiple of 8 (t2) + either 16M (t3, generic) or
Σ_{p=1}^{k−1} 16·r₀·…·r_p (twiddles).

## 4. The op list

The transforms ping-pong between A and B. Name the buffers V_i = A for even i and B for odd i.
The first transform reads V₀ … V_{k−1} and writes V₁ … V_k. The kernel CMUL works in place on
V_k. The second transform reads V_k … V_{2k−1} and writes V_{k+1} … V_{2k} = A. For the generic
transform (k = 1) this is A → B, CMUL on B, then B → A.

Every slot below has off 0 unless stated. The strides are listed in the order of the counts.
`inner = 0` in every one-element slot (CMUL, ZERO), as canonical form asks. A loop of count 1 is
dropped together with its strides (canonical form); it has one iteration, so nothing changes.
Tables are written t0, t1, … to keep them apart from the verifier rules T1 to T4.

| Op | Opcode | counts | DST | SRC | AUX |
|---|---|---|---|---|---|
| 0 | CMUL | (n) | AFF A, strides (1) | AFF IN (buffer 1 with IN_PLACE), strides (1) | AFF t0, strides (1) |
| 1 | ZERO | (M − n) | AFF A, off n, strides (1) | NONE | NONE |
| 2 … k+1 | DFT (pass p = 0 … k−1, or generic) | see below | V_{p+1} | V_p | see below |
| k+2 | CMUL | (M) | AFF V_k, strides (1) | the same slot as DST | AFF t1, strides (1) |
| k+3 … 2k+2 | DFT (pass p = 0 … k−1, or generic) | see below | V_{k+p+1} | V_{k+p} | see below |
| 2k+3 | CMUL | (n) | AFF OUT, strides (1) | INDEXED A via t2, strides (1) | AFF t0, strides (1) |

**Stockham pass p**, radix r, l and m as in §2, from buffer V (= V_p or V_{k+p}) into the other
buffer V′. op_flags is 0 for p = 0 and TW_IN otherwise.

| Slot | Kind, target | inner | strides for counts (l, m) | Address of element j of invocation (b, a) |
|---|---|---|---|---|
| DST | AFF V′ | l | (1, l·r) | b + l·j + l·r·a |
| SRC | AFF V | l·m | (1, l) | b + l·a + l·m·j |
| AUX (p ≥ 1) | AFF t(2+p) | 1 | (r, 0) | b·r + j |

The count l is dropped for p = 0 and the count m for the last pass.

**Generic DFT** (M ≤ 64): op_flags GENERIC, radix M, no loops. DST is AFF V′ with inner 1, SRC
is AFF V with inner 1, and AUX is AFF t3 with inner 1 (strides 0, as format §3 asks).

**Effect, op by op.** Op 0 writes A[j] = x_j·c_j = a_j (j < n) and op 1 writes A[j] = 0
(n ≤ j < M), so A = u. Ops 2 … k+1 leave F(u) in V_k. Op k+2 makes V_k = F(u)·Ĥ. Ops k+3 … 2k+2
leave Z = F(F(u)·Ĥ) in A. Op 2k+3 writes OUT[k] = A[rev_k]·c_k = X_k.

**Example, n = 40, M = 80 = 16·5, k = 2** (`--show 40` prints it):

| Op | What | counts | DST | SRC | AUX |
|---|---|---|---|---|---|
| 0 | CMUL | 40 | A, s (1) | IN, s (1) | t0, s (1) |
| 1 | ZERO | 40 | A off 40, s (1) | – | – |
| 2 | DFT 16 | 5 | B, inner 1, s (16) | A, inner 5, s (1) | – |
| 3 | DFT 5 TW_IN | 16 | A, inner 16, s (1) | B, inner 16, s (1) | t3, inner 1, s (5) |
| 4 | CMUL in place | 80 | A, s (1) | A, s (1) | t1, s (1) |
| 5 | DFT 16 | 5 | B, inner 1, s (16) | A, inner 5, s (1) | – |
| 6 | DFT 5 TW_IN | 16 | A, inner 16, s (1) | B, inner 16, s (1) | t3, inner 1, s (5) |
| 7 | CMUL | 40 | OUT, s (1) | A via t2, s (1) | t0, s (1) |

## 5. Why every op passes the verifier

For each op: the max corner (O3), the dense tiling of DST (D1), the aliasing rules (A1, A2), and
what has been written before it reads (I1). No op has an INDEXED DST, so D2 never applies. Every
DST is A, B or OUT, so D3 holds. With IN_PLACE the plan names the shared memory only as buffer 1
(format §4): op 0 reads x there, and it runs before op 2k+3, the only op that writes buffer 1. The
written sets are tracked per buffer.

**Op 0, CMUL into A.**
- O3: every slot's largest address is n − 1, below A's len M, IN's len n and t0's len n.
- D1: DST has the one pair (stride 1, count n), so it is a dense tiling with image [0, n) of A.
  (For n = 1 the loop is dropped and the image is {0}.)
- A1: DST is A and SRC is IN (buffer 1 with IN_PLACE), different memory. A2: AUX is a table, not
  a buffer, so it cannot alias DST.
- I1: it reads [0, n) of IN, or of buffer 1 under IN_PLACE, and both start fully written for
  reads. After it, A has [0, n).

**Op 1, ZERO of A's padding.**
- O3: n + (M − n − 1) = M − 1 < M.
- D1: (1, M − n), image [n, M). If M − n = 1 (n = 2, M = 3) the loop is dropped and the image is
  {n}.
- A1, A2: there is no SRC or AUX. I1: it reads nothing. After it, A has [0, n) ∪ [n, M) = [0, M).
  This needs the two touching intervals to be merged into one (gap G1 in §8).

**Stockham pass p** (ops 2 … k+1 and k+3 … 2k+2), from V into V′.
- O3: DST (l − 1) + (r − 1)·l + (m − 1)·l·r = M − 1; SRC (l − 1) + (m − 1)·l + (r − 1)·l·m = M − 1;
  AUX (l − 1)·r + (r − 1) = l·r − 1 = len − 1. All are below their lengths.
- D1: the DST pairs are (1, l), (l, r) from inner and the r elements, and (l·r, m). The pairs of
  count 1 are left out (l = 1 for p = 0, m = 1 for the last pass). Sorted, the strides are
  1 < l < l·r, and each equals the previous stride × its count. So DST is a dense tiling of
  [0, l·r·m) = [0, M) of V′. The strides are distinct because l ≥ 2 and r ≥ 2 wherever both
  appear.
- A1: V and V′ are different buffers. A2: AUX is a table.
- I1: SRC's hull is [0, M − 1] of V, and all of V is written. For the first pass of the first
  transform, ops 0 and 1 wrote A. For the first pass of the second transform, the first
  transform's last pass wrote V_k, and op k+2 rewrote it. For any later pass, the previous pass
  wrote V. After the pass, V′ has [0, M).

**Generic DFT** (k = 1). O3: DST and SRC reach M − 1 < M, and the roots reach M − 1 < len(t3) = M.
D1: the one pair (1, M). A1: A and B are different buffers. A2: AUX is a table. I1: the same as
a pass.

**Op k+2, CMUL by Ĥ, in place on V_k.**
- O3: M − 1 in V_k (len M) and in t1 (len M).
- D1: (1, M), image [0, M).
- A1: DST and SRC are exactly the same slot (all 32 bytes), so this is format §4's in-place
  case, run through the single-pointer codelet. A2: AUX is a table.
- I1: it reads [0, M) of V_k, written by the last op of the first transform.

**Op 2k+3, CMUL into OUT through the gather.**
- O3: DST n − 1 < n; SRC is INDEXED, so its address indexes t2: n − 1 < len(t2) = n; AUX
  n − 1 < n. O4: A's len M ≥ t2's bound M. Rule T3 has already checked that every entry is
  below M.
- D1: (1, n), image [0, n) of OUT. D2 does not apply, because DST is AFFINE.
- A1: DST is OUT and SRC is A, different memory. A2: AUX is a table.
- I1: an INDEXED read needs [0, bound) = [0, M) of A written. The last op of the second
  transform wrote all of A (V_{2k} = A). For n = 1 (three ops: no ZERO and no DFT), the first
  CMUL and the kernel CMUL wrote A[0], and bound = M = 1.

**F1.** Op 2k+3 writes [0, n) of OUT, which is all of it. No earlier op writes OUT. With
IN_PLACE, F1 holds under the model's stricter reading too (only elements written by ops count),
because this op writes them.

**Negative controls** (in the model's test). Dropping op 1 fails I1: the first transform reads
[0, M) of A, but only [0, n) is written. Replacing the gather in the last op with an AFFINE read
verifies, but the result is wrong (relative error above 1). So the gather is what makes the two
same-direction transforms a convolution, and the verifier does not check values (format §7).
`Bluestein.NegativeControls` repeats both on the C++ plans, with more mutants of the tables and
the buffers and with null controls.

## 6. Sizes and work

With k DFT ops per transform (k = 1 for generic, k = the number of passes for Stockham), for
n ≥ 2:

- **ops:** 2k + 4 (for n = 1: 3, with no ZERO and no DFT);
- **buffers:** 4, with **work_elems = 2M**;
- **tables:** 4 (generic) or k + 2 (Stockham);
- **work** (format §5, Π counts × max(DST, SRC elements), and M² per invocation of a generic
  DFT):

  W(P) = n (op 0) + (M − n) (op 1) + T (first transform) + M (op k+2) + T (second) + n (last)
       = 2(T + M) + n,

  where T = k·M for Stockham, since each pass contributes (M/r)·r = M, and T = M² for the generic
  DFT (one invocation of M² element-steps). So W(P) = 2(k + 1)·M + n with Stockham passes and
  2(M² + M) + n with the generic DFT. W1 never binds: a plan that fits the format has M < 2^26 (§8,
  G4) and so at most 16 passes, hence W(P) < 34·2^26 + 2^25 < 2^32, and the generic DFT has
  M ≤ 64, so W(P) < 2^14 there.

The model's test checks ops, buffers, tables, work_elems, W(P) and the table bytes against these
closed forms for every plan it builds. `Bluestein.SizesMatchTheClosedForms` does the same for the
C++ plans of the non-test n ≤ 512 and of 1031, 2039, 4095 and 4097, and checks the bytes of the
whole blob (64 + 16 per buffer + 24 per table + 128 per op + the table bytes) and the rows below.
Some sizes (radices largest first):

| n | M choice | M | length-M DFT | ops | work_elems | tables | table bytes | W(P) |
|---|---|---|---|---|---|---|---|---|
| 2 | smooth | 3 | generic 3 | 6 | 6 | 4 | 136 | 26 |
| 17 | smooth | 35 | generic 35 | 6 | 70 | 4 | 1464 | 2537 |
| 17 | pow2 | 64 | generic 64 | 6 | 128 | 4 | 2392 | 8337 |
| 33 | smooth | 70 | 7·5·2 | 10 | 140 | 5 | 3464 | 593 |
| 33 | pow2 | 128 | 16·8 | 8 | 256 | 4 | 4760 | 801 |
| 100 | smooth | 200 | 8·5·5 | 10 | 400 | 5 | 9040 | 1700 |
| 100 | pow2 | 256 | 16·16 | 8 | 512 | 4 | 10192 | 1636 |
| 300 | smooth | 600 | 8·5·5·3 | 12 | 1200 | 6 | 29040 | 6300 |
| 300 | pow2 | 1024 | 16·16·4 | 10 | 2048 | 5 | 42864 | 8492 |
| 1000 | smooth | 2000 | 16·5·5·5 | 12 | 4000 | 6 | 91680 | 21000 |
| 1000 | pow2 | 2048 | 16·16·8 | 10 | 4096 | 5 | 89632 | 17384 |
| 1031 | smooth | 2100 | 7·5·5·4·3 | 14 | 4200 | 7 | 102384 | 26231 |
| 1031 | pow2 | 4096 | 16·16·16 | 10 | 8192 | 5 | 155792 | 33799 |
| 2039 | both | 4096 | 16·16·16 | 10 | 8192 | 5 | 175952 | 34807 |

For n = 509 both choices give M = 1024. A smaller M is not always the cheaper plan: n = 100
has a larger W(P) at M = 200 (three passes) than at M = 256 (two). That is why the planner
chooses M by cost.

## 7. The inverse transform inside the convolution

A convolution needs F and F⁻¹. Format v1 gives every DFT op the header's direction, with no
per-op flag. Here is what v1 can and cannot express:

- **Reversal (used here).** F_{−s}(z)_k = F_s(z)_{(−k) mod M}, so the inverse transform is the
  same-direction transform followed by an index reversal. Unsigned strides cannot read
  backwards, so the reversal costs one INDEXED slot somewhere. The cheapest place is the last
  CMUL's SRC: a gather of n elements through a 4n-byte table. The other places are dearer. The
  spectrum CMUL would gather M elements. A reversed input needs a gather from IN and a separate
  op for x₀, because {0} ∪ [M − n + 1, M) is not one dense tiling. Reversing inside the last
  pass needs an M-entry PERM scatter.
- **Conjugated tables.** Twiddles and generic roots are opaque tables, so they could carry the
  other direction. But conjugating the *data* is impossible: no op conjugates (CMUL multiplies
  by a constant, and conjugation is not C-linear), and the fixed codelets hard-wire ω_r. Only
  radix 2 has a butterfly that is the same in both directions (ω₂ = −1). A transform built only
  from radix-2 passes, or from generic passes with separate twiddle CMULs (GENERIC excludes TW
  flags), could run backwards through tables, at the price of slower passes and extra ops.
- **Generic roots of the other direction** (M ≤ 64). This would work, because the executor uses
  the table as given. But format §3 says AUX holds the roots "of the plan's direction", so it is
  not used here.

**Recommendation: no format change for v1.** The reversal uses only existing ops, so the
verifier and the safety argument are untouched. The cost is small, and the cost model's
re-indexing feature already charges it. With Stockham passes the plan does W(P) = 2(k + 1)·M + n
element-steps, at least (4k + 5)·n − 2(k + 1) since M ≥ 2n − 1, and only n of them are gathered
reads. Their index stream (0, M − 1, M − 2, …) is a descending contiguous run. Rader already
permutes its output, so it can fold the same reversal into that table at no cost. A per-op
REVERSE flag changes values only, not addresses. It is **not adopted in v1**, for
the reasons above and without timing the gather. The text for it is in §8 (G2b), for a later
version: adding it would touch no safety rule.

## 8. Gaps against `docs/format.md`

**G1 (needed by this lowering; resolved).** I1 says "an AFFINE read must lie inside one written
interval". Ops 0 and 1 write [0, n) and [n, M) of A, and pass 0 then reads [0, M). That read
passes only if touching intervals are merged. An implementation that keeps one interval per write
would reject every Bluestein plan. **Adopted:** I1 merges overlapping and touching written
intervals, as the model does. The text proposed for I1, replacing "Each buffer's written set is a
union of intervals":

> Each buffer's written set is kept as sorted, disjoint, non-adjacent intervals: a write that
> overlaps or touches existing intervals is merged with them, so writing [0, n) and then [n, M)
> leaves the one interval [0, M).

**G2 (direction; no change needed, two clarifications proposed).**

(a) Format §3, after "s = −1 (forward) or +1 (INVERSE), the header's direction", add:

> Every DFT op runs in the header's direction. A lowering that needs the opposite direction
> (the inverse transform of a convolution) uses F_{−s}(z)_k = F_s(z)_{(−k) mod M}: it runs the
> transform in direction s and reads the result through an INDEX_U32 gather
> (`docs/lowerings/bluestein.md` §7).

And replace the GENERIC bullet with:

> bit 2 GENERIC: the generic direct DFT, y_k = Σ_j x_j·a_{jk mod r}. The core uses the AUX values
> as given and cannot check them (§7). Lowerings store ω_r^m of the plan's direction there.

(b) The optional change, **not adopted in v1** (§7). A later version that wants it would add to the
op_flags list:

> bit 3 REVERSE (fixed radices only): the op uses ω_r = exp(−s·2πi/r), the direction opposite
> to the header's. It may be combined with TW_IN or TW_OUT.

and replace "At most one of TW_IN and TW_OUT, and neither with GENERIC" with "At most one of
TW_IN and TW_OUT, and none of TW_IN, TW_OUT and REVERSE with GENERIC (a generic DFT's direction
is that of its roots table)".

**G3 (D1 wording; depends on the model's ambiguity 7).** D1 says "plus (inner, r)". Read
literally, every CMUL and ZERO (r = 1, inner = 0) adds the pair (0, 1), whose stride 0 is the
smallest, and fails "the smallest stride is 1". That would reject ops 0, 1, k+2 and 2k+3 of every
plan here. The model's reading (add (inner, e) only when DST touches e > 1 elements) is what this
lowering needs. It supports the model's proposed D1 text:

> sort (stride, count) over the dimensions with count > 1, plus (inner, e) when DST touches
> e > 1 elements per invocation; an empty list (one element per op) is dense; …

**G4 (limit, not a blocker; corrected in M2).** H3 allows n ≤ 2^28, but work_elems ≤ 2^28 must
hold the two M-element buffers, so M ≤ 2^27 and n ≤ 2^26. This section used to stop there. The
blob's 2^31 bytes (format §5) bind first, because every table is stored in it: 16n of chirp, 16M
of kernel, 4n of gather and, for M > 64, the twiddles, of which the last pass alone has 16M. So
M < 2^26. From the closed forms of §6:

- every n ≤ 2^24 fits at every 7-smooth M from 2n − 1 to the next power of two;
- 2^24 + 1 is the smallest n that some M in that range rules out (M = 2^26, for one);
- 20 000 001 is the smallest n whose smallest M is ruled out: M = 40 007 520 = 2^5·3^6·5·7^3 needs
  2 160 217 576 bytes, while M = 40 140 800 = 2^15·5^2·7^2 needs 1 842 913 160 and fits;
- above n = 23 059 204 no M fits.

The C++ lowering refuses these from its arguments, before it computes a table
(`Bluestein.LimitsThrow`). The in-place variant of §9 would halve the work area and not the
tables, so it would not reach further. The prereg lengths stop at 2^20, so nothing in the
evaluation hits this. The sentence proposed here for format §5 (n ≤ 2^26, or 2^27 in place)
counted the work area only, and is withdrawn.

## 9. Not done here

- **Fusing the kernel CMUL** into the first pass of the second transform. That pass has l = 1,
  so its TW_IN slot is free. With AUX = AFF t1, inner m, strides (1), the AUX address
  a + m·j equals the SRC address, so x′_j = V[a + m·j]·Ĥ[a + m·j]. This saves one op and M
  element-steps, and it verifies. A scratch run checked it for n = 33 … 300, 509 and 1031 in
  both directions. It is not possible for the generic transform, because GENERIC excludes TW
  flags. The DP should offer it as a variant.
- **Fusing ops 0 and 1** into pass 0 of the first transform: a gather from IN through an M-entry
  table, with TW_IN zeros on the padding. This saves two ops but makes pass 0 a gather of M
  elements, so it is probably not worth it.
- **In-place DIF then DIT.** A DIF transform leaves F(u) digit-reversed. Ĥ can be stored in the
  same order, because it is a table. A DIT transform then takes digit-reversed input to natural
  order. Every pass is an in-place DFT (DST and SRC the same slot), so work_elems drops to M and
  no permutation op is needed. The last CMUL's reversal gather stays. This variant is not built
  or checked.
