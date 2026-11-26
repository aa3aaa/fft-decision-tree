#!/bin/sh
# Keep the group report and anything identifying its other authors out of this repository
# (docs/plan.md section 10).
#
# Usage:
#   tools/check_provenance.sh               the index (what the next commit holds) and the
#                                           identity the next commit will use (pre-commit hook)
#   tools/check_provenance.sh --history     also every commit on every ref: paths, contents,
#                                           messages and identities (CI, with a full clone)
#   tools/check_provenance.sh --message F   a commit message file (commit-msg hook)
#
# Fails on:
#   - document files (.tex .pdf .doc .docx .odt .rtf .pages .key .epub .ps), including .pages
#     packages, which are directories;
#   - binary files outside fuzz/corpus/: git grep cannot read inside them, so they could hide
#     anything (UTF-16 text included); corpus files may not start with PDF, ZIP, OLE or RTF magic;
#   - anything shaped like a student ID (z + 7 digits) or a course code, in file contents, file
#     paths, commit messages, or author and committer emails.
# It prints file names and commit hashes only, never the matching text.
set -eu

doc_re='(^|/)[^/]*\.(tex|pdf|docx?|odt|rtf|pages|key|epub|ps)(/|$)'
id_re='(^|[^[:alnum:]])z[0-9]{7}([^[:alnum:]]|$)'
course_re='(^|[^[:alnum:]])comp[ _-]?[0-9]{4}([^[:alnum:]]|$)'
any_re="$id_re|$course_re"
corpus_re='^fuzz/corpus/'

mode=index
case ${1:-} in
'') ;;
--history) mode=history ;;
--message)
    mode=message
    msgfile=${2:-}
    [ -f "$msgfile" ] || {
        echo "usage: $0 --message <file>" >&2
        exit 2
    }
    ;;
*)
    echo "usage: $0 [--history | --message <file>]" >&2
    exit 2
    ;;
esac

status=0
report() { # report <what> [list]
    echo "provenance: $1"
    if [ -n "${2:-}" ]; then
        printf '%s\n' "$2" | sed 's/^/  /'
    fi
    status=1
}

if [ "$mode" = message ]; then
    # Comment lines are stripped by git before the message is stored.
    if grep -v '^#' "$msgfile" | grep -q -i -E "$any_re"; then
        report "the commit message contains something shaped like a student ID or a course code"
    fi
    [ "$status" -eq 0 ] && echo "ok   provenance (commit message)"
    exit "$status"
fi

cd "$(git rev-parse --show-toplevel)"
git_q() { git -c core.quotePath=false "$@"; }

# ---- The index ------------------------------------------------------------------
# NUL-separated, so no file name is C-quoted (a quote or backslash in a name would hide its suffix).
paths=$(git ls-files -z --cached | tr '\0' '\n')
docs=$(printf '%s\n' "$paths" | grep -i -E "$doc_re" || true)
[ -n "$docs" ] && report "document files may not be committed:" "$docs"
n=$(printf '%s\n' "$paths" | grep -c -i -E "$any_re" || true)
[ "$n" -gt 0 ] && report "$n file name(s) shaped like a student ID or a course code (git ls-files | grep to find them)"
for re in "$id_re" "$course_re"; do
    files=$(git grep --cached -z -I -l -i -E "$re" -- . | tr '\0' '\n' || true)
    [ -n "$files" ] && report "a student-ID-shaped string or a course code in:" "$files"
done
# Binary files, by git's own test (ls-files --eol says i/-text): git grep cannot see inside them.
bins=$(git ls-files -z --eol --cached | tr '\0' '\n' | awk -F '\t' '$1 ~ /^i\/-text/ { print $2 }')
bad_bins=$(printf '%s\n' "$bins" | while IFS= read -r b; do
    [ -n "$b" ] && [ "$(git cat-file -s ":$b")" -gt 0 ] || continue
    if printf '%s\n' "$b" | grep -q -E "$corpus_re"; then
        magic=$(git cat-file blob ":$b" | head -c 4 | od -An -tx1 | tr -d ' \n')
        case $magic in
        (25504446 | 504b0304 | d0cf11e0 | 7b5c7274) echo "$b (document magic)" ;;
        esac
    else
        echo "$b"
    fi
done)
[ -n "$bad_bins" ] && report "binary files are allowed only under fuzz/corpus/ (and never documents):" "$bad_bins"

# ---- Commit identities: the next commit's, and every commit already made ---------------
log_all=""
[ "$mode" = history ] && log_all=--all
idents=$({
    git var GIT_AUTHOR_IDENT 2>/dev/null || true
    git var GIT_COMMITTER_IDENT 2>/dev/null || true
    git log $log_all --format='%ae%n%ce' 2>/dev/null || true
} | sort -u)
if printf '%s\n' "$idents" | grep -q -i -E "$id_re"; then
    report "a commit author or committer email looks like a student ID; set this repository's user.email to the GitHub noreply address"
fi

# ---- History (CI) -------------------------------------------------------------------
if [ "$mode" = history ] && git rev-parse -q --verify HEAD >/dev/null; then
    if [ "$(git rev-parse --is-shallow-repository)" = true ]; then
        report "shallow clone: history cannot be checked (CI needs actions/checkout with fetch-depth: 0)"
    fi
    revs=$(git rev-list --all)
    hist_paths=$(git log --all --format= --name-only -z | tr '\0' '\n' | sort -u)
    hist_docs=$(printf '%s\n' "$hist_paths" | grep -i -E "$doc_re" || true)
    [ -n "$hist_docs" ] && report "document files in history:" "$hist_docs"
    n=$(printf '%s\n' "$hist_paths" | grep -c -i -E "$any_re" || true)
    [ "$n" -gt 0 ] && report "$n file name(s) in history shaped like a student ID or a course code"
    for re in "$id_re" "$course_re"; do
        # shellcheck disable=SC2086 # one word per revision
        hits=$(git_q grep -I -l -i -E "$re" $revs -- . || true)
        [ -n "$hits" ] && report "a student-ID-shaped string or a course code in (commit:path):" "$hits"
        msgs=$(git log --all -i -E --grep="$re" --format=%h || true)
        [ -n "$msgs" ] && report "a student-ID-shaped string or a course code in the message of:" "$msgs"
    done
    # Every binary file any commit added or changed: --numstat prints "-<TAB>-<TAB>path" for them.
    nonempty=$(git_q log --all --numstat --format='commit %h' | awk -F '\t' '
        /^commit / { c = $0; sub(/^commit /, "", c); next }
        $1 == "-" && $2 == "-" && $3 !~ /^"?fuzz\/corpus\// { print c ":" $3 }' | sort -u)
    [ -n "$nonempty" ] && report "binary files in history outside fuzz/corpus/ (commit:path):" "$nonempty"
fi

if [ "$status" -eq 0 ]; then
    echo "ok   provenance ($mode)"
fi
exit "$status"
