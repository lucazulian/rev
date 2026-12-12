# Testing

Rev is tested in two ways. Unit tests and property tests call its code directly: the layers
under the application, and the application's own logic that needs no window. And the real
application is driven with scripts of keys and clicks, against a stand-in for the GitHub API
and repositories made for the run. No GitHub account is involved and none of your data is
touched.

## Using it

### make unit

```sh
make unit                  # every unit test and property, then the mutation tool's own tests
make unit FILTER=settings_ # only the tests whose name contains the word
build/debug/rev_tests diff_
```

builds the debug programs (ASan and UBSan) and runs `build/debug/rev_tests`: about 180 tests
in about 15 seconds, with no window, so it works on a machine without a display. It prints
`ok` or `FAIL` for each test and ends with the count of failures.

| Tests | What they cover |
| --- | --- |
| `tests/test_base.c`, `test_utf8.c`, `test_json.c`, `test_regex.c`, `test_fuzzy.c`, `test_pool.c` | Arenas, arrays, strings, maps, Base64, UTF-8 and graphemes, JSON, regular expressions, fuzzy matching, the thread pool |
| `tests/test_diff.c` | Line and word diff |
| `tests/test_git.c`, `test_review.c` | Reading git's output; the store of reviewed changes |
| `tests/test_hosting.c`, `test_tls.c` | The GitHub requests against `fake_github` (a stand-in in C, started as a child process); TLS |
| `tests/test_properties.c` | Properties of those layers |
| `tests/test_app.c` | The application's own logic: settings, the two themes, the keymap, the tabs of `settings.json` and `keymap.json`, the inbox's groups, local threads, the outbox, diffs read from git, syntax colors, reading GitHub's answers; examples and properties |
| `tests/test_prop.c` | The property framework itself |

Property tests and mutation testing have their own page:
[property-and-mutation-tests.md](property-and-mutation-tests.md).

### make test

```sh
make test
```

runs `make unit` first, then `tests/smoke.sh` on the debug program, which checks:

| Part | What is checked |
| --- | --- |
| Command line | `--help`, `--version`, an unknown command fails, the agent's instructions, the icon written as a PNG |
| GitHub | The inbox is drawn; a pull request is opened; a comment made on a line becomes a draft; the review reaches the server with its summary, the comment's file, line and side, and the right kind; Done, pressed with a key given by a `keymap.json`, deletes the notification; a second Done empties the inbox, whose Open Settings row opens `settings.json` in the dark theme, and saving other text in it writes the file and turns the application light; on macOS Open Keymap leaves the `keymap.json` there is and the default keymap is opened and drawn; the outbox ends empty; the repository was cloned; the reviewed mark is saved |
| Menu bar (macOS only) | An item can be chosen; Back is grey with no history |
| Local review | A new file is reverted (and deleted); another change is left alone; a comment is saved on its file; a comment made by dragging from the `+` of a line is on the three lines dragged over |
| Agent | `wait` returns the comments with their place, the one on several lines with its lines; `reply`, `resolve`, `request-review`; a reply to a thread that does not exist fails |
| Sanitizers | No report in the logs of the runs |

It needs a display: the window is hidden, but it is a real window. Each check prints `ok` or
`FAIL`; the last line is `smoke: ok`, and the exit code is 0 only then. Logs, the requests the
server received and the pictures taken are in `build/test`.

`make test PORT=9000` uses another port for the stand-in (default 8765).

### make demo

```sh
make demo
```

opens Rev, visible, against the same stand-in: an inbox with a pull request and an issue of
`acme/widgets`, and a local repository with committed and uncommitted changes. Everything is in
`build/demo` and is made again at each run.

### The pieces

| File | What it is |
| --- | --- |
| `tests/make_fixture.sh <dir>` | Makes `<dir>/remotes/acme/widgets.git` (a bare repository with a `main` branch and pull request 7) and `<dir>/work` (a worktree on a branch, with a commit, a modified file and an untracked file) |
| `tests/fake_github.py <dir> [port]` | Serves the API for that repository: the user, notifications, the pull request with its comments, reviews, commits and checks, an issue, lists, and the changes Rev sends. Every change is appended to `<dir>/requests.log` |
| `tests/run.sh <dir> <script> [arguments]` | Starts the server, runs Rev with the script and the right environment, stops the server |
| `tests/github.script`, `tests/local.script` | The two scripts of `make test` |
| `tests/smoke.sh <rev> <work dir>` | Runs everything and checks the results |

### Writing a script

A script is a text file, one command per line. `#` starts a comment. Coordinates are in points
from the top left of the window, whose size is 1400x900 in the tests (`--size`).

| Command | What it does |
| --- | --- |
| `key <key> [mods]` | Presses and releases a key. `<key>` is a character or a name (`enter`, `escape`, `tab`, `up`, `down`…); `mods` joins `cmd`, `shift`, `ctrl`, `alt` with `+` |
| `text <text>` | Types the rest of the line |
| `click <x> <y>` | Moves the pointer there and clicks |
| `cmdclick <x> <y>` | The same with Cmd held |
| `move <x> <y>` | Moves the pointer |
| `press <x> <y>`, `release <x> <y>` | Moves the pointer there and presses, or releases, the button: the two ends of a drag |
| `scroll <x> <y> <dy>` | Scrolls at that point |
| `wait <ms>` | Lets the application run for that long |
| `wait idle` | Waits until no background work is left |
| `menu <path>` | Chooses an item of the menu bar, as a click would: `menu File > New Tab`. Prints `menu <path>: chosen`, `disabled` or `not found` (always `not found` where there is no menu bar) |
| `shot <file.bmp>` | Saves a picture of the window |
| `quit` | Ends the run |

In the scripts of `make test`, `$OUT` is replaced by the folder for pictures.

To try one by hand:

```sh
tests/make_fixture.sh /tmp/revtest
tests/run.sh /tmp/revtest my.script                       # the inbox
tests/run.sh /tmp/revtest my.script review /tmp/revtest/work   # a local review
```

A scripted run does not listen for `rev review` from other terminals and does not show
notifications, so it does not disturb a Rev you have open.

### On GitHub

`.github/workflows/ci.yml` runs for every pull request, every push to `main`, and by hand:

| Job | What it runs |
| --- | --- |
| macOS | `make werror`, `make unit`, `make test`, `make release`, `make app`, and a build with the OpenGL renderer and warnings as errors |
| Format | `make format-check`, with clang-format 23.1.4 |

What `make test` left (logs, requests, pictures) is kept as the artifact `test-output`.

## Limits

- The workflow has never run: this folder is not yet a repository on GitHub. In it, a failure
  of `make test` does not fail the run, because the test needs the runner's window server;
  read that step's result, or make it required once it has been seen to pass.
- There is no Linux job: Rev has not been built on Linux, and the runners' Ubuntu has no SDL3
  package.
- The unit tests of `src/app` cover what needs no window: `store.c`, the diffs and the lexer
  of `repo.c`, the parser of `gh.c`. The views, `sync.c` and `cli.c` are only covered by the
  scripted run.
- The unit tests of the layers cover the modules listed above. HTTP, spawning programs,
  Markdown, SVG, PNG, the window and the renderer have none here.
- Scripts click at coordinates: a change of layout can break them without a real bug.
- Pictures are only checked for being there and not empty, not compared.
- Not covered by a check: merging, closing and reopening, resolving threads on GitHub,
  suggestions, repositioning drafts, New changes, Later, the rules editor, system
  notifications, following the system's light or dark mode, the Settings page, Linux.
- Rev has never been run against the real GitHub in these tests: the stand-in answers what the
  code expects, which does not prove GitHub does.
