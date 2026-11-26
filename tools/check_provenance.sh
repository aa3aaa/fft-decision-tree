#!/bin/sh
# Keep the group report and anything identifying the other authors out of this repository
# (docs/plan.md section 10). Scans the git index, so it checks exactly what the next commit holds.
# Fails on:
#   - document files (.tex, .pdf, .doc, .docx, .odt, .pages), which is how the report exists;
#   - anything shaped like a student ID (z + 7 digits), in files or in commit author and
#     committer emails;
#   - course codes, until the go-public gate allows naming the course.
# It prints file names only, never the matching text.
set -eu
cd "$(git rev-parse --show-toplevel)"
status=0

docs=$(git ls-files --cached | grep -Ei '\.(tex|pdf|docx?|odt|pages)$' || true)
if [ -n "$docs" ]; then
    echo "provenance: document files may not be committed:"
    echo "$docs" | sed 's/^/  /'
    status=1
fi

check() {
    what=$1
    pattern=$2
    files=$(git grep --cached -I -l -i -E "$pattern" -- . || true)
    if [ -n "$files" ]; then
        echo "provenance: $what in:"
        echo "$files" | sed 's/^/  /'
        status=1
    fi
}
check "something shaped like a student ID" '(^|[^[:alnum:]])z[0-9]{7}([^[:alnum:]]|$)'
check "a course code" '(^|[^[:alnum:]])comp ?[0-9]{4}([^[:alnum:]]|$)'

# Commit metadata: the identity the next commit will use, and every commit already made.
idents=$({
    git var GIT_AUTHOR_IDENT 2>/dev/null || true
    git var GIT_COMMITTER_IDENT 2>/dev/null || true
    git log --format='%ae%n%ce' 2>/dev/null || true
} | sort -u)
if printf '%s\n' "$idents" | grep -q -i -E '(^|[^[:alnum:]])z[0-9]{7}([^[:alnum:]]|$)'; then
    echo "provenance: a commit author or committer email looks like a student ID;"
    echo "  set this repository's user.email to the GitHub noreply address"
    status=1
fi

if [ "$status" -eq 0 ]; then
    echo "ok   provenance"
fi
exit "$status"
