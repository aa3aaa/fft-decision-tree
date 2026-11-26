#!/bin/sh
# Keep the group report and anything identifying its other authors out of this repository
# (docs/plan.md section 10).
#
# Usage:
#   tools/check_provenance.sh               the index (what the next commit holds) and the
#                                           identity the next commit will use (pre-commit hook)
#   tools/check_provenance.sh --history     also every object reachable from any ref: every blob
#                                           any commit ever held, paths (merges included), commit
#                                           messages, identities and tags (CI, with a full clone)
#   tools/check_provenance.sh --message F   a commit message file (commit-msg hook)
#
# Fails on:
#   - document files by name (.tex .pdf .doc .docx .odt .rtf .pages .key .epub .ps), including
#     .pages packages, which are directories;
#   - any file whose first bytes are a document, archive or image signature (PDF, PostScript, ZIP
#     and the formats built on it, OLE, RTF, gzip, xz, 7z, bzip2, zstd, PNG, JPEG, GIF, TIFF),
#     whatever its name or directory;
#   - binary files (any NUL byte) outside fuzz/corpus/, core_tests/golden/ and results/fixture/;
#   - anything shaped like a student ID (z + 7 digits) or a course code, in file contents (binary
#     contents are scanned with NUL bytes removed, so UTF-16 text is read too), file paths,
#     commit messages, author and committer names and emails, and tags.
# The signature list and the patterns are a best-effort net, not a proof; the go-public gate in
# docs/plan.md section 10 is a human review. The script prints file names and commit or object
# hashes only, never the matching text.
set -eu

doc_re='(^|/)[^/]*\.(tex|pdf|docx?|odt|rtf|pages|key|epub|ps)(/|$)'
id_re='(^|[^[:alnum:]])z[0-9]{7}([^[:alnum:]]|$)'
course_re='(^|[^[:alnum:]])comp[^[:alnum:]]{0,3}[0-9]{4}([^[:alnum:]]|$)'
any_re="$id_re|$course_re"
binary_ok_re='^(fuzz/corpus|core_tests/golden|results/fixture)/'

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
    # Everything git may store is checked, comment lines included (which lines git strips depends
    # on core.commentChar and commit.cleanup, so stripping any here could only hide something).
    # The one cut is git's scissors line, below which `commit -v` puts the diff; git drops it
    # unless commit.cleanup keeps the message verbatim.
    cleanup=$(git config commit.cleanup 2>/dev/null || true)
    case $cleanup in
    verbatim | whitespace) body=$(cat "$msgfile") ;;
    *) body=$(sed '/^. -\{24\} >8 -\{24\}$/,$d' "$msgfile") ;;
    esac
    if printf '%s\n' "$body" | grep -q -i -E "$any_re"; then
        report "the commit message contains something shaped like a student ID or a course code"
    fi
    [ "$status" -eq 0 ] && echo "ok   provenance (commit message)"
    exit "$status"
fi

cd "$(git rev-parse --show-toplevel)"
tmp=$(mktemp "${TMPDIR:-/tmp}/fcp-prov.XXXXXX")
trap 'rm -f "$tmp"' EXIT INT TERM

# bad_magic <hex of the first 8 bytes>: a document, archive or image signature.
bad_magic() {
    case $1 in
    25504446* | 25215053* | 504b0[357]0[468]* | d0cf11e0* | 7b5c7274* | 1f8b* | fd377a585a00* | \
        377abcaf271c* | 425a683[1-9]* | 28b52ffd* | 89504e47* | ffd8ff* | 47494638* | 49492a00* | \
        4d4d002a*)
        return 0
        ;;
    esac
    return 1
}
# scan_blob <what> <path>: the blob is in $tmp. Prints one line per problem.
scan_blob() {
    magic=$(od -An -N8 -tx1 "$tmp" | tr -d ' \n')
    bad_magic "$magic" && echo "$1 (document, archive or image signature)"
    nuls=$(tr -d -c '\000' <"$tmp" | wc -c | tr -d ' ')
    if [ "$nuls" -gt 0 ]; then
        printf '%s\n' "$2" | grep -q -E "$binary_ok_re" || echo "$1 (binary outside the allowed directories)"
        tr -d '\000' <"$tmp" | grep -a -q -i -E "$any_re" && echo "$1 (a student-ID-shaped string or a course code)"
    fi
    return 0
}
# grep_index <regex>: indexed files whose text matches; exits the script on a git grep error.
grep_index() {
    rc=0
    out=$(git -c core.quotePath=false grep --cached -a -l -i -E "$1" -- . 2>&1) || rc=$?
    case $rc in
    0) printf '%s\n' "$out" ;;
    1) ;;
    *)
        echo "provenance: git grep failed (rc=$rc): $out" >&2
        exit 2
        ;;
    esac
}

# ---- The index ------------------------------------------------------------------
# NUL-separated, so no file name is C-quoted (a quote or backslash in a name would hide its suffix).
paths=$(git ls-files -z --cached | tr '\0' '\n')
docs=$(printf '%s\n' "$paths" | grep -i -E "$doc_re" || true)
[ -n "$docs" ] && report "document files may not be committed:" "$docs"
n=$(printf '%s\n' "$paths" | grep -c -i -E "$any_re" || true)
[ "$n" -gt 0 ] && report "$n file name(s) shaped like a student ID or a course code (git ls-files | grep to find them)"
# Text contents: -a reads every file as text, whatever its attributes (a -diff or binary attribute
# would otherwise make git grep skip it).
hits=$(grep_index "$any_re")
[ -n "$hits" ] && report "a student-ID-shaped string or a course code in:" "$hits"
# Every file's signature, and binary files' contents with NULs removed.
bad=$(printf '%s\n' "$paths" | while IFS= read -r f; do
    [ -n "$f" ] || continue
    git cat-file blob ":$f" >"$tmp" 2>/dev/null || continue # a gitlink (submodule) has no blob
    scan_blob "$f" "$f"
done)
[ -n "$bad" ] && report "files the repository may not hold:" "$bad"

# ---- Commit identities: the next commit's, and every commit already made ---------------
log_all=""
[ "$mode" = history ] && log_all=--all
idents=$({
    git var GIT_AUTHOR_IDENT 2>/dev/null || true
    git var GIT_COMMITTER_IDENT 2>/dev/null || true
    # shellcheck disable=SC2086 # empty or one word
    git log $log_all --format='%an <%ae>%n%cn <%ce>' 2>/dev/null || true
} | sort -u)
if printf '%s\n' "$idents" | grep -q -i -E "$any_re"; then
    report "a commit author or committer identity contains a student ID or a course code; set this repository's user.email to the GitHub noreply address"
fi

# ---- History (CI) -------------------------------------------------------------------
if [ "$mode" = history ] && git rev-parse -q --verify HEAD >/dev/null; then
    if [ "$(git rev-parse --is-shallow-repository)" = true ]; then
        report "shallow clone: history cannot be checked (CI needs actions/checkout with fetch-depth: 0)"
    fi
    # Paths every commit touched, merges included (-m diffs a merge against each parent).
    hist_paths=$(git log --all -m --format= --name-only -z | tr '\0' '\n' | sort -u)
    hist_docs=$(printf '%s\n' "$hist_paths" | grep -i -E "$doc_re" || true)
    [ -n "$hist_docs" ] && report "document files in history:" "$hist_docs"
    n=$(printf '%s\n' "$hist_paths" | grep -c -i -E "$any_re" || true)
    [ "$n" -gt 0 ] && report "$n file name(s) in history shaped like a student ID or a course code"
    # Every blob reachable from any ref, once each, with one path it was seen at.
    blobs=$(git rev-list --objects --all |
        git cat-file --batch-check='%(objecttype) %(objectname) %(rest)' |
        awk '$1 == "blob" { sub(/^blob /, ""); print }')
    bad=$(printf '%s\n' "$blobs" | while IFS=' ' read -r sha path; do
        [ -n "$sha" ] || continue
        git cat-file blob "$sha" >"$tmp"
        scan_blob "$sha ${path:-?}" "${path:-}"
        tr -d '\000' <"$tmp" | grep -a -q -i -E "$any_re" &&
            echo "$sha ${path:-?} (a student-ID-shaped string or a course code)"
        true
    done | sort -u)
    [ -n "$bad" ] && report "blobs in history the repository may not hold (blob path):" "$bad"
    msgs=$(git log --all -i -E --grep="$id_re" --grep="$course_re" --format=%h || true)
    [ -n "$msgs" ] && report "a student-ID-shaped string or a course code in the message of:" "$msgs"
    # Annotated tags carry their own tagger and message.
    tags=$(git for-each-ref refs/tags --format='%(objecttype) %(refname:short)' |
        awk '$1 == "tag" { print $2 }' | while IFS= read -r t; do
        git cat-file tag "refs/tags/$t" | tr -d '\000' | grep -a -q -i -E "$any_re" && echo "$t"
        true
    done)
    [ -n "$tags" ] && report "a student-ID-shaped string or a course code in the tag(s):" "$tags"
fi

if [ "$status" -eq 0 ]; then
    echo "ok   provenance ($mode)"
fi
exit "$status"
