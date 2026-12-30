# Inbox

The inbox is the first tab: the pull requests and issues GitHub notified you about, kept on
this computer. Their discussions are fetched ahead, and so are the diffs of pull requests, so
that opening one does not wait for the network.

## Using it

### What is in it

- Every unread GitHub notification about a pull request or an issue.
- Your own open pull requests and issues, when those switches are on in Settings > Inbox.
- Anything you added with **Add to inbox** from its page.

Items are in groups (see [inbox-rules.md](inbox-rules.md)), newest activity first inside each.

A row shows the state (open, draft, merged, closed), the title, when it last changed and, at
its left, a blue dot when something is new since you last marked it Done or you have not opened
it. Its second line has the repository and number, then one label for each reason the item is
there:

| Label | Meaning |
| --- | --- |
| `@` mentioned | You were mentioned |
| An eye, review requested | You are among the reviewers asked, by name. Before Rev has read the pull request, it shows what the notification says, which may be a request to a team |
| Two people, team review | A team is asked to review, you are not named, and you have not reviewed it |
| A green check, approved | You approved it |
| A red cross, changes requested | You asked for changes |
| A pencil, reviewed | You reviewed it with comments only |
| A blue dot on one of these three | Commits came after your review; the tooltip says how many, and when you reviewed |
| A speech bubble, "4 new" | Comments since you last marked it Done |
| A file with changes, new changes | New commits since you last marked it Done; click it for "New changes" |
| A clock, later | Saved for later |

A label is yellow when what it says is new, and grey once you have seen it. When a row is too
narrow for all the names, the last labels keep only their icon; the tooltip says the rest.

### The preview pane

`S` shows or hides a pane with the discussion of the selected item. `J` and `K` move through
the list and the pane follows. `W` gives the keys to the pane, so that `J`, `K`, `N`, `P` and
the reply box work there; `W` again gives them back.

In the pane you can reply to a thread, comment, resolve, merge or close without opening the
item. Its header has Done, Later and Open.

| Key | What it does |
| --- | --- |
| Enter | Open the item in a new tab |
| `C` | Open a pull request's Changes in a new tab |
| `M` | The item's menu |

### Done and Later from a row

Under the pointer, a row shows a strip of two buttons at its right edge, over its time: Later
(Unmark, on a row saved for later) and Done. They do what Shift `L` and Shift `D` do, on that
row, without choosing it first or going to the buttons of the preview pane. Their icons and
colors are not those of a label, where a check means approved and a clock saved for later.

| Button | What it does |
| --- | --- |
| A moon, Later | Saves the item for later (Shift `L`) |
| An inbox, Unmark | Puts an item saved for later back in the inbox (Shift `L`) |
| A box, Done | Done (Shift `D`) |

### Done

Shift `D`, or the Done button, removes the item from the inbox and marks its notification as
done on GitHub. The second part goes through the [outbox](sync.md), so it works offline.

Submitting a [review](reviews.md) of a pull request does the same by itself: a review given is
the item dealt with.

Done is not final: when something new happens, GitHub notifies again and the item comes back.
What happened since then is marked with a blue dot in the discussion, and `N` and `P` walk
through it.

### New changes

Rev remembers the commit a pull request was at when you marked it Done. When it comes back with
new commits, the row shows a file icon: click it to open, in a new tab, the diff of only what
changed since. "Show all changes" in that tab goes back to the whole pull request.

### Later

Shift `L` marks an item for later: it moves to the end of its group, with a clock, and stays
there until you mark it Done or press Shift `L` again. Items marked later are ordered by when
you marked them.

### Filtering by repository

`F` (or View > Filter Inbox by Repository… in the menu bar) shows a field above the list. Type
a repository's name or a part of it, `owner/repo`, `owner/` or just `repo`: the list keeps
only the items whose repository contains that text, whatever the case of the letters. The
field shows how many are left (`3 of 51`); the groups and their counts follow.

| Key | What it does |
| --- | --- |
| `F` | Show the field and type in it |
| Enter | Keep the filter and give the keys back to the list (`J`, `K`, Shift `D`…) |
| Escape | In the field: leave it. Out of it: Clear, which removes the filter and hides the field |

The filter stays while you open items and come back. It is not saved: a new start shows the
whole inbox. The number on the Inbox tab does not change.

### When it is updated

GitHub is asked every 60 seconds, and at once with Cmd `R` or Refresh in the
[sync panel](sync.md).

GitHub does not send a notification for everything: a pull request whose review was asked of a
team, or one of your own, can be merged or closed without one. So each time, Rev also asks in
one request whether what is in the inbox is still open, a draft, merged or closed, and fetches
again what changed. A row therefore shows the right state within a minute.

### When it is empty

An inbox with nothing in it shows, in place of the list and the preview, the logo, "All caught
up" ("Checking GitHub…" while it asks) and what can be done from there. A row is chosen with a
click; its key is at the right, and is yours when [keymap.json](keymap.md) changed it.

| Row | Key | What it does |
| --- | --- | --- |
| Open a Repository or a Pull Request | Cmd `T` | The launcher (see [navigation.md](navigation.md)) |
| Review a Local Repository | Cmd `O` | Picks a folder and opens its [local review](local-review.md) |
| Refresh | Cmd `R` | Asks GitHub again |
| Open Settings | Cmd `,` | `settings.json` in a tab (see [settings.md](settings.md)) |
| Open Keymap | | `keymap.json` in a tab |
| Shortcut Hints | `/` | Shows or hides the keys beside the buttons |

Under **Recent** are the five repositories opened last, GitHub's and local: a click opens the
repository's page, or the local review, in a new tab.

## Limits

- The rows of the empty inbox are chosen with the pointer or with their own keys: there is no
  cursor to move among them. An inbox whose filter matches nothing says "Nothing matches"
  instead.
- `make test` empties the inbox, checks that it was drawn and chooses Open Settings from it.
  The other rows and Recent were only looked at in a picture.

- The buttons of a row show only under the pointer: on a touch screen, or with the keyboard,
  there are Shift `D` and Shift `L`. `make test` marks an item Later and then Done with them;
  Later of an item already marked later was not tried.
- Which labels a row gets has a unit test. How they are drawn, and the labels that keep only
  their icon in a narrow row, were only looked at in a picture.
- Notifications that are not about a pull request or an issue (releases, discussions, security
  alerts, CI runs) are not shown.
- Only unread notifications are fetched: what you already read on github.com before starting
  Rev does not appear, unless it is your own or you add it.
- Up to 400 notifications and 50 of your own pull requests and 50 of your own issues.
- The filter looks at the repository's name only, not at titles, authors or labels, and takes
  one text: to see two repositories apart from the rest, use [groups](inbox-rules.md).
- The filter was looked at in pictures taken by a script, on a fixture with one repository; no
  check of `make test` covers it.
- Team mentions are recognised from GitHub's reason for the notification, not by reading team
  membership.
- Only the state is asked for every minute. What else changes without a notification (a new
  commit, a comment, a review by someone else) shows when the item is opened or refreshed.
  The states of at most 100 items are asked; a larger inbox has the others checked only by
  their notifications. The request was run against the stand-in only, never against GitHub.
- Two people means that a team is among the reviewers asked: Rev does not read which teams you
  are in, so it may be a team you do not belong to. Your own review shows only when no one asks
  you again; when you are asked again the eye takes its place. A dismissed review is not shown.
  The commits after your review are counted from the time GitHub gives each commit, which can
  be earlier than its push. Unit tests cover what the row shows; the drawing was only looked
  at in a picture, against a stand-in changed by hand, and no check of `make test` covers it.
