#!/bin/sh
# The application driven by scripts, and what it did checked: against a stand-in for GitHub
# (tests/fake_github.py) and a local repository made for the run. Needs a display.
# Usage: smoke.sh <rev binary> <work dir>
REV=${1:?usage: smoke.sh <rev binary> <work dir>}
WORK=${2:?}
HERE=$(cd "$(dirname "$0")" && pwd)
REV=$(cd "$(dirname "$REV")" && pwd)/$(basename "$REV")
FIX=$WORK/fixture
OUT=$WORK/out
FAILED=0
rm -rf "$WORK" && mkdir -p "$OUT"
WORK=$(cd "$WORK" && pwd); FIX=$WORK/fixture; OUT=$WORK/out
export REV_BIN=$REV REV_DATA_DIR=$FIX/data

check() { # check <name> <command...>
    name=$1; shift
    if "$@" >/dev/null 2>&1; then echo "  ok    $name"; else echo "  FAIL  $name"; FAILED=1; fi
}
script() { sed "s|\$OUT|$OUT|g" "$HERE/$1" > "$OUT/$1"; echo "$OUT/$1"; }
# Whether the middle of a picture is light: the theme it was taken with.
light() { python3 -c 'import sys
d = open(sys.argv[1], "rb").read()
start = int.from_bytes(d[10:14], "little")
middle = start + (len(d) - start) // 2
part = d[middle:middle + 3000]
sys.exit(0 if sum(part) / len(part) > 170 else 1)' "$OUT/$1"; }
dark() { test -s "$OUT/$1" && ! light "$1"; }
picture() { test -s "$OUT/$1" && [ "$(wc -c < "$OUT/$1")" -gt 100000 ]; }

echo "== command line"
check "--help names the commands" sh -c "'$REV' --help | grep -q 'rev review'"
check "--version" sh -c "'$REV' --version | grep -q '^rev [0-9]'"
check "an unknown command fails" sh -c "! '$REV' frobnicate"
check "agent instructions" sh -c "'$REV' agent | grep -q 'rev agent wait'"
check "the icon as a PNG" sh -c "'$REV' --write-icon '$OUT/icon.png' 64 && file '$OUT/icon.png' | grep -q '64 x 64'"

"$HERE/make_fixture.sh" "$FIX" >/dev/null || { echo "the fixture could not be made"; exit 1; }

echo "== GitHub: inbox, pull request, review, Done"
mkdir -p "$FIX/data/config"
printf '[{"context": "inbox", "bindings": {"x": "done"}}]\n' > "$FIX/data/config/keymap.json"
"$HERE/run.sh" "$FIX" "$(script github.script)" </dev/null >"$OUT/github.log" 2>&1
check "the run ended well" test $? -eq 0
LOG=$FIX/requests.log
check "the inbox was drawn" picture inbox.bmp
check "the changes were drawn" picture changes.bmp
check "the review was sent" grep -q 'POST /repos/acme/widgets/pulls/7/reviews' "$LOG"
check "with its summary" grep -q '"body": "Looks good overall."' "$LOG"
check "with the comment on src/main.c:4" grep -q '"path": "src/main.c", "line": 4, "side": "RIGHT", "body": "This needs a test."' "$LOG"
check "as a comment, not an approval" grep -q '"event": "COMMENT"' "$LOG"
check "Done, by a key of keymap.json, reached GitHub" grep -q 'DELETE /notifications/threads/102' "$LOG"
if [ "$(uname)" = Darwin ]; then
    check "an item of the menu bar was chosen" grep -q '^menu Rev > About Rev: chosen' "$OUT/github.log"
    check "Back is grey with no history" grep -q '^menu Go > Back: disabled' "$OUT/github.log"
    check "Open Keymap left the keymap.json there was" grep -q '"x": "done"' "$FIX/data/config/keymap.json"
    check "and was chosen" grep -q '^menu Rev > Settings > Open Keymap: chosen' "$OUT/github.log"
    check "the default keymap was opened" grep -q '^menu Rev > Settings > Open Default Keymap: chosen' "$OUT/github.log"
    check "and drawn" picture default-keymap.bmp
fi
check "the second Done emptied the inbox" grep -q 'DELETE /notifications/threads/101' "$LOG"
check "the empty inbox was drawn" picture empty.bmp
check "its Open Settings opened settings.json in a tab" picture settings-file.bmp
check "in the dark theme" dark settings-file.bmp
check "Save wrote what was typed" grep -q '^{"theme": "rev-light", "editor": "vi {file}"}' "$FIX/data/config/settings.json"
check "and the light theme was applied at once" light settings-saved.bmp
check "the outbox is empty" sh -c "! grep -q '\"kind\"' '$FIX/data/outbox.json'"
check "the repository was cloned" test -f "$FIX/data/repos/acme/widgets.git/HEAD"
check "what was reviewed is kept" sh -c "cat '$FIX'/data/review/*.json | grep -q '[0-9a-f]\{16\}'"

echo "== local review: revert, comment, reviewed"
"$HERE/run.sh" "$FIX" "$(script local.script)" review "$FIX/work" </dev/null >"$OUT/local.log" 2>&1
check "the run ended well" test $? -eq 0
check "the review was drawn" picture local.bmp
check "the new file was reverted" test ! -e "$FIX/work/src/extra.h"
check "the other change was left" sh -c "git -C '$FIX/work' status --short | grep -q '^ M src/main.c'"
check "the comment is kept" sh -c "cat '$FIX'/data/threads/*.json | grep -q 'rename it back to gear'"
check "a comment made by dragging from a line's + is on the lines 4 to 6" sh -c "cat '$FIX'/data/threads/*.json | grep -A1 '\"line\": 6' | grep -q '\"start_line\": 4'"
check "on its file" sh -c "cat '$FIX'/data/threads/*.json | grep -q '\"path\": \"src/main.c\"'"

echo "== agent"
cd "$FIX/work" || exit 1
"$REV" agent wait > "$OUT/agent.txt" 2>&1 &
WAIT=$!
( sleep 20; kill $WAIT 2>/dev/null ) &
wait $WAIT
check "wait ends with the comment" test $? -eq 0
check "and prints it" grep -q 'person: Why cog' "$OUT/agent.txt"
check "with its place" grep -q '^\[thread 3\] src/main.c:4$' "$OUT/agent.txt"
check "and the comment on three lines, with their text" sh -c "grep -A3 '^\[thread 1\] src/main.c:6 (lines 4-6)' '$OUT/agent.txt' | grep -q 'widget_free(w);'"
check "reply" sh -c "'$REV' agent reply 3 'Renamed back to gear.' | grep -q 'Replied to thread 3'"
check "the reply is in the thread" sh -c "'$REV' agent threads | grep -q 'agent: Renamed back to gear.'"
check "resolve" sh -c "'$REV' agent resolve 1 && '$REV' agent resolve 3 && '$REV' agent threads | grep -q 'No open threads'"
check "a reply to no thread fails" sh -c "! '$REV' agent reply 99 nothing"
check "request-review" sh -c "'$REV' agent request-review 'ready' && cat '$FIX'/data/threads/*.json | grep -q '\"review_requested\": true'"
"$REV" agent stop

for log in "$OUT/github.log" "$OUT/local.log"; do
    if grep -q "ERROR: \(Address\|UndefinedBehavior\)Sanitizer\|runtime error:" "$log"; then
        echo "  FAIL  sanitizer report in $log"; FAILED=1
    fi
done
if [ $FAILED -eq 0 ]; then echo "smoke: ok"; else echo "smoke: FAILED (logs and pictures in $OUT)"; fi
exit $FAILED
