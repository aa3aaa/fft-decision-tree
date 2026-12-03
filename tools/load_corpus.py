#!/usr/bin/env python3
"""Corpus for the differential test of the C loader and executor (core_tests/test_load.c,
load_corpus_matches_model).

Writes, into OUT_DIR:
    index.tsv     one line per blob: name, the model's status (OK or a rule), n, and W(P)
                  (tools/fmt_model.py plan_work; n and W(P) are 0 unless the status is OK)
    <name>.blob   the blob
    <name>.io     for an OK blob: n lines "re_in im_in re_out im_out", the input and the model's
                  output (tools/fmt_model.py execute), each as a Python float repr. Only a blob
                  with W(P) <= EXECUTE_MAX_WORK is executed, and the C test fails if any OK blob
                  is above it, so a large plan that verifies is reported instead of being run.

The blobs come from tools/fmt_model.py: random structural plans (most break some rule, some
pass), the four lowerings of tools/lowerings/ (Stockham, Good-Thomas, Rader, Bluestein) at small
n in both directions and both placements, byte mutations of the plans that pass, and every blob
of the model's own self-test.
The C loader must give the same status as the model for every blob, and on OK the same W(P),
and the executor must reproduce the model's output.

Before it writes anything, check_golden holds the model to the committed golden blobs
(core_tests/golden/README.md), so a ctest run that gets past this fixture has had both readers of
the format on the same fixed files: the core's side is core_tests/test_golden.c.

    python3 -I tools/load_corpus.py OUT_DIR [--plans N] [--seed S] [--golden DIR]
"""
import argparse
import hashlib
import math
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(1, os.path.join(HERE, "lowerings"))
import fmt_model as M  # noqa: E402

COMBOS = ([(M.OP_DFT, r, f) for r in M.FIXED_RADICES for f in (0, M.DFT_TW_IN, M.DFT_TW_OUT)]
          + [(M.OP_DFT, r, M.DFT_GENERIC) for r in (2, 3, 5, 6, 9, 11)]
          + [(M.OP_CMUL, 1, 0), (M.OP_COPY, 1, 0), (M.OP_ZERO, 1, 0)]
          + [(M.OP_SUM, r, 0) for r in (2, 3, 5)] + [(M.OP_ADDB, r, 0) for r in (1, 2, 3)])


def dense(rng, counts, e):
    """A random dense tiling: strides for counts plus inner for e, nested in a random order."""
    items = [("d", i, c) for i, c in enumerate(counts)] + ([("e", 0, e)] if e > 1 else [])
    rng.shuffle(items)
    strides, inner, s = [0] * len(counts), 0, 1
    for kind, i, c in items:
        if kind == "d":
            strides[i] = s
        else:
            inner = s
        s *= c
    return strides, inner, s


def rand_plan(rng):
    n = rng.choice([1, 2, 3, 4, 5, 6, 7, 8, 9, 12, 16, 20, 32])
    in_place = rng.random() < 0.3
    b = M.Builder(n, inverse=rng.random() < 0.3, in_place=in_place)
    for _ in range(rng.randint(0, 3)):
        b.scratch(rng.randint(1, 48))
    ct = b.complex_table([complex(rng.uniform(-1, 1), rng.uniform(-1, 1)) for _ in range(64)])
    lens = [bf.len for bf in b.buffers]
    perms = {}

    def perm_table(k):
        if k not in perms:
            p = list(range(k))
            rng.shuffle(p)
            perms[k] = b.index_table(p, perm=True)
        return perms[k]

    def src_target():
        t = rng.randrange(len(lens))
        if in_place and t == M.IN_ID and rng.random() < 0.9:
            t = M.OUT_ID  # mostly follow the buffer-1 rule, sometimes break it (D3)
        return t

    nops = rng.randint(1, 5)
    for o in range(nops):
        last = o == nops - 1 and rng.random() < 0.8
        opcode, r, f = rng.choice(COMBOS)
        e_dst, e_src, e_aux, auxk = M.schema(opcode, r, f)
        ndim = rng.randint(0, 2)
        counts = [rng.randint(1, 3) for _ in range(ndim)]
        tgt = M.OUT_ID if last else rng.randrange(1, len(lens))
        st, inner, ext = dense(rng, counts, e_dst)
        if ext > lens[tgt]:
            continue
        if rng.random() < 0.2 and ext == lens[tgt]:
            dst = M.idx(tgt, perm_table(ext), 0, inner, st)
        else:
            dst = M.aff(tgt, rng.randint(0, lens[tgt] - ext), inner, st)
        src = None
        if e_src:
            stgt = src_target()
            if rng.random() < 0.5:
                sst, sinner, sext = dense(rng, counts, e_src)
            else:
                sst = [rng.choice([0, 1, 2]) for _ in counts]
                sinner = rng.choice([0, 1, 2]) if e_src > 1 else 0
                sext = 1 + sum((c - 1) * s for c, s in zip(counts, sst)) + (e_src - 1) * sinner
            if sext > lens[stgt]:
                continue
            if rng.random() < 0.15:
                src = M.idx(stgt, perm_table(lens[stgt]), 0, sinner, sst)
            else:
                src = M.aff(stgt, rng.randint(0, lens[stgt] - sext), sinner, sst)
            if rng.random() < 0.15:
                src = dst  # an in-place op
        aux = None
        if auxk == M.AUX_TABLE:
            aux = M.aff(ct, rng.randint(0, 3), 1 if e_aux > 1 else 0,
                        [0 if f == M.DFT_GENERIC else rng.choice([0, 1, 4]) for _ in counts])
        elif auxk == M.AUX_BUFFER:
            atgt = src_target()
            aux = M.aff(atgt, rng.randrange(lens[atgt]), 0, [0 for _ in counts])
        try:
            b.op(opcode, r, f, counts, dst, src, aux)
        except ValueError:
            pass
    if not b.ops:
        b.zero(dst=M.aff(M.OUT_ID, strides=[1]), counts=[n])
    return b


def lowered_blobs():
    """Plans from the four lowerings, small enough that the model executes them quickly."""
    import lower_bluestein as LB
    import lower_goodthomas as LG
    import lower_rader as LR
    import lower_stockham as LS

    out = []
    flags = [(inv, ip) for inv in (False, True) for ip in (False, True)]
    for n in (8, 12, 16, 30, 45, 60, 64, 80, 120, 128, 210, 343):
        for name, radices in sorted(LS.orderings(n).items()):
            for inv, ip in flags:
                for tw in ("in", "out"):
                    b = LS.stockham(n, radices, inverse=inv, in_place=ip, tw=tw)
                    out.append(("st%d_%s_%s%d%d" % (n, name, tw, inv, ip), b.blob()))
    for n1, n2 in ((3, 4), (4, 5), (5, 7), (7, 8), (9, 16)):
        for variant in ("scratch", "direct", "rotated"):
            for inv, ip in flags:
                try:
                    b = LG.lower_gt(n1, n2, inverse=inv, in_place=ip, variant=variant)
                except ValueError:
                    continue
                out.append(("gt%dx%d_%s%d%d" % (n1, n2, variant, inv, ip), b.blob()))
    for p in (5, 7, 11, 13, 17, 23, 31, 37, 67, 97, 131):
        for form in ("a", "b"):
            for inv, ip in flags:
                try:
                    b = LR.lower_rader(p, form=form, inverse=inv, in_place=ip)
                except ValueError:
                    continue
                out.append(("ra%d%s%d%d" % (p, form, inv, ip), b.blob()))
    for n in (3, 5, 11, 17, 29, 37, 61):
        for inv, ip in flags:
            b, _ = LB.build_bluestein(n, inverse=inv, in_place=ip)
            out.append(("bl%d_%d%d" % (n, inv, ip), b.blob()))
    return out


def mutate(rng, blob):
    b = bytearray(blob)
    kind = rng.random()
    if kind < 0.6:
        for _ in range(rng.randint(1, 3)):
            b[rng.randrange(len(b))] = rng.randrange(256)
    elif kind < 0.8:
        at = rng.randrange(len(b) - 3)
        b[at:at + 4] = rng.choice([0, 1, 2, 0xFFFFFFFF, 1 << 28, (1 << 28) + 1]).to_bytes(4, "little")
    elif kind < 0.9:
        b = b[:rng.randrange(len(b))]
    else:
        b += bytes(rng.choice([1, 8, 64]))
    return bytes(b)


def codelet_footprints():
    """The generated codelet footprint table (core/codelets/codelets.h, FCP_CODELET_FOOTPRINTS),
    as fmt_model.verify's footprints argument, so the model verifies with the same table the C
    loader compiles in. A malformed or missing table is an error, not a default."""
    path = os.path.join(HERE, "..", "core", "codelets", "codelets.h")
    with open(path) as f:
        text = f.read()
    line = next(l for l in text.splitlines() if l.startswith("#define FCP_CODELET_FOOTPRINTS(X) "))
    tw_flags = {"FCP_TW_NONE": 0, "FCP_TW_IN": M.DFT_TW_IN, "FCP_TW_OUT": M.DFT_TW_OUT}
    out = {}
    for entry in line.split("(X) ", 1)[1].split(") X("):
        fields = [v.strip() for v in entry.strip().removeprefix("X(").removesuffix(")").split(",")]
        r, tw, nums = int(fields[0]), tw_flags[fields[1]], [int(v) for v in fields[2:]]
        assert len(nums) == 9, entry
        slots = []
        for count, lo, hi in (nums[0:3], nums[3:6], nums[6:9]):
            offsets = tuple(range(lo, hi + 1)) if count else ()
            assert len(offsets) == count, entry  # count, lowest, highest: dense or malformed
            slots.append(offsets)
        out[(M.OP_DFT, r, tw)] = tuple(slots)
    assert len(out) == 21, len(out)
    return out


FOOTPRINTS = codelet_footprints()
EXECUTE_MAX_WORK = 1 << 20  # core_tests/test_load.c CORPUS_MAX_EXEC_WORK


GOLDEN_COLUMNS = ("file", "bytes", "sha256", "status", "name", "n", "flags", "work_elems", "work",
                  "L", "io", "source")


def golden_staging(plan):
    """The elements fcp_plan_work_elems adds to the header's work_elems (docs/format.md section 4):
    128 when a DFT op is GENERIC or has an INDEXED slot."""
    return 128 if any(op.opcode == M.OP_DFT and (op.op_flags & M.DFT_GENERIC
                                                 or M.SLOT_INDEXED in (op.dst.kind, op.src.kind))
                      for op in plan.ops) else 0


def check_golden_blob(row, blob, status, detail, read_io):
    """What the manifest's row for a blob says differently from the model, as a list. (status,
    detail) is the model's verify()."""
    rule = row["name"].split("_")[2] if row["name"].startswith("FCP_E_") else row["name"][4:]
    if status != rule:
        return ["the model says %s (%s), the manifest %s" % (status, detail, row["name"])]
    if status != "OK":
        return []
    plan = M.decode(blob)
    work = M.plan_work(plan)
    bad = []
    for column, got in (("n", plan.n), ("flags", plan.flags), ("work", work),
                        ("work_elems", plan.work_elems + golden_staging(plan))):
        if row[column] != str(got):
            bad.append("%s is %s in the manifest, %d in the model" % (column, row[column], got))
    runs = work <= EXECUTE_MAX_WORK
    if runs != (row["io"] != "-") or runs != (row["L"] != "-"):
        bad.append("L and io are for exactly the plans with W(P) <= 2^20")
    elif runs:
        xy = read_io(row["io"])
        if len(xy) != plan.n or any(len(v) != 4 for v in xy):
            return bad + ["%s does not hold n lines of four numbers" % row["io"]]
        out = M.execute(plan, [complex(v[0], v[1]) for v in xy])
        # As in core_tests/test_golden.c: (8L - 2)u against the rounded reference, 0 for L = 0.
        depth = int(row["L"])
        bound = (8 * depth - 2) * 2.0 ** -53 if depth else 0.0
        num = math.fsum((o.real - v[2]) ** 2 + (o.imag - v[3]) ** 2 for o, v in zip(out, xy))
        den = math.fsum(v[2] ** 2 + v[3] ** 2 for v in xy)
        if not num <= bound ** 2 * den:
            bad.append("error %g, bound %g" % (math.sqrt(num / den), bound))
    return bad


def check_golden(golden):
    """Holds the committed golden files to their manifest and to the model. Every row: the size and
    the SHA-256; every blob: the status, and for a plan that verifies n, flags, work_elems, W(P)
    and its output within 8uL of the reference. The directory must hold exactly the manifest's
    files, MANIFEST.tsv and README.md, not counting names that start with a dot (C17 cannot list a
    directory, so golden_blobs does not see a stray file), and the rows must cover OK and every
    rule. Prints each failure; returns how many."""
    bad = []
    try:
        with open(os.path.join(golden, "MANIFEST.tsv"), newline="") as f:
            lines = f.read().split("\n")
    except OSError as e:
        print("golden: no manifest: %s" % e, file=sys.stderr)
        return 1
    if lines.pop() != "":
        bad.append("MANIFEST.tsv: the last line is cut short")
    if not lines or tuple(lines[0].split("\t")) != GOLDEN_COLUMNS:
        bad.append("MANIFEST.tsv: its first line is not the column names")
    rows = {}
    for at, line in enumerate(lines[1:], 2):
        fields = line.split("\t")
        if len(fields) != len(GOLDEN_COLUMNS) or "" in fields:
            bad.append("MANIFEST.tsv line %d: not %d fields" % (at, len(GOLDEN_COLUMNS)))
        elif fields[0] in rows:
            bad.append("MANIFEST.tsv line %d: %s a second time" % (at, fields[0]))
        else:
            rows[fields[0]] = dict(zip(GOLDEN_COLUMNS, fields))
    listed = set(rows) | {"MANIFEST.tsv", "README.md"}
    present = {f for f in os.listdir(golden) if not f.startswith(".")}  # not a .DS_Store
    bad += ["%s: in the manifest, not in the directory" % f for f in sorted(listed - present)]
    bad += ["%s: in the directory, not in the manifest" % f for f in sorted(present - listed)]

    def read_io(name):
        with open(os.path.join(golden, name)) as f:
            return [[float.fromhex(v) for v in line.split()] for line in f]

    covered = set()
    for name in sorted(set(rows) & present):
        row = rows[name]
        with open(os.path.join(golden, name), "rb") as f:
            data = f.read()
        if row["bytes"] != str(len(data)):
            bad.append("%s: %d bytes, the manifest says %s" % (name, len(data), row["bytes"]))
        if row["sha256"] != hashlib.sha256(data).hexdigest():
            bad.append("%s: not the manifest's SHA-256" % name)
        if name.endswith(".io"):  # by the name, so that a '-' for the status cannot skip a blob
            bad += ["%s: a vector file with %s = %s" % (name, c, row[c])
                    for c in GOLDEN_COLUMNS[3:11] if row[c] != "-"]
            continue
        if not row["status"].isdigit():
            bad.append("%s: a blob with status %s" % (name, row["status"]))
        status, detail = M.verify(data, FOOTPRINTS)
        covered.add(status)
        try:
            found = check_golden_blob(row, data, status, detail, read_io)
        except (OSError, RuntimeError, ValueError) as e:
            found = [str(e)]
        bad += ["%s: %s" % (name, b) for b in found]
    bad += ["no golden blob for %s" % r for r in ("OK",) + M.RULES if r not in covered]
    for b in bad:
        print("golden: " + b, file=sys.stderr)
    print("golden: %d files in the manifest, %d failures" % (len(rows), len(bad)))
    return len(bad)


def selftest_blobs():
    """Every blob the model's self-test verifies, by wrapping verify()."""
    seen = []
    real = M.verify

    def spy(blob, footprints=None):
        seen.append(bytes(blob))
        return real(blob, footprints)

    M.verify = spy
    devnull = open(os.devnull, "w")
    old = sys.stdout
    sys.stdout = devnull
    try:
        M._selftest()
    finally:
        sys.stdout = old
        M.verify = real
        devnull.close()
    return seen


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--plans", type=int, default=3000)
    ap.add_argument("--seed", type=int, default=0x4643504C4F414431)  # 'FCPLOAD1'
    ap.add_argument("--seeds-dir", help="also write a small fuzz seed corpus of valid blobs here")
    ap.add_argument("--golden", default=os.path.join(HERE, "..", "core_tests", "golden"),
                    help="the directory of golden blobs to check first")
    a = ap.parse_args(argv[1:])
    if check_golden(a.golden):
        return 1
    rng = random.Random(a.seed)
    os.makedirs(a.out, exist_ok=True)
    rows, valid = [], []
    blobs = [("self%04d" % i, blob) for i, blob in enumerate(selftest_blobs())]
    for i in range(a.plans):
        blobs.append(("plan%05d" % i, rand_plan(rng).blob()))
    blobs += lowered_blobs()
    counts = {}

    def emit(name, blob):
        status, _ = M.verify(blob, FOOTPRINTS)
        counts[status] = counts.get(status, 0) + 1
        with open(os.path.join(a.out, name + ".blob"), "wb") as f:
            f.write(blob)
        n = work = 0
        if status == "OK":
            plan = M.decode(blob)
            n, work = plan.n, M.plan_work(plan)
        if status == "OK" and work <= EXECUTE_MAX_WORK:
            x = M._vec(n)
            y = M.execute(plan, x)
            with open(os.path.join(a.out, name + ".io"), "w") as f:
                for xi, yi in zip(x, y):
                    f.write("%r %r %r %r\n" % (xi.real, xi.imag, yi.real, yi.imag))
            valid.append(blob)
        rows.append("%s\t%s\t%d\t%d\n" % (name, status, n, work))

    for name, blob in blobs:
        emit(name, blob)
    for i in range(a.plans):
        if not valid:
            break
        emit("mut%05d" % i, mutate(rng, rng.choice(valid)))
    with open(os.path.join(a.out, "index.tsv"), "w") as f:
        f.writelines(rows)
    if a.seeds_dir:
        # Valid blobs of at most 4 KiB: every 4th Stockham plan, the other lowerings' plans, and
        # every 50th random plan. Small and varied, so the fuzzer starts from every op and rule.
        os.makedirs(a.seeds_dir, exist_ok=True)
        picked, st = [], 0
        for name, blob in blobs:
            if len(blob) > 4096 or M.verify(blob, FOOTPRINTS)[0] != "OK":
                continue
            if name.startswith("st"):
                st += 1
                if st % 4 != 1:
                    continue
            elif name.startswith("plan"):
                if int(name[4:]) % 50 != 0:
                    continue
            elif name[:2] not in ("gt", "ra", "bl"):
                continue
            picked.append((name, blob))
        for name, blob in picked:
            with open(os.path.join(a.seeds_dir, name), "wb") as f:
                f.write(blob)
        print("seeds: %d blobs in %s" % (len(picked), a.seeds_dir))
    order = ["OK"] + list(M.RULES)
    print("corpus: %d blobs: %s" % (len(rows), ", ".join(
        "%s %d" % (k, counts[k]) for k in order if k in counts)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
