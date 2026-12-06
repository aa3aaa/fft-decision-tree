#!/usr/bin/env python3
"""CBMC's bounded proof of fcp_load, with its controls: docs/plan.md section 5, item 8.

The harness (proofs/cbmc/load_harness.c) gives fcp_load a blob of FCP_CBMC_BLOB_LEN bytes, with any
contents, and every arena size up to fcp_arena_size of that length. The tool runs CBMC on it in three
ways, and each must give the answer it expects:
  - the proof, once for each blob length from 0 to --max-blob: no property fails. CBMC checks every
    pointer access against the object it points into, so blob accesses stay in [0, blob_len) and
    arena accesses in [0, fcp_arena_size(blob_len)), and a smaller arena must be refused before
    anything in it is written. It checks signed overflow, shifts, division and array indices too,
    and the harness's own assertions;
  - the reach control, at REACH_LEN bytes: the harness with FCP_CBMC_REACH, which asserts that no
    blob loads. CBMC must refute that with a blob that loads, so the proof's lengths hold plans that
    pass every rule, and the harness's assumptions can all hold at once. The cut control (below)
    and the arena control run with it: the harness with FCP_CBMC_PAST_ARENA writes the byte past
    fcp_arena_size, and CBMC must report it, so the arena's type hides no access past its end;
  - the mutants (MUTANTS), at REACH_LEN bytes: copies of core/load.c with one edit each that breaks
    one of the properties. CBMC must find the property that the mutant names failing. The text an
    edit replaces must occur exactly once, or the tool stops.

Every loop gets the most iterations that a blob of that length allows (LOOPS), found from the loop's
first line in the source; a loop that LOOPS does not know stops the tool. --unwinding-assertions
makes CBMC prove that each bound is enough, so each run covers every path of every blob of its
length.

No blob shorter than REACH_LEN passes H3 and H4: a plan declares at least two buffers and one op, so
its header says it is at least 64 + 2 * 16 + 128 bytes long. For those lengths the proof runs on a
copy of core/load.c in which the calls after load_header are replaced by an assertion that they are
not reached (CUT). The copy is the loader up to that point, so when CBMC proves the assertion, the
loader never makes those calls at that length, and the run covers all that it does. The checks
inside them are proven at REACH_LEN and above, without the cut. A cut that is reached is a failing
property like any other, and the cut control requires that at REACH_LEN: the same copy must fail
there, at the cut, as a blob of that length can pass load_header.

The core is preprocessed as core/CMakeLists.txt builds it, with core/core_config.h force-included
and -ffreestanding; the harness without core_config.h, whose list of poisoned names holds malloc. CC
is the C compiler used to preprocess (default clang: core_config.h refuses any other), CBMC the cbmc
binary (default cbmc).

Usage: python3 -I tools/cbmc_load.py [--max-blob B] [--lengths L,L-L] [--jobs N]
                                      [--only proof|controls|mutants]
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
HARNESS = os.path.join(ROOT, "proofs", "cbmc", "load_harness.c")
LOAD = os.path.join(ROOT, "core", "load.c")
REACH_LEN = 224  # the smallest plan that loads: header, IN and OUT, one op, no tables
DEFAULT_MAX_BLOB = REACH_LEN

# What CBMC checks, besides the harness's assertions and the unwinding assertions.
CHECKS = ["--bounds-check", "--pointer-check", "--pointer-overflow-check", "--pointer-primitive-check",
          "--signed-overflow-check", "--undefined-shift-check", "--div-by-zero-check"]

# The calls of fcp_load that come after load_header, and what replaces each below REACH_LEN.
CUT_SAYS = "cut: a blob this short does not pass load_header"
CUT_TEXT = "__CPROVER_assert(0, \"%s\"); __CPROVER_assume(0);" % CUT_SAYS
CUT = ["s = load_buffers(&c);", "s = load_tables(&c);", "s = load_ops(&c);"]

# The property classes of a memory error, as CBMC names them.
MEMORY = ("pointer_dereference", "array_bounds", "pointer_arithmetic", "pointer_primitives")


# Each loop of core/load.c, by its first line, and its bound for a blob of L bytes. A blob holds a
# 64-byte header, 16 bytes per buffer (at least 2), 24 per table, 128 per op (at least 1), and the
# tables' data (docs/format.md section 2.1, rule H4), so the counts below are the most such a blob
# can declare and still pass H4, which every loop after the header needs. A bound is the loop's
# iterations plus one.
def loops(length):
    ops = max(1, (length - 64 - 32) // 128)
    return [
        (r"for \(uint64_t k = 0; k <=? blob_len; \+\+k\)", length + 1),   # the copy (<= in a mutant)
        (r"for \(uint32_t k = width; k > 0; --k\)", 9),                    # one field, at most 8 bytes
        (r"for \(uint64_t k = 0; k < len; \+\+k\)", 17),                   # load_zero, at most 16 bytes
        (r"[ij] < pl->n_buffers", min(16, max(2, (length - 64 - 128) // 16)) + 1),
        (r"t < pl->n_tables", min(64, max(0, (length - 64 - 32 - 128) // 24)) + 1),
        (r"k < e->len", max(0, (length - 64 - 32 - 24 - 128) // 4) + 1),   # one table's entries
        (r"k < pl->n_ops|k < no;", ops + 1),
        (r"d < FCP_MAX_DIMS", 5),
        (r"i < 3u", 4),
        (r"i < 2u", 3),
        (r"FCP_DEFINE_CORNER\(", 6),                                       # core/corner.h's terms
        (r"r < p->count", 2 * ops + 2 + 1),                                # the interval pool
        (r"i < m;", 6),                                                    # load_d1: at most 5 terms
        (r"while \(j > 0 ", 5),
    ]


# One edit each, of core/load.c: (name, text, replacement, what CBMC must find failing: MEMORY for
# any memory error, or the text of one of the harness's assertions).
MUTANTS = [
    ("the copy reads one byte past the blob",
     "for (uint64_t k = 0; k < blob_len; ++k) {", "for (uint64_t k = 0; k <= blob_len; ++k) {",
     MEMORY),
    ("an arena 64 bytes short is accepted",
     "if (arena_size < lay.total) {", "if (arena_size + 64u < lay.total) {",
     "a smaller arena is refused, and nothing in it is written"),
    # None writes past the arena: two that did (the ops decoded into the interval pool, the blob
    # copied there) each used more than 3 GB without a verdict, one after 39 minutes. The arena
    # control stands in.
    ("O2 lets an INDEXED slot name a table that does not exist",
     "return s->index < pl->n_tables && pl->tables[s->index].kind == FCP_TAB_INDEX_U32;",
     "return pl->tables[s->index].kind == FCP_TAB_INDEX_U32;",
     MEMORY),
]


def fail(message):
    sys.exit("cbmc_load: %s" % message)


def preprocess(cc, source, out, defines, core):
    command = [cc, "-E", "-ffreestanding", "-I", os.path.join(ROOT, "include"), "-I",
               os.path.join(ROOT, "core")]
    if core:
        command += ["-include", os.path.join(ROOT, "core", "core_config.h")]
        if platform.machine() in ("x86_64", "AMD64"):
            command.append("-mfma")  # core_config.h requires it there, as the core's build gives it
    command += ["-D%s" % d for d in defines] + [source, "-o", out]
    r = subprocess.run(command, capture_output=True, text=True)
    if r.returncode != 0:
        fail("%s\n%s" % (shlex.join(command), r.stderr[-4000:]))


def messages(command):
    r = subprocess.run(command, capture_output=True, text=True)
    try:
        return json.loads(r.stdout), r
    except json.JSONDecodeError:
        fail("%s gave no JSON (exit %d)\n%s%s" % (shlex.join(command), r.returncode, r.stdout[-2000:],
                                                  r.stderr[-2000:]))


def unwindset(cbmc, files, length):
    out, _ = messages([cbmc, *files, "--function", "harness", "--show-loops", "--json-ui"])
    found = [loop for m in out if "loops" in m for loop in m["loops"]]
    if not found:
        fail("CBMC listed no loops")
    table = loops(length)
    sources = {}
    bounds = []
    for loop in found:
        where = loop["sourceLocation"]
        path = where["file"]
        if not os.path.isabs(path):
            path = os.path.join(where.get("workingDirectory", ROOT), path)
        if path not in sources:
            with open(path, encoding="utf-8") as f:
                sources[path] = f.read().split("\n")
        line = sources[path][int(where["line"]) - 1].strip()
        hits = [bound for pattern, bound in table if re.search(pattern, line)]
        if len(hits) != 1:
            fail("loop %s (%s line %s, %r) matches %d entries of LOOPS, not 1" % (
                loop["name"], os.path.relpath(path, ROOT), where["line"], line, len(hits)))
        bounds.append("%s:%d" % (loop["name"], hits[0]))
    return ",".join(bounds)


def verify(cbmc, files, length, stop_on_fail):
    """CBMC's verdict on the files: (status, failed properties as (class, description), seconds).
    With stop_on_fail, CBMC stops at the first counterexample it finds. CBMC tracks each element of
    an array of up to the field-sensitivity limit apart; the limit covers the blob and its copy, so
    that reading a field at a fixed offset costs one element, not a choice over the array."""
    command = [cbmc, *files, "--function", "harness", *CHECKS, "--unwinding-assertions", "--unwind", "1",
               "--unwindset", unwindset(cbmc, files, length), "--max-field-sensitivity-array-size",
               str(max(64, length)), "--json-ui"]
    if stop_on_fail:
        command.append("--stop-on-fail")
    start = time.monotonic()
    out, r = messages(command)
    seconds = time.monotonic() - start
    status = None
    failed = []
    for m in out:
        if "cProverStatus" in m:
            status = m["cProverStatus"]
        # Each property's verdict is in a list of results, or, with --stop-on-fail, the one that
        # failed is a message of its own.
        for p in m.get("result", []) + ([m] if "property" in m else []):
            if p.get("status") in ("FAILURE", "failed"):
                failed.append((p["property"].split(".")[-2], p.get("description", "")))
    if status == "failure" and not failed:
        fail("%s failed with no property named" % shlex.join(command[:3]))
    errors = [m["messageText"] for m in out if m.get("messageType") == "ERROR"]
    if status not in ("success", "failure") or errors:
        fail("%s ended without a verdict (exit %d): %s" % (shlex.join(command[:3]), r.returncode,
                                                           "; ".join(errors) or r.stderr[-2000:]))
    return status, failed, seconds


def described(failed):
    return "; ".join("%s: %s" % f for f in failed)


def edited(name, edits):
    """core/load.c with each (text, replacement) made once; the text must occur exactly once."""
    with open(LOAD, encoding="utf-8") as f:
        text = f.read()
    for old, new in edits:
        if text.count(old) != 1:
            fail("%s: %r occurs %d times in core/load.c, not once" % (name, old, text.count(old)))
        text = text.replace(old, new)
    return text


def job(kind, name, length, mutant, cc, cbmc, tmp):
    """One run in its own folder: (kind, name, length, verdict as expected?, what CBMC said, s)."""
    d = tempfile.mkdtemp(dir=tmp)
    defines = ["FCP_CBMC_BLOB_LEN=%d" % length] + {"reach": ["FCP_CBMC_REACH"],
                                                    "arena": ["FCP_CBMC_PAST_ARENA"]}.get(kind, [])
    edits = [mutant[:2]] if mutant else []
    if kind == "cut" or (kind == "proof" and length < REACH_LEN):
        edits += [(call, CUT_TEXT) for call in CUT]
    load = LOAD
    if edits:
        load = os.path.join(d, "load.c")
        with open(load, "w", encoding="utf-8") as f:
            f.write(edited(name, edits))
    files = [os.path.join(d, "harness.i"), os.path.join(d, "load.i")]
    preprocess(cc, HARNESS, files[0], defines, core=False)
    preprocess(cc, load, files[1], [], core=True)
    status, failed, seconds = verify(cbmc, files, length, stop_on_fail=kind != "proof")
    if kind == "proof":
        ok = status == "success"
        said = "no property fails" if ok else described(failed)
    elif kind == "reach":
        ok = status == "failure" and [text for _, text in failed] == ["reach: no blob loads"]
        said = "a blob loads" if ok else (described(failed) or "no blob loads")
    elif kind == "arena":
        ok = status == "failure" and len(failed) == 1 and failed[0][0] in MEMORY
        said = "the byte past the arena is reported" if ok else (described(failed) or "nothing fails")
    elif kind == "cut":
        ok = status == "failure" and [text for _, text in failed] == [CUT_SAYS]
        said = "the cut is reached" if ok else (described(failed) or "the cut is not reached")
    else:
        want = mutant[2]
        hits = [f for f in failed if (f[0] in want if want is MEMORY else f[1] == want)]
        ok = status == "failure" and bool(hits)
        said = ("found: %s: %s" % hits[0]) if ok else (described(failed) or "nothing fails")
    return kind, name, length, ok, said, seconds


def lengths_of(text, top):
    out = set()
    for part in text.split(","):
        lo, _, hi = part.partition("-")
        lo, hi = int(lo), int(hi or lo)
        if lo > hi or hi > top:
            fail("--lengths %s: %s is not a range within 0 to %d" % (text, part, top))
        out.update(range(lo, hi + 1))
    return sorted(out)


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--max-blob", type=int, default=DEFAULT_MAX_BLOB,
                   help="the proof covers every blob length from 0 to this (default %d)" % DEFAULT_MAX_BLOB)
    p.add_argument("--lengths", help="prove these lengths only, as L or L-L, comma-separated")
    p.add_argument("--jobs", type=int, default=1)
    p.add_argument("--only", choices=["proof", "controls", "mutants"],
                   help="run only the proof, the reach, cut and arena controls, or the mutants")
    a = p.parse_args()
    if a.max_blob < REACH_LEN:
        fail("--max-blob must be at least %d: no smaller blob loads" % REACH_LEN)
    lengths = lengths_of(a.lengths, a.max_blob) if a.lengths else list(range(a.max_blob + 1))
    cc = os.environ.get("CC", "clang")
    cbmc = os.environ.get("CBMC", "cbmc")
    for tool in (cc, cbmc):
        if shutil.which(tool) is None:
            fail("needs %s" % tool)
    version = subprocess.run([cbmc, "--version"], capture_output=True, text=True).stdout.strip()
    print("CBMC %s; blob lengths %s" % (version, "0 to %d" % a.max_blob if not a.lengths else a.lengths),
          flush=True)

    # The long runs first, so that they run beside each other and the short ones fill in after.
    jobs = []
    if a.only in (None, "proof"):
        jobs += [("proof", "fcp_load", n, None) for n in lengths if n >= REACH_LEN]
    if a.only in (None, "controls"):
        jobs.append(("reach", "a blob that loads", REACH_LEN, None))
        jobs.append(("cut", "a blob that passes load_header", REACH_LEN, None))
        jobs.append(("arena", "a write past the arena", REACH_LEN, None))
    if a.only in (None, "mutants"):
        jobs += [("mutant", name, REACH_LEN, (old, new, want)) for name, old, new, want in MUTANTS]
    if a.only in (None, "proof"):
        jobs += [("proof", "fcp_load", n, None) for n in lengths if n < REACH_LEN]
    bad = []
    total = 0.0
    with tempfile.TemporaryDirectory(prefix="fcp-cbmc.") as tmp:
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, a.jobs)) as pool:
            futures = [pool.submit(job, kind, name, n, mutant, cc, cbmc, tmp)
                       for kind, name, n, mutant in jobs]
            for f in concurrent.futures.as_completed(futures):
                try:
                    kind, name, n, ok, said, seconds = f.result()
                except BaseException:
                    pool.shutdown(cancel_futures=True)  # a run that cannot give a verdict ends the tool
                    raise
                total += seconds
                print("%-4s %-6s %s, %d bytes: %s (%.0f s)" % ("ok" if ok else "FAIL", kind, name, n, said,
                                                              seconds), flush=True)
                if not ok:
                    bad.append((kind, name, n))
    if bad:
        fail("%d of %d runs did not give the answer they expect: %s" % (
            len(bad), len(jobs), ", ".join("%s %s at %d bytes" % b for b in sorted(bad, key=str))))
    print("cbmc_load: all %d runs as expected (%.0f s of CBMC)" % (len(jobs), total))
    return 0


if __name__ == "__main__":
    sys.exit(main())
