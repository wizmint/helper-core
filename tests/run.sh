#!/bin/sh
# Runs every case in tests/cases through `helper drive` and compares what the core did with tests/expected.
# Then checks the log (rule 9): replaying a recorded session gives the same effects as the session itself.
#
# A case may come with a configuration, tests/cases/NAME.config.json, used for both.
#
# Usage: tests/run.sh BIN [--bless]     --bless writes the expected files from the current output instead.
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

    # The same session, compacting the core's memory after every message: nothing may change.
    if [ "$bless" != "--bless" ]; then
        "$bin" drive "$@" --compact < "$case" > "$tmp/$name.compacted" || true
        if ! diff -u "tests/expected/$name.txt" "$tmp/$name.compacted" > /dev/null; then
            echo "FAIL $name: compacting the core's memory changed what it did"
            diff -u "tests/expected/$name.txt" "$tmp/$name.compacted" | head -20 || true
            status=1
        fi
    fi

    # The same session, recorded and replayed: the effects must match, apart from the logging itself and the
    # errors for messages the core refused, which are never logged.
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
