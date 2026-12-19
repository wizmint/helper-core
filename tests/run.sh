#!/bin/sh
set -eu
bin=$1
bless=${2:-}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
status=0

for case in tests/cases/*.jsonl; do
    name=$(basename "$case" .jsonl)
    set --
    if [ -f "tests/cases/$name.config.json" ]; then
        set -- --config "tests/cases/$name.config.json"
    fi
    "$bin" drive "$@" < "$case" > "$tmp/$name.txt"
    if [ "$bless" = "--bless" ]; then
        cp "$tmp/$name.txt" "tests/expected/$name.txt"
    elif diff -u "tests/expected/$name.txt" "$tmp/$name.txt"; then
        echo "ok   $name"
    else
        echo "FAIL $name"
        status=1
    fi

    if [ "$bless" != "--bless" ]; then
        "$bin" drive "$@" --reclaim < "$case" > "$tmp/$name.reclaimed" || true
        if ! diff -u "tests/expected/$name.txt" "$tmp/$name.reclaimed" > /dev/null; then
            echo "FAIL $name: reclaiming the core's memory changed what it did"
            diff -u "tests/expected/$name.txt" "$tmp/$name.reclaimed" | head -20 || true
            status=1
        fi
    fi

    rm -f "$tmp/$name.log"
    "$bin" drive "$@" --log "$tmp/$name.log" < "$case" | grep '^> ' | grep -v -e '"kind":"append_log"' -e '"kind":"error"' > "$tmp/$name.live" || true
    if [ -s "$tmp/$name.log" ]; then
        "$bin" replay "$@" "$tmp/$name.log" | grep '^> ' > "$tmp/$name.replayed" || true
    else
        : > "$tmp/$name.replayed"
    fi
    if ! diff -u "$tmp/$name.live" "$tmp/$name.replayed" > /dev/null; then
        echo "FAIL $name: replaying its log gave different effects"
        diff -u "$tmp/$name.live" "$tmp/$name.replayed" || true
        status=1
    fi
done
exit $status
