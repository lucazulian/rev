# Rev documentation

Rev is a desktop application for working through GitHub pull requests and issues, and for
reviewing the changes of a local repository. These pages describe what it does and how to use
it, one feature per page, each ending with its limits. How the code is laid out and the rules a
change follows are in [AGENTS.md](../AGENTS.md).

In every page, Cmd is Command on macOS and Control on Linux.

## Getting started

| Page | What it covers |
| --- | --- |
| [Building and running](building.md) | Dependencies, `make` targets, Nix, the macOS app, the source layout |
| [Connecting to GitHub](connecting.md) | The GitHub CLI, personal access tokens, disconnecting |
| [Command line](command-line.md) | `rev review`, `rev open`, `rev agent`, environment variables, scripts |
| [Keyboard](keyboard.md) | Shortcut hints, the cursor, every key in one place |
| [Navigation](navigation.md) | Tabs, history, the launcher, the Go to menu, breadcrumbs |
| [The menu bar](menus.md) | The menus of macOS, item by item |
| [The menu bar icon](menu-bar-icon.md) | The icon in the system's menu bar on macOS: the count of the inbox, and a menu to open it |
| [Settings](settings.md) | `settings.json`, the configuration folder, the Settings page, themes. Every key with a comment is in [settings.example.jsonc](settings.example.jsonc) |
| [Themes](themes.md) | The dark and the light theme, choosing one, their colors |
| [Keymap](keymap.md) | `keymap.json`: changing the keys, contexts, the names of the actions |

## GitHub

| Page | What it covers |
| --- | --- |
| [Inbox](inbox.md) | Notifications kept locally, the preview pane, Done and Later, new activity |
| [Inbox groups and rules](inbox-rules.md) | Groups, rules and their conditions, Notify and Count |
| [Pull requests and issues](pull-requests.md) | The discussion, comments, threads, the merge status card, merging |
| [Changes](changes.md) | The diff of a pull request: reviewed changes, filters, the file tree, comments on lines |
| [Reviews](reviews.md) | Draft comments, suggestions, submitting a review, drafts whose line is gone |
| [Repositories](repositories.md) | A repository's page: README, files, commits, pull requests, issues; the copies Rev keeps |
| [Files, commits and search](files-and-search.md) | The file browser, blame, history, commits, searching all files |
| [The agent's panel](agent.md) | A conversation with a model or an external agent beside the changes: questions, explanations, a review whose comments you accept, discuss or dismiss |
| [Status bar, performance and telemetry](status-bar.md) | The meters at the bottom, the performance panel, what Rev measures about itself, crash and hang reports |
| [Sync and the outbox](sync.md) | What is fetched and when, sending in the background, retries, failures |

## Local repositories

| Page | What it covers |
| --- | --- |
| [Local review](local-review.md) | Reviewing a branch or uncommitted work: the base, comments, editing, reverting |
| [Agents](agents.md) | Connecting a coding agent that changes the code, `rev agent`, review requests |

## Working on Rev

| Page | What it covers |
| --- | --- |
| [Testing](testing.md) | `make unit`, `make test`, `make demo`, the stand-in for GitHub, writing a script |
| [Property tests and mutation testing](property-and-mutation-tests.md) | The property framework, what is covered, `tools/mutate.py` |
| [Data on disk](storage.md) | The data folder and every file in it |

## Keeping this folder right

Each change to Rev that a person can see updates the page of its feature in the same change.
A page says what Rev does today, not what is planned; what it does not do is under Limits.
