#!/usr/bin/env bash
# Usage: bash run.sh ADDON TEST_DIRECTORY [--common DIR ...]
set -eu
if (( $# < 2 )); then
    echo "usage: $0 ADDON TEST_DIRECTORY [emulator options]" >&2
    exit 2
fi
addon=$1
suite=$2
shift 2
export QT_QPA_PLATFORM=offscreen
shopt -s nullglob
tests=("$suite"/*.lua)
if (( ${#tests[@]} == 0 )); then
    echo "no Lua tests in $suite" >&2
    exit 2
fi
reports=${REPORTS:-frame-reports}
mkdir -p "$reports"
status=0
for test in "${tests[@]}"; do
    echo "Running $test"
    report="$reports/$(basename "$test" .lua).json"
    code=0
    "${AOUIEDITOR:-aas}" --emulate "$addon" --test "$test" --json "$@" >"$report" || code=$?
    if (( code != 0 )); then
        cat "$report" >&2
        if (( code > status )); then status=$code; fi
    fi
done
exit "$status"
