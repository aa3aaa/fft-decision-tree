#!/usr/bin/env python3
"""CBMC's proof that fcp_load and fcp_execute stay inside their memory, with its controls.

For a blob of any length, every access that fcp_load makes lies in the blob, the arena, its own
variables or *plan. For every op that the loader's checks accept, at every size the format allows,
every element that fcp_execute reads or writes lies in the buffer, table or stage block it belongs to.
Neither has a signed overflow, undefined shift or division by zero. docs/guarantee.md says what that
rests on.

The proof is in parts (proofs/cbmc/exec_harness.c and proofs/cbmc/codelet_harness.c say what each
one shows). A part runs real functions of the core, and some of the functions they call are replaced
by a stand-in, which asserts what the function needs and returns any value that another part proves
it can return. The parts are run on the core's own source, preprocessed as core/CMakeLists.txt
builds it, with these edits in a temporary copy. The tool counts them, and checks that undoing each
gives back the file:
  - in CORNER and ROOTS, a product a * b of core/exec.c is written prove_product(a, b);
  - in TABLES, the table that T4 marks is named to the harness, by prove_data(t, ...);
  - in DECODE, the record &ops[k] and the word raw_ok[k] that load_decode_ops writes are written
    prove_record(ops, k) and prove_word(raw_ok, k)[0];
  - in LOAD, the plan that fcp_load lays over the arena is named to the harness, by prove_plan(a);
  - in OPS, ops[k] and raw_ok[k] are written prove_ops(ops, k)[0] and prove_raw_ok(raw_ok, k)[0], and
    each check over the ops passes over all but one op, which is any. A loop starts at prove_first(no),
    and prove_other(k) counts its iterations: CBMC proves that the loop leaves none out;
  - in RUN, FRAME and ROOTS, an element x.s.re[e] of an array is written prove_src(&x.s)->re[e] (_dst,
    _aux and so on, by the array's name: ELEMENTS), so that the harness sees which arrays are used, and
    not only which are asked for. The functions have no other subscript, or the tool stops;
  - in the codelets, an index i * S + k * J is written prove_index_y(i, S, k, J) (_x and _a for the
    other slots);
  - in RUN, FRAME and the codelets, a loop is written as one iteration (below).
One edit is not undone: in the codelets, only one codelet keeps its body, so that a run of another
would be reported. The tool checks that the file has the 84 codelets by name, and proves each.

No count, stride, length, or number of tables or ops is bounded beyond the format's own limits. The
tool knows every loop, by the line it must be, and stops at one that it does not know:
  - LOOPS: a loop with a fixed bound is unrolled, and CBMC proves that the bound is enough.
  - CONTRACTS: a loop has an invariant, and a list of what an iteration may write. CBMC proves both,
    and that one iteration keeps the invariant from any state that the two allow.
  - The loops of the three functions that run an op, and of the codelets, become "i = any; if (i < n)
    { body }". Before it the harness gives any value to all that an iteration may write, so the state
    is any that the iterations before can leave. What that is, FRAME proves for the first, by a
    contract for one loop at a time (FRAMES). In a codelet each statement of a loop must set a new
    const double or an element of DST, by its text, or the tool stops.
What a part takes for granted, another part must prove. proofs/cbmc/assumptions.txt has a row for each
assumption, stand-in and separate object of the harnesses, and names the assertions that prove it. The
tool checks that no assumption or stand-in is without its row, that every assertion named is in the
harness, and that it is among those that hold when its part's proof runs (ROW, check_table).
Every part starts with any values in its static variables, as an earlier call may have left them.

Four kinds of run must each give the answer they expect:
  - the proof: no property fails;
  - the reach controls: the same with FCP_CBMC_REACH, where every place marked REACHED must be
    reported, and so must every assertion of the harness, in some run of its part (check_reached). So
    the assumptions can hold at once, and no assertion holds for want of a case;
  - the lines (LINES): every line of the functions that fcp_load reaches is reached in some part, by
    CBMC's coverage of code, but for two that never run. So no stand-in and no assumption hides one;
  - the mutants (MUTANTS, CODELET_MUTANTS): one edit each of the core, in the temporary copy. CBMC
    must report the property that the mutant names, or the tool must stop at the text (STOPS). The
    text an edit replaces must occur exactly once, or the tool stops.

Products of two 28-bit fields, and a sum of five of them, are too much for a SAT solver, so PRODUCT and
CORNER go to z3, which reads 64-bit arithmetic as integers (INTEGER). The other parts go to CaDiCaL,
and TABLES goes there a slice of its properties at a time (SLICES).

CC is the C compiler used to preprocess (default clang), CBMC, GOTO_CC, GOTO_INSTRUMENT and Z3 the
tools (default cbmc, goto-cc, goto-instrument, z3). A run takes at most 3 GB.

Usage: python3 -I tools/cbmc_exec.py [--jobs N] [--only proof|reach|lines|mutants]
           [--part NAME]... | [--side loader|ops|loops|executor]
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
UNWIND = ["--unwind", "2", "--unwinding-assertions"]
LIMIT = 900  # seconds for one run of CBMC; the longest takes about 1 minute on the development Mac
MEMORY = "a memory error"
MEMORY_CLASSES = ("pointer_dereference", "array_bounds", "pointer_arithmetic")
NO_BODY = "no body for callee "  # a call of a codelet that was taken out

# z3 4.15.4's reading of bit-vectors as integers, with their bounds.
INTEGER = ["sat.smt=true", "tactic.default_tactic=smt", "sat.euf=true", "smt.bv.solver=2"]

# The parts of exec_harness.c: the stand-ins, and the solver if it is not CaDiCaL.
PARTS = {
    "PRODUCT": {"solver": "z3"},
    "READ": {},
    "PLAN": {"replace": {"load_le": "prove_le", "load_zero": "prove_zero"}},
    "TABLES": {"replace": {"load_le": "prove_le", "load_zero": "prove_zero"}},
    "DECODE": {"replace": {"load_le": "prove_le", "load_zero": "prove_zero"}},
    "SETS": {},
    "D1": {},
    "OPS": {"replace": {"load_max_corner": "prove_max_corner", "load_decode_ops": "prove_decode_ops",
                        "load_sets_add": "prove_sets_add", "load_sets_covers": "prove_sets_covers",
                        "load_d1": "prove_d1"}},
    "LOAD": {"replace": {"load_header": "prove_header", "load_buffers": "prove_buffers",
                         "load_tables": "prove_tables", "load_ops": "prove_all_ops"}},
    "CORNER": {"solver": "z3"},
    "SPANS": {},
    "ROOTS": {},
    "TOP": {"replace": {"exec_dft_affine": "prove_dft_affine", "exec_dft_staged": "prove_dft_staged",
                        "exec_elementwise": "prove_elementwise"}},
    "RUN": {"replace": {"exec_addr": "prove_addr", "exec_write_span": "prove_write_span",
                        "exec_read_span": "prove_read_span", "exec_table_span": "prove_table_span",
                        "exec_index_span": "prove_index_span", "exec_elem_r": "prove_elem_r",
                        "exec_elem_w": "prove_elem_w", "exec_generic": "prove_generic",
                        "exec_stage": "prove_stage"}},
}
PARTS["FRAME"] = PARTS["RUN"]  # the same program, but for the loops
EVERY = [*PARTS, "INDEX", "codelet", "LINES"]
LOADER = ["READ", "PLAN", "TABLES", "DECODE", "SETS", "D1", "OPS", "LOAD"]
# CI runs the four sides in jobs of their own, each about a quarter of the work.
LOOPS = ["FRAME", "INDEX", "codelet"]
SIDES = {"loader": [part for part in LOADER if part != "OPS"], "ops": ["OPS", "LINES"], "loops": LOOPS,
         "executor": [part for part in EVERY if part not in LOADER + LOOPS + ["LINES"]]}
# LINES: the lines of the functions that fcp_load reaches which no part of the loader's reaches. Each
# is the return after a test that never holds: a product of two 32-bit fields fits 64 bits, and so does
# r * r for r up to 64.
UNREACHED = [("load_d1", "if (__builtin_mul_overflow(st[m - 1u], ct[m - 1u], extent)) {",
              "return FCP_E_D1_DENSE;"),
             ("load_ops", "if (__builtin_mul_overflow(per, per, &per)) {", "return FCP_E_W1_WORK;")]
# class_of in exec_harness.c.
CLASSES = {1: "DFT, AFFINE", 2: "DFT, staged", 3: "CMUL", 4: "COPY", 5: "ZERO", 7: "ADDB"}

# The loops that are unrolled: the name to goto-instrument, the first line, and the bound (the iterations
# plus one). Every other loop has a contract below, or is one iteration by loops_apart.
LOOPS = [
    (r"harness\.0", r"i < 3u;", 4),
    (r"harness\.0", r"d < FCP_MAX_DIMS;", 5),
    (r"find_rules\.0", r"i < 3u;", 4),
    (r"any_terms\.0", r"k < FCP_CORNER_TERMS;", 6),
    (r"plan_(ok|kept)\.0", r"b < FCP_MAX_BUFFERS;", 17),
    (r"plan_(ok|kept)\.1", r"t < FCP_MAX_TABLES;", 65),
    (r"load_corner_u64\.0", r"^FCP_DEFINE_CORNER\(", 6),
    (r"load_max_corner\.0", r"d < FCP_MAX_DIMS;", 5),
    (r"load_le\.0", r"k > 0;", 9),
    (r"load_(decode_ops|slot)\.0", r"d < FCP_MAX_DIMS;", 5),
    (r"load_buffers\.[0123]", r"[ij] < pl->n_buffers;", 17),
    (r"load_d1\.0", r"d < FCP_MAX_DIMS;", 5),
    (r"load_d1\.1", r"^while \((j > 0 && )?\(st\[j - 1u\] > s", 5),
    (r"load_d1\.[23]", r"i < m;", 5),
    (r"load_ops\.2", r"i < 3u;", 4),
    (r"load_ops\.(4|11)", r"i < 2u;", 3),
    (r"load_ops\.13", r"d < FCP_MAX_DIMS;", 5),
    (r"load_o1\.[24]", r"i < 3u;", 4),
    (r"(load_o1\.[013]|load_o2\.0|load_slot_is_zero\.0|load_slot_equal\.0)", r"d < FCP_MAX_DIMS;", 5),
    (r"fcp_execute\.0", r"k < 6u;", 7),
    (r"fcp_execute\.1", r"b < 6u;", 7),
    (r"fcp_execute\.2", r"a < 6u;", 7),
    (r"prove_any\.0", r"k < d;", 4),
]

# The loops with a contract: what holds before each iteration, and what one may change. CBMC proves the
# first before the loop and after any iteration, and checks each write of an iteration against the
# second. Then one iteration, from any state that the two allow, stands for all. The names are of the
# core's variables: NAMES has those of a function that all its loops share.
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
OUTSIDE = "*outside == outside_was"  # T4 writes no byte of the arena but the blob's
NAMES = {
    "load_tables": {"pl": "1::pl", "c": "c"},
    "load_ops": {"pl": "1::pl", "work": "1::work", "no": "1::no", "sets": "1::sets"},
    "exec_dft_affine": {"iv": "1::iv", "y": "1::y"},
    "exec_dft_staged": {"iv": "1::iv", "y": "1::y", "sa": "1::sa", "sb": "1::sb"},
    "exec_elementwise": {"iv": "1::iv", "y": "1::y"},
}
# The harness's own names in the contracts.
GHOSTS = {"TABLES": ("one_table", "other_table", "one_entry", "entry_at", "the_entry", "outside",
                     "outside_was"),
          "OPS": ("one_op", "next_op", "rules", "i1_began"), "DECODE": ("record", "word"),
          "LOAD": ("any", "was", "is_now", "copied")}
ANY = "1 == 1"  # nothing is known of the iterations before

# The functions that run an op, by class: the counters of its loops, inner ones first, and the arrays that
# they write. RUN takes one iteration of each loop, from a state where these arrays and the counters of
# the loops inside have any value. FRAME proves that an iteration writes nothing else, for one loop at a
# time, by a contract that says so.
FRAMED = "what a loop writes"  # the slice of its properties that FRAME proves
DIMS = tuple("iv.i[%d]" % d for d in range(4))
FRAMES = {1: ("exec_dft_affine", DIMS[1:], ("y.re", "y.im")),
          2: ("exec_dft_staged", ("j", "k") + DIMS, ("y.s.re", "y.s.im", "sa.re", "sa.im", "sb.re", "sb.im")),
          **{c: ("exec_elementwise", DIMS, ("y.s.re", "y.s.im")) for c in (3, 4, 5, 7)}}


def frame_of(c, counter):
    """The contract of the loop that FRAME proves, the only one left in class c's function."""
    function, counters, arrays = FRAMES[c]
    inner = [x for x in counters if x in DIMS and x < counter] if counter in DIMS else []
    writes = [*inner, counter, *("__CPROVER_object_whole(%s)" % a for a in arrays)]
    names = {"j": {"j": "1::1::1::1::1::1::j"}, "k": {"k": "1::1::1::1::1::4::k"}}
    return {function: [("0", re.escape(counter) + r" <=? ", ANY, ", ".join(writes), names.get(counter, {}))]}


CONTRACTS = {
    "TOP": {"fcp_execute": [("3", r"k < pl->n_ops;", ANY, "k", {"k": "1::8::k"})]},
    # Each loop over the ops: its number, k's scope, what holds of op one_op once it is passed, and what
    # the loop writes besides k. O1, O2, O3, O4, D1, D2, D3, A1, A2, I1, W1, and the stage blocks, which
    # are FCP_STAGE_ELEMS = 128 elements.
    "OPS": {"load_ops": [
        (number, r"k < no;", "next_op == k && k <= no && (%s)" % holds, "k, next_op" + writes,
         {"k": "1::%d::k" % scope})
        for number, scope, holds, writes in (
            ("0", 2, "one_op >= k || rules.o1", ""), ("1", 3, "one_op >= k || rules.o2", ""),
            ("3", 4, "one_op >= k || rules.o3", ""), ("5", 5, "one_op >= k || rules.o4", ""),
            ("6", 6, ANY, ""), ("7", 7, ANY, ""), ("8", 8, "one_op >= k || rules.d3", ""),
            ("9", 9, ANY, ""), ("10", 10, ANY, ""),
            ("12", 12, "sets.count <= sets.cap", ", sets.count, i1_began"), ("14", 13, ANY, ", work"),
            ("15", 16, "pl->exec_work_elems == pl->work_elems + 128 || "
                       "(pl->exec_work_elems == pl->work_elems && (one_op >= k || !rules.staged))",
             ", pl->exec_work_elems"))]},
    "LOAD": {"fcp_load": [("0", r"k < blob_len;", "k <= blob_len && *any == (copied < k ? is_now : was)",
                           "k, __CPROVER_object_whole(a)",
                           {"k": "1::6::k", "a": "1::a", "blob_len": "blob_len"})]},
    "DECODE": {"load_decode_ops": [("1", r"k <=? pl->n_ops;", ANY, "k, c->oob, record, word",
                                    {"k": "1::1::k", "c": "c"})]},
    "READ": {"load_zero": [("0", r"k < len;", ANY, "k, acc, c->oob",
                            {"k": "1::1::k", "acc": "1::acc", "c": "c"})]},
    "SETS": {
        "load_sets_add": [("0", r"r < p->count;", "w <= r && r <= p->count",
                           "r, w, lo, hi, __CPROVER_object_whole(p->v)",
                           {"r": "1::1::r", "w": "1::w", "lo": "lo", "hi": "hi", "p": "p"})],
        "load_sets_covers": [("0", r"r < p->count;", ANY, "r", {"r": "1::1::r"})]},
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
        ("4", r"k < e->len && ok;", "%s && %s && (one_table == t || %s)" % (OUTSIDE, MARKED, BELOW),
         "k, ok, %s, %s" % (OOB, BYTES), {"k": "1::6::1::2::k", "ok": "1::6::1::ok", "t": "1::6::t"}),
        ("5", r"k < e->len;", "%s && %s && (one_table == t ? (one_entry >= k || %s) : %s)" % (
            OUTSIDE, MARKED, ENTRY % "*the_entry < 0x80000000", BELOW), "k, " + BYTES,
         {"k": "1::6::1::3::k", "t": "1::6::t"}),
        ("6", r"t < pl->n_tables;", "%s && %s" % (OUTSIDE, BELOW), "t, %s, %s" % (OOB, BYTES),
         {"t": "1::6::t"}),
    ]},
}

# TABLES is solved a slice of its properties at a time: all at once it takes many minutes.
SLICES = {"TABLES": ("T1 and T2", "T3", "T4, its invariants", "T4, the rest", "the rest")}
TABLE_LOOP = "for (uint32_t t = 0; t < pl->n_tables; ++t) {"


def slice_of(part, p, starts):
    """The slice of a property. starts: the lines of load_tables's four loops over the tables."""
    if part == "FRAME":  # the contract's own checks; RUN has the others
        return FRAMED if p["description"].startswith("Check that ") else "RUN's"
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
    "OPS": ["an op that passes"], "READ": ["a field", "a run of zeros"], "DECODE": ["an op is decoded"],
    "SETS": ["an interval is added", "an interval covers"],
    "D1": ["five terms tile their range", "five terms do not", "a corner overflows"],
    "LOAD": ["a plan is given", "a call is refused before the plan is laid out"],
    "CORNER": ["an address"], "SPANS": ["a COMPLEX table", "an INDEX_U32 table"], "ROOTS": ["the end"],
    "TOP": ["an op runs"], "INDEX": ["an index"],
    "RUN 1": ["a codelet", "the op has run"],
    "RUN 2": ["a GENERIC DFT", "a staged codelet", "the op has run"],
    "RUN 3": ["the op has run"], "RUN 4": ["the op has run"], "RUN 5": ["the op has run"],
    "RUN 7": ["the op has run"],
}
NEVER = ("PRODUCT", "no factor is above the corner's")  # the one assertion that no run may reach

# One edit each: (what, part, class, file, text, replacement, the property CBMC must find failing, in TABLES
# and FRAME its slice, and in FRAME the loop).
KEPT = "Check that loop invariant is preserved"  # CONTRACTS
O3_ENDS = ("            if (bad || hi >= load_slot_limit(pl, slots[i], is_table)) {\n"
           "                return FCP_E_O3_BOUNDS;\n            }\n        }\n")
D3_ENDS = ("                (sh.aux == LOAD_AUX_BUFFER && op->aux.target == FCP_BUF_IN)) {\n"
           "                return FCP_E_D3_DST_TARGET;\n            }\n        }\n")
D1_CALL = "        fcp_status s = load_d1(&ops[k], sh.e[0], &extent);\n"
# Two arrays of one length: a swap that no length shows.
SAME = "    if (%s.len == %s.len) {\n        %s = %s;\n    }\n"
SWAP_IX = ("    if (y.indexed != 0u && x.indexed != 0u && y.ix.len == x.ix.len) {\n        y.ix = x.ix;\n    }\n")
AUX_KIND = "    const uint32_t aux_kind =\n"
STAGE_B = "    exec_wspan sb = exec_stage(c, 1);\n"
GATHER = ("                        sa.re[j] = x.s.re[e];\n", "                        sa.im[j] = x.s.im[e];\n")
COPY_READS = "                        const uint64_t ex = exec_elem_r(&x, exec_addr(&op->src, &iv, 0));\n"
COPY_VALUES = ("                        const double xr = x.s.re[ex];\n"
               "                        const double xi = x.s.im[ex];\n                        ")
# The text and the replacement may be several, one for one.
OUT_SPAN = "        return (exec_wspan){.len = c->n, .re = c->out_re, .im = c->out_im};\n"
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
    ("I1's intervals lie on the ops", "PLAN", 0, "load.c",
     "l.ivl_off = l.ops_off + load_round64(max_ops * sizeof(fcp_op_d));", "l.ivl_off = l.ops_off;",
     "the parts of the arena are apart, each with its room"),
    ("T2 lets the data pass the blob's end", "TABLES", 0, "load.c",
     "&end) || end > pl->blob_len) {", "&end)) {", KEPT, "T1 and T2"),
    ("T3 lets an entry be the bound", "TABLES", 0, "load.c",
     "if (load_u32(c, e->data + 4u * k) >= e->bound) {", "if (load_u32(c, e->data + 4u * k) > e->bound) {",
     KEPT, "T3"),
    ("T4 leaves its marks", "TABLES", 0, "load.c",
     "base[4u * k + 3u] & 0x7Fu", "base[4u * k + 3u] & 0xFFu", KEPT, "T4, its invariants"),
    ("T4 clears one entry too many", "TABLES", 0, "load.c",
     "        for (uint64_t k = 0; k < e->len; ++k) {\n            base[4u * k + 3u]",
     "        for (uint64_t k = 0; k <= e->len; ++k) {\n            base[4u * k + 3u]",
     KEPT, "T4, its invariants"),
    ("T4 writes into the plan", "TABLES", 0, "load.c",
     "        uint32_t ok = 1;\n", "        uint32_t ok = 1;\n        pl->arena[96] = 0xFF;\n",
     "Check loop invariant before entry", "T4, its invariants"),
    ("H4 writes into the arena", "PLAN", 0, "load.c",
     "    pl->n_ops = no;\n", "    pl->n_ops = no;\n    pl->arena[off_data] = 0;\n",
     "each byte of the arena is as it was"),
    ("B1 writes into the plan as it refuses", "PLAN", 0, "load.c",
     "load_u32(c, at + 12) != 0u) {\n            return FCP_E_B1_BUFFER;",
     "load_u32(c, at + 12) != 0u) {\n            pl->arena[0] = 0;\n            return FCP_E_B1_BUFFER;",
     "each byte of the arena is as it was"),
    ("T2 writes into the plan as it refuses", "TABLES", 0, "load.c",
     "        if (e->data != cursor) {\n", "        if (e->data != cursor) {\n            pl->arena[0] = 0;\n",
     "each byte of the arena but the blob's copy is as it was", "the rest"),
    ("D2 writes into the plan as it refuses", "OPS", 0, "load.c",
     "            return FCP_E_D2_SCATTER;\n",
     "            pl->arena[0] = 0;\n            return FCP_E_D2_SCATTER;\n",
     "load_ops itself writes no byte of the arena"),
    ("the header forgets a field out of range", "PLAN", 0, "load.c",
     "    pl->n_ops = no;\n    return c->oob ? FCP_E_INTERNAL : FCP_OK;", "    pl->n_ops = no;\n    return FCP_OK;",
     "H1 to H4 leave the arena, its layout and the context as they were"),
    ("a blob may be shorter than a header", "PLAN", 0, "load.c",
     ("if (pl->blob_len < FCP_HEADER_BYTES) {", "if (off_data != want || off_data > total) {"),
     ("if (pl->blob_len < 4u) {", "if (off_data != want) {"), "its blob is a header or longer"),
    ("the tables move the op records", "TABLES", 0, "load.c",
     "    if (cursor != pl->blob_len) {\n", "    pl->ops_off = cursor;\n    if (cursor != pl->blob_len) {\n",
     "the arena's layout is as it was, with room for the ops", "the rest"),
    ("a field may pass the copy's end", "READ", 0, "load.c",
     "pl->blob_len - off < width", "pl->blob_len - off < width - 1u", MEMORY),
    ("a word is read at any offset once a read was out of range", "READ", 0, "load.c",
     "    if (off > pl->blob_len ||", "    if ((c->oob == 0u || width != 4u) && off > pl->blob_len ||", MEMORY),
    ("a byte of a field is added, not placed", "READ", 0, "load.c",
     "v = (v << 8) | b[k - 1u];", "v = (v << 9) | b[k - 1u];", "a field is below 2 to its width"),
    ("a field is read from the arena's start", "READ", 0, "load.c",
     "const uint8_t *b = pl->arena + pl->blob_off + off;", "const uint8_t *b = pl->arena + off;",
     "a field is the copy's bytes at its offset, the lowest first"),
    ("a field of 8 bytes is read from the arena's start", "READ", 0, "load.c",
     "const uint8_t *b = pl->arena + pl->blob_off + off;",
     "const uint8_t *b = pl->arena + (width == 8u ? 0u : pl->blob_off) + off;",
     "a field is the copy's bytes at its offset, the lowest first"),
    ("a read clears its first byte", "READ", 0, "load.c",
     "    const uint8_t *b = pl->arena + pl->blob_off + off;\n",
     "    const uint8_t *b = pl->arena + pl->blob_off + off;\n    pl->arena[pl->blob_off + off] = 0;\n",
     "a read changes nothing but the context's mark"),
    ("a run of zeros sets OUT's length", "READ", 0, "load.c",
     "    uint32_t acc = 0;\n", "    uint32_t acc = 0;\n    c->pl->buffers[FCP_BUF_OUT].len = c->pl->n + 1u;\n",
     "a read changes nothing but the context's mark"),
    ("a write into the next op's record", "DECODE", 0, "load.c",
     "op->pad = 0;", "op[1].pad = 0;", MEMORY),
    ("one op more is decoded if a read before was out of range", "DECODE", 0, "load.c",
     "    fcp_op_d *ops = (fcp_op_d *)(pl->arena + pl->ops_off);\n    uint32_t *raw_ok = (uint32_t *)(pl->arena + pl->ivl_off);\n    for",
     "    pl->n_ops += c->oob ? 1u : 0u;\n    fcp_op_d *ops = (fcp_op_d *)(pl->arena + pl->ops_off);\n"
     "    uint32_t *raw_ok = (uint32_t *)(pl->arena + pl->ivl_off);\n    for",
     "the plan is as it was"),
    ("one op too many is decoded", "DECODE", 0, "load.c",
     "k < pl->n_ops; ++k) {\n        uint64_t at = load_off_ops",
     "k <= pl->n_ops; ++k) {\n        uint64_t at = load_off_ops",
     "an op that is decoded is one of the plan's"),
    ("raw_ok lies on the ops", "DECODE", 0, "load.c",
     "uint32_t *raw_ok = (uint32_t *)(pl->arena + pl->ivl_off);\n    for",
     "uint32_t *raw_ok = (uint32_t *)(pl->arena + pl->ops_off);\n    for",
     "a word of raw_ok is in raw_ok's part of the arena"),
    ("an interval more than the room", "SETS", 0, "load.c",
     "if (p->count >= p->cap) {", "if (p->count > p->cap) {", MEMORY),
    ("a kept interval moves up by one", "SETS", 0, "load.c",
     "p->v[w++] = e;", "p->v[++w] = e;", MEMORY),
    ("a look at one interval too many", "SETS", 0, "load.c",
     "for (uint64_t r = 0; r < p->count; ++r) {\n        if (p->v[r].set",
     "for (uint64_t r = 0; r <= p->count; ++r) {\n        if (p->v[r].set", MEMORY),
    ("the sort's arrays have no room for a fifth term", "D1", 0, "load.c",
     "    uint64_t ct[FCP_MAX_DIMS + 1u];\n", "    uint64_t ct[FCP_MAX_DIMS];\n", MEMORY),
    ("the sort goes on past the first term", "D1", 0, "load.c",
     "while (j > 0 && (st[j - 1u] > s", "while ((st[j - 1u] > s", MEMORY),
    ("a sorted term lands one place late", "D1", 0, "load.c",
     "        st[j] = s;\n", "        st[j + 1u] = s;\n", MEMORY),
    ("D1 writes into the op", "D1", 0, "load.c",
     "    if (st[0] != 1u) {\n", "    ((fcp_op_d *)op)->pad = m;\n    if (st[0] != 1u) {\n",
     "load_d1 and load_max_corner write nothing in the op"),
    ("the corner writes into its slot", "D1", 0, "load.c",
     "    stride[FCP_MAX_DIMS] = s->inner;\n",
     "    stride[FCP_MAX_DIMS] = s->inner;\n    ((fcp_slot_d *)s)->index = 1u;\n",
     "load_d1 and load_max_corner write nothing in the op"),
    ("an INDEXED slot may name table 64", "OPS", 0, "load.c",
     "return s->index < pl->n_tables && pl->tables[s->index].kind",
     "return s->index <= FCP_MAX_TABLES && pl->tables[s->index].kind", MEMORY),
    ("A1 takes the hull of the next table", "OPS", 0, "load.c",
     "h.hi = (uint64_t)pl->tables[s->index].bound - 1u;",
     "h.hi = (uint64_t)pl->tables[s->index + 1u].bound - 1u;", MEMORY),
    ("D1's extent has no room for 64 bits", "OPS", 0, "load.c",
     "        uint64_t extent = 0;\n        fcp_status s = load_d1(&ops[k], sh.e[0], &extent);",
     "        uint32_t extent = 0;\n        fcp_status s = load_d1(&ops[k], sh.e[0], (uint64_t *)&extent);",
     MEMORY),
    ("the copy clears the caller's blob", "LOAD", 0, "load.c",
     "    load_ctx c = {pl, 0};\n", "    if (blob_len > 0u) {\n        ((uint8_t *)blob)[0] = 0;\n    }\n"
     "    load_ctx c = {pl, 0};\n", "fcp_load writes no byte of the caller's blob"),
    ("the copy starts one byte late", "LOAD", 0, "load.c",
     "a[lay.blob_off + k] = blob[k];", "a[lay.blob_off + k + 1u] = blob[k];", KEPT),
    ("one byte too many is copied", "LOAD", 0, "load.c",
     "for (uint64_t k = 0; k < blob_len; ++k) {", "for (uint64_t k = 0; k <= blob_len; ++k) {", MEMORY),
    ("the arena may be one byte short", "LOAD", 0, "load.c",
     "if (arena_size < lay.total) {", "if (arena_size + 1u < lay.total) {",
     "the arena is aligned, and has the bytes that its layout needs"),
    ("the tables are checked before the buffers", "LOAD", 0, "load.c",
     "s = load_buffers(&c);", "s = load_tables(&c);", "the stages run in order, each once"),
    ("a byte of the blob is fetched twice", "LOAD", 0, "load.c",
     "        s = load_ops(&c);\n",
     "        a[lay.blob_off + blob_len - 1u] = blob[blob_len - 1u];\n        s = load_ops(&c);\n",
     "a stage finds the blob's copy at blob_off, and nothing else is written"),
    ("a blob may be twice as long", "LOAD", 0, "load.c",
     "if (blob_len > FCP_MAX_BLOB_BYTES) {\n        return FCP_E_BLOB_SIZE;",
     "if (blob_len > 2u * FCP_MAX_BLOB_BYTES) {\n        return FCP_E_BLOB_SIZE;",
     "the blob is no longer than any may be"),
    ("the ops' status is dropped", "LOAD", 0, "load.c",
     "s = load_ops(&c);", "(void)load_ops(&c);", "a plan is given only by all four"),
    ("the stage blocks are forgotten at the end", "LOAD", 0, "load.c",
     "    pl->self = pl;\n", "    pl->self = pl;\n    pl->exec_work_elems = pl->work_elems;\n",
     "and else as the last stage left it"),
    ("the count of ops is not looked at", "LOAD", 0, "load.c",
     "if (s == FCP_OK && pl->n_ops > lay.max_ops) {", "if (s == FCP_OK && pl->n_ops > FCP_MAX_OPS) {",
     "the arena has room for the ops"),
    ("I1 writes an interval before O1 reads raw_ok", "OPS", 0, "load.c",
     "    const uint32_t no = pl->n_ops;\n    for", "    const uint32_t no = pl->n_ops;\n"
     "    load_sets early = {(load_ivl *)(pl->arena + pl->ivl_off), 2u * (uint64_t)no + 2u, 0};\n"
     "    load_sets_add(&early, 0, 0, pl->n);\n    for", "raw_ok is read before I1 takes its room"),
    ("the ops are decoded after the checks", "OPS", 0, "load.c",
     ("    load_decode_ops(c);\n    const fcp_op_d *ops",
      "            pl->exec_work_elems = pl->work_elems + FCP_STAGE_ELEMS;\n        }\n    }\n"),
     ("    const fcp_op_d *ops",
      "            pl->exec_work_elems = pl->work_elems + FCP_STAGE_ELEMS;\n        }\n    }\n"
      "    load_decode_ops(c);\n"), "the ops are decoded before they are read"),
    ("the ops are decoded again after I1", "OPS", 0, "load.c",
     "    /* F1: OUT", "    load_decode_ops(c);\n    /* F1: OUT",
     "the ops are decoded once, before I1 takes raw_ok's room"),
    ("O1 forgets the cap of a stride", "OPS", 0, "load.c",
     "if (slots[i]->strides[d] > FCP_MAX_FIELD) {", "if (slots[i]->strides[d] > 2u * FCP_MAX_FIELD) {",
     "CORNER's range, which O1 gives"),
    ("D1 looks at a copy of the op", "OPS", 0, "load.c",
     D1_CALL, "        const fcp_op_d copy = ops[k];\n" + D1_CALL.replace("&ops[k]", "&copy"),
     "D1 looks at one of the plan's ops"),
    ("I1 takes the room of 4096 ops", "OPS", 0, "load.c",
     "    load_sets sets = {\n        .v = (load_ivl *)(pl->arena + pl->ivl_off), .cap = 2u * (uint64_t)no + 2u,",
     "    pl->n_ops = FCP_MAX_OPS;\n    load_sets sets = {\n        .v = (load_ivl *)(pl->arena + pl->ivl_off), "
     ".cap = 2u * (uint64_t)pl->n_ops + 2u,", "I1's intervals have the room that parts_ok gives them"),
    ("I1 starts with more intervals than its room", "OPS", 0, "load.c",
     ".cap = 2u * (uint64_t)no + 2u, .count = 0};", ".cap = 2u * (uint64_t)no + 2u, .count = pl->n};",
     "I1's intervals have the room that parts_ok gives them"),
    ("O2 lets an INDEXED slot name a COMPLEX table", "OPS", 0, "load.c",
     "return s->index < pl->n_tables && pl->tables[s->index].kind == FCP_TAB_INDEX_U32;",
     "return s->index < pl->n_tables;", "an op that passes O1 to D3 meets op_ok"),
    ("O3 lets a corner be the length", "OPS", 0, "load.c",
     "if (bad || hi >= load_slot_limit(pl, slots[i], is_table)) {",
     "if (bad || hi > load_slot_limit(pl, slots[i], is_table)) {", KEPT),
    ("O3 leaves out op 4095", "OPS", 0, "load.c",
     "        const fcp_slot_d *slots[3] = {", "        if (k == 4095u) {\n            continue;\n        }\n"
     "        const fcp_slot_d *slots[3] = {", KEPT),
    ("O3 stops after a ZERO", "OPS", 0, "load.c", O3_ENDS,
     O3_ENDS + "        if (op->opcode == FCP_OP_ZERO) {\n            break;\n        }\n",
     "a loop over the ops ends after the last"),
    ("D3 stops after a ZERO", "OPS", 0, "load.c", D3_ENDS,
     D3_ENDS + "        if (op->opcode == FCP_OP_ZERO) {\n            break;\n        }\n",
     "a loop over the ops ends after the last"),
    ("O3 leaves out the op after a ZERO", "OPS", 0, "load.c", O3_ENDS,
     O3_ENDS + "        k += op->opcode == FCP_OP_ZERO;\n", KEPT),
    ("O3 asks for the corner of a slot without elements", "OPS", 0, "load.c",
     "            if (slots[i]->kind == FCP_SLOT_NONE) {\n                continue;\n            }\n            uint32_t bad",
     "            uint32_t bad", "CORNER's range, which O1 gives"),
    ("O3 finds a corner with an overflow noted", "OPS", 0, "load.c",
     "            uint32_t bad = 0;\n            uint64_t hi", "            uint32_t bad = 1;\n            uint64_t hi",
     "a corner starts with no overflow noted"),
    ("I1 writes its intervals over the ops", "OPS", 0, "load.c",
     ".v = (load_ivl *)(pl->arena + pl->ivl_off)", ".v = (load_ivl *)(pl->arena + pl->ops_off)",
     "I1's intervals have the room that parts_ok gives them"),
    ("W(P) lands in the plan's length", "OPS", 0, "load.c",
     "    pl->work = work;\n", "    pl->n = (uint32_t)work;\n",
     "the plan and its ops are as they were"),
    ("the corner leaves out the last element", "CORNER", 0, "load.c",
     "count[FCP_MAX_DIMS] = e;", "count[FCP_MAX_DIMS] = 1;", "a term of the corner"),
    ("an address uses another dimension's stride", "CORNER", 0, "exec.c",
     "v->i[3] * s->strides[3]", "v->i[3] * s->strides[2]",
     "a term of an address, at most the corner's"),
    ("SRC's corner counts one element", "CORNER", 0, "load.c",
     "    count[FCP_MAX_DIMS] = e;\n", "    count[FCP_MAX_DIMS] = s == &op->src ? 1u : e;\n",
     "a term of the corner"),
    ("OUT starts one element late in place", "SPANS", 0, "exec.c",
     OUT_SPAN, OUT_SPAN.replace("c->out_re", "c->out_re + (c->in_re == c->out_re ? 1u : 0u)"),
     "a DST's array is its buffer"),
    ("OUT starts one element late without a work area", "SPANS", 0, "exec.c",
     OUT_SPAN, OUT_SPAN.replace("c->out_re", "c->out_re + (c->work_re == 0 ? 1u : 0u)"),
     "a DST's array is its buffer"),
    ("DST's last element is written past its array", "SPANS", 0, "exec.c",
     "    return w->indexed ? w->ix.v[q] : q;\n",
     "    return w->indexed ? w->ix.v[q] : (w->s.len > 1u && q == w->s.len - 1u ? q + 1u : q);\n",
     "an AFFINE element is at its address"),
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
    ("an index table's first entry is written as it is found", "SPANS", 0, "exec.c",
     "    const uint32_t *v = (const uint32_t *)(pl->arena + pl->blob_off + e->data);\n",
     "    const uint32_t *v = (const uint32_t *)(pl->arena + pl->blob_off + e->data);\n"
     "    pl->arena[pl->blob_off + e->data + 3u] = 0x7F;\n",
     "finding an op's arrays and elements changes nothing"),
    ("OUT's first element is cleared as DST is found", "SPANS", 0, "exec.c",
     "    const fcp_buf_d *b = &c->pl->buffers[id];\n",
     "    c->out_re[0] = 0.0;\n    const fcp_buf_d *b = &c->pl->buffers[id];\n",
     "finding an op's arrays and elements changes nothing"),
    ("an address moves its slot", "SPANS", 0, "exec.c",
     "    return s->off + v->i[0]", "    ((fcp_slot_d *)(uintptr_t)s)->off += 1u;\n    return s->off + v->i[0]",
     "finding an address or an element changes no slot"),
    ("the root's index reaches r", "ROOTS", 0, "exec.c", "if (m >= r) {", "if (m > r) {", KEPT),
    ("a root's number wraps at the stage block's length", "ROOTS", 0, "exec.c",
     "            if (m >= r) {\n                m -= r;\n",
     "            if (m >= ak->len) {\n                m -= ak->len;\n", KEPT),
    ("the roots are the inputs, if as many", "ROOTS", 0, "exec.c",
     "    for (uint64_t k = 0; k < r; ++k) {\n        double sr = 0.0;",
     "    const exec_rspan own = {.len = ak->len, .re = ak->re, .im = ak->im};\n"
     "    roots = roots->len == own.len ? &own : roots;\n"
     "    for (uint64_t k = 0; k < r; ++k) {\n        double sr = 0.0;", "a root is read in the table's arrays"),
    ("a GENERIC DFT clears its first input", "ROOTS", 0, "exec.c",
     "    for (uint64_t k = 0; k < r; ++k) {\n        double sr = 0.0;",
     "    ak->re[0] = 0.0;\n    for (uint64_t k = 0; k < r; ++k) {\n        double sr = 0.0;",
     "a GENERIC DFT writes nothing but stage block B"),
    ("fcp_plan_n writes op 0's record", "TOP", 0, "load.c",
     "    return plan->n;\n", "    plan->arena[plan->ops_off + 40u] = 0xFF;\n    return plan->n;\n",
     "asking for a plan's values changes nothing"),
    ("fcp_execute writes op 0's record", "TOP", 0, "exec.c",
     "    const exec_ctx c = {.pl = pl,",
     "    pl->arena[pl->ops_off + 40u] = 0xFF;\n    const exec_ctx c = {.pl = pl,",
     "an op finds the plan and its arena as fcp_execute did"),
    ("a call that is refused clears OUT", "TOP", 0, "exec.c",
     "        if (p[k] % 8u != 0u) {\n", "        if (p[k] % 8u != 0u) {\n            out_re[0] = 0.0;\n", MEMORY),
    ("the stage blocks are not asked for", "TOP", 0, "exec.c",
     "work_elems < pl->exec_work_elems", "work_elems < pl->work_elems",
     "only a loaded plan with its own lengths runs"),
    ("a NULL array is let through", "TOP", 0, "exec.c",
     "if (in_re == NULL || in_im == NULL || out_re", "if (in_re == NULL || out_re",
     "no array that an op runs on is NULL"),
    ("an INDEXED SRC goes to exec_dft_affine", "TOP", 0, "exec.c",
     "op->dst.kind == FCP_SLOT_INDEXED ||\n                op->src.kind == FCP_SLOT_INDEXED) {",
     "op->dst.kind == FCP_SLOT_INDEXED) {", "an op goes to the function for its kind"),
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
    ("the second stage block is one block further", "SPANS", 0, "exec.c",
     "(uint64_t)FCP_MAX_RADIX * block;", "(uint64_t)FCP_MAX_RADIX * (block + 1u);",
     "a stage block lies past the plan's SCRATCH, in the work area"),
    ("staging gathers past its block", "RUN", 2, "exec.c",
     GATHER[0], GATHER[0].replace("[j]", "[j + r]"), MEMORY),
    ("staging writes into the plan's SCRATCH", "FRAME", 2, "exec.c",
     GATHER[1], GATHER[1] + "                        if (c->pl->work_elems != 0u) {\n"
     "                            c->work_re[0] = 0.0;\n                        }\n",
     "Check that c->work_re[(signed long int)0] is assignable", FRAMED, "j"),
    ("a static moves SRC's reads after the first iteration", "RUN", 4, "exec.c",
     COPY_READS + "                        const double xr = x.s.re[ex];\n"
     "                        const double xi = x.s.im[ex];\n                        const uint64_t ey",
     "                        static uint64_t late;\n" + COPY_READS.replace(";\n", " + late;\n") +
     "                        late = 1u;\n                        const double xr = x.s.re[ex];\n"
     "                        const double xi = x.s.im[ex];\n                        const uint64_t ey", MEMORY),
    ("i0 passes its count", "RUN", 4, "exec.c",
     "iv.i[0] < op->counts[0]; ++iv.i[0]) {\n                    switch",
     "iv.i[0] <= op->counts[0]; ++iv.i[0]) {\n                    switch",
     "an address of one of the op's invocations"),
    ("an index depends on what a loop wrote", "RUN", 2, "exec.c",
     "                    for (uint64_t j = 0; j < r; ++j) {\n"
     "                        const uint64_t e = exec_elem_r(&x, exec_addr(&op->src, &iv, j));",
     "                    sa.re[0] = 0.0;\n                    for (uint64_t j = 0; j < r; ++j) {\n"
     "                        const uint64_t e = exec_elem_r(&x, exec_addr(&op->src, &iv, j)) +\n"
     "                                           (sa.re[0] != 0.0);", MEMORY),
    ("the scatter loop sets an outer counter", "FRAME", 2, "exec.c",
     "y.s.im[e] = res->im[k];\n", "y.s.im[e] = res->im[k];\n                        iv.i[3] = 0;\n",
     "Check that iv.i[(signed long int)3] is assignable", FRAMED, "k"),
    ("DST takes SRC's index table, if as long", "RUN", 4, "exec.c", AUX_KIND, SWAP_IX + AUX_KIND,
     "an entry of the slot's own table"),
    ("so does a staged DST", "RUN", 2, "exec.c",
     "    const uint32_t has_aux = generic || tw != 0u;\n",
     SWAP_IX + "    const uint32_t has_aux = generic || tw != 0u;\n", "an entry of the slot's own table"),
    ("AUX is read in SRC's arrays, if as long", "RUN", 7, "exec.c",
     "    exec_inv iv = {{0, 0, 0, 0}};\n    for (iv.i[3] = 0; iv.i[3] < op->counts[3]; ++iv.i[3]) {\n"
     "        for (iv.i[2] = 0; iv.i[2] < op->counts[2]; ++iv.i[2]) {\n"
     "            for (iv.i[1] = 0; iv.i[1] < op->counts[1]; ++iv.i[1]) {\n"
     "                for (iv.i[0] = 0; iv.i[0] < op->counts[0]; ++iv.i[0]) {\n                    switch",
     SAME % ("a.s", "x.s", "a.s", "x.s") +
     "    exec_inv iv = {{0, 0, 0, 0}};\n    for (iv.i[3] = 0; iv.i[3] < op->counts[3]; ++iv.i[3]) {\n"
     "        for (iv.i[2] = 0; iv.i[2] < op->counts[2]; ++iv.i[2]) {\n"
     "            for (iv.i[1] = 0; iv.i[1] < op->counts[1]; ++iv.i[1]) {\n"
     "                for (iv.i[0] = 0; iv.i[0] < op->counts[0]; ++iv.i[0]) {\n                    switch",
     "AUX's elements are in AUX's arrays"),
    ("SRC is read in AUX's arrays, if as long", "RUN", 2, "exec.c",
     STAGE_B, STAGE_B + SAME % ("a", "x.s", "x.s", "a"), "SRC's elements are in SRC's arrays"),
    ("staging goes through DST's arrays, if as long", "RUN", 2, "exec.c",
     STAGE_B, STAGE_B + SAME % ("y.s", "sa", "sa", "y.s"), "a staged element is in a stage block"),
    ("the scatter goes to stage block B, if as long", "RUN", 2, "exec.c",
     STAGE_B, STAGE_B + SAME % ("y.s", "sb", "y.s", "sb"), "DST's elements are in DST's arrays"),
    ("a GENERIC DFT writes over its inputs", "RUN", 2, "exec.c",
     "exec_generic(&sb, &sa, &a, &op->aux, r);", "exec_generic(&sa, &sa, &a, &op->aux, r);",
     "a GENERIC DFT goes from stage block A to B, with AUX's table"),
    ("a staged run is on stage block B", "RUN", 2, "exec.c",
     (".yr = sa.re,", ".yi = sa.im,"), (".yr = sb.re,", ".yi = sb.im,"), "a staged run is on stage block A"),
    ("every run starts at DST's first element", "RUN", 1, "exec.c",
     (".yr = y.re + yo,", ".yi = y.im + yo,"), (".yr = y.re,", ".yi = y.im,"),
     "a run writes DST's arrays, from its invocation's address"),
    ("a run reads DST's arrays, if as long as SRC's", "RUN", 1, "exec.c",
     (".xr = x.re + xo,", ".xi = x.im + xo,"),
     (".xr = (x.len == y.len ? y.re : x.re) + xo,", ".xi = (x.len == y.len ? y.im : x.im) + xo,"),
     "a run reads SRC's arrays, from its invocation's address"),
    ("a run's twiddles are SRC, if as long", "RUN", 1, "exec.c",
     (".ar = tw != 0u ? a.re + ao : 0,\n                    .ai = tw != 0u ? a.im + ao : 0,\n"
      "                    .count = op->counts[0],",),
     (".ar = tw != 0u ? (a.len == x.len ? x.re : a.re) + ao : 0,\n"
      "                    .ai = tw != 0u ? (a.len == x.len ? x.im : a.im) + ao : 0,\n"
      "                    .count = op->counts[0],",),
     "a run's twiddles are AUX's table, from its invocation's address"),
    ("an op writes the plan by way of an integer", "RUN", 4, "exec.c",
     AUX_KIND, "    ((struct fcp_plan *)(uintptr_t)c->pl)->n_ops += 1u;\n" + AUX_KIND,
     "an op changes nothing in the plan, itself or the call"),
    ("an op writes a field of its own that nothing reads", "RUN", 4, "exec.c",
     AUX_KIND, "    ((fcp_op_d *)(uintptr_t)op)->ndims = 9u;\n" + AUX_KIND,
     "an op changes nothing in the plan, itself or the call"),
    ("DST's arrays start one element late in place", "RUN", 4, "exec.c",
     AUX_KIND, "    if (c->in_re == c->out_re) {\n        y.s.re += 1;\n    }\n" + AUX_KIND,
     "DST's elements are in DST's arrays"),
    ("DST's arrays start one element late if they are SRC's", "RUN", 4, "exec.c",
     AUX_KIND, "    if (x.s.re == y.s.re) {\n        y.s.len -= 1u;\n        y.s.re += 1;\n"
     "        y.s.im += 1;\n    }\n" + AUX_KIND, "DST's elements are in DST's arrays"),
    ("DST's index table starts one entry late if it is SRC's", "RUN", 4, "exec.c",
     AUX_KIND, "    if (y.indexed != 0u && x.ix.v == y.ix.v) {\n        y.ix.v += 1;\n    }\n" + AUX_KIND,
     "an entry of the slot's own table"),
    ("an op writes into DST's index table", "RUN", 4, "exec.c",
     AUX_KIND, "    if (y.indexed != 0u) {\n        ((uint32_t *)(uintptr_t)y.ix.v)[0] = 0;\n    }\n" + AUX_KIND,
     "an op writes nothing to the arrays that it reads"),
    ("an op writes to OUT, whatever its DST", "RUN", 4, "exec.c",
     AUX_KIND, "    c->out_re[0] = 0.0;\n" + AUX_KIND, MEMORY),
    ("an op writes a byte of the arena", "RUN", 4, "exec.c",
     AUX_KIND, "    c->pl->arena[0] = 0;\n" + AUX_KIND, MEMORY),
    ("an address depends on another op's stage blocks", "RUN", 4, "exec.c",
     COPY_READS + COPY_VALUES + "const uint64_t ey = ", COPY_READS + COPY_VALUES +
     "const uint64_t ey = (c->pl->exec_work_elems != c->pl->work_elems) + ", MEMORY),
    ("an address depends on whether SRC has changed", "RUN", 4, "exec.c",
     COPY_READS + COPY_VALUES + "const uint64_t ey = ",
     COPY_READS + COPY_VALUES + "const uint64_t ey = (x.s.re[ex] < xr) + ", MEMORY),
    ("COPY reads through a copy of SRC's arrays", "RUN", 4, "exec.c",
     COPY_READS + COPY_VALUES + "const uint64_t ey = ",
     COPY_READS + "                        const exec_rspan other = x.s;\n" +
     COPY_VALUES.replace("x.s.", "other.") + "const uint64_t ey = ",
     "the tool stops: core/exec.c: exec_elementwise has the subscripts"),
    ("ADDB takes its AUX for a table", "RUN", 7, "exec.c",
     "exec_resolve_read(c, &op->aux, aux_kind == 1u)", "exec_resolve_read(c, &op->aux, aux_kind != 0u)",
     "AUX names a COMPLEX table"),
]

# The codelets: every radix, twiddle kind, direction and in place or not.
RADICES = (2, 3, 4, 5, 7, 8, 16)
TWIDDLES = (("none", 0), ("in", 1), ("out", 2))
INDEX = re.compile(r"\[(?:(i)(?: \* ([yxa]s))? \+ )?(\d+) \* (([yxa])j)\]")
CODELET = re.compile(r"^static void (fcp_dft\w+)\(const fcp_dft_run \*run\)\n\{\n.*?^\}\n", re.M | re.S)
INDEX_CALLS = ("prove_index_y", "prove_index_x", "prove_index_a")
STOPS = "the tool stops: "  # a control of the tool's own checks of the text
CODELET_MUTANTS = [
    ("a statement moves the loop's counter", (4, 1, 0, 0), "const double t16 = t1 + t9;",
     "const double t16 = t1 + t9 + (double)(i++);", STOPS + "core/codelets/codelets.c: a loop has the statement"),
    ("the loop runs once too often", (4, 1, 0, 0), "for (uint64_t i = 0; i < n; ++i) {",
     "for (uint64_t i = 0; i <= n; ++i) {", "an index of the run's own invocations and strides"),
    ("an index passes the radix", (16, 0, 1, 1), "yi[i * ys + 15 * yj]", "yi[i * ys + 16 * yj]",
     "an index of the run's own invocations and strides"),
    ("the dispatcher runs another codelet", (4, 1, 0, 0), "        fcp_dft4_fwd_in(run);",
     "        fcp_dft4_fwd_in_ip(run);", NO_BODY + "fcp_dft4_fwd_in_ip"),
    ("a codelet clears its first input", (4, 1, 0, 0), "    for (uint64_t i = 0; i < n; ++i) {",
     "    *(double *)(uintptr_t)xr = 0.0;\n    for (uint64_t i = 0; i < n; ++i) {",
     "a codelet writes nothing to what it reads"),
    ("a codelet writes into its run", (2, 0, 0, 0), "    const uint64_t n = run->count;\n",
     "    const uint64_t n = run->count;\n    ((fcp_dft_run *)(uintptr_t)run)->ylen = 0;\n",
     "a codelet does not change its run"),
    ("a codelet in place runs once too often if it is given SRC", (2, 0, 0, 1),
     "    const uint64_t n = run->count;\n",
     "    const uint64_t n = run->count + (run->xr != 0 ? 1u : 0u);\n",
     "an index of the run's own invocations and strides"),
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


# The assumptions. proofs/cbmc/assumptions.txt has a row for each fact that a part takes for granted, with
# what proves it. A row starts with its kind and its place:
#   assume F N   the N-th __CPROVER_assume of the harness's function F
#   gives F      a value or an effect that the stand-in F gives without computing it
#   object ...   something that is an object of its own here, and part of a larger one in the core
# and has the lines fact, by, states and when. What by says must be there:
#   PART "text"  an assertion of the harness that holds in PART's proof
#   tool f       a check of the source's text, by the function f below
#   caller "text", read "text"  a sentence of docs/guarantee.md: the caller's side, or a step that is read
#   choice       no fact: it only picks the one that a run looks at, and every one is picked in some run
#   wider        no fact: here more can happen than in the core, or more is reported
ROW = re.compile(r"^(assume|gives|object) +(\S.*)\n((?:  .*\n)+)", re.M)
EVIDENCE = re.compile(r'(choice|wider)|(tool) (\w+)|(\w+) "([^"]*)"')
FIELDS = ["fact", "by", "states", "when"]


def functions_of(text, file):
    """The functions of a harness, with their bodies. harness() has its part's name before it, and so has a
    function of codelet_harness.c."""
    codelets = file == "codelet_harness.c"
    part, out = "codelet", []
    for m in re.finditer(r"^#if(?:def)? (?:FCP_CBMC_PART == )?(\w+)|^(#else)|"
                         r"^\w[\w ]*? \*?(\w+)\([^;{}]*?\)\n\{\n(.*?)^\}\n|"
                         r"^#define (PROVE_\w+)\(V\)(.*?[^\\])\n", text, re.M | re.S):
        if m[1] or m[2]:
            part = "INDEX" if m[1] == "FCP_CBMC_INDEX" else "codelet" if codelets else m[1]
        else:
            name, body = (m[3], m[4]) if m[3] else (m[5].lower(), m[6])
            out.append(("%s %s" % (part, name) if codelets or name == "harness" else name, body))
    return out


def check_table(table, harnesses, guarantee, own):
    """What is wrong with the table of the assumptions, and the (part, text) that its rows rest on. harnesses:
    the text of each by its file name; own: this file's text."""
    wrong, rests, have = [], [], set()
    texts = {f: re.sub(r'"\s*"', "", re.sub(r"\s*\\?\n\s*", " ", t)) for f, t in harnesses.items()}
    sentences = re.sub(r"\s+", " ", re.sub(r"^> ?", "", guarantee, flags=re.M))
    body = re.sub(r"^#.*\n", "", table, flags=re.M)
    if ROW.sub("", body).strip():
        wrong.append("not a row: %r" % ROW.sub("", body).strip()[:80])
    for kind, places, lines in ROW.findall(body):
        row = "%s %s" % (kind, places)
        fields = re.findall(r"^  (\w+) +(.*\n(?: {4,}.*\n)*)", lines, re.M)
        if [f for f, _ in fields] != FIELDS:
            wrong.append("%s: its lines are not %s" % (row, ", ".join(FIELDS)))
            continue
        for place in [places] if kind == "object" else places.split(", "):
            if (kind, place) in have:
                wrong.append("%s: twice" % row)
            have.add((kind, place))
        by = re.sub(r"\s+", " ", fields[1][1]).strip()
        for evidence in by.split("; "):
            m = EVIDENCE.fullmatch(evidence)
            if not m:
                wrong.append("%s: %r is no evidence" % (row, evidence))
            elif m[2]:
                if "def %s(" % m[3] not in own:
                    wrong.append("%s: the tool has no %s" % (row, m[3]))
            elif m[4] in ("caller", "read"):
                if m[5] not in sentences:
                    wrong.append("%s: docs/guarantee.md does not say %r" % (row, m[5]))
            elif m[4]:
                file = "codelet_harness.c" if m[4] in ("INDEX", "codelet") else "exec_harness.c"
                if m[4] not in EVERY or (m[5] != FRAMED and '"%s")' % m[5] not in texts[file]):
                    wrong.append("%s: %s asserts no %r" % (row, m[4], m[5]))
                rests.append((m[4], m[5]))
    need = set()
    for file, text in harnesses.items():
        functions = functions_of(text, file)
        found = 0
        for name, function in functions:
            n = function.count("__CPROVER_assume(")
            found += n
            need |= {("assume", "%s %d" % (name, k + 1)) for k in range(n)}
            if re.search(r"\b(prove_\w+|fcp_codelet_run|__builtin_fma)$", name):
                need.add(("gives", name))
        if found != text.count("__CPROVER_assume("):
            wrong.append("%s: an assumption is in no function" % file)
    wrong += ["no row for: %s %s" % x for x in sorted(need - have)]
    wrong += ["a row for nothing: %s %s" % x for x in sorted(have - need) if x[0] == "assume"]
    return wrong, rests


def table_job():
    """The table as it is, and the control: five faults in it or in the harness, which must each be seen."""
    table = read(os.path.join(PROOFS, "assumptions.txt"))
    texts = {f: read(os.path.join(PROOFS, f)) for f in ("exec_harness.c", "codelet_harness.c")}
    rest = (read(os.path.join(ROOT, "docs", "guarantee.md")), read(os.path.abspath(__file__)))
    wrong, rests = check_table(table, texts, *rest)
    first = 'OPS "an op that passes O1 to D3 meets op_ok"'
    e, line = "exec_harness.c", "    __CPROVER_assume(plan_ok(&plan));\n"
    faults = {
        "a text that no part asserts": (table.replace(first, first[:-1] + '!"'), texts),
        "an assertion that is gone": (table, {**texts, e: texts[e].replace("meets op_ok", "is fine")}),
        "an assumption with no row": (table, {**texts, e: replaced(texts[e], line, line + line, e)}),
        "a row for no assumption": (table.replace("assume  RUN harness 1", "assume  RUN harness 9"), texts),
        "a stand-in with no row": (table, {**texts, e: texts[e].replace("prove_stage(", "prove_block_of(")})}
    missed = [what for what, (a, b) in faults.items() if len(check_table(a, b, *rest)[0]) <= len(wrong)]
    return wrong + ["the control %r is not seen" % x for x in missed], rests


def replaced(text, old, new, what):
    for a, b in ((old, new),) if isinstance(old, str) else zip(old, new):
        if text.count(a) != 1:
            raise RuntimeError("%s: %r occurs %d times, not once" % (what, a, text.count(a)))
        text = text.replace(a, b)
    return text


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


def ops_apart(text):
    """core/load.c with the ops of load_ops named to the harness. A check over the ops looks at one op, any
    one, and passes over the others."""
    start = text.index("static fcp_status load_ops(")
    f1, end = text.index("    /* F1: OUT", start), text.index("\n}\n", start)
    head, first = "for (uint32_t k = 0; k < no; ++k) {", "for (uint32_t k = prove_first(no); k < no; ++k) {"
    over = first + " if (prove_other(k)) { continue; }"
    checks = apart_by(re.escape(head), over, re.escape(over), head, 11, text[start:f1], "core/load.c")
    each = first + " prove_other(k);"  # the one after F1 does its work for every op
    rest = apart_by(re.escape(head), each, re.escape(each), head, 1, text[f1:end], "core/load.c")
    whole = apart_by(r"(?<!\w)(ops|raw_ok)\[k\]", r"prove_\1(\1, k)[0]",
                     r"prove_\w+\((ops|raw_ok), k\)\[0\]", r"\1[k]", 24, checks + rest, "core/load.c")
    return text[:start] + whole + text[end:]


def decoding_apart(text):
    """core/load.c with the record and the word that load_decode_ops writes named to the harness."""
    return calls(text, [("fcp_op_d *op = &ops[k];\n        op->opcode",
                         "fcp_op_d *op = prove_record(ops, k);\n        op->opcode"),
                        ("raw_ok[k] = ok;", "prove_word(raw_ok, k)[0] = ok;")], "core/load.c")


def plan_apart(text):
    """core/load.c with the plan that fcp_load lays over the arena named to the harness."""
    edit = ("struct fcp_plan *pl = (struct fcp_plan *)a;", "struct fcp_plan *pl = prove_plan(a);")
    return calls(text, [edit], "core/load.c")


def data_apart(text):
    """core/load.c with T4's table named to the harness."""
    edit = ("uint8_t *base = pl->arena + pl->blob_off + e->data;",
            "uint8_t *base = pl->arena + pl->blob_off + prove_data(t, e->data);")
    return calls(text, [edit], "core/load.c")


def apart_by(pattern, new, undo, old, count, text, what):
    """The text with each match of pattern written as new. There are count of them, and undone it is the
    text."""
    out, n = re.subn(pattern, new, text)
    if n != count:
        raise RuntimeError("%s: %d places to edit, not %d" % (what, n, count))
    if re.sub(undo, old, out) != text:
        raise RuntimeError("%s: the edits do not go back to the file" % what)
    return out


ELEMENTS_OF = {"ROOTS": ["exec_generic"], "RUN": ["exec_dft_affine", "exec_dft_staged", "exec_elementwise"]}
ELEMENTS_OF["FRAME"] = ELEMENTS_OF["RUN"]
ELEMENTS = {"x.s": "src", "a.s": "aux", "y.s": "dst", "sa": "block", "res": "block",
            "roots": "aux", "ak": "a", "bk": "b"}  # in core/exec.c


def elements_apart(text, functions, strict):
    """core/exec.c with the arrays named to the harness wherever one of the functions uses an element: an
    x.s.re[e] is written prove_src(&x.s)->re[e]. If strict, they have no other subscript but of a counter,
    a count or a stride."""
    def call(m):
        return "prove_%s(%s%s)->%s[" % (ELEMENTS[m[1]], "&" if m[2] == "." else "", m[1], m[3])

    def back(m):
        return "%s%s%s[" % (m[2], "." if m[1] else "->", m[3])

    pattern = r"(?<![\w.])(%s)(\.|->)(re|im)\[" % "|".join(map(re.escape, ELEMENTS))
    for function in functions:
        body = re.search(r"^static \w+ %s\(.*?^\}\n" % function, text, re.M | re.S)
        out = re.sub(pattern, call, body[0])
        if re.sub(r"prove_\w+\((&?)([\w.]+)\)->(re|im)\[", back, out) != body[0]:
            raise RuntimeError("core/exec.c: the elements do not go back to the file")
        left = re.findall(r"\S*(?<!\)->re)(?<!\)->im)(?<!\.i)(?<!->counts)(?<!\.strides)\[", out)
        if strict and left:
            raise RuntimeError("core/exec.c: %s has the subscripts %s" % (function, left))
        text = text[:body.start()] + out + text[body.end():]
    return text


def products_apart(text):
    """core/exec.c with the products of exec_addr and exec_generic as calls."""
    return apart_by(r"\b(v->i\[\d\]|j|m) \* (s->strides\[\d\]|s->inner|aux->inner)", r"prove_product(\1, \2)",
                    r"prove_product\(([^,()]+), ([^,()]+)\)", r"\1 * \2", 6, text, "core/exec.c")


def loops_apart(text, frame=(None, None)):
    """core/exec.c with each loop of the functions that run an op as one iteration of any number. The one
    that frame names, by its function and counter, stays a loop."""
    def one(m):
        if m[2] == kept:
            return m[0]
        return "%s%s = prove_any(&iv, %s); if (%s %s %s) {" % (m[1], m[2], m[3] or "0", m[2], m[4], m[5])

    loop = r"for \(((?:uint64_t )?)(iv\.i\[(\d)\]|j|k) = 0; \2 (<=?) (\S+); \+\+\2\) \{"
    undo = r"((?:uint64_t )?)(\S+) = prove_any\(&iv, \d\); if \(\2 (<=?) (\S+)\) \{"
    old = r"for (\1\2 = 0; \2 \3 \4; ++\2) {"
    for function, counters, _ in dict.fromkeys(FRAMES.values()):
        body = re.search(r"^static \w+ %s\(.*?^\}\n" % function, text, re.M | re.S)
        kept = frame[1] if function == frame[0] else None
        text = text[:body.start()] + apart_by(loop, one, undo, old, len(counters), body[0],
                                              "core/exec.c") + text[body.end():]
    return text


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


def codelet_loops_apart(text):
    """The codelets with each loop as one iteration of any number, DST's arrays with any values. An
    iteration writes nothing else: each of its statements sets a new const double or one element of DST, from
    elements and constants, with no ++, no -- and no call but __builtin_fma."""
    for m in re.finditer(r"; \+\+i\) \{\n(.*?)^ *\}\n", text, re.M | re.S):
        for line in m[1].rstrip("\n").split(";\n"):
            code = re.sub(r"/\*.*?\*/", "", line)
            if (not re.fullmatch(r" *(const double \w+|y[ri]\[[^][]*\]) = [^;=]*;?", code) or
                    re.search(r"\+\+|--|&", code) or
                    set(re.findall(r"(\w+)\s*\(", code)) - {"__builtin_fma", *INDEX_CALLS}):
                raise RuntimeError("core/codelets/codelets.c: a loop has the statement %r" % line)
    return apart_by(r"for \(uint64_t i = 0; i (<=?) n; \+\+i\) \{",
                    r"uint64_t i = prove_any(yr, yi); if (i \1 n) {",
                    r"uint64_t i = prove_any\(yr, yi\); if \(i (<=?) n\) \{",
                    r"for (uint64_t i = 0; i \1 n; ++i) {", 154, text, "core/codelets/codelets.c")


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
                      for v in "yxa") + "uint64_t prove_any(double *re, double *im);\n"
    return replaced(text, '#include "codelets.h"\n', '#include "codelets.h"\n' + declare, "codelets.c")


APART = {"TABLES": ("load.c", data_apart), "OPS": ("load.c", ops_apart),
         "DECODE": ("load.c", decoding_apart), "LOAD": ("load.c", plan_apart),
         "CORNER": ("exec.c", products_apart),
         "ROOTS": ("exec.c", products_apart), "RUN": ("exec.c", loops_apart)}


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


def plan_of_loops(goto, part, mutant, contracts_of):
    """The loops to unroll, as name:bound, and the contracts of the others, as goto-instrument reads them."""
    unroll, functions = [], {}
    for name, line in loops_of(goto):
        if mutant:  # it may change a loop's test
            line = line.replace(" <= ", " < ")
        function, _, number = name.rpartition(".")
        contract = [c for c in contracts_of.get(function, []) if c[0] == number and re.search(c[1], line)]
        bounds = [bound for n, pattern, bound in LOOPS if re.fullmatch(n, name) and re.search(pattern, line)]
        if len(contract) + len(bounds) != 1:
            raise RuntimeError("loop %s (%r) has %d bounds and contracts, not 1" % (
                name, line, len(contract) + len(bounds)))
        if bounds:
            unroll.append("%s:%d" % (name, bounds[0]))
            continue
        _, _, invariant, assigns, names = contract[0]
        loops = functions.setdefault(function, [])
        # Its number once the others are unrolled.
        spec = {"loop_id": str(len(loops)), "invariants": invariant, "assigns": assigns}
        names = ["%s,%s::%s" % (v, function, x) for v, x in {**NAMES.get(function, {}), **names}.items()]
        names += ["%s,%s" % (g, g) for g in GHOSTS.get(part, ())]
        if names:
            spec["symbol_map"] = ";".join(names)
        loops.append(spec)
    return unroll, {"functions": [{f: loops} for f, loops in functions.items()]}


def instrument(d, part, sources, contracts, mutant=False):
    """The program to prove: sources compiled, functions replaced, and no loop left."""
    goto = [os.path.join(d, "%d.goto" % k) for k in range(4)]
    run([TOOLS["goto-cc"], "-o", goto[0], *sources, "--function", "harness"])
    tool = TOOLS["goto-instrument"]
    replace = [x for old, new in PARTS.get(part, {}).get("replace", {}).items()
               for x in ("--replace-calls", "%s:%s" % (old, new))]
    run([tool, *replace, "--drop-unused-functions", goto[0], goto[1]])
    unroll, contracts = plan_of_loops(goto[1], part, mutant, contracts)
    if unroll:
        run([tool, "--unwindset", ",".join(unroll), "--unwinding-assertions", goto[1], goto[2]])
    else:
        shutil.copy(goto[1], goto[2])
    if contracts["functions"]:
        write(os.path.join(d, "contracts.json"), json.dumps(contracts))
        run([tool, "--apply-loop-contracts", "--loop-contracts-no-unwind", "--loop-contracts-file",
             os.path.join(d, "contracts.json"), goto[2], goto[3]])
    else:
        run([tool, "--nondet-static", goto[2], goto[3]])  # as --apply-loop-contracts does
    # A loop with a contract ends its one iteration in assume(false). No other may be left.
    if len(loops_of(goto[3])) != sum(len(x) for f in contracts["functions"] for x in f.values()):
        raise RuntimeError("%s: a loop without a contract is left" % part)
    return goto[3]


def properties_of(goto, checks):
    out = json.loads(run([TOOLS["cbmc"], goto, *checks, *UNWIND, "--show-properties", "--json-ui"]))
    return [p for m in out for p in m.get("properties", [])]


def cover(goto, *options):
    """CBMC's coverage goals, one for each block of code: its lines, as (function, line of core/load.c), and
    the goal."""
    command = [TOOLS["cbmc"], goto, "--no-standard-checks", "--cover", "location", "--unwind", "2",
               "--slice-formula", "--sat-solver", "cadical", "--json-ui", *options]
    for m in json.loads(run(command)):
        for goal in m.get("goals", m.get("properties", [])):
            lines = set()
            for path, functions in goal["basicBlockLines"].items():
                if os.path.basename(path) == "load.c":
                    for function, ranges in functions.items():
                        for first, _, last in (x.partition("-") for x in ranges.split(",")):
                            lines |= {(function, k) for k in range(int(first), int(last or first) + 1)}
            yield lines, goal


def lines_of_load(goto):
    """The lines of the functions that fcp_load reaches in the core, before any is replaced."""
    out = run([TOOLS["goto-instrument"], "--reachable-call-graph", goto])
    edges = [line.split(" -> ") for line in out.split("\n") if " -> " in line]
    reached, new = set(), {"fcp_load"}
    while new:
        reached |= new
        new = {b for a, b in edges if a in reached} - reached
    return {x for lines, _ in cover(goto, "--show-properties") for x in lines if x[0] in reached}


def check_lines(jobs):
    """Is each line of the functions that fcp_load reaches run for real by a part, but for UNREACHED? No
    assumption and no stand-in hides one, then. The control: without part D1 all of load_d1 is missed."""
    source = read(os.path.join(CORE, "load.c")).split("\n")
    every = next(j["every"] for j in jobs if "every" in j)

    def missed(parts):
        return every - set().union(*(j["lines"] for j in jobs if j["of"] in parts))

    left = sorted((f, source[k - 2].strip(), source[k - 1].strip()) for f, k in missed(LOADER))
    without = missed([p for p in LOADER if p != "D1"])
    ok = left == sorted(UNREACHED) and without >= {x for x in every if x[0] == "load_d1"}
    return ok, "%d lines in %d functions, and no part reaches %d: %s" % (
        len(every), len({f for f, _ in every}), len(left), "; ".join("%s: %s" % (f, x) for f, _, x in left))


def check_reached(jobs):
    """Is each assertion of the harnesses reached in some run of its part? But for the control, NEVER."""
    seen, never = 0, set()
    for part in {j["part"] for j in jobs}:
        asserts, reached = (set().union(*(j[key] for j in jobs if j["part"] == part))
                            for key in ("asserts", "reached"))
        seen += sum(not text.startswith("reach: ") for text in reached)
        never |= {(part, text) for text in asserts - reached}
    control = {NEVER} if any(j["part"] == NEVER[0] for j in jobs) else set()
    if never != control:
        return False, "; ".join("%s: %s" % x for x in sorted(never ^ control))
    return True, "each of the %d is reached%s" % (seen, ", but for the control" if control else "")


def is_wanted(want, name, description):
    """Is this property the one that a mutant must break? Its class is in its name."""
    return name.split(".")[-2] in MEMORY_CLASSES if want is MEMORY else description == want


def verify(goto, checks, solver, d, names):
    """CBMC's verdict on the named properties, or on all of them when names is None: the failed ones as
    (name, description), and the descriptions of those that hold."""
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
    passed = [p["description"] for p in results if p["status"] == "SUCCESS"]
    # What comes after a failed check is UNKNOWN. Without a failed one, nothing may be.
    if not failed and len(passed) != len(results):
        errors.append("%d properties have no verdict" % (len(results) - len(passed)))
    if names is not None and {p["property"] for p in results} != set(names):
        errors.append("not the properties that were asked for")
    if status != ["failure" if failed else "success"] or errors or not results:
        raise RuntimeError("cbmc ended without a verdict (exit %d): %s" % (
            r.returncode, "; ".join(errors[:5])))
    return failed, passed


def prove(job, tmp):
    """One run: (job, as expected?, what CBMC said, seconds)."""
    want = job.get("want")
    if job["kind"] != "mutant" or not want.startswith(STOPS):
        return prove_with_cbmc(job, tmp)
    start = time.monotonic()
    try:
        prove_with_cbmc(job, tmp)
    except RuntimeError as e:
        return job, want[len(STOPS):] in str(e), STOPS + str(e).split("\n")[0], time.monotonic() - start
    return job, False, "the tool does not stop", time.monotonic() - start


def prove_with_cbmc(job, tmp):
    start = time.monotonic()
    d = tempfile.mkdtemp(dir=tmp)
    kind, part = job["kind"], job.get("of", job["part"])
    mutant = job.get("mutant")
    defines = ["FCP_CBMC_REACH"] if kind == "reach" else []
    sources = [os.path.join(d, "harness.i")]
    checks, solver = CHECKS, "cadical" if kind == "reach" else PARTS.get(part, {}).get("solver", "cadical")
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
        write(os.path.join(d, "codelets.c"), one_codelet(codelet_loops_apart(indices_apart(text)), name))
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
            if mutant and job["file"] == file:
                text = replaced(text, mutant[0], mutant[1], job["name"])
            if part == "FRAME" and file == "exec.c":
                text = loops_apart(text, (FRAMES[job["class"]][0], job["loop"]))
            elif part in APART and APART[part][0] == file:
                text = APART[part][1](text)
            if part in ELEMENTS_OF and file == "exec.c":  # another mutant may add one
                stops = mutant and job["want"].startswith(STOPS)
                text = elements_apart(text, ELEMENTS_OF[part], strict=not mutant or stops)
            if text != source:
                write(os.path.join(d, file), text)
        harness = "exec_harness.c"
    preprocess(os.path.join(PROOFS, harness), sources[0], defines, d)
    contracts = frame_of(job["class"], job["loop"]) if part == "FRAME" else CONTRACTS.get(part, {})
    goto = instrument(d, part, sources, contracts, kind == "mutant")
    if kind == "lines":
        job["lines"] = {x for lines, goal in cover(goto) if goal["status"] == "satisfied" for x in lines}
        if part == "LOAD":
            job["every"] = lines_of_load(os.path.join(d, "0.goto"))
        shutil.rmtree(d)
        return job, bool(job["lines"]), "%d lines of core/load.c are reached" % len(job["lines"]), (
            time.monotonic() - start)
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
            every = [p for p in every if p["name"].split(".")[-2] == "assertion"]  # the harness's own
            job["asserts"] = {p["description"] for p in every}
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
        job["holds"] = {job["slice"]} if part == "FRAME" else set(passed)
        said = "%d properties hold" % len(passed) if ok else "fails: " + "; ".join(texts[:6])
    elif kind == "reach":
        job["reached"] = set(texts)
        marked = [x for x in texts if x.startswith("reach: ")]
        ok = marked == sorted("reach: " + x for x in job["want"])
        said = "; ".join(marked) or "nothing is reached"
    else:
        texts = sorted({text for name, text in failed if is_wanted(job["want"], name, text)})
        ok = bool(texts)
        said = "found: " + "; ".join(texts[:2]) if ok else "not found: " + job["want"]
    return job, ok, said, time.monotonic() - start


def jobs_of(only, parts):
    jobs = []
    units = [(p, 0) for p in PARTS if p not in ("FRAME", "RUN")] + [("INDEX", 0)]
    units += [(p, c) for p in ("FRAME", "RUN") for c in CLASSES]
    codelets = [(r, tw, inv, ip) for r in reversed(RADICES) for _, tw in reversed(TWIDDLES) for inv in (0, 1)
                for ip in (0, 1)]
    for kind in ("proof", "reach"):
        for part, c in units:
            job = {"kind": kind, "part": part, "class": c, "name": part, "want": REACH.get(part)}
            if c:
                job.update(name="%s, %s" % (part, CLASSES[c]), want=REACH["RUN %d" % c])
            if part in SLICES and kind == "proof":
                jobs += [dict(job, slice=s, name="%s, %s" % (part, s)) for s in SLICES[part]]
            elif part == "FRAME":
                if kind == "proof":  # RUN reaches the same places
                    jobs += [dict(job, slice=FRAMED, loop=x, name="%s, %s" % (job["name"], x))
                             for x in FRAMES[c][1]]
            else:
                jobs.append(job)
    jobs += [{"kind": "proof", "part": "codelet", "codelet": k, "name": codelet_name(*k)} for k in codelets]
    jobs += [{"kind": "reach", "part": "codelet", "codelet": k, "name": codelet_name(*k),
              "want": ["the codelet has run"]} for k in codelets if k[0] == 2]
    jobs += [{"kind": "lines", "part": "LINES", "of": part, "name": part} for part in LOADER]
    jobs += [{"kind": "mutant", "part": part, "class": c, "file": file, "mutant": (old, new), "want": want,
              "name": "%s: %s" % (part, what), **dict(zip(("slice", "loop"), where))}
             for what, part, c, file, old, new, want, *where in MUTANTS]
    jobs += [{"kind": "mutant", "part": "codelet", "codelet": k, "mutant": (old, new), "want": want,
              "name": "%s: %s" % (codelet_name(*k), what)} for what, k, old, new, want in CODELET_MUTANTS]
    return [j for j in jobs if (not only or j["kind"] == only) and (not parts or j["part"] in parts)]


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--jobs", type=int, default=1)
    p.add_argument("--only", choices=["proof", "reach", "lines", "mutants"])
    p.add_argument("--part", action="append", choices=EVERY, help="only this part")
    p.add_argument("--side", choices=SIDES, help="only the parts that one job of CI runs")
    a = p.parse_args()
    if a.part and a.side:
        p.error("--part and --side do not go together")
    for tool in TOOLS.values():
        if shutil.which(tool) is None:
            fail("needs %s" % tool)
    versions = [run([TOOLS[tool], "--version"]).strip() for tool in ("cbmc", "z3")]
    print("CBMC %s; %s" % tuple(versions), flush=True)
    only = "mutant" if a.only == "mutants" else a.only
    jobs = jobs_of(only, SIDES[a.side] if a.side else a.part)
    if sum(len(jobs_of(only, side)) for side in SIDES.values()) != len(jobs_of(only, None)):
        fail("the four sides are not all the runs")
    bad, total = [], 0.0
    wrong, rests = table_job()
    rests = set(rests)
    print("%-4s table  %s" % ("FAIL" if wrong else "ok", "; ".join(wrong) or
                              "each assumption and stand-in has its row; %d assertions are named, %d of them "
                              "with a mutant that breaks that one" %
                              (len(rests), len(rests & {(j["part"], j["want"]) for j in jobs_of("mutant", None)}))),
          flush=True)
    bad += ["the table of the assumptions"] if wrong else []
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
    lines = [j for j in jobs if j["kind"] == "lines"]
    if lines and not any(b.startswith("lines ") for b in bad):
        ok, said = check_lines(lines)
        print("%-4s lines  of what fcp_load reaches: %s" % ("ok" if ok else "FAIL", said), flush=True)
        if not ok:
            bad.append("lines of what fcp_load reaches")
    reach = [j for j in jobs if j["kind"] == "reach"]
    if reach and not any(b.startswith("reach ") for b in bad):
        ok, said = check_reached(reach)
        print("%-4s reach  of the harness's assertions: %s" % ("ok" if ok else "FAIL", said), flush=True)
        if not ok:
            bad.append("reach of the harness's assertions")
    for part in sorted({job["part"] for job in jobs if job["kind"] == "proof"}):
        holds = set().union(*(job.get("holds", ()) for job in jobs if job["part"] == part))
        gone = sorted({text for p, text in rests if p == part} - holds)
        if gone:
            print("FAIL table  %s's proof has no %s" % (part, "; ".join(gone)), flush=True)
            bad.append("the table's assertions of %s" % part)
    if bad:
        fail("not as expected, of %d runs and the table: %s" % (len(jobs), "; ".join(sorted(bad))))
    print("cbmc_exec: the table and all %d runs as expected (%.0f s of work)" % (len(jobs), total))
    return 0


if __name__ == "__main__":
    sys.exit(main())
