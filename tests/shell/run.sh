#!/bin/sh
# Runs the terminal shell's chat mode on a scripted fake model (shell/fake_model.c) for every case in tests/shell,
# and compares what it printed with the case's expected.txt. A case is a folder:
#
#   input.txt      what the user types, line by line
#   args           more arguments for `helper chat`, such as --think (optional)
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
    CLICOLOR_FORCE=1 NO_COLOR= "$fake" chat --models "$dir/models" --registry tests/shell/registry.json \
        --log "$tmp/$name.log" $args < "$dir/input.txt" > "$tmp/$name.out" 2> "$tmp/$name.err" && code=0 || code=$?
    { cat "$tmp/$name.out"; echo "--- stderr"; cat "$tmp/$name.err"; echo "--- exit $code"; } > "$tmp/$name.txt"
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
