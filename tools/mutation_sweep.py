#!/usr/bin/env python3
"""Break the core in one place at a time and see whether a test notices (docs/mutation-sweep.tsv).

The mutants. Every condition of core/load.c and core/exec.c is taken from clang's syntax tree, not from a
list somebody chose: each operand of &&, || and !, each if, loop and ?: condition, each comparison and each
overflow builtin. It is broken two or three ways: "never true", "always true", and < <= > >= with the
equal case moved to the other side. The comparison that ends a loop is broken in one way only, so that the last
iteration is skipped. What a condition does not cover (offsets, lengths, the arithmetic of core/corner.h)
is in the list BY_HAND below. A condition inside a macro is not taken; the two that core/load.c has are in
BY_HAND.

All mutants are compiled into one binary, and FCP_MUTANT in the environment picks one by its number. The
files are built with the compile commands of an existing build directory, so with the core's own flags, and
the tests are the C driver's (core_tests/). The build should be a sanitizer build: a mutant that reads out
of bounds without changing an answer is then still noticed.

The result. docs/mutation-sweep.tsv has a row for every mutant: "killed", and the test that fails;
"kept", and why no test can notice it; or "either", and why that depends on the compiler (a person writes
that result, --write never does). Without --write the sweep fails if the list of mutants in the file is
not today's, if a "killed" mutant now passes every test, if a "kept" one fails one, or if a "kept" or
"either" one has no reason. The kept ones also run on the corpus of core_tests/test_load.c (a few thousand generated blobs
against tools/fmt_model.py), so that a wrong reason has a chance of being found.

Usage: python3 -I tools/mutation_sweep.py BUILD_DIR [--jobs N] [--write] [--only TEXT]
       BUILD_DIR    a configured build directory, such as build/asan
       --write      write docs/mutation-sweep.tsv; the reasons of mutants that are still kept stay
       --only TEXT  only the mutants whose row contains TEXT, and nothing is compared or written
"""
import argparse
import bisect
import collections
import concurrent.futures
import json
import os
import re
import shlex
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TABLE = os.path.join(ROOT, "docs", "mutation-sweep.tsv")
SOURCES = ("core/load.c", "core/exec.c", "core/corner.h")
COMPARISONS = {"<": "<=", "<=": "<", ">": ">=", ">=": ">", "==": None, "!=": None}
HEADER = "file\tfunction\tcode\tmutation\tresult\tby\n"
TIMEOUT = 120  # seconds for one run of the driver; the longest takes about 5

# The first group finds nearly every mutant; only what passes it runs the second.
CASES = ("golden_blobs golden_op_limit load_argument_checks load_arena_size execute_argument_checks "
         "execute_array_checks corner_five_terms load_w1_charges_generic_r_squared "
         "load_work_counts_generic_r_squared").split()
SLOW_CASES = "corner_8_bits load_geometry_matches_the_addresses".split()
CORPUS_CASES = ["load_corpus_matches_model"]

# (file, function, code, [(mutation, broken code), ...]). The code occurs once in the function, or once in
# core/corner.h. It is an expression, or the part of it between two @ is.
LOAD, EXEC, CORNER = SOURCES
BY_HAND = [
    (CORNER, "FCP_DEFINE_CORNER", "T hi = @off@;", [("the offset is dropped", "0")]),
    (CORNER, "FCP_DEFINE_CORNER", "k < FCP_CORNER_TERMS", [
        ("the last iteration is skipped", "k + 1u < FCP_CORNER_TERMS")]),
    (CORNER, "FCP_DEFINE_CORNER", "(T)(count[k] - 1u)", [("count instead of count - 1", "count[k]")]),
    (CORNER, "FCP_DEFINE_CORNER", "__builtin_mul_overflow((T)(count[k] - 1u), stride[k], &term)", [
        ("never true", "(void)__builtin_mul_overflow((T)(count[k] - 1u), stride[k], &term), 0")]),
    (CORNER, "FCP_DEFINE_CORNER", "__builtin_add_overflow(hi, term, &hi)", [
        ("never true", "(void)__builtin_add_overflow(hi, term, &hi), 0")]),
    (CORNER, "FCP_DEFINE_CORNER", "*bad = 1", [("the overflow is not reported", "*bad")]),

    (LOAD, "load_layout_for", "load_round64(blob_len)", [("rounded down", "blob_len / 64u * 64u")]),
    (LOAD, "load_layout_for", "max_ops * sizeof(fcp_op_d)", [
        ("room for half of the ops", "max_ops / 2u * sizeof(fcp_op_d)")]),
    # Reserved bytes. "Never true" below leaves a whole range out, and these leave one byte out.
    (LOAD, "load_header", "load_zero(c, 48, 16)", [
        ("without the first byte", "load_zero(c, 49, 15)"),
        ("without the last byte", "load_zero(c, 48, 15)")]),
    (LOAD, "load_buffers", "load_zero(c, at + 1, 3)", [
        ("without the first byte", "load_zero(c, at + 2, 2)"),
        ("without the last byte", "load_zero(c, at + 1, 2)")]),
    (LOAD, "load_buffers", "load_u32(c, at + 12)", [
        ("without the first byte", "load_u32(c, at + 12) & 0xFFFFFF00u"),
        ("without the last byte", "load_u32(c, at + 12) & 0x00FFFFFFu")]),
    (LOAD, "load_tables", "load_u16(c, at + 2)", [
        ("without the first byte", "load_u16(c, at + 2) & 0xFF00u"),
        ("without the last byte", "load_u16(c, at + 2) & 0x00FFu")]),
    (LOAD, "load_tables", "load_u32(c, at + 12)", [
        ("without the first byte", "load_u32(c, at + 12) & 0xFFFFFF00u"),
        ("without the last byte", "load_u32(c, at + 12) & 0x00FFFFFFu")]),
    (LOAD, "load_tables", "load_zero(c, cursor + size, padded - size)", [
        ("without the first byte", "padded == size || load_zero(c, cursor + size + 1u, padded - size - 1u)"),
        ("without the last byte", "padded == size || load_zero(c, cursor + size, padded - size - 1u)")]),
    (LOAD, "load_decode_ops", "load_zero(c, at + 20, 12)", [
        ("without the first byte", "load_zero(c, at + 21, 11)"),
        ("without the last byte", "load_zero(c, at + 20, 11)")]),
    (LOAD, "load_slot", "load_u32(c, at + 28)", [
        ("without the first byte", "load_u32(c, at + 28) & 0xFFFFFF00u"),
        ("without the last byte", "load_u32(c, at + 28) & 0x00FFFFFFu")]),
    (LOAD, "load_o1", "(uint32_t)LOAD_RAW_DST << i", [("DST's bit for every slot", "(uint32_t)LOAD_RAW_DST")]),
    # The rows of the codelets' footprint table, which a macro turns into code.
    (LOAD, "load_schema_of", "r == (R##u)", [("always true", "1")]),
    (LOAD, "load_schema_of", "f == (uint32_t)(TW)", [("always true", "1")]),
    (LOAD, "load_schema_of", "(AN) != 0 ? LOAD_AUX_TABLE : LOAD_AUX_NO", [
        ("never true", "LOAD_AUX_NO"), ("always true", "LOAD_AUX_TABLE")]),
    # Sums and products that need 64 bits, in 32.
    (LOAD, "load_buffers", "(uint64_t)b->work_off + b->len", [
        ("in 32 bits", "(uint32_t)((uint64_t)b->work_off + b->len)")]),
    (LOAD, "load_tables", "(e->kind == FCP_TAB_COMPLEX ? 16u : 4u) * (uint64_t)e->len", [
        ("in 32 bits", "(uint32_t)((e->kind == FCP_TAB_COMPLEX ? 16u : 4u) * (uint64_t)e->len)")]),
    (LOAD, "load_tables", "(8u - size % 8u) % 8u", [("no padding", "0u")]),
    (LOAD, "load_tables", "load_u32(c, e->data + 4u * k) & 0x7FFFFFFFu", [
        ("the mark is not removed", "load_u32(c, e->data + 4u * k)")]),
    (LOAD, "load_tables", "base[4u * k + 3u] & 0x7Fu", [("the mark stays", "base[4u * k + 3u]")]),
    # What a slot comparison looks at.
    (LOAD, "load_slot_is_zero", "s->kind | s->target | s->index | s->off | s->inner", [
        ("without target", "s->kind | s->index | s->off | s->inner"),
        ("without index", "s->kind | s->target | s->off | s->inner"),
        ("without off", "s->kind | s->target | s->index | s->inner"),
        ("without inner", "s->kind | s->target | s->index | s->off")]),
    (LOAD, "load_slot_is_zero", "acc |= s->strides[d]", [("without strides", "acc")]),
    (LOAD, "load_slot_equal", "a->kind ^ b->kind", [("dropped", "0u")]),
    (LOAD, "load_slot_equal", "a->target ^ b->target", [("dropped", "0u")]),
    (LOAD, "load_slot_equal", "a->index ^ b->index", [("dropped", "0u")]),
    (LOAD, "load_slot_equal", "a->off ^ b->off", [("dropped", "0u")]),
    (LOAD, "load_slot_equal", "a->inner ^ b->inner", [("dropped", "0u")]),
    (LOAD, "load_slot_equal", "a->strides[d] ^ b->strides[d]", [("dropped", "0u")]),
    # The addresses of a slot, the hulls and the written sets.
    (LOAD, "load_max_corner", "count[FCP_MAX_DIMS] = @e@;", [("one element per invocation", "1")]),
    (LOAD, "load_max_corner", "load_corner_u64(s->off, count, stride, bad)", [
        ("the offset is dropped", "load_corner_u64(0, count, stride, bad)")]),
    (LOAD, "load_hull_of", "(uint64_t)pl->tables[s->index].bound - 1u", [
        ("one higher", "(uint64_t)pl->tables[s->index].bound")]),
    (LOAD, "load_hull_of", "h.lo = @s->off@;", [("dropped", "0")]),
    (LOAD, "load_hull_of", "h.hi = @max_corner@;", [("the first element only", "s->off")]),
    (LOAD, "load_ops", "load_sets_covers(&sets, s->target, h.lo, h.hi + 1u)", [
        ("without the last element", "load_sets_covers(&sets, s->target, h.lo, h.hi)"),
        ("without the first element", "load_sets_covers(&sets, s->target, h.lo + 1u, h.hi + 1u)")]),
    (LOAD, "load_ops", "load_sets_add(&sets, op->dst.target, h.lo, h.hi + 1u)", [
        ("one element more", "load_sets_add(&sets, op->dst.target, h.lo, h.hi + 2u)"),
        ("one element less", "load_sets_add(&sets, op->dst.target, h.lo, h.hi)")]),
    (LOAD, "load_ops", "load_sets_add(&sets, LOAD_SET_OUT_WRITTEN, h.lo, h.hi + 1u)", [
        ("one element more", "load_sets_add(&sets, LOAD_SET_OUT_WRITTEN, h.lo, h.hi + 2u)"),
        ("one element less", "load_sets_add(&sets, LOAD_SET_OUT_WRITTEN, h.lo, h.hi)")]),
    (LOAD, "load_ops", "load_sets_covers(&sets, LOAD_SET_OUT_WRITTEN, 0, pl->n)", [
        ("the set that the input is in", "load_sets_covers(&sets, FCP_BUF_OUT, 0, pl->n)"),
        ("without the first element", "pl->n == 1u || load_sets_covers(&sets, LOAD_SET_OUT_WRITTEN, 1, pl->n)"),
        ("without the last element",
         "pl->n == 1u || load_sets_covers(&sets, LOAD_SET_OUT_WRITTEN, 0, pl->n - 1u)")]),
    (LOAD, "load_ops", "pl->work_elems + FCP_STAGE_ELEMS", [
        ("one stage block, not two", "pl->work_elems + FCP_STAGE_ELEMS / 2u")]),

    (EXEC, "exec_write_span", "c->work_re + b->work_off", [("the offset is dropped", "c->work_re")]),
    (EXEC, "exec_write_span", "c->work_im + b->work_off", [("the offset is dropped", "c->work_im")]),
    (EXEC, "exec_table_span", "re + e->len", [("the imaginary parts are the real ones", "re")]),
    (EXEC, "exec_stage", "(uint64_t)c->pl->work_elems", [("the stage is on top of SCRATCH", "(uint64_t)0")]),
    (EXEC, "exec_stage", "(uint64_t)FCP_MAX_RADIX * block", [("A and B are the same block", "(uint64_t)0")]),
    (EXEC, "exec_addr", "s->off", [("dropped", "(uint64_t)0")]),
    (EXEC, "exec_addr", "v->i[0] * s->strides[0]", [
        ("dropped", "0"), ("the stride of dimension 1", "v->i[0] * s->strides[1]")]),
    (EXEC, "exec_addr", "v->i[1] * s->strides[1]", [
        ("dropped", "0"), ("the stride of dimension 2", "v->i[1] * s->strides[2]")]),
    (EXEC, "exec_addr", "v->i[2] * s->strides[2]", [
        ("dropped", "0"), ("the stride of dimension 3", "v->i[2] * s->strides[3]")]),
    (EXEC, "exec_addr", "v->i[3] * s->strides[3]", [
        ("dropped", "0"), ("the stride of dimension 0", "v->i[3] * s->strides[0]")]),
    (EXEC, "exec_addr", "j * s->inner", [("dropped", "0")]),
    (EXEC, "exec_generic", "aux->off + m * aux->inner", [
        ("the offset is dropped", "m * aux->inner"), ("an inner stride of 1", "aux->off + m")]),
]

Mutant = collections.namedtuple("Mutant", "file function code mutation")


class SourceFile:
    """The mutants of one file, and the file with all of them in it."""

    def __init__(self, path):
        self.path = path
        with open(os.path.join(ROOT, path), encoding="utf-8") as f:
            self.text = f.read()
        self.bytes = self.text.encode()
        self.functions = {}  # name: (begin, end), byte offsets
        self.mutants = []  # (begin, counter, end, Mutant, broken code)

    def at(self, begin, end):
        return self.bytes[begin:end].decode()

    # ---- conditions ------------------------------------------------------------------------------

    def add_conditions(self, command):
        """command: the compile command of this file, without the source and the output."""
        dump = subprocess.run(command + ["-fsyntax-only", "-Xclang", "-ast-dump=json",
                                         os.path.join(ROOT, self.path)],
                              check=True, capture_output=True, cwd=ROOT)
        leaves = {}
        for d in json.loads(dump.stdout)["inner"]:
            body = any(c.get("kind") == "CompoundStmt" for c in d.get("inner", []))
            if d.get("kind") != "FunctionDecl" or not body or "offset" not in d["range"]["begin"]:
                continue
            begin, end, _ = self.extent(d)
            # A function of an included header has offsets in that header.
            if re.match(r"[\w\s*]*\b%s\(" % re.escape(d["name"]), self.at(begin, end)):
                self.functions[d["name"]] = (begin, end)
                self.walk(d, d["name"], leaves)
        for (begin, end), (function, operator, operands, loop) in sorted(leaves.items()):
            self.break_condition(begin, end, function, operator, operands, loop)

    @staticmethod
    def extent(node):
        """The node's first byte, the one after its last, and whether it begins or ends in a macro."""
        b, e = node["range"]["begin"], node["range"]["end"]
        macro = "expansionLoc" in b or "expansionLoc" in e
        b, e = b.get("expansionLoc", b), e.get("expansionLoc", e)
        return b["offset"], e["offset"] + e["tokLen"], macro

    @staticmethod
    def bare(node):
        while node["kind"] in ("ParenExpr", "ImplicitCastExpr"):
            node = node["inner"][0]
        return node

    def leaf(self, node, loop, function, leaves):
        node = self.bare(node)
        kind = node["kind"]
        if kind == "BinaryOperator" and node["opcode"] in ("&&", "||"):
            first, second = node["inner"]
            self.leaf(first, loop, function, leaves)
            self.leaf(second, False, function, leaves)
            return
        if kind == "UnaryOperator" and node["opcode"] == "!":
            inner = self.bare(node["inner"][0])
            if inner["kind"] == "BinaryOperator" and inner["opcode"] in ("&&", "||"):
                self.leaf(inner, loop, function, leaves)
                return
        begin, end, macro = self.extent(node)
        if macro and self.at(end, end + 1) == "(":
            return  # the whole condition comes from a macro call (FCP_CODELET_FOOTPRINTS): see BY_HAND
        operator, operands = None, None
        if kind == "BinaryOperator" and node["opcode"] in COMPARISONS:
            operator = node["opcode"]
            left, right = node["inner"]
            operands = (self.at(begin, self.extent(left)[1]), self.at(self.extent(right)[0], end))
        old = leaves.get((begin, end))
        leaves[(begin, end)] = (function, operator, operands, loop or (old is not None and old[3]))

    def walk(self, node, function, leaves):
        kind = node.get("kind")
        inner = node.get("inner", [])
        if kind in ("IfStmt", "ConditionalOperator"):
            self.leaf(inner[0], False, function, leaves)
        elif kind == "WhileStmt":
            self.leaf(inner[0], True, function, leaves)
        elif kind == "ForStmt" and len(inner) == 5 and inner[2]:
            self.leaf(inner[2], True, function, leaves)
        elif kind == "BinaryOperator" and (node["opcode"] in COMPARISONS or node["opcode"] in ("&&", "||")):
            begin, end, _ = self.extent(node)
            if (begin, end) not in leaves:
                self.leaf(node, False, function, leaves)
        for child in inner:
            if isinstance(child, dict) and child.get("kind"):
                self.walk(child, function, leaves)

    def break_condition(self, begin, end, function, operator, operands, loop):
        code = " ".join(self.at(begin, end).split())
        if loop and operator in ("<", ">"):
            one_less = {"<": "(%s) + 1u < (%s)", ">": "(%s) > (%s) + 1u"}[operator] % operands
            self.add(begin, end, function, code, "the last iteration is skipped", one_less)
            return
        self.add(begin, end, function, code, "never true", "(void)(%s), 0" % self.at(begin, end))
        self.add(begin, end, function, code, "always true", "(void)(%s), 1" % self.at(begin, end))
        other = COMPARISONS.get(operator)
        if other is not None:
            self.add(begin, end, function, code, "%s becomes %s" % (operator, other),
                     "(%s) %s (%s)" % (operands[0], other, operands[1]))

    # ---- by hand ---------------------------------------------------------------------------------

    def add_by_hand(self):
        for path, function, code, mutations in BY_HAND:
            if path != self.path:
                continue
            first, last = self.functions.get(function, (0, len(self.bytes)))
            text = self.bytes[first:last].decode()
            before, part, _ = code.split("@") if "@" in code else ("", code, "")
            code = code.replace("@", "")
            if text.count(code) != 1:
                sys.exit("mutation_sweep: %r occurs %d times in %s, not once"
                         % (code, text.count(code), function))
            begin = first + len((text[:text.index(code)] + before).encode())
            for mutation, broken in mutations:
                self.add(begin, begin + len(part.encode()), function, code.rstrip(";"), mutation, broken)

    # ---- the file --------------------------------------------------------------------------------

    def add(self, begin, end, function, code, mutation, broken):
        self.mutants.append((begin, len(self.mutants), end, Mutant(self.path, function, code, mutation), broken))

    def finish(self, first_number):
        """Numbers the mutants in source order. Returns them and the text with all of them in it."""
        self.mutants.sort(key=lambda m: m[:2])
        events = []  # inner ranges go inside outer ones
        for number, (begin, _, end, _, broken) in enumerate(self.mutants, first_number):
            events.append((begin, 1, begin - end, number, "FCP_MUTATE(%du, (%s), (" % (number, broken)))
            events.append((end, 0, end - begin, -number, "))"))
        out, last = [], 0
        for at, _, _, _, text in sorted(events):
            out += [self.at(last, at), text]
            last = at
        out.append(self.at(last, len(self.bytes)))
        return [m[3] for m in self.mutants], "".join(out)


# ---- the build -------------------------------------------------------------------------------------

SELECT_H = """extern unsigned fcp_mutant;
#define FCP_MUTATE(number, broken, code) (fcp_mutant == (number) ? (broken) : (code))
"""
SELECT_C = """#include <stdlib.h>
extern unsigned fcp_mutant;
unsigned fcp_mutant = 0;
__attribute__((constructor)) static void pick(void)
{
    const char *s = getenv("FCP_MUTANT");
    if (s != NULL)
        fcp_mutant = (unsigned)strtoul(s, NULL, 10);
}
"""


def compile_commands(build, want=None):
    """{path below the root: the arguments without the source, the output and the dependency file}. With
    `want`, only the commands whose arguments it returns true for (tools/rule_witness.py's traced core)."""
    with open(os.path.join(build, "compile_commands.json")) as f:
        entries = json.load(f)
    commands = {}
    for e in entries:
        path = os.path.relpath(os.path.join(e["directory"], e["file"]), ROOT)
        args = e["arguments"] if "arguments" in e else shlex.split(e["command"])
        if want is not None and not want(args):
            continue
        kept, i = [], 0
        while i < len(args):
            if args[i] in ("-o", "-MF", "-MT"):
                i += 2
                continue
            if args[i] not in ("-c", "-MD", "--", e["file"]):
                kept.append(args[i])
            i += 1
        # A core test is also built into other targets in some presets; the first entry is the driver's.
        commands.setdefault(path, kept)
    return commands


def run(command, **kw):
    r = subprocess.run(command, capture_output=True, text=True, errors="replace", cwd=ROOT, **kw)
    if r.returncode != 0:
        sys.exit("mutation_sweep: %s\n%s" % (shlex.join(command), r.stderr[-4000:]))


def write_mutants(commands, out):
    """Writes the core with every mutant in it into `out`. Returns the mutants' keys; number n is key n - 1."""
    os.makedirs(out, exist_ok=True)
    mutants = []
    for path in SOURCES:
        f = SourceFile(path)
        if path.endswith(".c"):
            f.add_conditions(commands[path])
        f.add_by_hand()
        found, text = f.finish(len(mutants) + 1)
        mutants += found
        with open(os.path.join(out, os.path.basename(path)), "w", encoding="utf-8") as g:
            g.write(text)
    for name, text in (("select.h", SELECT_H), ("select.c", SELECT_C)):
        with open(os.path.join(out, name), "w") as g:
            g.write(text)
    # The same code can occur twice in a function: the n-th one is "code #n".
    seen = collections.Counter()
    keys = []
    for m in mutants:
        seen[m] += 1
        keys.append(m if seen[m] == 1 else m._replace(code="%s #%d" % (m.code, seen[m])))
    return keys


def compile_step(commands, path, out):
    """The command that compiles `path`, or its broken copy in `out`, and the object it writes."""
    source = os.path.join(out, os.path.basename(path)) if path in SOURCES else os.path.join(ROOT, path)
    made = os.path.join(out, path.replace("/", "_") + ".o")
    cc = commands[path]
    # -w: a broken condition earns warnings such as "always true", and the real files have none. The
    # output directory comes first, so that core/corner.h's broken copy is the one that is included.
    return ([cc[0], "-I" + out, "-include", os.path.join(out, "select.h")] + cc[1:] +
            ["-w", "-I" + os.path.join(ROOT, "core"), "-c", source, "-o", made]), made


def build_mutants(build, out, jobs):
    """Builds the C driver with the broken core, in `out`. Returns (driver, the mutants' keys)."""
    commands = compile_commands(build)
    keys = write_mutants(commands, out)

    core = ["core/status.c", "core/codelets/codelets.c", "core/load.c", "core/exec.c"]
    if "core/san_probe.c" in commands:
        core.append("core/san_probe.c")
    corpus = os.path.join(out, "corpus")
    run([sys.executable, "-I", "-B", os.path.join(ROOT, "tools/load_corpus.py"), corpus])
    os.environ["FCP_CORPUS_DIR"] = corpus
    tests = sorted(p for p in commands if re.match(r"core_tests/(driver|test_\w+)\.c$", p))
    steps, objects = zip(*(compile_step(commands, p, out) for p in core + tests))
    link = [commands["core/load.c"][0]] + [a for a in commands["core/load.c"] if a.startswith("-fsanitize=")]
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        list(pool.map(run, steps))
    driver = os.path.join(out, "fcp_core_tests")
    run(link + [os.path.join(out, "select.c")] + list(objects) + ["-lm", "-o", driver])
    return driver, keys


# ---- the runs --------------------------------------------------------------------------------------

def failing_test(driver, number, cases):
    """What notices mutant `number` first: the name of a test, with the golden blob, or None."""
    env = dict(os.environ, FCP_MUTANT=str(number),
               ASAN_OPTIONS="detect_leaks=0:abort_on_error=0:symbolize=0:allocator_may_return_null=1",
               UBSAN_OPTIONS="halt_on_error=1:symbolize=0")
    try:
        r = subprocess.run([driver] + cases, capture_output=True, text=True, errors="replace", env=env,
                           timeout=TIMEOUT)
        stdout, stderr, code = r.stdout, r.stderr, r.returncode
    except subprocess.TimeoutExpired as e:
        stdout, stderr, code = (e.stdout or b"").decode(errors="replace"), "", None
    if code == 0:
        return None
    failed = re.search(r"^not ok \d+ - (\w+)", stdout, re.M)
    if failed:
        blob = re.search(r"^golden_blobs: ([\w.-]+): ", stderr, re.M)
        if failed.group(1) == "golden_blobs" and blob:
            return blob.group(1)
        return failed.group(1)
    # It stopped within a case: the first one that has not reported.
    done = re.findall(r"^ok \d+ - (\w+)", stdout, re.M)
    case = [c for c in cases if c not in done][0]
    return "%s (%s)" % (case, "does not end" if code is None else "sanitizer")


def sweep(driver, numbers, jobs):
    """{number: what notices it, or None}"""
    notices = {}
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for cases in (CASES, SLOW_CASES, CORPUS_CASES):
            left = [n for n in numbers if notices.get(n) is None]
            # A mutant that only the corpus notices is not killed: the corpus has no fixed blobs.
            mark = "only the corpus: " if cases is CORPUS_CASES else ""
            for n, by in zip(left, pool.map(lambda n: failing_test(driver, n, cases), left)):
                notices[n] = None if by is None else mark + by
    return notices


def read_table():
    try:
        with open(TABLE, encoding="utf-8") as f:
            lines = f.read().split("\n")
    except FileNotFoundError:
        return []
    if lines[0] + "\n" != HEADER or lines[-1] != "":
        sys.exit("mutation_sweep: docs/mutation-sweep.tsv has another header, or no newline at its end")
    return [tuple(line.split("\t")) for line in lines[1:-1]]


def judge(keys, notices, table, write):
    """The new table's rows, and what is wrong: each mutant (number n is key n - 1) and what notices
    it, against the rows of docs/mutation-sweep.tsv. With `write` the list of mutants may differ."""
    old = {row[:4]: row[4:] for row in table}
    rows, bad = [], []
    for n, key in enumerate(keys, 1):
        by, was = notices[n], old.get(tuple(key), ("", ""))
        name = "%s, %s: `%s` %s" % key
        if was[0] == "either" and was[1]:
            rows.append(tuple(key) + was)
            continue
        if by is not None and not by.startswith("only the corpus"):
            rows.append(tuple(key) + ("killed", by))
            if was[0] == "kept":
                bad.append("%s: it is kept, but %s fails" % (name, by))
            continue
        why = was[1] if was[0] == "kept" else ""
        rows.append(tuple(key) + ("kept", why))
        if by is not None:
            bad.append("%s: %s" % (name, by))
        elif was[0] == "killed":
            bad.append("%s: no test fails any more (it was %s)" % (name, was[1]))
        elif not why:
            bad.append("%s: no test fails, and there is no reason" % name)
    if not write and [tuple(k) for k in keys] != [tuple(r[:4]) for r in table]:
        now = {tuple(k) for k in keys}
        bad.append("docs/mutation-sweep.tsv lists other mutants than the core has today, or in another "
                   "order: run this with --write")
        bad += ["  new: %s" % "\t".join(k) for k in keys if tuple(k) not in old]
        bad += ["  gone: %s" % "\t".join(k) for k in old if k not in now]
    return rows, bad


def main():
    ap = argparse.ArgumentParser(usage=__doc__.split("Usage: ")[1])
    ap.add_argument("build")
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--only")
    args = ap.parse_args()
    build = os.path.abspath(args.build)
    driver, keys = build_mutants(build, os.path.join(build, "mutants"), args.jobs)

    for cases in (CASES, SLOW_CASES, CORPUS_CASES):
        by = failing_test(driver, 0, cases)
        if by is not None:
            sys.exit("mutation_sweep: the core without a mutant fails: %s" % by)

    numbers = list(range(1, len(keys) + 1))
    if args.only:
        numbers = [n for n in numbers if args.only in "\t".join(keys[n - 1])]
    notices = sweep(driver, numbers, args.jobs)
    if args.only:
        for n in numbers:
            print("%d\t%s\t%s" % (n, "\t".join(keys[n - 1]), notices[n] or "PASSES"))
        return 0

    rows, bad = judge(keys, notices, read_table(), args.write)
    if args.write:
        with open(TABLE, "w", encoding="utf-8") as f:
            f.write(HEADER + "".join("\t".join(r) + "\n" for r in rows))
    for b in bad:
        print("mutation_sweep: " + b, file=sys.stderr)
    count = collections.Counter(r[4] for r in rows if r[5] != "")
    print("%s mutation sweep: %d mutants, %d killed, %d kept with a reason, %d that depend on the compiler%s"
          % ("ok  " if not bad else "FAIL", len(rows), count["killed"], count["kept"], count["either"],
             "" if not bad else ", %d problems" % len(bad)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
