<img src="assets/logo.svg" alt="Rev logo" width="96">

# Rev

A desktop application, written in C, for working through GitHub pull requests and issues and
for reviewing local changes: a local-first inbox, discussions, diffs reviewed change by change,
a background outbox, and comments a coding agent can answer.

![The inbox, with a pull request's discussion in the preview pane](documentation/screenshots/inbox.png)

The inbox: what needs you on the left, the selected pull request's discussion on the right.
Under the pointer, a row offers Later (the clock) and Done (the check) in place of its time.

| | |
| --- | --- |
| ![The changes of a pull request, in the light theme](documentation/screenshots/changes.png) | ![A local review, in the dark theme](documentation/screenshots/local-review.png) |
| A pull request's changes, with a draft comment on a line, in the light theme | A local review of a branch, with a comment a coding agent can answer, in the dark theme |

![A review proposed by the agent: its comments under their lines](documentation/screenshots/agent-review.png)

A review asked of the agent: each comment it proposes shows under its line in the changes and
as a card in the panel, to accept, discuss or dismiss; the last proposal is the summary of the
review. The draft further down is a comment of the person's own.

![The agent's panel beside a pull request](documentation/screenshots/agent.png)

The same review a little later: one proposed comment accepted as a draft, another being
discussed. In both pictures the agent is the scripted model of the tests, not a real one.

The pictures are of the stand-in for GitHub that the tests use (`make screenshots` takes them
again).

Rev is free software under the GPLv3 (see `LICENSE`).

The full documentation, one page per feature, is in [documentation](documentation/README.md).

## Building

Needs CMake, Ninja, pkg-config, SDL3, FreeType, HarfBuzz and OpenSSL 3 (macOS: `brew install
cmake ninja pkg-config sdl3 freetype harfbuzz openssl@3`), and at run time git and curl.

```sh
make            # debug build with ASan + UBSan, in build/debug
make run        # optimised build, then opens Rev (make run ARGS="review .")
make demo       # Rev against a stand-in for GitHub: no account needed, nothing of yours touched
make unit       # unit tests and property tests, under ASan + UBSan (no display needed)
make test       # make unit, then the application driven by scripts (needs a display)
make headless   # the layers and their tests without the application: builds on Linux too
make properties # every property test with 20 times its cases
make mutate SRC=src/app/store.c FILTER=inbox_   # mutation testing of a file
make screenshots  # macOS: the pictures of this page again
make app        # macOS: build/Rev.app, with its icon
make install    # links the program into ~/.local/bin
make format     # clang-format on src/app and tests (make format-check only checks)
make werror     # the debug build with warnings as errors
make check      # format-check, warnings as errors, test
make ci-linux   # the Linux jobs of GitHub in a container: make headless with clang, then gcc (Docker)
make ci-linux-shell  # a shell in that container
```

With Nix instead: `nix-build` (see [documentation/building.md](documentation/building.md#nix)).

## Connecting

Either sign in with the GitHub CLI (`gh auth login --hostname github.com --scopes
repo,read:org`) and press "Connect with GitHub CLI", or paste a classic personal access token
with the scopes `repo` and `read:org`.

## What it does

- **Inbox**: notifications kept on this computer, in groups with rules (Settings > Inbox; the
  first group that matches wins), a preview pane (`S`), Done (`Shift D`, also marks the
  notification done on GitHub; new activity brings the item back), Later (`Shift L`), new
  comments marked and walked with `N`/`P`, "New changes" since the last Done.
- **Pull requests and issues**: Discussion / Changes / Commits / Checks (`D` / `C` / `O` /
  `X`), merge status card (checks, reviews, unresolved threads), merge with the method chosen
  then (`Shift M`), close/reopen, mark ready. The checks are asked for again by themselves
  while one runs, and the log of a GitHub Actions job that ended is read in Rev. A bot's `<details>` sections start closed, as on GitHub.
  Reactions under the description, comments, reviews and comments on lines: the face adds one,
  a click on a count gives it or takes yours back, sent through the outbox.
- **Changes**: the repository is cloned in the background; every hunk can be marked reviewed
  (it stays so across rebases, since it is keyed by its content), filters Unreviewed /
  Reviewed / All, `E` shows the unchanged lines, `Shift C` comments on a line (hold it and move
  the pointer to select several), `Shift E` suggests an edit, `Shift R` marks the file
  reviewed, Cmd Click opens the whole file (blame, history), Cmd Shift F searches all files.
  Review comments are drafts until the review is submitted (Comment / Approve / Request
  changes); drafts whose line is gone must be repositioned, edited or deleted first.
- **Sync**: the cloud in the status bar shows what was fetched and what waits to be sent.
  Comments, reviews, merges and the rest go through an outbox that survives restarts, retries
  temporary failures, and lets you retry or discard what failed.
- **Local review**: `rev review [path]` (or a path in the launcher) shows the branch since a
  base you choose; the diff follows the files as they change; comments stay on this computer;
  `Shift E` edits a file in place; Revert undoes a hunk; Cmd Shift Click opens your editor.
- **Agents**: "Connect agent" copies a prompt for a coding agent; the agent runs `rev agent
  wait`, receives your comments, answers with `rev agent reply`, and can ask for a review with
  `rev agent request-review`.
- **The agent's panel**: `Shift A` opens a conversation with a model (Anthropic, or a local
  server such as Ollama) or an external agent (Claude Agent, or any program that speaks the
  Agent Client Protocol) beside a pull request or a local review. Claude Agent uses your
  Claude Code sign-in, with no API key; Rev downloads it when it is not installed. It answers
  questions about the changes, explains a line, some lines or a file (`Shift X`, or the
  buttons under the field of a new comment), and proposes review comments that you accept as
  drafts, edit, discuss until they read right, or dismiss. **Review PR** in the panel, or
  Review with agent in the `⋯` menu, asks for a review; Follow keeps the page on the lines the
  agent reads. With an external agent you choose its
  model, its mode and its other options in the row under the text; a line of figures says
  what the conversation used; the panel's left edge is dragged to resize it. It only reads;
  nothing is posted until you submit the review. The checks run it against stand-ins only: see
  [documentation/agent.md](documentation/agent.md).
- **Status bar**: the time of the frames, the processor and the memory Rev uses, each with a
  panel of the last two minutes and of who uses them. With `"telemetry": true` in the
  settings Rev also measures itself (input to frame, requests, git commands) and writes
  crash and hang reports; nothing leaves the computer. See
  [documentation/status-bar.md](documentation/status-bar.md).
- **Navigation**: tabs with their own history (Cmd `[` / `]`), launcher (Cmd T: also finds
  pull requests and issues by link, title, author, branch or label, reviewed ones included,
  among those seen and on GitHub), Go to menu
  (`G`, twice for a new tab), Cmd W, Cmd Shift T, Ctrl Tab, and `/` to show the shortcut of
  everything on screen.

## Command line

```
rev                    Open the application
rev review [path]      Review the changes of a local repository
rev open [path]        Browse the files of a local repository
rev agent              Instructions for a coding agent
```

Settings > About > Install CLI links the program into your PATH.

## Where things are kept

`~/Library/Application Support/Rev` on macOS, `$XDG_DATA_HOME/rev` on Linux (`REV_DATA_DIR`
overrides): the inbox, the outbox, cached discussions, clones of the repositories (the
Settings page > Storage removes them), review progress, drafts and local comments.

Your settings and keys are two files, `settings.json` and `keymap.json`, in `~/.config/rev`
(`REV_CONFIG_DIR` overrides). Cmd `,` opens the first; Rev > Settings in the menu bar, or the
launcher, opens both and their defaults. See [settings](documentation/settings.md) and
[keymap](documentation/keymap.md).

## Testing without a GitHub account

`make test` and `make demo` use a stand-in for the GitHub API (`tests/fake_github.py`) and
repositories made for the run (`tests/make_fixture.sh`). To drive the application yourself:

```sh
tests/make_fixture.sh /tmp/revtest            # a "remote" with a pull request, and a worktree
tests/run.sh /tmp/revtest script.txt          # runs build/debug/rev against the stand-in
tests/run.sh /tmp/revtest script.txt review /tmp/revtest/work
```

A script is lines of `key <k> [cmd+shift]`, `text <text>`, `click x y`, `cmdclick x y`,
`press x y`, `release x y`, `move x y`, `scroll x y dy [dx]`, `wait <ms|idle>`,
`shot <file.bmp>`, `quit`.

## What it does not do

- No merge queue or auto-merge; suggestions are sent as comments but not committed from Rev.
- Each page of the documentation lists the limits of its feature.

`src/app` is the application; the other source folders are the layers under it (the window,
rendering, networking, diff, Markdown, git).

## Sponsoring

Rev is free software under the GPLv3, written and maintained in spare time. If it saves you
time on code review, you can [sponsor its development](https://github.com/sponsors/lucazulian):
it goes toward prebuilt releases, more platforms and faster fixes.

## License

Copyright (C) 2026 Luca Zulian

Rev is free software: you can redistribute it and/or modify it under the terms of the GNU
General Public License as published by the Free Software Foundation, either version 3 of the
License, or (at your option) any later version. It is distributed in the hope that it will be
useful, but without any warranty; without even the implied warranty of merchantability or
fitness for a particular purpose. The full text is in [LICENSE](LICENSE).
