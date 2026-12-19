#!/bin/sh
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
