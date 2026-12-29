#!/bin/sh
# Self-tests for the scripted checks in tools/: each check must pass a compliant input and fail
# each violation it claims to catch. The checks are the evidence for the core's safety claims, so
# a check that silently stops catching something is a bug. CI's lint job runs this on Linux (GNU
# nm, objdump and readelf; ELF objects); it also runs on macOS (Mach-O objects, otool).
#
# Usage: tools/selftest.sh        (CC selects the C compiler; default cc)
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
CC=${CC:-cc}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/fcp-selftest.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

# The fuzz launchers take the bench lock (tools/bench_lock.py). Here they take a lock of their own,
# never the real ~/.fcp-bench.lock, and no outer hold is inherited.
FCP_BENCH_LOCK="$tmp/bench.lock"
export FCP_BENCH_LOCK
unset FCP_BENCH_LOCK_HELD

# The developer's git configuration (commit.cleanup, hooks, identity) must not change outcomes.
GIT_CONFIG_GLOBAL=/dev/null
GIT_CONFIG_NOSYSTEM=1
GIT_AUTHOR_NAME=t
GIT_AUTHOR_EMAIL=t@example.com
GIT_COMMITTER_NAME=t
GIT_COMMITTER_EMAIL=t@example.com
export GIT_CONFIG_GLOBAL GIT_CONFIG_NOSYSTEM GIT_AUTHOR_NAME GIT_AUTHOR_EMAIL GIT_COMMITTER_NAME \
    GIT_COMMITTER_EMAIL

n=0
failed=0
# The number of cases this script runs. A case that cannot be set up fails rather than being
# skipped, and the total is checked, so a check cannot drop out of the self-tests unnoticed.
expected=364
# setup_failed <description>: a case whose fixture could not be built.
setup_failed() {
    n=$((n + 1))
    echo "not ok $n - $1 (setup failed: the fixture could not be built)"
    failed=$((failed + 1))
}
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
# fs_case pass|fail <description> <name> <source>: one single-member archive through the check.
fs_case() {
    if obj "$3" "$4" 2>"$tmp/obj.err"; then
        expect "$1" "$2" "$FS" "$fs/lib$3.a"
    else
        setup_failed "$2"
    fi
}
FS="$root/tools/check_freestanding.sh"
fs_case pass "freestanding: memcpy/memset (bzero on Darwin) only" copy 'struct big { char b[512]; };
void fcp_copy(struct big *d, const struct big *s);
void fcp_copy(struct big *d, const struct big *s) { *d = *s; }
void fcp_zero(double *p, unsigned long n);
void fcp_zero(double *p, unsigned long n) { __builtin_memset(p, 0, n * sizeof *p); }'
fs_case pass "freestanding: a constant table is not writable state" ro 'int fcp_ro(int i);
static const int fcp_tab[4] = {1, 2, 3, 4};
int fcp_ro(int i) { return fcp_tab[i & 3]; }'
obj a 'int fcp_b(int); int fcp_a(int); int fcp_a(int x) { return fcp_b(x) + 1; }'
obj b 'int fcp_b(int); int fcp_b(int x) { return x * 2; }'
rm -f "$fs/libab.a" && ar rcs "$fs/libab.a" "$fs/a.o" "$fs/b.o" 2>/dev/null
expect pass "freestanding: calls between archive members" "$FS" "$fs/libab.a"
fs_case fail "freestanding: rejects a malloc call" heap 'void *malloc(unsigned long); void *fcp_h(void); void *fcp_h(void) { return malloc(4); }'
fs_case fail "freestanding: rejects a weak reference to a libc object" weakref 'extern char **environ __attribute__((weak));
char **fcp_env(void); char **fcp_env(void) { return environ; }'
fs_case fail "freestanding: rejects .data" data 'int fcp_counter = 3; int fcp_get(void); int fcp_get(void) { return fcp_counter++; }'
fs_case fail "freestanding: rejects .bss" bss 'static int z; int fcp_bump(void); int fcp_bump(void) { return ++z; }'
fs_case fail "freestanding: rejects common symbols" common 'extern int fcp_state; int fcp_state __attribute__((common)); int fcp_s(void); int fcp_s(void) { return fcp_state; }'
fs_case fail "freestanding: rejects thread-local state" tls 'static _Thread_local int fcp_t; int fcp_tl(void); int fcp_tl(void) { return ++fcp_t; }'
fs_case fail "freestanding: rejects a constructor" ctor 'void fcp_init(void) __attribute__((constructor));
void fcp_init(void) { int x = 0; __asm__ volatile("" : : "r"(&x) : "memory"); }'
if [ "$(uname -s)" = Darwin ]; then wsect='__DATA,__fcp'; else wsect='.sdata.fcp'; fi
fs_case fail "freestanding: rejects writable data under any section name" sect "static int fcp_v __attribute__((section(\"$wsect\"), used)) = 1;
int fcp_sv(void); int fcp_sv(void) { return ++fcp_v; }"
printf 'not an archive\n' >"$fs/junk.a"
expect fail "freestanding: refuses a file it cannot read" "$FS" "$fs/junk.a"
printf 'int fcp_g = 1; int fcp_r(void); int fcp_r(void) { return fcp_g; }\n' >"$fs/lto.c"
if "$CC" -flto -O2 -c "$fs/lto.c" -o "$fs/lto.o" 2>/dev/null &&
    rm -f "$fs/liblto.a" "$fs/libmixlto.a" &&
    ar rc "$fs/liblto.a" "$fs/lto.o" 2>/dev/null && ar rc "$fs/libmixlto.a" "$fs/b.o" "$fs/lto.o" 2>/dev/null &&
    [ "$(ar t "$fs/libmixlto.a" | grep -c -E '^(b|lto)\.o$')" -eq 2 ]; then
    expect fail "freestanding: refuses LTO bitcode instead of passing it" "$FS" "$fs/liblto.a"
    # A native member next to a bitcode one holding writable state: objdump reads only the first.
    expect fail "freestanding: refuses an archive mixing native and bitcode members" "$FS" "$fs/libmixlto.a"
else
    setup_failed "freestanding: refuses LTO bitcode instead of passing it"
    setup_failed "freestanding: refuses an archive mixing native and bitcode members"
fi

# ---- check_vectorised.sh, on synthetic objdump output --------------------------------------
CV="$root/tools/check_vectorised.sh"
cv=$tmp/cv
mkdir -p "$cv"
# cv_dis <file> <codelet to leave scalar> <codelet to omit> [<.2d function after it>]
cv_dis() {
    for r in 2 3 4 5 7 8 16; do
        for d in fwd inv; do
            for t in none in out; do
                f=fcp_dft${r}_${d}_${t}
                [ "$f" = "$3" ] && continue
                printf '0000000000001000 <_%s>:\n' "$f"
                if [ "$f" = "$2" ] || { [ "$r" = 16 ] && [ "$t" = out ]; }; then
                    printf '    1000: fmul d0, d1, d2\n'
                    if [ -n "${4:-}" ] && [ "$f" = "$2" ]; then
                        printf '0000000000002000 <_%s>:\n    2000: fmla.2d v0, v1, v2\n' "$4"
                    fi
                else
                    printf '    1000: fmla.2d v0, v1, v2\n'
                fi
            done
        done
    done >"$1"
}
cv_dis "$cv/ok.txt" none none
expect pass "vectorised: every out-of-place codelet but dft16 *_out has .2d" "$CV" --text "$cv/ok.txt"
cv_dis "$cv/scalar.txt" fcp_dft8_fwd_in none
expect fail "vectorised: rejects a scalar codelet" "$CV" --text "$cv/scalar.txt"
cv_dis "$cv/next.txt" fcp_dft8_fwd_in none fcp_helper
expect fail "vectorised: a .2d in the next function does not count" "$CV" --text "$cv/next.txt"
cv_dis "$cv/missing.txt" none fcp_dft5_inv_out
expect fail "vectorised: rejects a missing codelet" "$CV" --text "$cv/missing.txt"
expect fail "vectorised: refuses a file it cannot read" "$CV" --text "$cv/nope.txt"

# ---- check_instrumented.sh -----------------------------------------------------------
CI_SH="$root/tools/check_instrumented.sh"
asan='-fsanitize=address'
cov='-fsanitize-coverage=inline-8bit-counters,pc-table'
printf 'int fcp_load1(const int *p); int fcp_load1(const int *p) { return p[1]; }\n' >"$fs/san.c"
printf 'const int fcp_table[4] = {1, 2, 3, 4};\n' >"$fs/table.c"
printf '__attribute__((weak)) int fcp_weak1(const int *p); __attribute__((weak)) int fcp_weak1(const int *p) { return p[1]; }\n' >"$fs/weak.c"
mkdir -p "$fs/d1" "$fs/d2" "$fs/sp ace"
# shellcheck disable=SC2086 # one word per flag
if "$CC" -O1 $asan -c "$fs/san.c" -o "$fs/san.o" &&
    "$CC" -O1 -c "$fs/san.c" -o "$fs/plain.o" &&
    "$CC" -O1 $asan $cov -c "$fs/table.c" -o "$fs/table.o" &&
    "$CC" -O1 $asan $cov -c "$fs/san.c" -o "$fs/sancov.o" &&
    "$CC" -O1 $cov -c "$fs/san.c" -o "$fs/covonly.o" &&
    "$CC" -O1 $asan -c "$fs/weak.c" -o "$fs/weak.o" &&
    cp "$fs/san.o" "$fs/d1/x.o" && cp "$fs/plain.o" "$fs/d2/x.o"; then
    mk() { # mk <archive> <members...>
        a=$1
        shift
        rm -f "$a" && ar qc "$a" "$@" 2>/dev/null && ranlib "$a" 2>/dev/null
    }
    mk "$fs/libsan.a" "$fs/san.o"
    mk "$fs/libmixed.a" "$fs/san.o" "$fs/plain.o"
    mk "$fs/sp ace/lib san.a" "$fs/san.o"
    mk "$fs/sp ace/lib mixed.a" "$fs/san.o" "$fs/plain.o"
    mk "$fs/libcov.a" "$fs/sancov.o" "$fs/table.o"
    mk "$fs/libcov2.a" "$fs/sancov.o" "$fs/san.o"
    mk "$fs/libcovonly.a" "$fs/covonly.o"
    mk "$fs/libdup.a" "$fs/d1/x.o" "$fs/d2/x.o"
    mk "$fs/libweak.a" "$fs/weak.o"
    expect pass "instrumented: accepts an ASan-built archive" "$CI_SH" "$fs/libsan.a" __asan_init
    expect fail "instrumented: rejects an archive with one uninstrumented member" "$CI_SH" "$fs/libmixed.a" __asan_init
    expect pass "instrumented: an archive path with spaces" "$CI_SH" "$fs/sp ace/lib san.a" __asan_init
    expect fail "instrumented: ... and its uninstrumented member is still found" "$CI_SH" "$fs/sp ace/lib mixed.a" __asan_init
    expect pass "instrumented: code: skips a member with no code" "$CI_SH" "$fs/libcov.a" \
        __asan_init code:__sanitizer_cov_8bit_counters_init
    expect fail "instrumented: code: still requires it of a member with code" "$CI_SH" "$fs/libcov2.a" \
        __asan_init code:__sanitizer_cov_8bit_counters_init
    expect fail "instrumented: coverage without ASan fails the ASan half" "$CI_SH" "$fs/libcovonly.a" \
        __asan_init code:__sanitizer_cov_8bit_counters_init
    expect fail "instrumented: refuses two members with one name" "$CI_SH" "$fs/libdup.a" __asan_init
    expect fail "instrumented: code: counts weak functions as code" "$CI_SH" "$fs/libweak.a" \
        __asan_init code:__sanitizer_cov_8bit_counters_init
else
    for c in "accepts an ASan-built archive" "rejects an archive with one uninstrumented member" \
        "an archive path with spaces" "... and its uninstrumented member is still found" \
        "code: skips a member with no code" "code: still requires it of a member with code" \
        "coverage without ASan fails the ASan half" "refuses two members with one name" \
        "code: counts weak functions as code"; do
        setup_failed "instrumented: $c"
    done
fi

# ---- core_config.h and the core flags (the compiler-side guarantee) ---------------------
# The flags are core/CMakeLists.txt's own list, without the -include, which each case adds itself.
cmake_flags="-std=c17 $(sed -n '/^set(FCP_CORE_FLAGS$/,/)$/p' "$root/core/CMakeLists.txt" |
    tr -s ' ' '\n' | grep '^-' | tr '\n' ' ')"
core_flags=$cmake_flags
case $(uname -m) in x86_64 | amd64) core_flags="$core_flags -mfma" ;; esac
cc_core() { # cc_core <source text> [extra flags]: compile as the build compiles a core file
    printf '%s\n' "$1" >"$tmp/core_probe.c"
    # shellcheck disable=SC2086 # one word per flag
    "$CC" $core_flags ${2:-} -include "$root/core/core_config.h" -I"$root/include" \
        -c "$tmp/core_probe.c" -o "$tmp/core_probe.o"
}
cc_core_no_libm() { # cc_core_no_libm <source text>: compiles, and the object calls nothing
    cc_core "$1" -O2 && [ -z "$(nm -u "$tmp/core_probe.o" | grep -v -E '^[[:space:]]*$' || true)" ]
}
cc_x86() { # cc_x86 <extra flags>: an FMA through the core flags, for an x86-64 target
    printf 'double fcp_f(double a, double b, double c);\ndouble fcp_f(double a, double b, double c) { return __builtin_fma(a, b, c); }\n' >"$tmp/x86.c"
    # shellcheck disable=SC2086 # one word per flag
    "$CC" --target=x86_64-unknown-linux-gnu $cmake_flags $1 -include "$root/core/core_config.h" \
        -I"$root/include" -c "$tmp/x86.c" -o "$tmp/x86.o"
}
refused_for() { # refused_for <start of an #error's text> <extra flag>: it stops the compile
    # No -mfma, which a target that is not x86-64 refuses before it reads a line.
    echo 'int fcp_x(void);' >"$tmp/why.c"
    # shellcheck disable=SC2086 # one word per flag
    if "$CC" $cmake_flags "$2" -include "$root/core/core_config.h" -fsyntax-only "$tmp/why.c" \
        >"$tmp/why" 2>&1; then return 1; fi
    cat "$tmp/why"
    grep -q "error: \"$1" "$tmp/why"
}
core_alone() { # every core .c file, compiled without core_config.h: its own #error stops it
    find "$root/core" -name '*.c' >"$tmp/core.lst"
    [ "$(wc -l <"$tmp/core.lst")" -ge 5 ] || return 1
    while IFS= read -r f; do
        # shellcheck disable=SC2086 # one word per flag
        if "$CC" $core_flags -I"$root/include" -I"$root/core" -fsyntax-only "$f" >"$tmp/why" 2>&1 ||
            ! grep -q 'error: "core_config.h was not force-included' "$tmp/why"; then
            echo "$f compiles without core_config.h, or stops for another reason"
            return 1
        fi
    done <"$tmp/core.lst"
}
expect pass "core flags: a clean core file compiles" cc_core '#include <stdint.h>
#include "fcp/fcp.h"
double fcp_f(double a, double b, double c); double fcp_f(double a, double b, double c) { return __builtin_fma(a, b, c); }'
expect pass "core flags: __builtin_sqrt and __builtin_fma stay instructions (no libm call)" cc_core_no_libm \
    'double fcp_f(double a, double b, double c); double fcp_f(double a, double b, double c) { return __builtin_sqrt(a) + __builtin_fma(a, b, c); }'
expect fail "core flags: an x86-64 core without -mfma is refused" cc_x86 ''
expect pass "core flags: ... and with -mfma it compiles" cc_x86 -mfma
expect fail "core flags: malloc is a compile error" cc_core 'void *fcp_h(void); void *fcp_h(void) { return malloc(4); }'
expect fail "core flags: a macro alias of alloca is a compile error" cc_core '#define STACK __builtin_alloca
void fcp_s(unsigned long n); void fcp_s(unsigned long n) { char *p = STACK(n); p[0] = 0; }'
expect fail "core flags: a quoted system header is unreachable" cc_core '#include "math.h"
int fcp_x(void); int fcp_x(void) { return 0; }'
expect fail "core flags: a section attribute is a compile error" cc_core 'int fcp_v __attribute__((section("__DATA,__fcp"))) = 1;'
expect fail "core flags: file-scope assembly is a compile error" cc_core '__asm__(".data");'
expect fail "core flags: an MSan opt-out attribute is a compile error" cc_core '__attribute__((no_sanitize_memory)) int fcp_m(int x); int fcp_m(int x) { return x; }'
expect fail "core flags: -ffast-math is rejected" cc_core 'int fcp_x(void); int fcp_x(void) { return 0; }' -ffast-math
expect pass "core flags: ... by its own #error" refused_for 'the core must not be built with -ffast-math' -ffast-math
expect pass "core flags: finite math alone is refused" refused_for 'the core must not assume finite math' -ffinite-math-only
expect pass "core flags: a hosted build is refused" refused_for 'the core is freestanding' -fhosted
expect pass "core flags: extended-precision intermediates are refused" \
    refused_for 'the core needs FLT_EVAL_METHOD == 0' -ffp-eval-method=extended
expect pass "core flags: a big-endian target is refused" \
    refused_for 'the core needs a little-endian target' --target=aarch64_be-unknown-linux-gnu
expect pass "core flags: a compiler that is not clang is refused" \
    refused_for 'the core is built with clang only' -U__clang__
expect pass "core flags: no core .c file compiles without core_config.h" core_alone

# ---- check_core_rules.sh -------------------------------------------------------------
guard='#ifndef FCP_CORE_CONFIG_H
#error "force-include core_config.h"
#endif'
rules_tree() { # rules_tree: a fresh copy of the core's rules inputs under $tmp/rules
    rm -rf "$tmp/rules" && mkdir -p "$tmp/rules/tools" "$tmp/rules/core" "$tmp/rules/include"
    cp "$root/tools/check_core_rules.sh" "$tmp/rules/tools/"
    cp "$root/core/core_config.h" "$tmp/rules/core/"
    cp -R "$root/include/fcp" "$tmp/rules/include/"
}
rules_case() { # rules_case <source text>: the rules script on the core plus one guarded file
    rules_tree
    printf '%s\n%s\n' "$guard" "$1" >"$tmp/rules/core/probe.c"
    "$tmp/rules/tools/check_core_rules.sh"
}
rules_file_case() { # rules_file_case <path> <text>: the core plus one file, exactly as given
    rules_tree
    mkdir -p "$(dirname "$tmp/rules/$1")"
    printf '%s\n' "$2" >"$tmp/rules/$1"
    "$tmp/rules/tools/check_core_rules.sh"
}
rules_config_case() { # rules_config_case <source text>: the text placed at the top of core_config.h
    rules_tree
    { printf '%s\n' "$1" && cat "$root/core/core_config.h"; } >"$tmp/rules/core/core_config.h"
    "$tmp/rules/tools/check_core_rules.sh"
}
rules_symlink_case() {
    rules_tree
    printf '%s\n' "$guard" >"$tmp/rules/real.c"
    ln -s ../real.c "$tmp/rules/core/linked.c"
    "$tmp/rules/tools/check_core_rules.sh"
}
rules_dotdot_case() {
    rules_tree
    mkdir -p "$tmp/rules/gen"
    printf '%s\n' '#pragma clang fp contract(fast)' >"$tmp/rules/gen/fp.h"
    printf '%s\n%s\n' "$guard" '#include "../gen/fp.h"' >"$tmp/rules/core/probe.c"
    "$tmp/rules/tools/check_core_rules.sh"
}
expect pass "core rules: comments, strings, char literals and look-alike names are fine" rules_case \
    "/* malloc(4) in a comment */
static const char *s = \"free(p) _Pragma(x) #pragma\"; static const char q = '\"';
static int fcp_e(int exponent, int freedom) { return exponent + freedom + q + (s != 0); }"
expect pass "core rules: a planner C++ header under include/ is not a core file" rules_file_case \
    include/fcp/probe.hpp '#include <vector>'
expect fail "core rules: a core file includes a C++ header" rules_file_case core/probe.c \
    "$guard
#include \"fcp/plan.hpp\""
expect fail "core rules: a forbidden call" rules_case 'void *fcp_h(void) { return malloc(4); }'
expect fail "core rules: a call split across lines" rules_case 'void *fcp_h(void) { return malloc
    (4); }'
expect fail "core rules: an identifier split by a line splice" rules_case 'void *fcp_h(void) { return mal\
loc(4); }'
expect fail "core rules: taking the address" rules_case 'void *(*fp)(unsigned long) = &calloc;'
expect fail "core rules: a float libm variant" rules_case 'float fcp_s(float x) { return sinf(x); }'
expect fail "core rules: a hosted header" rules_case '#include <math.h>'
expect fail "core rules: a quoted system header" rules_case '#include "stdio.h"'
expect fail "core rules: a quoted include that leaves core/ and include/" rules_dotdot_case
expect fail "core rules: #include_next" rules_case '#include_next <stdint.h>'
expect fail "core rules: a computed #include" rules_case '#define H <stdlib.h>
#include H'
expect fail "core rules: a digraph #include" rules_case '%:include <stdatomic.h>'
expect fail "core rules: an FP pragma" rules_case '#pragma STDC FP_CONTRACT ON'
expect fail "core rules: a clang fp pragma" rules_case '#pragma clang fp contract(fast)'
expect fail "core rules: _Pragma" rules_case '_Pragma("float_control(precise, off)")'
expect fail "core rules: _Pragma through a macro" rules_case '#define FCP_P _Pragma
FCP_P("clang fp contract(fast)")'
expect fail "core rules: a digraph pragma" rules_case '%:pragma STDC FP_CONTRACT ON'
expect fail "core rules: a trigraph pragma" rules_case '??=pragma STDC FP_CONTRACT ON'
expect fail "core rules: a comment inside a pragma directive" rules_case '#/**/pragma clang fp contract(fast)'
expect fail "core rules: a multi-line comment inside a pragma directive" rules_case '#/*
*/pragma clang fp contract(fast)'
expect fail "core rules: a line splice inside a pragma directive" rules_case '#pra\
gma clang fp contract(fast)'
expect pass "core rules: #pragma once" rules_case '#pragma once'
expect pass "core rules: the codelets' loop hint in the generated codelets" rules_file_case \
    core/codelets/codelets.c "$guard
#pragma clang loop vectorize(assume_safety) interleave_count(1)"
expect fail "core rules: the codelets' loop hint in any other core file" rules_case \
    '#pragma clang loop vectorize(assume_safety) interleave_count(1)'
expect fail "core rules: another loop pragma in the generated codelets" rules_file_case \
    core/codelets/codelets.c "$guard
#pragma clang loop vectorize(enable)"
expect fail "core rules: a section attribute" rules_case 'static int fcp_v __attribute__((section(".x")));'
expect fail "core rules: a -fbounds-safety escape hatch" rules_case 'static int *__unsafe_indexable fcp_p;'
expect fail "core rules: the escape hatch as an attribute without underscores" rules_case \
    'static int *__attribute__((unsafe_indexable)) fcp_p;'
expect fail "core rules: the builtin behind an escape hatch" rules_case \
    'static int *fcp_f(int *p) { return __builtin_unsafe_forge_single(p); }'
paste='#define GLUE(a, b) a##b'
expect fail "core rules: a forbidden name that ## pastes together" rules_case "$paste
void *fcp_h(void) { return GLUE(mal, loc)(4); }"
expect fail "core rules: an escape hatch that ## pastes together" rules_case "$paste
static int *GLUE(__unsa, fe_indexable) fcp_p;"
expect fail "core rules: ... in a header that no core file includes" rules_file_case include/fcp_p.h "$paste
static int *GLUE(__unsa, fe_indexable) fcp_p;"
expect fail "core rules: a _Pragma that ## pastes together" rules_case "$paste
GLUE(_Pra, gma)(\"clang fp contract(fast)\")"
expect pass "core rules: an ordinary name that ## pastes together" rules_case "$paste
static int GLUE(fcp_, x);"
rm -rf "$tmp/rules2" && cp -R "$tmp/rules" "$tmp/rules2"
printf '%s\n%s\n%s\n' "$guard" "$paste" 'static int *GLUE(__unsa, fe_indexable) fcp_p;' >"$tmp/rules2/core/probe two.c"
expect pass "core rules: a pasted hatch is reported with its file and line" sh -c '
    CC=${CC:-clang} "$1/tools/check_core_rules.sh" >"$1/out" 2>&1 && exit 1
    cat "$1/out"
    grep -q "^core/probe two.c:5: uses a -fbounds-safety escape hatch" "$1/out"' _ "$tmp/rules2"
expect fail "core rules: no compiler to preprocess with" env CC="$tmp/none" "$tmp/rules/tools/check_core_rules.sh"
expect fail "core rules: a pragma in a non-C file under core/" rules_file_case core/tables.inc '#pragma clang fp contract(fast)'
expect fail "core rules: a pragma in a header under include/ outside include/fcp" rules_file_case include/fcp_fp.h '#pragma clang fp contract(fast)'
expect fail "core rules: a file name with a space is still read" rules_file_case 'core/probe two.c' "$guard
void *fcp_h(void) { return malloc(4); }"
expect fail "core rules: a core .c file without the force-include guard" rules_file_case core/noguard.c 'int fcp_x(void);'
expect fail "core rules: a symlink under core/" rules_symlink_case
expect fail "core rules: code in core_config.h before the poison list" rules_config_case \
    'static inline void *fcp_early(void) { return malloc(1); }'
expect pass "core rules: core_config.h's own poison lines are not hits" rules_config_case '/* top */'

# ---- check_provenance.sh -------------------------------------------------------------
new_repo() { # new_repo <dir>: a git repo holding only the provenance script
    rm -rf "$1" && mkdir -p "$1/tools"
    cp "$root/tools/check_provenance.sh" "$1/tools/"
    git -C "$1" init -q
    git -C "$1" add tools
    gcommit "$1" -m base
}
gcommit() { # gcommit <dir> <git commit args...>
    d=$1
    shift
    git -C "$d" commit -q --no-verify "$@"
}
prov() { # prov <dir> [args]: run the script inside the repo
    d=$1
    shift
    (cd "$d" && tools/check_provenance.sh "$@")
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
expect fail "provenance: a renamed binary outside the allowed directories" prov "$R"
new_repo "$R"
stage "$R" docs/blob.bin '\377\376\000\001'
expect fail "provenance: a binary is found in a UTF-8 locale too" \
    sh -c 'cd "$1" && LC_ALL=en_US.UTF-8 LANG=en_US.UTF-8 tools/check_provenance.sh' _ "$R"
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
stage "$R" core_tests/golden/fft8.bin '\001\000\002\003'
expect pass "provenance: a binary golden file under core_tests/golden/" prov "$R"
new_repo "$R"
stage "$R" docs/report.txt '%%PDF-1.4\n%% no NUL byte here, so git calls it text\n'
expect fail "provenance: a PDF with no NUL byte, under a text name" prov "$R"
new_repo "$R"
stage "$R" docs/notes.txt '\037\213\010\000'
expect fail "provenance: a gzip stream" prov "$R"
new_repo "$R"
stage "$R" notes.md 'id %s\n' "$id_like"
expect fail "provenance: a student-ID-shaped string" prov "$R"
new_repo "$R"
stage "$R" .gitattributes '*.md -diff\n'
stage "$R" notes.md 'id %s\n' "$id_like"
expect fail "provenance: a -diff attribute does not hide a file from the scan" prov "$R"
new_repo "$R"
stage "$R" notes.md 'see %s-ish\n' "$(printf '%sP-%s' COM 9999)"
expect fail "provenance: a course code with a hyphen" prov "$R"
new_repo "$R"
stage "$R" notes.md 'see %s\n' "$(printf '%sP %s' COM 9999)"
expect fail "provenance: a course code with a space" prov "$R"
new_repo "$R"
stage "$R" notes.md 'see %sT3\n' "$course_like"
expect fail "provenance: a course code followed by a term suffix" prov "$R"
new_repo "$R"
stage "$R" "docs/$course_like-notes.md" 'x\n'
expect fail "provenance: a course code in a file name" prov "$R"
expect pass "provenance: ... and the report withholds that name" \
    sh -c 'cd "$1" && tools/check_provenance.sh >"$2" 2>&1; ! grep -q -i -F "$3" "$2"' _ "$R" "$tmp/prov.out" "$course_like"
new_repo "$R"
for i in 1 2 3 4 5 6 7 8 9; do
    stage "$R" "many/$i.txt" 'see %s, file %s\n' "$course_like" "$i"
done
each_named() { # each_named [--history]: the check fails and names all nine files, each once
    prov "$R" "$@" >"$tmp/many.out" 2>&1 && return 1
    [ "$(grep -c 'many/[1-9]\.txt (a student-ID' "$tmp/many.out")" -eq 9 ]
}
expect pass "provenance: every bad file is named, whichever part of the scan it falls in" each_named
gcommit "$R" -m many
git -C "$R" rm -q -r many
gcommit "$R" -m 'none of them'
expect pass "provenance: ... and every bad file that only the history has" each_named --history
new_repo "$R"
ln -s "../$course_like-report.pdf" "$R/report-link"
git -C "$R" add report-link
expect fail "provenance: a symlink whose target holds a course code" prov "$R"
new_repo "$R"
stage "$R" "$(printf 'docs/two\nlines.txt')" 'x\n'
expect fail "provenance: a file name with a newline" prov "$R"
new_repo "$R"
stage "$R" '1:docs.bin' '\000\001\002'
expect fail "provenance: a file name that looks like an index stage" prov "$R"
new_repo "$R"
stage "$R" "$(printf '\tfuzz/corpus/seed')" '\000\001\002'
expect fail "provenance: a binary in a directory that is an allowed one but for a leading tab" prov "$R"
new_repo "$R"
mkdir -p "$R/fuzz/corpus"
printf 'notes %s\n' "$course_like" | iconv -f UTF-8 -t UTF-32LE >"$R/fuzz/corpus/seed"
git -C "$R" add -f fuzz
expect fail "provenance: UTF-32 text" prov "$R"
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
stage "$R" notes.md 'see %s\n' "$course_like"
gcommit "$R" -m add
git -C "$R" rm -q notes.md
gcommit "$R" -m remove
expect fail "provenance: --history finds text that was committed and removed" prov "$R" --history
new_repo "$R"
stage "$R" "docs/$course_like.md" 'x\n'
gcommit "$R" -m add
git -C "$R" rm -q "docs/$course_like.md"
gcommit "$R" -m remove
expect fail "provenance: --history finds a file name that was committed and removed" prov "$R" --history
new_repo "$R"
stage "$R" fuzz/corpus/plan/seed '%%PDF-1.7\000'
gcommit "$R" -m add
git -C "$R" rm -q fuzz/corpus/plan/seed
gcommit "$R" -m remove
expect fail "provenance: --history finds a PDF once kept in fuzz/corpus/" prov "$R" --history
new_repo "$R"
# env, not a prefix assignment: before a shell function, POSIX sh may keep the assignment.
env GIT_AUTHOR_EMAIL="$id_like@example.edu" git -C "$R" commit -q --no-verify --allow-empty -m old
expect fail "provenance: --history checks the identities of earlier commits" prov "$R" --history
new_repo "$R"
gcommit "$R" --allow-empty -m "notes for $course_like"
expect fail "provenance: --history checks commit messages" prov "$R" --history
new_repo "$R"
gcommit "$R" --allow-empty -m "notes for $course_like"
git -C "$R" checkout -q --orphan fresh
expect fail "provenance: --history checks other refs when HEAD is unborn" prov "$R" --history
new_repo "$R"
gcommit "$R" --allow-empty -m "notes for $course_like"
bad=$(git -C "$R" rev-parse HEAD)
git -C "$R" reset -q --hard HEAD~1
gcommit "$R" --allow-empty -m clean
git -C "$R" replace "$bad" HEAD
git -C "$R" branch -q kept "$bad"
expect fail "provenance: --history ignores refs/replace" prov "$R" --history
new_repo "$R"
git -C "$R" tag -a v0 -m "for $course_like"
expect fail "provenance: --history checks annotated tag messages" prov "$R" --history
new_repo "$R"
git -C "$R" branch -q v0
git -C "$R" tag -a v0 -m "for $course_like"
expect fail "provenance: --history checks a tag that shares a branch's name" prov "$R" --history
# A tag of a tag, whose inner one has no ref of its own any more.
new_repo "$R"
git -C "$R" tag -a inner -m "for $course_like"
git -C "$R" -c advice.nestedTag=false tag -a outer -m fine inner
git -C "$R" tag -d inner >/dev/null
expect fail "provenance: --history checks a tag that only another tag points at" prov "$R" --history
# tree_tag <tag options...>: the index as a tree, which a tag names and no commit holds.
tree_tag() {
    git -C "$R" tag "$@" "$(git -C "$R" write-tree)" && git -C "$R" reset -q --hard
}
new_repo "$R"
stage "$R" docs/notes.md 'x\n'
stage "$R" fuzz/corpus/seed '\000\001\002'
tree_tag -a t -m tree
expect pass "provenance: --history, a clean tag of a tree" prov "$R" --history
new_repo "$R"
stage "$R" docs/report.pdf 'x\n'
tree_tag -a t -m tree
expect fail "provenance: --history finds a document in the tree that a tag names" prov "$R" --history
new_repo "$R"
stage "$R" "docs/$course_like.md" 'x\n'
tree_tag t
expect fail "provenance: --history finds a file name in the tree that a light tag names" prov "$R" --history
new_repo "$R"
stage "$R" fuzz/corpus/seed '\000\001\002'
stage "$R" zoo/seed '\000\001\002'
tree_tag -a t -m tree
expect fail "provenance: --history judges a binary by every path it has in such a tree" prov "$R" --history
# One blob, first at a path where a binary is allowed: git rev-list names that path only.
new_repo "$R"
stage "$R" fuzz/corpus/seed '\000\001\002'
gcommit "$R" -m add
expect pass "provenance: --history, a binary seed that stayed in fuzz/corpus/" prov "$R" --history
stage "$R" docs/seed '\000\001\002'
gcommit "$R" -m copy
git -C "$R" rm -q docs/seed
gcommit "$R" -m remove
expect fail "provenance: --history finds that seed at a second path" prov "$R" --history
new_repo "$R"
stage "$R" ' fuzz/corpus/seed' '\000\001\002'
gcommit "$R" -m add
git -C "$R" rm -q ' fuzz/corpus/seed'
gcommit "$R" -m remove
expect fail "provenance: --history finds a binary in an allowed directory but for a leading space" prov "$R" --history
# A merge whose own tree holds a file that neither parent has.
new_repo "$R"
git -C "$R" checkout -q -b side
stage "$R" a.md 'a\n'
gcommit "$R" -m side
git -C "$R" checkout -q -
stage "$R" b.md 'b\n'
gcommit "$R" -m main
git -C "$R" merge -q --no-commit side >/dev/null 2>&1
gcommit "$R" -m merge
expect pass "provenance: --history, a clean merge" prov "$R" --history
stage "$R" docs/old.pdf 'x\n'
gcommit "$R" --amend -m merge
git -C "$R" rm -q docs/old.pdf
gcommit "$R" -m remove
expect fail "provenance: --history finds a document that only a merge added" prov "$R" --history
new_repo "$R"
stage "$R" "$(printf 'docs/two\nlines.txt')" 'x\n'
gcommit "$R" -m add
git -C "$R" rm -q -r docs
gcommit "$R" -m remove
expect fail "provenance: --history finds a file name with a newline" prov "$R" --history
new_repo "$R"
git -C "$R" branch "notes-$course_like"
expect fail "provenance: --history checks the names of branches" prov "$R" --history
# git merge keeps the text of a signed tag in the commit; here such a commit is made by hand.
new_repo "$R"
git -C "$R" cat-file commit HEAD | awk -v code="$course_like" '
    /^$/ && !done { print "mergetag object 0"; print " tag for " code; done = 1 } { print }' >"$tmp/commit"
git -C "$R" update-ref refs/heads/merged "$(git -C "$R" hash-object -t commit -w --stdin --literally <"$tmp/commit")"
expect fail "provenance: --history checks the other headers of a commit" prov "$R" --history

new_repo "$R"
stage "$R" notes.md 'x\n'
gcommit "$R" -m add
obj_id=$(git -C "$R" rev-parse HEAD:notes.md)
git -C "$R" rm -q notes.md
gcommit "$R" -m remove
rm -f "$R/.git/objects/$(printf '%s' "$obj_id" | cut -c1-2)/$(printf '%s' "$obj_id" | cut -c3-)"
expect fail "provenance: --history fails when an object is missing" prov "$R" --history
printf 'fix for %s\n' "$course_like" >"$tmp/msg"
expect fail "provenance: --message (the commit-msg hook)" prov "$R" --message "$tmp/msg"
printf 'Add the loader\n\n# comment lines are dropped by git\n' >"$tmp/msg"
expect pass "provenance: an ordinary commit message" prov "$R" --message "$tmp/msg"
printf 'Add the loader\n# %s\n' "$course_like" >"$tmp/msg"
expect fail "provenance: --message checks comment lines too (fail closed)" prov "$R" --message "$tmp/msg"
printf 'Add the loader\n# ------------------------ >8 ------------------------\n-%s\n' "$course_like" >"$tmp/msg"
expect fail "provenance: --message checks below a scissors line (git commit -m keeps it)" prov "$R" --message "$tmp/msg"
new_repo "$R"
expect fail "provenance: an ID-shaped author email" sh -c 'cd "$1" && GIT_AUTHOR_EMAIL="$2@example.edu" tools/check_provenance.sh' _ "$R" "$id_like"
expect fail "provenance: a course code in the author name" sh -c 'cd "$1" && GIT_AUTHOR_NAME="$2 group" tools/check_provenance.sh' _ "$R" "$course_like"
rm -rf "$tmp/shallow"
git clone -q --depth 1 "file://$R" "$tmp/shallow" 2>/dev/null
expect fail "provenance: --history refuses a shallow clone" prov "$tmp/shallow" --history

# ---- bench_lock.py: the lock the fuzz launchers share with the harness ------------------
BL="$root/tools/bench_lock.py"
holder=
# hold_lock: another process takes the lock and keeps it until release_lock. It is sleep itself, so
# killing it closes the last descriptor and frees the lock.
hold_lock() {
    rm -f "$tmp/lock-ready"
    python3 -I "$BL" -- sh -c 'touch "$1"; exec sleep 60' _ "$tmp/lock-ready" &
    holder=$!
    i=0
    while [ ! -f "$tmp/lock-ready" ] && [ "$i" -lt 200 ]; do
        sleep 0.1
        i=$((i + 1))
    done
}
release_lock() {
    kill "$holder" 2>/dev/null || true
    wait "$holder" 2>/dev/null || true
    holder=
}
expect pass "bench_lock: a free lock runs the command" python3 -I "$BL" -- true
expect fail "bench_lock: the command's own failure is its exit" python3 -I "$BL" -- false
expect fail "bench_lock: usage without --" python3 -I "$BL" true
hold_lock
expect fail "bench_lock: refuses while another process holds the lock" python3 -I "$BL" -- true
expect pass "bench_lock: that refusal is exit 75 and names the lock" sh -c \
    'python3 -I "$1" -- true 2>"$2/lock-err"; [ $? -eq 75 ] && grep -q "holds the bench lock" "$2/lock-err"' _ "$BL" "$tmp"
expect pass "bench_lock: an outer launcher's hold is honoured" env FCP_BENCH_LOCK_HELD=1 python3 -I "$BL" -- true
release_lock
expect pass "bench_lock: free again once the holder ends" python3 -I "$BL" -- true

# ---- run_fuzzers.sh, with stub targets -------------------------------------------------
fz="$tmp/fz"
mkdir -p "$fz/fuzz" "$fz/core"
printf 'int fcp_a(int, int); int fcp_a(int x, int y) { return x > y ? x + 1 : y; }\n' >"$fz/a.c"
fzcov="$cov,trace-cmp"
stub() { # stub <name> <rc> <text>: a fake fuzz target
    printf '#!/bin/sh\necho "%s"\nexit %s\n' "$3" "$2" >"$fz/fuzz/$1"
    chmod +x "$fz/fuzz/$1"
}
core_from() { # core_from <flags>: rebuild the stub core archive
    # shellcheck disable=SC2086 # one word per flag
    "$CC" -O1 $1 -c "$fz/a.c" -o "$fz/a.o" && rm -f "$fz/core/libfcp_core.a" &&
        ar rcs "$fz/core/libfcp_core.a" "$fz/a.o" 2>/dev/null
}
RF="$root/tools/run_fuzzers.sh"
if core_from "$asan $fzcov" 2>/dev/null; then
    stub fuzz_smoke 0 "stat::number_of_executed_units: 7"
    expect fail "run_fuzzers: missing canaries fail the run" "$RF" "$fz" 1
    stub fuzz_canary 1 "ERROR: AddressSanitizer: heap-buffer-overflow"
    stub fuzz_canary_ubsan 1 "a.c:3: runtime error: signed integer overflow"
    expect fail "run_fuzzers: the core UBSan canaries are required" "$RF" "$fz" 1
    stub fuzz_canary_core_add 1 "san_probe.c:9: runtime error: signed integer overflow: 2147483647 + 1"
    stub fuzz_canary_core_inc 1 "san_probe.c:14: runtime error: unsigned integer overflow: 4294967295 + 1"
    stub fuzz_canary_core_narrow 1 "san_probe.c:20: runtime error: implicit conversion from type 'int' of value 256"
    stub fuzz_canary_core_shl1 1 "san_probe.c:26: runtime error: left shift of 2147483648 by 1 places"
    expect pass "run_fuzzers: canaries that crash as planted" "$RF" "$fz" 1
    hold_lock
    expect pass "run_fuzzers: refuses while the bench lock is held, before any target" sh -c \
        '"$1" "$2" 1 >"$3/rf-out" 2>&1; rc=$?; [ "$rc" -eq 75 ] && ! grep -q canary "$3/rf-out"' _ "$RF" "$fz" "$tmp"
    release_lock
    expect fail "run_fuzzers: a zero-padded duration is rejected" "$RF" "$fz" 00
    stub fuzz_canary_core_add 1 "san_probe.c:26: runtime error: left shift of 2147483648 by 1 places"
    expect fail "run_fuzzers: a core canary with another canary's report" "$RF" "$fz" 1
    stub fuzz_canary_core_add 1 "san_probe.c:9: runtime error: signed integer overflow: 2147483647 + 1"
    stub fuzz_canary_new 1 "runtime error: anything"
    expect fail "run_fuzzers: a canary without a registered pattern" "$RF" "$fz" 1
    rm -f "$fz/fuzz/fuzz_canary_new"
    stub fuzz_plan 1 "==1==ERROR: AddressSanitizer: SEGV"
    expect fail "run_fuzzers: a real target that crashes" "$RF" "$fz" 1
    rm -f "$fz/fuzz/fuzz_plan"
    nl='
'
    stub fuzz_load 0 "status::FCP_E_W1_WORK: 0${nl}status::inputs: 900${nl}status::plans_run: 9"
    expect pass "run_fuzzers: every rule but W1 was broken, and enough plans ran" "$RF" "$fz" 1
    stub fuzz_load 0 "status::FCP_E_D1_DENSE: 0${nl}status::inputs: 900${nl}status::plans_run: 9"
    expect fail "run_fuzzers: a rule that no input broke" "$RF" "$fz" 1
    stub fuzz_load 0 "status::FCP_E_W1_WORK: 0${nl}status::inputs: 901${nl}status::plans_run: 9"
    expect fail "run_fuzzers: fewer than one input in a hundred is a plan that runs" "$RF" "$fz" 1
    stub fuzz_load 0 "stat::number_of_executed_units: 7"
    expect fail "run_fuzzers: a load target that counts nothing" "$RF" "$fz" 1
    rm -f "$fz/fuzz/fuzz_load"
    stub fuzz_canary_ubsan 0 "nothing happened"
    expect fail "run_fuzzers: a canary that runs clean" "$RF" "$fz" 1
    stub fuzz_canary_ubsan 1 "a.c:3: runtime error: signed integer overflow"
    if core_from "" 2>/dev/null; then
        expect fail "run_fuzzers: an uninstrumented core" "$RF" "$fz" 1
    else setup_failed "run_fuzzers: an uninstrumented core"; fi
    if core_from "$asan" 2>/dev/null; then
        expect fail "run_fuzzers: a core with ASan but no coverage" "$RF" "$fz" 1
    else setup_failed "run_fuzzers: a core with ASan but no coverage"; fi
    if core_from "$fzcov" 2>/dev/null; then
        expect fail "run_fuzzers: a core with coverage but no ASan" "$RF" "$fz" 1
    else setup_failed "run_fuzzers: a core with coverage but no ASan"; fi
    if core_from "$asan $cov" 2>/dev/null; then
        expect fail "run_fuzzers: a core without a hook on its comparisons" "$RF" "$fz" 1
    else setup_failed "run_fuzzers: a core without a hook on its comparisons"; fi
else
    for c in "missing canaries fail the run" "the core UBSan canaries are required" \
        "canaries that crash as planted" "refuses while the bench lock is held, before any target" \
        "a zero-padded duration is rejected" \
        "a core canary with another canary's report" "a canary without a registered pattern" \
        "a real target that crashes" "every rule but W1 was broken, and enough plans ran" \
        "a rule that no input broke" "fewer than one input in a hundred is a plan that runs" \
        "a load target that counts nothing" "a canary that runs clean" "an uninstrumented core" \
        "a core with ASan but no coverage" "a core with coverage but no ASan" \
        "a core without a hook on its comparisons"; do
        setup_failed "run_fuzzers: $c"
    done
fi

# ---- fuzz_campaign.py, with a stub target and a stub monitor ---------------------------
fc="$tmp/fc"
mkdir -p "$fc/fuzz"
# campaign <worker's exit code> <monitor> <the target's output>: two workers, in a new directory
campaign() {
    printf '#!/bin/sh\necho "%s"\nexit %s\n' "$3" "$1" >"$fc/fuzz/fuzz_load"
    chmod +x "$fc/fuzz/fuzz_load"
    rm -rf "$fc/out"
    python3 -I "$root/tools/fuzz_campaign.py" "$fc" "$2" "$fc/out" --seconds 1
}
fc_counts="stat::number_of_executed_units: 5
status::FCP_OK: 4
status::inputs: 5
status::plans_run: 4
status::cpu_seconds: 1"
expect pass "fuzz_campaign: two workers and the monitor are clean" campaign 0 true "$fc_counts"
expect pass "fuzz_campaign: the summary has the counts" grep -q '^2	0	1	5	4	.*	4$' "$fc/out/summary.tsv"
expect fail "fuzz_campaign: a worker that crashes" campaign 1 true "$fc_counts"
expect fail "fuzz_campaign: a worker that reports no counts" campaign 0 true "done"
expect fail "fuzz_campaign: the monitor reports something" campaign 0 false "$fc_counts"
expect fail "fuzz_campaign: the output directory exists" python3 -I "$root/tools/fuzz_campaign.py" "$fc" true "$fc/out" --seconds 1
hold_lock
expect pass "fuzz_campaign: refuses while the bench lock is held, and makes nothing" sh -c \
    'rm -rf "$2/out2"; python3 -I "$1/tools/fuzz_campaign.py" "$2" true "$2/out2" --seconds 1; [ $? -eq 75 ] && [ ! -e "$2/out2" ]' _ "$root" "$fc"
release_lock

# ---- fuzz_control.py: the link line it takes from ninja ---------------------------------
# link_flags <link line> <expected words, joined by spaces>
link_flags() {
    python3 -I -c 'import sys; sys.path.insert(0, sys.argv[1]); import fuzz_control as f
got = " ".join(f.link_flags(sys.argv[2])); print(got); sys.exit(got != sys.argv[3])' "$root/tools" "$1" "$2"
}
lf_objs="fuzz/CMakeFiles/fuzz_load.dir/load.c.o fuzz/CMakeFiles/fuzz_load.dir/mutate.c.o"
expect pass "fuzz_control: the link line keeps the flags and drops the objects, the core and -o" \
    link_flags ": && /usr/bin/cc -O2 -arch arm64 $lf_objs -o fuzz/fuzz_load core/libfcp_core.a /abs/rt.a -lc++ && :" \
    "/usr/bin/cc -O2 -arch arm64 /abs/rt.a -lc++"
expect pass "fuzz_control: the link line drops the linker's dependency file (CMake on Linux)" \
    link_flags "/usr/bin/cc -g -Xlinker --dependency-file=fuzz/x/link.d -Wl,--dependency-file=y.d -Xlinker -z \
-Xlinker now $lf_objs -o fuzz/fuzz_load core/libfcp_core.a" "/usr/bin/cc -g -Xlinker -z -Xlinker now"
expect pass "fuzz_control: a library of the link line stays, relative to the build directory" \
    link_flags "/usr/bin/cc $lf_objs lib/libother.a -o fuzz/fuzz_load core/libfcp_core.a" "/usr/bin/cc lib/libother.a"

# first_crash <seeds> <expected (seed, inputs)>: with a stub target that crashes only with seed 3
fcs="$tmp/fcs"
mkdir -p "$fcs"
printf '#!/bin/sh\ncase " $* " in *" -seed=3 "*) echo "stat::number_of_executed_units: 7" >&2; exit 1;; esac\nexit 0\n' \
    >"$fcs/fuzz_load"
chmod +x "$fcs/fuzz_load"
first_crash() {
    python3 -I -c 'import sys; sys.path.insert(0, sys.argv[1]); import fuzz_control as f
got = str(f.first_crash(sys.argv[2], 1, 10, int(sys.argv[3]), sys.argv[4])[:2]); print(got); sys.exit(got != sys.argv[5])' \
        "$root/tools" "$fcs/fuzz_load" "$1" "$fcs" "$2"
}
expect pass "fuzz_control: a rule tries the next seed until a run crashes" first_crash 5 "(3, 7)"
expect pass "fuzz_control: a rule that no seed finds" first_crash 2 "(None, None)"

# ---- rule_witness.py: the tests it switches off, and what it makes of the monitor's output ----
# rule_tests <C source> <expected [(rule, code, mutation), ...]>
rule_tests() {
    python3 -I -c 'import sys; sys.path.insert(0, sys.argv[1]); import rule_witness as w
t = sys.argv[2].encode()
got = str([(r, t[b:e].decode(), m) for b, e, r, m in w.rule_tests(t)]); print(got); sys.exit(got != sys.argv[3])' \
        "$root/tools" "$1" "$2"
}
rw_src='static fcp_status f(uint32_t a, uint32_t b, uint32_t c)
{
    if (a < 1u ||
        (b > 2u && c != 0u) || (a == 3u)) {
        return FCP_E_H3_LIMITS;
    }
    if (c == 5u) {
        return FCP_E_INTERNAL;
    }
    for (uint32_t k = 0; k < c; ++k) {
        if (!load_zero(k)) {
            return FCP_E_T2_TABLE_DATA;
        }
    }
    if (c == 9u) {
        return c > 1u ? FCP_E_D1_DENSE : FCP_OK;
    }
    return (b != 0u) ? FCP_OK : FCP_E_O2_SLOT;
}'
expect pass "rule_witness: each test of a rule, and the mutant that switches it off" rule_tests "$rw_src" \
    "[('H3', 'a < 1u', 'never true'), ('H3', 'b > 2u', 'never true'), ('H3', 'a == 3u', 'never true'), \
('T2', '!load_zero(k)', 'never true'), ('D1', 'c > 1u', 'never true'), ('O2', 'b != 0u', 'always true')]"
expect fail "rule_witness: a rule's status returned in a shape it does not know" rule_tests \
    'if (b == 7u) { a = 0; return FCP_E_O1_OP; }' "[]"
expect fail "rule_witness: a test that no one mutant switches off" rule_tests \
    'if (!(a || b)) { return FCP_E_H1_HEADER; }' "[('H1', '!(a || b)', 'never true')]"

# outcome <exit code|timeout> <the monitor's output, | for a new line> <expected>
outcome() {
    python3 -I -c 'import sys; sys.path.insert(0, sys.argv[1]); import rule_witness as w
code = None if sys.argv[2] == "timeout" else int(sys.argv[2])
got = w.outcome(code, sys.argv[3].replace("|", "\n"), code is None); print(got); sys.exit(got != sys.argv[4])' \
        "$root/tools" "$1" "$2" "$3"
}
rw_said="violation: a load of 8 bytes outside the blob, the arena and the stack"
expect pass "rule_witness: a violation, though the monitor crashed after it" outcome -11 "$rw_said" "$rw_said"
expect pass "rule_witness: a violation, and the status after it" outcome 1 "$rw_said|FCP_OK, run" "$rw_said"
rw_twice="violation: op 3: the store of element 1 of OUT re writes the element a second time in one op"
rw_out="violation: no op has written element 0 of OUT"
expect pass "rule_witness: the worst violation, not the first" outcome 1 "$rw_twice|$rw_out|FCP_OK, run" "$rw_out"
expect pass "rule_witness: the first of two that break the same part" outcome 1 \
    "$rw_twice|violation: op 4: the store of element 1 of OUT re writes the element a second time in one op" \
    "$rw_twice"
expect pass "rule_witness: a crash before any violation" outcome -11 "" "crash"
expect pass "rule_witness: another rule rejects the blob" outcome 0 "FCP_E_H2_SIZE_FLAGS, not run" \
    "rejected: FCP_E_H2_SIZE_FLAGS"
expect pass "rule_witness: the blob loads and runs clean" outcome 0 "FCP_OK, run" "ran clean"
expect pass "rule_witness: the blob loads and is too big to run" outcome 0 "FCP_OK, above the limits" \
    "loaded, too big for the monitor to run"
expect pass "rule_witness: no end within the time limit" outcome timeout "" "no end in 60 s"
expect fail "rule_witness: the monitor did not start" outcome 2 "" "crash"

# breaks <outcome> <expected>: the part of the guarantee that an outcome breaks
breaks() {
    python3 -I -c 'import sys; sys.path.insert(0, sys.argv[1]); import rule_witness as w
got = w.breaks(sys.argv[2]); print(got); sys.exit(got != sys.argv[3])' "$root/tools" "$1" "$2"
}
expect pass "rule_witness: a store outside every array breaks the writes" breaks \
    "violation: op 1: a store of 8 bytes outside the arrays, the arena and the stack" "writes"
expect pass "rule_witness: a read of IN outside the op's buffers breaks only the format" breaks \
    "violation: op 0: the load of element 0 of IN re is outside the buffers of SRC and AUX" "format"
expect pass "rule_witness: a read of an element that nothing wrote breaks the reads" breaks \
    "violation: op 2: the load of element 5 of work re reads an element that nothing has written" "reads"
expect pass "rule_witness: a read of what another buffer wrote breaks only the format" breaks \
    "violation: op 2: the load of element 5 of work re reads an element that another buffer wrote last" "format"
expect pass "rule_witness: a read of the arena outside every table breaks the reads" breaks \
    "violation: op 1: a load from byte 2376 of the arena, which is in no table that it names, and in no other table" \
    "reads"
expect pass "rule_witness: a read of a table the op does not name breaks only the format" breaks \
    "violation: op 1: a load from byte 2376 of the arena, which is in no table that it names, but in table 2" "format"
expect pass "rule_witness: fcp_load reading outside what it was given" breaks \
    "violation: a load of 4 bytes outside the blob, the arena and the stack" "load"
expect pass "rule_witness: an element of OUT that no op wrote" breaks "violation: no op has written element 2 of OUT" "OUT"
expect pass "rule_witness: more element-steps than W(P)" breaks "violation: 2 element-steps, and W(P) is 1" "W(P)"
expect pass "rule_witness: a blob that runs clean breaks nothing" breaks "ran clean" "-"

# ---- planner_bugs.py: the edits behind their switches, and what it makes of an outcome ----
# pb_patch <source text> <edits: a Python list of (number, target, wrong, before, after)> <expected text>
pb_patch() {
    python3 -I -c 'import sys, ast; sys.path.insert(0, sys.argv[1]); import planner_bugs as p
edits = [p.edit(n, "f.cpp", t, w, "", b, a) for n, t, w, b, a in ast.literal_eval(sys.argv[3])]
try:
    got = p.patch(sys.argv[2], edits)[0]
except ValueError as e:
    got = "error: %s" % e
print(got); sys.exit(got != sys.argv[4])' "$root/tools" "$1" "$2" "$3"
}
expect pass "planner_bugs: an expression behind its switch" pb_patch 'int f(int a) { return a + 1; }' \
    '[(3, "a + 1", "a - 1", "", "")]' 'int f(int a) { return (FCP_PLANNER_BUG(3) ? (a - 1) : (a + 1)); }'
expect pass "planner_bugs: a statement left out behind its switch" pb_patch 'g(); h();' \
    '[(4, "h();", None, "", "")]' 'g(); if (!FCP_PLANNER_BUG(4)) { h(); }'
expect pass "planner_bugs: a check behind the checks' switch" pb_patch 'if (x != y) { throw e; }' \
    '[("checks", "x != y", "false", "", "")]' 'if ((FCP_PLANNER_CHECKS_OFF ? (false) : (x != y))) { throw e; }'
expect pass "planner_bugs: context picks one of two places" pb_patch 'a = t(1); b = t(1);' \
    '[(5, "t(1)", "t(2)", "b = ", "")]' 'a = t(1); b = (FCP_PLANNER_BUG(5) ? (t(2)) : (t(1)));'
expect pass "planner_bugs: two edits of one file, in any order" pb_patch 'x = 1; y = 2;' \
    '[(2, "2", "0", "y = ", ""), (1, "1", "0", "x = ", "")]' \
    'x = (FCP_PLANNER_BUG(1) ? (0) : (1)); y = (FCP_PLANNER_BUG(2) ? (0) : (2));'
expect pass "planner_bugs: a target that is not there" pb_patch 'int a;' '[(1, "b", "c", "", "")]' \
    "error: f.cpp: 'b' occurs 0 times, not once"
expect pass "planner_bugs: a target that occurs twice" pb_patch 'a = t(1); b = t(1);' \
    '[(5, "t(1)", "t(2)", "", "")]' "error: f.cpp: 't(1)' occurs 2 times, not once"
expect pass "planner_bugs: occurrences that overlap count twice" pb_patch 'aaa' '[(1, "aa", "b", "", "")]' \
    "error: f.cpp: 'aa' occurs 2 times, not once"
expect pass "planner_bugs: what is left out must be a statement" pb_patch 'g(); h();' \
    '[(4, "h()", None, "", "")]' "error: f.cpp: 'h()' is left out, and it is not a statement"
expect pass "planner_bugs: two edits that overlap" pb_patch 'x = 12;' \
    '[(1, "12", "0", "", ""), (2, "2", "0", "", "")]' "error: f.cpp: two edits overlap at line 1"

# pb_core <the core's outcome> <expected: evidence, rule, loaded>
pb_core() {
    python3 -I -c 'import sys; sys.path.insert(0, sys.argv[1]); import planner_bugs as p
c = sys.argv[2]; got = "%s %s %s" % (p.evidence(c), p.rule_of(c), p.loaded(c)); print(got); sys.exit(got != sys.argv[3])' \
        "$root/tools" "$1" "$2"
}
expect pass "planner_bugs: a rule rejects the blob" pb_core "rejected: FCP_E_O3_SLOT_EXTENT" "rule O3 False"
expect pass "planner_bugs: a status of no rule" pb_core "rejected: FCP_E_INTERNAL" "None None False"
expect pass "planner_bugs: a wrong answer" pb_core "wrong answer" "wrong None True"
expect pass "planner_bugs: a wrong answer of NaN" pb_core "wrong answer: NaN" "wrong None True"
expect pass "planner_bugs: a right answer" pb_core "right" "None None True"
expect pass "planner_bugs: the planner made no plan" pb_core "refused: fcp::planner::lower: no" "None None False"

# pb_changed <the control's planner|core|blob> <the bug's> <expected>
pb_changed() {
    python3 -I -c 'import sys; sys.path.insert(0, sys.argv[1]); import planner_bugs as p
def o(s):
    planner, core, blob = s.split("|")
    return p.Outcome(planner, core, ("d", "b", blob.encode()) if blob else None, "-")
got = str(p.changed(o(sys.argv[2]), o(sys.argv[3]))); print(got); sys.exit(got != sys.argv[4])' \
        "$root/tools" "$1" "$2" "$3"
}
expect pass "planner_bugs: the same blob and outcome is no change" pb_changed "plan|right|AB" "plan|right|AB" False
expect pass "planner_bugs: another blob, though still right" pb_changed "plan|right|AB" "plan|right|AC" True
expect pass "planner_bugs: no plan at all" pb_changed "plan|right|AB" "refused: x|refused: x|" True
expect pass "planner_bugs: the same blob, which only the checks refuse" pb_changed "plan|right|AB" \
    "refused: x|right|AB" True

# pb_select <FCP_MUTANTS, or unset> <expected: those of mutants 1 to 5 that are on, each with a comma>
pb_select() {
    python3 -I -c 'import sys; sys.path.insert(0, sys.argv[1]); import planner_bugs as p
open(sys.argv[2], "w").write(p.SELECT_C + "#include <stdio.h>\nint main(void)\n{\n    for (unsigned i = 1; i <= 5; ++i)\n        if (fcp_mutant_on(i))\n            printf(\"%u,\", i);\n    return 0;\n}\n")' \
        "$root/tools" "$tmp/pb_select.c" &&
        "$CC" -std=c17 "$tmp/pb_select.c" -o "$tmp/pb_select" &&
        if [ "$1" = unset ]; then got=$(env -u FCP_MUTANTS "$tmp/pb_select"); else got=$(FCP_MUTANTS=$1 "$tmp/pb_select"); fi &&
        echo "$got" && [ "$got" = "$2" ]
}
expect pass "planner_bugs: the monitor's core with no mutant on" pb_select unset ""
expect pass "planner_bugs: the monitor's core with one mutant on" pb_select 3 "3,"
expect pass "planner_bugs: the monitor's core with a rule's mutants on" pb_select 1,4,5 "1,4,5,"

# ---- gen_lengths.py --check: the frozen lengths file, byte for byte --------------------
gl="$tmp/gl"
gl_tree() { # gl_tree: a fresh copy of the generator, its output and the prereg under $gl
    rm -rf "$gl" && mkdir -p "$gl/tools" "$gl/docs" "$gl/results/prereg" &&
        cp "$root/tools/gen_lengths.py" "$gl/tools/" && cp "$root/docs/prereg.md" "$gl/docs/" &&
        cp "$root/results/prereg/lengths.tsv" "$gl/results/prereg/"
}
gl_check() { python3 -I "$gl/tools/gen_lengths.py" --check; }
# gl_mutate <python expression over the bytes b>: rewrite the copied lengths file.
gl_mutate() {
    python3 -I -c 'import sys
p = sys.argv[1]
b = open(p, "rb").read()
b = eval(sys.argv[2])
open(p, "wb").write(b)' "$gl/results/prereg/lengths.tsv" "$1"
}
if gl_tree; then expect pass "gen_lengths: the committed file passes" gl_check; else setup_failed "gen_lengths: the committed file passes"; fi
if gl_tree && gl_mutate 'b.replace(b"\t3\n", b"\t3\r", 1)'; then
    expect fail "gen_lengths: one LF turned into CR" gl_check
else setup_failed "gen_lengths: one LF turned into CR"; fi
if gl_tree && gl_mutate 'b.replace(b"\n", b"\r\n")'; then
    expect fail "gen_lengths: CRLF line endings" gl_check
else setup_failed "gen_lengths: CRLF line endings"; fi
if gl_tree && gl_mutate 'b[:-1]'; then
    expect fail "gen_lengths: the final newline removed" gl_check
else setup_failed "gen_lengths: the final newline removed"; fi
if gl_tree && gl_mutate 'b.replace(b"\ttestB\t", b"\ttestA\t", 1)'; then
    expect fail "gen_lengths: one label changed" gl_check
else setup_failed "gen_lengths: one label changed"; fi
if gl_tree && python3 -I -c 'import re, sys
p = sys.argv[1]
t = open(p, encoding="utf-8").read()
t2 = re.sub("`[0-9a-f]{64}`", "`" + "0" * 64 + "`", t)
assert t2 != t
open(p, "w", encoding="utf-8").write(t2)' "$gl/docs/prereg.md"; then
    expect fail "gen_lengths: docs/prereg.md states another hash" gl_check
else setup_failed "gen_lengths: docs/prereg.md states another hash"; fi

# ---- gen_codelets.py --check: the committed codelets are exactly what the generator writes --
gc="$tmp/gc"
gc_tree() { # gc_tree: a fresh copy of the generator and its committed output under $gc
    rm -rf "$gc" && mkdir -p "$gc/tools" "$gc/core/codelets" "$gc/planner" &&
        cp "$root/tools/gen_codelets.py" "$gc/tools/" &&
        cp "$root/core/codelets/codelets.c" "$root/core/codelets/codelets.h" "$gc/core/codelets/" &&
        cp "$root/planner/codelet_counts.inc" "$gc/planner/"
}
gc_check() { python3 -I "$gc/tools/gen_codelets.py" --check; }
gc_selftest() { python3 -I "$gc/tools/gen_codelets.py" --selftest; }
# gc_edit <file> <old> <new>: replace the first <old> in a file of $gc, which must contain it.
gc_edit() {
    python3 -I -c 'import sys
p, a, b = sys.argv[1], sys.argv[2].encode(), sys.argv[3].encode()
t = open(p, "rb").read()
assert a in t
open(p, "wb").write(t.replace(a, b, 1))' "$gc/$1" "$2" "$3"
}
# gc_sub <file> <regex> <replacement>: re.sub the first match in a file of $gc, which must change.
gc_sub() {
    python3 -I -c 'import re, sys
p = sys.argv[1]
t = open(p, encoding="ascii").read()
u = re.sub(sys.argv[2], sys.argv[3], t, count=1, flags=re.S)
assert u != t
open(p, "w", encoding="ascii").write(u)' "$gc/$1" "$2" "$3"
}
if gc_tree; then expect pass "gen_codelets: the committed codelets pass" gc_check; else setup_failed "gen_codelets: the committed codelets pass"; fi
if gc_tree && python3 -I -c 'import sys
p = sys.argv[1]
b = open(p, "rb").read()
b2 = b.replace(b" + ", b" - ", 1)
assert b2 != b
open(p, "wb").write(b2)' "$gc/core/codelets/codelets.c"; then
    expect fail "gen_codelets: one operator changed in codelets.c" gc_check
else setup_failed "gen_codelets: one operator changed in codelets.c"; fi
if gc_tree && rm "$gc/core/codelets/codelets.h"; then
    expect fail "gen_codelets: codelets.h missing" gc_check
else setup_failed "gen_codelets: codelets.h missing"; fi
if gc_tree && gc_edit planner/codelet_counts.inc "X(2, 0, 0, 4, 0, 0)" "X(2, 0, 0, 4, 0, 1)"; then
    expect fail "gen_codelets: one count changed in codelet_counts.inc" gc_check
else setup_failed "gen_codelets: one count changed in codelet_counts.inc"; fi
if gc_tree && rm "$gc/planner/codelet_counts.inc"; then
    expect fail "gen_codelets: codelet_counts.inc missing" gc_check
else setup_failed "gen_codelets: codelet_counts.inc missing"; fi
# --selftest's recount reads the bodies of codelets.c, not the generator's graphs.
if gc_tree; then expect pass "gen_codelets --selftest: the committed bodies recount to the table" gc_selftest; else setup_failed "gen_codelets --selftest: the committed bodies recount to the table"; fi
if gc_tree && gc_edit core/codelets/codelets.c "= xr0 + xr1;" "= xr0 * xr1;"; then
    expect fail "gen_codelets --selftest: an add made a mul in one body" gc_selftest
else setup_failed "gen_codelets --selftest: an add made a mul in one body"; fi
if gc_tree && gc_edit core/codelets/codelets.c "= xr0 + xr1;" "= xr0 / xr1;"; then
    expect fail "gen_codelets --selftest: an operator the recount does not know" gc_selftest
else setup_failed "gen_codelets --selftest: an operator the recount does not know"; fi
# Every line of a function must be read: a loop over the invocations whose header has another
# form, a statement outside the loops, and a loop gone missing each fail the recount.
if gc_tree && gc_edit core/codelets/codelets.c "for (uint64_t i = 0; i < n; ++i) {" "for (uint64_t i = 0; i < n; i++) {" &&
    gc_edit core/codelets/codelets.c "= xr0 + xr1;" "= xr0 * xr1 + xr1 * xr0;"; then
    expect fail "gen_codelets --selftest: a loop of another header with two muls added" gc_selftest
else setup_failed "gen_codelets --selftest: a loop of another header with two muls added"; fi
if gc_tree && gc_sub core/codelets/codelets.c '(    const uint64_t n = run->count;\n)' '\1    const double s0 = xr[0] * xi[0];\n'; then
    expect fail "gen_codelets --selftest: a multiply outside the invocation loops" gc_selftest
else setup_failed "gen_codelets --selftest: a multiply outside the invocation loops"; fi
if gc_tree && gc_sub core/codelets/codelets.c '    if \(xs == 1 && ys == 1\) \{\n.*?        return;\n    \}\n' ''; then
    expect fail "gen_codelets --selftest: a function with one invocation loop too few" gc_selftest
else setup_failed "gen_codelets --selftest: a function with one invocation loop too few"; fi

# ---- compare_builds.py: build 2 of fcp_slot differs from build 1 as the prereg says -------------
# Its own self-test makes two builds' commands and link maps, and changes them one way at a time.
cb_selftest() { python3 -I "$root/tools/compare_builds.py" --selftest; }
expect pass "compare_builds --selftest: two builds pass, and each planted difference fails" cb_selftest

# ---- check_golden.sh: the golden files only grow once format v1 is frozen ----------------
G="$tmp/golden"
Gd=core_tests/golden
gold() { (cd "$G" && tools/check_golden.sh); }
gold_row() { printf '%s.blob\t%s\tFCP_OK\n' "$1" "$2"; }
gold_repo() { # gold_repo draft|frozen|later: the history up to that point, the index clean
    rm -rf "$G" && mkdir -p "$G/tools" "$G/$Gd"
    cp "$root/tools/check_golden.sh" "$G/tools/"
    git -C "$G" init -q
    git -C "$G" add tools
    stage "$G" docs/format.md '# Plan format v1\n\nStatus: **draft**.\n'
    stage "$G" $Gd/README.md 'rules\n'
    stage "$G" $Gd/a.blob 'a\001\000'
    stage "$G" $Gd/b.blob 'b\001\000'
    stage "$G" $Gd/MANIFEST.tsv '%s\n%s\n%s\n' "file	bytes	name" "$(gold_row a 3)" "$(gold_row b 3)"
    gcommit "$G" -m draft
    if [ "$1" = draft ]; then return; fi
    stage "$G" docs/format.md '# Plan format v1\n\nStatus: **frozen**, since v0.2.\n'
    gcommit "$G" -m freeze
    git -C "$G" tag v0.2
    if [ "$1" = frozen ]; then return; fi
    stage "$G" $Gd/c.blob 'c\001\000'
    stage "$G" $Gd/MANIFEST.tsv '%s\n%s\n%s\n%s\n' "file	bytes	name" "$(gold_row a 3)" "$(gold_row b 3)" "$(gold_row c 3)"
    gcommit "$G" -m 'one more'
}
gold_repo draft
stage "$G" $Gd/a.blob 'A\001\000'
expect pass "golden: a blob may change while the format is a draft" gold
stage "$G" docs/format.md '# Plan format v1\n\nStatus: frozen.\n'
expect fail "golden: a status line that the check does not know" gold
gold_repo frozen
expect pass "golden: nothing changed since the freeze" gold
stage "$G" $Gd/a.blob 'A\001\000'
expect fail "golden: a changed blob, staged" gold
gcommit "$G" -m change
expect fail "golden: a changed blob, committed" gold
git -C "$G" revert -n HEAD
expect pass "golden: the change taken back" gold
gold_repo frozen
git -C "$G" rm -q $Gd/a.blob
expect fail "golden: a deleted blob" gold
gold_repo frozen
git -C "$G" mv $Gd/a.blob $Gd/a2.blob
expect fail "golden: a renamed blob" gold
gold_repo frozen
stage "$G" $Gd/MANIFEST.tsv '%s\n%s\n%s\n' "file	bytes	name" "$(gold_row a 4)" "$(gold_row b 3)"
expect fail "golden: a changed manifest row" gold
stage "$G" $Gd/MANIFEST.tsv '%s\n%s\n' "file	bytes	name" "$(gold_row b 3)"
expect fail "golden: a manifest row gone" gold
git -C "$G" rm -q --cached $Gd/MANIFEST.tsv
expect fail "golden: no manifest" gold
gold_repo frozen
stage "$G" $Gd/a.blob 'A\001\000'
stage "$G" docs/format.md '# Plan format v1\n\nStatus: **draft**.\n'
gcommit "$G" -m 'back to a draft'
expect fail "golden: a changed blob after the status went back to draft" gold
gold_repo later
stage "$G" $Gd/README.md 'rules, in new words\n'
expect pass "golden: a new blob with its row, and another README" gold
git -C "$G" tag v0.3
expect pass "golden: nothing changed since the second tag" gold
stage "$G" $Gd/c.blob 'C\001\000'
expect fail "golden: a changed blob that came after the freeze and was released" gold
rm -rf "$G-shallow"
if git clone -q --depth 1 "file://$G" "$G-shallow"; then
    expect fail "golden: a shallow clone, which does not hold the freeze" \
        sh -c 'cd "$1" && tools/check_golden.sh' _ "$G-shallow"
else setup_failed "golden: a shallow clone, which does not hold the freeze"; fi

# ---- check_frozen.sh: from model-v1 until freeze-end, the frozen paths stay as tagged ----------
F="$tmp/frozen"
froz() { (cd "$F" && tools/check_frozen.sh); }
rm -rf "$F" && mkdir -p "$F/tools"
cp "$root/tools/check_frozen.sh" "$F/tools/"
git -C "$F" init -q
git -C "$F" add tools
stage "$F" planner/a.cpp 'a\n'
stage "$F" results/prereg/lengths.tsv 'n\n'
stage "$F" tools/gen_codelets.py 'g\n'
stage "$F" docs/a.md 'd\n'
stage "$F" results/raw/x.tsv 'x\n'
gcommit "$F" -m base
stage "$F" planner/a.cpp 'b\n'
expect pass "frozen: before model-v1 is tagged, a planner change passes" froz
gcommit "$F" -m change
git -C "$F" tag model-v1
expect pass "frozen: nothing changed since model-v1" froz
stage "$F" docs/a.md 'e\n'
stage "$F" results/raw/x.tsv 'y\n'
stage "$F" tools/other.sh 'o\n'
gcommit "$F" -m 'docs, a raw result and another tool'
expect pass "frozen: paths that model-v1 does not freeze may change" froz
stage "$F" planner/a.cpp 'c\n'
expect fail "frozen: a staged planner change" froz
gcommit "$F" -m planner
expect fail "frozen: a committed planner change" froz
git -C "$F" revert --no-edit HEAD >/dev/null
expect pass "frozen: the change taken back" froz
printf 'd\n' >"$F/planner/a.cpp"
expect fail "frozen: an unstaged change to a tracked frozen file" froz
git -C "$F" checkout -q -- planner/a.cpp
stage "$F" bench/new.cpp 'n\n'
expect fail "frozen: a new file under a frozen path" froz
git -C "$F" reset -q --hard
git -C "$F" rm -q results/prereg/lengths.tsv
expect fail "frozen: a frozen file deleted" froz
git -C "$F" reset -q --hard
stage "$F" tools/gen_codelets.py 'h\n'
expect fail "frozen: the codelet generator changed" froz
git -C "$F" tag freeze-end
expect pass "frozen: once freeze-end is tagged, the freeze is over" froz
git -C "$F" tag -d freeze-end >/dev/null
git -C "$F" reset -q --hard
git -C "$F" tag -f -a -m 'the model freeze' model-v1 model-v1 >/dev/null
expect pass "frozen: an annotated model-v1 tag, nothing changed" froz
stage "$F" planner/a.cpp 'f\n'
expect fail "frozen: an annotated model-v1 tag, a planner change" froz
git -C "$F" reset -q --hard
rm -rf "$F-shallow"
if git clone -q --depth 1 "file://$F" "$F-shallow"; then
    expect fail "frozen: a shallow clone, which may lack the tags" \
        sh -c 'cd "$1" && tools/check_frozen.sh' _ "$F-shallow"
else setup_failed "frozen: a shallow clone, which may lack the tags"; fi
# The script's list against the prereg's own command, which spans three lines of docs/prereg.md.
frozen_prereg=$(sed -n '/git diff --quiet model-v1 --$/,/results\/prereg`/p' "$root/docs/prereg.md" |
    tr '\n' ' ' | sed 's/.*git diff --quiet model-v1 -- *//; s/`.*//; s/  */ /g; s/ *$//')
frozen_script=$(sed -n 's/^paths="\(.*\)"$/\1/p' "$root/tools/check_frozen.sh")
expect pass "frozen: the path list is docs/prereg.md's, word for word" \
    sh -c '[ -n "$1" ] && [ "$1" = "$2" ]' _ "$frozen_script" "$frozen_prereg"

# ---- ci_scope.sh: which pushes run only the diff check and the provenance check ----------------
S="$tmp/scope"
# scope true|false EVENT REF BEFORE: ci_scope.sh's answer for the commit that $S is at.
scope() {
    [ "$(cd "$S" && tools/ci_scope.sh "$2" "$3" "$4" "$(git rev-parse HEAD)")" = "results_only=$1" ]
}
# branch NAME: a new branch that leaves main where origin/main is.
branch() { git -C "$S" checkout -q -f -b "$1" refs/remotes/origin/main; }
rm -rf "$S" && mkdir -p "$S/tools"
cp "$root/tools/ci_scope.sh" "$S/tools/"
git -C "$S" init -q
git -C "$S" checkout -q -b main
git -C "$S" add tools
stage "$S" core/a.c 'a\n'
stage "$S" results/prereg/lengths.tsv 'n\n'
stage "$S" docs/prereg-provenance.md 'p\n'
gcommit "$S" -m base
main0=$(git -C "$S" rev-parse HEAD)
git -C "$S" update-ref refs/remotes/origin/main "$main0"
stage "$S" results/raw/S1-1/start.tsv 'x\n'
gcommit "$S" -m 'main: a start record'
main1=$(git -C "$S" rev-parse HEAD)
expect pass "scope: main, a push of raw results" scope true push refs/heads/main "$main0"
expect pass "scope: the same push by hand runs everything" \
    scope false workflow_dispatch refs/heads/main "$main0"
expect pass "scope: main, the commit before the push is not known" \
    scope false push refs/heads/main 0000000000000000000000000000000000000000
expect pass "scope: main, no commit before the push is given" scope false push refs/heads/main ''
stage "$S" core/a.c 'b\n'
stage "$S" results/raw/S1-1/end.tsv 'x\n'
gcommit "$S" -m 'main: results and code'
expect pass "scope: main, a push of results and code" scope false push refs/heads/main "$main1"
branch raw/S1
expect pass "scope: a branch with nothing on it" scope false push refs/heads/raw/S1 ''
stage "$S" results/raw/S1-1/start.tsv 'x\n'
stage "$S" results/eval/e-slots.tsv 'x\n'
stage "$S" docs/prereg-provenance.md 'q\n'
gcommit "$S" -m 'all three places'
expect pass "scope: a branch that changes the three places alone" \
    scope true push refs/heads/raw/S1 "$main0"
branch mixed
stage "$S" core/a.c 'c\n'
gcommit "$S" -m code
code=$(git -C "$S" rev-parse HEAD)
stage "$S" results/raw/S1-1/start.tsv 'x\n'
gcommit "$S" -m results
expect pass "scope: a branch whose last push alone is results" \
    scope false push refs/heads/mixed "$code"
branch prereg
stage "$S" results/prereg/lengths.tsv 'm\n'
gcommit "$S" -m prereg
expect pass "scope: a pre-registered file is not a result" scope false push refs/heads/prereg ''
branch alike
stage "$S" results/rawer/x.tsv 'x\n'
gcommit "$S" -m alike
expect pass "scope: a directory whose name only starts the same" scope false push refs/heads/alike ''
branch moved
mkdir -p "$S/results/raw"
git -C "$S" mv core/a.c results/raw/a.c
gcommit "$S" -m moved
expect pass "scope: a source file moved among the results" scope false push refs/heads/moved ''
git -C "$S" checkout -q -f --orphan alone "$main0"
gcommit "$S" -m alone
expect pass "scope: a branch with no commit in common with main" scope false push refs/heads/alone ''
# The three places against the sentence of docs/prereg.md that names them.
scope_prereg=$(tr '\n' ' ' <"$root/docs/prereg.md" | sed 's/  */ /g' |
    sed -n 's/.*Pushes that change only \(.*\) run only the diff check and the provenance check.*/\1/p' |
    tr -d '`,' | sed 's/ or / /')
scope_script=$(tr '\n' ' ' <"$root/tools/ci_scope.sh" | grep -o "':(exclude)[^']*'" |
    sed "s/':(exclude)//; s/'//" | tr '\n' ' ' | sed 's/ $//')
expect pass "scope: the places are docs/prereg.md's" \
    sh -c '[ -n "$1" ] && [ "$1" = "$2" ]' _ "$scope_script" "$scope_prereg"

# ---- check_proofs.sh: a lemma, a control or a constant that no longer holds fails ------------
P="$tmp/proofs"
proofs() { Z3="${Z3:-z3}" "$P/tools/check_proofs.sh"; }
proofs_tree() { # proofs_tree [<file> <sed expression>]: today's proofs and headers, one of them edited
    rm -rf "$P" && mkdir -p "$P/tools" "$P/core" "$P/include" "$P/proofs"
    cp "$root/tools/check_proofs.sh" "$P/tools/"
    cp -R "$root/proofs/z3" "$P/proofs/"
    cp -R "$root/include/fcp" "$P/include/"
    cp "$root/core/plan.h" "$P/core/"
    if [ $# -eq 2 ]; then
        sed "$2" "$P/$1" >"$P/edited"
        if cmp -s "$P/edited" "$P/$1"; then
            echo "proofs_tree: '$2' changes nothing in $1" >&2
            exit 2
        fi
        mv "$P/edited" "$P/$1"
    fi
}
proofs_tree
expect pass "proofs: today's lemmas and controls" proofs
proofs_tree proofs/z3/corner.smt2 's/^(assert (and (< i1 c1) (< i2 c2)/(assert (and (< i2 c2)/'
expect fail "proofs: a lemma without a premise it needs" proofs
proofs_tree proofs/z3/width.smt2 's/^; The lemma, with.*$/(assert false)/'
expect fail "proofs: premises that contradict each other" proofs
proofs_tree core/plan.h 's/(UINT32_C(1) << 28)/(UINT32_C(1) << 29)/'
expect fail "proofs: a limit of the core changed and the proof did not" proofs
proofs_tree proofs/z3/dense.smt2 's/; = FCP_MAX_WORK$/; = the work limit/'
expect fail "proofs: a constant tied to no macro" proofs
proofs_tree proofs/z3/corner.smt2 '1,/^; expect: unsat$/s/^; expect: unsat$/; a lemma/'
expect fail "proofs: a query with no expectation" proofs
proofs_tree proofs/z3/corner.smt2 '1,/^(check-sat)$/s/^(check-sat)$/(check-sat-assuming (true))/'
expect fail "proofs: a query of another form" proofs
proofs_tree
printf '(declare-const x Int)\n; expect: sat\n(assert (< 0 x))\n(check-sat)\n' >"$P/proofs/z3/extra.smt2"
expect fail "proofs: a file with controls and no lemma" proofs
proofs_tree
rm "$P"/proofs/z3/*.smt2
expect fail "proofs: no files" proofs
proofs_tree
printf '#!/bin/sh\necho timeout\n' >"$P/z3" && chmod +x "$P/z3"
expect fail "proofs: z3 gives up" env Z3="$P/z3" "$P/tools/check_proofs.sh"
expect fail "proofs: no z3" env Z3="$P/none" "$P/tools/check_proofs.sh"

# ---- check_format.sh ------------------------------------------------------------------------
W="$tmp/format"
rm -rf "$W" && mkdir -p "$W/tools"
cp "$root/tools/check_format.sh" "$W/tools/"
cp "$root/.clang-format" "$W/"
git -C "$W" init -q
git -C "$W" add tools .clang-format
form() { (cd "$W" && CLANG_FORMAT="${1:-${CLANG_FORMAT:-clang-format}}" tools/check_format.sh); }
expect fail "format: a repository with no C or C++ file is not passed" form
for ext in c h cpp hpp; do stage "$W" "src/a.$ext" 'int fcp_f(int x);\n'; done
expect pass "format: formatted files" form
for ext in c h cpp hpp; do
    stage "$W" "src/a.$ext" 'int  fcp_f( int x );\n'
    expect fail "format: one .$ext file that is not formatted" form
    stage "$W" "src/a.$ext" 'int fcp_f(int x);\n'
done
stage "$W" 'src/b c.c' 'int  fcp_f( int x );\n'
expect fail "format: an unformatted file with a space in its name" form
git -C "$W" rm -q -f 'src/b c.c'
expect fail "format: no clang-format" form "$W/none"

# ---- require_tests.sh, with a stub ctest ------------------------------------------------------
rq="$tmp/rq"
mkdir -p "$rq"
cat >"$rq/ctest" <<'EOF'
#!/bin/sh
[ "$*" = "--preset asan -N" ] || exit 1
cat <<'LIST'
Test project /x/build/asan
  Test  #1: canary_asan
  Test #12: canary_ubsan_extra
  Test #13: Sweep.Checks/n7
  Test #14: SweepxBounds
  Test #15: canary_off (Disabled)

Total Tests: 5
LIST
EOF
chmod +x "$rq/ctest"
req() { PATH="$rq:$PATH" "$root/tools/require_tests.sh" "$@"; }
expect pass "require_tests: every named test is registered" req asan canary_asan Sweep.Checks/n7
expect fail "require_tests: one of two is not" req asan canary_asan canary_msan
expect fail "require_tests: a name that only starts another test's" req asan canary_ubsan
expect fail "require_tests: a name that only ends another test's" req asan asan
expect fail "require_tests: the dot of a name matches only a dot" req asan Sweep.Bounds
expect fail "require_tests: a disabled test" req asan canary_off
expect fail "require_tests: ctest does not know the preset" req msan canary_asan
expect fail "require_tests: no test is named" req asan

# ---- the tidy preset: a recursion through two core files ----------------------------------------
# This checkout's build files with four small core files. Each file alone looks fine to clang-tidy,
# so only the translation unit that core/CMakeLists.txt makes of all of them can show the cycle.
Y="$tmp/tidy"
tidy_tree() { # tidy_tree <what load_b(x) returns>
    rm -rf "$Y" && mkdir -p "$Y" &&
        (cd "$root" && { git ls-files -z -- . ':(exclude)results' ':(exclude)docs' ':(exclude)core/*.c' &&
            git ls-files -z -- results/prereg; } | xargs -0 tar cf -) | tar xf - -C "$Y" &&
        printf '%s\nint load_b(int x);\nint status_a(int x);\nint status_a(int x) { return x > 0 ? load_b(x - 1) : 0; }\n' \
            "$guard" >"$Y/core/status.c" &&
        printf '%s\nint load_b(int x);\nint status_a(int x);\nint load_b(int x) { return %s; }\n' \
            "$guard" "$1" >"$Y/core/load.c" &&
        printf '%s\nint exec_c(void);\nint exec_c(void) { return 1; }\n' "$guard" >"$Y/core/exec.c" &&
        printf '%s\nint codelet_d(void);\nint codelet_d(void) { return 1; }\n' "$guard" >"$Y/core/codelets/codelets.c"
}
tidy_run() ( # configure the tidy preset as CI's lint job does, and build the no-recursion target
    cd "$Y" || exit 1
    if [ "$(uname -s)" = Darwin ]; then
        preset=tidy
        set --
    else
        preset=ci-linux-tidy
        set -- "-DFCP_CLANG_TIDY_ARGS=--extra-arg=-resource-dir=$(clang-18 -print-resource-dir)"
    fi
    if [ -n "${CLANG_TIDY:-}" ]; then set -- "$@" "-DFCP_CLANG_TIDY=$CLANG_TIDY"; fi
    cmake --preset "$preset" "$@" && cmake --build "build/$preset" --target fcp_core_no_recursion
)
tidy_finds() { # the build fails, and misc-no-recursion names the function in load.c
    if tidy_run >"$tmp/tidy.out" 2>&1; then return 1; fi
    tail -15 "$tmp/tidy.out"
    grep -q "function 'load_b' is within a recursive call chain \[misc-no-recursion" "$tmp/tidy.out"
}
if tidy_tree 'x + 1'; then expect pass "tidy: two core files with no cycle" tidy_run; else setup_failed "tidy: two core files with no cycle"; fi
if tidy_tree 'status_a(x)'; then expect pass "tidy: a recursion through two core files is found" tidy_finds; else setup_failed "tidy: a recursion through two core files is found"; fi

# ---- mutation_sweep.py: the mutants, what notices one, and the verdict --------------------------
ms="$tmp/ms"
mkdir -p "$ms"
printf 'int f(int a, int b);\nint f(int a, int b)\n{\n    if (a < 3 && b != 0) {\n        return 10;\n    }\n    for (int i = 0; i < a; ++i) {\n        b += 1;\n    }\n    return !(a > 5 || b == 2) ? 20 + b : 30 + b;\n}\n' >"$ms/f.c"
# ms_do <python statements>: m is mutation_sweep, d is $ms, cc the compiler; they set got and want
ms_do() {
    python3 -I -B -c 'import sys; sys.path.insert(0, sys.argv[1]); import mutation_sweep as m
d, cc = sys.argv[2], sys.argv[3]
m.ROOT = d
exec(sys.argv[4]); print(got); sys.exit(got != want)' "$root/tools" "$ms" "$CC" "$1"
}
expect pass "mutation_sweep: every condition of a function, broken in each way" ms_do '
f = m.SourceFile("f.c"); f.add_conditions([cc])
got = [(k.code, k.mutation) for k in f.finish(1)[0]]
both = ["never true", "always true"]
want = ([("a < 3", x) for x in both + ["< becomes <="]] + [("b != 0", x) for x in both] +
        [("i < a", "the last iteration is skipped")] +
        [("a > 5", x) for x in both + ["> becomes >="]] + [("b == 2", x) for x in both])'
# The function with all mutants in it, run at four inputs with each mutant switched on.
expect pass "mutation_sweep: each mutant changes what its name says, and 0 changes nothing" ms_do '
import os, subprocess
f = m.SourceFile("f.c"); f.add_conditions([cc]); keys, text = f.finish(1)
main = "int printf(const char *, ...);\nint main(void) { return printf(\"%d %d %d %d\", f(2, 1), f(3, 2), f(5, 0), f(6, 0)) < 0; }\n"
open(d + "/all.c", "w").write(m.SELECT_C.replace("extern", m.SELECT_H + "extern", 1) + text + main)
subprocess.run([cc, "-std=c17", "-w", d + "/all.c", "-o", d + "/all"], check=True)
runs = [subprocess.run([d + "/all"], env=dict(os.environ, FCP_MUTANT=str(n)), capture_output=True, text=True).stdout
        for n in range(len(keys) + 1)]
got = [runs[0]] + ["%s %s: %s" % (k.code, k.mutation, r) for k, r in zip(keys, runs[1:]) if r != runs[0]]
want = ["10 25 25 36",
        "a < 3 never true: 23 25 25 36", "a < 3 always true: 10 10 25 36", "a < 3 < becomes <=: 10 10 25 36",
        "b != 0 never true: 23 25 25 36",
        "i < a the last iteration is skipped: 10 24 24 35",
        "a > 5 never true: 10 25 25 26", "a > 5 always true: 10 35 35 36", "a > 5 > becomes >=: 10 25 35 36",
        "b == 2 always true: 10 35 35 36"]'
# A stub driver: mutant 1 passes, 2 fails a case, 3 a golden blob, 4 crashes in the second case,
# 5 hangs, and only the corpus sees 6.
cat >"$ms/driver" <<'EOF'
#!/bin/sh
case $FCP_MUTANT:$* in
2:*) echo "not ok 7 - load_arena_size"; exit 1 ;;
3:*) echo "golden_blobs: fft8.blob: status 3" >&2; echo "not ok 1 - golden_blobs"; exit 1 ;;
4:*) echo "ok 1 - golden_blobs"; exit 1 ;;
5:*) exec sleep 20 ;;
6:load_corpus_matches_model) echo "not ok 1 - load_corpus_matches_model"; exit 1 ;;
esac
EOF
chmod +x "$ms/driver"
expect pass "mutation_sweep: what notices a mutant" ms_do '
m.TIMEOUT = 1
got = m.sweep(d + "/driver", [1, 2, 3, 4, 5, 6], 6)
want = {1: None, 2: "load_arena_size", 3: "fft8.blob", 4: "golden_op_limit (sanitizer)",
        5: "golden_blobs (does not end)", 6: "only the corpus: load_corpus_matches_model"}'
# ms_judge <rows of the table: result|reason, comma-separated> <what notices each mutant now, or ->
#          <how many problems> [<the text of one>]
ms_judge() {
    ms_do "
keys = [m.Mutant('f.c', 'f', 'c%d' % n, 'never true') for n in range(1, 1 + len('$2'.split(',')))]
table = [tuple(k) + tuple(r.split('|')) for k, r in zip(keys, '$1'.split(','))]
notices = {n: None if by == '-' else by for n, by in enumerate('$2'.split(','), 1)}
rows, bad = m.judge(keys, notices, table, False)
got = (len(bad), any('${4:-}' in b for b in bad) or not bad); want = ($3, True)"
}
expect pass "mutation_sweep: the verdict on a list that still holds" ms_judge 'killed|t,kept|why,either|cc,either|cc' 't2,-,-,t' 0
expect pass "mutation_sweep: a killed mutant that now passes" ms_judge 'killed|t,kept|why' '-,-' 1 'no test fails any more'
expect pass "mutation_sweep: a kept mutant that a test now notices" ms_judge 'killed|t,kept|why' 't,t' 1 'it is kept, but t fails'
expect pass "mutation_sweep: a kept mutant with no reason" ms_judge 'kept|' '-' 1 'there is no reason'
expect pass "mutation_sweep: a mutant that only the corpus notices" ms_judge 'kept|why' 'only the corpus: x' 1 'only the corpus'
expect pass "mutation_sweep: a mutant that the list does not have" ms_judge 'killed|t' 't,t' 2 'new: f.c'
expect pass "mutation_sweep: a list in another order" ms_do '
keys = [m.Mutant("f.c", "f", c, "never true") for c in "ab"]
rows, bad = m.judge(keys, {1: "t", 2: "t"}, [tuple(k) + ("killed", "t") for k in reversed(keys)], False)
got, want = len(bad), 1'

# ---- cbmc_load.py, with a stub CBMC: the answers it must not accept -------------------------------
cm="$tmp/cm"
mkdir -p "$cm"
cat >"$cm/cbmc" <<'EOF'
#!/usr/bin/env python3
"""CBMC's part in tools/cbmc_load.py: STUB says what it answers. It knows one loop, load.c's copy."""
import json, os, sys
stub, files = os.environ["STUB"], [a for a in sys.argv[1:] if a.endswith(".i")]
if "--version" in sys.argv:
    print("stub")
    sys.exit(0)
if "--show-loops" in sys.argv:
    src = os.path.join(os.environ["ROOT"], "core", "load.c")
    first = "static " if stub == "loop" else "for (uint64_t k = 0; k < blob_len; ++k)"
    line = [n for n, text in enumerate(open(src), 1) if first in text][0]
    print(json.dumps([{"loops": [{"name": "l.0", "sourceLocation": {"file": src, "line": str(line)}}]}]))
    sys.exit(0)
text = "".join(open(f).read() for f in files)
memory = ("f.pointer_dereference.1", "dereference failure")
refused = ("harness.assertion.1", "a smaller arena is refused, and nothing in it is written")
if "reach: no blob loads" in text:
    run, found = "reach", [("harness.assertion.1", "reach: no blob loads")]
elif "cut: a blob this short" in text:
    run, found = "cut", [("f.assertion.1", "cut: a blob this short does not pass load_header")]
elif os.environ["KIND"] == "controls":
    run, found = "arena", [memory]
else:
    run, found = os.environ["KIND"], [memory, refused]
if stub in ("other", "other-" + run):
    found = [("f.overflow.1", "arithmetic overflow")]
failure = [{"result": [{"property": p, "status": "FAILURE", "description": s} for p, s in found]},
           {"cProverStatus": "failure"}]
success = [{"cProverStatus": "success"}]
error = [{"messageType": "ERROR", "messageText": "out of memory"}]
print(json.dumps({"success": success, "loop": success, "silent": [], "error": error + success}.get(stub, failure)))
EOF
chmod +x "$cm/cbmc"
cbmc_says() { # cbmc_says <the stub's answer> <proof|controls|mutants>
    STUB=$1 KIND=$2 ROOT=$root CBMC="$cm/cbmc" CC="$CC" python3 -I -B "$root/tools/cbmc_load.py" --only "$2" \
        --lengths 0,224
}
expect pass "cbmc_load: a proof in which nothing fails" cbmc_says success proof
expect fail "cbmc_load: a proof in which a property fails" cbmc_says other proof
expect fail "cbmc_load: CBMC gives no verdict" cbmc_says silent proof
expect fail "cbmc_load: CBMC reports an error next to a verdict" cbmc_says error proof
expect fail "cbmc_load: a loop that has no bound" cbmc_says loop proof
expect pass "cbmc_load: controls that fail as they must" cbmc_says finds controls
expect fail "cbmc_load: controls that nothing refutes" cbmc_says success controls
for c in reach cut arena; do
    expect fail "cbmc_load: the $c control refuted by another property" cbmc_says "other-$c" controls
done
expect pass "cbmc_load: mutants whose fault is found" cbmc_says finds mutants
expect fail "cbmc_load: mutants in which nothing fails" cbmc_says success mutants
expect fail "cbmc_load: mutants in which another property fails" cbmc_says other mutants

# ---- git hooks: they check the index with the index's own copy of each check ------------
H="$tmp/hook"
rm -rf "$H" && mkdir -p "$H"
# Without results/, about 1 GB, which the hook leaves out of its copy too: lint checks the real index.
(cd "$root" && git ls-files -z -- . ':(exclude)results' | xargs -0 tar cf -) | tar xf - -C "$H"
if [ ! -f "$H/core/status.c" ]; then
    echo "selftest: $root is not a git checkout, so the hook fixture is empty" >&2
    exit 2
fi
# The tree under test, not the last commit: copy this checkout's versions of the hooks and checks.
cp "$root"/tools/*.sh "$H/tools/"
mkdir -p "$H/tools/hooks" && cp "$root"/tools/hooks/* "$H/tools/hooks/"
git -C "$H" init -q && git -C "$H" add -A && gcommit "$H" -m base
hook() { (cd "$H" && "tools/hooks/$1" ${2:+"$2"}); }
cp "$H/core/status.c" "$tmp/status.c.orig"
printf 'void *fcp_bad(void);\nvoid *fcp_bad(void) { return malloc(4); }\n' >>"$H/core/status.c"
git -C "$H" add core/status.c
cp "$tmp/status.c.orig" "$H/core/status.c"
expect fail "pre-commit: a staged violation fails although the working tree is clean" hook pre-commit
git -C "$H" reset -q --hard
expect pass "pre-commit: a clean index passes" hook pre-commit
stage "$H" notes.md 'see %s\n' "$course_like"
cp "$H/tools/check_provenance.sh" "$tmp/prov.orig"
printf '#!/bin/sh\nexit 0\n' >"$H/tools/check_provenance.sh"
expect fail "pre-commit: runs the staged provenance check, not an unstaged edit of it" hook pre-commit
printf 'fix for %s\n' "$course_like" >"$tmp/msg"
expect fail "commit-msg: runs the staged provenance check, not an unstaged edit of it" hook commit-msg "$tmp/msg"
cp "$tmp/prov.orig" "$H/tools/check_provenance.sh"
git -C "$H" reset -q --hard

# ---- the pre-push hook, on real pushes from a small repository to a bare one next to it ---------
U="$tmp/push"
rm -rf "$U.git" "$U"
new_repo "$U"
cp -R "$root/tools/hooks" "$U/tools/"
git -C "$U" add tools && gcommit "$U" -m hooks
git init -q --bare "$U.git"
git -C "$U" remote add origin "$U.git"
git -C "$U" config core.hooksPath tools/hooks
push() { git -C "$U" push -q origin "$@"; }
expect pass "pre-push: a clean first push" push HEAD:refs/heads/main
gcommit "$U" --allow-empty -m "notes for $course_like"
expect fail "pre-push: a commit message that no hook has seen" push HEAD:refs/heads/main
printf '#!/bin/sh\nexit 0\n' >"$U/tools/check_provenance.sh"
expect fail "pre-push: runs the staged provenance check, not an unstaged edit of it" push HEAD:refs/heads/main
expect pass "pre-push: ... and nothing of these was published" \
    sh -c '[ "$(git -C "$1" rev-list --all --count)" -eq 2 ]' _ "$U.git"
git -C "$U" reset -q --hard HEAD~1
stage "$U" notes.md 'see %s\n' "$course_like"
gcommit "$U" -m add
git -C "$U" rm -q notes.md
gcommit "$U" -m remove
expect fail "pre-push: a text that the last of two commits removes again" push HEAD:refs/heads/main
git -C "$U" reset -q --hard HEAD~2
expect fail "pre-push: the name of a new branch" push "HEAD:refs/heads/notes-$course_like"
git -C "$U" tag -a v0 -m "for $course_like"
expect fail "pre-push: an annotated tag" push v0
stage "$U" fuzz/corpus/seed '\000\001\002'
gcommit "$U" -m seed
expect pass "pre-push: a clean second push" push HEAD:refs/heads/main HEAD:refs/heads/side
stage "$U" docs/seed '\000\001\002'
gcommit "$U" -m copy
expect fail "pre-push: a published binary at a second path" push HEAD:refs/heads/main
expect pass "pre-push: a branch is deleted" push :refs/heads/side

echo "1..$n"
if [ "$n" -ne "$expected" ]; then
    echo "ran $n self-tests, expected $expected: a case was added or dropped without updating 'expected'"
    exit 1
fi
if [ "$failed" -ne 0 ]; then
    echo "$failed of $n self-tests failed"
    exit 1
fi
