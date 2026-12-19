#!/bin/sh
set -eu
fake=$1
core=$2
bless=${3:-}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
status=0

for dir in tests/shell/*/; do
    name=$(basename "$dir")
    args=""
    [ -f "$dir/args" ] && args=$(cat "$dir/args")
    columns=80
    [ -f "$dir/columns" ] && columns=$(cat "$dir/columns")
    rm -f "$tmp/settings.json"
    [ -f "$dir/settings.json" ] && cp "$dir/settings.json" "$tmp/settings.json"
    COLUMNS=$columns CLICOLOR_FORCE=1 NO_COLOR= "$fake" chat --models "$dir/models" --registry tests/shell/registry.json \
        --settings "$tmp/settings.json" --log "$tmp/$name.log" $args < "$dir/input.txt" > "$tmp/$name.out" 2> "$tmp/$name.err" && code=0 || code=$?
    { cat "$tmp/$name.out"; echo "--- stderr"; cat "$tmp/$name.err"; echo "--- exit $code"
      if [ -f "$tmp/settings.json" ]; then echo "--- settings after:"; cat "$tmp/settings.json"; echo; fi
    } | sed "s|$tmp/|TMP/|g" > "$tmp/$name.txt"
    if [ "$bless" = "--bless" ]; then
        cp "$tmp/$name.txt" "$dir/expected.txt"
    elif diff -u "$dir/expected.txt" "$tmp/$name.txt"; then
        echo "ok   shell/$name"
    else
        echo "FAIL shell/$name"
        status=1
    fi
    if ! "$core" replay "$tmp/$name.log" > /dev/null 2>&1; then
        echo "FAIL shell/$name: its log does not replay"
        status=1
    fi
done
exit $status
