#!/usr/bin/env python3
"""Executable model of plan format v1 (docs/format.md).

It is the oracle the lowerings are checked against now, and a differential oracle for the C
loader (fcp_load) later. It follows docs/format.md section by section:

    Plan, Buffer, Table, Op, Slot          the data model (sections 1-3), with the constants
    encode(plan) -> bytes                  the canonical byte layout (section 2)
    decode(blob) -> Plan                   the inverse, for a blob that verifies (else ValueError)
    verify(blob, footprints=None)          the rules of section 6, in order -> (status, detail)
    plan_work(plan)                        W(P), the element-steps of section 5 (rule W1)
    execute(plan, x) -> list[complex]      the op semantics of section 3
    Builder, aff, idx, omega               helpers for writing lowerings
    dft_naive(x, inverse=False), rel_err(a, b)

    python3 -I tools/fmt_model.py          self-test; exit status 1 on any failure

The model uses exact Python integers but also models the u64 arithmetic of the C code: a product
or partial sum above 2^64 - 1 fails the rule that computes it, even where the wrapped value would
pass. It is written for clarity, not speed, so keep n small.

footprints: verify() can take the generated codelet footprint table (section 3, "Footprints") as
{(opcode, radix, op_flags): (dst_offsets, src_offsets, aux_offsets)}, offsets in units of inner.
A missing key, or footprints=None, means section 3's {0, ..., e-1}. Footprints change only the
address hulls (O3, A1, A2, I1) and D1's (inner, e) pair, which needs exactly {0, ..., e-1}. A
footprint whose size differs from section 3 is a caller error (ValueError), not a blob status.

AMBIGUITIES (places where docs/format.md can be read more than one way, and the reading used here)

 1. Rule order is rule-major: each rule is checked over every entry and op before the next rule
    starts. A blob whose op 0 breaks O3 and whose op 1 breaks O1 gets O1. A1 runs over all ops
    before A2.
 2. B1 also checks the section 2.2 field rules that no rule names: IN and OUT work_off == 0,
    SCRATCH len >= 1.
 3. T1 also checks the section 2.3 bound rules: COMPLEX bound == 0, PERM bound == len.
 4. T2 with no tables requires off_data == total_size, so no trailing bytes. Each table's data
    must end within total_size before its padding is read.
 5. Canonical form (O1): a dimension below ndims must have count >= 2. Section 2 does not forbid
    count 1 there, which gives ndims two encodings. Nothing forbids count 0 either, and then the
    max corner's (count - 1) underflows in u64.
 6. Canonical form (O1): an "unused slot field" includes index unless the slot is INDEXED. The
    rule "inner = 0 in that slot" covers every slot of CMUL, COPY, ZERO and ADDB, which touch one
    element per slot and invocation.
 7. D1's "(inner, r)" is (DST inner, DST elements per invocation), added only when that count is
    above 1, so only for a DFT. A one-element op would add (0, 1) and be rejected. An empty list
    (one element per op) is a dense tiling; rejecting it would make n = 1 unplannable, against H3.
 8. A1 "exactly the same slot" means all 32 slot bytes are equal, target and index included
    (adopted in docs/format.md section 4).
 9. Hulls: an AFFINE slot's hull is [lowest address, max corner]. An INDEXED slot's hull is
    [0, bound) of its target buffer, because the table may name any element below bound. In A2,
    "aliases" means overlapping hulls in the same memory, and an AUX slot identical to DST is
    rejected too (A2 has no in-place case).
10. (Resolved in docs/format.md.) With IN_PLACE the shared memory has one name, buffer 1: D3
    rejects any slot that names buffer 0, and buffer 1 starts full for reads.
11. With IN_PLACE, F1 counts only elements that ops wrote; "OUT starts full" applies to reads
    only (adopted in docs/format.md).
12. (Resolved in docs/format.md.) O1 caps every count, stride and inner at 2^28, which makes
    section 5's bound on a max corner true. The model still overflow-checks every product and
    sum (T2, O3, D1, W1), as the C code does.
"""

import cmath
import itertools
import math
import struct
import sys
from dataclasses import dataclass

# ---------------------------------------------------------------------------------------------
# Constants (sections 1, 2, 3 and 5)

MAGIC, VERSION = b"FCP1", 1
HEADER_SIZE, BUFFER_ENTRY_SIZE, TABLE_ENTRY_SIZE, OP_RECORD_SIZE, SLOT_SIZE = 64, 16, 24, 128, 32

N_MAX = WORK_MAX = 1 << 28
FIELD_MAX = 1 << 28  # every count, slot stride and inner (O1)
BUFFERS_MIN, BUFFERS_MAX = 2, 16
TABLES_MAX = 64
OPS_MIN, OPS_MAX = 1, 4096
NDIMS_MAX = 4
W_MAX = 1 << 34
U64_MAX = (1 << 64) - 1

FLAG_INVERSE, FLAG_IN_PLACE = 1 << 0, 1 << 1
HEADER_FLAGS = FLAG_INVERSE | FLAG_IN_PLACE

BUF_IN, BUF_OUT, BUF_SCRATCH = 0, 1, 2  # buffer kinds
IN_ID, OUT_ID = 0, 1  # buffer ids of IN and OUT

TAB_COMPLEX, TAB_INDEX_U32 = 1, 2  # table kinds
TAB_PERM = 1 << 0  # INDEX_U32 table flag

OP_DFT, OP_CMUL, OP_COPY, OP_ZERO, OP_ADDB = 1, 2, 3, 4, 6  # 5 is no opcode (section 3)
OPCODE_NAMES = {OP_DFT: "DFT", OP_CMUL: "CMUL", OP_COPY: "COPY", OP_ZERO: "ZERO",
                OP_ADDB: "ADDB"}
DFT_TW_IN, DFT_TW_OUT, DFT_GENERIC = 1 << 0, 1 << 1, 1 << 2  # DFT op_flags
FIXED_RADICES = (2, 3, 4, 5, 7, 8, 16)
RADIX_MAX = 64

SLOT_NONE, SLOT_AFFINE, SLOT_INDEXED = 0, 1, 2
SLOT_NAMES = ("DST", "SRC", "AUX")
AUX_NO, AUX_TABLE, AUX_BUFFER = "none", "table", "buffer"  # what an opcode's AUX slot holds

RULES = ("H1", "H2", "H3", "H4", "B1", "S1", "S2", "T1", "T2", "T3", "T4", "O1", "O2", "O3",
         "O4", "D1", "D2", "D3", "A1", "A2", "I1", "W1", "F1")

_HDR = struct.Struct("<4sHHQIIIBBHIIII16s")
_BUF = struct.Struct("<B3sIII")
_TAB = struct.Struct("<BBHIIIQ")
_OPH = struct.Struct("<BBBB4I12s")
_SLOT = struct.Struct("<BBBBII4II")
assert (_HDR.size, _BUF.size, _TAB.size) == (HEADER_SIZE, BUFFER_ENTRY_SIZE, TABLE_ENTRY_SIZE)
assert _OPH.size + 3 * _SLOT.size == OP_RECORD_SIZE and _SLOT.size == SLOT_SIZE


def schema(opcode, radix, op_flags):
    """Section 3's table: (DST, SRC, AUX elements per invocation, what AUX holds), or None when
    the opcode, radix and op_flags are not a valid combination."""
    r = radix
    if opcode == OP_DFT:
        if op_flags == DFT_GENERIC:
            return (r, r, r, AUX_TABLE) if 2 <= r <= RADIX_MAX else None
        if r not in FIXED_RADICES:
            return None
        if op_flags == 0:
            return (r, r, 0, AUX_NO)
        # At most one of TW_IN and TW_OUT, and neither with GENERIC (handled above).
        return (r, r, r, AUX_TABLE) if op_flags in (DFT_TW_IN, DFT_TW_OUT) else None
    if op_flags != 0:
        return None
    if opcode == OP_CMUL and r == 1:
        return (1, 1, 1, AUX_TABLE)
    if opcode == OP_COPY and r == 1:
        return (1, 1, 0, AUX_NO)
    if opcode == OP_ZERO and r == 1:
        return (1, 0, 0, AUX_NO)
    if opcode == OP_ADDB and r == 1:
        return (1, 1, 1, AUX_BUFFER)
    return None


# ---------------------------------------------------------------------------------------------
# Data model

@dataclass
class Slot:
    kind: int = SLOT_NONE
    target: int = 0  # a buffer id, or a COMPLEX table id (AUX of DFT and CMUL)
    index: int = 0  # INDEXED: the INDEX_U32 table id
    off: int = 0
    inner: int = 0  # the stride between the elements of one invocation
    strides: tuple = (0, 0, 0, 0)


@dataclass
class Op:
    opcode: int
    radix: int
    op_flags: int
    ndims: int
    counts: tuple  # 4 counts; dimensions at or above ndims have count 1
    dst: Slot
    src: Slot
    aux: Slot


@dataclass
class Buffer:
    kind: int
    len: int
    work_off: int = 0


@dataclass
class Table:
    kind: int
    flags: int
    bound: int  # INDEX_U32 only; 0 for COMPLEX
    data: list  # COMPLEX: complex values; INDEX_U32: ints. data_off is derived by encode().

    @property
    def len(self):
        return len(self.data)


@dataclass
class Plan:
    n: int
    flags: int
    work_elems: int
    buffers: list
    tables: list
    ops: list

    @property
    def inverse(self):
        return bool(self.flags & FLAG_INVERSE)

    @property
    def in_place(self):
        return bool(self.flags & FLAG_IN_PLACE)


# ---------------------------------------------------------------------------------------------
# Encoding (section 2)

def _table_bytes(t):
    """A table's data, padded to a multiple of 8 with zeros."""
    if t.kind == TAB_COMPLEX:
        values = [complex(v) for v in t.data]
        raw = (struct.pack(f"<{len(values)}d", *(v.real for v in values))
               + struct.pack(f"<{len(values)}d", *(v.imag for v in values)))
    else:
        raw = struct.pack(f"<{len(t.data)}I", *t.data)
    return raw + bytes(-len(raw) % 8)


def _pack_slot(s):
    strides = tuple(s.strides) + (0,) * (NDIMS_MAX - len(s.strides))
    return _SLOT.pack(s.kind, s.target, s.index, 0, s.off, s.inner, *strides, 0)


def encode(plan):
    """The canonical blob of a plan. It lays out bytes and derives offsets; it does not verify."""
    nb, nt, no = len(plan.buffers), len(plan.tables), len(plan.ops)
    off_buffers = HEADER_SIZE
    off_tables = off_buffers + BUFFER_ENTRY_SIZE * nb
    off_ops = off_tables + TABLE_ENTRY_SIZE * nt
    off_data = off_ops + OP_RECORD_SIZE * no
    chunks, data_offs, cursor = [], [], off_data
    for t in plan.tables:
        chunk = _table_bytes(t)
        data_offs.append(cursor)
        chunks.append(chunk)
        cursor += len(chunk)
    out = bytearray(_HDR.pack(MAGIC, VERSION, HEADER_SIZE, cursor, plan.n, plan.flags,
                              plan.work_elems, nb, nt, no, off_buffers, off_tables, off_ops,
                              off_data, bytes(16)))
    for b in plan.buffers:
        out += _BUF.pack(b.kind, bytes(3), b.len, b.work_off, 0)
    for t, data_off in zip(plan.tables, data_offs):
        out += _TAB.pack(t.kind, t.flags, 0, t.len, t.bound, 0, data_off)
    for op in plan.ops:
        counts = tuple(op.counts) + (1,) * (NDIMS_MAX - len(op.counts))
        out += _OPH.pack(op.opcode, op.radix, op.op_flags, op.ndims, *counts, bytes(12))
        out += _pack_slot(op.dst) + _pack_slot(op.src) + _pack_slot(op.aux)
    for chunk in chunks:
        out += chunk
    return bytes(out)


def _unpack_slot(blob, at):
    """(Slot, reserved fields are zero)."""
    kind, target, index, res8, off, inner, s0, s1, s2, s3, res32 = _SLOT.unpack_from(blob, at)
    return Slot(kind, target, index, off, inner, (s0, s1, s2, s3)), res8 == 0 and res32 == 0


def _unpack_op(blob, at):
    """(Op, op reserved bytes are zero, [reserved-zero flag per slot])."""
    opcode, radix, op_flags, ndims, c0, c1, c2, c3, res = _OPH.unpack_from(blob, at)
    parsed = [_unpack_slot(blob, at + 32 + SLOT_SIZE * k) for k in range(3)]
    op = Op(opcode, radix, op_flags, ndims, (c0, c1, c2, c3), *(p[0] for p in parsed))
    return op, res == bytes(12), [p[1] for p in parsed]


def _table_data(blob, kind, length, data_off):
    if kind == TAB_COMPLEX:
        re = struct.unpack_from(f"<{length}d", blob, data_off)
        im = struct.unpack_from(f"<{length}d", blob, data_off + 8 * length)
        return [complex(a, b) for a, b in zip(re, im)]
    return list(struct.unpack_from(f"<{length}I", blob, data_off))


def decode(blob):
    """The Plan in a blob, which must verify (else ValueError). It is the plan the verifier
    parsed, with the COMPLEX values it never reads filled in."""
    blob = bytes(blob)
    v = _Verifier(blob, None)
    try:
        v.run()
    except _Fail as f:
        raise ValueError(f"{f.rule}: {f.detail}") from None
    tables = [Table(e.kind, e.flags, e.bound, _table_data(blob, e.kind, e.len, e.data_off))
              for e in v.tables]
    return Plan(v.n, v.flags, v.work, v.bufs, tables, v.ops)


# ---------------------------------------------------------------------------------------------
# Verifier (section 6)

class _Fail(Exception):
    def __init__(self, rule, detail):
        super().__init__(rule, detail)
        self.rule, self.detail = rule, detail


def _check(ok, rule, detail):
    """Fail `rule` unless ok. The detail is built either way, so it must be safe to evaluate."""
    if not ok:
        raise _Fail(rule, detail)


def _add64(a, b, rule, what):
    """a + b as the C code computes it: an overflow of u64 (__builtin_add_overflow) fails rule."""
    _check(a + b <= U64_MAX, rule, f"u64 overflow in {what}")
    return a + b


def _mul64(a, b, rule, what):
    _check(a * b <= U64_MAX, rule, f"u64 overflow in {what}")
    return a * b


class _Written:
    """A buffer's written set: sorted, disjoint, non-adjacent half-open intervals [lo, hi)."""

    def __init__(self):
        self.iv = []

    def add(self, lo, hi):
        kept = []
        for a, b in self.iv:
            if b < lo or a > hi:  # neither overlapping nor touching: stays separate
                kept.append((a, b))
            else:
                lo, hi = min(a, lo), max(b, hi)
        kept.append((lo, hi))
        self.iv = sorted(kept)

    def covers(self, lo, hi):
        """[lo, hi) lies inside one interval (intervals are merged, so this is set inclusion)."""
        return any(a <= lo and hi <= b for a, b in self.iv)


def _overlap(h1, h2):
    """Two inclusive [lo, hi] hulls share an element."""
    return not (h1[1] < h2[0] or h2[1] < h1[0])


@dataclass
class _TableEntry:
    """A table directory entry as the verifier reads it. Its data is not touched before T2 has
    shown that it lies inside the blob, so a hostile len cannot make the model allocate."""
    kind: int
    flags: int
    len: int
    bound: int
    data_off: int
    entries: list = None  # INDEX_U32 entries, read for T3; COMPLEX values are never read


class _Verifier:
    def __init__(self, blob, footprints):
        self.blob = blob
        self.footprints = footprints or {}

    def run(self):
        self.check_header()
        self.check_buffers()
        self.check_tables()
        self.check_ops()

    # -- H1..H4 --------------------------------------------------------------------------------
    def check_header(self):
        b = self.blob
        _check(len(b) >= HEADER_SIZE, "H1", f"blob length {len(b)} < {HEADER_SIZE}")
        (magic, version, header_size, total, n, flags, work, nb, nt, no, off_buffers,
         off_tables, off_ops, off_data, reserved) = _HDR.unpack_from(b, 0)
        _check(magic == MAGIC, "H1", f"magic {magic!r}")
        _check(version == VERSION, "H1", f"version {version}")
        _check(header_size == HEADER_SIZE, "H1", f"header_size {header_size}")
        _check(total == len(b), "H2", f"total_size {total} != blob length {len(b)}")
        _check(reserved == bytes(16), "H2", "reserved header bytes not zero")
        _check(flags & ~HEADER_FLAGS == 0, "H2", f"undefined flag bits 0x{flags & ~HEADER_FLAGS:x}")
        for name, value, lo, hi in (("n", n, 1, N_MAX), ("work_elems", work, 0, WORK_MAX),
                                    ("n_buffers", nb, BUFFERS_MIN, BUFFERS_MAX),
                                    ("n_tables", nt, 0, TABLES_MAX),
                                    ("n_ops", no, OPS_MIN, OPS_MAX)):
            _check(lo <= value <= hi, "H3", f"{name} {value} outside [{lo}, {hi}]")
        want = HEADER_SIZE
        for name, got, size in (("off_buffers", off_buffers, 0),
                                ("off_tables", off_tables, BUFFER_ENTRY_SIZE * nb),
                                ("off_ops", off_ops, TABLE_ENTRY_SIZE * nt),
                                ("off_data", off_data, OP_RECORD_SIZE * no)):
            want += size
            _check(got == want, "H4", f"{name} {got} != {want}")
        _check(off_data <= total, "H4", f"off_data {off_data} beyond the blob ({total} bytes)")
        self.n, self.flags, self.work, self.total = n, flags, work, total
        self.in_place = bool(flags & FLAG_IN_PLACE)
        self.nb, self.nt, self.no = nb, nt, no
        self.off_buffers, self.off_tables, self.off_ops = off_buffers, off_tables, off_ops
        self.off_data = off_data

    # -- B1, S1, S2 ----------------------------------------------------------------------------
    def check_buffers(self):
        self.bufs = []
        for i in range(self.nb):
            kind, res3, length, work_off, res = _BUF.unpack_from(
                self.blob, self.off_buffers + BUFFER_ENTRY_SIZE * i)
            want = BUF_IN if i == IN_ID else BUF_OUT if i == OUT_ID else BUF_SCRATCH
            _check(kind == want, "B1", f"buffer {i}: kind {kind}, want {want}")
            _check(res3 == bytes(3) and res == 0, "B1", f"buffer {i}: reserved not zero")
            if i <= OUT_ID:  # work_off == 0 here and SCRATCH len >= 1 below: ambiguity 2
                _check(length == self.n, "B1", f"buffer {i}: len {length} != n {self.n}")
                _check(work_off == 0, "B1", f"buffer {i}: work_off {work_off} != 0")
            else:
                _check(length >= 1, "B1", f"buffer {i}: SCRATCH len 0")
            self.bufs.append(Buffer(kind, length, work_off))
        scratch = [(b.work_off, b.len, i) for i, b in enumerate(self.bufs) if i > OUT_ID]
        for work_off, length, i in scratch:  # u32 + u32 cannot overflow u64
            _check(work_off + length <= self.work, "S1",
                   f"buffer {i}: [{work_off}, {work_off + length}) beyond work_elems {self.work}")
        scratch.sort()
        for (o1, l1, i1), (o2, _, i2) in zip(scratch, scratch[1:]):
            _check(o1 + l1 <= o2, "S2", f"SCRATCH buffers {i1} and {i2} overlap")

    # -- T1..T4 --------------------------------------------------------------------------------
    def check_tables(self):
        self.tables = []
        for t in range(self.nt):
            kind, flags, res16, length, bound, res32, data_off = _TAB.unpack_from(
                self.blob, self.off_tables + TABLE_ENTRY_SIZE * t)
            _check(kind in (TAB_COMPLEX, TAB_INDEX_U32), "T1", f"table {t}: kind {kind}")
            _check(res16 == 0 and res32 == 0, "T1", f"table {t}: reserved not zero")
            _check(length >= 1, "T1", f"table {t}: len 0")
            if kind == TAB_COMPLEX:  # the bound rules are checked here: ambiguity 3
                _check(flags == 0 and bound == 0, "T1",
                       f"table {t}: COMPLEX with flags {flags}, bound {bound}")
            else:
                _check(flags & ~TAB_PERM == 0, "T1", f"table {t}: flags 0x{flags:x}")
                _check(not flags & TAB_PERM or bound == length, "T1",
                       f"table {t}: PERM with bound {bound} != len {length}")
            self.tables.append(_TableEntry(kind, flags, length, bound, data_off))
        cursor = self.off_data
        for t, e in enumerate(self.tables):
            _check(e.data_off == cursor, "T2", f"table {t}: data_off {e.data_off} != {cursor}")
            size = (16 if e.kind == TAB_COMPLEX else 4) * e.len
            end = _add64(cursor, size + (-size % 8), "T2", f"table {t} data end")
            _check(end <= self.total, "T2", f"table {t}: data ends at {end}, beyond the blob")
            _check(self.blob[cursor + size:end] == bytes(end - cursor - size), "T2",
                   f"table {t}: padding not zero")
            cursor = end
        _check(cursor == self.total, "T2", f"table data ends at {cursor}, total is {self.total}")
        for t, e in enumerate(self.tables):
            if e.kind == TAB_INDEX_U32:
                e.entries = _table_data(self.blob, e.kind, e.len, e.data_off)
                for k, v in enumerate(e.entries):
                    _check(v < e.bound, "T3", f"table {t}: entry {k} = {v} >= bound {e.bound}")
        for t, e in enumerate(self.tables):
            if e.kind == TAB_INDEX_U32 and e.flags & TAB_PERM:
                self.cycle_walk(t, e.entries)

    @staticmethod
    def cycle_walk(t, p):
        """T4: entries < len (T3), so p is a permutation iff every walk returns to its start
        without stepping on an element visited before. Each step marks a new element: O(len)."""
        visited = bytearray(len(p))
        for start in range(len(p)):
            if visited[start]:
                continue  # already on an earlier cycle
            j = start
            while True:
                _check(not visited[j], "T4", f"table {t}: not a permutation ({j} reached twice)")
                visited[j] = 1
                j = p[j]
                if j == start:
                    break

    # -- O1..F1 --------------------------------------------------------------------------------
    def check_ops(self):
        parsed = [_unpack_op(self.blob, self.off_ops + OP_RECORD_SIZE * k)
                  for k in range(self.no)]
        self.ops = [p[0] for p in parsed]
        for k, (op, op_ok, slot_ok) in enumerate(parsed):
            self.o1(k, op, op_ok, slot_ok)
        self.schemas = [schema(op.opcode, op.radix, op.op_flags) for op in self.ops]
        self.fps = [self.footprint(k) for k in range(self.no)]
        for k in range(self.no):
            self.o2(k)
        self.his = [self.o3(k) for k in range(self.no)]
        for k, op in enumerate(self.ops):
            for name, s in (("DST", op.dst), ("SRC", op.src)):
                if s.kind == SLOT_INDEXED:
                    length, bound = self.bufs[s.target].len, self.tables[s.index].bound
                    _check(length >= bound, "O4",
                           f"op {k} {name}: buffer {s.target} len {length} < bound {bound}")
        self.extents = [self.d1(k) for k in range(self.no)]
        for k, op in enumerate(self.ops):
            d, extent = op.dst, self.extents[k]
            if d.kind == SLOT_INDEXED:
                e = self.tables[d.index]
                _check(e.flags & TAB_PERM, "D2", f"op {k}: INDEXED DST, table {d.index} not PERM")
                _check(d.off == 0 and extent == e.len, "D2", f"op {k}: INDEXED DST covers "
                       f"[{d.off}, {d.off + extent}) of a PERM table of len {e.len}")
        for k, op in enumerate(self.ops):
            _check(op.dst.target != IN_ID, "D3", f"op {k}: DST is IN")
            if self.in_place:  # the shared memory is named buffer 1 only
                _check(op.src.kind == SLOT_NONE or op.src.target != IN_ID, "D3",
                       f"op {k}: IN_PLACE plan, SRC names buffer 0")
                _check(self.schemas[k][3] != AUX_BUFFER or op.aux.target != IN_ID, "D3",
                       f"op {k}: IN_PLACE plan, AUX names buffer 0")
        for k in range(self.no):
            self.a1(k)
        for k in range(self.no):
            self.a2(k)
        out_written = self.i1()
        work = 0
        for k, op in enumerate(self.ops):
            invocations = 1
            for c in op.counts:
                invocations = _mul64(invocations, c, "W1", f"op {k} counts")
            per = invocation_steps(op.opcode, op.radix, op.op_flags)  # r^2 for GENERIC
            work = _add64(work, _mul64(invocations, per, "W1", f"op {k} work"), "W1", "W(P)")
        _check(work <= W_MAX, "W1", f"W(P) = {work} > 2^34")
        _check(out_written.covers(0, self.n), "F1",
               f"OUT written set {out_written.iv} does not cover [0, {self.n})")

    def footprint(self, k):
        op, sh = self.ops[k], self.schemas[k]
        fp = self.footprints.get((op.opcode, op.radix, op.op_flags))
        if fp is None:
            return tuple(tuple(range(e)) for e in sh[:3])
        fp = tuple(tuple(sorted(set(offsets))) for offsets in fp)
        if [len(o) for o in fp] != list(sh[:3]) or any(o and o[0] < 0 for o in fp):
            raise ValueError(f"footprint for {(op.opcode, op.radix, op.op_flags)} does not match "
                             f"section 3's element counts {sh[:3]}")
        return fp

    def o1(self, k, op, op_ok, slot_ok):
        _check(op.opcode in OPCODE_NAMES, "O1", f"op {k}: unknown opcode {op.opcode}")
        sh = schema(op.opcode, op.radix, op.op_flags)
        _check(sh is not None, "O1", f"op {k}: radix {op.radix} / op_flags {op.op_flags} invalid "
                                     f"for {OPCODE_NAMES[op.opcode]}")
        _check(op.ndims <= NDIMS_MAX, "O1", f"op {k}: ndims {op.ndims}")
        _check(op_ok, "O1", f"op {k}: reserved bytes not zero")
        slots = (op.dst, op.src, op.aux)
        for d in range(NDIMS_MAX):
            if d < op.ndims:  # ambiguity 5
                _check(op.counts[d] >= 2, "O1", f"op {k}: dimension {d} < ndims has count "
                                                f"{op.counts[d]}")
            else:
                _check(op.counts[d] == 1 and not any(s.strides[d] for s in slots), "O1",
                       f"op {k}: dimension {d} >= ndims needs count 1 and stride 0")
        _check(all(c <= FIELD_MAX for c in op.counts), "O1", f"op {k}: a count above 2^28")
        for name, s, ok, e in zip(SLOT_NAMES, slots, slot_ok, sh[:3]):
            _check(s.inner <= FIELD_MAX and all(x <= FIELD_MAX for x in s.strides), "O1",
                   f"op {k} {name}: a stride or inner above 2^28")
            _check(ok, "O1", f"op {k} {name}: reserved fields not zero")
            _check(s.kind != SLOT_NONE or s == Slot(), "O1", f"op {k} {name}: NONE slot not zero")
            _check(s.kind == SLOT_INDEXED or s.index == 0, "O1",
                   f"op {k} {name}: index {s.index} in a non-INDEXED slot")
            _check(e != 1 or s.inner == 0, "O1", f"op {k} {name}: inner {s.inner} in a "
                                                 f"one-element slot")

    def o2(self, k):
        op = self.ops[k]
        _, e_src, _, aux_kind = self.schemas[k]
        self.buffer_slot(k, "DST", op.dst)
        if e_src:
            self.buffer_slot(k, "SRC", op.src)
        else:
            _check(op.src.kind == SLOT_NONE, "O2", f"op {k} SRC: must be NONE")
        a = op.aux
        if aux_kind == AUX_NO:
            _check(a.kind == SLOT_NONE, "O2", f"op {k} AUX: must be NONE")
            return
        _check(a.kind == SLOT_AFFINE, "O2", f"op {k} AUX: kind {a.kind}, must be AFFINE")
        if aux_kind == AUX_TABLE:
            _check(a.target < self.nt and self.tables[a.target].kind == TAB_COMPLEX, "O2",
                   f"op {k} AUX: target {a.target} is not a COMPLEX table")
            _check(not op.op_flags & DFT_GENERIC or not any(a.strides), "O2",
                   f"op {k} AUX: generic DFT roots need strides 0")
        else:
            _check(a.target < self.nb, "O2", f"op {k} AUX: target {a.target} is not a buffer")

    def buffer_slot(self, k, name, s):
        _check(s.kind in (SLOT_AFFINE, SLOT_INDEXED), "O2",
               f"op {k} {name}: kind {s.kind}, must be AFFINE or INDEXED")
        _check(s.target < self.nb, "O2", f"op {k} {name}: target {s.target} is not a buffer")
        if s.kind == SLOT_INDEXED:
            _check(s.index < self.nt and self.tables[s.index].kind == TAB_INDEX_U32, "O2",
                   f"op {k} {name}: index {s.index} is not an INDEX_U32 table")

    def o3(self, k):
        """Max-corner bounds. Returns each slot's largest address, for the hulls later."""
        op, his = self.ops[k], {}
        for name, s, offs in zip(SLOT_NAMES, (op.dst, op.src, op.aux), self.fps[k]):
            if s.kind == SLOT_NONE:
                continue
            what = f"op {k} {name} max corner"
            hi = s.off
            for d in range(NDIMS_MAX):  # counts >= 1 after O1, so count - 1 never underflows
                hi = _add64(hi, _mul64(op.counts[d] - 1, s.strides[d], "O3", what), "O3", what)
            hi = _add64(hi, _mul64(offs[-1], s.inner, "O3", what), "O3", what)
            if s.kind == SLOT_INDEXED:
                limit = self.tables[s.index].len
            elif name == "AUX" and self.schemas[k][3] == AUX_TABLE:
                limit = self.tables[s.target].len
            else:
                limit = self.bufs[s.target].len
            _check(hi < limit, "O3", f"op {k} {name}: largest address {hi} >= length {limit}")
            his[name] = hi
        return his

    def d1(self, k):
        """Dense tiling of DST (ambiguity 7). Returns the number of addresses it writes."""
        op, offs = self.ops[k], self.fps[k][0]
        s, e = op.dst, len(offs)
        _check(offs == tuple(range(e)), "D1", f"op {k}: DST footprint {offs} is not 0..{e - 1}")
        pairs = [(s.strides[d], op.counts[d]) for d in range(NDIMS_MAX) if op.counts[d] > 1]
        if e > 1:
            pairs.append((s.inner, e))
        pairs.sort()
        if not pairs:
            return 1  # one element per op: a tiling of one element
        _check(pairs[0][0] == 1, "D1", f"op {k}: smallest DST stride is {pairs[0][0]}, not 1")
        for (s0, c0), (s1, _) in zip(pairs, pairs[1:]):
            _check(s1 != s0, "D1", f"op {k}: two DST strides equal {s0}")
            _check(s1 == _mul64(s0, c0, "D1", f"op {k} DST tiling"), "D1",
                   f"op {k}: DST stride {s1} after ({s0}, {c0}), want {s0 * c0}")
        return _mul64(pairs[-1][0], pairs[-1][1], "D1", f"op {k} DST extent")

    @staticmethod
    def same_memory(a, b):
        return a == b  # with IN_PLACE no slot names buffer 0 (D3), so ids are memories

    def hull(self, k, name, s):
        """The inclusive [lo, hi] range of its target buffer that a buffer slot may touch."""
        if s.kind == SLOT_INDEXED:
            return 0, self.tables[s.index].bound - 1
        offs = self.fps[k][SLOT_NAMES.index(name)]
        return s.off + offs[0] * s.inner, self.his[k][name]

    def a1(self, k):
        op = self.ops[k]
        if op.src.kind == SLOT_NONE or not self.same_memory(op.dst.target, op.src.target):
            return
        if op.dst == op.src:  # all fields equal (reserved bytes are zero after O1): ambiguity 8
            return  # an in-place op
        dst, src = self.hull(k, "DST", op.dst), self.hull(k, "SRC", op.src)
        _check(not _overlap(dst, src), "A1", f"op {k}: DST {dst} and SRC {src} overlap")

    def a2(self, k):
        op = self.ops[k]
        if self.schemas[k][3] != AUX_BUFFER or not self.same_memory(op.dst.target, op.aux.target):
            return
        dst, aux = self.hull(k, "DST", op.dst), self.hull(k, "AUX", op.aux)
        _check(not _overlap(dst, aux), "A2", f"op {k}: AUX {aux} aliases DST {dst}")

    def i1(self):
        """Definite initialisation. Returns OUT's written set for F1 (ambiguity 11)."""
        written = {b: _Written() for b in range(self.nb)}
        written[OUT_ID if self.in_place else IN_ID].add(0, self.n)  # the caller's input
        out_written = _Written()
        for k, op in enumerate(self.ops):
            reads = [("SRC", op.src)] if op.src.kind != SLOT_NONE else []
            if self.schemas[k][3] == AUX_BUFFER:
                reads.append(("AUX", op.aux))
            for name, s in reads:
                lo, hi = self.hull(k, name, s)
                have = written[s.target]
                _check(have.covers(lo, hi + 1), "I1", f"op {k} {name}: reads [{lo}, {hi + 1}) "
                       f"of buffer {s.target}, written set is {have.iv}")
            lo, hi = self.hull(k, "DST", op.dst)  # D1 and D2 make the hull the exact write set
            written[op.dst.target].add(lo, hi + 1)
            if op.dst.target == OUT_ID:
                out_written.add(lo, hi + 1)
        return out_written


def verify(blob, footprints=None):
    """Run the rules of section 6 in order. Returns ('OK', '') or (rule, detail) for the first
    rule that fails."""
    blob = bytes(blob)  # one copy, then only the copy is read (as fcp_load does)
    try:
        _Verifier(blob, footprints).run()
    except _Fail as f:
        return f.rule, f.detail
    return "OK", ""


def invocation_steps(opcode, radix, op_flags):
    """The element-steps of one invocation of a valid op (section 5): r^2 for a GENERIC DFT,
    whose direct sum does r multiply-adds for each of its r outputs, and the larger of the DST
    and SRC element counts for every other op."""
    if opcode == OP_DFT and op_flags == DFT_GENERIC:
        return radix * radix
    e_dst, e_src, _, _ = schema(opcode, radix, op_flags)
    return max(e_dst, e_src)


def plan_work(plan):
    """W(P) of section 5 for a built or decoded plan: the sum over ops of the product of its
    counts times invocation_steps. Rule W1 sums the same terms (with the u64 checks), and it is
    what fcp_plan_work returns for the plan once it loads."""
    return sum(math.prod(op.counts) * invocation_steps(op.opcode, op.radix, op.op_flags)
               for op in plan.ops)


# ---------------------------------------------------------------------------------------------
# Executor (section 3)

def omega(n, m, inverse=False):
    """omega_n^m = exp(s * 2 pi i m / n), s = -1 forward and +1 inverse; m is reduced mod n."""
    s = 1 if inverse else -1
    return cmath.exp(complex(0, s * 2 * math.pi * (m % n) / n))


def _addresses(slot, inv, e):
    """The addresses q of the e elements a slot touches in invocation inv (section 2.4)."""
    base = slot.off + sum(i * st for i, st in zip(inv, slot.strides))
    return [base + j * slot.inner for j in range(e)]


def _compute(op, xs, a, fixed_roots):
    """One invocation: SRC values xs and AUX values a -> DST values."""
    if op.opcode == OP_DFT:
        r = op.radix
        if op.op_flags & DFT_TW_IN:
            xs = [xj * aj for xj, aj in zip(xs, a)]
        roots = a if op.op_flags & DFT_GENERIC else fixed_roots  # roots[m] = omega_r^m
        ys = [sum(xs[j] * roots[(j * k) % r] for j in range(r)) for k in range(r)]
        if op.op_flags & DFT_TW_OUT:
            ys = [yk * ak for yk, ak in zip(ys, a)]
        return ys
    if op.opcode == OP_CMUL:
        return [xs[0] * a[0]]
    if op.opcode == OP_COPY:
        return [xs[0]]
    if op.opcode == OP_ZERO:
        return [complex(0)]
    return [xs[0] + a[0]]  # ADDB


def execute(plan, x):
    """Run a plan on x (length n) and return OUT. The plan should have passed verify(); the
    executor still raises RuntimeError on an out-of-bounds address or a read of an element never
    written, so it double-checks O3 and I1 rather than returning garbage."""
    n = plan.n
    if len(x) != n:
        raise ValueError(f"x has {len(x)} elements, the plan has n = {n}")
    # One dict per memory region: an element never written is a missing key, and a large
    # declared work area costs only the elements actually touched.
    mem_in = {k: complex(v) for k, v in enumerate(x)}
    mem_out = mem_in if plan.in_place else {}
    work = {}
    # (memory, base element) of each buffer id: IN, OUT, then SCRATCH ranges of the work area.
    regions = [(mem_in, 0), (mem_out, 0)] + [(work, b.work_off) for b in plan.buffers[2:]]

    def locations(slot, inv, e):
        buf, (mem, base) = plan.buffers[slot.target], regions[slot.target]
        locs = []
        for q in _addresses(slot, inv, e):
            if slot.kind == SLOT_INDEXED:
                table = plan.tables[slot.index].data
                if q >= len(table):
                    raise RuntimeError(f"address {q} outside index table {slot.index}")
                elem = table[q]
            else:
                elem = q
            if elem >= buf.len:
                raise RuntimeError(f"element {elem} outside buffer {slot.target}")
            locs.append((mem, base + elem))
        return locs

    def load(loc):
        mem, key = loc
        if key not in mem:
            raise RuntimeError("read of an element never written")
        return mem[key]

    for op in plan.ops:
        e_dst, e_src, e_aux, aux_kind = schema(op.opcode, op.radix, op.op_flags)
        fixed = [omega(op.radix, m, plan.inverse) for m in range(op.radix)]
        for inv in itertools.product(*(range(c) for c in op.counts)):
            # Read everything first, then write: this is also the in-place semantics.
            xs = [load(loc) for loc in locations(op.src, inv, e_src)] if e_src else []
            if aux_kind == AUX_TABLE:
                data = plan.tables[op.aux.target].data
                a = []
                for q in _addresses(op.aux, inv, e_aux):
                    if q >= len(data):
                        raise RuntimeError(f"address {q} outside table {op.aux.target}")
                    a.append(data[q])
            elif aux_kind == AUX_BUFFER:
                a = [load(loc) for loc in locations(op.aux, inv, e_aux)]
            else:
                a = []
            for (mem, key), y in zip(locations(op.dst, inv, e_dst), _compute(op, xs, a, fixed)):
                mem[key] = y
    return [mem_out[k] for k in range(n)]


# ---------------------------------------------------------------------------------------------
# Helpers for lowerings

def dft_naive(x, inverse=False):
    """The unnormalised DFT, y_k = sum_j x_j omega_n^{jk}, with jk reduced mod n exactly."""
    n = len(x)
    w = [omega(n, m, inverse) for m in range(n)]
    return [sum(x[j] * w[(j * k) % n] for j in range(n)) for k in range(n)]


def rel_err(a, b):
    """||a - b||_2 / ||b||_2 (0 if both are zero, inf if only b is)."""
    num = math.sqrt(sum(abs(u - v) ** 2 for u, v in zip(a, b, strict=True)))
    den = math.sqrt(sum(abs(v) ** 2 for v in b))
    if den == 0:
        return 0.0 if num == 0 else math.inf
    return num / den


def aff(target, off=0, inner=0, strides=()):
    """An AFFINE slot; strides has one entry per loop count given to Builder.op."""
    return Slot(SLOT_AFFINE, target, 0, off, inner, tuple(strides))


def idx(target, table, off=0, inner=0, strides=()):
    """An INDEXED slot: element table[q] of buffer `target`."""
    return Slot(SLOT_INDEXED, target, table, off, inner, tuple(strides))


class Builder:
    """Allocates scratch buffers and tables, appends ops, and puts each op in canonical form:
    loops with count 1 are dropped (invocation order is irrelevant under A1, so this changes
    nothing), and inner is zeroed in one-element slots."""

    def __init__(self, n, inverse=False, in_place=False):
        self.n = n
        self.inverse = inverse
        self.flags = (FLAG_INVERSE if inverse else 0) | (FLAG_IN_PLACE if in_place else 0)
        self.buffers = [Buffer(BUF_IN, n), Buffer(BUF_OUT, n)]
        self.tables, self.ops, self.work_elems = [], [], 0

    def scratch(self, length):
        """A new SCRATCH buffer after the previous ones in the work area; returns its id."""
        if len(self.buffers) >= BUFFERS_MAX or length < 1:
            raise ValueError("too many buffers, or an empty one")
        self.buffers.append(Buffer(BUF_SCRATCH, length, self.work_elems))
        self.work_elems += length
        return len(self.buffers) - 1

    def complex_table(self, values):
        self.tables.append(Table(TAB_COMPLEX, 0, 0, [complex(v) for v in values]))
        return len(self.tables) - 1

    def index_table(self, entries, bound=None, perm=False):
        """An INDEX_U32 table; a PERM table has bound == len, otherwise bound defaults to
        max + 1."""
        entries = [int(e) for e in entries]
        if perm:
            bound = len(entries)
        elif bound is None:
            bound = max(entries) + 1
        self.tables.append(Table(TAB_INDEX_U32, TAB_PERM if perm else 0, bound, entries))
        return len(self.tables) - 1

    def roots(self, r):
        """The r roots of unity of the plan's direction, for a generic DFT."""
        return self.complex_table([omega(r, m, self.inverse) for m in range(r)])

    def op(self, opcode, radix=1, op_flags=0, counts=(), dst=None, src=None, aux=None):
        sh = schema(opcode, radix, op_flags)
        if sh is None:
            raise ValueError(f"opcode {opcode} radix {radix} op_flags {op_flags} is invalid")
        counts = [int(c) for c in counts]
        if any(c < 1 for c in counts):
            raise ValueError("a loop count of 0")
        keep = [d for d, c in enumerate(counts) if c > 1]
        if len(keep) > NDIMS_MAX:
            raise ValueError("more than 4 loops with count > 1")
        pad = NDIMS_MAX - len(keep)

        def canonical(s, e):
            if s is None or s.kind == SLOT_NONE:
                return Slot()
            if len(s.strides) != len(counts):
                raise ValueError("a slot needs one stride per loop count")
            strides = tuple(s.strides[d] for d in keep) + (0,) * pad
            return Slot(s.kind, s.target, s.index, s.off, 0 if e == 1 else s.inner, strides)

        op = Op(opcode, radix, op_flags, len(keep), tuple(counts[d] for d in keep) + (1,) * pad,
                canonical(dst, sh[0]), canonical(src, sh[1]), canonical(aux, sh[2]))
        self.ops.append(op)
        return op

    def dft(self, r, dst, src, counts=(), tw=None, twiddles=None):
        """A fixed-radix DFT; tw is None, 'in' (TW_IN) or 'out' (TW_OUT) with a twiddles slot."""
        flags = {None: 0, "in": DFT_TW_IN, "out": DFT_TW_OUT}[tw]
        return self.op(OP_DFT, r, flags, counts, dst, src, twiddles)

    def generic_dft(self, r, dst, src, roots, counts=()):
        """A generic DFT; roots is a table id from Builder.roots(r)."""
        return self.op(OP_DFT, r, DFT_GENERIC, counts, dst, src,
                       aff(roots, 0, 1, [0] * len(counts)))

    def cmul(self, dst, src, aux, counts=()):
        return self.op(OP_CMUL, 1, 0, counts, dst, src, aux)

    def copy(self, dst, src, counts=()):
        return self.op(OP_COPY, 1, 0, counts, dst, src)

    def zero(self, dst, counts=()):
        return self.op(OP_ZERO, 1, 0, counts, dst)

    def addb(self, dst, src, aux, counts=()):
        return self.op(OP_ADDB, 1, 0, counts, dst, src, aux)

    def build(self):
        return Plan(self.n, self.flags, self.work_elems, list(self.buffers), list(self.tables),
                    list(self.ops))

    def blob(self):
        return encode(self.build())


# ---------------------------------------------------------------------------------------------
# Self-test

def _vec(n):
    return [complex(math.sin(1.0 + 2.3 * j), math.cos(0.5 + 1.7 * j * j)) for j in range(n)]


def _patch(blob, at, fmt, *values):
    b = bytearray(blob)
    struct.pack_into(fmt, b, at, *values)
    return bytes(b)


def _dft_plan(n, r, inverse=False):
    """The minimal plan: one DFT of radix r, IN -> OUT."""
    b = Builder(n, inverse=inverse)
    b.dft(r, dst=aff(OUT_ID, inner=1), src=aff(IN_ID, inner=1))
    return b


def _ct_plan(kind, in_place=False):
    """n = 6 = 2 * 3 Cooley-Tukey through a scratch buffer: 'dit' (TW_IN) or 'dif' (TW_OUT)."""
    b = Builder(6, in_place=in_place)
    src = OUT_ID if in_place else IN_ID  # with IN_PLACE the input is buffer 1
    s = b.scratch(6)
    if kind == "dit":  # x[2m + r]: 3-point DFTs over m into S[3r + k1], then 2-point over r
        tw = b.complex_table([omega(6, r * k1) for k1 in range(3) for r in range(2)])
        b.dft(3, dst=aff(s, inner=1, strides=[3]), src=aff(src, inner=2, strides=[1]),
              counts=[2])
        b.dft(2, dst=aff(OUT_ID, inner=3, strides=[1]), src=aff(s, inner=3, strides=[1]),
              counts=[3], tw="in", twiddles=aff(tw, inner=1, strides=[2]))
    else:  # x[m + 3r]: 2-point DFTs over r into S[2m + k2] times w6^(m k2), then 3-point over m
        tw = b.complex_table([omega(6, m * k2) for m in range(3) for k2 in range(2)])
        b.dft(2, dst=aff(s, inner=1, strides=[2]), src=aff(src, inner=3, strides=[1]),
              counts=[3], tw="out", twiddles=aff(tw, inner=1, strides=[2]))
        b.dft(3, dst=aff(OUT_ID, inner=2, strides=[1]), src=aff(s, inner=2, strides=[1]),
              counts=[2])
    return b


def _ct_plan_reading_in_first():
    """The n = 6 DIT plan with IN_PLACE but its first op reading buffer 0 (D3 rejects it)."""
    b = _ct_plan("dit", True)
    first = b.ops[0]
    b.ops[0] = Op(first.opcode, first.radix, first.op_flags, first.ndims, first.counts,
                  first.dst, Slot(first.src.kind, IN_ID, first.src.index, first.src.off,
                                  first.src.inner, first.src.strides), first.aux)
    return b.blob()


def _selftest():
    results = []

    def report(name, ok, info):
        results.append(ok)
        print(f"{'PASS' if ok else 'FAIL'}  {name}: {info}")

    def valid(name, builder, expected):
        blob = builder.blob()
        status, detail = verify(blob)
        if status != "OK":
            return report(name, False, f"verify -> {status} ({detail})")
        plan = decode(blob)
        x = _vec(builder.n)
        err = rel_err(execute(plan, x), expected(x))
        same = encode(plan) == blob
        report(name, err <= 1e-13 and same,
               f"verify OK, rel err {err:.1e}, encode(decode(blob)) "
               f"{'== blob' if same else '!= blob'}")

    def expect(rule, name, blob):
        status, detail = verify(blob)
        report(f"{rule:<3} {name}", status == rule, f"verify -> {status} ({detail})")

    # The executor and dft_naive share omega(), so pin the sign convention independently:
    # forward DFT of the unit impulse at 1 is omega_4^k = (-i)^k.
    err = rel_err(dft_naive([0, 1, 0, 0]), [1, -1j, -1, 1j])
    report("OK  dft_naive sign: forward DFT of e_1 (n=4) is (-i)^k", err <= 1e-15, f"err {err:.1e}")
    # Valid plans: verify == OK, execute matches the naive DFT, and encoding round-trips.
    valid("OK  n=4 DFT radix 4 IN->OUT", _dft_plan(4, 4), dft_naive)
    valid("OK  n=4 DFT radix 4, INVERSE", _dft_plan(4, 4, inverse=True),
          lambda x: dft_naive(x, inverse=True))
    b = Builder(4, in_place=True)
    b.dft(4, dst=aff(OUT_ID, inner=1), src=aff(OUT_ID, inner=1))
    valid("OK  n=4 IN_PLACE, one in-place DFT on buffer 1", b, dft_naive)
    valid("OK  n=6 DIT 3x2 with TW_IN via scratch", _ct_plan("dit"), dft_naive)
    valid("OK  n=6 DIT 3x2, IN_PLACE (buffer 1 throughout)", _ct_plan("dit", True), dft_naive)
    valid("OK  n=6 DIF 2x3 with TW_OUT via scratch", _ct_plan("dif"), dft_naive)
    b = Builder(5)
    b.generic_dft(5, dst=aff(OUT_ID, inner=1), src=aff(IN_ID, inner=1), roots=b.roots(5))
    valid("OK  n=5 generic DFT with AUX roots", b, dft_naive)
    b = Builder(4)
    s, p = b.scratch(4), b.index_table([2, 0, 3, 1], perm=True)
    b.copy(dst=idx(s, p, strides=[1]), src=aff(IN_ID, strides=[1]), counts=[4])
    b.dft(4, dst=aff(OUT_ID, inner=1), src=idx(s, p, inner=1))
    valid("OK  n=4 PERM scatter (INDEXED DST), gather (INDEXED SRC)", b, dft_naive)
    b = Builder(4)
    s, av = b.scratch(1), [complex(1 + k, 0.5 - k) for k in range(4)]
    a = b.complex_table(av)
    b.copy(dst=aff(s), src=aff(IN_ID, off=3))
    b.zero(dst=aff(OUT_ID, strides=[1]), counts=[4])
    b.addb(dst=aff(OUT_ID, strides=[1]), src=aff(OUT_ID, strides=[1]), aux=aff(s, strides=[0]),
           counts=[4])
    b.cmul(dst=aff(OUT_ID, strides=[1]), src=aff(OUT_ID, strides=[1]), aux=aff(a, strides=[1]),
           counts=[4])
    valid("OK  n=4 COPY, ZERO, in-place ADDB, in-place CMUL", b,
          lambda x: [x[3] * ak for ak in av])
    b = Builder(4)
    p = b.index_table([2, 0, 3, 1])
    b.addb(dst=aff(OUT_ID, strides=[1]), src=idx(IN_ID, p, strides=[1]),
           aux=aff(IN_ID, strides=[1]), counts=[4])
    valid("OK  n=4 ADDB, INDEXED SRC, AUX with stride 1", b,
          lambda x: [x[2] + x[0], x[0] + x[1], x[3] + x[2], x[1] + x[3]])
    worst, bad = 0.0, []
    cases = [(r, False) for r in FIXED_RADICES] + [(r, True) for r in range(2, RADIX_MAX + 1)]
    for inverse in (False, True):
        for r, generic in cases:
            b = Builder(r, inverse=inverse)
            if generic:
                b.generic_dft(r, aff(OUT_ID, inner=1), aff(IN_ID, inner=1), b.roots(r))
            else:
                b.dft(r, aff(OUT_ID, inner=1), aff(IN_ID, inner=1))
            if verify(b.blob())[0] != "OK":
                bad.append(r)
                continue
            x = _vec(r)
            worst = max(worst, rel_err(execute(b.build(), x), dft_naive(x, inverse)))
    report("OK  every fixed radix and generic 2..64, both directions",
           not bad and worst <= 1e-13, f"max rel err {worst:.1e}, rejected {bad}")

    # One blob per rule that breaks that rule and nothing checked before it. Offsets below are
    # those of the minimal plan: buffers at 64, tables at 96, the op at 96 + 24 * n_tables.
    base = _dft_plan(4, 4).blob()
    op0 = 96  # the first op of a plan with 2 buffers and no tables
    expect("H1", "bad magic", _patch(base, 0, "4s", b"FCP2"))
    expect("H1", "blob shorter than the header", base[:63])
    expect("H2", "total_size != blob length", _patch(base, 8, "<Q", len(base) + 8))
    expect("H2", "undefined header flag bit 2", _patch(base, 20, "<I", 4))
    expect("H3", "n = 2^28 + 1", _patch(base, 16, "<I", N_MAX + 1))
    expect("H4", "off_data not off_ops + 128 n_ops", _patch(base, 44, "<I", 232))
    expect("H4", "ops section beyond the blob (n_ops 2)",
           _patch(_patch(base, 30, "<H", 2), 44, "<I", 96 + 2 * OP_RECORD_SIZE))
    expect("B1", "OUT len != n", _patch(base, 64 + 16 + 4, "<I", 3))
    b = _dft_plan(4, 4)
    b.scratch(4)
    expect("S1", "SCRATCH [1, 5) beyond work_elems 4", _patch(b.blob(), 64 + 32 + 8, "<I", 1))
    b = _dft_plan(4, 4)
    b.scratch(4)
    b.scratch(4)
    expect("S2", "SCRATCH [0, 4) and [2, 6) overlap", _patch(b.blob(), 64 + 48 + 8, "<I", 2))
    b = _dft_plan(4, 4)
    b.complex_table([1, 2j])
    tab_blob, data0 = b.blob(), 96 + 24 + 128
    expect("T1", "COMPLEX table with flags 1", _patch(tab_blob, 96 + 1, "<B", 1))
    expect("T2", "table data_off not off_data", _patch(tab_blob, 96 + 16, "<Q", data0 + 8))
    b = _dft_plan(4, 4)
    b.index_table([0], bound=1)
    expect("T2", "INDEX_U32 padding not zero", _patch(b.blob(), data0 + 4, "<B", 0xFF))
    b = _dft_plan(4, 4)
    b.index_table([0, 1, 2, 3], bound=4)
    expect("T3", "INDEX_U32 entry 4 >= bound 4", _patch(b.blob(), data0 + 12, "<I", 4))
    b = _dft_plan(4, 4)
    b.index_table([0, 1, 2, 3], perm=True)
    expect("T4", "PERM [0, 1, 1, 3]", _patch(b.blob(), data0 + 8, "<I", 1))
    expect("O1", "DFT radix 6 without GENERIC", _patch(base, op0 + 1, "<B", 6))
    expect("O1", "count 1 below ndims (ambiguity 5)", _patch(base, op0 + 3, "<B", 1))
    expect("O1", "stride on a dimension >= ndims", _patch(base, op0 + 32 + 12, "<I", 1))
    # Only the opcode or the radix is wrong here: every slot is in bounds and in canonical form.
    b = Builder(1)
    b.copy(dst=aff(OUT_ID), src=aff(IN_ID))
    for r in (1, 2, RADIX_MAX):
        expect("O1", f"opcode 5, radix {r}", _patch(b.blob(), op0, "<BB", 5, r))
    b = Builder(1)
    b.addb(dst=aff(OUT_ID), src=aff(IN_ID), aux=aff(IN_ID))
    expect("O1", "ADDB with inner 1 on AUX", _patch(b.blob(), op0 + 96 + 8, "<I", 1))
    b = Builder(2)
    pad = (0,) * NDIMS_MAX
    b.ops.append(Op(OP_ADDB, 2, 0, 0, (1,) * NDIMS_MAX, aff(OUT_ID, inner=1, strides=pad),
                    aff(IN_ID, inner=1, strides=pad), aff(IN_ID, strides=pad)))
    expect("O1", "ADDB radix 2", b.blob())
    expect("O2", "DFT with a NONE SRC", _patch(base, op0 + 64, "32s", bytes(32)))
    expect("O3", "DST off 1: max corner 4 >= len 4", _patch(base, op0 + 32 + 4, "<I", 1))
    b = Builder(4)
    big = U64_MAX >> 32  # 2^32 - 1
    b.dft(4, dst=aff(OUT_ID, inner=1, strides=[0, 0]),
          src=aff(IN_ID, inner=1, strides=[big, big]), counts=[big, 4])
    expect("O1", "count and SRC stride 2^32 - 1 (a max corner of 2^64 + 2)", b.blob())
    b = Builder(4)
    b.dft(4, dst=aff(OUT_ID, inner=1), src=aff(IN_ID, inner=FIELD_MAX + 1))
    expect("O1", "SRC inner 2^28 + 1", b.blob())
    b = Builder(4)
    b.dft(4, dst=aff(OUT_ID, inner=1), src=aff(IN_ID, inner=FIELD_MAX))
    expect("O3", "SRC inner 2^28 passes O1, max corner 3 * 2^28 >= 4", b.blob())
    # Only the stride of ADDB's AUX breaks the rule, not its off: O3 here, A2 and I1 below.
    b = Builder(4)
    s = b.scratch(3)
    b.zero(dst=aff(s, strides=[1]), counts=[3])
    b.addb(dst=aff(OUT_ID, strides=[1]), src=aff(IN_ID, strides=[1]), aux=aff(s, strides=[1]),
           counts=[4])
    expect("O3", "ADDB AUX reads [0, 4) of a SCRATCH of 3", b.blob())
    b = Builder(4)
    t = b.index_table([0, 1, 2, 3], bound=8)
    b.dft(4, dst=aff(OUT_ID, inner=1), src=idx(IN_ID, t, inner=1))
    expect("O4", "INDEXED SRC: IN len 4 < bound 8", b.blob())
    b = Builder(4)
    b.dft(2, dst=aff(OUT_ID, inner=1, strides=[1]), src=aff(IN_ID, inner=2, strides=[1]),
          counts=[2])
    expect("D1", "DST pairs (1, 2), (1, 2): equal strides", b.blob())
    b = Builder(4)
    b.dft(2, dst=aff(OUT_ID, inner=2), src=aff(IN_ID, inner=1))
    expect("D1", "DST smallest stride 2", b.blob())
    b = Builder(4)
    t = b.index_table([0, 1, 2, 3], bound=4)
    b.dft(4, dst=idx(OUT_ID, t, inner=1), src=aff(IN_ID, inner=1))
    expect("D2", "INDEXED DST through a non-PERM table", b.blob())
    b = Builder(8)
    t = b.index_table(range(8), perm=True)
    b.dft(4, dst=idx(OUT_ID, t, inner=1), src=aff(IN_ID, inner=1))
    expect("D2", "INDEXED DST covers 4 of a PERM table of 8", b.blob())
    expect("D3", "DST is IN", _patch(base, op0 + 32 + 1, "<B", IN_ID))
    b = Builder(8)
    b.dft(4, dst=aff(OUT_ID, inner=1), src=aff(OUT_ID, off=2, inner=1))
    expect("A1", "DST [0, 3] and SRC [2, 5] in OUT", b.blob())
    b = Builder(4, in_place=True)
    b.dft(4, dst=aff(OUT_ID, inner=1), src=aff(IN_ID, inner=1))
    expect("D3", "IN_PLACE: SRC names buffer 0", b.blob())
    expect("D3", "IN_PLACE: the n=6 DIT plan reading buffer 0 first",
           _ct_plan_reading_in_first())
    b = Builder(4, in_place=True)
    s = b.scratch(1)
    b.copy(dst=aff(s), src=aff(OUT_ID))
    b.addb(dst=aff(OUT_ID, strides=[1]), src=aff(OUT_ID, strides=[1]), aux=aff(IN_ID, strides=[0]),
           counts=[4])
    expect("D3", "IN_PLACE: ADDB AUX names buffer 0", b.blob())
    b = Builder(4)
    b.addb(dst=aff(OUT_ID, strides=[1]), src=aff(IN_ID, strides=[1]), aux=aff(OUT_ID, strides=[0]),
           counts=[4])
    expect("A2", "ADDB AUX OUT[0] inside DST OUT[0..3]", b.blob())
    b = Builder(6)
    b.zero(dst=aff(OUT_ID, strides=[1]), counts=[6])
    b.addb(dst=aff(OUT_ID, off=3, strides=[1]), src=aff(IN_ID, strides=[1]),
           aux=aff(OUT_ID, strides=[2]), counts=[3])
    expect("A2", "ADDB AUX OUT[0, 2, 4], DST OUT[3..5]", b.blob())
    b = Builder(4)
    b.dft(4, dst=aff(OUT_ID, inner=1), src=aff(b.scratch(4), inner=1))
    expect("I1", "SRC is a SCRATCH never written", b.blob())
    b = Builder(4)
    s = b.scratch(4)
    b.zero(dst=aff(s, strides=[1]), counts=[2])
    b.addb(dst=aff(OUT_ID, strides=[1]), src=aff(IN_ID, strides=[1]), aux=aff(s, strides=[1]),
           counts=[4])
    expect("I1", "ADDB AUX reads [0, 4) of a SCRATCH written on [0, 2)", b.blob())
    # Written sets merge touching writes: [0, 2) then [2, 4) is [0, 4); [0, 2) then [3, 4) is not.
    for gap, rule in ((0, "OK"), (1, "I1")):
        b = Builder(4)
        s = b.scratch(4)
        b.copy(dst=aff(s, strides=[1]), src=aff(IN_ID, strides=[1]), counts=[2])
        b.copy(dst=aff(s, off=2 + gap, strides=[1]), src=aff(IN_ID, off=2 + gap, strides=[1]),
               counts=[2 - gap])
        b.dft(4, dst=aff(OUT_ID, inner=1), src=aff(s, inner=1))
        expect(rule, "SCRATCH written [0, 2) and [%d, 4), then read [0, 4)" % (2 + gap), b.blob())
    # With all buffers <= 2^12 elements, W(P) <= 4096 ops * 64 * 2^12 = 2^30 < 2^34 (each op's
    # prod(counts) * steps is at most 64 times its DST extent, GENERIC's r^2 included), so W1
    # needs a large buffer. A SCRATCH of 2^28 is only a descriptor here: verify never allocates it.
    # 64 ZERO ops over it are 2^34 element-steps.
    for extra, rule in ((True, "W1"), (False, "F1")):
        b = Builder(64)
        s = b.scratch(N_MAX)
        for _ in range(64):
            b.zero(dst=aff(s, strides=[1]), counts=[N_MAX])
        if extra:
            b.zero(dst=aff(OUT_ID, strides=[1]), counts=[64])
        expect(rule, "W(P) = 2^34 + 64" if extra else "W(P) = 2^34 passes W1, OUT unwritten",
               b.blob())
    # A GENERIC DFT is r^2 element-steps per invocation. D1 makes r * prod(counts) <= 2^28 for one
    # op, so r^2 * prod(counts) <= 2^34: op g (r = 64, 2^22 invocations, 2^34 steps) needs a
    # second op to pass the cap. At r per invocation the first two plans had W(P) <= 2^29 + 64.
    for generic_ops, zero_out, rule, what in (
            (2, True, "W1", "two GENERIC r=64 ops of 2^22, OUT zeroed: W(P) = 2^35 + 64"),
            (1, True, "W1", "one GENERIC r=64 op of 2^22, OUT zeroed: W(P) = 2^34 + 64"),
            (1, False, "F1", "one GENERIC r=64 op of 2^22: W(P) = 2^34, OUT unwritten")):
        b = Builder(64)
        s, t = b.scratch(N_MAX), b.roots(64)
        for _ in range(generic_ops):
            b.generic_dft(64, dst=aff(s, inner=1, strides=[64]),
                          src=aff(IN_ID, inner=1, strides=[0]), roots=t, counts=[1 << 22])
        if zero_out:
            b.zero(dst=aff(OUT_ID, strides=[1]), counts=[64])
        expect(rule, what, b.blob())
    b = Builder(12)
    s = b.scratch(12)
    b.generic_dft(3, dst=aff(s, inner=4, strides=[1]), src=aff(IN_ID, inner=4, strides=[1]),
                  roots=b.roots(3), counts=[4])
    b.dft(4, dst=aff(OUT_ID, inner=1, strides=[4]), src=aff(s, inner=1, strides=[4]), counts=[3])
    w = plan_work(b.build())
    report("OK  W(P) of GENERIC r=3 x 4 then radix 4 x 3 is 4*3^2 + 3*4 = 48",
           verify(b.blob())[0] == "OK" and w == 48, f"plan_work {w}")
    b = Builder(4)
    b.dft(2, dst=aff(OUT_ID, inner=1), src=aff(IN_ID, inner=1))
    expect("F1", "OUT written only on [0, 2)", b.blob())
    b = Builder(4, in_place=True)
    b.copy(dst=aff(b.scratch(4), strides=[1]), src=aff(OUT_ID, strides=[1]), counts=[4])
    expect("F1", "IN_PLACE plan that never writes OUT (ambiguity 11)", b.blob())

    ok = all(results)
    print(f"{'PASS' if ok else 'FAIL'}  {sum(results)}/{len(results)} checks")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(_selftest())
