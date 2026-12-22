#!/bin/sh
# Whether a push needs all of CI. docs/prereg.md section 2: pushes that change only results/raw/,
# results/eval/ or docs/prereg-provenance.md run only the diff check (check_frozen.sh) and the
# provenance check. This prints one line for the step's output, results_only=true or
# results_only=false, and says why on stderr.
#
# What counts as the push's change:
#   - on main, from the commit that main was at before it;
#   - on any other branch, the whole branch since it left main. The last push alone would not do: a
#     push of results after a push of code cancels the code's run, and the skipped jobs of its own
#     run would let the code merge untested.
#
# Whenever it cannot tell, the answer is false, and all of CI runs. It needs the full history.
#
# Usage: tools/ci_scope.sh EVENT REF BEFORE SHA
#   github.event_name, github.ref, github.event.before (may be empty) and github.sha
set -eu
if [ $# -ne 4 ]; then
    echo "usage: tools/ci_scope.sh EVENT REF BEFORE SHA" >&2
    exit 2
fi
event=$1 ref=$2 before=$3 sha=$4
cd "$(git rev-parse --show-toplevel)"

all() {
    echo "results_only=false"
    echo "ci_scope.sh: all of CI runs: $1" >&2
    exit 0
}

[ "$event" = push ] || all "the event is $event"
if [ "$ref" = refs/heads/main ]; then
    git merge-base --is-ancestor "$before" "$sha" 2>/dev/null ||
        all "main's commit before the push is not known, or not behind this one"
    base=$before
else
    base=$(git merge-base refs/remotes/origin/main "$sha" 2>/dev/null) ||
        all "the branch has no commit in common with main"
fi

# git diff --quiet: 0 no difference, 1 a difference, more an error.
if git diff --quiet --no-ext-diff "$base" "$sha" --; then all "nothing changed"; fi
if git diff --quiet --no-ext-diff "$base" "$sha" -- . ':(exclude)results/raw/' \
    ':(exclude)results/eval/' ':(exclude)docs/prereg-provenance.md'; then
    echo "results_only=true"
    echo "ci_scope.sh: only results and provenance rows changed since $base" >&2
else
    all "other files changed since $base"
fi
