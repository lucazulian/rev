#!/bin/sh
# Takes the pictures of the README: the inbox, a pull request's changes (in the light theme),
# a local review, a review proposed by the agent and its panel, from the fixture, the stand-in
# for GitHub and, for the agent, a scripted model (tests/fake_model.c). macOS only (sips writes
# the PNG files).
# Usage: screenshots.sh <rev binary> <output dir>
REV=${1:?}; OUT=${2:?}
HERE=$(cd "$(dirname "$0")" && pwd)
# Outside the checkout, so that no path of the person's shows in a picture.
FIX=/tmp/rev-screenshots
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
rm -rf "$FIX"
"$HERE/make_fixture.sh" "$FIX" >/dev/null || exit 1

cat >"$FIX/inbox.script" <<END
wait idle
wait 1200
wait idle
# The pointer on the second row: its Later and Done buttons show in place of its time.
move 400 140
wait 300
shot $FIX/inbox.bmp
quit
END
cat >"$FIX/changes.script" <<END
wait idle
wait 1200
wait idle
key enter
wait idle
key c
wait idle
wait 1200
wait idle
key j
key j
key j
key j
key j
key j
key c shift
wait 100
text This needs a test.
key enter cmd
wait 300
shot $FIX/changes.bmp
quit
END
cat >"$FIX/local.script" <<END
wait idle
wait 1500
wait idle
move 700 437
key c shift
wait 100
text Why cog? Please rename it back to gear.
key enter cmd
wait 300
shot $FIX/local-review.bmp
quit
END

cat >"$FIX/agent.script" <<END
wait idle
wait 1200
wait idle
key enter
wait idle
key c
wait idle
wait 1500
wait idle
key a shift
wait 300
click 1040 844
wait 2500
wait idle
shot $FIX/agent-review.bmp
click 977 291
wait 300
click 510 544
wait 200
text Ask for a test instead.
key enter cmd
wait 2500
wait idle
shot $FIX/agent.bmp
quit
END

# The inbox and the local review in the dark theme, the default; the changes in the light one.
REV_BIN=$REV "$HERE/run.sh" "$FIX" "$FIX/inbox.script" </dev/null >"$FIX/inbox.log" 2>&1 || exit 1
mkdir -p "$FIX/data/config"
echo '{"theme": "rev-light"}' >"$FIX/data/config/settings.json"
REV_BIN=$REV "$HERE/run.sh" "$FIX" "$FIX/changes.script" </dev/null >"$FIX/changes.log" 2>&1 || exit 1
rm "$FIX/data/config/settings.json"
REV_BIN=$REV "$HERE/run.sh" "$FIX" "$FIX/local.script" review "$FIX/work" \
    </dev/null >"$FIX/local.log" 2>&1 || exit 1
# The agent's panel, with a scripted model: a review as it comes back, its comments proposed
# under their lines; then one accepted and another discussed.
"$(dirname "$REV")/fake_model" --stay --port-file "$FIX/model.port" >/dev/null 2>&1 &
MODEL=$!
for i in 1 2 3 4 5 6 7 8 9 10; do test -s "$FIX/model.port" && break; sleep 0.3; done
printf '{"ai": {"model": "test-model", "base_url": "http://127.0.0.1:%s", "api_key_env": "REV_TEST_AI_KEY"}}\n' \
    "$(cat "$FIX/model.port")" >"$FIX/data/config/settings.json"
REV_TEST_AI_KEY=test-key REV_BIN=$REV "$HERE/run.sh" "$FIX" "$FIX/agent.script" \
    </dev/null >"$FIX/agent.log" 2>&1
CODE=$?
kill $MODEL 2>/dev/null
wait $MODEL 2>/dev/null
[ $CODE -eq 0 ] || exit 1
for name in inbox changes local-review agent-review agent; do
    sips -s format png "$FIX/$name.bmp" --out "$OUT/$name.png" >/dev/null || exit 1
    echo "wrote $OUT/$name.png"
done
