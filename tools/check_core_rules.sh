#!/bin/sh
# Source rules for the trusted core (core/ and include/fcp/), as a fast, line-numbered check that
# needs no build. The guarantees themselves are the compiler and the archive check:
#   - core_config.h is force-included into every core file, and its `#pragma clang poison` lines
#     make any use of a forbidden identifier a compile error;
#   - -nostdlibinc leaves only the compiler's freestanding headers reachable;
#   - tools/check_freestanding.sh checks the built archive's symbols and sections.
# This script reads the forbidden identifiers from those same pragma lines, so the two lists
# cannot drift apart, and adds:
#   - system headers only from C17's freestanding set, plus <ptrcheck.h>;
#   - quoted includes must name a file in core/ or include/ (a quoted "math.h" would otherwise
#     fall back to the system header), and no #include_next or computed #include;
#   - no #pragma or _Pragma outside core_config.h, except #pragma once: a file could otherwise
#     switch FP contraction or fast-math back on (STDC FP_CONTRACT, clang fp, float_control),
#     pop the poison list's effect with clang attribute push, or change optimisation per function;
#   - core_config.h's own code is checked too (the poison pragmas guard only what follows them).
set -eu
cd "$(dirname "$0")/.."

allowed_headers='float.h iso646.h limits.h stdalign.h stdarg.h stdbool.h stddef.h stdint.h stdnoreturn.h ptrcheck.h'
config=core/core_config.h

forbidden=$(sed -n 's/^[[:space:]]*#[[:space:]]*pragma[[:space:]]*clang[[:space:]]*poison[[:space:]]*//p' "$config" |
    tr -s ' \t' '\n\n' | grep -v '^$' | sort -u | paste -s -d '|' -)
if [ -z "$forbidden" ]; then
    echo "core rules: no '#pragma clang poison' list found in $config" >&2
    exit 2
fi

status=0
for f in $(find core include/fcp -type f \( -name '*.c' -o -name '*.h' \) | sort); do
    # System includes.
    for h in $(sed -n 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*<\([^>]*\)>.*/\1/p' "$f"); do
        case " $allowed_headers " in
        *" $h "*) ;;
        *)
            echo "$f: includes <$h>, which is not in the core's freestanding allowlist"
            status=1
            ;;
        esac
    done
    # Quoted includes must be project headers.
    for h in $(sed -n 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*"\([^"]*\)".*/\1/p' "$f"); do
        if [ ! -f "$(dirname "$f")/$h" ] && [ ! -f "include/$h" ] && [ ! -f "core/$h" ]; then
            echo "$f: includes \"$h\", which is not a header under core/ or include/"
            status=1
        fi
    done
    if grep -n -E '^[[:space:]]*#[[:space:]]*include(_next|[[:space:]]*[^[:space:]<"])' "$f" >/dev/null; then
        echo "$f: uses #include_next or a computed #include"
        status=1
    fi
    if [ "$f" != "$config" ] &&
        grep -n -E '(^[[:space:]]*#[[:space:]]*pragma|_Pragma[[:space:]]*\()' "$f" |
        grep -v -E '^[0-9]+:[[:space:]]*#[[:space:]]*pragma[[:space:]]+once[[:space:]]*$' >/dev/null; then
        echo "$f: uses #pragma or _Pragma, which only core/core_config.h may (#pragma once excepted)"
        status=1
    fi
    # Forbidden identifiers anywhere in code, with comments, string and character literals stripped.
    hits=$(awk '
        {
            line = $0; out = ""
            while (length(line) > 0) {
                if (inblock) {
                    i = index(line, "*/")
                    if (i == 0) { line = ""; break }
                    line = substr(line, i + 2); inblock = 0; continue
                }
                c2 = substr(line, 1, 2); c1 = substr(line, 1, 1)
                if (c2 == "/*") { inblock = 1; line = substr(line, 3); continue }
                if (c2 == "//") break
                if (c1 == "\"" || c1 == "\047") {
                    rest = substr(line, 2)
                    re = (c1 == "\"") ? "^([^\"\\\\]|\\\\.)*\"" : "^([^\047\\\\]|\\\\.)*\047"
                    if (match(rest, re)) line = substr(rest, RLENGTH + 1)
                    else line = ""
                    out = out c1 c1; continue
                }
                out = out c1; line = substr(line, 2)
            }
            print FNR ":" out
        }' "$f" | grep -v -E '^[0-9]+:[[:space:]]*#[[:space:]]*pragma[[:space:]]+clang[[:space:]]+poison[[:space:]]' |
        grep -E "^[0-9]+:(.*[^A-Za-z0-9_])?($forbidden)([^A-Za-z0-9_].*)?$" || true)
    if [ -n "$hits" ]; then
        echo "$hits" | sed "s|^|$f:|; s|\$|   <- poisoned identifier (core_config.h)|"
        status=1
    fi
done
if [ "$status" -eq 0 ]; then
    echo "ok   core source rules"
fi
exit "$status"
