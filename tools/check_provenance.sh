#!/bin/sh
# Keep the group report and anything identifying its other authors out of this repository
# (docs/plan.md section 10).
#
# Usage:
#   tools/check_provenance.sh               the index (what the next commit holds) and the
#                                           identity the next commit will use (pre-commit hook)
#   tools/check_provenance.sh --history     also every object reachable from any ref: every blob
#                                           any commit ever held, paths (merges included), commit
#                                           messages, identities and annotated tags (CI, with a
#                                           full clone that has fetched every ref)
#   tools/check_provenance.sh --message F   a commit message file (commit-msg hook)
#
# Fails on:
#   - document files by name (.tex .pdf .doc .docx .odt .rtf .pages .key .epub .ps), including
#     .pages packages, which are directories;
#   - any file whose first bytes are a document, archive or image signature (PDF, PostScript, ZIP
#     and the formats built on it, OLE, RTF, gzip, xz, 7z, bzip2, zstd, PNG, JPEG, GIF, TIFF),
#     whatever its name or directory;
#   - binary files (any NUL byte) outside fuzz/corpus/, core_tests/golden/ and results/fixture/;
#   - anything shaped like a student ID (z + 7 digits) or a course code, in file contents (every
#     blob, symlinks included, read with NUL bytes removed so UTF-16 text is read too), file paths,
#     commit messages (every line, comments included: which lines git keeps depends on options
#     the hook cannot see), author and committer names and emails, and annotated tags;
#   - file names containing a newline, and any git command that fails (the check fails closed).
# The signature list and the patterns are a best-effort net, not a proof (docs/known-gaps.md);
# the go-public gate in docs/plan.md section 10 is a human review. The script prints file names
# and object hashes only, never the matching text; a name that itself matches is withheld.
set -eu
# Bytes, not characters: in a UTF-8 locale macOS tr and grep stop at the first invalid byte.
LC_ALL=C
export LC_ALL
# Check the objects that git push sends, not local replacements of them.
GIT_NO_REPLACE_OBJECTS=1
export GIT_NO_REPLACE_OBJECTS

doc_re='(^|/)[^/]*\.(tex|pdf|docx?|odt|rtf|pages|key|epub|ps)(/|$)'
id_re='(^|[^[:alnum:]])z[0-9]{7}([^[:alnum:]]|$)'
# No right-hand boundary: a term or assessment suffix often follows the code directly.
course_re='(^|[^[:alnum:]])comp[^[:alnum:]]{0,3}[0-9]{4}'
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
# withhold <lines>: print each line, except one that itself matches the patterns.
withhold() {
    printf '%s\n' "$1" | while IFS= read -r l; do
        if printf '%s\n' "$l" | grep -q -i -E "$any_re"; then
            echo "(a name withheld: it matches the patterns itself)"
        else
            printf '%s\n' "$l"
        fi
    done
}
report() { # report <what> [list]
    echo "provenance: $1"
    if [ -n "${2:-}" ]; then
        withhold "$2" | sed 's/^/  /'
    fi
    status=1
}
fatal() {
    echo "provenance: $1; nothing was checked past this point" >&2
    exit 2
}

if [ "$mode" = message ]; then
    if grep -q -a -i -E "$any_re" "$msgfile"; then
        report "the commit message contains something shaped like a student ID or a course code"
    fi
    [ "$status" -eq 0 ] && echo "ok   provenance (commit message)"
    exit "$status"
fi

cd "$(git rev-parse --show-toplevel)"
tmpd=$(mktemp -d "${TMPDIR:-/tmp}/fcp-prov.XXXXXX")
trap 'rm -rf "$tmpd"' EXIT INT TERM
blob=$tmpd/blob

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
# scan_blob <label> <path>: the blob is in $blob. Prints one line per problem.
scan_blob() {
    magic=$(od -An -N8 -tx1 "$blob" | tr -d ' \n')
    bad_magic "$magic" && echo "$1 (document, archive or image signature)"
    nuls=$(tr -d -c '\000' <"$blob" | wc -c | tr -d ' ')
    if [ "$nuls" -gt 0 ] && ! printf '%s\n' "$2" | grep -q -E "$binary_ok_re"; then
        echo "$1 (binary outside the allowed directories)"
    fi
    if tr -d '\000' <"$blob" | grep -a -q -i -E "$any_re"; then
        echo "$1 (a student-ID-shaped string or a course code)"
    fi
    return 0
}
# in_parts <file> <function>: the function reads the file's lines from its standard input, in 4
# parts at the same time, each with a $blob of its own. A part that fails ends the script.
in_parts() {
    awk -v base="$tmpd/part" 'BEGIN { for (i = 0; i < 4; i++) printf "" >(base i) }
        { print >(base (NR % 4)) }' "$1" || fatal "splitting a list failed"
    parts=$(cat "$tmpd/part0" "$tmpd/part1" "$tmpd/part2" "$tmpd/part3" | wc -l)
    [ "$parts" -eq "$(wc -l <"$1")" ] || fatal "splitting a list lost a line"
    pids=
    for i in 0 1 2 3; do
        (
            blob=$tmpd/blob$i
            "$2" <"$tmpd/part$i" >"$tmpd/found$i"
        ) &
        pids="$pids $!"
    done
    failed=0
    for pid in $pids; do
        wait "$pid" || failed=1
    done
    [ "$failed" -eq 0 ] || fatal "scanning a part of the files failed"
    cat "$tmpd/found0" "$tmpd/found1" "$tmpd/found2" "$tmpd/found3"
}

# ---- The index ------------------------------------------------------------------
# "mode object stage<TAB>path" per entry, NUL-terminated, so no name is C-quoted. A name with a
# newline splits into a line that does not start with an entry header.
tab=$(printf '\t')
entry_re="^[0-7]{6} [0-9a-f]{40,64} [0-3]$tab"
git ls-files -s -z >"$tmpd/index.z" || fatal "git ls-files failed"
tr '\0' '\n' <"$tmpd/index.z" >"$tmpd/index"
odd=$(grep -c -v -E "$entry_re" "$tmpd/index" || true)
[ "$odd" -gt 0 ] && report "file names may not contain a newline ($odd line(s) of the index are continuations)"
grep -E "$entry_re" "$tmpd/index" >"$tmpd/entries" || true
paths=$(cut -f2- "$tmpd/entries")
docs=$(printf '%s\n' "$paths" | grep -i -E "$doc_re" || true)
[ -n "$docs" ] && report "document files may not be committed:" "$docs"
n=$(printf '%s\n' "$paths" | grep -c -i -E "$any_re" || true)
[ "$n" -gt 0 ] && report "$n file name(s) shaped like a student ID or a course code (git ls-files | grep to find them)"
# Every entry's blob by object name (a name such as "1:x" would otherwise be read as a stage).
scan_entries() {
    while IFS="$tab" read -r head path; do
        set -- $head
        [ "$1" = 160000 ] && continue # a gitlink (submodule) has no blob here
        git cat-file blob "$2" >"$blob" || {
            echo "$path (git cannot read its blob)"
            continue
        }
        scan_blob "$path" "$path"
    done
}
bad=$(in_parts "$tmpd/entries" scan_entries)
[ -n "$bad" ] && report "files the repository may not hold:" "$bad"

# ---- Commit identities: the next commit's, and every commit already made ---------------
{
    git var GIT_AUTHOR_IDENT 2>/dev/null || true
    git var GIT_COMMITTER_IDENT 2>/dev/null || true
} >"$tmpd/idents"
if [ "$mode" = history ]; then
    if [ -n "$(git for-each-ref --count=1 --format=x)" ]; then
        git log --all --format='%an <%ae>%n%cn <%ce>' >>"$tmpd/idents" || fatal "git log failed"
    fi
else
    git log --format='%an <%ae>%n%cn <%ce>' >>"$tmpd/idents" 2>/dev/null || true # unborn HEAD
fi
if grep -q -a -i -E "$any_re" "$tmpd/idents"; then
    report "a commit author or committer identity contains a student ID or a course code; set this repository's user.email to the GitHub noreply address"
fi

# ---- History (CI) -------------------------------------------------------------------
if [ "$mode" = history ]; then
    git for-each-ref --format='%(refname)' >"$tmpd/refs" || fatal "git for-each-ref failed"
fi
if [ "$mode" = history ] && [ -s "$tmpd/refs" ]; then
    if [ "$(git rev-parse --is-shallow-repository)" = true ]; then
        report "shallow clone: history cannot be checked (CI needs actions/checkout with fetch-depth: 0)"
    fi
    # Paths every commit touched, merges included (-m diffs a merge against each parent).
    git log --all -m --format= --name-only -z >"$tmpd/hist.z" || fatal "git log failed"
    hist_paths=$(tr '\0' '\n' <"$tmpd/hist.z" | sort -u)
    hist_docs=$(printf '%s\n' "$hist_paths" | grep -i -E "$doc_re" || true)
    [ -n "$hist_docs" ] && report "document files in history:" "$hist_docs"
    n=$(printf '%s\n' "$hist_paths" | grep -c -i -E "$any_re" || true)
    [ "$n" -gt 0 ] && report "$n file name(s) in history shaped like a student ID or a course code"
    # Every blob reachable from any ref, once each, with one path it was seen at.
    git rev-list --objects --all >"$tmpd/objects" || fatal "git rev-list failed (missing objects?)"
    git cat-file --batch-check='%(objecttype) %(objectname) %(rest)' <"$tmpd/objects" >"$tmpd/types" ||
        fatal "git cat-file failed"
    if grep -q ' missing$' "$tmpd/types"; then
        fatal "objects are missing (a partial clone?)"
    fi
    awk '$1 == "blob" { sub(/^blob /, ""); print }' "$tmpd/types" >"$tmpd/blobs"
    scan_history() {
        while IFS=' ' read -r sha path; do
            git cat-file blob "$sha" >"$blob" || {
                echo "$sha (git cannot read this blob)"
                continue
            }
            scan_blob "$sha ${path:-?}" "${path:-}"
        done
    }
    in_parts "$tmpd/blobs" scan_history >"$tmpd/found"
    bad=$(sort -u "$tmpd/found")
    [ -n "$bad" ] && report "blobs in history the repository may not hold (blob path):" "$bad"
    msgs=$(git log --all -i -E --grep="$id_re" --grep="$course_re" --format=%h) || fatal "git log failed"
    [ -n "$msgs" ] && report "a student-ID-shaped string or a course code in the message of:" "$msgs"
    # Annotated tags carry their own tagger and message. Full ref names: a tag that shares its
    # name with a branch is ambiguous in short form.
    tags=$(git for-each-ref refs/tags --format='%(objecttype) %(refname)' | awk '$1 == "tag" { print $2 }')
    bad=$(printf '%s\n' "$tags" | while IFS= read -r t; do
        [ -n "$t" ] || continue
        git cat-file tag "$t" >"$blob" || {
            echo "$t (git cannot read this tag)"
            continue
        }
        tr -d '\000' <"$blob" | grep -a -q -i -E "$any_re" && echo "$t"
        true
    done)
    [ -n "$bad" ] && report "a student-ID-shaped string or a course code in the tag(s):" "$bad"
fi

if [ "$status" -eq 0 ]; then
    echo "ok   provenance ($mode)"
fi
exit "$status"
