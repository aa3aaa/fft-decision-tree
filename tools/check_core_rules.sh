#!/bin/sh
# Source rules for the trusted core (every file under core/ and include/, except the planner's
# C++ headers in include/), as a fast, line-numbered check that needs no build. The guarantees
# themselves are the compiler and the archive check:
#   - core_config.h is force-included into every core file, and its `#pragma clang poison` lines
#     make any use of a forbidden identifier a compile error;
#   - -nostdlibinc leaves only the compiler's freestanding headers reachable;
#   - tools/check_freestanding.sh checks the built archive's symbols and sections.
# This script reads the forbidden identifiers from those same pragma lines, so the two lists
# cannot drift apart, and adds:
#   - system headers only from C17's freestanding set, plus <ptrcheck.h>;
#   - quoted includes must resolve, as the compiler resolves them (the including file's directory,
#     then include/, then core/), to a file under core/ or include/; no #include_next, #import or
#     computed #include;
#   - no #pragma, _Pragma or __pragma outside core_config.h, except #pragma once and, in the
#     generated core/codelets/codelets.c only, the exact loop hint
#     `#pragma clang loop vectorize(assume_safety) interleave_count(1)`: a file could otherwise
#     switch FP contraction or fast-math back on, or change optimisation per function;
#   - no -fbounds-safety escape hatch: no identifier with "unsafe_" in it (__unsafe_indexable, the
#     attribute unsafe_indexable, __builtin_unsafe_forge_single, ...);
#   - every .c file in core/ refuses to compile unless core_config.h was force-included
#     (#ifndef FCP_CORE_CONFIG_H / #error);
#   - no symlinks under core/ or include/, and core_config.h's own code is checked too (its poison
#     pragmas guard only what follows them).
# Before any rule runs, each file goes through the preprocessor's first phases: trigraphs, line
# splices (backslash-newline) and comments are resolved, string and character literals blanked,
# and digraphs (%: for #) mapped, so a directive or identifier cannot hide behind them.
#
# Then, if no rule is broken so far, the rules on identifiers and pragmas run again on what clang's
# preprocessor makes of each .c and .h file, where a name that ## pasted together is whole. Poison
# makes that step fail on a forbidden identifier; it cannot cover the escape hatches (<ptrcheck.h>
# defines them), and _Pragma from a macro is obeyed. <ptrcheck.h> is an empty stand-in there, so a
# hatch stays a name instead of becoming what it expands to. Only the branches of #if that the
# core's own flags take are seen. CC is the compiler (default clang; core_config.h refuses others).
set -eu
LC_ALL=C
export LC_ALL
cd "$(dirname "$0")/.."
root=$(pwd -P)

allowed_headers='float.h iso646.h limits.h stdalign.h stdarg.h stdbool.h stddef.h stdint.h stdnoreturn.h ptrcheck.h'
config=core/core_config.h
hatches='[A-Za-z0-9_]*unsafe_[A-Za-z0-9_]*'
loop_hint='clang loop vectorize(assume_safety) interleave_count(1)' # core/codelets/codelets.c's

forbidden=$(sed -n 's/^[[:space:]]*#[[:space:]]*pragma[[:space:]]*clang[[:space:]]*poison[[:space:]]*//p' "$config" |
    tr -s ' \t' '\n\n' | grep -v '^$' | sort -u | paste -s -d '|' -)
if [ -z "$forbidden" ]; then
    echo "core rules: no '#pragma clang poison' list found in $config" >&2
    exit 2
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/fcp-rules.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

# normalize <file>: one "N:text" line per logical line (N is its first physical line).
normalize() {
    awk '
    function tri(s) {
        gsub(/\?\?=/, "#", s); gsub(/\?\?\//, "\\", s); gsub(/\?\?\(/, "[", s)
        gsub(/\?\?\)/, "]", s); gsub("[?][?]\047", "^", s); gsub(/\?\?</, "{", s)
        gsub(/\?\?!/, "|", s); gsub(/\?\?>/, "}", s); gsub(/\?\?-/, "~", s)
        return s
    }
    function emit(s, n,    out, c1, c2, i, rest, re, lit) {
        if (carry_set) { out = carry; n = carry_n; carry_set = 0 } else out = ""
        while (length(s) > 0) {
            if (inblock) {
                i = index(s, "*/")
                if (i == 0) { s = ""; break }
                s = substr(s, i + 2); inblock = 0; out = out " "; continue
            }
            if (match(s, /^[^\/\"\047]+/)) { # no comment and no literal starts here: a run at once
                out = out substr(s, 1, RLENGTH); s = substr(s, RLENGTH + 1); continue
            }
            c2 = substr(s, 1, 2); c1 = substr(s, 1, 1)
            if (c2 == "/*") { inblock = 1; s = substr(s, 3); continue }
            if (c2 == "//") break
            if (c1 == "\"" || c1 == "\047") {
                rest = substr(s, 2)
                re = (c1 == "\"") ? "^([^\"\\\\]|\\\\.)*\"" : "^([^\047\\\\]|\\\\.)*\047"
                if (match(rest, re)) { lit = substr(s, 1, RLENGTH + 1); s = substr(rest, RLENGTH + 1) }
                else { lit = s; s = "" }
                # A quoted header name stays readable; every other literal is blanked.
                if (out ~ /^[[:space:]]*(#|%:)[[:space:]]*(include|include_next|import)[[:space:]]*$/) out = out lit
                else out = out c1 c1
                continue
            }
            out = out c1; s = substr(s, 2)
        }
        if (inblock) {
            # A comment is one space even when it spans lines, so the logical line goes on.
            carry = out " "; carry_n = n; carry_set = 1; return
        }
        gsub(/%:/, "#", out)
        print n ":" out
    }
    {
        line = tri($0)
        if (cont) buf = buf line; else { buf = line; start = FNR }
        if (buf ~ /\\$/) { sub(/\\$/, "", buf); cont = 1; next }
        cont = 0
        emit(buf, start)
    }
    END { if (cont) emit(buf, start); if (carry_set) print carry_n ":" carry }
    ' "$1"
}

status=0
fail() { # fail <file> <message>
    echo "$1: $2"
    status=1
}

find core include \( -type f -o -type l \) -print | sort >"$tmp/files"
while IFS= read -r f; do
    case $(basename "$f") in
    CMakeLists.txt | .clang-tidy | .clang-format | *.md) continue ;;
    esac
    # C++ headers under include/ are the planner's (untrusted, hosted C++): the core may not
    # include one (checked below), so they are not core files.
    case $f in
    include/*.hpp) continue ;;
    esac
    if [ -L "$f" ]; then
        fail "$f" "is a symlink; the core holds regular files only"
        continue
    fi
    normalize "$f" >"$tmp/n"
    dir=$(dirname "$f")

    # Directives.
    grep -E '^[0-9]+:[[:space:]]*#' "$tmp/n" >"$tmp/d" || true
    while IFS= read -r l; do
        n=${l%%:*}
        # "#", the directive's name and the rest, without the blanks around them. Expansions only: a
        # few processes for each directive of the core took 10 s.
        body=${l#*#}
        body=${body#"${body%%[![:space:]]*}"}
        name=${body%%[!A-Za-z0-9_]*}
        arg=${body#"$name"}
        arg=${arg#"${arg%%[![:space:]]*}"}
        arg=${arg%"${arg##*[![:space:]]}"}
        case $name in
        include)
            case $arg in
            '<'*'>')
                h=${arg#<}
                h=${h%>}
                case " $allowed_headers " in
                *" $h "*) ;;
                *) fail "$f:$n" "includes <$h>, which is not in the core's freestanding allowlist" ;;
                esac
                ;;
            '"'*'"')
                h=${arg#\"}
                h=${h%\"}
                found=""
                for base in "$dir" include core; do
                    if [ -f "$base/$h" ]; then
                        found=$base/$h
                        break
                    fi
                done
                if [ -z "$found" ]; then
                    fail "$f:$n" "includes \"$h\", which resolves to no file under core/ or include/ (the compiler would fall back to a system header)"
                elif [ "${found%.hpp}" != "$found" ]; then
                    fail "$f:$n" "includes \"$h\", a C++ header (the planner's, not the core's)"
                else
                    real=$(cd "$(dirname "$found")" && pwd -P)/$(basename "$found")
                    case $real in
                    "$root/core/"* | "$root/include/"*) ;;
                    *) fail "$f:$n" "includes \"$h\", which resolves outside core/ and include/" ;;
                    esac
                fi
                ;;
            *) fail "$f:$n" "uses a computed #include" ;;
            esac
            ;;
        include_next | import) fail "$f:$n" "uses #$name" ;;
        pragma)
            # The one loop hint tools/gen_codelets.py emits is allowed in the generated codelets
            # only, spelled exactly: it changes which iterations run together, never the
            # floating-point operations of one iteration.
            if [ "$f" = core/codelets/codelets.c ] &&
                [ "$arg" = "$loop_hint" ]; then
                :
            elif [ "$f" != "$config" ] && [ "$arg" != once ]; then
                fail "$f:$n" "uses #pragma, which only core/core_config.h may (#pragma once excepted)"
            fi
            ;;
        esac
    done <"$tmp/d"

    # Identifiers, with literals blanked and core_config.h's own poison lines left out.
    grep -v -E '^[0-9]+:[[:space:]]*#[[:space:]]*pragma[[:space:]]+clang[[:space:]]+poison([[:space:]]|$)' "$tmp/n" >"$tmp/code" || true
    id() { grep -E "^[0-9]+:(.*[^A-Za-z0-9_])?($1)([^A-Za-z0-9_].*)?$" "$tmp/code" | sed 's/:.*//' | paste -s -d ' ' - || true; }
    if [ "$f" != "$config" ]; then
        hits=$(id '_Pragma|__pragma')
        [ -n "$hits" ] && fail "$f" "uses _Pragma or __pragma on line(s) $hits, which only core/core_config.h may"
    fi
    # Whole words against the list: macOS grep takes 6 s for it as a pattern on the codelets.
    hits=$(awk -v list="$forbidden" '
        BEGIN { n = split(list, name, "|"); for (i = 1; i <= n; i++) bad[name[i]] = 1 }
        {
            line = $0; sub(/:.*/, "", line)
            text = $0; sub(/^[0-9]+:/, "", text)
            n = split(text, word, /[^A-Za-z0-9_]+/)
            for (i = 1; i <= n; i++) if (word[i] in bad) { print line; break }
        }' "$tmp/code" | paste -s -d ' ' -)
    [ -n "$hits" ] && fail "$f" "uses a poisoned identifier (core_config.h) on line(s) $hits"
    hits=$(id "$hatches")
    [ -n "$hits" ] && fail "$f" "uses a -fbounds-safety escape hatch on line(s) $hits"

    case $f in
    core/*.c)
        grep -q -E '^[0-9]+:[[:space:]]*#[[:space:]]*ifndef[[:space:]]+FCP_CORE_CONFIG_H([[:space:]]|$)' "$tmp/n" ||
            fail "$f" "lacks the '#ifndef FCP_CORE_CONFIG_H / #error' guard that proves core_config.h was force-included"
        ;;
    esac
done <"$tmp/files"

# ---- The same rules on the preprocessed source -------------------------------------------
tab=$(printf '\t')
CC=${CC:-clang}
flags='-std=c17 -ffreestanding -nostdlibinc'
case $(uname -m) in x86_64 | amd64) flags="$flags -mfma" ;; esac # as core/CMakeLists.txt does
if [ "$status" -eq 0 ]; then
    command -v "$CC" >/dev/null 2>&1 || {
        echo "core rules: needs clang to preprocess the core (CC=$CC)" >&2
        exit 2
    }
    mkdir "$tmp/stub"
    printf '#define __counted_by(N)\n#define __sized_by(N)\n#define __null_terminated\n' >"$tmp/stub/ptrcheck.h"
fi
while [ "$status" -eq 0 ] && IFS= read -r f; do
    case $f in "$config") continue ;; *.c | *.h) ;; *) continue ;; esac
    # shellcheck disable=SC2086 # one word per flag
    if ! "$CC" $flags -E -I "$tmp/stub" -I include -I core -include "$config" "$f" >"$tmp/e" 2>"$tmp/err"; then
        fail "$f" "the preprocessor refuses it: $(grep -m 1 'error:' "$tmp/err" || echo "$CC failed")"
        continue
    fi
    # The lines that come from core/ and include/, and where each comes from, by the line markers
    # (# 12 "core/load.c" 2). core_config.h's own pragmas are what the rules rest on.
    awk -v text="$tmp/text" -v config="$config" '
        BEGIN { printf "" >text }
        /^# [0-9]+ "/ { n = $2; f = $0; sub(/^# [0-9]+ "/, "", f); sub(/".*/, "", f); next }
        f ~ /^(core|include)\// && !(f == config && /^#pragma /) { print >text; print f ":" n }
        { n++ }' "$tmp/e" >"$tmp/where"
    normalize "$tmp/text" >"$tmp/n"
    grep -E "^[0-9]+:[[:space:]]*#|^[0-9]+:(.*[^A-Za-z0-9_])?($hatches)([^A-Za-z0-9_].*)?$" "$tmp/n" |
        awk 'NR == FNR { where[FNR] = $0; next }
            { i = index($0, ":"); print where[substr($0, 1, i - 1)] "\t" substr($0, i + 1) }' \
            "$tmp/where" - >"$tmp/hits"
    while IFS= read -r l; do
        at=${l%%"$tab"*}
        case ${l#*"$tab"} in
        '#pragma once') ;;
        "#pragma $loop_hint") [ "${at%:*}" = core/codelets/codelets.c ] ||
            fail "$at" "uses the codelets' loop hint, through a macro" ;;
        '#'*) fail "$at" "makes a #pragma, through a macro" ;;
        *) fail "$at" "uses a -fbounds-safety escape hatch, through a macro" ;;
        esac
    done <"$tmp/hits"
done <"$tmp/files"

if [ "$status" -eq 0 ]; then
    echo "ok   core source rules"
fi
exit "$status"
