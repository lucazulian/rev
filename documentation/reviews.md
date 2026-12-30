# Reviews

Comments on the lines of a pull request are collected as drafts and sent together, as one
review, when you submit it.

## Using it

### Draft comments

A comment made on a line of the Changes (Shift `C`, see [changes.md](changes.md)) is saved as a
draft: it shows under its line with a **Draft** label and Edit and Delete buttons. Nobody else
sees it yet. Drafts are kept on this computer and survive restarts.

The Review button in the header shows how many there are: "Review (3)".

Replies to existing threads and general comments in the discussion are not drafts: they are
sent at once (see [pull-requests.md](pull-requests.md)).

### Suggesting an edit

Shift `E` on a line opens a comment that already holds a suggestion block with the line's text:

````
```suggestion
    w->name = strdup(name);
```
````

Change the text inside to what the line should be. With several lines selected (hold Shift `C`
first), write the block yourself: it replaces all the lines the comment is on. The author can
apply the suggestion on github.com.

### Submitting

The Review button, or `R` in Changes and Commits, opens the dialog:

- the list of drafts, each with Delete. All of them are there: past six the list scrolls, and
  the drafts that hold the review back are first;
- a summary, optional, in Markdown;
- the kind: **Comment**, **Approve** or **Request changes**. On your own pull request only
  Comment is offered, as on GitHub.

**Submit review** (Cmd Enter) hands the review to the [outbox](sync.md): the dialog closes at
once and the review is delivered in the background. Until GitHub has it, the Discussion shows
it as one card marked "Sending…" that says how many comments it holds; the drafts themselves
leave Changes, and come back there as ordinary threads when the pull request is fetched again
after GitHub took the review. A review needs at least a summary, a draft, or to be an approval.

Submitting a review also marks the item [Done](inbox.md#done), when it is in the inbox: it
leaves the inbox and its notification is marked as done on GitHub, as with Shift `D`. Rev says
"marked Done" with the review. It comes back when something new happens.

If the outbox cannot be saved, the review is not queued: Rev says so and why, the dialog stays
open, and the drafts are kept as they were, to be submitted again.

A review with drafts is submitted only after each was checked against the pull request's
diff, at the commits GitHub last gave. The dialog reads that diff itself, from any tab and
from the page of one commit, whether or not Changes was opened; while it does, it says
"Checking the comments against the diff…" and Submit review waits. When the diff cannot be
made, it says why, fetches the commits once, and checks again when they arrive. A draft can
be deleted at any time.

### When the code changed under a comment

A pull request can change after you commented: a force-push, a new commit. Rev looks for each
comment's line again.

| Label | Meaning | What you can do |
| --- | --- | --- |
| Code changed | The line moved or was edited; the comment was placed where its text is now | **Show original** shows the lines it was made on |
| Detached | The line is gone. The comment is shown at the end of its file | Read it against the original lines |

A draft that is detached cannot be sent: GitHub would refuse a comment on a line that is not in
the diff. The dialog lists such drafts first, in red, says how many there are, and does not
submit until each is:

- **Repositioned**: press Reposition, then click the line it belongs to now (Escape cancels).
  From the dialog, Reposition goes to Changes; it is offered there once Changes was opened on
  this page, and not on the page of one commit;
- **edited** so that it stands on its own, and repositioned;
- or **deleted**, in Changes or in the dialog. A draft whose file left the diff is shown
  nowhere in Changes: the dialog is where it is deleted.

## Limits

- Suggestions cannot be applied or committed from Rev.
- A review cannot be dismissed, and a submitted review cannot be edited.
- A submitted review always marks the item Done: there is no setting to keep it in the inbox.
  **Add to inbox**, from its page, puts it back.
- A draft is tied to one pull request on one computer: it is not saved on GitHub as a pending
  review, so it does not show on github.com or on another machine until submitted.
- Comments on a whole file (without a line) are not supported.
- The drafts are checked against the copy of the repository Rev keeps. While it has none (a
  repository over 100 MB never fetched), a review with drafts cannot be submitted: the dialog
  says to open Changes, which offers to fetch it.
- A draft made on the page of one commit keeps that commit's line number, and is checked
  against the diff of the whole pull request: when later commits moved the line, it can be
  held as detached, or sit on another line of the same number.
- A comment spanning several lines must stay inside one hunk: GitHub takes no other. Lines
  selected across two hunks open no comment, and Rev says why. A draft kept from before on
  such lines is held back in the dialog like one on lines that are gone: reposition or delete
  it.
- While a comment on a line is being written and the diff is read again (the author pushed),
  the comment follows its file. When its line is no longer in the diff the field closes, Rev
  says so, and the text comes back in the next comment opened in that view; it is lost when
  the tab is closed first.
- A draft that cannot be written to the data folder is not made: Rev says why and the comment
  stays open with its text. A draft deleted, or the drafts of a review just submitted, are
  gone from the view even when their file could not follow: Rev says they may come back at
  the next start.
