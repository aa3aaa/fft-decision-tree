#!/bin/sh
# Step 3 of the model freeze (docs/prereg.md section 2): each headline binary is built twice, from
# clean trees in different directories, and both builds must give the same SHA-256. The builds may
# embed neither the commit nor the build path.
#
# For one commit, this extracts the commit's tree twice (git archive) under OUT, in directories
# whose paths differ in length, configures each with one preset without the tests (so nothing is
# downloaded), and builds the named targets. It then prints, per binary and copy, its SHA-256,
# Apple clang's version line and the SDK version, which builds.tsv records. It fails if a binary's
# two copies differ, or if either holds its own tree's path or the commit's id.
#
# builds.tsv's "build" is the headline build, 1 or 2 (docs/prereg.md section 3, Seeds and builds),
# not the copy: each is checked on its own, by its preset. PRESET picks it; the default, release
# (Apple clang, Release, -mcpu=apple-m4), is build 1, and release-b2 is build 2.
# tools/compare_builds.py checks that the two differ as section 3 says and in nothing else.
#
# It builds; it runs and times nothing. macOS only (the release preset needs Apple clang).
#
# Usage: [PRESET=name] tools/check_builds.sh COMMIT OUT TARGET...
#   OUT must not exist yet; it is left in place, with both trees and their build logs.
set -eu
LC_ALL=C
export LC_ALL

if [ "$#" -lt 3 ]; then
    echo "usage: tools/check_builds.sh COMMIT OUT TARGET..." >&2
    exit 2
fi
commit=$(git rev-parse --verify "$1^{commit}") || {
    echo "check_builds.sh: $1 is not a commit" >&2
    exit 2
}
out=$2
shift 2
if [ -e "$out" ]; then
    echo "check_builds.sh: $out exists; it is never reused" >&2
    exit 2
fi
mkdir -p "$out"
out=$(cd "$out" && pwd -P)
root=$(git rev-parse --show-toplevel)

preset=${PRESET:-release}
clang_version=$(/usr/bin/clang --version | head -n 1)
sdk_version=$(xcrun --show-sdk-version)

n=0
for tree in "$out/1" "$out/build-two-in-a-longer-directory"; do
    n=$((n + 1))
    mkdir "$tree"
    git -C "$root" archive --format=tar "$commit" | tar -x -C "$tree"
    if ! (cd "$tree" && cmake --preset "$preset" -DFCP_BUILD_TESTS=OFF >"$out/configure-$n.txt" 2>&1); then
        echo "check_builds.sh: copy $n: configure failed (see $out/configure-$n.txt)" >&2
        exit 1
    fi
    if ! (cd "$tree" && cmake --build "build/$preset" -j2 --target "$@" >"$out/build-$n.txt" 2>&1); then
        echo "check_builds.sh: copy $n: the build failed (see $out/build-$n.txt)" >&2
        exit 1
    fi
done

status=0
printf 'binary\tpreset\tcopy\tsha256\tclang\tsdk\n'
for target in "$@"; do
    first=""
    n=0
    for tree in "$out/1" "$out/build-two-in-a-longer-directory"; do
        n=$((n + 1))
        bin=$(find "$tree/build/$preset" -type f -name "$target" -perm -u+x ! -path '*/CMakeFiles/*' | head -n 1)
        if [ -z "$bin" ]; then
            echo "check_builds.sh: copy $n has no executable $target" >&2
            status=1
            continue
        fi
        sum=$(shasum -a 256 "$bin" | cut -c 1-64)
        printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$target" "$preset" "$n" "$sum" "$clang_version" "$sdk_version"
        if grep -q -F -e "$tree" "$bin" || grep -q -F -e "$commit" "$bin"; then
            echo "check_builds.sh: copy $n of $target holds its tree's path or the commit's id" >&2
            status=1
        fi
        if [ -z "$first" ]; then
            first=$sum
        elif [ "$sum" != "$first" ]; then
            echo "check_builds.sh: the two copies of $target differ" >&2
            status=1
        fi
    done
done
exit "$status"
