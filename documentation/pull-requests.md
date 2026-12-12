# Pull requests and issues

A pull request has three sections: Discussion (`D`), Changes (`C`) and Commits (`O`). An issue
has only its discussion. This page is about the discussion, the status card and merging; the
diff is in [changes.md](changes.md) and reviewing in [reviews.md](reviews.md).

## Using it

### The header

The title, the state (Open, Draft, Merged, Closed), who wants to merge which branch into which,
and the lines added and removed. On the right:

| Button | What it does |
| --- | --- |
| Review | Opens the [review dialog](reviews.md); it shows the number of draft comments |
| Done (Shift `D`) | Removes the item from the inbox. When it is not in the inbox the button is **Add to inbox** |
| `⋯` (`M`) | The menu: Done, Mark for later, Add to inbox, Refresh, Copy GitHub link, Open on GitHub |

### The discussion

From top to bottom, in the order things happened:

- the description;
- comments, as cards;
- reviews, with their summary and, under each, the threads it started;
- commits, as one line each: click one to see its diff;
- events, as one line each: review requests, labels, assignments, renames, merges, closes.

What is new since you last marked the item Done has a blue dot and a blue border. `N` and `P`
jump to the next and previous new entry.

| Key | What it does |
| --- | --- |
| `J`, `K` | Scroll |
| Ctrl `D`, Ctrl `U` | Half a page |
| Ctrl `K`, Ctrl `J` | The top, the bottom |
| `N`, `P` | Next, previous new activity |
| `R` | Write a comment |

### Threads

A thread of review comments shows the file and line it is on, the lines it was made on, and its
comments.

| Action | How |
| --- | --- |
| Reply | The Reply button, or Shift `C` with the cursor on it; Cmd Enter sends |
| Resolve, unresolve | The button, or Shift `S` |
| See it in the diff | Click its file and line: the Changes open at that line |

Resolved threads are folded to one line; click it to open the thread.

Replies and resolutions are sent in the background: the reply shows at once, marked
"Sending…", and the [outbox](sync.md) delivers it.

### Commenting

The box at the bottom takes Markdown. Cmd `P` shows it rendered, Cmd Enter sends it. Next to
Comment is **Close pull request** (or issue); with text in the box it becomes "Comment and
close". A closed item has **Reopen**.

General comments, unlike comments on lines of the diff, are sent at once: they are not part of
a review.

### The status card

Below the discussion of an open pull request:

| Row | What it shows |
| --- | --- |
| Checks | How many passed, failed and are pending; the failed ones by name. Click one to open it on GitHub |
| Reviews | Who approved, who asked for changes, who was asked and has not answered |
| Comments | How many threads are unresolved |
| The state | Ready to merge; can be merged with checks failing; conflicts with the base; out of date with the base; merging is blocked; still a draft |

### Merging

The merge button names the method: Squash and merge, Create a merge commit, or Rebase and
merge. The arrow beside it chooses another, among those the repository allows; the choice is
kept until Rev is closed. Shift `M` merges.

The button is green when GitHub says the pull request is ready. It can be pressed when it is
not: GitHub then accepts or refuses, and a refusal shows in the [outbox](sync.md).

A draft has **Ready for review** instead, for its author and for people who can push.

The merge is sent in the background. Until it is done the card says "Merging… (in the outbox)".

### Commits

The Commits section lists the pull request's commits; those made since you last marked it Done
have a blue dot. Enter or a click opens a commit's diff; Cmd Enter in a new tab. Comments made
in a commit's diff go to the same review.

### Refreshing

A page is fetched when it opens and whenever a notification says it changed. Cmd `R` fetches it
now. When a fetch fails, what was fetched before stays on screen.

## Limits

- No merge queue and no auto-merge.
- The commit message of a merge cannot be edited: GitHub's default is used.
- The title, the description, labels, assignees, reviewers and milestones cannot be changed
  from Rev.
- Comments cannot be edited or deleted after they are sent, and there are no reactions.
- Pull requests and issues cannot be created from Rev.
- Images in Markdown are shown as links.
- Up to 1000 timeline entries, 2000 review comments and 300 commits per item are read.
- Branch protection rules are not read: "Merging is blocked" does not say by which rule.
