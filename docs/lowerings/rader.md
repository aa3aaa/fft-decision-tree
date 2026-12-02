# Rader lowering (unpadded and padded)

Status: **M1, on paper and in the model.** Every plan here is built by
`tools/lowerings/lower_rader.py` with `tools/fmt_model.py`, checked by the model's verifier and
executor, and its op count, W(P) and scratch are checked against the formulas of §8 (§11). Rule
names (O3, D1, A1, ...) are those of `docs/format.md` §6, "the format" means that document, and
"ambiguity n" is item n of the reading list at the top of `tools/fmt_model.py`.

## 1. What is lowered

- **Input.** A prime p ≥ 3 (p = 2 is the radix-2 codelet), the direction (forward or INVERSE),
  out of place or IN_PLACE, and the form:
  - **(a) unpadded:** a cyclic correlation of length L = p − 1, done by two DFTs of length L;
  - **(b) padded:** the same correlation by two DFTs of length M ≥ 2p − 3, with the periodic
    kernel. M must be 7-smooth (a power of two is); the default is the smallest such M.
- **Output.** X_k = Σ_j x_j ω_p^{jk} in natural order in OUT, unnormalised, with
  ω_n = exp(s·2πi/n), s = −1 forward and +1 with INVERSE (format §3). One op writes OUT, the
  last; no other op touches it.
- **Inner transforms** of length N (= L or M): one DFT op when N ≤ 64, otherwise Stockham passes
  written inline (§6). When N = p − 1 has a prime factor above 64 (for example
  1030 = 2·5·103), that factor is done by a **nested Rader block** on B > 1 vectors at once
  (§6.3). This is why the block of §5 is written for B vectors.
- **Limits.** Form (a) has two, and the lowering raises ValueError at each. Form (b) never nests,
  so it has neither.
  - A transform length with two prime factors above 64, at any level: only pass 1 can be a
    nested block (§6.3). The smallest such p is 11927 (p − 1 = 2·67·89), with either child form.
  - More than 14 SCRATCH buffers: d levels use at most 1 + 2d, one fewer when the innermost level
    is fused with two passes (§4). So six levels always fit, seven fit only with that fusion, and
    eight never do. Only a chain of unpadded children reaches this. The smallest p refused is
    34 549 (p − 1 = 12·2879, and 2879 has six levels of its own), fused or not, above the range
    tested here (§10, G1).

## 2. The math

g is a primitive root mod p (the lowering uses the smallest) and L = p − 1. Every nonzero index
is a power of g: j = g^m and k = g^t with m, t < L, so jk = g^(m+t). Hence

    X_0      = x_0 + Σ_{m<L} a_m,
    X_{g^t}  = x_0 + D_t,    D_t = Σ_{m<L} a_m · h_{m+t},    a_m = x_{g^m},   h_u = ω_p^(g^u).   (1)

g^L = 1, so h has period L and D is the cyclic **correlation** of a with h. Input and output use
the same map m ↦ g^m.

**A correlation by two DFTs in the plan's direction.** Let F be the N-point DFT in the plan's
direction and F̄ the one in the other direction. For sequences u, v of length N (indices mod N):

    F( F(u) · F̄(v) )_t = Σ_k Σ_m Σ_w u_m v_w ω_N^(k(m − w + t)) = N · Σ_m u_m v_{m+t}.

So D = F(F(a) · K) with K = F̄(h)/N. Both transforms in the plan run in the plan's direction; F̄
appears only in the planner's precomputation of the table K. This matters because the format has
no per-op direction: the fixed codelets use the header's ω_r, and the generic DFT's roots are
specified as those of the plan's direction (format §3). The textbook statement (DFT, multiply,
*inverse* DFT, giving a convolution) would need the other direction. Using F twice instead
reverses the output index (F∘F = N·reversal), and that reversal is exactly what turns the
convolution into the correlation (1).

**Form (a).** N2 = L, a′ = a, h′ = h: K_k = (1/L) Σ_{u<L} h_u ω_L^(−uk).

**Form (b).** N2 = M ≥ 2L − 1 = 2p − 3. a′ is a followed by M − L zeros, and h′_u = h_{u mod L}
for every u < M (the periodic kernel). The length-M correlation is
D′_t = Σ_{m<L} a_m h′_{(m+t) mod M}. For t < L, m + t ≤ 2L − 2 < M, so no index wraps mod M and
h′_{m+t} = h_{(m+t) mod L}, so D′_t = D_t. The outputs t ≥ L are computed and never read.
K_k = (1/M) Σ_{u<M} h′_u ω_M^(−uk). (Only u ≤ 2L − 2 matters; the periodic values above it are
as good as any.)

**X_0 comes from the DC bin in both forms.** A_0 = F(a′)_0 = Σ_m a_m exactly, since the padding
is zero, so X_0 = x_0 + A_0. There is no SUM op in either form. SUM takes at most 64 terms
(format §3), so for p − 1 > 64 a SUM would be a tree of ops and an extra pass over L elements,
all to recompute a value the first DFT already left in memory.

**The last step.** x_0 is added to the length-p vector u = (A_0, D_0, …, D_{L−1}) and the sum is
scattered: X_{π(i)} = u_i + x_0, with π(0) = 0 and π(1 + t) = g^t. π is a permutation of
[0, p), so this is one ADDB whose DST is INDEXED through a PERM table it covers completely (D2).
u is laid out with A_0 first only because the second DFT writes D one element further on (§5):
assembling it costs no op.

**INVERSE.** s = +1 everywhere: in the codelets, the generic roots, the twiddles, h, and K
(whose F̄ is then the forward direction). Nothing else changes.

## 3. The parts of the format this uses

- An op runs Π counts invocations i = (i₀, …, i₃). The j-th element of a slot in invocation i
  has address q = off + Σ_d i_d·strides[d] + j·inner. AFFINE: element q of the target. INDEXED:
  element T[q] of the target buffer, where T is the slot's INDEX_U32 table.
- **D1:** each DST is a dense tiling: sort the (stride, count) pairs of the loops with
  count > 1, plus (inner, e) when DST has e > 1 elements per invocation. The smallest stride is
  1, and each next stride is the previous stride × its count. The op then writes
  [off, off + extent) exactly once. **D2:** an INDEXED DST uses a PERM table, off = 0, and covers
  the whole table, so it writes [0, len) of its target once each.
- **A1:** DST and SRC in the same memory have disjoint hulls, or are the same slot byte for
  byte (in place). **A2:** an AUX buffer slot never aliases DST. **I1:** every SRC and buffer AUX
  read lies inside what earlier ops wrote; an INDEXED read needs [0, bound) of its target
  written. **F1:** OUT is fully written at the end. **W(P)** = Σ_ops Π counts × max(DST, SRC
  elements per invocation), with r² per invocation for a generic r-point DFT (format §5).
- This lowering depends on the model's readings of three places in the format: **ambiguity 7**
  (an op with one DST element per invocation adds no (inner, e) pair in D1; every CMUL, COPY,
  ZERO and r = 1 ADDB below is such an op), **ambiguity 8** (an in-place op is two byte-identical
  slots; the twiddle CMUL of §6.2) and **ambiguities 10 and 11** (IN_PLACE names the shared
  memory only as buffer 1, now in the format; §7.4).
- It also depends on **I1's interval merging** (adopted): a write that overlaps or touches a
  written interval is merged with it. In form (a), op s reads V[v, v + q·B) across the
  overlapping writes of T1 and T2 (§7.3). In form (b), ops g and z write the touching ranges
  [0, L·B) and [L·B, N2·B) of R, which T1 then reads whole.

## 4. Layout, buffers and tables

**Batches.** A block (§5) computes B independent q-point DFTs. B = 1 at the top level and B > 1
in a nested block. B vectors of length N are stored **element-major**: element j of vector β is
at off + j·B + β, so the batch has stride 1 (plan.md §3's convention for the innermost loop).

A block's **input** is N·B elements in that layout, held either **real** (buffer S, element i
at S[o + i]) or **virtual** (buffer S and a gather table T, element i at S[T[i]], so it can only
be read by INDEXED SRC slots). elem(i) denotes o + i or T[i]. The top-level input is real: IN
(buffer 1 under IN_PLACE), o = 0.

A block's **output** goes to buffer O: element k of vector β to O[π(β, k)], where π is a
bijection from [0, B) × [0, q) onto [0, q·B). At the top level O = OUT and π(0, k) = k.

**Buffers** (all SCRATCH; created when first used, sized at the end):

| Role | Elements | Holds |
|---|---|---|
| V, one buffer for every level; level ℓ has its own region at offset v_ℓ | (N2 + 1 + c)·B per level, c = 1 at a nested level or with IN_PLACE, else 0 | A, then (A_0, D) after the second DFT; the c·B cells at v_ℓ + (N2 + 1)·B hold copied x_0 values |
| Ta, Tb, one pair per level | N2·B each | Stockham ping-pong; in form (a), Ta is also C, the kernel CMUL's output |
| R, per level, form (b) only | N2·B | the gathered and padded a′, then C, then ping-pong |

V can share one buffer between levels because only AFFINE slots touch it and no op writes V
while reading it (the regions of different levels are disjoint). Ta, Tb and R cannot: they are
the inputs (INDEXED SRC, hull [0, bound)) and outputs (INDEXED DST, which writes [0, len)) of
nested blocks, and an INDEXED slot always reaches from element 0 of its buffer (§10, G1). So a
plan with d levels uses at most 1 + 2d SCRATCH buffers in either form: a level has Ta and Tb in
form (a), R and Ta in form (b). A form (a) level whose kernel is fused (§6.4) and whose N2 has two
passes needs no Tb: without the CMUL, Ta is free for T2's only intermediate. Only the innermost
level can be one, because fusion needs a fixed-radix pass 1 and the outer levels' pass 1 is a
nested block.

**Tables** (equal tables are shared; the two nested blocks of one level have the same P and K):

| Table | Kind | len | Entry |
|---|---|---|---|
| G | INDEX_U32, bound = max + 1 | L·B | G[μ·B + β] = elem(g^μ·B + β): where a_μ of vector β is |
| P | INDEX_U32, PERM | q·B | P[β] = π(β, 0); P[(1 + t)·B + β] = π(β, g^t mod q) |
| K | COMPLEX | N2 | K_k as in §2 |
| tw(l, r) | COMPLEX | l·r | tw[b·r + j] = ω_{lr}^(j·b), one per Stockham pass with l > 1 |
| roots_r | COMPLEX | r | ω_r^m, one per generic radix r |

G is a gather, read only through INDEXED SRC slots, so it needs no PERM flag (at the top level
its entries are a permutation of [1, p), with len p − 1 and bound p, so it could not be PERM
anyway). P is an INDEXED DST, so D2 requires PERM. Example, p = 13 and g = 2:
G = [1, 2, 4, 8, 3, 6, 12, 11, 9, 5, 10, 7] (bound 13) and
P = [0, 1, 2, 4, 8, 3, 6, 12, 11, 9, 5, 10, 7].

## 5. The Rader block

Parameters: the prime q, B vectors, the form, N2 (q − 1 or M), L = q − 1, the input (S, o or T),
the output (O, π), and the V region at v. C is Ta in form (a) and R in form (b). Loops are
listed in counts order, and a loop of count 1 is dropped (so at the top level, where B = 1,
"(B, N2)" is the single loop (N2)). Strides follow the same order.

| Op | When | Opcode | counts | DST | SRC | AUX |
|---|---|---|---|---|---|---|
| x | input virtual, or IN_PLACE at the top level | COPY | (B) | AFFINE V, off v + (N2+1)·B, strides (1) | AFFINE S, off o, (1); or INDEXED S via T, off 0, (1) | — |
| g | form (b) | COPY | (L·B) | AFFINE R, off 0, (1) | INDEXED S via G, off 0, (1) | — |
| z | form (b) | ZERO | ((N2 − L)·B) | AFFINE R, off L·B, (1) | — | — |
| T1 | always | T(N2) of §6, input a′ → V at v | | | form (a): virtual (S, G); form (b): R at 0 | |
| c | unless fused | CMUL | (B, N2) | AFFINE C, off 0, (1, B) | AFFINE V, off v, (1, B) | AFFINE K, off 0, (0, 1) |
| T2 | always | T(N2) of §6, C (fused: V at v) → V at v + B | | | | |
| s | always | ADDB, r = 1 | (B, q) | INDEXED O via P, off 0, (1, B) | AFFINE V, off v, (1, B) | AFFINE x0: V, off v + (N2+1)·B, (1, 0) if op x ran; else S, off o, (1, 0) |

What each op computes:

- x: V[v + (N2+1)·B + β] = elem(β) = x_0 of vector β. ADDB's AUX must be AFFINE (INDEXED is
  allowed only on DST and SRC, O2), so a virtual input's x_0 values are gathered first. With
  IN_PLACE the input is buffer 1, which op s writes, and an AUX there is rejected by A2 (checked:
  the model reports A2 for that plan, and D3 if the AUX names buffer 0 instead). A2 is right:
  invocation 0 writes OUT[0] = X_0, and later invocations would read it as x_0.
- g, z: R[μ·B + β] = a_μ(β) for μ < L, and R[μ·B + β] = 0 for L ≤ μ < M.
- T1: V[v + k·B + β] = A_k(β) = F(a′(β))_k for k < N2.
- c: C[k·B + β] = A_k(β)·K_k. K's loop stride over β is 0: every vector uses the same kernel.
- T2: V[v + B + t·B + β] = D_t(β) for t < N2. V[v .. v + B) still holds A_0 from T1, so
  V[v + i·B + β] = u_i(β) for i < q.
- s: O[π(β, i′)] = V[v + i·B + β] + x_0(β), where i′ is 0 for i = 0 and g^(i−1) for i ≥ 1. P's
  address is i·B + β, the same as V's, so the DST and SRC strides are equal.

Top level, B = 1, S = IN (buffer 1 under IN_PLACE), O = OUT, v = 0. Form (a) with L ≤ 64 is four
ops:

    op 0  DFT_L     DST V off 0 inner 1        SRC INDEXED IN via G, inner 1     (AUX roots_L if generic)
    op 1  CMUL      DST Ta strides (1)         SRC V strides (1)                 AUX K strides (1)
    op 2  DFT_L     DST V off 1 inner 1        SRC Ta inner 1                    (AUX roots_L if generic)
    op 3  ADDB r=1  DST INDEXED OUT via P (1)  SRC V strides (1)                 AUX IN off 0 strides (0)

Op 1 has counts (L), op 3 has counts (p), and ops 0 and 2 have no loop. Form (b) adds the gather
and the zero fill in front, and op 0 then reads R.

## 6. The transform T(N)

T(N) computes B DFTs of length N in the plan's direction, from an input region X (real or
virtual) to a real output region Y (buffer Yb at offset y), both element-major.

### 6.1 N ≤ 64: one op

One DFT op of radix N: the fixed codelet when N ∈ {2, 3, 4, 5, 7, 8, 16} (that is,
p ∈ {3, 5, 17} in form (a), p ∈ {3, 5} in form (b)), else the generic DFT with AUX = roots_N
(AFFINE, off 0, inner 1, strides 0, as O2 requires). counts (B); SRC: X with inner B, strides
(1) (AFFINE, or INDEXED through T with off 0); DST: AFFINE Yb, off y, inner B, strides (1).

### 6.2 N > 64: Stockham passes

N = r₁·r₂·⋯·r_k. Pass i has l = r₁⋯r_{i−1}, r = r_i and m = N/(l·r). With A⁰ = the input and
A^k = the output, pass i computes, for every vector,

    A^i[b + l·k′ + l·r·a] = Σ_{j<r} ω_r^(j·k′) · ω_{lr}^(j·b) · A^{i−1}[b + l·a + l·m·j]      (b < l, a < m, k′ < r)

the decimation-in-time step: before pass i, A[b + l·c] = Σ_{t<l} x_{c + (N/l)·t} ω_l^(t·b)
(for b < l, c < N/l); split c = a + m·j, use ω_{lr}^(j·l·k′) = ω_r^(j·k′). With l = 1 it is the
input itself, and at the end (l = N) it is the DFT. The twiddles of pass 1 are all 1.

**Pass list.** Every prime factor of N above 64 is a nested block (§6.3), every prime factor
from 11 to 61 a generic pass, and the 7-smooth rest is fixed radices: 2-powers in 16s, then one
of 8, 4 or 2, then 7s, 5s and 3s. The non-fixed passes go first, because pass 1 has no
twiddles and neither a nested block nor a generic DFT can take a TW flag. Fixed radices follow in
descending order. Example: 96 → [16, 3, 2]; 1030 → [nested 103, 5, 2]; 858 → [generic 13,
generic 11, 3, 2].

**One pass** (fixed or generic radix r), one DFT op with loops (c, b, a), c < B over the vectors:

| Slot | Kind, target | off | inner | strides (c, b, a) |
|---|---|---|---|---|
| counts | | | | (B, l, m) |
| SRC | AFFINE X_i (INDEXED via T for a virtual pass-1 input) | x_i | l·m·B | (1, B, l·B) |
| DST | AFFINE Y_i | y_i | l·B | (1, B, l·r·B) |
| AUX, fixed r, l > 1 (TW_IN) | AFFINE tw(l, r) | 0 | 1 | (0, r, 0) |
| AUX, fused kernel on pass 1 (TW_IN, §6.4) | AFFINE K | 0 | m | (0, 0, 1) |
| AUX, generic r | AFFINE roots_r | 0 | 1 | (0, 0, 0) |

Element j of invocation (c, b, a) reads X_i[x_i + (b + l·a + l·m·j)·B + c] and element k′ writes
Y_i[y_i + (b + l·k′ + l·r·a)·B + c], as the pass formula requires. The AUX addresses are
b·r + j in tw(l, r) and a + m·j in K, the input index of the vector.

**A generic pass with l > 1** (when N has two or more factors in 11..61, for example 858, or a
generic pass follows a nested one, for example p = 1607 with p − 1 = 2·11·73) first applies its twiddles with a CMUL in place on its input, because the format allows no
TW flag with GENERIC: counts (B, l, m, r), DST = SRC = AFFINE X_i, off 0, strides
(1, B, l·B, l·m·B); AUX AFFINE tw(l, r), off 0, strides (0, r, 0, 1).

**Buffers.** X₁ is T's input and Y_k is T's output. An intermediate Y_i is the first of the two
temps of the call whose buffer is not X_i's, at offset 0. The temps are (Ta, Tb) for T1 in
form (a), (R, Ta) for T1 in form (b) (R is dead once pass 1 has read it), (Ta, Tb) for T2 in
form (a), (R, Ta) for T2 in form (b) (C = R), and with the fused kernel (Ta, Tb) or (Ta, R).

### 6.3 A prime factor above 64: a nested block as pass 1

Pass 1 has l = 1, so its sub-DFT (c, a) reads input elements (a + m·j)·B + c = j·(B·m) + β, with
β = c + B·a. That is element j of vector β in the element-major layout with B·m vectors, so pass
1 is the block of §5 at level ℓ + 1, with:

- q = r, B′ = B·m vectors, form (a) (or (b) with the `child` option, which never nests further);
- input: T's input itself, real or virtual. A virtual input keeps its table: the nested G is
  composed with it (elem(i) = T[i]), and op x gathers the B′ values x_0;
- output O = Y₁'s buffer and π(β, k) = (k + r·a)·B + c with c = β mod B, a = ⌊β/B⌋, which is
  where the pass formula puts output k of sub-DFT (c, a). π is a bijection onto [0, N·B).

D2 makes the block's scatter write [0, N·B) of O, so O must be a whole temp at offset 0. That is
why the nested block is pass 1 and never the last pass: the last pass writes V at offset v or
v + B. N is even in form (a) (N = q − 1 at every level), so N has another factor and a later
pass exists. A second prime factor above 64 would be a later pass, which needs its twiddles first
(a CMUL). That is not written, and the lowering raises ValueError (§1). The smallest such p is
11927 (p − 1 = 2·67·89).

### 6.4 The fused kernel (option `fuse`)

When T2 has more than one pass and pass 1 is fixed-radix (N2 > 64 and 7-smooth: every form (b)
with M > 64, and form (a) when p − 1 is 7-smooth), op c is dropped. T2 reads V at v directly,
and its pass 1 multiplies by K with TW_IN (the AUX row in §6.2). This saves one op and N2·B
element-steps. T2 cannot be a single op here: it would read V[v ..< v + N2·B] and write
V[v + B ..< v + (N2+1)·B] in one op, which A1 rejects.

## 7. Rule arguments, op by op

All slots are within bounds by construction (O3). Each max corner is the last element of its
region: off + N·B − 1 for a pass or a transform, (B − 1) + (N2 − 1)·B for op c, and
(B − 1) + (q − 1)·B for op s; tw(l, r) is reached up to (l − 1)·r + r − 1 = lr − 1, and K up to
(m − 1) + m·(r − 1) = N2 − 1. O4: every INDEXED slot's bound is at most its buffer's length (G:
the max entry + 1 ≤ the input's N·B or p; P: q·B = the length of O's region). D3: every DST is
V, R, Ta, Tb or OUT.

### 7.1 D1 (dense tiling) and D2

- **x, g, z:** one loop with stride 1, so the pairs are just (1, count): dense.
- **c:** (1, B), (B, N2): dense, extent N2·B from 0.
- **s:** (1, B), (B, q): dense, extent q·B from 0. **D2:** P is PERM with len q·B, the slot's
  off is 0 and its extent is q·B, so it covers P, and s writes [0, q·B) of O, each element once.
- **Single-op T:** (1, B) and (B, N) from inner: dense, extent N·B from y.
- **Pass:** (1, B), (B, l), (l·B, r) from inner, (l·r·B, m); count-1 pairs drop out. Each
  stride is the previous stride × its count, and all strides differ because every count left is
  ≥ 2: dense, extent N·B from y_i.
- **Twiddle CMUL:** (1, B), (B, l), (l·B, m), (l·m·B, r): dense, extent N·B.
- **Nested block:** its ops are the ops of this section at level ℓ + 1.

### 7.2 A1 and A2 (aliasing)

No op has its DST and SRC in the same buffer except the twiddle CMUL, whose two slots are
identical (A1's in-place case, ambiguity 8). Case by case:

- **x:** V ← S. S is IN or a temp of a lower level, never V.
- **g:** R ← S, with R at this level and S below it. **z:** no SRC.
- **T1, T2:** each pass reads X_i and writes Y_i ≠ X_i (the temp rule of §6.2). The last pass
  writes V, which T only reads in the fused T2's pass 1, and that pass writes Ta, not V.
- **c:** C ← V, two buffers.
- **s:** DST in O, SRC in V, AUX in V (copied x_0) or in S. A1: O ≠ V, because O is OUT or a
  temp. A2: O ≠ V and O ≠ S. At the top level S = IN and O = OUT, which are different memories
  without IN_PLACE, and with IN_PLACE the AUX is V (op x). In a nested block S is the pass input
  and O the pass output, which the temp rule makes different.

### 7.3 I1 (what is written before each read)

- **The block's input** is fully written before the block starts. At the top level it is IN,
  or buffer 1 under IN_PLACE (I1 starts both full). For a nested block it is the input of the
  transform it sits in: in T1, the enclosing block's input seen through its G (virtual, so S is
  IN or a lower level's C); in T2, C, which op c wrote over all of [0, N·B). An INDEXED read of a
  virtual input needs [0, bound) of S, which lies inside what is written.
- **x** reads elements 0..B−1 of the input. **g** reads through G, [0, bound) of S.
- **T1's pass 1** reads its input (above). **Pass i > 1** reads Y_{i−1}, all of [0, N·B), written
  by pass i − 1. The twiddle CMUL reads what the pass before it wrote.
- **c** reads V[v, v + N2·B), written by T1's last op.
- **T2's pass 1** reads C (written by c) or, fused, V[v, v + N2·B) (written by T1).
- **s** reads V[v, v + q·B). T1 wrote [v, v + N2·B) and T2 wrote [v + B, v + (N2 + 1)·B), and the
  written set is their union [v, v + (N2 + 1)·B), which contains [v, v + q·B) because
  q ≤ N2 + 1. Its AUX reads the x_0 cells written by x, or elements 0..B−1 of the real input.
- **A nested block** writes only its own V region, its level's temps and its O. The caller
  still needs V[v_ℓ, v_ℓ + B) (A_0 while T2 runs) and its own input, and neither is written.
  (This is about values; I1 itself holds whatever is overwritten.)

### 7.4 IN_PLACE

The plan names the shared memory only as buffer 1 (format §4); D3 rejects any slot on buffer 0.
I1 starts buffer 1 full for reads. The reads of the input (op x, and T1's gather through G, or g)
all come before op s, the only op that writes buffer 1, so they read x. Op s reads its AUX from V
(§7.2).

## 8. F1, W(P), scratch and op counts

**F1.** Op s of the top-level block writes [0, p) of OUT through P (D2), and no other op writes
OUT. With IN_PLACE, that is still the only write to OUT (ambiguity 11 counts only what ops write).

**Work.** Every op's work is proportional to its block's B, so a nested pass for prime r inside
T(N) on B vectors costs (N/r)·B times one block of r. A pass of radix r has (N/r)·B invocations,
and an invocation costs r element-steps as a codelet and r² as a generic DFT (format §5), so a
codelet pass costs N·B and a generic pass N·r·B.

    W_block(q, B) = B·[op x] + N2·B·[form (b)] + W_T(N2, B) + W_T(N2, B) + N2·B·[not fused] + q·B
    W_T(N, B)     = N·B  if N ≤ 64 has a codelet;  N²·B  if N ≤ 64 is a generic DFT
                  = Σ_passes  N·B (codelet) or N·r·B (generic)  (+ N·B for each generic pass with l > 1)  or  W_block(r, B·N/r) for the nested pass

With k passes in T(N2) (k = 1 when N2 ≤ 64), γ generic passes at l > 1, and G = Σ (r − 1) over
the generic passes of T(N2) (N2 − 1 when N2 ≤ 64 has no codelet), a plan with no nested block
has

    ops  = 2k + 2 − [fused] + 2·[form (b)] + [IN_PLACE] + 2γ
    W(P) = (2k + 1 − [fused] + 2G)·N2 + p + N2·[form (b)] + [IN_PLACE] + 2γ·N2
    work_elems: form (a)  2p − 1 (k = 1);  3p − 2 (k ≥ 2; 2p − 1 if fused and k = 2)
                form (b)  2M + 1 (k = 1);  3M + 1 (k ≥ 2)             (+1 with IN_PLACE)

For example p = 5, form (a) (the codelet 4): 3·4 + 5 = 17. p = 13, form (a), where N2 = 12 is one
generic op (G = 11): (3 + 22)·12 + 13 = 313; form (b), M = 24 (G = 23):
(3 + 46)·24 + 13 + 24 = 1 213. The test checks the op count and W(P) of every plan against the
recursive formula, and work_elems against the closed form for every plan without a nested block.

Some plans (forward; INVERSE is identical in size):

| p | form | N2 | passes | ops | W(P) | work_elems | SCRATCH buffers | tables | table bytes |
|---|---|---|---|---|---|---|---|---|---|
| 5 | (a) | 4 | 1 (codelet 4) | 4 | 17 | 9 | 2 | 3 | 104 |
| 13 | (a) | 12 | 1 (generic) | 4 | 313 | 25 | 2 | 4 | 488 |
| 13 | (b) | 24 | 1 (generic) | 6 | 1 213 | 49 | 2 | 4 | 872 |
| 97 | (a) | 96 | 16, 3, 2 | 8 | 769 | 289 | 3 | 5 | 4 616 |
| 97 | (a) fused | 96 | 16, 3, 2 | 7 | 673 | 289 | 3 | 5 | 4 616 |
| 97 | (b) | 192 | 16, 4, 3 | 10 | 1 633 | 577 | 3 | 5 | 7 944 |
| 167 | (a) | 166 | nested 83, 2 | 17 | 28 879 | 995 | 5 | 10 | 11 904 |
| 257 | (a) | 256 | 16, 16 | 6 | 1 537 | 769 | 3 | 4 | 10 248 |
| 257 | (b) | 512 | 16, 16, 2 | 10 | 4 353 | 1 537 | 3 | 5 | 22 536 |
| 521 | (a) | 520 | generic 13, 8, 5 | 8 | 16 641 | 1 561 | 3 | 6 | 22 680 |
| 521 | (b) | 1050 | 7, 5, 5, 3, 2 | 14 | 13 121 | 3 151 | 3 | 7 | 49 528 |
| 859 | (a) | 858 | generic 13, generic 11, 3, 2 | 12 | 48 049 | 2 575 | 3 | 8 | 43 864 |
| 1031 | (a) | 1030 | nested 103, 5, 2 | 23 | 87 811 | 6 171 | 5 | 12 | 66 080 |
| 1031 | (a), child (b) | 1030 | nested 103 (M = 210), 5, 2 | 31 | 50 251 | 9 411 | 5 | 12 | 70 688 |
| 1031 | (b) | 2100 | 7, 5, 5, 4, 3 | 14 | 26 231 | 6 301 | 3 | 7 | 90 008 |
| 2039 | (a) | 2038 | 4 levels | 115 | 218 455 | 24 411 | 9 | 24 | 233 088 |
| 2039 | (b) | 4096 | 16, 16, 16 | 10 | 34 807 | 12 289 | 3 | 5 | 151 480 |
| 4079 | (a) | 4078 | 5 levels | 235 | 890 135 | 61 059 | 11 | 32 | 574 848 |
| 2879 | (a) | 2878 | 6 levels | 347 | 2 699 351 | 51 587 | 13 | 40 | 489 456 |

(p = 4079 in form (b) has M = 8192 = 16·16·16·2, so W(P) = 9·8192 + 8192 + 4079 = 85 999 by the
formula. The model's test (§11) does not run it, because M > 2^12. The C++ tests do:
`Rader.ResourcesMatchTheClosedForms` finds the 85 999, and the exit sweep's case `n4079`
(tests/exit_test.cpp) runs the plan against the reference.)

**Nesting is expensive.** For p = 2q + 1, form (a) has two transforms of length 2q, and each
contains a nested block of q on two vectors, so W(p) ≈ 4·W(q) + O(p), roughly quadratic along
a chain. 2879 → 1439 → 719 → 359 → 179 → 89 (six levels, the deepest below 4096) costs
W = 2 699 351 in form (a), 1 982 464 of it in the generic radix-11 passes of the deepest blocks
(88 = 11·8). That is a cost-model fact, not a format one: the planner should pick form (b), or
form (a) with padded children, for these p. The format allows all three.

## 9. A Stockham example: p = 97, form (a)

g = 5, L = 96 = 16·3·2. Buffers: V [0, 97), Ta [97, 193), Tb [193, 289). Tables: G (len 96,
bound 97), tw(16, 3) (len 48), tw(48, 2) (len 96), K (len 96), P (PERM, len 97).

| op | opcode | counts | DST | SRC | AUX |
|---|---|---|---|---|---|
| 0 | DFT 16 | (6) | Ta off 0 inner 1 strides (16) | INDEXED IN via G, inner 6, strides (1) | — |
| 1 | DFT 3, TW_IN | (16, 2) | Tb off 0 inner 16 strides (1, 48) | Ta inner 32 strides (1, 16) | tw(16, 3) inner 1 strides (3, 0) |
| 2 | DFT 2, TW_IN | (48) | V off 0 inner 48 strides (1) | Tb inner 48 strides (1) | tw(48, 2) inner 1 strides (2) |
| 3 | CMUL | (96) | Ta strides (1) | V strides (1) | K strides (1) |
| 4 | DFT 16 | (6) | Tb off 0 inner 1 strides (16) | Ta inner 6 strides (1) | — |
| 5 | DFT 3, TW_IN | (16, 2) | Ta off 0 inner 16 strides (1, 48) | Tb inner 32 strides (1, 16) | tw(16, 3) |
| 6 | DFT 2, TW_IN | (48) | V off 1 inner 48 strides (1) | Ta inner 48 strides (1) | tw(48, 2) |
| 7 | ADDB r=1 | (97) | INDEXED OUT via P strides (1) | V strides (1) | IN off 0 strides (0) |

Op 0 is T1's pass 1 reading x_{g^μ} straight from IN, op 2 leaves A in V[0, 96), op 6 writes D
to V[1, 97) behind A_0, and op 7 is the only write to OUT. W = 7·96 + 97 = 769.

## 10. Format gaps and notes

Nothing in the format blocked a correct lowering of either form: every plan the test builds
verifies and is accurate to 1.5·10⁻¹⁴ or better. These are the places where it cost something,
or where the lowering depends on a reading of the text.

**G1, a limit: an INDEXED slot has no base. Rejected for v1; recorded as a known gap.** D2 makes an
INDEXED DST write [0, len) of its target, and an INDEXED slot's hull is [0, bound) (ambiguity 9;
I1's text for INDEXED reads). So an INDEXED scatter cannot land in a sub-range of a buffer, and an
INDEXED gather from a region at an offset claims everything below it. In this lowering: (i) a nested
block, whose last op is an INDEXED scatter, can only write a whole temp buffer, so it can only be
pass 1 and never the pass that writes V; (ii) Ta, Tb and R cannot be regions of one SCRATCH buffer,
so each nesting level costs two SCRATCH buffers, and 14 allow six levels. 2879 needs exactly six (13
buffers). A seven-level chain needs 15, or 14 when its innermost level is fused with two passes, which
only 113 (112 = 16·7) and 257 (256 = 16·16) have. A level only needs q − 1 to have one prime factor
above 64, with any cofactor, so the smallest p with seven levels is 34 549 (p − 1 = 12·2879), not a
Cunningham chain, where every cofactor is 2. Its innermost level is 89, and 88 = 11·8 has a generic
pass 1, so it does not fit with fusion either. There the planner has to switch some nested level to
form (b) (the `child` option sets every nested level, and lowers 34 549 in two). No length of the
2..4096 sweep is blocked. The
change proposed was (format §2.4): the slot row at offset 28
becomes `| 28 | u32 | base | INDEXED: added to every table entry; otherwise 0 |`; the INDEXED bullet
becomes "**INDEXED:** element `base + index_table[q]` of the target buffer. The address q indexes
the table."; O4 becomes "every INDEXED slot has base + bound ≤ its target buffer's len (computed in
u64)"; D2 ends "so its image is [base, base + len) of the target"; I1's last sentence becomes "An
INDEXED read requires [base, base + bound) written."; and §4 gains "The hull of an INDEXED slot is
[base, base + bound) of its target buffer." With it, all of a plan's scratch could be one SCRATCH
buffer. Without it, the nesting limit of §1 stays.

**G2, a dependency: D1 for one-element ops.** D1's literal "(inner, r)" adds (0, 1) for an op
with one DST element per invocation, and so rejects every CMUL, COPY, ZERO and r = 1 ADDB.
There are 2 to 4 of those in every plan here. The lowering relies on ambiguity 7 and supports
the model's proposed D1 text: "sort (stride, count) over the dimensions with count > 1, plus
(inner, e) when DST touches e > 1 elements per invocation; an empty list (one element per op)
is dense; otherwise the smallest stride is 1, each next stride equals the previous stride × its
count, and no two strides are equal".

**G3, a cost: GENERIC takes no TW flag.** A generic-radix pass with l > 1 gets its twiddles from
a separate in-place CMUL, which costs one op and N·B element-steps (p = 859: 2 of its 12 ops and
1 716 of W = 48 049). The kernel also cannot be fused into a generic pass 1. Ordering non-fixed
factors first means only p − 1 with two or more prime factors in 11..61 pays this. No change is
proposed (the generic DFT's single AUX slot already holds its roots). **Adopted** text for
format §3, after the op_flags list: "A generic DFT takes no twiddles; a lowering that needs them
applies them with a CMUL."

**G4, a cost: ADDB's AUX must be AFFINE** (O2 allows INDEXED only on DST and SRC). A block whose
input is reachable only through a gather table first copies its B values x_0 (op x: one op and
B element-steps; p = 1031 form (a): op 0, 10 elements). No change proposed.

**G5, a cost: a batched INDEXED slot needs a table of batch × length entries,** because the loop
terms index the table, not the buffer. A nested block's G and P have q·B entries (p = 1031
form (a): 1 020 and 1 030, where a 102- and a 103-entry map would describe one vector), and the
two Gs of one level differ because their inputs do. Table bytes stay linear in p per level
(66 KB for p = 1031). G1's base does not change this. No change proposed.

**G6, clarity: no op runs against the header's direction. Adopted: v1 has no per-op
direction.** Rader needs none (§2), but a lowering written from the textbook (forward DFT,
multiply, inverse DFT) will look for one.
Proposed sentence for format §3, after the definition of ω_r: "Every DFT op runs in the header's
direction. A lowering that needs the other direction uses F∘F = N·(index reversal) and folds
the reversal into an index table, as the Rader lowering does." In the GENERIC bullet, "with AUX
the r roots of unity of the plan's direction" describes values the verifier never reads (§7). A
plan whose roots belong to the other direction is accepted and computes the other transform;
"(not checked, §7)" would say so.

**fmt_model.py.** No bugs found. All 393 lowered plans, and the planted bugs of §11, behave as
the model's rules say they should. Two API notes: `Builder.scratch` fixes a buffer's length when
it is created, so this lowering sizes its buffers after emitting the ops by rewriting
`Builder.buffers` and `Builder.work_elems` (`_Lowerer.finish`); and `Builder.roots` adds a new
table on every call, so lowerings must cache it themselves.

## 11. The test

`python3 -I tools/lowerings/lower_rader.py` builds each plan below,
then checks five things: `verify` returns OK; `encode(decode(blob)) == blob`; `execute` agrees
with `dft_naive` to a relative error below 10⁻¹²; ops and W(P) match §8; and work_elems matches
§8 when the plan has no nested block. It also checks that p = 11927 raises ValueError (§1). It
exits non-zero on any failure. Its output, abridged:

    PASS  form (a) forward: 54/54 plans (p 3..257), max rel err 1.4e-15, ops 4..17, buffers <= 7, 3 nested
    PASS  form (a) inverse: 54/54 plans (p 3..257), max rel err 1.5e-15, ops 4..17, buffers <= 7, 3 nested
    PASS  form (b) forward: 54/54 plans (p 3..257), max rel err 1.4e-15, ops 6..14, buffers <= 5, 0 nested
    PASS  form (b) inverse: 54/54 plans (p 3..257), max rel err 1.3e-15, ops 6..14, buffers <= 5, 0 nested
    PASS  p in {521, 1031}, forms (a) and (b), both directions: 8/8 plans, max rel err 2.3e-15
    PASS  fused kernel (TW_IN), every case it applies to, forward: 62/62 plans (p 37..1031), max rel err 1.5e-15
    PASS  form (b) with M a power of two, inverse: 54/54 plans (p 3..257), max rel err 8.9e-16
    PASS  IN_PLACE, forms (a) and (b), both directions: 32/32 plans (p 3..257), max rel err 1.3e-15
    PASS  p = 859 (a generic pass with a twiddle CMUL), form (a): 4/4 plans, max rel err 1.6e-15
    PASS  p = 2663 (T2's third pass CMULs in place on C's buffer), form (a): 2/2 plans, max rel err 2.0e-15
    PASS  nesting chains, form (a), unpadded children: 8/8 plans (p 509..4079), max rel err 1.5e-14, buffers <= 15
    PASS  nesting chains, form (a), padded children (child form (b)), forward: 7/7 plans, max rel err 3.2e-15
    PASS  negative controls: 8/8 as expected
    PASS  lowering limits: p = 11927 raises ValueError in form (a), children (a) and (b)

(The buffer counts include IN and OUT.) The nested primes in [3, 257] are 167, 179 and 227
(p − 1 = 2·83, 2·89, 2·113), and 1031 nests 103. The chains are 509 → 127, 1019, 2039 and 4079
(down to 127), and 2879 → … → 89. In p = 2663 each transform has three generic passes, so T2's
third pass applies its twiddle CMUL in place on Ta, the buffer that held C; pass 1 has already read
C. The negative controls plant bugs. A scatter table without PERM is rejected by D2. Dropping the
CMUL is rejected by I1 in form (a). In form (b) the CMUL's output is R, which still holds a′, so
without the CMUL the plan reads only written memory: safe but wrong, which the error check catches.
Writing D over A_0 (T2's last pass at V + 0) is rejected by I1, because V[L] is never written. A
kernel of the other direction is accepted by the verifier, which never reads table values, and is
caught by the error check. All of these are "rejected, or memory-safe and wrong", the outcome
plan.md §5 requires of planner bugs.
