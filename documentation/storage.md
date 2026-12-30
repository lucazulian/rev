# Data on disk

Everything Rev keeps is in one folder. Nothing is stored on any server but GitHub's.

| System | Folder |
| --- | --- |
| macOS | `~/Library/Application Support/Rev` |
| Linux | `$XDG_DATA_HOME/rev`, else `~/.local/share/rev` |
| Any | The value of `REV_DATA_DIR`, when set |

Settings > About shows the folder in use.

## What is in it

| Path | What it holds |
| --- | --- |
| `state.json` | What Rev remembers by itself: the inbox's preview, the width of the agent's panel, recent repositories, the large repositories you agreed to copy |
| `config/` | `settings.json` and `keymap.json`, only when `REV_DATA_DIR` is set; otherwise they are in `~/.config/rev` (see [settings.md](settings.md)) |
| `token` | The personal access token, when you pasted one. Readable by you only. Absent when Rev uses the GitHub CLI: a token saved before is removed when a connection through the CLI succeeds |
| `inbox.json` | The items of the inbox: which are in it, marked later, when each was marked Done and at which commit |
| `outbox.json` | What is waiting to be sent to GitHub. See [sync.md](sync.md) |
| `cache/<owner>_<repo>_<number>.json` | A pull request or issue as GitHub last described it: the discussion, threads, checks. The launcher reads them all to find a pull request seen before |
| `images/` | The pictures of discussions and the avatars, as downloaded, one file each. See [pull-requests.md](pull-requests.md) |
| `repos/<owner>/<repo>.git` | The copy of a repository: a bare clone. See [repositories.md](repositories.md) |
| `review/<id>.json` | What you marked as reviewed, one file per pull request, per commit page, and per local worktree and branch |
| `drafts/` | Draft review comments, one file per pull request |
| `threads/<id>.json` | The comments of a local review, one file per worktree. Beside it, `<id>.json.lock`, an empty file Rev and `rev agent` lock while one of them changes the comments, and, while an agent listens, `<id>.json.agent` |
| `agent/<owner>--<repo>--<number>.json`, `agent/local-<id>.json` | The conversation with the agent beside a pull request or a local repository: what was said and when, the settings changed in it, which proposals were accepted or dismissed, and your own text for those you edited. See [agent.md](agent.md) |
| `agent/work/<owner>/<repo>/<number>` | The files of a pull request, for an external agent: a worktree of the copy Rev keeps |
| `programs/claude-agent-acp/<version>/` | Claude Agent as Rev downloaded it, the two newest versions; `rev.json` in it is the command to run. See [agent.md](agent.md) |
| `diagnostics/` | Only while `telemetry.diagnostics` is on: the session's lock, and the crash and hang reports, the newest 20. See [status-bar.md](status-bar.md) |
| `telemetry/telemetry-<time>.json` | What Export of the telemetry panel wrote |
| `ipc/` | The running application's process id, and requests from `rev review` waiting to be picked up |

The files are JSON, written whole and replaced atomically: a file is written beside the one
it replaces, flushed to the disk, then renamed over it, and keeps the permissions of the file it
replaces. The token file is made readable by you only before the token is written in it.

### When a file cannot be written

A full disk, or a folder that cannot be written to, does not pass unseen. Rev says "Could not
save *file*: *reason*" once for each file, and again only after a save of that file worked and
a later one failed. What depends on the save is not done as if it had worked:

- What would go to GitHub (a review, a comment, a reply, an edit, a merge) is not queued when
  `outbox.json` cannot be saved, and Rev says so. The review dialog stays open with its
  drafts, and a comment stays in its field: nothing is sent, and nothing is sent twice later.
- A comment of a local review that cannot be saved stays in its field, and the comments shown
  are read again from the file.
- `rev agent` prints the reason and exits with 1.
- A `settings.json` of an earlier version in the data folder is removed only after it was
  read as JSON and the new files were written.

## Using it

### Freeing space

The copies of repositories are by far the largest part. Remove them one by one in Settings >
Storage, or delete `repos/` while Rev is closed. They are cloned again when needed.

`cache/` and `images/` can be deleted too; they are fetched again.

### Moving to another computer

Copy `settings.json` and `keymap.json` from the configuration folder for your settings, groups
and keys. Copy `review/`, `drafts/` and `threads/` to
keep your progress, drafts and local comments; `threads/` and the local part of `review/` are
tied to the path of each worktree, so they only match when the repositories are at the same
paths.

### Starting over

Close Rev and delete the folder. At the next start Rev asks to connect again.

## Limits

- Nothing is encrypted. The token file is protected by its permissions only; prefer the GitHub
  CLI, which keeps its token in the system's keychain.
- The folder is not meant to be shared between two running copies of Rev, or synced between
  machines while Rev runs. Only the comments of a local review are written under a lock; the
  inbox, the outbox, the drafts and the settings are written by whichever copy saved last.
- A file that could not be saved is not written again by itself: it is written at the next
  change that saves it. Until then the change is only in the running Rev, and is lost if Rev
  is closed.
- An entry of the outbox that GitHub took is sent again at the next start if `outbox.json`
  could not be saved after it was sent and Rev was closed before a later save worked.
- A draft that could not be saved stays in the review while Rev runs; so does what you marked
  as reviewed, and the conversation with the agent.
- Rev waits for the lock of the comments without a time limit. It is held for one read and
  one write, and the system releases it when its holder ends.
- Reviewed marks of a deleted branch or a closed pull request are not cleaned up.
- `images/` is never emptied by Rev: it grows with every picture seen.
- `cache/` is never emptied either: one file stays for every pull request and issue ever
  opened, and the launcher reads them all at each start and each connection.
- The files of `cache/` and `drafts/` are named with the owner and the repository as first
  seen, capitals included, while Rev otherwise takes those names in either case. On a file
  system that tells capitals apart, the same item reached under another spelling gets a second
  cache file and does not find its drafts.
