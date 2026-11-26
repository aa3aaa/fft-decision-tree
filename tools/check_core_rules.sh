#!/bin/sh
# Source rules for the trusted core (core/ and include/fcp/). The archive-level check is
# tools/check_freestanding.sh; this one gives a faster, line-numbered failure.
#   - System headers come only from C17's freestanding set, plus <ptrcheck.h>.
#   - No allocation, stdio, process control, setjmp or libm calls, and no plain fma():
#     under -fno-builtin it is a libm call, so codelets use __builtin_fma.
#   - Copies and fills use __builtin_memcpy / __builtin_memset, so every libc dependency is
#     visible at the call site.
set -eu
cd "$(dirname "$0")/.."

allowed_headers='float.h iso646.h limits.h stdalign.h stdarg.h stdbool.h stddef.h stdint.h stdnoreturn.h ptrcheck.h'
forbidden='malloc|calloc|realloc|free|aligned_alloc|alloca|__builtin_alloca|printf|fprintf|sprintf|snprintf|puts|fputs|fwrite|abort|exit|_Exit|setjmp|longjmp|memcpy|memset|memmove|fma|fmaf|fmal|sin|cos|tan|sincos|sqrt|cbrt|exp|exp2|log|log2|log10|pow|hypot|atan|atan2|__builtin_(sin|cos|tan|sincos|exp|exp2|log|log2|log10|pow|hypot|atan|atan2|cbrt)'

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
    # Calls, with comments and string literals stripped first.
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
                if (c1 == "\"") {
                    rest = substr(line, 2)
                    while (match(rest, /^([^"\\]|\\.)*"/)) { line = substr(rest, RLENGTH + 1); rest = ""; break }
                    if (rest != "") line = ""
                    out = out "\"\""; continue
                }
                out = out c1; line = substr(line, 2)
            }
            print FNR ":" out
        }' "$f" | grep -E "^[0-9]+:(.*[^A-Za-z0-9_])?($forbidden)[[:space:]]*\(" || true)
    if [ -n "$hits" ]; then
        echo "$hits" | sed "s|^|$f:|; s|\$|   <- forbidden call in the core|"
        status=1
    fi
done
if [ "$status" -eq 0 ]; then
    echo "ok   core source rules"
fi
exit "$status"
