#!/bin/sh
# Seeds for the fuzzer, from the test sessions: each tests/cases/NAME.jsonl without its comments, as
# DIR/NAME; a session with a NAME.config.json gets it as its first line ("#config ...", see fuzz/fuzz_send.c).
#
# Usage: tools/fuzz_seeds.sh DIR
set -eu
dir=$1
mkdir -p "$dir"
for case in tests/cases/*.jsonl; do
    name=$(basename "$case" .jsonl)
    config="tests/cases/$name.config.json"
    {
        if [ -f "$config" ]; then printf '#config %s\n' "$(tr -d '\n' < "$config")"; fi
        grep -v '^#' "$case" | grep -v '^$' || true
    } > "$dir/$name"
done
