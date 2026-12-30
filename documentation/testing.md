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

builds the debug programs (ASan and UBSan) and runs `build/debug/rev_tests`: several hundred
tests in under a minute, with no window, so it works on a machine without a display. It prints
`ok` or `FAIL` for each test and ends with the count of failures.

What the tests write goes in one folder of the run, `/tmp/rev-tests-XXXXXX`, which is also their
`TMPDIR`. A second process removes it when the run ends, also when a test fails, crashes or is
interrupted. To look at what a test wrote, stop it in a debugger: nothing is left afterwards.

| Tests | What they cover |
| --- | --- |
| `tests/test_base.c`, `test_utf8.c`, `test_json.c`, `test_regex.c`, `test_fuzzy.c`, `test_pool.c` | Arenas, arrays, strings, maps, Base64, UTF-8 and graphemes, JSON, regular expressions, fuzzy matching, the thread pool |
| `tests/test_diff.c` | Line and word diff |
| `tests/test_git.c`, `test_review.c` | Reading git's output; the store of reviewed changes |
| `tests/test_hosting.c`, `test_tls.c` | The GitHub requests against `fake_github` (a stand-in in C, started as a child process); TLS |
| `tests/test_http.c` | Addresses, the parser of HTTP responses and its limits, server-sent events, what is sent over a plain socket and what curl is told, one exchange through curl against the stand-in, the token sent only to its service |
| `tests/test_formats.c` | The PNG decoder on an image made by hand, on sizes it must refuse and on any bytes; SHA-256 against the vectors of the standard; Markdown on any text |
| `tests/test_properties.c` | Properties of those layers |
| `tests/test_app.c` | The application's own logic: settings, the two themes, the keymap, the tabs of `settings.json` and `keymap.json` with their colors and their check, the inbox's groups and the labels of its rows, local threads and two writers of them, the outbox, the states of several items asked in one request, the checks of a commit and when they are asked for again, the rows of the menu bar icon and the shape of the icon, saves that fail (each says so, the person is told once for a file, an entry that could not be saved is not queued, the token file is the person's alone, old settings are kept until moved), diffs read from git and the commit their old side was read from, a draft of a review checked against a diff, syntax colors, reading GitHub's answers and links of GitHub and GitHub Enterprise, the launcher's search of the pull requests seen before and of the cache, the addresses of images and avatars, the signed addresses read from rendered HTML, making pictures smaller and round, what the agent of the panel is told and the comments it proposes, reactions read from GraphQL and from REST and shown with those still in the outbox or just taken by GitHub, scrolling with the wheel and by dragging the thumb of a scrollbar, down and sideways; examples and properties |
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
| Command line | `--help`, `--version`, an unknown command fails, and so do an unknown option after a command, `--script` without a file and a `--size` that is not one; the agent's instructions, the icon written as a PNG |
| GitHub | The inbox is drawn; a pull request is opened; a comment made on a line becomes a draft; the review reaches the server with its summary, the comment's file, line and side, and the right kind; submitting the review marks the pull request Done: its notification is deleted and the inbox is drawn without it; the issue is marked Later and then Done by the buttons its row shows under the pointer, and that Done empties the inbox, which no item of `inbox.json` is left in, whose Open Settings row opens `settings.json` in the dark theme, and saving other text in it writes the file and turns the application light; on macOS Open Keymap leaves the `keymap.json` there is and the default keymap is opened and drawn; the outbox ends empty; the repository was cloned; the reviewed mark is saved; the pull request's discussion is drawn after its image, its badge written as `<img>` and the avatars of its author and of a reviewer were downloaded, once each, and kept in `images/`; the picture attached to the private repository was downloaded from the signed address of the rendered HTML, never from its own; a bot's comment on the issue gave the image of its `<picture>` for the dark theme, then for the light one, and its `<details>` opened by its summary had the image inside it asked for; the launcher, given words of a title, lists the pull request reviewed and marked Done and one found only by asking GitHub, which was asked among the pull requests the person reviewed and those they are involved in, and Enter opens the first |
| GitHub: reactions | On a fixture of its own: the reactions of the pull request are asked of GraphQL and drawn under its description and comments; a thumbs up is given to a comment by its button and the person's eyes taken back from it; a heart is given to a comment of a thread; the menu of the face on a review is drawn and its rocket given; each reaction reaches the server once, by the node and the name GitHub takes; the outbox ends empty; what the server then holds is drawn |
| GitHub: changes | On a fixture of its own where the stand-in gives the person a comment, a line comment and a branch behind its base: the comment and the line comment are edited; the branch is updated, from the head it was seen at; auto-merge is turned on with the method chosen, and the card says so; the comment is deleted after the question; a label and an assignee are given from their lists; the title and the description are edited; each request reaches the server once; the outbox ends empty; what the server then holds is drawn |
| GitHub: the outbox when a request goes wrong | On a fixture of its own, with `FAKE_OUTBOX=1`: a title answered by a server error is sent again, and the title given after it waits and reaches the server last; a comment whose answer is still on its way at Quit reaches the server once and is not left in the outbox. In a second run on the same data: a comment the server took and answered with an error is not sent again by itself, and stays in the outbox as failed, saying GitHub may have taken it, with the account that made it |
| GitHub: a pull request merged without a notification | On a fixture of its own, with `FAKE_MERGED=1`: the pull request is merged by someone else when the notifications are asked for again, and no notification moves; the states of the inbox's items are asked in one request, and the pull request is fetched again, merged; the inbox is drawn; Done, pressed on the issue with a key given by a `keymap.json`, deletes its notification |
| GitHub: the checks of a pull request, while one runs | On a fixture of its own, with `FAKE_CHECKS=1`: the Checks section is opened and the log of the job that failed is asked for and drawn; the checks are asked for again by themselves, and when the one that ran has ended, of which no notification tells, the pull request is fetched again; Done, pressed on the pull request's own page, deletes its notification and takes it out of the inbox, and the page is drawn on |
| A pull request from a local review | On a fixture of its own whose worktree has an `origin` on github.com and the branch's remote branch written by hand (nothing is fetched): Shift `P` opens the dialog, Cmd Enter creates the pull request with the commit's subject, from the branch into `main`, and it comes into the inbox |
| Menu bar (macOS only) | An item can be chosen; Back is grey with no history; Telemetry of the View menu is chosen, and Agent Panel is grey on the inbox |
| GitHub: a review held back | On a fixture of its own with seven drafts written into the data folder, the last on a file the diff does not have: the dialog, opened from the discussion without Changes having been opened, is drawn; Cmd Enter sends nothing; the seventh draft is deleted by its Delete in the dialog; the review then reaches the server once, with the six others and without that one, and no draft is left |
| Local review | A new file is reverted (and deleted); another change is left alone; a comment is saved on its file; a comment made by dragging from the `+` of a line is on the three lines dragged over |
| Local review: what is written | On a fixture of its own where `main` moved on after the branch left it: a deleted file is reverted and holds what it held where the branch left `main`, and git sees no change to it; a new file staged with `git add` is reverted, is gone from the folder and is still staged; a file is opened in the editor and written from outside, Save writes nothing and says so in a picture, and after Reload from disk Save writes the text typed with what was written outside; a hunk is marked reviewed, another branch is checked out from outside, a hunk is marked again, and the two branches have a file of marks each |
| Agent | `wait` returns the comments with their place, the one on several lines with its lines; `reply`, `resolve`, `request-review`; eight replies written by eight `rev agent` at the same time are all kept; a reply to a thread that does not exist fails |
| The agent's panel | With a scripted model in place of a real one and a fixture of its own: the panel is opened on a pull request and a review asked; a proposal is accepted from the panel; another is discussed from the diff, written again by the model and accepted; the proposed summary is used; the review reaches the server once, with the two comments on their lines and the summary; Review with agent, in the menu of the pull request, asks for a review again; a proposal edited in the panel is kept with the conversation and is the draft accepted; Follow is turned on, the mark of it is drawn in the conversation with Undo beside it, and Undo takes the mark away; the conversation is kept on disk; the model's key is in no file. In a local review: an accepted proposal is a comment of the person, a line is explained, Follow is turned on and the model asked to read two lines of `src/main.c` (Changes goes there, in a picture), "Follow on" and "Follow off" after a click in the page are kept in the conversation, with the times of its notes, the panel is made wider by dragging its edge and the width is kept; from the field of a new comment a written question and then a review of the line are asked, and no comment is left; the worktree is as it was; with an MCP server in the settings (`tests/fake_mcp.c`), in a local review, Rev Agent is offered the tool allowed and not the other, calls it, and the server has the value of its environment taken from Rev's; the tool not allowed is never called |
| The status bar | With telemetry on and a fixture of its own: the performance panel and the telemetry panel are drawn; Export writes the file, with the delay from an input to its frame and the requests to the server in it; the session leaves no lock in `diagnostics`; the other runs, without telemetry, wrote neither folder |
| Sanitizers | No report in the log of any run |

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
| `tests/fake_github.py <dir> [port]` | Serves the API for that repository: the user, notifications, the pull request with its comments, reviews, commits and checks, the log of the job of one check, an issue, lists, a search of what the person reviewed or is involved in (for the words `scaling`, logged), the reactions of the description and the comments over GraphQL, the repository's labels and who can be assigned, and the changes Rev sends: reactions given and taken back, comments, titles and descriptions edited, labels and assignees, auto-merge, the branch of #7 updated, pull requests created. With `FAKE_EDIT=1` the person has a comment and a line comment on #7, and its branch is behind its base. It answers the states of several items asked in one GraphQL request. With `FAKE_MERGED=1` #7 is merged by someone else when the notifications are asked for the second time, and its notification does not move. With `FAKE_CHECKS=1` the check of #7 that runs has passed eight seconds after the checks were first asked for. With `FAKE_OUTBOX=1` the title "First title" is answered 502 once without being taken, the comment "Lost answer" is taken and answered 502, and the comment "Slow answer" is answered after a second. Every change is appended to `<dir>/requests.log`, and so is each asking of the checks and of a log. It also serves pictures: avatars at `/<login>.png` and the images of the pull request at `/images/<name>.png`, each request appended to `<dir>/images.log`. The repository is private: a picture attached to it is served only at the signed address its `bodyHTML` gives over GraphQL |
| `tests/run.sh <dir> <script> [arguments]` | Starts the server, runs Rev with the script and the right environment, stops the server |
| `tests/github.script`, `tests/review.script`, `tests/agent.script`, `tests/agent-local.script`, `tests/agent-compose.script`, `tests/agent-mcp.script`, `tests/reactions.script`, `tests/edit.script`, `tests/outbox.script`, `tests/outbox-lost.script`, `tests/merged.script`, `tests/checks.script`, `tests/new-pull.script`, `tests/drafts.script`, `tests/revert.script`, `tests/telemetry.script` | The scripts of `make test` |
| `tests/fake_model.c` | A scripted model: an HTTP server that speaks Anthropic's Messages API and the chat completions format. It answers by what the last message says ("say hello", "use tool", "Review these changes", "About proposal N", "Explain what"). It was written for a larger program and also answers requests Rev never makes |
| `tests/fake_acp.c` | A scripted external agent: the Agent Client Protocol on its standard input and output. "mcp servers" makes it say the MCP servers its session was opened with |
| `tests/fake_mcp.c` | A small MCP server on its standard input and output, with two tools: `echo`, which answers with its text and `FAKE_MCP_WORD` of its environment, and `delete_everything`, which no test may be able to call (it writes the file named by `FAKE_MCP_MARK`) |
| `tests/test_os.c` | Unit tests of the lock of `src/platform/os.c`: a second holder waits for the first, a program that ends gives its lock back, a lock where no file can be made fails |
| `tests/test_telemetry.c` | Unit tests of `src/telemetry`: counters, gauges and latencies with their percentiles; recording from several threads; the event log; a snapshot written and read back, and a hostile one; a crash report and a hang report written by a child process; sessions that did not end cleanly; the shares of the processor and of the memory |
| `tests/test_ai.c` | Unit tests of `src/ai`: the tools of Rev Agent on a repository made for the test, read from the worktree and from a commit; the paths they refuse; a conversation with the scripted model in both formats; the scripted external agent started, answering, and refused a write; an MCP server whose tools are kept to those allowed, the other neither offered to the model nor called; the MCP servers given to an external agent's session, and a list that is not one left out; a program that is not there; which release of a program is picked (settled, final, with a digest), and that without leave to download only a copy already there is used; the times of a conversation's notes, its turns, the times kept when an external agent tells a conversation again, how a day and a length of time are named; the file and lines the tools say the agent reads, and the paths relative to the folder; where an external agent's tool call says it is, by its locations, its kind and its diffs |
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
| `scroll <x> <y> <dy> [dx]` | Scrolls at that point: a negative `dy` goes down, a negative `dx` to the right |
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
| Linux clang, Linux gcc | `make headless`: the layers under the application and their unit and property tests under ASan and UBSan, without a window (no SDL3, FreeType or HarfBuzz). With clang, warnings are errors |
| macOS | `make werror`, `make unit`, `make test`, `make release`, `make app`, and a build with the OpenGL renderer and warnings as errors |
| Format | `make format-check`, with clang-format 23.1.4 |
| Properties | Every night and by hand only: `make properties` |

A failure of `make test` fails the run. What it left (logs, requests, pictures) is kept as
the artifact `test-output`.

`make headless` is the same build on any machine: `build/headless`, optimised, with the
sanitizers; `CC=gcc make headless` chooses the compiler, `WERROR=ON` makes warnings errors.
It leaves out `tests/test_app.c`, which needs the application.

### On your machine, as on GitHub

No command runs the workflow whole on your machine, but each job can be run closely.

| Job | On your machine | Needs |
| --- | --- | --- |
| Linux clang, Linux gcc | `make ci-linux` | Docker running |
| macOS | `make check`, `make app`, and the build with the OpenGL renderer below | macOS, a display |
| Format | `make format-check` | clang-format 23.1.4 |
| Properties | `make properties` | Nothing else |

`make ci-linux` builds an image of Ubuntu 24.04, the system of the runner, from
`packaging/ci/Dockerfile` (named `rev-ci-linux`; the first time needs the network), and runs
`make headless` in it twice: with clang and warnings as errors, then with gcc, as the two
Linux jobs do. Your working tree is mounted in the container, so it tests what you have now,
uncommitted changes included. Each compiler keeps its build in `build/ci-linux/clang` or
`build/ci-linux/gcc`: your own builds are not touched, and a second run rebuilds only what
changed. A compiler that fails does not stop the other; the last line names those that failed.

```sh
make ci-linux              # both compilers
make ci-linux CI_CC=gcc    # one of them
make ci-linux-shell        # a shell in the container, on the clang build (CI_CC=gcc for the other)
```

In the shell the repository is `/src` and the build is `/src/build`, so
`build/headless/rev_tests word` runs the tests whose name contains `word`.

The macOS job also compiles the OpenGL renderer, which nothing else does on macOS:

```sh
cmake -S . -B build/opengl -G Ninja -DCMAKE_BUILD_TYPE=Release -DREV_RENDERER=OPENGL -DCMAKE_C_FLAGS=-Werror
cmake --build build/opengl
```

## Limits

- On GitHub the workflow ran three times before the Linux job, the agent's panel and the
  nightly run were added. In those runs the scripted test of the local review failed without
  failing the run, because its script was missing from the repository; the part against the
  stand-in for GitHub passed. The workflow as it is now has not run yet: the Linux job was
  only run in a container (Ubuntu 24.04, arm64, clang and gcc), and whether the scripts of
  the local review and of the agent pass on the runner is not known.
- The icon in the system's menu bar is never made for a hidden window: no check covers the
  icon, its menu or what choosing a row does. Unit tests cover its rows and the shape of the
  icon handed to the system.
- A save that fails is checked without a window only: that each save says so, that the outbox
  queues nothing it could not save, that an unsaved local comment is read again from its
  file. That the review dialog stays open with its drafts, and that a comment stays in its
  field, is not checked by any script. The failure is a folder that is not there; a full
  disk was never tried.
- Two writers of the comments of a local review are checked as eight `rev agent` at once and,
  in a property, as two copies taking turns. Rev itself writing while an agent does was not
  run.
- On Linux the layers and their tests, `src/telemetry` included, have only been run with
  `make ci-linux`: in a container, on arm64, with clang and with gcc, where they pass. Two of
  the tests of `src/telemetry` start a child process that crashes or hangs on purpose.
- `make ci-linux` is close to the Linux jobs, not identical. The container has the processor
  of your machine (arm64 on Apple silicon; the runners are x86-64), the versions of clang, gcc
  and CMake that Ubuntu 24.04 packages, which the runner's image may have replaced with newer
  ones, and none of the other programs a runner has installed. It runs as your user. The
  macOS job on GitHub has its own versions of Xcode and of the Homebrew packages.
- The Linux job builds and tests the layers only. The application has not been built on
  Linux, and the runners' Ubuntu has no SDL3 package.
- gcc reports warnings (possible truncation in `snprintf`) that clang does not: with gcc
  they are not errors.
- The unit tests of `src/app` cover what needs no window: what the table above lists for
  `tests/test_app.c`. What the views draw, and what `sync.c` does with the network, are only
  covered by the scripted run.
- The diffs are tested as they are read (`tests/test_app.c`): names with blanks, quotes,
  backslashes, tabs and line breaks, lines ending with a carriage return or with nothing, the
  keys of equal hunks and of files without lines, the count of untracked files left out, the
  revision a base stands for. What the view does with them has no check: the note after a
  last line without a line break and the sentence about untracked files left out were looked
  at in a picture of a local review; the code back at its left edge after a mark, and that
  the agent of a local review is given the diff against that revision, were not looked at.
- The unit tests of the layers cover the modules listed above. Markdown is only fed any text
  and one small example: what each construct becomes is not pinned down. Spawning programs,
  SVG, the window and the renderer have no test here.
- The agent was only run against the two stand-ins: no check asks Anthropic, Ollama or a real
  external agent. The stand-in for a model answers fixed text; whether a real model follows
  the format of proposals is not tested. Not covered by a check in the panel: choosing
  another agent, the controls of an external agent (model, mode, options; tried by hand
  against the scripted agent), the line of figures, Stop, New, Dismiss and Restore, the
  question of an external agent, Shift Q, the selection of several lines for the agent, an
  external agent's worktree of a pull request, issues, following an external agent, Undo of a
  changed setting, the round Send and Stop button, the Copy of a block of code, Edit of a
  proposal from Changes (from the panel it is checked), the launcher's search of GitHub against
  GitHub itself, the MCP servers of the settings given to an external agent from the panel
  (a unit test gives them to the scripted agent), a server that fails, and any real MCP
  server. The buttons for the agent under a
  comment's field are checked in a local review only, not on a pull request. Which notes of a
  conversation belong to the discussion of a proposal is a unit test; that they are drawn
  under the comment and left out of the panel was only looked at in a picture.
- Of the outbox, no check covers: an entry of another account left unsent and its row in the
  sync panel (unit tests cover whose an entry is, not Disconnect and connecting again); a
  request that never left, tried again (a unit test covers the rule, on the words of the
  error); the rows of the sync panel. Of the poll, that an item whose fetch failed is fetched
  again a minute later is not checked at all.
- Scripts click at coordinates: a change of layout can break them without a real bug.
- Pictures are only checked for being there and not empty, not compared.
- Not covered by a check: Overwrite and Cancel after Save found the file changed, Revert
  refused because the files changed after the diff was read or because a deleted file is in
  the folder again, reverting a file whose deletion is staged (tried by hand with git, not
  from Rev), the review dialog while the repository or the commits are not fetched, and its
  list scrolled. The line that says a diff could not be read again, with Revert gone, was
  looked at in a picture taken by hand.
- Not covered by a check: merging, closing and reopening, resolving threads on GitHub,
  suggestions, repositioning drafts, New changes, the rules editor, system
  notifications, following the system's light or dark mode, the Settings page, Linux.
  Reactions are checked in the discussion only: under the comments of a thread in the
  Changes and in the inbox's preview they are the same code, not run by a script; the tip of
  a count and a locked conversation were not looked at.
- Rev has never been run against the real GitHub in these tests: the stand-in answers what the
  code expects, which does not prove GitHub does.
