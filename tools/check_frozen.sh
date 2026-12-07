#!/bin/sh
# The model freeze (docs/prereg.md section 2): from the tag model-v1 until the tag freeze-end, every
# path that model-v1 froze stays as the tag has it. This runs the prereg's own check,
#     git diff --quiet model-v1 -- <the paths below>
# on the working tree, so a staged or an uncommitted change to a tracked file counts. Before
# model-v1 exists, and once freeze-end does, there is nothing to check, and it says which.
#
# It needs the tags, so a shallow clone fails rather than passing. CI's lint job clones the whole
# history, which fetches the tags.
#
# Usage: tools/check_frozen.sh
set -eu
cd "$(git rev-parse --show-toplevel)"
LC_ALL=C
export LC_ALL

# docs/prereg.md section 2's list, word for word; tools/selftest.sh holds the two equal.
paths="CMakeLists.txt CMakePresets.json core include ref planner model bench analysis tools/gen_codelets.py results/prereg"

if [ "$(git rev-parse --is-shallow-repository)" != false ]; then
    echo "check_frozen.sh: a shallow clone may lack the tags model-v1 and freeze-end" >&2
    exit 1
fi
if ! git rev-parse -q --verify 'refs/tags/model-v1^{commit}' >/dev/null; then
    echo "ok   frozen paths (there is no model-v1 tag yet)"
    exit 0
fi
if git rev-parse -q --verify 'refs/tags/freeze-end^{commit}' >/dev/null; then
    echo "ok   frozen paths (freeze-end is tagged, so the freeze is over)"
    exit 0
fi
# shellcheck disable=SC2086 # one word per path; none has a space
if ! git diff --quiet 'refs/tags/model-v1^{commit}' -- $paths; then
    echo "check_frozen.sh: frozen paths differ from model-v1:" >&2
    # shellcheck disable=SC2086
    git diff --stat 'refs/tags/model-v1^{commit}' -- $paths >&2
    exit 1
fi
echo "ok   frozen paths (as model-v1 has them)"
