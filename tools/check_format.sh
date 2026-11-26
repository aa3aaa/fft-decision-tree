#!/bin/sh
# Check that every tracked C and C++ file matches .clang-format. CI pins clang-format 21.1.8, the
# version Homebrew LLVM ships on the development Mac; other versions may format differently.
set -eu
cd "$(git rev-parse --show-toplevel)"
CLANG_FORMAT=${CLANG_FORMAT:-clang-format}
"$CLANG_FORMAT" --version
if ! "$CLANG_FORMAT" --version | grep -q ' 21\.1\.8'; then
    echo "warning: not clang-format 21.1.8; CI's result may differ" >&2
fi
files=$(git ls-files --cached '*.c' '*.h' '*.cpp' '*.hpp')
if [ -z "$files" ]; then
    echo "no C or C++ files tracked" >&2
    exit 1
fi
# shellcheck disable=SC2086 # file names in this repository have no spaces
"$CLANG_FORMAT" --dry-run --Werror $files
echo "ok   format"
