#!/bin/sh
# Takes the pictures of the README: the inbox, a pull request's changes (in the light theme)
# and a local review, from the fixture and the stand-in for GitHub. macOS only (sips writes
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

# The inbox and the local review in the dark theme, the default; the changes in the light one.
REV_BIN=$REV "$HERE/run.sh" "$FIX" "$FIX/inbox.script" </dev/null >"$FIX/inbox.log" 2>&1 || exit 1
mkdir -p "$FIX/data/config"
echo '{"theme": "rev-light"}' >"$FIX/data/config/settings.json"
REV_BIN=$REV "$HERE/run.sh" "$FIX" "$FIX/changes.script" </dev/null >"$FIX/changes.log" 2>&1 || exit 1
rm "$FIX/data/config/settings.json"
REV_BIN=$REV "$HERE/run.sh" "$FIX" "$FIX/local.script" review "$FIX/work" \
    </dev/null >"$FIX/local.log" 2>&1 || exit 1
for name in inbox changes local-review; do
    sips -s format png "$FIX/$name.bmp" --out "$OUT/$name.png" >/dev/null || exit 1
    echo "wrote $OUT/$name.png"
done
