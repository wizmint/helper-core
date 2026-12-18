#!/bin/sh
# Runs the terminal shell's chat mode on a scripted fake model (shell/fake_model.c) for every case in tests/shell,
# and compares what it printed with the case's expected.txt. A case is a folder:
#
#   input.txt      what the user types, line by line
#   args           more arguments for `helper chat`, such as --think (optional)
#   columns        the terminal's width (optional; 80)
#   settings.json  the user's settings at the start (optional); "settings after:" in expected.txt shows them at
#                  the end, when the session left a file
#   models/        fake model files (.gguf files holding JSON, see shell/fake_model.c), and side files
#   expected.txt   what the chat printed: stdout, then stderr after a line "--- stderr", then its exit status
#
# The registry is tests/shell/registry.json. Colors are on (CLICOLOR_FORCE), so the expected files hold the
# terminal's escape codes. Each session's log must also replay through the core (`helper replay`).
#
# Usage: tests/shell/run.sh FAKE_BIN CORE_BIN [--bless]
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
    # shellcheck disable=SC2086
    columns=80
    [ -f "$dir/columns" ] && columns=$(cat "$dir/columns")
    rm -f "$tmp/settings.json"
    [ -f "$dir/settings.json" ] && cp "$dir/settings.json" "$tmp/settings.json"
    COLUMNS=$columns CLICOLOR_FORCE=1 NO_COLOR= "$fake" chat --models "$dir/models" --registry tests/shell/registry.json \
        --settings "$tmp/settings.json" --log "$tmp/$name.log" $args < "$dir/input.txt" > "$tmp/$name.out" 2> "$tmp/$name.err" && code=0 || code=$?
    { cat "$tmp/$name.out"; echo "--- stderr"; cat "$tmp/$name.err"; echo "--- exit $code"
      if [ -f "$tmp/settings.json" ]; then echo "--- settings after:"; cat "$tmp/settings.json"; echo; fi
    } | sed "s|$tmp/|TMP/|g" > "$tmp/$name.txt"   # the temporary folder's name differs on every run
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
