#!/usr/bin/env python3
"""CBMC's proof that fcp_execute stays inside its arrays, with its controls.

For every op that the loader's checks accept, at every size the format allows, every element that
fcp_execute reads or writes lies in the buffer, table or stage block it belongs to, and no signed
overflow, undefined shift or division by zero happens. docs/guarantee.md says what that rests on.

The proof is in parts (proofs/cbmc/exec_harness.c and proofs/cbmc/codelet_harness.c say what each
one shows). A part runs real functions of the core, and some of the functions they call are replaced
by a stand-in, which asserts what the function needs and returns any value that another part proves
it can return. The parts are run on the core's own source, preprocessed as core/CMakeLists.txt
builds it, with four edits in a temporary copy. The tool checks that undoing each gives back the
file:
  - in CORNER and ROOTS, a product a * b of core/exec.c is written prove_product(a, b);
  - in TABLES, the table that T4 marks is named to the harness, by prove_data(t, ...);
  - in the codelets, an index i * S + k * J is written prove_index_y(i, S, k, J) (_x and _a for the
    other slots);
  - and only one codelet keeps its body, so that a run of another would be reported.

No count, stride, length or number of tables is bounded beyond the format's own limits. LOOPS and
CONTRACTS name every loop, with the line it must be: a loop that they do not know stops the tool.
  - A loop with a fixed bound is unrolled, and CBMC proves that the bound is enough.
  - A loop over invocations, elements or ops becomes one arbitrary iteration (goto-instrument
    --havoc-loops): everything the loop can change gets any value, then the body runs once if the
    loop's test holds. Nothing is assumed of the iterations before it, so the one stands for all.
  - The loops of load_tables and exec_generic need to know what the iterations before left. They
    have invariants, and lists of what they may change, and CBMC proves both.

Three kinds of run must each give the answer they expect:
  - the proof: no property fails;
  - the reach controls: the same with FCP_CBMC_REACH, where every place marked REACHED must be
    reported. So the assumptions can hold at once, and no part passes for want of a case;
  - the mutants (MUTANTS, CODELET_MUTANTS): one edit each of the core, in the temporary copy. CBMC
    must report the property that the mutant names. The text an edit replaces must occur exactly
    once, or the tool stops.

Products of two 28-bit fields, and a sum of five of them, are too much for a SAT solver, so PRODUCT and
CORNER go to z3, which reads 64-bit arithmetic as integers (INTEGER). The other parts go to CaDiCaL,
and TABLES and OPS go there a slice of their properties at a time (SLICES).

CC is the C compiler used to preprocess (default clang), CBMC, GOTO_CC, GOTO_INSTRUMENT and Z3 the
tools (default cbmc, goto-cc, goto-instrument, z3). A run takes at most 3 GB.

Usage: python3 -I tools/cbmc_exec.py [--jobs N] [--only proof|reach|mutants] [--part NAME]...
"""
import argparse
import concurrent.futures
import json
import os
import platform
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CORE = os.path.join(ROOT, "core")
PROOFS = os.path.join(ROOT, "proofs", "cbmc")
TOOLS = {"cc": os.environ.get("CC", "clang"), "cbmc": os.environ.get("CBMC", "cbmc"),
         "goto-cc": os.environ.get("GOTO_CC", "goto-cc"),
         "goto-instrument": os.environ.get("GOTO_INSTRUMENT", "goto-instrument"),
         "z3": os.environ.get("Z3", "z3")}

# What CBMC checks, besides the harness's assertions and the unwinding assertions. The codelets go
# without --pointer-overflow-check: each of their accesses is p[index] with an index that INDEX
# proves below a 32-bit length, so 8 * index cannot wrap, and the check doubles their time.
CODELET_CHECKS = ["--no-standard-checks", "--bounds-check", "--pointer-check", "--signed-overflow-check",
                  "--undefined-shift-check", "--div-by-zero-check"]
CHECKS = CODELET_CHECKS + ["--pointer-overflow-check"]
UNWIND = ["--unwind", "1", "--unwinding-assertions"]
LIMIT = 900  # seconds for one run of CBMC; the longest takes about 1 minute on the development Mac
MEMORY = "a memory error"
MEMORY_CLASSES = ("pointer_dereference", "array_bounds", "pointer_arithmetic")
NO_BODY = "no body for callee "  # a call of a codelet that was taken out

# z3 4.15.4's reading of bit-vectors as integers, with their bounds.
INTEGER = ["sat.smt=true", "tactic.default_tactic=smt", "sat.euf=true", "smt.bv.solver=2"]

# The parts of exec_harness.c: the stand-ins, and the solver if it is not CaDiCaL.
PARTS = {
    "PRODUCT": {"solver": "z3"},
    "PLAN": {"replace": {"load_le": "prove_le", "load_zero": "prove_zero"}},
    "TABLES": {"replace": {"load_le": "prove_le", "load_zero": "prove_zero"}},
    "OPS": {"replace": {"load_max_corner": "prove_max_corner", "load_decode_ops": "prove_decode_ops",
                        "load_sets_add": "prove_sets_add", "load_sets_covers": "prove_sets_covers",
                        "load_d1": "prove_d1"}},
    "CORNER": {"solver": "z3"},
    "SPANS": {},
    "ROOTS": {},
    "TOP": {"replace": {"exec_dft_affine": "prove_dft_affine", "exec_dft_staged": "prove_dft_staged",
                        "exec_elementwise": "prove_elementwise"}},
    "RUN": {"replace": {"exec_addr": "prove_addr", "exec_write_span": "prove_write_span",
                        "exec_read_span": "prove_read_span", "exec_table_span": "prove_table_span",
                        "exec_index_span": "prove_index_span", "exec_elem_r": "prove_elem_r",
                        "exec_elem_w": "prove_elem_w", "exec_generic": "prove_generic"}},
}
# class_of in exec_harness.c.
CLASSES = {1: "DFT, AFFINE", 2: "DFT, staged", 3: "CMUL", 4: "COPY", 5: "ZERO", 7: "ADDB"}

ANY = "any"  # one arbitrary iteration stands for the loop
PER_OP = r"k < pl->n_ops;"
# Every loop of the parts: its name to goto-instrument, its first line, and its bound (the iterations
# plus one), or ANY.
LOOPS = [
    (r"harness\.0", r"i < 3u;", 4),
    (r"harness\.0", r"d < FCP_MAX_DIMS;", 5),
    (r"any_terms\.0", r"k < FCP_CORNER_TERMS;", 6),
    (r"plan_(ok|kept)\.0", r"b < FCP_MAX_BUFFERS;", 17),
    (r"plan_(ok|kept)\.1", r"t < FCP_MAX_TABLES;", 65),
    (r"load_corner_u64\.0", r"^FCP_DEFINE_CORNER\(", 6),
    (r"load_max_corner\.0", r"d < FCP_MAX_DIMS;", 5),
    (r"load_le\.0", r"k > 0;", 5),  # the four bytes of an entry, in SPANS
    (r"load_buffers\.[0123]", r"[ij] < pl->n_buffers;", 17),
    (r"load_ops\.([0135-9]|10|12|14|15)", r"k < no;", 3),  # two ops
    (r"load_ops\.2", r"i < 3u;", 4),
    (r"load_ops\.(4|11)", r"i < 2u;", 3),
    (r"load_ops\.13", r"d < FCP_MAX_DIMS;", 5),
    (r"load_o1\.[24]", r"i < 3u;", 4),
    (r"(load_o1\.[013]|load_o2\.0|load_slot_is_zero\.0|load_slot_equal\.0)", r"d < FCP_MAX_DIMS;", 5),
    (r"fcp_execute\.0", r"k < 6u;", 7),
    (r"fcp_execute\.1", r"b < 6u;", 7),
    (r"fcp_execute\.2", r"a < 6u;", 7),
    (r"exec_(dft_affine|dft_staged|elementwise)\.\d", r"iv\.i\[\d\] < op->counts\[\d\];", ANY),
    (r"exec_dft_staged\.[01]", r"[jk] < r;", ANY),
]

# The loops that need to know what the iterations before left: what holds before each iteration, what
# one may change (CBMC checks both), and the names in them. TABLES's harness has one_table,
# other_table and one_entry, which are any.
def is_table(t):
    return "((D.kind == 1 || D.kind == 2) && D.len >= 1)".replace("D", "pl->tables[%s]" % t)


def end_of(t):
    return "(D.data + (D.kind == 1 ? 16 : 4) * (unsigned long)D.len)".replace("D", "pl->tables[%s]" % t)


def passed(t):  # by T2, whose cursor is past the table
    return "(T >= t || (D.data % 8 == 0 && D.data <= cursor && END <= cursor))".replace(
        "END", end_of(t)).replace("D", "pl->tables[T]").replace("T", t)


def apart(a, b):  # two tables that T2 has passed
    return "(%s >= %s || %s >= t || %s <= pl->tables[%s].data)" % (a, b, b, end_of(a), b)


# T3 of one entry, if entry_at is the place of table one_table's entry one_entry; the second is without
# T4's mark, in bit 31.
ENTRY = ("(one_table >= pl->n_tables || pl->tables[one_table].kind != 2 || "
         "one_entry >= pl->tables[one_table].len || "
         "entry_at != pl->tables[one_table].data + 4 * (unsigned long)one_entry || %s)")
BELOW = ENTRY % "*the_entry < pl->tables[one_table].bound"
MARKED = ENTRY % "(*the_entry & 0x7fffffff) < pl->tables[one_table].bound"
OOB = "c->oob"
BYTES = "__CPROVER_object_whole(pl->arena)"
GHOSTS = ("one_table", "other_table", "one_entry", "entry_at", "the_entry")
CONTRACTS = {
    "ROOTS": {"exec_generic": [
        ("0", r"j < r;", "j <= r && m < r", "j, m, sr, si",
         {"j": "1::1::1::1::j", "m": "1::1::1::m", "sr": "1::1::1::sr", "si": "1::1::1::si", "r": "r"}),
        ("1", r"k < r;", "k <= r",
         "k, __CPROVER_object_whole(bk->re), __CPROVER_object_whole(bk->im)",
         {"k": "1::1::k", "r": "r", "bk": "bk"}),
    ]},
    "TABLES": {"load_tables": [
        ("0", r"t < pl->n_tables;",
         "t <= pl->n_tables && (one_table >= t || %s) && (other_table >= t || %s)" % (
             is_table("one_table"), is_table("other_table")),
         "t, pl->tables, " + OOB, {"t": "1::1::t"}),
        ("1", r"t < pl->n_tables;",
         "t <= pl->n_tables && cursor % 8 == 0 && (t == 0 || cursor <= pl->blob_len) && " + " && ".join(
             (passed("one_table"), passed("other_table"), apart("one_table", "other_table"),
              apart("other_table", "one_table"))),
         "t, cursor, " + OOB, {"t": "1::2::t", "cursor": "1::cursor"}),
        ("2", r"k < e->len;", "one_table != t || one_entry >= k || " + BELOW, "k, " + OOB,
         {"k": "1::4::1::2::k", "t": "1::4::t"}),
        ("3", r"t < pl->n_tables;", "one_table >= t || " + BELOW, "t, " + OOB, {"t": "1::4::t"}),
        ("4", r"k < e->len && ok;", "%s && (one_table == t || %s)" % (MARKED, BELOW),
         "k, ok, %s, %s" % (OOB, BYTES), {"k": "1::6::1::2::k", "ok": "1::6::1::ok", "t": "1::6::t"}),
        ("5", r"k < e->len;", "%s && (one_table == t ? (one_entry >= k || %s) : %s)" % (
            MARKED, ENTRY % "*the_entry < 0x80000000", BELOW), "k, " + BYTES,
         {"k": "1::6::1::3::k", "t": "1::6::t"}),
        ("6", r"t < pl->n_tables;", BELOW, "t, %s, %s" % (OOB, BYTES), {"t": "1::6::t"}),
    ]},
}

# These parts are solved a slice of their properties at a time: all at once TABLES takes many minutes,
# and OPS over 4 GB.
SLICES = {"TABLES": ("T1 and T2", "T3", "T4, its invariants", "T4, the rest", "the rest"),
          "OPS": ("what it leaves alone", "the rest")}
TABLE_LOOP = "for (uint32_t t = 0; t < pl->n_tables; ++t) {"
OPS_KEPT = "the plan and its ops are as they were"


def slice_of(part, p, starts):
    """The slice of a property. starts: the lines of load_tables's four loops over the tables."""
    if part == "OPS":
        return SLICES[part][p["description"] != OPS_KEPT]
    where = p["sourceLocation"]
    if where.get("function") != "load_tables":
        return "the rest"
    rule = sum(int(where["line"]) >= s for s in starts)
    if rule < 4:
        return "T3" if rule == 3 else "T1 and T2"
    return "T4, its invariants" if "invariant" in p["description"] else "T4, the rest"


# What each reach control must find.
REACH = {
    "PRODUCT": ["the end"], "PLAN": ["a plan that passes H1 to S2"], "TABLES": ["an index entry"],
    "OPS": ["an op that passes"],
    "CORNER": ["an address"], "SPANS": ["a COMPLEX table", "an INDEX_U32 table"], "ROOTS": ["the end"],
    "TOP": ["an op runs"], "INDEX": ["an index"],
    "RUN 1": ["a codelet", "the op has run"],
    "RUN 2": ["a GENERIC DFT", "a staged codelet", "the op has run"],
    "RUN 3": ["the op has run"], "RUN 4": ["the op has run"], "RUN 5": ["the op has run"],
    "RUN 7": ["the op has run"],
}

# One edit each: (what, part, class, file, text, replacement, the property CBMC must find failing, and in
# TABLES its slice).
KEPT = "Check that loop invariant is preserved"  # CONTRACTS
MUTANTS = [
    ("H3 lets work_elems be anything", "PLAN", 0, "load.c",
     "work > FCP_MAX_N || nb < 2u", "nb < 2u", "a plan that passes H1 to S2 meets limits_ok"),
    ("S1 forgets the buffer's length", "PLAN", 0, "load.c",
     "if ((uint64_t)b->work_off + b->len > pl->work_elems) {", "if (b->work_off > pl->work_elems) {",
     "each buffer meets buffer_ok"),
    ("H4 forgets the ops", "PLAN", 0, "load.c",
     "want += (uint64_t)FCP_OP_BYTES * no;", "want += no;", "the arena has room for the ops"),
    ("the header moves the op records", "PLAN", 0, "load.c",
     "    pl->n_ops = no;\n", "    pl->n_ops = no;\n    pl->ops_off = off_data;\n",
     "the arena's layout is as it was"),
    ("T2 lets the data pass the blob's end", "TABLES", 0, "load.c",
     "&end) || end > pl->blob_len) {", "&end)) {", KEPT, "T1 and T2"),
    ("T3 lets an entry be the bound", "TABLES", 0, "load.c",
     "if (load_u32(c, e->data + 4u * k) >= e->bound) {", "if (load_u32(c, e->data + 4u * k) > e->bound) {",
     KEPT, "T3"),
    ("T4 leaves its marks", "TABLES", 0, "load.c",
     "base[4u * k + 3u] & 0x7Fu", "base[4u * k + 3u] & 0xFFu", KEPT, "T4, its invariants"),
    ("the tables move the op records", "TABLES", 0, "load.c",
     "    if (cursor != pl->blob_len) {\n", "    pl->ops_off = cursor;\n    if (cursor != pl->blob_len) {\n",
     "the arena's layout is as it was, with room for the ops", "the rest"),
    ("O2 lets an INDEXED slot name a COMPLEX table", "OPS", 0, "load.c",
     "return s->index < pl->n_tables && pl->tables[s->index].kind == FCP_TAB_INDEX_U32;",
     "return s->index < pl->n_tables;", "an op that passes O1 to D3 meets op_ok"),
    ("O3 lets a corner be the length", "OPS", 0, "load.c",
     "if (bad || hi >= load_slot_limit(pl, slots[i], is_table)) {",
     "if (bad || hi > load_slot_limit(pl, slots[i], is_table)) {",
     "an op that passes O1 to D3 meets op_ok"),
    ("W(P) lands in the plan's length", "OPS", 0, "load.c",
     "    pl->work = work;\n", "    pl->n = (uint32_t)work;\n", OPS_KEPT),
    ("the corner leaves out the last element", "CORNER", 0, "load.c",
     "count[FCP_MAX_DIMS] = e;", "count[FCP_MAX_DIMS] = 1;", "a term of the corner"),
    ("an address uses another dimension's stride", "CORNER", 0, "exec.c",
     "prove_product(v->i[3], s->strides[3])", "prove_product(v->i[3], s->strides[2])",
     "a term of an address, at most the corner's"),
    ("a table's im starts one element late", "SPANS", 0, "exec.c",
     ".re = re, .im = re + e->len};", ".re = re, .im = re + e->len + 1u};",
     "a COMPLEX table's arrays are its data"),
    ("an INDEXED DST takes the table's first entry", "SPANS", 0, "exec.c",
     "return w->indexed ? w->ix.v[q] : q;", "return w->indexed ? w->ix.v[0] : q;",
     "an INDEXED element is the table's entry"),
    ("an AFFINE SRC is read one element late", "SPANS", 0, "exec.c",
     "return r->indexed ? r->ix.v[q] : q;", "return r->indexed ? r->ix.v[q] : q + 1u;",
     "an AFFINE element is at its address"),
    ("an AFFINE DST is written one element late", "SPANS", 0, "exec.c",
     "return w->indexed ? w->ix.v[q] : q;", "return w->indexed ? w->ix.v[q] : q + 1u;",
     "an AFFINE element is at its address"),
    ("the root's index reaches r", "ROOTS", 0, "exec.c", "if (m >= r) {", "if (m > r) {", KEPT),
    ("the stage blocks are not asked for", "TOP", 0, "exec.c",
     "work_elems < pl->exec_work_elems", "work_elems < pl->work_elems",
     "only a loaded plan with its own lengths runs"),
    ("a NULL array is let through", "TOP", 0, "exec.c",
     "if (in_re == NULL || in_im == NULL || out_re", "if (in_re == NULL || out_re",
     "no array that an op runs on is NULL"),
    ("an array may be aligned to 4 bytes", "TOP", 0, "exec.c",
     "if (p[k] % 8u != 0u) {", "if (p[k] % 4u != 0u) {", "the arrays that an op runs on are aligned"),
    ("one op too many runs", "TOP", 0, "exec.c",
     "for (uint32_t k = 0; k < pl->n_ops; ++k) {", "for (uint32_t k = 0; k <= pl->n_ops; ++k) {",
     "an op that runs is one of the plan's"),
    ("a run is one element longer than its array", "RUN", 1, "exec.c",
     ".ylen = y.len - yo,", ".ylen = y.len - yo + 1u,", "DST's arrays have the run's length"),
    ("DST's array is SRC's buffer", "RUN", 1, "exec.c",
     "exec_wspan y = exec_write_span(c, op->dst.target);",
     "exec_wspan y = exec_write_span(c, op->src.target);", "an array is the one that the op's slot names"),
    ("SRC is read with other arrays than the call's", "RUN", 1, "exec.c",
     "    exec_rspan x = exec_read_span(c, op->src.target);\n",
     "    exec_ctx other = *c;\n    other.in_re = c->work_re;\n"
     "    exec_rspan x = exec_read_span(&other, op->src.target);\n", "an array is one of the call's"),
    ("a DFT with two offsets runs in place", "RUN", 1, "exec.c",
     "op->dst.target == op->src.target && op->dst.off == op->src.off &&",
     "op->dst.target == op->src.target &&",
     "a run is in place exactly when SRC's elements are DST's"),
    ("i1 passes its count", "RUN", 1, "exec.c",
     "iv.i[1] < op->counts[1]; ++iv.i[1]) {\n                const uint64_t yo",
     "iv.i[1] <= op->counts[1]; ++iv.i[1]) {\n                const uint64_t yo",
     "an address of one of the op's invocations"),
    ("staging gathers one element too many", "RUN", 2, "exec.c",
     "for (uint64_t j = 0; j < r; ++j) {\n                        const uint64_t e",
     "for (uint64_t j = 0; j <= r; ++j) {\n                        const uint64_t e",
     "an address of one of the invocation's elements"),
    ("the second stage block is one block further", "RUN", 2, "exec.c",
     "(uint64_t)FCP_MAX_RADIX * block;", "(uint64_t)FCP_MAX_RADIX * (block + 1u);",
     "the stage blocks hold an invocation"),
    ("i0 passes its count", "RUN", 4, "exec.c",
     "iv.i[0] < op->counts[0]; ++iv.i[0]) {\n                    switch",
     "iv.i[0] <= op->counts[0]; ++iv.i[0]) {\n                    switch",
     "an address of one of the op's invocations"),
    ("ADDB takes its AUX for a table", "RUN", 7, "exec.c",
     "exec_resolve_read(c, &op->aux, aux_kind == 1u)", "exec_resolve_read(c, &op->aux, aux_kind != 0u)",
     "AUX names a COMPLEX table"),
]

# The codelets: every radix, twiddle kind, direction and in place or not.
RADICES = (2, 3, 4, 5, 7, 8, 16)
TWIDDLES = (("none", 0), ("in", 1), ("out", 2))
INDEX = re.compile(r"\[(?:(i)(?: \* ([yxa]s))? \+ )?(\d+) \* (([yxa])j)\]")
CODELET = re.compile(r"^static void (fcp_dft\w+)\(const fcp_dft_run \*run\)\n\{\n.*?^\}\n", re.M | re.S)
CODELET_MUTANTS = [
    ("the loop runs once too often", (4, 1, 0, 0), "for (uint64_t i = 0; i < n; ++i) {",
     "for (uint64_t i = 0; i <= n; ++i) {", "an index of the run's own invocations and strides"),
    ("an index passes the radix", (16, 0, 1, 1), "yi[i * ys + 15 * yj]", "yi[i * ys + 16 * yj]",
     "an index of the run's own invocations and strides"),
    ("the dispatcher runs another codelet", (4, 1, 0, 0), "        fcp_dft4_fwd_in(run);",
     "        fcp_dft4_fwd_in_ip(run);", NO_BODY + "fcp_dft4_fwd_in_ip"),
    ("SRC is read with DST's stride", (3, 0, 0, 0), "xr[i * xs + 1 * xj]", "xr[i * xs + 1 * yj]", MEMORY),
]


def fail(message):
    sys.exit("cbmc_exec: %s" % message)


def run(command, ok=(0,)):
    r = subprocess.run(command, capture_output=True, text=True)
    if r.returncode not in ok:
        raise RuntimeError("%s: exit %d\n%s%s" % (shlex.join(command)[:400], r.returncode, r.stdout[-3000:],
                                                 r.stderr[-3000:]))
    return r.stdout


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def write(path, text):
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def replaced(text, old, new, what):
    if text.count(old) != 1:
        raise RuntimeError("%s: %r occurs %d times, not once" % (what, old, text.count(old)))
    return text.replace(old, new)


def calls(text, edits, what):
    """The text with each expression as a call. Undone, it is the text."""
    out = text
    for old, new in edits:
        out = replaced(out, old, new, what)
    back = out
    for old, new in edits:
        back = back.replace(new, old)
    if back != text:
        raise RuntimeError("%s: the edits do not go back to the file" % what)
    return out


def data_apart(text):
    """core/load.c with T4's table named to the harness."""
    edit = ("uint8_t *base = pl->arena + pl->blob_off + e->data;",
            "uint8_t *base = pl->arena + pl->blob_off + prove_data(t, e->data);")
    return calls(text, [edit], "core/load.c")


def products_apart(text):
    """core/exec.c with the products of exec_addr and exec_generic as calls."""
    edits = [("v->i[%d] * s->strides[%d]" % (d, d), "prove_product(v->i[%d], s->strides[%d])" % (d, d))
             for d in range(4)]
    edits += [("j * s->inner", "prove_product(j, s->inner)"),
              ("m * aux->inner", "prove_product(m, aux->inner)")]
    return calls(text, edits, "core/exec.c")


def indices_apart(text):
    """The codelets with each index as a call. Every subscript is one, and undone it is the file."""
    def call(m):
        stride = m[2] or ("1" if m[1] else "0")
        return "[prove_index_%s(i, %s, %s, %s)]" % (m[5], stride, m[3], m[4])

    def back(m):
        stride = {"1": "i + ", "0": ""}.get(m[1], "i * %s + " % m[1])
        return "[%s%s * %s]" % (stride, m[2], m[3])

    out, n = INDEX.subn(call, text)
    if n == 0 or n != text.count("["):
        raise RuntimeError("core/codelets/codelets.c: %d indices, but %d subscripts" % (n, text.count("[")))
    if re.sub(r"\[prove_index_[yxa]\(i, (\w+), (\d+), (\w+)\)\]", back, out) != text:
        raise RuntimeError("core/codelets/codelets.c: the indices do not go back to the file")
    return out


def codelet_name(radix, tw, inverse, in_place):
    return "fcp_dft%d_%s_%s%s" % (radix, "inv" if inverse else "fwd", TWIDDLES[tw][0],
                                  "_ip" if in_place else "")


def one_codelet(text, name):
    """The codelets with one body left: the others are declarations, so CBMC reports a call of one."""
    names = [m[1] for m in CODELET.finditer(text)]
    want = [codelet_name(r, tw, inv, ip) for r in RADICES for _, tw in TWIDDLES for inv in (0, 1)
            for ip in (0, 1)]
    if sorted(names) != sorted(want):
        raise RuntimeError("core/codelets/codelets.c: its codelets are not the %d expected" % len(want))
    text = CODELET.sub(lambda m: m[0] if m[1] == name else "void %s(const fcp_dft_run *run);\n" % m[1], text)
    declare = "".join("uint64_t prove_index_%s(uint64_t i, uint64_t s, uint64_t k, uint64_t j);\n" % v
                      for v in "yxa")
    return replaced(text, '#include "codelets.h"\n', '#include "codelets.h"\n' + declare, "codelets.c")


APART = {"TABLES": ("load.c", data_apart), "CORNER": ("exec.c", products_apart),
         "ROOTS": ("exec.c", products_apart)}


def preprocess(source, out, defines, d):
    """As core/CMakeLists.txt builds the core, with the edited copies in d found first."""
    command = [TOOLS["cc"], "-E", "-ffreestanding", "-I", d, "-I", os.path.join(ROOT, "include"), "-I", CORE,
               "-I", os.path.join(CORE, "codelets"), "-include", os.path.join(CORE, "core_config.h")]
    if platform.machine() in ("x86_64", "AMD64"):
        command.append("-mfma")  # core_config.h requires it there, as the core's build gives it
    run(command + ["-D%s" % x for x in defines] + [source, "-o", out])


def loops_of(goto):
    out = json.loads(run([TOOLS["goto-instrument"], "--show-loops", "--json-ui", goto], ok=(0, 6)))
    found = []
    for loop in [x for m in out if "loops" in m for x in m["loops"]]:
        where = loop["sourceLocation"]
        path = where["file"]
        if not os.path.isabs(path):
            path = os.path.join(where.get("workingDirectory", ROOT), path)
        found.append((loop["name"], read(path).split("\n")[int(where["line"]) - 1].strip()))
    return found


def bounds_of(goto, part, mutant):
    """The loops to unroll, as name:bound. The others are ANY, or have a contract."""
    unroll = []
    for name, line in loops_of(goto):
        if mutant:  # it may change a loop's test
            line = line.replace(" <= ", " < ")
        function, _, number = name.rpartition(".")
        contract = [c for c in CONTRACTS.get(part, {}).get(function, []) if c[0] == number]
        if contract:
            hits = [ANY] if re.search(contract[0][1], line) else []
        elif name == "fcp_execute.3" and re.search(PER_OP, line):
            hits = [ANY if part == "TOP" else 2]  # RUN's plan has one op
        elif part == "codelet" and re.fullmatch(r"fcp_dft\w+\.\d+", name) and "; ++i) {" in line:
            hits = [ANY]
        else:
            hits = [bound for n, pattern, bound in LOOPS
                    if re.fullmatch(n, name) and re.search(pattern, line)]
        if len(hits) != 1:
            raise RuntimeError("loop %s (%r) matches %d entries of LOOPS, not 1" % (name, line, len(hits)))
        if hits[0] != ANY:
            unroll.append("%s:%d" % (name, hits[0]))
    return unroll


def instrument(d, part, sources, mutant=False):
    """The program to prove: sources compiled, functions replaced, loops unrolled or abstracted."""
    goto = [os.path.join(d, "%d.goto" % k) for k in range(4)]
    run([TOOLS["goto-cc"], "-o", goto[0], *sources, "--function", "harness"])
    tool = TOOLS["goto-instrument"]
    replace = [x for old, new in PARTS.get(part, {}).get("replace", {}).items()
               for x in ("--replace-calls", "%s:%s" % (old, new))]
    run([tool, *replace, "--drop-unused-functions", goto[0], goto[1]])
    unroll = bounds_of(goto[1], part, mutant)
    if unroll:
        run([tool, "--unwindset", ",".join(unroll), "--unwinding-assertions", goto[1], goto[2]])
    else:
        shutil.copy(goto[1], goto[2])
    if part in CONTRACTS:
        spec = {"functions": [{function: [
            {"loop_id": k, "invariants": invariant, "assigns": assigns, "symbol_map": ";".join(
                ["%s,%s::%s" % (v, function, name) for v, name in names.items()] +
                (["pl,%s::1::pl" % function, "c,%s::c" % function] + ["%s,%s" % (g, g) for g in GHOSTS]
                 if part == "TABLES" else []))}
            for k, _, invariant, assigns, names in loops]} for function, loops in CONTRACTS[part].items()]}
        write(os.path.join(d, "contracts.json"), json.dumps(spec))
        run([tool, "--apply-loop-contracts", "--loop-contracts-file", os.path.join(d, "contracts.json"),
             goto[2], goto[3]])
    else:
        run([tool, "--havoc-loops", goto[2], goto[3]])
    if loops_of(goto[3]):  # which CBMC would cut after one iteration
        raise RuntimeError("%s: a loop is left" % part)
    return goto[3]


def properties_of(goto, checks):
    out = json.loads(run([TOOLS["cbmc"], goto, *checks, *UNWIND, "--show-properties", "--json-ui"]))
    return [p for m in out for p in m.get("properties", [])]


def is_wanted(want, name, description):
    """Is this property the one that a mutant must break? Its class is in its name."""
    return name.split(".")[-2] in MEMORY_CLASSES if want is MEMORY else description == want


def verify(goto, checks, solver, d, names):
    """CBMC's verdict on the named properties, or on all of them when names is None: the failed ones as
    (name, description), and the number that hold."""
    command = [TOOLS["cbmc"], goto, *checks, *UNWIND, "--slice-formula", "--json-ui"]
    if names is not None:
        command += [x for name in names for x in ("--property", name)]
    if solver == "z3":
        wrapper = os.path.join(d, "z3-integer")
        write(wrapper, "#!/bin/sh\nexec %s %s \"$@\"\n" % (shlex.quote(shutil.which(TOOLS["z3"])),
                                                          " ".join(INTEGER)))
        os.chmod(wrapper, 0o755)
        command += ["--z3", "--external-smt2-solver", wrapper]
    else:
        command += ["--sat-solver", solver]
    try:
        r = subprocess.run(command, capture_output=True, text=True, timeout=LIMIT)
        out = json.loads(r.stdout)
    except subprocess.TimeoutExpired:
        raise RuntimeError("cbmc has no verdict after %d s" % LIMIT) from None
    except json.JSONDecodeError:
        raise RuntimeError("cbmc gave no JSON (exit %d)\n%s%s" % (r.returncode, r.stdout[-2000:],
                                                                 r.stderr[-2000:])) from None
    status = [m["cProverStatus"] for m in out if "cProverStatus" in m]
    errors = [m["messageText"] for m in out if m.get("messageType") == "ERROR"]
    results = [p for m in out for p in m.get("result", [])]
    failed = [(p["property"], p["description"]) for p in results if p["status"] == "FAILURE"]
    passed = sum(p["status"] == "SUCCESS" for p in results)
    # What comes after a failed check is UNKNOWN. Without a failed one, nothing may be.
    if not failed and passed != len(results):
        errors.append("%d properties have no verdict" % (len(results) - passed))
    if names is not None and {p["property"] for p in results} != set(names):
        errors.append("not the properties that were asked for")
    if status != ["failure" if failed else "success"] or errors or not results:
        raise RuntimeError("cbmc ended without a verdict (exit %d): %s" % (
            r.returncode, "; ".join(errors[:5])))
    return failed, passed


def prove(job, tmp):
    """One run: (job, as expected?, what CBMC said, seconds)."""
    start = time.monotonic()
    d = tempfile.mkdtemp(dir=tmp)
    kind, part = job["kind"], job["part"]
    mutant = job.get("mutant")
    defines = ["FCP_CBMC_REACH"] if kind == "reach" else []
    sources = [os.path.join(d, "harness.i")]
    checks, solver = CHECKS, PARTS.get(part, {}).get("solver", "cadical")
    if part == "codelet":
        radix, tw, inverse, in_place = job["codelet"]
        name = codelet_name(*job["codelet"])
        text = read(os.path.join(CORE, "codelets", "codelets.c"))
        if mutant:  # in the one codelet, the first time the text is there
            m = next(m for m in CODELET.finditer(text) if m[1] == name)
            if mutant[0] in m[0]:
                text = text[:m.start()] + m[0].replace(mutant[0], mutant[1], 1) + text[m.end():]
            else:  # in the dispatcher
                text = replaced(text, mutant[0], mutant[1], job["name"])
        write(os.path.join(d, "codelets.c"), one_codelet(indices_apart(text), name))
        preprocess(os.path.join(d, "codelets.c"), os.path.join(d, "codelets.i"), [], d)
        sources.append(os.path.join(d, "codelets.i"))
        defines += ["FCP_CBMC_RADIX=%du" % radix, "FCP_CBMC_TW=%du" % tw, "FCP_CBMC_INVERSE=%du" % inverse,
                    "FCP_CBMC_IN_PLACE=%du" % in_place]
        checks = CODELET_CHECKS
        harness = "codelet_harness.c"
    elif part == "INDEX":
        defines.append("FCP_CBMC_INDEX")
        harness = "codelet_harness.c"
    else:
        defines += ["FCP_CBMC_PART=%s" % part, "FCP_CBMC_CLASS=%du" % job.get("class", 0)]
        for file in ("load.c", "exec.c"):
            text = source = read(os.path.join(CORE, file))
            if part in APART and APART[part][0] == file:
                text = APART[part][1](text)
            if mutant and job["file"] == file:
                text = replaced(text, mutant[0], mutant[1], job["name"])
            if text != source:
                write(os.path.join(d, file), text)
        harness = "exec_harness.c"
    preprocess(os.path.join(PROOFS, harness), sources[0], defines, d)
    goto = instrument(d, part, sources, kind == "mutant")
    names = None
    whole = kind == "mutant" and job["want"] is not MEMORY and job["want"].startswith(NO_BODY)
    if (kind != "proof" or "slice" in job) and not whole:  # NO_BODY is not in the list of properties
        every = properties_of(goto, checks)
        if "slice" in job:
            path = os.path.join(d if part in APART else CORE, "load.c")
            lines = read(path).split("\n")
            starts = [k for k, line in enumerate(lines, 1) if line.strip() == TABLE_LOOP]
            if len(starts) != 4:
                raise RuntimeError("load_tables has %d loops over the tables, not 4" % len(starts))
            every = [p for p in every if slice_of(part, p, starts) == job["slice"]]
        if kind == "reach":
            every = [p for p in every if p["description"].startswith("reach: ")]
        elif kind == "mutant":
            every = [p for p in every if is_wanted(job["want"], p["name"], p["description"])]
        names = [p["name"] for p in every]
        if not names:
            raise RuntimeError("no such property")
    failed, passed = verify(goto, checks, solver, d, names)
    shutil.rmtree(d)
    texts = sorted({text for _, text in failed})
    if kind == "proof":
        ok = not failed
        said = "%d properties hold" % passed if ok else "fails: " + "; ".join(texts[:6])
    elif kind == "reach":
        ok = texts == sorted("reach: " + x for x in job["want"])
        said = "; ".join(texts) or "nothing is reached"
    else:
        texts = sorted({text for name, text in failed if is_wanted(job["want"], name, text)})
        ok = bool(texts)
        said = "found: " + "; ".join(texts[:2]) if ok else "not found: " + job["want"]
    return job, ok, said, time.monotonic() - start


def jobs_of(only, parts):
    jobs = []
    units = [(p, 0) for p in PARTS if p != "RUN"] + [("INDEX", 0)] + [("RUN", c) for c in CLASSES]
    codelets = [(r, tw, inv, ip) for r in reversed(RADICES) for _, tw in reversed(TWIDDLES) for inv in (0, 1)
                for ip in (0, 1)]
    for kind in ("proof", "reach"):
        for part, c in units:
            job = {"kind": kind, "part": part, "class": c, "name": part, "want": REACH.get(part)}
            if part == "RUN":
                job.update(name="RUN, %s" % CLASSES[c], want=REACH["RUN %d" % c])
            if part in SLICES and kind == "proof":
                jobs += [dict(job, slice=s, name="%s, %s" % (part, s)) for s in SLICES[part]]
            else:
                jobs.append(job)
    jobs += [{"kind": "proof", "part": "codelet", "codelet": k, "name": codelet_name(*k)} for k in codelets]
    jobs += [{"kind": "reach", "part": "codelet", "codelet": k, "name": codelet_name(*k),
              "want": ["the codelet has run"]} for k in codelets if k[0] == 2]
    jobs += [{"kind": "mutant", "part": part, "class": c, "file": file, "mutant": (old, new), "want": want,
              "name": "%s: %s" % (part, what), **({"slice": where[0]} if where else {})}
             for what, part, c, file, old, new, want, *where in MUTANTS]
    jobs += [{"kind": "mutant", "part": "codelet", "codelet": k, "mutant": (old, new), "want": want,
              "name": "%s: %s" % (codelet_name(*k), what)} for what, k, old, new, want in CODELET_MUTANTS]
    return [j for j in jobs if (not only or j["kind"] == only) and (not parts or j["part"] in parts)]


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--jobs", type=int, default=1)
    p.add_argument("--only", choices=["proof", "reach", "mutants"])
    p.add_argument("--part", action="append", choices=[*PARTS, "INDEX", "codelet"], help="only this part")
    a = p.parse_args()
    for tool in TOOLS.values():
        if shutil.which(tool) is None:
            fail("needs %s" % tool)
    versions = [run([TOOLS[tool], "--version"]).strip() for tool in ("cbmc", "z3")]
    print("CBMC %s; %s" % tuple(versions), flush=True)
    jobs = jobs_of("mutant" if a.only == "mutants" else a.only, a.part)
    bad, total = [], 0.0
    with tempfile.TemporaryDirectory(prefix="fcp-cbmc-exec.") as tmp:
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, a.jobs)) as pool:
            futures = {pool.submit(prove, job, tmp): job for job in jobs}
            for f in concurrent.futures.as_completed(futures):
                job = futures[f]
                try:
                    job, ok, said, seconds = f.result()
                except RuntimeError as e:
                    ok, said, seconds = False, str(e), 0.0
                total += seconds
                print("%-4s %-6s %s: %s (%.0f s)" % ("ok" if ok else "FAIL", job["kind"], job["name"], said,
                                                    seconds), flush=True)
                if not ok:
                    bad.append("%s %s" % (job["kind"], job["name"]))
    if bad:
        fail("%d of %d runs did not give the answer they expect: %s" % (
            len(bad), len(jobs), "; ".join(sorted(bad))))
    print("cbmc_exec: all %d runs as expected (%.0f s of work)" % (len(jobs), total))
    return 0


if __name__ == "__main__":
    sys.exit(main())
