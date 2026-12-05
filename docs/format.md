# Plan format v1

A plan is a flat byte string, the **blob**, that the untrusted planner writes and the trusted core
checks (`fcp_load`) before it runs it (`fcp_execute`). This document is the contract between the
two. The verifier's rules (§6) are what `fcp_load` enforces. Each has its own status code, and
each has a negative blob in `core_tests/golden/`. That directory holds fixed blobs and what each
must give. It only grows; its README has the rules.

Status: **frozen** (M2). What a version 1 blob means, and which status `fcp_load` gives it, no longer
change: a change of either needs a new `version` (§2.1). Where the core differs from this document,
the core is wrong and is corrected. The text may still be reworded where its meaning stays the same.
`tools/fmt_model.py` is the executable reading of this document, and the C loader is tested against
it blob by blob (`core_tests/test_load.c`). The four lowerings in `docs/lowerings/` were written
against it; their findings are folded in here.

## 1. Data model

- A transform has length **n** (1 ≤ n ≤ 2^28). Complex values are stored **split**: a buffer of
  `len` elements is two arrays of `len` doubles, re and im (the layout of `vDSP_DFT_zopD`).
- **Buffers.** Buffer 0 is IN and buffer 1 is OUT, both of length n. Buffers 2 to 15 are
  SCRATCH ranges inside the caller's work area of `work_elems` elements:
  `work_re[work_elems]` and `work_im[work_elems]`. Each SCRATCH buffer is
  `[work_off, work_off + len)` of that area. (The executor may also need 128 elements past
  `work_elems` for staging; `fcp_plan_work_elems` gives the total, §4.)
- **IN_PLACE.** When the header flag is set, IN and OUT are the same memory, and a plan names it
  only as buffer 1: no slot targets buffer 0 (rule D3). Buffer 1 then starts fully initialised
  for reads, since it holds the caller's input.
- **Tables** are read-only data carried in the blob:
  - COMPLEX tables (twiddles, chirps, kernel spectra, roots) hold `len` re doubles, then `len`
    im doubles. Their values are opaque to the verifier.
  - INDEX_U32 tables hold `len` u32 entries, each below the table's `bound`. A PERM table has
    `bound == len`, and its entries are a permutation of [0, len).
- **Ops** run in order. There are no branches, loops or calls between ops, so a plan is
  straight-line code.

## 2. Encoding

- Everything is little-endian. Every section and every table's data starts at an offset that is
  a multiple of 8.
- Every reserved field, every unused slot field and all padding is zero.
- **Canonical form:**
  - A dimension below `ndims` has count ≥ 2. Dimensions at or above `ndims` have count 1 and
    stride 0 in every slot.
  - An `index` field is 0 unless its slot is INDEXED.
  - An op that touches one element per invocation has `inner = 0` in that slot.
  - A slot of kind NONE is all zero.
  - Sections appear in the order header, buffers, tables, ops, table data, with no gaps beyond
    alignment padding.
  - `total_size` equals the blob's length.

  Canonical form makes serialise → load → serialise byte-identical, and leaves no field whose
  value is ignored.

### 2.1 Header (64 bytes)

| Offset | Type | Field | Rule |
|---|---|---|---|
| 0 | u8[4] | magic | `"FCP1"` |
| 4 | u16 | version | 1 |
| 6 | u16 | header_size | 64 |
| 8 | u64 | total_size | == blob length |
| 16 | u32 | n | 1 ≤ n ≤ 2^28 |
| 20 | u32 | flags | bit 0 INVERSE, bit 1 IN_PLACE; other bits 0 |
| 24 | u32 | work_elems | ≤ 2^28 |
| 28 | u8 | n_buffers | 2 ≤ n_buffers ≤ 16 |
| 29 | u8 | n_tables | ≤ 64 |
| 30 | u16 | n_ops | 1 ≤ n_ops ≤ 4096 |
| 32 | u32 | off_buffers | == 64 |
| 36 | u32 | off_tables | == off_buffers + 16·n_buffers |
| 40 | u32 | off_ops | == off_tables + 24·n_tables |
| 44 | u32 | off_data | == off_ops + 128·n_ops |
| 48 | u8[16] | reserved | 0 |

### 2.2 Buffer entry (16 bytes)

| Offset | Type | Field | Rule |
|---|---|---|---|
| 0 | u8 | kind | 0 IN (entry 0 only), 1 OUT (entry 1 only), 2 SCRATCH (entries ≥ 2) |
| 1 | u8[3] | reserved | 0 |
| 4 | u32 | len | IN, OUT: == n. SCRATCH: ≥ 1 |
| 8 | u32 | work_off | IN, OUT: 0. SCRATCH: work_off + len ≤ work_elems |
| 12 | u32 | reserved | 0 |

SCRATCH ranges are pairwise disjoint (rule S2).

### 2.3 Table entry (24 bytes)

| Offset | Type | Field | Rule |
|---|---|---|---|
| 0 | u8 | kind | 1 COMPLEX, 2 INDEX_U32 |
| 1 | u8 | flags | INDEX_U32: bit 0 PERM. COMPLEX: 0 |
| 2 | u16 | reserved | 0 |
| 4 | u32 | len | ≥ 1 |
| 8 | u32 | bound | INDEX_U32: every entry < bound; PERM: bound == len. COMPLEX: 0 |
| 12 | u32 | reserved | 0 |
| 16 | u64 | data_off | the byte offset of the data in the blob |

COMPLEX data is 16·len bytes. INDEX_U32 data is 4·len bytes, padded to a multiple of 8 with
zeros. Each table's data follows the previous one's, starting at `off_data`, and the last one
ends at `total_size`.

### 2.4 Op record (128 bytes)

| Offset | Type | Field |
|---|---|---|
| 0 | u8 | opcode |
| 1 | u8 | radix r |
| 2 | u8 | op_flags |
| 3 | u8 | ndims (0 to 4) |
| 4 | u32[4] | counts |
| 20 | u8[12] | reserved |
| 32 | slot | DST |
| 64 | slot | SRC |
| 96 | slot | AUX |

**Slot (32 bytes).** For invocation i = (i₀, i₁, i₂, i₃), with every i_d < counts[d], the j-th
element that a slot touches has the address q = off + Σ_d i_d·strides[d] + j·inner.

| Offset | Type | Field | Meaning |
|---|---|---|---|
| 0 | u8 | kind | 0 NONE, 1 AFFINE, 2 INDEXED |
| 1 | u8 | target | a buffer id, or a COMPLEX table id (AUX of DFT and CMUL) |
| 2 | u8 | index | INDEXED: the INDEX_U32 table id; otherwise 0 |
| 3 | u8 | reserved | 0 |
| 4 | u32 | off | |
| 8 | u32 | inner | the stride between the r elements of one invocation |
| 12 | u32[4] | strides | unsigned, one per dimension |
| 28 | u32 | reserved | 0 (an INDEXED base offset was considered and left out of v1) |

- **AFFINE:** element q of the target.
- **INDEXED:** element `index_table[q]` of the target buffer. The address q indexes the table.
- Every count, slot stride and inner is at most 2^28 (O1).

## 3. Ops

Notation: x_j is the j-th SRC element, a_j the j-th AUX element, y_k the k-th DST element, and
s = −1 (forward) or +1 (INVERSE), the header's direction. ω_r = exp(s·2πi/r). Every DFT op runs in
the header's direction; there is no per-op direction. A lowering that needs the other direction
uses F_{−s}(z)_k = F_s(z)_{(−k) mod N} and folds the index reversal into an INDEX_U32 table
(`docs/lowerings/bluestein.md` §7, `docs/lowerings/rader.md` §2).

| Opcode | r | DST / SRC / AUX elements per invocation | Semantics | AUX |
|---|---|---|---|---|
| 1 DFT | 2, 3, 4, 5, 7, 8, 16 | r / r / 0 or r | y_k = Σ_j x′_j ω_r^{jk} | NONE, or COMPLEX twiddles |
| 1 DFT | generic, 2 to 64 | r / r / r | the same, with a_m in place of ω_r^m | COMPLEX roots, strides 0 |
| 2 CMUL | 1 | 1 / 1 / 1 | y₀ = x₀·a₀ | COMPLEX |
| 3 COPY | 1 | 1 / 1 / 0 | y₀ = x₀ | NONE |
| 4 ZERO | 1 | 1 / 0 / 0 | y₀ = 0 | NONE |
| 6 ADDB | 1 | 1 / 1 / 1 | y₀ = x₀ + a₀ | AFFINE buffer (a broadcast where its stride is 0) |

There is no opcode 5: it was a SUM of up to 64 elements, taken out before the freeze because no
planner writes it.

`op_flags` for DFT:

- bit 0 TW_IN: x′_j = x_j·a_j (decimation in time);
- bit 1 TW_OUT: y_k is multiplied by a_k after the DFT (decimation in frequency);
- bit 2 GENERIC: the generic direct DFT, y_k = Σ_j x′_j·a_((j·k) mod r), with the r AUX values
  used exactly as given. The verifier does not read them (§7). A planner normally stores
  a_m = ω_r^m of the header's direction. Other values are valid plans that compute a different
  transform (a rotated DFT, a_m = ω_r^(u·m) with gcd(u, r) = 1, is used by the in-place
  Good-Thomas lowering), so an executor must not assume that any a_m has a particular value.

At most one of TW_IN and TW_OUT is set, and neither with GENERIC. Without a TW flag, x′_j = x_j.
For every other opcode, `op_flags` is 0. A generic DFT takes no twiddles; a lowering that needs
them applies them with a CMUL (one more op and N element-steps). v1 has no per-op REVERSE
flag: a lowering that needs the other direction reads or writes through an index table
(`docs/lowerings/bluestein.md` §7). That was decided without timing the gather.

Twiddle and root values come from the planner. The core never computes a transcendental
function, so it needs no libm. A hostile plan can make the result numerically wrong, but never
unsafe (§7).

**Footprints.** The generator (`tools/gen_codelets.py`) emits, for every codelet, the element
offsets it reads from SRC and AUX and writes to DST, in units of `inner`, read off the index
expressions of the code it generates (`FCP_CODELET_FOOTPRINTS` in `core/codelets/codelets.h`). For
every fixed-radix codelet these are {0, …, r−1}. The verifier takes each DFT op's element counts
from that table, and the core fails to compile unless every entry is {0, …, count−1}, the form the
rules below are written for. `tools/fmt_model.py` verifies the differential corpus with the same
table (`tools/load_corpus.py`). A monitor test (`Codelets.EachTouchesExactlyItsFootprint`) checks
that every codelet touches exactly its declared footprint: undeclared elements filled with two
different NaNs leave the outputs bit-identical and finite, every declared DST element is written,
and no undeclared one is.

## 4. In-place ops and aliasing

The **hull** of a buffer slot is the range of its target it may touch: for AFFINE,
[off + f₀·inner, max corner], with f₀ the codelet's smallest footprint offset (0 for every op in
§3); for INDEXED, [0, bound) of the target buffer.

Within one op, DST and SRC may be:

- different buffers;
- the same buffer with disjoint hulls (out-of-place, `restrict` is valid);
- **exactly the same slot** (all 32 bytes equal: kind, target, index, off, inner and strides): an
  in-place op.

Any other overlap is rejected (rule A1). A buffer AUX never overlaps DST (rule A2), and A2 has no
in-place case: an AUX slot identical to DST is rejected. With IN_PLACE the shared memory is
buffer 1 in every slot (§1), so aliasing and initialisation are checked per buffer id, exactly as
without IN_PLACE.

**Execution.** Within one invocation an op reads all of its SRC and AUX elements before it writes
any DST element. The invocations of one op are independent: an element an op reads is either not
written by that op (out-of-place slots and AUX, by A1 and A2) or, in an in-place op, read and
written only by the one invocation that owns it (D1, D2, and SRC footprint == DST footprint for
every opcode run in place). So the order in which invocations run is not observable.
- For an INDEXED slot, the executor gathers the invocation's elements through the table, runs the
  codelet on them, and scatters the results through the DST table. A GENERIC DFT, or a DFT with an
  INDEXED slot, is staged per invocation in 128 elements of the work area past `work_elems`;
  `fcp_plan_work_elems` reports `work_elems` + 128 for such a plan.
- Not normative: the core runs dimension 0 innermost, and lowerings put their unit-stride batch
  loop there. This affects speed only.

## 5. Arithmetic limits

- n and work_elems ≤ 2^28; ≤ 16 buffers, ≤ 64 tables, ≤ 4096 ops; the blob ≤ 2^31 bytes.
- Every address is computed in u64 with `__builtin_*_overflow`. O1 bounds every count, stride and
  inner by 2^28, and off is a u32, so a max corner is below 2^32 + 4·2^28·2^28 + 63·2^28 < 2^59.
  Table len is not capped: it enters only as O3's limit, and the blob size bounds it.
- **Work.** W(P) = Σ over ops of Π counts × s, where s, the element-steps of one invocation, is
  max(elements per invocation of DST, SRC) for every op except a GENERIC DFT, where it is r²: its
  direct sum does r multiply-adds for each of its r outputs. The verifier rejects W(P) > 2^34
  (rule W1), so the executor's run time is bounded by the blob. D1 keeps one op's Π counts × s
  within 64 × its DST target's length, so a single op never passes 2^34 on its own.

## 6. Verifier rules

Each rule is checked over every entry and every op before the next rule, in this order. The first
failure is returned with its own status code.

| Rule | Checks |
|---|---|
| **H1** | blob length ≥ 64; magic, version, header_size |
| **H2** | total_size == length; reserved header bytes and flags zero beyond the defined bits |
| **H3** | n, work_elems, n_buffers, n_tables, n_ops within limits |
| **H4** | section offsets exactly as in §2.1, and within the blob |
| **B1** | buffer kinds by position; IN and OUT len == n and work_off == 0; SCRATCH len ≥ 1; reserved zero |
| **S1** | each SCRATCH range lies inside the work area |
| **S2** | SCRATCH ranges pairwise disjoint (at most 91 pairs) |
| **T1** | table kind, flags and reserved fields valid; len ≥ 1; COMPLEX bound == 0; PERM bound == len |
| **T2** | table data offsets contiguous from off_data, the last ending at total_size; padding zero; with no tables, off_data == total_size |
| **T3** | every INDEX_U32 entry < bound |
| **T4** | every PERM table is a permutation of [0, len): no entry is hit twice, marked in bit 31 of the arena copy's entries (free after T3) and cleared again |
| **O1** | opcode known; radix, op_flags and ndims valid for it; every count, stride and inner ≤ 2^28; canonical form (§2) |
| **O2** | slot kinds and targets match the opcode's schema (§3); INDEXED only on DST and SRC |
| **O3** | max-corner bounds: the largest address of every slot is below its target's length (the table's len for INDEXED) |
| **O4** | every INDEXED target buffer has len ≥ the index table's bound |
| **D1** | dense tiling of every DST. The codelet's DST footprint (§3) is {0, …, e−1}, where e is DST's elements per invocation. Sort (stride, count) over the dimensions with count > 1, plus (inner, e) when e > 1. An empty list (one element in all) tiles the one address off. Otherwise the smallest stride is 1, each next stride equals the previous stride × its count, and no two strides are equal. The op then writes [off, off + extent) once each, where extent is the largest stride × its count (1 for an empty list) |
| **D2** | an INDEXED DST uses a PERM table and covers all of it (off == 0, footprint == len), so its image is [0, len) of the target |
| **D3** | DST is OUT or SCRATCH, never IN; with IN_PLACE, no slot of any op (DST, SRC or buffer AUX) targets buffer 0 |
| **A1, A2** | aliasing (§4) |
| **I1** | definite initialisation: every element an op reads (SRC and buffer AUX) is already written, at that op. IN starts fully written and SCRATCH and OUT start empty (with IN_PLACE, buffer 1 starts full). D1 and D2 make every write one interval [lo, hi). Each buffer's written set is kept as disjoint, non-adjacent half-open intervals: a write [lo, hi) is merged with every interval [a, b) that overlaps or touches it (a ≤ hi and lo ≤ b), so writing [0, n) and then [n, M) leaves the single interval [0, M). A read's hull must lie inside one interval of that set (for INDEXED, [0, bound)). A plan holds at most 2·n_ops + 1 intervals in all. |
| **W1** | W(P) ≤ 2^34, with r² element-steps per GENERIC DFT invocation (§5) |
| **F1** | after the last op, the elements of OUT written by ops cover [0, n); with IN_PLACE the initial contents do not count |

`fcp_load` copies the blob into the caller's arena once and checks only that copy, so a blob that
changes during loading cannot pass one check and fail another (no double fetch). The arena size
it needs is a function of the blob's length alone (`fcp_arena_size`), so no size is read from the
blob before the copy, and an arena that is too small is a specific status, not a partial load.
Rule I1 (with F1) compares each op with the intervals held so far. That is at most
4·n_ops² + 2·n_ops + 1 looks at an interval, about 67 million under the 4096-op cap. Every other rule
is linear in the blob.

## 7. What the verifier does not check

These are not checked, by design (see `docs/threat-model.md`):

- the values in COMPLEX tables;
- the numerical result: a plan that passes is memory-safe, but it can compute the wrong
  transform;
- timing.
