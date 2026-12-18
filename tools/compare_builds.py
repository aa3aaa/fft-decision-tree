#!/usr/bin/env python3
"""Build 2 of fcp_slot against build 1 (docs/prereg.md section 3, Seeds and builds).

"Build 2 links the object files in the reverse of build 1's order and adds -falign-functions=64;
nothing else differs." This reads two build directories and fails unless all of it holds:

- sources: the two come from one source tree, or from two with the same code in them;
- commands: every object of fcp_slot has the same compile command in both, but for the source and build
  directories, -falign-functions=64 in build 2, and FCP_SLOT_BUILD, 1 in build 1 and 2 in build 2, which
  tells the binary which build it is;
- link: the two link commands are the same, but for the order of the object files, which is reversed,
  and the build directory. They name no archive;
- map: the linker read the object files in that order (its map, which every build of fcp_slot writes
  beside it), and laid their code out in it: every function, and after them, in the same order, the
  cold pieces that clang splits off (`.cold.N`). A function that the linker folded into an identical
  one has no object of its own there ("linker synthesized"), and is left out;
- code: both hold the same functions, and one that comes from the same object in both has the same
  size, up to the padding that the alignment adds. An inline function or a template's instance is in
  every object that uses it, and the linker keeps the first copy, so reversing the order takes some of
  them from another object, where clang may have compiled them otherwise. Those are counted;
- alignment: in build 2 every function starts at a multiple of 64. Clang does not align the pieces it
  splits off (`.cold.N`, `_OUTLINED_FUNCTION_N`), so those are left out, and counted. In build 1 some
  function does not, or the option would change nothing.

It builds, runs and times nothing. macOS only, but for --selftest.

Usage: python3 -I tools/compare_builds.py [BUILD1 BUILD2]     (default: build/release build/release-b2)
       python3 -I tools/compare_builds.py --selftest
"""
import collections
import hashlib
import json
import os
import re
import shlex
import subprocess
import sys

ALIGN = 64
FLAG = f"-falign-functions={ALIGN}"
COLD = re.compile(r"\.cold(\.\d+)?$")
SPLIT_OFF = re.compile(COLD.pattern + r"|^_OUTLINED_FUNCTION_\d+$")

CODE_DIRS = ("core", "include", "ref", "planner", "model", "bench", "tests", "results/prereg")

# sources: path in the tree -> SHA-256; commands: object file -> compile command, in words; link: the
# link command, in words; objects: the object files in the linker's order; symbols: (address, size,
# object file or "", name) of __text.
Build = collections.namedtuple("Build", "sources commands link objects symbols")


def parse_map(text):
    """The object files, __text's (address, size) and its symbols, from ld's map."""
    files, section, symbols, part = {}, None, [], None
    for line in text.splitlines():
        if line.startswith("#"):
            if line in ("# Object files:", "# Sections:", "# Symbols:"):
                part = line
            elif not line.startswith("# Address"):
                part = None  # the path and architecture, and the dead-stripped symbols
        elif part == "# Object files:":
            m = re.fullmatch(r"\[\s*(\d+)\] (.*)", line)
            files[int(m[1])] = m[2]
        elif part == "# Sections:" and line.endswith("\t__TEXT\t__text"):
            address, size = line.split("\t")[:2]
            section = (int(address, 16), int(size, 16))
        elif part == "# Symbols:":
            m = re.fullmatch(r"(0x[0-9A-F]+)\t(0x[0-9A-F]+)\t\[\s*(\d+)\] (.*)", line)
            if m:
                name = files[int(m[3])]
                symbols.append((int(m[1], 16), int(m[2], 16), "" if int(m[3]) == 0 else name, m[4]))
    if section is None:
        raise ValueError("the link map has no __text section")
    lo, size = section
    inputs = [f for k, f in sorted(files.items()) if k != 0 and not f.endswith(".tbd")]
    return inputs, section, [s for s in symbols if lo <= s[0] < lo + size]


def code_of(tree):
    found = {}
    for top in CODE_DIRS:
        for folder, _, names in os.walk(os.path.join(tree, top)):
            for name in names:
                path = os.path.join(folder, name)
                with open(path, "rb") as f:
                    found[os.path.relpath(path, tree)] = hashlib.sha256(f.read()).hexdigest()
    return found


def load(directory):
    root = os.path.realpath(directory)
    with open(os.path.join(root, "CMakeCache.txt")) as f:
        tree = re.search(r"^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$", f.read(), re.M)[1]

    def words(command):
        return [w.replace(root, "BUILD").replace(tree, "SOURCE") for w in shlex.split(command)]

    link = subprocess.run(["ninja", "-C", root, "-t", "commands", "-s", "bench/fcp_slot"], check=True,
                          capture_output=True, text=True).stdout.splitlines()[-1]
    binary = os.path.join(root, "bench", "fcp_slot")
    with open(binary + ".map", errors="replace") as f:
        objects, section, symbols = parse_map(f.read())
    # The map is this binary's: its __text is where the binary has it.
    dump = subprocess.run(["xcrun", "otool", "-l", binary], check=True, capture_output=True, text=True).stdout
    m = re.search(r"sectname __text\n\s+segname __TEXT\n\s+addr (\w+)\n\s+size (\w+)", dump)
    if m is None or (int(m[1], 16), int(m[2], 16)) != section:
        raise ValueError(f"{binary}.map is not this binary's: build fcp_slot again")
    commands = {}
    with open(os.path.join(root, "compile_commands.json")) as f:
        for entry in json.load(f):
            command = words(entry["command"])
            commands[command[command.index("-o") + 1]] = command
    return Build(code_of(tree), commands, words(link), objects, symbols)


def is_object(word):
    return word.endswith(".o")


def compare(one, two):
    """(what held, what failed), each a list of lines."""
    ok, bad = [], []

    def check(what, problems):
        (bad if problems else ok).append(f"{what}: {problems[0]}" if problems else what)

    differ = sorted({k for k, _ in one.sources.items() ^ two.sources.items()})
    check(f"both come from the same {len(one.sources)} files of code", [f"{k} differs" for k in differ])

    problems = []
    for obj in one.objects:
        a, b = one.commands.get(obj), two.commands.get(obj)
        if a is None or b is None:
            problems.append(f"{obj} has no compile command in build {1 if a is None else 2}")
            continue
        a = ["-DFCP_SLOT_BUILD=N" if w == "-DFCP_SLOT_BUILD=1" else w for w in a]
        b = ["-DFCP_SLOT_BUILD=N" if w == "-DFCP_SLOT_BUILD=2" else w for w in b]
        if b.count(FLAG) != 1 or FLAG in a:
            problems.append(f"{obj}: {FLAG} must be in build 2's command, and there alone")
            continue
        b.remove(FLAG)
        if a != b:
            problems.append(f"{obj}: the commands differ in {sorted(set(a) ^ set(b)) or 'their order'}")
    if sum("-DFCP_SLOT_BUILD=1" in c for c in one.commands.values()) == 0:
        problems.append("no object of build 1 is told its build")
    check(f"the compile commands of {len(one.objects)} objects differ in {FLAG} alone", problems)

    a, b = ([w for w in x.link if is_object(w)] for x in (one, two))
    rest_a, rest_b = ([w for w in x.link if not is_object(w)] for x in (one, two))
    problems = []
    if not a or b != a[::-1]:
        problems.append("build 2's object files are not build 1's in reverse")
    if rest_a != rest_b:
        problems.append(f"the rest of it differs in {sorted(set(rest_a) ^ set(rest_b)) or 'its order'}")
    if any(w.endswith(".a") for w in rest_a + rest_b):
        problems.append("it names an archive")
    check("the link commands differ in the order of the object files alone, reversed", problems)

    problems = []
    for k, x in enumerate((one, two), 1):
        if x.objects != [w for w in x.link if is_object(w)]:
            problems.append(f"build {k}'s linker did not read the object files in its command's order")
        place = {o: i for i, o in enumerate(x.objects)}
        where = [(COLD.search(s[3]) is not None, place[s[2]]) for s in sorted(x.symbols) if s[2] != ""]
        if any(q < p for p, q in zip(where, where[1:])):
            problems.append(f"build {k}'s code is not laid out in the order of its object files")
    check("the code of both is laid out in the order of their object files", problems)

    names = [collections.Counter(s[3] for s in x.symbols) for x in (one, two)]
    sizes = [collections.defaultdict(list) for _ in (one, two)]
    for x, d in zip((one, two), sizes):
        for _, size, obj, name in x.symbols:
            if obj != "":
                d[obj, name].append(size)
    both = sizes[0].keys() & sizes[1].keys()
    problems = [f"{name} is not in both" for name in sorted((names[0] - names[1]) + (names[1] - names[0]))]
    for obj, name in sorted(both):
        a, b = sizes[0][obj, name], sizes[1][obj, name]
        if len(a) != len(b) or any(abs(q - p) >= ALIGN for p, q in zip(a, b)):
            problems.append(f"{name} of {obj} is {a} bytes in build 1 and {b} in build 2")
    moved = {name for _, name in sizes[0].keys() - both} & {name for _, name in sizes[1].keys() - both}
    check(f"both hold the same {len(one.symbols)} functions, each from the same object of the same size "
          f"up to padding; {len(moved)} come from another object's copy", problems)

    off = [[s[3] for s in x.symbols if s[0] % ALIGN and not SPLIT_OFF.search(s[3])] for x in (one, two)]
    split = sum(1 for s in two.symbols if SPLIT_OFF.search(s[3]))
    problems = []
    if off[1]:
        problems.append(f"{off[1][0]} does not, with {len(off[1]) - 1} more")
    if not off[0]:
        problems.append("so does every function of build 1: the option changes nothing")
    check(f"every function of build 2 starts at a multiple of {ALIGN}, but for {split} pieces split off one; "
          f"{len(off[0])} of build 1's do not", problems)
    return ok, bad


def selftest():
    def made(reverse):
        objects = ["m.o", "x.o", "y.o"]
        commands = {o: ["clang++", "-O3", "-o", o, "-c", o[0] + ".cpp"] for o in objects}
        commands["m.o"].insert(1, "-DFCP_SLOT_BUILD=" + ("2" if reverse else "1"))
        if reverse:
            objects.reverse()
            for c in commands.values():
                c.insert(2, FLAG)
        names = {"m.o": [("_main", 100)], "x.o": [("_f", 60), ("_f.cold.1", 20)], "y.o": [("_g", 130)]}
        inputs = ["linker synthesized", *objects, "/S/libc.tbd"]
        files = "".join(f"[{i:3}] {o}\n" for i, o in enumerate(inputs))
        at, symbols = 0x1000, ""
        for cold in (False, True):
            for i, o in enumerate(objects, 1):
                for name, size in names[o]:
                    if (".cold" in name) != cold:
                        continue
                    if reverse and not cold:
                        at = (at + ALIGN - 1) // ALIGN * ALIGN
                    symbols += f"0x{at:08X}\t0x{size:08X}\t[{i:3}] {name}\n"
                    at += size
        text = (f"# Path: t\n# Arch: arm64\n# Object files:\n{files}"
                "# Sections:\n# Address\tSize\tSegment\tSection\n"
                f"0x00001000\t0x{at - 0x1000:08X}\t__TEXT\t__text\n0x00009000\t0x00000010\t__TEXT\t__const\n"
                f"# Symbols:\n# Address\tSize\tFile  Name\n{symbols}0x00009000\t0x00000010\t[  1] _table\n"
                f"# Dead Stripped Symbols:\n<<dead>>\t0x00000010\t[  1] _gone\n")
        read, _, syms = parse_map(text)
        return Build({"bench/x.cpp": "aa"}, commands, ["clang++", *objects, "-o", "fcp_slot"], read, syms)

    failed = 0

    def expect(what, text, edit):
        nonlocal failed
        one, two = made(False), made(True)
        one, two = edit(one, two) or (one, two)
        _, bad = compare(one, two)
        good = not bad if text is None else any(text in b for b in bad)
        failed += 0 if good else 1
        print(f"{'ok' if good else 'not ok'} - {what}" + ("" if good else f": {bad}"))

    def command(build, obj, old, new):
        c = build.commands[obj]
        c[c.index(old)] = new

    def symbol(build, name, **change):
        i = [s[3] for s in build.symbols].index(name)
        s = dict(zip(("at", "size", "obj"), build.symbols[i]), **change)
        build.symbols[i] = (s["at"], s["size"], s["obj"], name)

    def rename(build, name, to):
        build.symbols[:] = [(*s[:3], to if s[3] == name else s[3]) for s in build.symbols]

    expect("two builds as the prereg has them", None, lambda a, b: None)
    expect("a function folded into an identical one has no object of its own", None,
           lambda a, b: symbol(b, "_f", obj=""))
    expect("an inline function taken from another object, of another size", None,
           lambda a, b: symbol(b, "_f", obj="m.o", size=300))
    expect("a source file changed between the builds", "bench/x.cpp differs",
           lambda a, b: b.sources.update({"bench/x.cpp": "bb"}))
    expect("another optimisation level in one file", "differ in",
           lambda a, b: command(b, "x.o", "-O3", "-O2"))
    expect("no alignment flag in one file", FLAG, lambda a, b: b.commands["y.o"].remove(FLAG))
    expect("the alignment flag in build 1 too", FLAG, lambda a, b: a.commands["y.o"].append(FLAG))
    expect("build 2 told that it is build 1", "differ in",
           lambda a, b: command(b, "m.o", "-DFCP_SLOT_BUILD=2", "-DFCP_SLOT_BUILD=1"))
    expect("an object with no command", "no compile command", lambda a, b: b.commands.pop("x.o") and None)
    expect("the same link order twice", "in reverse",
           lambda a, b: (a, b._replace(link=a.link, objects=a.objects)))
    expect("one more link flag", "the rest of it", lambda a, b: b.link.append("-dead_strip"))
    expect("an archive in both links", "archive",
           lambda a, b: (a.link.append("x.a"), b.link.append("x.a")) and None)
    expect("a linker that read them in another order", "did not read",
           lambda a, b: (a, b._replace(objects=a.objects)))
    expect("code laid out in another order", "not laid out", lambda a, b: symbol(b, "_g", at=0x8000))
    expect("a cold piece before the functions", "not laid out", lambda a, b: symbol(b, "_f.cold.1", at=0x900))
    expect("a function in one build only", "not in both", lambda a, b: rename(b, "_g", "_h"))
    expect("a function that grew by 64 bytes", "bytes in build 1",
           lambda a, b: symbol(b, "_g", size=130 + ALIGN))
    expect("a function of build 2 off a multiple of 64", "_g does not",
           lambda a, b: symbol(b, "_g", at=0x1004))
    expect("an alignment that build 1 has already", "changes nothing",
           lambda a, b: (a._replace(symbols=[(s[0] * ALIGN, *s[1:]) for s in a.symbols]), b))
    return 1 if failed else 0


def main(argv):
    if argv == ["--selftest"]:
        return selftest()
    if len(argv) not in (0, 2) or any(a.startswith("-") for a in argv):
        print(__doc__[__doc__.index("Usage:"):].strip(), file=sys.stderr)
        return 2
    try:
        one, two = (load(d) for d in (argv or ["build/release", "build/release-b2"]))
    except (OSError, ValueError, subprocess.CalledProcessError) as e:
        print(f"compare_builds.py: {e}", file=sys.stderr)
        return 2
    ok, bad = compare(one, two)
    for line in ok:
        print("ok  ", line)
    for line in bad:
        print("FAIL", line)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
