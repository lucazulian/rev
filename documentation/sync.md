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
| A pull request or issue in the inbox | When a notification says it changed |
| A page you open | When it opens, unless it was fetched in the last moments |
| A repository's copy | See [repositories.md](repositories.md) |

Everything fetched is kept on disk, so Rev starts with the inbox and the discussions it had,
before GitHub answers. When a fetch fails, the panel says why and what was fetched before stays
on screen.

### To GitHub

Everything you do that changes something on GitHub goes into the outbox first and is sent in
the background, in order:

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
| Sending… | It is being sent |
| Will try again: *reason* | A temporary failure (no network, a server error, a rate limit). It is retried by itself after 4, 8, 16, 32 and then 64 seconds, up to eight times |
| Failed: *reason* | GitHub refused it, or the retries ran out. It stays until you decide |

A failed entry has **Retry** and **Discard**. Click an entry to go to the pull request or issue
it belongs to.

The outbox is saved on disk: closing Rev, or losing the network for a day, loses nothing. What
was waiting is sent when Rev runs again.

## Limits

- Entries are sent one at a time, in the order they were made; a waiting retry does not hold
  back the entries after it.
- Discarding an entry discards what you wrote: a discarded review's comments do not return to
  drafts.
- There is no way to edit an entry that failed; discard it and write it again.
- Rev does not use webhooks or a server: changes on GitHub are seen at the next poll, up to a
  minute later.
- GitHub's rate limits apply to your token. A very large inbox fetched for the first time can
  reach them; the fetch then resumes at the next poll.
