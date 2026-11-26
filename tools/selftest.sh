#!/bin/sh
# Self-tests for the checks in tools/: each check must pass a compliant input and fail each
# violation it claims to catch. The checks are the evidence for the core's safety claims, so a
# check that silently stops catching something is a bug. CI's lint job runs this on Linux (GNU nm
# and objdump); it also runs on macOS.
#
# Usage: tools/selftest.sh        (CC selects the C compiler; default cc)
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
CC=${CC:-cc}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/fcp-selftest.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

n=0
failed=0
# expect pass|fail <description> <command...>: run the command, quietly, and check its outcome.
expect() {
    want=$1
    what=$2
    shift 2
    n=$((n + 1))
    if "$@" >"$tmp/out" 2>&1; then got=pass; else got=fail; fi
    if [ "$got" = "$want" ]; then
        echo "ok $n - $what"
    else
        echo "not ok $n - $what (expected $want, got $got)"
        sed 's/^/#   /' "$tmp/out" | tail -15
        failed=$((failed + 1))
    fi
}

# Forbidden test strings are assembled at run time, so this file itself passes the provenance check.
id_like=$(printf 'z%s' 1234567)
course_like=$(printf '%sP%s' COM 9999)

# ---- check_freestanding.sh ---------------------------------------------------------
fs="$tmp/fs"
mkdir -p "$fs"
obj() { # obj <name> <source text>: compile and archive one member as lib<name>.a
    printf '%s\n' "$2" >"$fs/$1.c"
    "$CC" -std=c17 -O2 -ffreestanding -fno-common -c "$fs/$1.c" -o "$fs/$1.o"
    rm -f "$fs/lib$1.a"
    ar rcs "$fs/lib$1.a" "$fs/$1.o" 2>/dev/null
}
FS="$root/tools/check_freestanding.sh"
obj copy 'struct big { char b[512]; };
void fcp_copy(struct big *d, const struct big *s);
void fcp_copy(struct big *d, const struct big *s) { *d = *s; }
void fcp_zero(double *p, unsigned long n);
void fcp_zero(double *p, unsigned long n) { __builtin_memset(p, 0, n * sizeof *p); }'
expect pass "freestanding: memcpy/memset (bzero on Darwin) only" "$FS" "$fs/libcopy.a"
obj a 'int fcp_b(int); int fcp_a(int); int fcp_a(int x) { return fcp_b(x) + 1; }'
obj b 'int fcp_b(int); int fcp_b(int x) { return x * 2; }'
rm -f "$fs/libab.a" && ar rcs "$fs/libab.a" "$fs/a.o" "$fs/b.o" 2>/dev/null
expect pass "freestanding: calls between archive members" "$FS" "$fs/libab.a"
obj heap 'void *malloc(unsigned long); void *fcp_h(void); void *fcp_h(void) { return malloc(4); }'
expect fail "freestanding: rejects a malloc call" "$FS" "$fs/libheap.a"
obj data 'int fcp_counter = 3; int fcp_get(void); int fcp_get(void) { return fcp_counter++; }'
expect fail "freestanding: rejects .data" "$FS" "$fs/libdata.a"
obj bss 'static int z; int fcp_bump(void); int fcp_bump(void) { return ++z; }'
expect fail "freestanding: rejects .bss" "$FS" "$fs/libbss.a"
obj common 'extern int fcp_state; int fcp_state __attribute__((common)); int fcp_s(void); int fcp_s(void) { return fcp_state; }'
expect fail "freestanding: rejects common symbols" "$FS" "$fs/libcommon.a"
printf 'not an archive\n' >"$fs/junk.a"
expect fail "freestanding: refuses a file it cannot read" "$FS" "$fs/junk.a"
printf 'int fcp_g = 1; int fcp_r(void); int fcp_r(void) { return fcp_g; }\n' >"$fs/lto.c"
if "$CC" -flto -O2 -c "$fs/lto.c" -o "$fs/lto.o" 2>/dev/null; then
    rm -f "$fs/liblto.a" && ar rcs "$fs/liblto.a" "$fs/lto.o" 2>/dev/null || true
    expect fail "freestanding: refuses LTO bitcode instead of passing it" "$FS" "$fs/liblto.a"
fi

# ---- check_instrumented.sh -----------------------------------------------------------
CI_SH="$root/tools/check_instrumented.sh"
printf 'int fcp_load1(const int *p); int fcp_load1(const int *p) { return p[1]; }\n' >"$fs/san.c"
"$CC" -O1 -fsanitize=address -c "$fs/san.c" -o "$fs/san.o"
rm -f "$fs/libsan.a" && ar rcs "$fs/libsan.a" "$fs/san.o" 2>/dev/null
expect pass "instrumented: accepts an ASan-built archive" "$CI_SH" "$fs/libsan.a" __asan_init
"$CC" -O1 -c "$fs/san.c" -o "$fs/plain.o"
rm -f "$fs/libmixed.a" && ar rcs "$fs/libmixed.a" "$fs/san.o" "$fs/plain.o" 2>/dev/null
expect fail "instrumented: rejects an archive with one uninstrumented member" "$CI_SH" "$fs/libmixed.a" __asan_init

# ---- core_config.h poison list and -nostdlibinc (the compiler-side guarantee) ---------
cc_core() { # cc_core <source text>: compile as the build compiles a core file
    printf '%s\n' "$1" >"$tmp/core_probe.c"
    "$CC" -std=c17 -ffreestanding -nostdlibinc -fno-common -ffp-contract=off \
        -include "$root/core/core_config.h" -I"$root/include" -c "$tmp/core_probe.c" -o "$tmp/core_probe.o"
}
expect pass "core flags: a clean core file compiles" cc_core '#include <stdint.h>
#include "fcp/fcp.h"
double fcp_f(double a, double b, double c); double fcp_f(double a, double b, double c) { return __builtin_fma(a, b, c); }'
expect fail "core flags: malloc is a compile error" cc_core 'void *fcp_h(void); void *fcp_h(void) { return malloc(4); }'
expect fail "core flags: a macro alias of alloca is a compile error" cc_core '#define STACK __builtin_alloca
void fcp_s(unsigned long n); void fcp_s(unsigned long n) { char *p = STACK(n); p[0] = 0; }'
expect fail "core flags: a quoted system header is unreachable" cc_core '#include "math.h"
int fcp_x(void); int fcp_x(void) { return 0; }'
expect fail "core flags: -ffast-math is rejected" sh -c 'printf "int fcp_x(void); int fcp_x(void) { return 0; }\n" >"$1/fm.c" &&
    "$2" -std=c17 -ffreestanding -nostdlibinc -ffast-math -include "$3/core/core_config.h" -c "$1/fm.c" -o "$1/fm.o"' _ "$tmp" "$CC" "$root"

# ---- check_core_rules.sh -------------------------------------------------------------
rules_case() { # rules_case <source text>: the rules script on a copy of the core plus one file
    rm -rf "$tmp/rules" && mkdir -p "$tmp/rules/tools" "$tmp/rules/core" "$tmp/rules/include"
    cp "$root/tools/check_core_rules.sh" "$tmp/rules/tools/"
    cp "$root/core/core_config.h" "$tmp/rules/core/"
    cp -R "$root/include/fcp" "$tmp/rules/include/"
    printf '%s\n' "$1" >"$tmp/rules/core/probe.c"
    "$tmp/rules/tools/check_core_rules.sh"
}
expect pass "core rules: comments, strings, char literals and look-alike names are fine" rules_case \
    "/* malloc(4) in a comment */
static const char *s = \"free(p)\"; static const char q = '\"';
static int fcp_e(int exponent, int freedom) { return exponent + freedom + q + (s != 0); }"
expect fail "core rules: a forbidden call" rules_case 'void *fcp_h(void) { return malloc(4); }'
expect fail "core rules: a call split across lines" rules_case 'void *fcp_h(void) { return malloc
    (4); }'
expect fail "core rules: taking the address" rules_case 'void *(*fp)(unsigned long) = &calloc;'
expect fail "core rules: a float libm variant" rules_case 'float fcp_s(float x) { return sinf(x); }'
expect fail "core rules: a hosted header" rules_case '#include <math.h>'
expect fail "core rules: a quoted system header" rules_case '#include "stdio.h"'
expect fail "core rules: #include_next" rules_case '#include_next <stdint.h>'
expect fail "core rules: a computed #include" rules_case '#define H <stdlib.h>
#include H'

# ---- check_provenance.sh -------------------------------------------------------------
new_repo() { # new_repo <dir>: a git repo holding only the provenance script
    rm -rf "$1" && mkdir -p "$1/tools"
    cp "$root/tools/check_provenance.sh" "$1/tools/"
    git -C "$1" init -q
    git -C "$1" add tools
    gcommit "$1" -m base
}
gcommit() { # gcommit <dir> <git commit args...>: commit with a neutral test identity
    d=$1
    shift
    GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@example.com GIT_COMMITTER_NAME=t \
        GIT_COMMITTER_EMAIL=t@example.com git -C "$d" commit -q --no-verify "$@"
}
prov() { # prov <dir> [args]: run the script inside the repo with the neutral identity
    d=$1
    shift
    (cd "$d" && GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@example.com GIT_COMMITTER_NAME=t \
        GIT_COMMITTER_EMAIL=t@example.com tools/check_provenance.sh "$@")
}
stage() { # stage <dir> <path> <printf-format> [args]: write a file and force-add it
    d=$1
    p=$2
    shift 2
    mkdir -p "$(dirname "$d/$p")"
    # shellcheck disable=SC2059 # the format is the test input
    printf "$@" >"$d/$p"
    git -C "$d" add -f -- "$p"
}
R="$tmp/prov"
new_repo "$R"
expect pass "provenance: a clean repository" prov "$R"
expect pass "provenance: a clean history" prov "$R" --history
for doc in report.pdf "résumé-groupe.pdf" 'group "final".tex' notes.rtf deck.key; do
    new_repo "$R"
    stage "$R" "docs/$doc" 'x\n'
    expect fail "provenance: document file $doc" prov "$R"
done
new_repo "$R"
stage "$R" report.pages/Index/Document.iwa 'x\n'
expect fail "provenance: a .pages package (a directory)" prov "$R"
new_repo "$R"
stage "$R" docs/report.bin '%%PDF-1.7\000\001\002'
expect fail "provenance: a renamed binary outside fuzz/corpus/" prov "$R"
new_repo "$R"
printf 'notes %s\n' "$course_like" | iconv -f UTF-8 -t UTF-16LE >"$R/notes.txt"
git -C "$R" add -f notes.txt
expect fail "provenance: UTF-16 text (binary to git grep)" prov "$R"
new_repo "$R"
stage "$R" fuzz/corpus/plan/seed1 '\001\000\002\003\377'
expect pass "provenance: a binary seed under fuzz/corpus/" prov "$R"
stage "$R" fuzz/corpus/plan/seed2 '%%PDF-1.7\000'
expect fail "provenance: a PDF hidden in fuzz/corpus/" prov "$R"
new_repo "$R"
stage "$R" notes.md 'id %s\n' "$id_like"
expect fail "provenance: a student-ID-shaped string" prov "$R"
new_repo "$R"
stage "$R" notes.md 'see %s-ish\n' "$(printf '%sP-%s' COM 9999)"
expect fail "provenance: a course code with a hyphen" prov "$R"
new_repo "$R"
stage "$R" "docs/$course_like-notes.md" 'x\n'
expect fail "provenance: a course code in a file name" prov "$R"
new_repo "$R"
stage "$R" docs/old.pdf 'x\n'
gcommit "$R" -m add
git -C "$R" rm -q docs/old.pdf
gcommit "$R" -m remove
expect pass "provenance: a removed document is gone from the index" prov "$R"
expect fail "provenance: ... but --history still finds it" prov "$R" --history
new_repo "$R"
stage "$R" docs/blob.dat '\000\001\002'
gcommit "$R" -m add
git -C "$R" rm -q docs/blob.dat
gcommit "$R" -m remove
expect fail "provenance: --history finds a binary that was committed and removed" prov "$R" --history
new_repo "$R"
gcommit "$R" --allow-empty -m "notes for $course_like"
expect fail "provenance: --history checks commit messages" prov "$R" --history
printf 'fix for %s\n' "$course_like" >"$tmp/msg"
expect fail "provenance: --message (the commit-msg hook)" prov "$R" --message "$tmp/msg"
printf 'Add the loader\n\n# comment lines are dropped by git\n' >"$tmp/msg"
expect pass "provenance: an ordinary commit message" prov "$R" --message "$tmp/msg"
new_repo "$R"
expect fail "provenance: an ID-shaped author email" sh -c 'cd "$1" && GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL="$2@example.edu" GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@example.com tools/check_provenance.sh' _ "$R" "$id_like"
rm -rf "$tmp/shallow"
git clone -q --depth 1 "file://$R" "$tmp/shallow" 2>/dev/null
expect fail "provenance: --history refuses a shallow clone" prov "$tmp/shallow" --history

# ---- run_fuzzers.sh, with stub targets -------------------------------------------------
fz="$tmp/fz"
mkdir -p "$fz/fuzz" "$fz/core"
printf 'int fcp_a(int); int fcp_a(int x) { return x + 1; }\n' >"$fz/a.c"
if "$CC" -O1 -fsanitize=address -fsanitize-coverage=inline-8bit-counters,pc-table -c "$fz/a.c" -o "$fz/a.o" 2>/dev/null; then
    ar rcs "$fz/core/libfcp_core.a" "$fz/a.o" 2>/dev/null
    stub() { # stub <name> <rc> <text>: a fake fuzz target
        printf '#!/bin/sh\necho "%s"\nexit %s\n' "$3" "$2" >"$fz/fuzz/$1"
        chmod +x "$fz/fuzz/$1"
    }
    stub fuzz_smoke 0 "stat::number_of_executed_units: 7"
    expect fail "run_fuzzers: missing canaries fail the run" "$root/tools/run_fuzzers.sh" "$fz" 1
    stub fuzz_canary 1 "ERROR: AddressSanitizer: heap-buffer-overflow"
    stub fuzz_canary_ubsan 1 "a.c:3: runtime error: signed integer overflow"
    expect pass "run_fuzzers: canaries that crash as planted" "$root/tools/run_fuzzers.sh" "$fz" 1
    stub fuzz_canary_ubsan 0 "nothing happened"
    expect fail "run_fuzzers: a canary that runs clean" "$root/tools/run_fuzzers.sh" "$fz" 1
    stub fuzz_canary_ubsan 1 "a.c:3: runtime error: signed integer overflow"
    "$CC" -O1 -c "$fz/a.c" -o "$fz/a.o" && rm -f "$fz/core/libfcp_core.a" && ar rcs "$fz/core/libfcp_core.a" "$fz/a.o" 2>/dev/null
    expect fail "run_fuzzers: an uninstrumented core" "$root/tools/run_fuzzers.sh" "$fz" 1
fi

# ---- pre-commit hook: it checks the index, not the working tree -------------------------
H="$tmp/hook"
rm -rf "$H" && mkdir -p "$H"
(cd "$root" && git ls-files -z | xargs -0 tar cf -) | tar xf - -C "$H"
git -C "$H" init -q && git -C "$H" add -A && gcommit "$H" -m base
cp "$H/core/status.c" "$tmp/status.c.orig"
printf 'void *fcp_bad(void);\nvoid *fcp_bad(void) { return malloc(4); }\n' >>"$H/core/status.c"
git -C "$H" add core/status.c
cp "$tmp/status.c.orig" "$H/core/status.c"
expect fail "pre-commit: a staged violation fails although the working tree is clean" \
    sh -c 'cd "$1" && GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@example.com GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@example.com tools/hooks/pre-commit' _ "$H"
git -C "$H" reset -q --hard
expect pass "pre-commit: a clean index passes" \
    sh -c 'cd "$1" && GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@example.com GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@example.com tools/hooks/pre-commit' _ "$H"

echo "1..$n"
if [ "$failed" -ne 0 ]; then
    echo "$failed of $n self-tests failed"
    exit 1
fi
