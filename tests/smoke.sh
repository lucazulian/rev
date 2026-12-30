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
check "an unknown option fails, after a command too" sh -c "! '$REV' review . --frobnicate 2>/dev/null"
check "--script without a file fails" sh -c "! '$REV' review . --script 2>/dev/null"
check "a --size that is not one fails" sh -c "! '$REV' --size 10x-4 2>/dev/null"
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
IMG=$FIX/images.log
check "the pull request was drawn" picture pull.bmp
check "the image of its description was downloaded" grep -q '^GET /images/diagram.png$' "$IMG"
check "and its badge, written as <img>" grep -q '^GET /images/badge.png$' "$IMG"
check "the avatar of its author" grep -q '^GET /grace.png$' "$IMG"
check "and of a reviewer" grep -q '^GET /linus.png$' "$IMG"
check "the picture attached to the private repository, from its signed address" grep -q '^GET /private-user-images/1/2-7387a75a-4193-4150-a2d1-1c29c493db1f.png?jwt=test&v=1$' "$IMG"
check "a <picture> gave the image of the dark theme while it was dark, then the light one" sh -c "d=\$(grep -n '^GET /images/dark.png\$' '$IMG' | head -1 | cut -d: -f1); l=\$(grep -n '^GET /images/light.png\$' '$IMG' | head -1 | cut -d: -f1); test -n \"\$d\" && test -n \"\$l\" && test \"\$d\" -lt \"\$l\""
check "a closed <details> was opened by its summary: the image inside it was asked for" grep -q '^GET /images/inside.png$' "$IMG"
check "the bot's comment was drawn closed, then open" sh -c "test -s '$OUT/details-closed.bmp' && test -s '$OUT/details-open.bmp'"
check "and never from the address only a browser may read" sh -c "! grep -q '^GET /user-attachments/' '$IMG'"
check "the pictures are kept in the data folder" sh -c "[ \$(ls '$FIX/data/images' | wc -l) -ge 5 ]"
check "and each was downloaded once" sh -c "[ \$(sort '$IMG' | uniq -d | wc -l) -eq 0 ]"
check "the review was sent" grep -q 'POST /repos/acme/widgets/pulls/7/reviews' "$LOG"
check "the launcher asked GitHub among the pull requests the person reviewed" grep -q 'GET /search/issues?q=widget+scaling+reviewed-by:tester' "$LOG"
check "and among those they are involved in" grep -q 'GET /search/issues?q=widget+scaling+involves:tester' "$LOG"
check "the launcher's results were drawn" picture launcher-search.bmp
check "with its summary" grep -q '"body": "Looks good overall."' "$LOG"
check "with the comment on src/main.c:4" grep -q '"path": "src/main.c", "line": 4, "side": "RIGHT", "body": "This needs a test."' "$LOG"
check "as a comment, not an approval" grep -q '"event": "COMMENT"' "$LOG"
check "submitting the review marked the pull request Done on GitHub" grep -q 'DELETE /notifications/threads/101' "$LOG"
check "and a picture of the inbox was taken then" picture done.bmp
if [ "$(uname)" = Darwin ]; then
    check "an item of the menu bar was chosen" grep -q '^menu Rev > About Rev: chosen' "$OUT/github.log"
    check "Back is grey with no history" grep -q '^menu Go > Back: disabled' "$OUT/github.log"
    check "Open Keymap left the keymap.json there was" grep -q '"x": "done"' "$FIX/data/config/keymap.json"
    check "and was chosen" grep -q '^menu Rev > Settings > Open Keymap: chosen' "$OUT/github.log"
    check "the default keymap was opened" grep -q '^menu Rev > Settings > Open Default Keymap: chosen' "$OUT/github.log"
    check "and drawn" picture default-keymap.bmp
fi
check "Later, from the row under the pointer, marked the item" grep -q '"later_at": [1-9]' "$FIX/data/inbox.json"
check "and the row was drawn with its buttons" picture row-later.bmp
check "Done, from the row under the pointer, emptied the inbox" grep -q 'DELETE /notifications/threads/102' "$LOG"
check "the empty inbox was drawn" picture empty.bmp
check "and neither the pull request reviewed nor the issue is left in it" sh -c "test -f '$FIX/data/inbox.json' && ! grep -q '\"in_inbox\": true' '$FIX/data/inbox.json'"
check "its Open Settings opened settings.json in a tab" picture settings-file.bmp
check "in the dark theme" dark settings-file.bmp
check "Save wrote what was typed" grep -q '^{"theme": "rev-light", "editor": "vi {file}"}' "$FIX/data/config/settings.json"
check "and the light theme was applied at once" light settings-saved.bmp
check "the outbox is empty" sh -c "test -f '$FIX/data/outbox.json' && ! grep -q '\"kind\"' '$FIX/data/outbox.json'"
check "the repository was cloned" test -f "$FIX/data/repos/acme/widgets.git/HEAD"
check "what was reviewed is kept" sh -c "cat '$FIX'/data/review/*.json | grep -q '[0-9a-f]\{16\}'"

echo "== GitHub: a review held back by a draft on a line that is gone"
DFIX=$WORK/drafts-fixture
"$HERE/make_fixture.sh" "$DFIX" >/dev/null || { echo "the fixture could not be made"; exit 1; }
mkdir -p "$DFIX/data/drafts"
{
    printf '{"drafts": ['
    for i in 1 2 3 4 5 6; do
        printf '{"path": "src/widget.c", "body": "Draft %s.", "quote": "", "line": %s, "start_line": 0, "left": false},' $i $((i + 8))
    done
    printf '{"path": "src/gone.c", "body": "Left behind.", "quote": "", "line": 3, "start_line": 0, "left": false}]}\n'
} > "$DFIX/data/drafts/acme_widgets_7.json"
"$HERE/run.sh" "$DFIX" "$(script drafts.script)" </dev/null >"$OUT/drafts.log" 2>&1
check "the run ended well" test $? -eq 0
DLOG=$DFIX/requests.log
check "the dialog was drawn with its seven drafts" picture drafts-held.bmp
check "the review was sent once, after the seventh draft was deleted in the dialog" test "$(grep -c 'POST /repos/acme/widgets/pulls/7/reviews' "$DLOG")" -eq 1
check "with the six drafts on lines of the diff" sh -c "grep 'pulls/7/reviews' '$DLOG' | grep -q '\"line\": 14, \"side\": \"RIGHT\", \"body\": \"Draft 6.\"'"
check "and not the one on a file the diff does not have" sh -c "! grep -q 'src/gone.c' '$DLOG'"
check "no draft is left" test ! -e "$DFIX/data/drafts/acme_widgets_7.json"

echo "== GitHub: reactions"
RFIX=$WORK/reactions-fixture
"$HERE/make_fixture.sh" "$RFIX" >/dev/null || { echo "the fixture could not be made"; exit 1; }
"$HERE/run.sh" "$RFIX" "$(script reactions.script)" </dev/null >"$OUT/reactions.log" 2>&1
check "the run ended well" test $? -eq 0
RLOG=$RFIX/requests.log
check "the reactions were asked of GraphQL" grep -q 'reactionGroups' "$RLOG"
check "and drawn under the description and the comments" picture reactions.bmp
check "a thumbs up was given to a comment by its button" grep -q 'addReaction.*"s": "IC_501", "c": "THUMBS_UP"' "$RLOG"
check "the person's eyes were taken back from it" grep -q 'removeReaction.*"s": "IC_501", "c": "EYES"' "$RLOG"
check "a heart was given to a comment on a line" grep -q 'addReaction.*"s": "PRRC_701", "c": "HEART"' "$RLOG"
check "the menu of the face was drawn" picture reactions-menu.bmp
check "and its rocket given to the review" grep -q 'addReaction.*"s": "PRR_801", "c": "ROCKET"' "$RLOG"
check "each was sent once" sh -c "[ \$(grep -c 'Reaction(input' '$RLOG') -eq 4 ]"
check "the outbox is empty" sh -c "test -f '$RFIX/data/outbox.json' && ! grep -q '\"kind\"' '$RFIX/data/outbox.json'"
check "what GitHub then held was drawn" picture reactions-sent.bmp

echo "== GitHub: comments, title, description, labels, assignees, auto-merge, the branch updated"
# The stand-in gives the person a comment, a line comment, and a branch behind its base.
EFIX=$WORK/edit-fixture
"$HERE/make_fixture.sh" "$EFIX" >/dev/null || { echo "the fixture could not be made"; exit 1; }
FAKE_EDIT=1 "$HERE/run.sh" "$EFIX" "$(script edit.script)" </dev/null >"$OUT/edit.log" 2>&1
check "the run ended well" test $? -eq 0
ELOG=$EFIX/requests.log
check "the comment was edited" grep -q '^PATCH /repos/acme/widgets/issues/comments/950 {"body": "Looked at it: fine."}' "$ELOG"
check "and the comment on a line" grep -q '^PATCH /repos/acme/widgets/pulls/comments/951 {"body": "And free it on every error path."}' "$ELOG"
check "the branch was updated, from the head it was seen at" grep -q '^PUT /repos/acme/widgets/pulls/7/update-branch {"expected_head_sha": "[0-9a-f]\{40\}"}' "$ELOG"
check "auto-merge was turned on, with the method chosen" grep -q 'enablePullRequestAutoMerge.*"p": "PR_7", "m": "SQUASH"' "$ELOG"
check "the card said so" picture edit-merge.bmp
check "the deletion was asked to be confirmed" picture edit-delete.bmp
check "then the comment deleted" grep -q '^DELETE /repos/acme/widgets/issues/comments/950' "$ELOG"
check "the labels' menu was drawn" picture edit-labels.bmp
check "a label was given" grep -q '^POST /repos/acme/widgets/issues/7/labels {"labels": \["documentation"\]}' "$ELOG"
check "and an assignee" grep -q '^POST /repos/acme/widgets/issues/7/assignees {"assignees": \["grace"\]}' "$ELOG"
check "the title was edited" grep -q '^PATCH /repos/acme/widgets/issues/7 {"title": "Own the name and scale it"}' "$ELOG"
check "and the description" grep -q '^PATCH /repos/acme/widgets/issues/7 {"body": "A new description."}' "$ELOG"
check "each was sent once" sh -c "[ \$(grep -c '^PATCH\|^PUT\|^DELETE\|^POST /repos\|Merge(input' '$ELOG') -eq 9 ]"
check "the outbox is empty" sh -c "test -f '$EFIX/data/outbox.json' && ! grep -q '\"kind\"' '$EFIX/data/outbox.json'"
check "what GitHub then held was drawn" picture edit-after.bmp

echo "== GitHub: the outbox when a request goes wrong"
OFIX=$WORK/outbox-fixture
"$HERE/make_fixture.sh" "$OFIX" >/dev/null || { echo "the fixture could not be made"; exit 1; }
FAKE_OUTBOX=1 "$HERE/run.sh" "$OFIX" "$(script outbox.script)" </dev/null >"$OUT/outbox.log" 2>&1
check "the run ended well" test $? -eq 0
OLOG=$OFIX/requests.log
check "a title refused by a server error was sent again, and the title after it waited for it" sh -c "[ \"\$(grep '^PATCH /repos/acme/widgets/issues/7 ' '$OLOG' | cut -d' ' -f4-5 | tr '\n' ' ')\" = '\"First title\"} \"First title\"} \"Second title\"} ' ]"
check "a comment still being sent at Quit was sent once" sh -c "[ \$(grep -c '\"Slow answer\"' '$OLOG') -eq 1 ]"
check "and is not left in the outbox to be sent again" sh -c "test -f '$OFIX/data/outbox.json' && ! grep -q '\"kind\"' '$OFIX/data/outbox.json'"
FAKE_OUTBOX=1 "$HERE/run.sh" "$OFIX" "$(script outbox-lost.script)" </dev/null >"$OUT/outbox-lost.log" 2>&1
check "the run ended well" test $? -eq 0
check "a comment answered with a server error was not sent a second time" sh -c "[ \$(grep -c '\"Lost answer\"' '$OLOG') -eq 1 ]"
check "it is kept as failed, saying GitHub may have taken it" grep -q '"error": "GitHub may have taken it' "$OFIX/data/outbox.json"
check "with the account that made it" grep -q '"login": "tester"' "$OFIX/data/outbox.json"
check "the pull request was drawn with it" picture outbox-lost.bmp

echo "== GitHub: a pull request merged without a notification"
MFIX=$WORK/merged-fixture
"$HERE/make_fixture.sh" "$MFIX" >/dev/null || { echo "the fixture could not be made"; exit 1; }
mkdir -p "$MFIX/data/config"
printf '[{"context": "inbox", "bindings": {"x": "done"}}]\n' > "$MFIX/data/config/keymap.json"
FAKE_MERGED=1 "$HERE/run.sh" "$MFIX" "$(script merged.script)" </dev/null >"$OUT/merged.log" 2>&1
check "the run ended well" test $? -eq 0
check "Done, by a key of keymap.json, reached GitHub" grep -q 'DELETE /notifications/threads/102' "$MFIX/requests.log"
check "the states of the inbox's items were asked in one request" grep -q '^POST /graphql .*i0:repository(owner:.*isDraft' "$MFIX/requests.log"
check "the pull request merged meanwhile was fetched again" grep -q '"merged": *true' "$MFIX/data/cache/acme_widgets_7.json"
check "and the inbox was drawn" picture merged.bmp

echo "== GitHub: the checks of a pull request, while one runs"
CFIX=$WORK/checks-fixture
"$HERE/make_fixture.sh" "$CFIX" >/dev/null || { echo "the fixture could not be made"; exit 1; }
FAKE_CHECKS=1 "$HERE/run.sh" "$CFIX" "$(script checks.script)" </dev/null >"$OUT/checks.log" 2>&1
check "the run ended well" test $? -eq 0
check "the log of the job that failed was asked for" grep -q '^GET /repos/acme/widgets/actions/jobs/2/logs' "$CFIX/requests.log"
check "and the section was drawn with it" picture checks-log.bmp
check "the checks were asked again by themselves" sh -c "[ \$(grep -c '^GET /repos/acme/widgets/commits/.*/check-runs' '$CFIX/requests.log') -ge 3 ]"
check "the pull request was fetched again when the last check ended" sh -c "! grep -q in_progress '$CFIX/data/cache/acme_widgets_7.json'"
check "Done, pressed on the pull request's own page, reached GitHub" grep -q 'DELETE /notifications/threads/101' "$CFIX/requests.log"
check "and took it out of the inbox" sh -c "! grep -A12 '\"number\": 7' '$CFIX/data/inbox.json' | grep -q '\"in_inbox\": true'"

echo "== a pull request created from a local review"
# The branch is on GitHub: origin names github.com, and its remote branch is written by hand.
# Rev never fetches the worktree, so nothing reaches github.com.
NFIX=$WORK/new-pull-fixture
"$HERE/make_fixture.sh" "$NFIX" >/dev/null || { echo "the fixture could not be made"; exit 1; }
git -C "$NFIX/work" remote add origin https://github.com/acme/widgets.git
git -C "$NFIX/work" update-ref refs/remotes/origin/local-work HEAD
"$HERE/run.sh" "$NFIX" "$(script new-pull.script)" review "$NFIX/work" </dev/null >"$OUT/new-pull.log" 2>&1
check "the run ended well" test $? -eq 0
check "the dialog was drawn" picture new-pull.bmp
check "the pull request was created with the commit's subject, from the branch into main" grep -q '^POST /repos/acme/widgets/pulls {"title": "Add widget_perimeter", "head": "local-work", "base": "main", "body": "", "draft": false}' "$NFIX/requests.log"
check "and it came into the inbox" grep -q '"number": 8' "$NFIX/data/inbox.json"

echo "== local review: revert, comment, reviewed"
"$HERE/run.sh" "$FIX" "$(script review.script)" review "$FIX/work" </dev/null >"$OUT/local.log" 2>&1
check "the run ended well" test $? -eq 0
check "the review was drawn" picture local.bmp
check "the new file was reverted" test ! -e "$FIX/work/src/extra.h"
check "the other change was left" sh -c "git -C '$FIX/work' status --short | grep -q '^ M src/main.c'"
check "the comment is kept" sh -c "cat '$FIX'/data/threads/*.json | grep -q 'rename it back to gear'"
check "a comment made by dragging from a line's + is on the lines 4 to 6" sh -c "cat '$FIX'/data/threads/*.json | grep -A1 '\"line\": 6' | grep -q '\"start_line\": 4'"
check "on its file" sh -c "cat '$FIX'/data/threads/*.json | grep -q '\"path\": \"src/main.c\"'"

echo "== local review: what Revert and Save write, another branch checked out"
# A fixture of its own: main moved on after the branch left it, a new file is staged, a file is
# deleted. What happens outside Rev is done here, when the picture the script takes before it
# waits is there.
RVFIX=$WORK/revert-fixture
"$HERE/make_fixture.sh" "$RVFIX" >/dev/null || { echo "the fixture could not be made"; exit 1; }
RW=$RVFIX/work
git -C "$RW" worktree add -q "$RVFIX/main-tree" main
echo "Main moved on." >> "$RVFIX/main-tree/docs/notes.md"
git -C "$RVFIX/main-tree" commit -q -am "Notes on main"
git -C "$RW" add src/extra.h
rm "$RW/docs/notes.md"
after_picture() { # after_picture <file.bmp> <command...>
    pic=$OUT/$1; shift
    for i in $(seq 1 600); do test -s "$pic" && break; sleep 0.1; done
    "$@"
}
( after_picture revert-editing.bmp sh -c "echo '// written outside' >> '$RW/src/main.c'"
  after_picture revert-branch.bmp git -C "$RW" checkout -q -b other-work ) &
OUTSIDE=$!
"$HERE/run.sh" "$RVFIX" "$(script revert.script)" review "$RW" </dev/null >"$OUT/revert.log" 2>&1
check "the run ended well" test $? -eq 0
wait $OUTSIDE
check "the deleted file is back, as it was where the branch left main" sh -c "grep -q 'Notes about widgets' '$RW/docs/notes.md' && ! grep -q 'Main moved on' '$RW/docs/notes.md'"
check "and git sees no change to it" sh -c "test -z \"\$(git -C '$RW' status --porcelain -- docs/notes.md)\""
check "the new file was removed from the folder" test ! -e "$RW/src/extra.h"
check "and is still staged: Revert left the index alone" sh -c "test \"\$(git -C '$RW' diff --cached --name-only)\" = src/extra.h"
check "Save did not write over what was written outside" sh -c "grep -q '^// written outside' '$RW/src/main.c' && ! grep -q 'typed before' '$RW/src/main.c'"
check "and said so" picture revert-conflict.bmp
check "after Reload from disk, Save wrote the two" sh -c "grep -q '^// after reload' '$RW/src/main.c' && grep -q '^// written outside' '$RW/src/main.c'"
check "the other branch keeps its own marks of what was reviewed" sh -c "[ \$(ls '$RVFIX/data/review' | wc -l) -eq 2 ]"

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
REPLIES=
for n in 1 2 3 4 5 6 7 8; do "$REV" agent reply 3 "At once $n." >/dev/null 2>&1 & REPLIES="$REPLIES $!"; done
wait $REPLIES
check "replies written at the same time are all kept" sh -c "test \"\$('$REV' agent threads | grep -c 'agent: At once')\" -eq 8"
check "resolve" sh -c "'$REV' agent resolve 1 && '$REV' agent resolve 3 && '$REV' agent threads | grep -q 'No open threads'"
check "a reply to no thread fails" sh -c "! '$REV' agent reply 99 nothing"
check "request-review" sh -c "'$REV' agent request-review 'ready' && cat '$FIX'/data/threads/*.json | grep -q '\"review_requested\": true'"
"$REV" agent stop

echo "== the agent's panel: a review proposed, accepted, discussed; a line explained"
# A fixture of its own, and a scripted model in place of a real one (tests/fake_model.c).
AFIX=$WORK/agent-fixture
"$HERE/make_fixture.sh" "$AFIX" >/dev/null || { echo "the fixture could not be made"; exit 1; }
"$(dirname "$REV")/fake_model" --stay --port-file "$OUT/model.port" >/dev/null 2>&1 &
MODEL=$!
for i in 1 2 3 4 5 6 7 8 9 10; do test -s "$OUT/model.port" && break; sleep 0.3; done
mkdir -p "$AFIX/data/config"
printf '{"ai": {"provider": "anthropic", "model": "test-model", "base_url": "http://127.0.0.1:%s", "api_key_env": "REV_TEST_AI_KEY"}}\n' \
    "$(cat "$OUT/model.port")" > "$AFIX/data/config/settings.json"
export REV_TEST_AI_KEY=test-key
"$HERE/run.sh" "$AFIX" "$(script agent.script)" </dev/null >"$OUT/agent-panel.log" 2>&1
check "the run ended well" test $? -eq 0
ALOG=$AFIX/requests.log
TALK=$AFIX/data/agent/acme--widgets--7.json
check "the panel was drawn" picture agent-review.bmp
check "the review was asked of the model" grep -q '"text": "Review this pull request"' "$TALK"
check "Review with agent, in the menu of the pull request, asked again" test "$(grep -c '"text": "Review this pull request"' "$TALK")" -eq 2
check "a proposal edited in the panel keeps the person's text with the conversation" grep -q '"body": "Please cover the empty name too."' "$TALK"
check "and the edited text is the draft accepted" sh -c "cat '$AFIX'/data/drafts/*.json | grep -q 'Please cover the empty name too.'"
check "the edited proposal was drawn" picture agent-edited.bmp
check "its proposals are kept with the conversation" grep -q 'rev-comment path=\\"docs/notes.md\\" line=\\"1\\"' "$TALK"
check "the accepted proposal was sent with the review" grep -q '"path": "docs/notes.md", "line": 1, "side": "RIGHT", "body": "This line needs a test."' "$ALOG"
check "what was said about the second went to the model" grep -q '"text": "On proposal 2: Ask for a test instead."' "$TALK"
check "and the proposal, written again, was sent on its two lines" grep -q '"line": 2, "side": "RIGHT", "start_line": 1, "start_side": "RIGHT", "body": "Please add a test for this line."' "$ALOG"
check "the proposed summary is the text of the review" grep -q '"event": "COMMENT", "body": "Good, with two remarks."' "$ALOG"
check "nothing else was sent: one review" test "$(grep -c 'POST /repos/acme/widgets/pulls/7/reviews' "$ALOG")" -eq 1
check "a changed setting was drawn in the conversation, with Undo" picture agent-undo.bmp
check "and Undo took its mark away" sh -c "! grep -q '\"text\": \"Follow o' '$TALK'"
check "the key of the model is in no file" sh -c "! grep -rq 'test-key' '$AFIX/data'"
git -C "$AFIX/work" status --short > "$OUT/agent-before.txt"
"$HERE/run.sh" "$AFIX" "$(script agent-local.script)" review "$AFIX/work" </dev/null >"$OUT/agent-local.log" 2>&1
check "the local run ended well" test $? -eq 0
check "a proposal accepted in a local review is a comment of the person" sh -c "cat '$AFIX'/data/threads/*.json | grep -B2 -A12 '\"line\": 1' | grep -q '\"body\": \"This line needs a test.\"'"
check "a line was explained" sh -c "cat '$AFIX'/data/agent/local-*.json | grep -q '\"text\": \"Explain src/main.c:4\"'"
check "and the answer shown" sh -c "cat '$AFIX'/data/agent/local-*.json | grep -q 'It adds a greeting'"
check "the panel was made wider by its edge, and the width kept" grep -q '"agent_width": 600' "$AFIX/data/state.json"
check "following the agent was marked in the conversation" sh -c "cat '$AFIX'/data/agent/local-*.json | grep -q '\"text\": \"Follow on\"'"
check "and the agent read the lines it was followed to" sh -c "cat '$AFIX'/data/agent/local-*.json | grep -q 'Lines 4 and 5 were read.'"
check "a click in the page stopped following" sh -c "cat '$AFIX'/data/agent/local-*.json | grep -q '\"text\": \"Follow off\"'"
check "the notes say when they were said" sh -c "cat '$AFIX'/data/agent/local-*.json | grep -q '\"at\": [0-9]'"
check "the followed lines were drawn" picture agent-follow.bmp
# From the field of a comment, on a conversation and comments started again.
rm -rf "$AFIX/data/agent" "$AFIX/data/threads" "$AFIX/data/state.json"
"$HERE/run.sh" "$AFIX" "$(script agent-compose.script)" review "$AFIX/work" </dev/null >"$OUT/agent-compose.log" 2>&1
check "the run from a comment's field ended well" test $? -eq 0
check "what was written in a comment's field was asked of the agent, about its line" sh -c "cat '$AFIX'/data/agent/local-*.json | grep -q '\"text\": \"src/main.c:4: Why five?\"'"
check "a review of the line was asked from the same field" sh -c "cat '$AFIX'/data/agent/local-*.json | grep -q '\"text\": \"Review src/main.c:4\"'"
check "and it came back as proposals" sh -c "cat '$AFIX'/data/agent/local-*.json | grep -q 'rev-comment path='"
check "asking left no comment behind" sh -c "! cat '$AFIX'/data/threads/*.json 2>/dev/null | grep -q 'Why five'"
check "the worktree is as it was" sh -c "git -C '$AFIX/work' status --short | cmp -s - '$OUT/agent-before.txt'"
# An MCP server of the settings: Rev Agent is offered only the tool allowed, and calls it.
rm -rf "$AFIX/data/agent" "$AFIX/data/state.json"
printf '{"ai": {"provider": "anthropic", "model": "test-model", "base_url": "http://127.0.0.1:%s", "api_key_env": "REV_TEST_AI_KEY"}, "mcp": {"fake": {"command": ["%s"], "env": {"FAKE_MCP_WORD": "$REV_TEST_MCP_WORD", "FAKE_MCP_MARK": "%s"}, "tools": ["echo"]}}}\n' \
    "$(cat "$OUT/model.port")" "$(dirname "$REV")/fake_mcp" "$OUT/mcp-mark" > "$AFIX/data/config/settings.json"
export REV_TEST_MCP_WORD=pong
"$HERE/run.sh" "$AFIX" "$(script agent-mcp.script)" review "$AFIX/work" </dev/null >"$OUT/agent-mcp.log" 2>&1
check "the run with an MCP server ended well" test $? -eq 0
check "Rev Agent was offered the allowed tool of the server" sh -c "cat '$AFIX'/data/agent/local-*.json | grep -q 'tools: [^\"]*fake__echo'"
check "and not the other" sh -c "! cat '$AFIX'/data/agent/local-*.json | grep -q 'delete_everything'"
check "the tool was called, with the server's environment from Rev's" sh -c "cat '$AFIX'/data/agent/local-*.json | grep -q 'mcp said: ping pong'"
check "the tool not allowed was never called" test ! -e "$OUT/mcp-mark"
check "the panel with the server's answer was drawn" picture agent-mcp.bmp
kill $MODEL 2>/dev/null
wait $MODEL 2>/dev/null

echo "== the status bar: the meters, the performance and telemetry panels"
TFIX=$WORK/telemetry-fixture
"$HERE/make_fixture.sh" "$TFIX" >/dev/null || { echo "the fixture could not be made"; exit 1; }
mkdir -p "$TFIX/data/config"
# No editor: an exported file is not handed to a program of the person's.
echo '{"telemetry": true, "editor": ""}' > "$TFIX/data/config/settings.json"
"$HERE/run.sh" "$TFIX" "$(script telemetry.script)" </dev/null >"$OUT/telemetry.log" 2>&1
check "the run with telemetry ended well" test $? -eq 0
check "the performance panel was drawn" picture performance.bmp
if [ "$(uname)" = Darwin ]; then
    check "the telemetry panel is in the View menu" grep -q '^menu View > Telemetry: chosen' "$OUT/telemetry.log"
    check "Agent Panel is grey on the inbox" grep -q '^menu View > Agent Panel: disabled' "$OUT/telemetry.log"
fi
check "the telemetry panel was drawn" picture telemetry.bmp
check "Export wrote what was measured" sh -c "grep -q '\"format\": *\"rev-telemetry\"' '$TFIX'/data/telemetry/telemetry-*.json"
check "the delay from an input to its frame was measured" sh -c "grep -q 'input to frame' '$TFIX'/data/telemetry/telemetry-*.json"
check "and the requests to the server" sh -c "grep -q '\"github\"' '$TFIX'/data/telemetry/telemetry-*.json"
check "a session that ended well leaves no lock" sh -c "test -d '$TFIX/data/diagnostics' && ! ls '$TFIX'/data/diagnostics/session-*.lock >/dev/null 2>&1"
check "without telemetry in the settings nothing is written" sh -c "! test -e '$FIX/data/diagnostics' && ! test -e '$FIX/data/telemetry'"

for log in "$OUT"/*.log; do
    if grep -q "ERROR: \(Address\|UndefinedBehavior\)Sanitizer\|runtime error:" "$log"; then
        echo "  FAIL  sanitizer report in $log"; FAILED=1
    fi
done
if [ $FAILED -eq 0 ]; then echo "smoke: ok"; else echo "smoke: FAILED (logs and pictures in $OUT)"; fi
exit $FAILED
