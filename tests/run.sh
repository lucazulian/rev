#!/bin/sh
# Runs Rev against the fixture and the fake GitHub with a script of keys and clicks.
# Usage: run.sh <fixture dir> <script file> [extra rev arguments]
# REV_BIN names the program (default build/debug/rev), REV_TEST_PORT the port, REV_TEST_SIZE the window.
FIX=${1:?}; SCRIPT=${2:?}; shift 2
HERE=$(cd "$(dirname "$0")" && pwd)
PORT=${REV_TEST_PORT:-8765}
# The stand-in writes server.ready once it listens. A port another server holds makes it end
# instead: Rev would then talk to that other server, whose requests.log is elsewhere.
rm -f "$FIX/server.ready"
python3 "$HERE/fake_github.py" "$FIX" "$PORT" >"$FIX/server.log" 2>&1 &
SERVER=$!
stop_server() { kill $SERVER 2>/dev/null; wait $SERVER 2>/dev/null; }
trap stop_server EXIT
trap 'exit 130' INT TERM
tries=0
until [ -e "$FIX/server.ready" ]; do
    tries=$((tries + 1))
    if ! kill -0 $SERVER 2>/dev/null || [ $tries -gt 100 ]; then
        echo "run.sh: the stand-in for GitHub did not start on port $PORT (is the port taken?):" >&2
        cat "$FIX/server.log" >&2
        exit 1
    fi
    sleep 0.1
done
REV_API_BASE=http://127.0.0.1:$PORT REV_TOKEN=ghp_testtoken REV_CLONE_BASE="$FIX/remotes" \
REV_DATA_DIR="$FIX/data" "${REV_BIN:-$HERE/../build/debug/rev}" "$@" --script "$SCRIPT" --size ${REV_TEST_SIZE:-1400x900}
CODE=$?
exit $CODE
