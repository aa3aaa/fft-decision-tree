#!/bin/sh
# Check that the built core archive is freestanding. It may call only memcpy, memset, memmove and
# the stack protector, plus bzero on Darwin (where clang lowers zero fills to bzero even under
# -ffreestanding; XNU provides it). Calls between members of the archive are fine, and weak
# references count as calls. It may hold no writable global state and no constructors: no
# non-empty section that is writable (ELF: the W flag, read with readelf; Mach-O: any section of
# the __DATA or __DATA_DIRTY segment except __const, read with otool), whatever its name, which
# covers .data, .bss, TLS, .init_array and __mod_init_func; .data.rel.ro is allowed (read-only
# after relocation). No common symbols either (they sit in no section).
#
# Usage: tools/check_freestanding.sh <path/to/libfcp_core.a>
# Run it on a non-sanitized, non-LTO build: sanitizers add runtime calls, and LTO bitcode has no
# section table to check (the script refuses it rather than passing it).
set -eu
LC_ALL=C
export LC_ALL

if [ $# -ne 1 ] || [ ! -f "$1" ]; then
    echo "usage: $0 <path/to/libfcp_core.a>" >&2
    exit 2
fi
lib=$1
for tool in nm objdump; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "freestanding: needs $tool" >&2
        exit 2
    }
done

# Mach-O prefixes C symbols with one underscore.
if [ "$(uname -s)" = Darwin ]; then
    strip='s/^_//'
    os_ok=bzero
else
    strip='s/^//'
    os_ok=
fi

# POSIX nm output: "name type [value size]" per symbol, "member:" header lines per archive member.
und_out=$(nm -P -u "$lib") || {
    echo "freestanding: nm cannot read $lib" >&2
    exit 2
}
def_out=$(nm -P -g --defined-only "$lib") || {
    echo "freestanding: nm cannot read $lib" >&2
    exit 2
}
all_out=$(nm -P "$lib") || {
    echo "freestanding: nm cannot read $lib" >&2
    exit 2
}
sections=$(objdump -h "$lib") || {
    echo "freestanding: objdump cannot read $lib" >&2
    exit 2
}
if ! printf '%s\n' "$sections" | awk '$1 ~ /^[0-9]+$/ { n++ } END { exit n == 0 }'; then
    echo "freestanding: $lib has no section table (LLVM bitcode from -flto?); check a non-LTO build" >&2
    exit 2
fi
# Every member must be a native object with its own section table: objdump prints one
# "file format" header per member it can read, and skips LLVM bitcode members, so an archive that
# mixes LTO and native objects would otherwise be checked only in part.
members=$(ar t "$lib" | grep -c -v -e '^__\.SYMDEF' -e '^/' -e '^$' || true)
objects=$(printf '%s\n' "$sections" | grep -c -E ':[[:space:]]+file format ' || true)
if [ "$members" -eq 0 ] || [ "$members" -ne "$objects" ]; then
    echo "freestanding: $lib has $members member(s) but objdump read $objects object(s);" \
        "bitcode or unreadable members cannot be checked" >&2
    exit 2
fi

status=0

# Undefined symbols that no member of the archive defines.
undefined=$(printf '%s\n%s\n%s\n' "$def_out" '@@undefined@@' "$und_out" | awk '
    $0 == "@@undefined@@" { u = 1; next }
    NF >= 2 && !u { def[$1] = 1; next }
    NF >= 2 && u && $2 ~ /^[Uwv]$/ && !($1 in def) { print $1 }' | sed "$strip" | sort -u)
for sym in $undefined; do
    case $sym in
    memcpy | memset | memmove | __stack_chk_fail | __stack_chk_guard) ;;
    *)
        if [ -n "$os_ok" ] && [ "$sym" = "$os_ok" ]; then
            continue
        fi
        echo "freestanding: $lib calls $sym, which the core may not use"
        status=1
        ;;
    esac
done

# Common symbols live in no section of a relocatable object, so only nm can see them.
commons=$(printf '%s\n' "$all_out" | awk 'NF >= 2 && $2 ~ /^[Cc]$/ { print $1 }' | sed "$strip")
if [ -n "$commons" ]; then
    echo "freestanding: $lib has common symbols:" $commons
    status=1
fi

# Writable sections, judged by what they are rather than by their names.
if printf '%s\n' "$sections" | grep -q -E 'file format mach-o'; then
    otool=$(command -v otool || command -v llvm-otool) || {
        echo "freestanding: needs otool to read Mach-O sections" >&2
        exit 2
    }
    table=$("$otool" -l "$lib") || {
        echo "freestanding: otool cannot read $lib" >&2
        exit 2
    }
    # "Section" blocks list sectname, segname, addr, size in that order.
    writable=$(printf '%s\n' "$table" | awk '
        /\(.*\):$/ { member = $0 }
        $1 == "sectname" { sect = $2 }
        $1 == "segname" { seg = $2 }
        $1 == "size" && sect != "" {
            if ((seg == "__DATA" || seg == "__DATA_DIRTY") && sect != "__const" && $2 !~ /^0x0+$/)
                print member " " seg "," sect " (" $2 " bytes)"
            sect = ""
        }')
else
    readelf=$(command -v readelf || command -v llvm-readelf) || {
        echo "freestanding: needs readelf to read ELF section flags" >&2
        exit 2
    }
    table=$("$readelf" -S -W "$lib") || {
        echo "freestanding: readelf cannot read $lib" >&2
        exit 2
    }
    # "[Nr] Name Type Address Off Size ES Flg Lk Inf Al"; Flg is missing when a section has none.
    writable=$(printf '%s\n' "$table" | awk '
        /^File: / { member = $2 }
        /^[[:space:]]*\[[[:space:]]*[0-9]+\]/ {
            line = $0; sub(/^[[:space:]]*\[[[:space:]]*[0-9]+\][[:space:]]*/, "", line)
            n = split(line, f, /[[:space:]]+/)
            if (n != 10) next
            name = f[1]; size = f[5]; flg = f[7]
            if (flg ~ /W/ && flg ~ /A/ && size !~ /^0+$/ && name !~ /^\.data\.rel\.ro/)
                print member " " name " (" size " bytes, hex, flags " flg ")"
        }')
fi
if [ -n "$writable" ]; then
    echo "freestanding: $lib has writable global state:"
    echo "$writable"
    status=1
fi

if [ "$status" -eq 0 ]; then
    echo "ok   $lib is freestanding (undefined: $(echo ${undefined:-none}))"
fi
exit "$status"
