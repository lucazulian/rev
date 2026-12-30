# Sync and the outbox

Rev keeps what it shows on this computer and talks to GitHub in the background. Reading never
waits for sending, and what you do is not lost when the network is.

## Using it

### The cloud

The cloud at the left of the [status bar](status-bar.md), or at the bottom right of the
window when the bar is hidden, shows the state, and beside it how many changes wait to be
sent: still, while nothing happens; marked while something is fetched or sent; red when
something could not be sent. Click it for the panel, which opens above it.

### From GitHub

The upper part of the panel says what the current tab uses (the inbox, a pull request, a
repository) and when it was last fetched. **Refresh** fetches it now; so does Cmd `R`.

| What | When it is fetched |
| --- | --- |
| Notifications, and your own pull requests and issues | Every 60 seconds, at start, and on Refresh |
| A pull request or issue in the inbox | When a notification says it changed. When that fetch fails, again at every poll while the notification is there, until it succeeds |
| The state of what is in the inbox (open, draft, merged, closed) | With the notifications: one request asks it for every item of the inbox that is not merged, and one whose state changed is fetched again |
| A page you open | When it opens, unless it was fetched in the last moments |
| The checks of the pull request in the current tab | Every 10 seconds while one runs or waits, every 60 seconds otherwise: one request. When the last one ends, the pull request is fetched again. See [pull-requests.md](pull-requests.md#checks) |
| A repository's copy | See [repositories.md](repositories.md) |

Everything fetched is kept on disk, so Rev starts with the inbox and the discussions it had,
before GitHub answers. When a fetch fails, the panel says why and what was fetched before stays
on screen.

### To GitHub

Everything you do that changes something on GitHub goes into the outbox first and is sent in
the background, one at a time, in order:

- general comments and replies to threads;
- reviews, with their comments;
- resolving and unresolving threads;
- reactions given and taken back (see [pull-requests.md](pull-requests.md));
- comments edited and deleted; titles and descriptions edited; labels and assignees given and
  taken off;
- merging, closing, reopening, marking a draft as ready, turning auto-merge on and off,
  updating a branch;
- creating a pull request from a [local review](local-review.md);
- marking a notification as done.

The interface does not wait: a comment shows at once, marked "Sending…", and loses the mark
when GitHub has it. The lower part of the panel lists what is still waiting, with its state:

| State | Meaning |
| --- | --- |
| Waiting | Its turn has not come |
| Waiting for the one before it | An earlier entry for the same pull request or issue has not been sent yet |
| Sending… | It is being sent |
| Will try again: *reason* | A temporary failure (see below). It is retried by itself after 4, 8, 16, 32 and then 64 seconds, up to eight times; **Retry** on an entry that failed starts the count again |
| Failed: *reason* | GitHub refused it, the retries ran out, or nobody knows whether GitHub took it. It stays until you decide |
| Made as *login*: only sent when they are connected | It was made while another account was connected. It is never sent as you |

A failed entry has **Retry** and **Discard**; an entry of another account has **Discard**.
Click an entry to go to the pull request or issue it belongs to; a pull request still to be
created has no page to go to. The panel lists eight entries, those that failed first, and says
how many more wait: they are listed as the ones before them go.

What happens after a failure depends on what is known of it:

| What went wrong | What Rev does |
| --- | --- |
| GitHub refused it (a status from 400 to 499, but a rate limit) | Failed |
| A rate limit (429, or 403 with a message that names a rate limit), or the request never left: the host was not found, or did not take the connection | Tried again by itself |
| No answer after the request left (the connection lost, the time limit of 30 seconds), or a server error (500 and above), for something that sets a state: an edit, a label, an assignee, a reaction, resolving, merging, closing, Done and the like | Tried again by itself: sending it twice changes nothing more |
| The same, for something that makes a new thing: a comment, a reply, a review, a pull request | Failed, with "GitHub may have taken it (*reason*): check there before retrying". Sent again by itself, it could be there twice |

The entries of one pull request or issue are sent in the order you made them. One that waits
to be tried again, or that failed, holds back those made after it for the same pull request or
issue, so that an older change never lands over a newer one; Retry or Discard the failed one to
let them go. Entries for other pull requests and issues go on meanwhile.

Each entry belongs to the account that was connected when you made it, and is only sent as that
account. After Disconnect and connecting as someone else, the entries of the first account stay
in the panel, unsent, until that account is connected again or you discard them. An entry
already being sent when you disconnect is sent as the account that made it.

The outbox is saved on disk: closing Rev, or losing the network for a day, loses nothing. What
was waiting is sent when Rev runs again. When you quit while an entry is being sent, Rev waits
for GitHub's answer to that one entry before closing (at most the time limit of a request), so
that what GitHub took is not sent again at the next start.

Nothing enters the outbox that could not be saved. When `outbox.json` cannot be written (a
full disk, for one), Rev says that it was not queued and why, sends nothing, and leaves what
you wrote where it was: the comment in its field, the review in its dialog with its drafts.

## Limits

- A failed entry holds back the later ones of its pull request or issue until you retry or
  discard it: they are not sent around it.
- Pull requests to create are not ordered among themselves: one waiting to be tried again does
  not hold back the next.
- Whether a request left is read from the words of the network's error (the host not found,
  the connection not taken). Any other failure without an answer counts as "may have been
  taken". This was only run against the stand-in for GitHub, over plain HTTP; the words curl
  gives for https were not seen in a test.
- An entry saved by an older Rev does not say whose it is: it is sent as whoever is connected.
- Rev that is killed, or crashes, while an entry is being sent does not record the answer: that
  entry is sent again at the next start.
- A fetch of an inbox item that failed is tried again only while Rev runs: after a restart the
  item shows what was fetched before until a new notification, a Refresh or opening it.
- The panel lists the first eight entries.
- Discarding an entry discards what you wrote: a discarded review's comments do not return to
  drafts.
- There is no way to edit an entry that failed; discard it and write it again.
- A button that only sends (Merge, Close, Resolve, a reaction, Done) and could not be queued
  is to be pressed again: Rev says it was not queued, and does not try again by itself. An item
  whose Done could not be queued stays in the inbox, so that it can be.
- A rate limit answered with 403 is told from a refusal by the words "rate limit" in GitHub's
  message, not by the headers of the answer. Only the stand-in's 429 was run by a check.
- When `outbox.json` cannot be saved after GitHub took an entry, the entry is sent a second
  time if Rev is closed before a later save works. See [storage.md](storage.md).
- Rev does not use webhooks or a server: changes on GitHub are seen at the next poll, up to a
  minute later; the checks of the pull request in the current tab, up to ten seconds later
  while one runs.
- GitHub's rate limits apply to your token. A very large inbox fetched for the first time can
  reach them; the fetch then resumes at the next poll.
