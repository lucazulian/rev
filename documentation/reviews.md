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

- the list of drafts, each with Delete;
- a summary, optional, in Markdown;
- the kind: **Comment**, **Approve** or **Request changes**. On your own pull request only
  Comment is offered, as on GitHub.

**Submit review** (Cmd Enter) hands the review to the [outbox](sync.md): the dialog closes at
once, the drafts become ordinary threads marked "Sending…", and the review is delivered in the
background. A review needs at least a summary, a draft, or to be an approval.

### When the code changed under a comment

A pull request can change after you commented: a force-push, a new commit. Rev looks for each
comment's line again.

| Label | Meaning | What you can do |
| --- | --- | --- |
| Code changed | The line moved or was edited; the comment was placed where its text is now | **Show original** shows the lines it was made on |
| Detached | The line is gone. The comment is shown at the end of its file | Read it against the original lines |

A draft that is detached cannot be sent: GitHub would refuse a comment on a line that is not in
the diff. The dialog says so and does not submit until each such draft is:

- **Repositioned**: press Reposition, then click the line it belongs to now (Escape cancels);
- **edited** so that it stands on its own, and repositioned;
- or **deleted**.

## Limits

- Suggestions cannot be applied or committed from Rev.
- A review cannot be dismissed, and a submitted review cannot be edited.
- A draft is tied to one pull request on one computer: it is not saved on GitHub as a pending
  review, so it does not show on github.com or on another machine until submitted.
- Comments on a whole file (without a line) are not supported.
- A comment spanning several lines must stay inside one hunk.
