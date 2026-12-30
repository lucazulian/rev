# Pull requests and issues

A pull request has four sections: Discussion (`D`), Changes (`C`), Commits (`O`) and Checks
(`X`). An issue has only its discussion. This page is about the discussion, the status card,
merging and the checks; the diff is in [changes.md](changes.md) and reviewing in
[reviews.md](reviews.md).

## Using it

### The header

The title, the state (Open, Draft, Merged, Closed), who wants to merge which branch into which,
and the lines added and removed. On the right:

| Button | What it does |
| --- | --- |
| Review | Opens the [review dialog](reviews.md); it shows the number of draft comments |
| Done (Shift `D`) | Removes the item from the inbox. When it is not in the inbox the button is **Add to inbox** |
| `⋯` (`M`) | The menu: Done, Mark for later, Add to inbox, Refresh, Edit title (`E`), Review with agent (a pull request: opens the [agent's panel](agent.md) and asks it for a review; while the agent works it only says so), Copy GitHub link, Open on GitHub |

**Open on GitHub**, at the top right beside the path, opens the pull request or issue in the
browser.

### Editing the title and the description

**Edit title**, in the menu, turns the title into a field: Enter or **Save** keeps it, Escape or
**Cancel** leaves it as it was. An empty title is refused. **Edit**, at the top right of the
description, turns it into a box: Cmd Enter or **Save** keeps it. Both are there for the author
and for people who can push to the repository.

### Labels and assignees

Above the discussion, the labels, then the assignees with their avatars. For people who can
triage the repository (triage, push, maintain or admin), **Edit labels** (or **Add labels**) and
the **Edit** beside the assignees open a list of what can be chosen: the repository's labels,
or the people who can be assigned. What is chosen is checked. Typing narrows the list; a click
gives one or takes it off at once, and Enter does it to the first that matches. Escape or a
click outside closes the list.

### The discussion

From top to bottom, in the order things happened:

- the description;
- comments, as cards;
- reviews, with their summary and, under each, the threads it started;
- commits, as one line each: click one to see its diff;
- events, as one line each: review requests, labels, assignments, renames, merges, closes.

What is new since you last marked the item Done has a blue dot and a blue border. `N` and `P`
jump to the next and previous new entry.

### Editing and deleting your comments

Your own comments have **Edit** at the top right, and **Delete** beside it: general comments,
the comments of threads (in the Discussion and in the Changes) and the summaries of your
reviews. Edit puts the text in a box: Cmd Enter or **Save** keeps it, Escape or **Cancel**
leaves it. An empty comment is refused: delete it instead. Delete asks first, under the
comment: "Delete this comment? It cannot be undone." A review's summary can be edited, not
deleted.

Every change of this page (a title, a description, a comment edited or deleted, a label, an
assignee, auto-merge, the branch updated) goes through the [outbox](sync.md). It shows at once,
marked "Saving…" while it waits; a change that failed is not shown, and the comment says "Not
saved: see the outbox" or "Not deleted: see the outbox". Once GitHub took it, it stays shown
until the page is fetched again, then GitHub's data is shown. A label or an assignee clicked
twice before it left cancels the two: nothing is sent.

### Images and avatars

The author of the description, of a comment, of a review and of each comment of a thread is
shown with their avatar, round; the header shows the author's. Until it arrives, and when there
is none, a circle with the first letter of the login takes its place.

Images in Markdown, written `![text](address)` or as an HTML `<img>` tag, are shown where they
are written: as wide as the file, or as the tag's `width`, in points, and never wider than the
column or taller than 640 points. An image no taller than a line (a badge) sits in the text; a
taller one has a line of its own. Clicking an image opens its link, or the image itself when it
has none. Until an image arrives, and when it cannot be had, it is shown as a link, as before.
An SVG is shown at the size its file gives.

### HTML in comments

Comments written by tools often carry HTML. Rev reads the parts that matter, as GitHub does:

- `<details>` with its `<summary>`: the summary, with a chevron, stands for the section, which
  starts closed. Clicking the summary opens it or closes it again. Sections inside sections
  work the same way. Rev remembers the last 128 opened while it runs.
- `<picture>`: the image of its `<source>` for `prefers-color-scheme: dark` in the dark theme,
  its `<img>` otherwise.
- `<strong>` and `<b>` are bold, `<em>` and `<i>` italic.
- The `<dl>` and `<dd>` lines that only lay out a `<details>` are left out, with the `<br>`
  right after `<dd>`.

A link's underline runs under the spaces between its words.

A block of code shows **Copy** at its top right while the pointer is over it: it copies the
code, without the block's fences, and says "Copied" for two seconds. The same holds for code
in the agent's panel and in the preview of a comment.

Pictures are downloaded in the background, a few at a time, from any `https` address (and
`http` to this machine, for the tests), and kept in `images/` of the
[data folder](storage.md): each is downloaded once. The token is never sent with them. An
avatar is asked for by login: from `avatars.githubusercontent.com` for github.com, from
`HOST/<login>.png` for an installation of your own.

A picture attached to a private repository (`github.com/user-attachments/assets/<id>`) can only
be read there by a signed-in browser. For a private repository Rev also asks GitHub, with one
GraphQL request per fetch of the item, for the HTML of the description, the comments and the
reviews: in it each such picture has a signed address, valid for a few minutes, from which it is
downloaded. The picture is kept under its first address, so once downloaded it does not depend
on the signature any more.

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

### Reactions

Under the description, every comment, every review with a summary and every comment of a
thread is a row of reactions, as on GitHub: the face, then each reaction given, with how many
gave it. Yours are blue. The same rows are in the Changes, under the comments of a thread, and
in the preview pane of the inbox.

| Action | How |
| --- | --- |
| Add a reaction | Click the face: a menu of the eight reactions GitHub takes (thumbs up, thumbs down, laugh, hooray, confused, heart, rocket, eyes); click one. Escape or a click outside closes it |
| Give one already there | Click its count |
| Take yours back | Click your count, which is blue, or choose it again in the menu, where it is marked |

Under the pointer a count says who gave it, as far as Rev knows: "You and 2 others reacted with
thumbs up". The face is not there where GitHub takes no reaction, as in a locked conversation.

A reaction shows at once and goes through the [outbox](sync.md), like a reply. Clicking it
again before it left cancels the two: nothing is sent.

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
| Checks | How many passed, failed and are pending; the failed ones by name. Click the row for the [Checks](#checks) section, or a failed one for its log there |
| Reviews | Who approved, who asked for changes, who was asked and has not answered |
| Comments | How many threads are unresolved |
| The state | Ready to merge; can be merged with checks failing; conflicts with the base; out of date with the base; merging is blocked; still a draft |
| Auto-merge | When it is on: "Auto-merge is on", and the method it will use once the requirements are met |

### Merging

The merge button names the method: Squash and merge, Create a merge commit, or Rebase and
merge. The arrow beside it chooses another, among those the repository allows; the choice is
kept until Rev is closed. Shift `M` merges, at once and without a question. The key is heard
on the pull request's own page only, not from the preview pane of the inbox; there the button
is clicked. When the repository's answer allows no method, the card says so in place of the
button.

The button is green when GitHub says the pull request is ready. It can be pressed when it is
not: GitHub then accepts or refuses, and a refusal shows in the [outbox](sync.md).

A draft has **Ready for review** instead, for its author and for people who can push.

The merge is sent in the background. Until it is done the card says "Merging… (in the outbox)".

**Enable auto-merge** asks GitHub to merge the pull request by itself, with the method on the
merge button, once its checks and reviews allow it. It is there when the repository allows
auto-merge and the pull request cannot be merged at once (GitHub refuses auto-merge then).
When it is on the button is **Disable auto-merge**.

A pull request out of date with its base has **Update branch** (Shift `U`, on the pull request's
own page): GitHub merges the base into its branch. Rev sends the head it shows, so GitHub refuses
when the branch moved in the meantime. Until it is done the card says "Updating the branch…".

Merging, auto-merge and Update branch are there for people who can push to the repository.

### Commits

The Commits section lists the pull request's commits; those made since you last marked it Done
have a blue dot. Enter or a click opens a commit's diff; Cmd Enter in a new tab. Comments made
in a commit's diff go to the same review.

### Checks

The Checks section lists the checks of the pull request's last commit, in GitHub's order: each
with its state (passed, failed, running or waiting, skipped) and how long it ran, or has been
running. `J` and `K`, the arrows or a click choose one.

The checks are asked for again by themselves while the pull request is in the current tab:
every 10 seconds while one runs or waits, every 60 seconds otherwise, for one that starts
later. The status card and the count on the tab follow. When the last running check ends the
whole pull request is fetched again, since whether it can be merged may have changed. When
asking fails, the section says why above the list and shows the checks it had.

At the right is the chosen check: its state, **Open on GitHub** for its page, and its log.

- The log is there for a job of GitHub Actions that has ended. It is read as a person reads
  it: without the time each line starts with and without colors; a group is its name, and an
  error or a warning starts with "Error: " or "Warning: ", in red or yellow.
- The log of a job that failed opens at its first error; another opens at its start.
- The wheel and Ctrl `D` and Ctrl `U` scroll it; a sideways scroll shows the end of long lines.
- **Copy log** puts the whole text on the clipboard.
- When the log cannot be had (GitHub keeps it for a time only), the pane says why, with
  **Try again**.

### Refreshing

A page is fetched when it opens and whenever a notification says it changed. Cmd `R` fetches it
now. When a fetch fails, what was fetched before stays on screen. The checks alone are asked for
more often: see [Checks](#checks).

## Limits

- Checks: GitHub gives the log of a job only once the job has ended, so the log of a running
  job cannot be followed; its state and time are. The steps of a job are not listed, nor its
  annotations and artifacts. A check that is not a job of GitHub Actions (another application's,
  such as a review bot) has no log in Rev, only its page on GitHub. Commit statuses of the older
  API, which are not check runs, are not shown. Jobs cannot be run again or cancelled from Rev.
- Only the checks of the pull request in the current tab are asked for by themselves: not
  those of the inbox's preview nor of other tabs. A new commit is seen when the pull request is
  fetched again, not by the asking of checks. The first 300 checks of a commit are read.
- Of a log over 4 MB the end is shown, and of a line its first 2000 bytes. One log is kept in
  memory, that of the check last shown; none is kept on disk. Text of the log cannot be
  selected, only copied whole, and the paths it names are not links.
- The Checks section was checked against the stand-in for GitHub only: the log there is served
  directly, while github.com answers with a redirect to a signed address, which Rev follows
  without the token; that path was never run against github.com.
- No merge queue. Auto-merge uses the method of the merge button; its commit message is
  GitHub's default. Whether it is on is read from REST's `auto_merge`, without who turned it on.
- The commit message of a merge cannot be edited: GitHub's default is used.
- Merging asks no confirmation, and a merge cannot be taken back from Rev.
- Up to 64 resolved threads stay open at once, across all tabs: opening one more folds the
  one opened longest ago.
- Reviewers, milestones and projects cannot be changed from Rev. New labels cannot be made:
  only the repository's are offered, the first 300; the first 200 people who can be assigned.
  Whether the person can triage is read from the repository's `permissions`: when GitHub does
  not give them, nothing can be edited there.
- Update branch merges the base in; GitHub's rebase update is not offered.
- A review's summary cannot be deleted, as on GitHub. A change taken by GitHub is shown over its
  data for five minutes at most, or until the page is fetched again after it.
- Editing and deleting comments, the title and the description, labels, assignees, auto-merge
  and Update branch were checked against the stand-in for GitHub only, never against
  github.com.
- Reactions: Rev does not say who gave a reaction, only how many and whether you did; GitHub's
  website names them. They are read with one more GraphQL request per fetch of an item, for the
  description, the last 100 comments and the last 100 reviews with 100 comments each; a
  comment beyond those shows the counts of the REST answers, without saying which are yours, and
  so does every comment when that request fails or the item was cached by an older version.
  A comment is found by the node id GitHub's REST answers give it. A pending review's comments
  have none until the review is submitted. Reactions to commits are not shown. Reading,
  giving and taking back reactions were checked against the stand-in for GitHub only, never
  against github.com.
- Issues cannot be created from Rev. A pull request can, only from a
  [local review](local-review.md) of a branch already pushed.
- Only the first frame of an animated image is shown. SVG, JPEG, GIF and WebP are read on macOS
  only; elsewhere only PNG is, and the others stay links.
- The signed addresses of a private repository's pictures are read for the description, the
  last 100 comments and the last 50 reviews with 50 comments each; a picture only in an older
  comment, or in a thread's reply beyond those, stays a link. A signature lasts a few minutes:
  a picture not downloaded before it expires waits for the next fetch of the item. Relative
  addresses are not followed.
- Events and commits on one line have no avatar; a bot's avatar is the one of the account of
  the same name without `[bot]`. A picture that could not be had is asked for again only after
  Rev starts again.
- Images were checked against the stand-in for GitHub only (PNG, served over `http` on this
  machine). Against github.com, the GraphQL request was run by hand on a private repository and
  its signed address downloaded without a token; Rev itself downloading from github.com and its
  avatars has not been run by a check.
- Other HTML tags are left out, their text kept: no headings, tables or lists written in HTML,
  no `<details open>` (every section starts closed), no `<source>` chosen by size. Which
  sections are open is forgotten when Rev quits.
- Up to 1000 timeline entries, 2000 review comments, 500 reviews and 300 commits per item are
  read. They are the first GitHub lists, the oldest: on an item longer than that, the newest
  comments are the ones missing.
- Branch protection rules are not read: "Merging is blocked" does not say by which rule.
