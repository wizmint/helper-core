#!/bin/sh
# The core may not reach the outside world (DESIGN.md section 9). This reads the symbols the compiled objects need
# from elsewhere and fails on any that could:
#
#   the pure core (arena, plan, registry, compact, update) may use only memory copying and the compiler's own stack checks: no I/O, no
#   clock, no threads, no randomness and no malloc (its memory comes from whoever made the arena);
#   the boundary (codec, abi and the vendored yyjson) may allocate memory, and nothing else from outside.
#
# Usage: tools/check_symbols.sh BUILD_DIR
set -eu
build=${1:-build}
NM=${NM:-nm}

# The names a set of objects needs (U) or defines, without the leading underscores some platforms add.
needed() { "$NM" -P "$@" | awk 'NF >= 2 && $2 == "U" { print $1 }' | sed -e 's/^__imp_//' -e 's/^_*//' | sort -u; }
defined() { "$NM" -P "$@" | awk 'NF >= 2 && $2 != "U" && $2 != "u" && $2 != "w" && $2 != "v" { print $1 }' | sed 's/^_*//' | sort -u; }

check() {
    label=$1
    allowed=$2
    shift 2
    tmp=$(mktemp)
    defined "$@" > "$tmp"
    bad=$(needed "$@" | comm -23 - "$tmp" | grep -Ev "^($allowed)\$" || true)
    rm -f "$tmp"
    if [ -n "$bad" ]; then
        echo "check_symbols: the $label uses what it must not:" >&2
        echo "$bad" | sed 's/^/  /' >&2
        return 1
    fi
    echo "check_symbols: the $label is clean"
}

compiler='stack_chk_fail|stack_chk_guard|chkstk_darwin|chkstk_ms|chkstk|GLOBAL_OFFSET_TABLE_'
memory='memcpy|memmove|memset|memcmp|bzero|memcpy_chk|memmove_chk|memset_chk|strlen'

status=0
check "pure core" "$compiler|$memory" \
    "$build/arena.o" "$build/plan.o" "$build/registry.o" "$build/compact.o" "$build/update.o" || status=1
check "boundary" "$compiler|$memory|malloc|realloc|free|calloc|memchr|strcmp|strncmp" \
    "$build/arena.o" "$build/plan.o" "$build/registry.o" "$build/compact.o" "$build/update.o" "$build/codec.o" "$build/abi.o" "$build/yyjson.o" || status=1
exit $status
