#!/usr/bin/env bash
set -e
set -o pipefail

JS_FILE=$(mktemp "${TMPDIR:-/tmp}/klass-run-ts-XXXXXX.js")
trap 'rm -f "$JS_FILE"' EXIT

pnpm exec tsc -p "$1" --outFile "$JS_FILE"
node "$JS_FILE" "$2"
