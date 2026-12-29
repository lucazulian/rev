# Agents

A coding agent working in a repository (Claude Code, Codex, or any agent that can run
commands) can listen for the comments you write in its [local review](local-review.md), act on
them and answer. You review in Rev; the agent changes the code; the diff updates under your
eyes.

This page is about a coding agent of yours, running in a terminal, that changes the code. The
panel that talks with a model about a pull request or a local review, explains changes and
proposes review comments is another thing: see [agent.md](agent.md).

## Using it

### Connecting

1. Open the repository's local review in Rev.
2. Press **Connect agent** at the top right, on the left of **Agent**. It is there on a local
   review only, not on a pull request. It copies this prompt:

   ```
   Run `rev agent` for instructions (if you haven't), then listen for my comments in the background.
   ```

3. Paste it to an agent running in that repository.

The agent runs `rev agent`, reads the instructions, and starts `rev agent wait`. Rev then shows
a green **Agent listening** where the button was.

`rev` must be on the agent's PATH: Settings > About > Install CLI.

### Working together

Write comments on lines, as in any review. Each one reaches the agent within a second. The
agent does what it asks and replies in the thread; its reply appears under your comment, signed
"agent". Reply again to continue, resolve the thread when you are satisfied, or use **Copy and
resolve**.

A reply of yours on a resolved thread opens it again.

### Disconnecting

**Disconnect**, beside "Agent listening", tells the agent to stop: its `rev agent wait` ends
and tells it not to listen again until asked. One agent listens per worktree; a second one is
refused.

### Review requests

An agent that finished a piece of work can ask for your eyes:

```sh
rev agent request-review "Refactored the parser; tests pass"
```

Rev opens (or switches to) the repository's tab, shows a banner with the note, and, when it is
in the background and notifications are on, a system notification. **Dismiss** clears the
banner.

### The commands

All are run from inside the repository.

| Command | What it does |
| --- | --- |
| `rev agent` | Prints the instructions for the agent |
| `rev agent wait` | Blocks until there are new comments from you, prints them, and exits. While it runs, Rev shows the agent as listening |
| `rev agent reply <thread> "<text>" [--resolve]` | Answers a thread; `--resolve` also resolves it |
| `rev agent resolve <thread>` | Resolves a thread without a reply |
| `rev agent threads` | Prints every open thread with its comments |
| `rev agent request-review [note]` | Asks you to review, with an optional note |
| `rev agent stop` | Stops being shown as listening |

`rev agent wait` prints each thread like this:

```
1 new comment from the person:

[thread 4] src/widget.c:12
  >     w->name = strdup(name);
  (new) person: strdup can fail: check it.

Deal with each, answer with `rev agent reply <thread> "<text>"` (add --resolve when done), then run `rev agent wait` again.
```

| Exit code of `wait` | Meaning |
| --- | --- |
| 0 | Comments were printed |
| 2 | You pressed Disconnect: stop listening |
| 3 | Another agent is already listening in this worktree |

After `wait` returns comments, the agent stays shown as listening for up to 15 minutes while it
works, until it runs `wait` again.

### How it works

Rev and `rev agent` share one file per worktree in the [data folder](storage.md), holding the
threads. The command line reads and writes it; the application watches it. No network and no
server are involved, and the agent sees only the comments, not your GitHub account.

Each of the two changes the file the same way: it takes a lock on a file beside it
(`<id>.json.lock`), reads the threads as they are then, makes its change, gives a new thread or
comment its number, writes the file and lets the lock go. A comment of yours and a reply of the
agent made at the same moment are both kept. The system releases the lock of a program that
ends while it holds it.

`reply`, `resolve`, `request-review` and `wait` print `rev: the comments could not be saved:`
with the reason and exit with 1 when the lock cannot be taken or the file cannot be written.

## Limits

- The agent is whatever you run: Rev does not start one, and does not check what it does.
- Comments on pull requests from GitHub are not given to the agent, only local comments.
- An agent that stops without `rev agent stop` after receiving comments is still shown as
  listening for up to 15 minutes.
- The lock is one the system keeps for programs on the same machine; on a data folder that is
  on a network disk it may not hold.
- When `wait` cannot save that the comments were given, it has already printed them, and
  prints them again the next time.
- "Connect agent" copies the prompt; it does not show whether an agent ever picked it up until
  the agent runs `rev agent wait`.
