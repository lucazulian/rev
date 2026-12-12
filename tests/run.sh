#!/bin/sh
# Runs Rev against the fixture and the fake GitHub with a script of keys and clicks.
# Usage: run.sh <fixture dir> <script file> [extra rev arguments]
# REV_BIN names the program (default build/debug/rev), REV_TEST_PORT the port, REV_TEST_SIZE the window.
FIX=${1:?}; SCRIPT=${2:?}; shift 2
HERE=$(cd "$(dirname "$0")" && pwd)
PORT=${REV_TEST_PORT:-8765}
python3 "$HERE/fake_github.py" "$FIX" "$PORT" >/dev/null 2>&1 &
SERVER=$!
sleep 0.6
REV_API_BASE=http://127.0.0.1:$PORT REV_TOKEN=ghp_testtoken REV_CLONE_BASE="$FIX/remotes" \
REV_DATA_DIR="$FIX/data" "${REV_BIN:-$HERE/../build/debug/rev}" "$@" --script "$SCRIPT" --size ${REV_TEST_SIZE:-1400x900}
CODE=$?
kill $SERVER 2>/dev/null
exit $CODE
