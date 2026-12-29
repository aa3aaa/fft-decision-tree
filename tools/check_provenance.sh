#!/bin/sh
# Keep the group report and anything identifying its other authors out of this repository
# (docs/plan.md section 10).
#
# Usage:
#   tools/check_provenance.sh               the index (what the next commit holds) and the
#                                           identity the next commit will use (pre-commit hook)
#   tools/check_provenance.sh --history     also every object reachable from any ref: every blob
#                                           any commit ever held, at every path it had there
#                                           (merges included), commits (messages, identities and
#                                           other headers), annotated tags, nested ones too, the
#                                           trees that a tag names, and ref names (CI, with a full
#                                           clone that has fetched every ref)
#   tools/check_provenance.sh --outgoing R  the same for what a push to the remote R would publish
#                                           (pre-push hook, whose standard input it reads): what
#                                           R's remote-tracking refs reach is left out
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
#     the hook cannot see), author and committer names and emails, other commit headers (a merged
#     signed tag's text is one), annotated tags, and branch and tag names;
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
--outgoing)
    mode=outgoing
    remote=${2:-}
    [ -n "$remote" ] || {
        echo "usage: $0 --outgoing <remote>" >&2
        exit 2
    }
    ;;
--message)
    mode=message
    msgfile=${2:-}
    [ -f "$msgfile" ] || {
        echo "usage: $0 --message <file>" >&2
        exit 2
    }
    ;;
*)
    echo "usage: $0 [--history | --outgoing <remote> | --message <file>]" >&2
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
    # Without a NUL there is nothing to remove, and macOS tr takes longer than grep.
    if if [ "$nuls" -gt 0 ]; then
        tr -d '\000' <"$blob" | grep -a -q -i -E "$any_re"
    else
        grep -a -q -i -E "$any_re" "$blob"
    fi; then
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
if [ "$mode" = outgoing ]; then
    : >"$tmpd/index.z" # a push holds commits, not the index
else
    git ls-files -s -z >"$tmpd/index.z" || fatal "git ls-files failed"
fi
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
    while IFS= read -r line; do # whole: read would strip a tab that the path begins or ends with
        path=${line#*"$tab"}
        # shellcheck disable=SC2086 # the header's fields
        set -- ${line%%"$tab"*}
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
: >"$tmpd/idents"
if [ "$mode" != outgoing ]; then
    git var GIT_AUTHOR_IDENT >>"$tmpd/idents" 2>/dev/null || true
    git var GIT_COMMITTER_IDENT >>"$tmpd/idents" 2>/dev/null || true
fi
# In the modes that read history: the refs' names, their objects, and as "$@" the commits to read.
: >"$tmpd/refs"
if [ "$mode" = history ]; then
    git for-each-ref --format='%(refname)' >"$tmpd/refs" || fatal "git for-each-ref failed"
    cp "$tmpd/refs" "$tmpd/tips"
    set -- --all
elif [ "$mode" = outgoing ]; then
    # "local-ref local-object remote-ref remote-object" per line; a deletion's local object is 0.
    awk '$2 !~ /^0+$/' >"$tmpd/pushed" || fatal "reading the refs to push failed"
    awk '{ print $1; print $3 }' "$tmpd/pushed" >"$tmpd/refs"
    awk '{ print $2 }' "$tmpd/pushed" >"$tmpd/tips"
    # shellcheck disable=SC2046 # one word per object
    set -- $(cat "$tmpd/tips") --not --remotes="$remote"
fi
if [ "$mode" != index ]; then
    if [ -s "$tmpd/refs" ]; then
        git log "$@" --format='%an <%ae>%n%cn <%ce>' >>"$tmpd/idents" || fatal "git log failed"
    fi
else
    git log --format='%an <%ae>%n%cn <%ce>' >>"$tmpd/idents" 2>/dev/null || true # unborn HEAD
fi
if grep -q -a -i -E "$any_re" "$tmpd/idents"; then
    report "a commit author or committer identity contains a student ID or a course code; set this repository's user.email to the GitHub noreply address"
fi

# ---- History (CI), or the part of it that a push publishes ------------------------------
if [ -s "$tmpd/refs" ]; then
    if [ "$(git rev-parse --is-shallow-repository)" = true ]; then
        report "shallow clone: history cannot be checked (CI needs actions/checkout with fetch-depth: 0)"
    fi
    n=$(grep -c -i -E "$any_re" "$tmpd/refs" || true)
    [ "$n" -gt 0 ] && report "$n branch or tag name(s) shaped like a student ID or a course code"

    # Every object, once each; most blobs and trees come with one path they were seen at.
    git rev-list --objects "$@" >"$tmpd/objects" || fatal "git rev-list failed (missing objects?)"
    cut -d ' ' -f 1 "$tmpd/objects" >"$tmpd/names"
    git cat-file --batch-check='%(objecttype) %(objectname)' <"$tmpd/names" >"$tmpd/types" ||
        fatal "git cat-file failed"
    if grep -q ' missing$' "$tmpd/types"; then
        fatal "objects are missing (a partial clone?)"
    fi
    awk '$1 == "commit" { print $2 }' "$tmpd/types" >"$tmpd/commits"

    # Every path a blob had: each commit is compared with each of its parents (-m), a root commit
    # with nothing. That gives "<header>NUL<path>NUL" per change: here a line each, with \001 for a
    # newline in a path.
    git diff-tree --stdin -r -m --root --no-commit-id --no-renames -z \
        <"$tmpd/commits" >"$tmpd/hist.z" || fatal "git diff-tree failed"
    tr '\n\000' '\001\n' <"$tmpd/hist.z" >"$tmpd/hist"
    awk -v paths="$tmpd/paths" '
        NR % 2 && !/^:[0-7]+ [0-7]+ [0-9a-f]+ [0-9a-f]+ [A-Z]$/ { exit 1 }
        NR % 2 { split($0, h, " "); next }
        { print >paths }
        h[2] !~ /^(0+|160000)$/ { print h[4] " " $0 }' "$tmpd/hist" >"$tmpd/pairs" ||
        fatal "git diff-tree wrote something unexpected"
    # A ref or a tag can also name a tree directly, and no commit holds its paths.
    sed 's/$/^{}/' "$tmpd/tips" >"$tmpd/peel"
    git cat-file --batch-check='%(objecttype) %(objectname)' <"$tmpd/peel" >"$tmpd/peeled" ||
        fatal "git cat-file failed"
    for tree in $(awk '$1 == "tree" { print $2 }' "$tmpd/peeled" | sort -u); do
        git ls-tree -r -t -z "$tree" >"$tmpd/tree.z" || fatal "git ls-tree failed"
        tr '\n\000' '\001\n' <"$tmpd/tree.z" >"$tmpd/tree"
        cut -f 2- "$tmpd/tree" >>"$tmpd/paths"
        awk '$2 == "blob" { print $3 " " substr($0, index($0, "\t") + 1) }' "$tmpd/tree" >>"$tmpd/pairs"
    done
    touch "$tmpd/paths"
    hist_paths=$(sort -u "$tmpd/paths")
    n=$(printf '%s\n' "$hist_paths" | grep -c "$(printf '\001')" || true)
    [ "$n" -gt 0 ] && report "$n file name(s) in history contain a newline"
    hist_docs=$(printf '%s\n' "$hist_paths" | tr '\001' '\n' | grep -i -E "$doc_re" || true)
    [ -n "$hist_docs" ] && report "document files in history:" "$hist_docs"
    n=$(printf '%s\n' "$hist_paths" | tr '\001' '\n' | grep -c -i -E "$any_re" || true)
    [ "$n" -gt 0 ] && report "$n file name(s) in history shaped like a student ID or a course code"

    # Every blob, with the path that says most against it: one outside the binary directories, if it
    # ever had one. Its contents are then read once.
    awk -v ok="$binary_ok_re" '
        FILENAME == ARGV[1] { if ($1 == "blob") blob[$2] = 1; next }
        FILENAME == ARGV[3] { blob[$1] = 1 } # to be pushed at a new path, though published before
        !($1 in blob) { next }
        { path = substr($0, length($1) + 2); gsub(/\001/, "?", path) }
        !($1 in at) || (at[$1] ~ ok && path !~ ok) { at[$1] = path }
        END { for (b in blob) print b " " at[b] }' \
        "$tmpd/types" "$tmpd/objects" "$tmpd/pairs" >"$tmpd/blobs" || fatal "listing the blobs failed"
    scan_history() {
        while IFS= read -r line; do
            sha=${line%% *}
            path=${line#* }
            git cat-file blob "$sha" >"$blob" || {
                echo "$sha (git cannot read this blob)"
                continue
            }
            scan_blob "$sha ${path:-?}" "$path"
        done
    }
    in_parts "$tmpd/blobs" scan_history >"$tmpd/found"
    bad=$(sort -u "$tmpd/found")
    [ -n "$bad" ] && report "blobs in history the repository may not hold (blob path):" "$bad"

    msgs=$(git log "$@" -i -E --grep="$id_re" --grep="$course_re" --format=%h) || fatal "git log failed"
    [ -n "$msgs" ] && report "a student-ID-shaped string or a course code in the message of:" "$msgs"
    # A commit has other headers too: merging a signed tag keeps the whole tag in one.
    git cat-file --batch <"$tmpd/commits" >"$tmpd/whole" || fatal "git cat-file failed"
    if tr -d '\000' <"$tmpd/whole" | grep -a -q -i -E "$any_re"; then
        report "a student-ID-shaped string or a course code in a commit (message, identity or header)"
    fi
    # Annotated tags carry their own tagger and message, and a tag can point at another tag. The
    # full names of the refs that hold one, if any do.
    git for-each-ref --format='%(objectname) %(refname)' >"$tmpd/named" ||
        fatal "git for-each-ref failed"
    awk '$1 == "tag" { print $2 }' "$tmpd/types" >"$tmpd/tags"
    bad=$(while IFS= read -r t; do
        git cat-file tag "$t" >"$blob" || {
            echo "$t (git cannot read this tag)"
            continue
        }
        tr -d '\000' <"$blob" | grep -a -q -i -E "$any_re" || continue
        awk -v t="$t" '$1 == t { print t " " $2; n = 1 }
            END { if (!n) print t " (no ref names it)" }' "$tmpd/named"
    done <"$tmpd/tags")
    [ -n "$bad" ] && report "a student-ID-shaped string or a course code in the tag(s):" "$bad"
fi

if [ "$status" -eq 0 ]; then
    echo "ok   provenance ($mode)"
fi
exit "$status"
