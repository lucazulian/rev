# AGENTS.md

Instructions for coding agents working on Rev, and for anyone changing its code. Start from
[README.md](README.md) for what Rev is and how to build it; this file is the operational
version: the commands, the layout, the rules and the recipes.

## What Rev is

A desktop application written in C11 for working through GitHub pull requests and issues, and
for reviewing the changes of a local repository: a local-first inbox, discussions, diffs
reviewed change by change, a background outbox, and comments a coding agent can answer. One
executable, `rev`, which is both the application and its command line.

- [documentation/](documentation/README.md) has one page per feature: what it does, its keys
  and settings, and under "Limits" what it does not do. Read the page of the area you are
  about to touch.
- [documentation/testing.md](documentation/testing.md) lists, under Limits, what no check
  covers. Much of Rev has only been run against a stand-in for GitHub, never against GitHub
  itself. Do not present one of those parts as verified.
- When a page and the code disagree, the code is right; fix the page in the same change.

## Software Philosophy

Simplicity is the primary design constraint. Code is read far more often than it is written:
optimize for the next person who has to understand, change, or delete it.

### Simplicity first

- Choose the simplest solution that fully solves the problem. Do not add abstractions, layers,
  configuration options, or extension points for needs that do not exist yet.
- Never build on top of complexity. If the code you need to touch is too complex to change
  safely, do not work around it and do not add another special case. Either:
  1. refactor it first, preserving behavior exactly, in a separate step from the functional
     change; or
  2. stop and ask, if the refactor is large, risky, or outside the scope of the task.
- Treat growing complexity as a signal that the design is wrong, not as a cost to absorb. Deep
  nesting, long functions, flag parameters, and scattered special cases all mean: step back
  and simplify.
- Prefer deleting code to adding it. The best change is often the one that removes a concept.
- Prefer boring, explicit code over clever code. Avoid indirection, metaprogramming, and
  implicit behavior unless they clearly pay for themselves.

### Changing features

- Before modifying a feature, understand the full flow end to end: who triggers it, what data
  moves through it, and what the outcome should be.
- Design the change around the flow as it should be: streamlined and coherent from the user's
  and the system's point of view. Do not bolt a patch onto the existing path if the result is
  a flow that no one would design on purpose.
- If the request, implemented literally, would produce an awkward, redundant, or inconsistent
  flow, say so and propose a better one before writing code.
- When a change makes existing steps, branches, or code paths obsolete, remove them. Do not
  leave dead paths, unused parameters, or compatibility shims without a stated reason.
- If requirements are ambiguous or contradict the existing behavior, ask. Do not guess and
  encode the guess.

### Readability

- Names carry the design. Use precise, intention-revealing names from the domain; rename when
  the meaning changes.
- Keep functions and modules small and focused on one responsibility, at one level of
  abstraction.
- Make control flow obvious: early returns over nested conditionals, explicit data flow over
  hidden state, no surprising side effects.
- Comments explain why, not what. If a comment is needed to explain what the code does,
  simplify the code instead.
- Follow the conventions already present in the codebase. Consistency beats personal
  preference.

### Maintainability

- Keep changes small, focused, and reviewable. Never mix refactoring and behavior changes in
  the same step.
- Avoid duplication of knowledge, but do not abstract prematurely: tolerate a little
  repetition until the common shape is clear.
- Minimize coupling. Depend on narrow, explicit interfaces; keep state and side effects at the
  edges; keep core logic pure where practical.
- Make invalid states hard to represent. Validate at the boundaries, then trust the data
  inside.
- Handle errors explicitly and close to where they can be acted on. Never swallow errors
  silently, and never add fallbacks that hide a real failure.
- Add a dependency only when it clearly outweighs the cost of owning it.

### Correctness and verification

- Behavior-preserving refactors must be proven as such: existing tests pass unchanged. If
  there are no tests covering the code, add them before refactoring.
- Test behavior, not implementation details. Tests should survive a refactor.
- Measure before optimizing for performance. Do not trade clarity for speed without evidence
  that it matters.
- Leave the code you touch a little better than you found it, within the scope of the task.

### When in doubt

Stop and ask rather than proceeding when:

- the simplest correct solution requires changing more than the task asked for;
- a necessary refactor is larger than the change itself;
- the requested behavior conflicts with a sensible flow or with existing behavior;
- you are about to add complexity that you cannot justify in one sentence.

## Commands

Everything goes through the Makefile, a thin wrapper around CMake.

| Command | What it does |
| --- | --- |
| `make` | Debug build with ASan + UBSan in `build/debug`; refreshes `compile_commands.json` |
| `make unit` | Unit tests and property tests under ASan/UBSan (`build/debug/rev_tests`), then the mutation tool's own tests. No display needed. `FILTER=word` runs only the tests whose name contains it |
| `make headless` | The layers and their tests without the application (`-DREV_APP=OFF`), in `build/headless`: no SDL3, FreeType or HarfBuzz. `WERROR=ON` makes warnings errors. What the Linux jobs on GitHub run |
| `make test` | `make unit`, then drives the application with scripts under ASan/UBSan and checks what it did (`tests/smoke.sh`). Needs a display |
| `make properties` | Every property test with `PROP_SCALE` times its cases (default 20), on `build/sanopt` |
| `make mutate SRC=... FILTER=...` | Mutation testing of a source file against the tests matching `FILTER` (`tools/mutate.py`) |
| `make werror` | The debug build with `-Werror`, in `build/werror` |
| `make format` / `make format-check` | `clang-format` on `src/app` and `tests`, applied or only checked |
| `make check` | `format-check`, `werror`, `test`, in turn, stopping at the first failure |
| `make ci-linux` | The Linux jobs of GitHub in a container of Ubuntu 24.04 (`packaging/ci/Dockerfile`): `make headless` with clang and `-Werror`, then with gcc, each in `build/ci-linux/<compiler>`. Needs Docker running. `CI_CC=gcc` runs one; `make ci-linux-shell` opens a shell there |
| `make release` / `make run ARGS="review ."` | Optimised build without sanitizers, `build/release/rev`, and running it |
| `make demo` | The visible application against the stand-in for GitHub, on throwaway data in `build/demo` |
| `make screenshots` | macOS: takes the pictures of the README again, into `documentation/screenshots` |
| `make app` | macOS: `build/Rev.app` with its icon |
| `make install` | Links `build/release/rev` into `PREFIX/bin` (default `~/.local`) |
| `make clean` | Removes the whole `build/` folder and `compile_commands.json` |

`PORT=9000` changes the port of the stand-in for GitHub in `make test` and `make demo`
(default 8765).

### What to run before calling a change done

1. `make format-check` passes (`make format` fixes it).
2. `make` with no new warnings, and `make werror`.
3. `make test`, and it ends with `smoke: ok`. It needs a window server; on a machine without
   one, run `make unit`, which needs none, and say that the scripted part could not run.
4. A behaviour a person can see has a check: a step in `tests/github.script` or
   `tests/review.script` and a `check` line in `tests/smoke.sh` (see Recipes). When that is not
   practical, drive it by hand with a script and look at the picture (see Tests).
5. The feature's page in `documentation/` says what the code now does, Limits included.

Report what you ran and what you could not run. A check that was skipped is a fact to state,
not to hide.

### Temporary files, before and after a run

Leave nothing on the machine that no longer serves. Clean up before and after every build,
test or run of the application, also when it failed or was interrupted.

- **Keep your files together.** Logs, pictures, scripts and fixtures go in one folder,
  `/tmp/rev-<task>/`, and a separate build in one folder, `build/<task>`. No loose files in
  `/tmp`.
- **Before**: look at what earlier runs left (`ls -ld /tmp/rev-*`, `du -sh build/*`, `df -h .`)
  and remove what the next rules allow.
- **After**: once the result has been read, remove your `/tmp/rev-<task>/`, your
  `build/<task>`, what the tests you ran left in `/tmp`, and the output of `make test` in
  `build/test`. After a failure, first read what explains it, then remove it. Stop the
  stand-ins (`fake_*`) your run left behind.
- **What may be removed**: what you made in this task, and `/tmp/rev-*` that tests left more
  than a day ago. Other sessions and projects share `/tmp` and `build/`: before removing a
  folder you did not make, check that no process uses it (`lsof +D PATH`) and that nothing in
  it changed recently. When in doubt, leave it and say so.
- **Never remove** the person's data folder, a repository or worktree with uncommitted changes
  or commits not pushed, or anything outside `/tmp/rev-*` and `build/`. Name the exact paths
  you listed, never a wildcard. `make clean` removes the builds of every session: only when
  asked.
- `build/debug` stays while you are still iterating.

Say in the report what was left on disk, and why.

## Layout

| Folder | What is in it |
| --- | --- |
| `src/app` | Rev itself. The only folder most changes touch |
| `src/base` | Arenas, arrays, strings, JSON, the thread pool, fuzzy matching, SVG coverage |
| `src/platform` | The OS (`os.c`), the window (`window_sdl.c`, `cocoa.m`), TLS |
| `src/gfx` | Fonts and the renderer (Metal on macOS, OpenGL elsewhere) |
| `src/net` | HTTP, spawning programs, the GitHub requests (`hosting_github.c`) |
| `src/text` | Line and word diff, Markdown |
| `src/workspace` | Running git and parsing its output, the store of reviewed changes |
| `src/ai` | The agent without a window: models (`provider.c`), Rev Agent (`agent.c`) and its read-only tools (`tools.c`), external agents (`acp.c`, `mcp.c`), rules files (`rules.c`), finding or downloading Claude Agent (`install.c`) |
| `src/telemetry` | What Rev measures about itself, without a window: series and events (`telemetry.c`), crash and hang reports (`diagnostics.c`), the shares of the processor (`cpu.c`) and of the memory (`memory.c`) |
| `assets`, `icons` | The logo; SVG icons embedded by the build |
| `tests` | Unit and property tests (`test_*.c`, `prop.c`), the stand-ins for GitHub, for a model (`fake_model.c`), for an external agent (`fake_acp.c`) and for an MCP server (`fake_mcp.c`), the fixture, the scripts and `smoke.sh` |
| `tools` | `mutate.py`, the mutation testing tool |
| `documentation` | One page per feature |
| `cmake` | `version.cmake`: writes `version.h` (channel, commit) into the build folder at every build |
| `packaging/macos` | `Info.plist` of the bundle; `embedded.plist`, linked into the program so that the menu bar says Rev outside the bundle |
| `.github/workflows` | `ci.yml`, what GitHub runs on a pull request |
| `packaging/ci` | `Dockerfile`: the image `make ci-linux` runs the Linux jobs in |
| `packaging/nix`, `default.nix` | The Nix package (`nix-build`); it has never been built |

Everything outside `src/app` is a layer under the application (see "Do not edit").

`src/app`, one file per area:

| File | What it holds |
| --- | --- |
| `app.h` | Every type and prototype shared by the files below; the one global, `App g` |
| `entry.c` | `main`, which only calls `rev_main`: apart, so that the tests link the rest of the application |
| `main.c` | Start-up (`rev_main`), the event loop, one pass of the interface, tabs and history, global keys, the script runner |
| `ui.c` | The theme, text, clipping, icons, buttons, tabs, text fields, Markdown, toasts, the logo |
| `store.c` | The data folder; settings, inbox, outbox, drafts and local threads read and written |
| `gh.c` | Requests to GitHub; an item's combined document fetched and parsed into `ItemData` |
| `sync.c` | Connecting, polling notifications, the queue of clones and fetches, the outbox worker |
| `repo.c` | git, the unified diff parser, `diff_load`, the syntax lexer |
| `inbox.c` | The inbox and its preview pane |
| `pull.c` | A pull request or issue: discussion, threads, status card, menus, the review dialog |
| `checks.c` | The Checks section of a pull request: the checks of its head, when they are asked for again, the log of a job |
| `diffview.c` | The diff view used by pull requests, commits and local reviews |
| `files.c` | Files, blame, commits, search, a repository's page, a local repository's page |
| `keymap.c` | The keys as named actions with their defaults, `keymap.json`, the key shown for an action |
| `config.c` | `settings.json` and `keymap.json` in a tab, as code: the colors of JSON, the check of the text as it is typed; the defaults beside them, reading them again when they change |
| `launcher.c` | The launcher, Go to, the sync panel, the base chooser, the connection page, settings |
| `agentpanel.c` | The agent's panel beside a pull request or a local review: the conversation with a model or an external agent, the comments it proposes (accepted, discussed, dismissed), an external agent's model and options, the figures of the conversation, the panel's width, what is kept on disk |
| `statusbar.c` | The status bar at the bottom: the meters of frames, processor and memory, the performance panel, the telemetry panel; what the main loop reports to `src/telemetry` |
| `menus.c` | The menu bar of macOS: the table of items, which are grey, what choosing one does; the icon in the system's menu bar, its rows and what choosing one does |
| `history.c` | The pull requests and issues seen before, read from the cache, and the search of GitHub that finds them for the launcher |
| `images.c` | Pictures from the network: the images of Markdown and the avatars; downloaded in the pool, kept in `images/` of the data folder, made into textures within a budget |
| `cli.c` | `rev review`, `rev open`, `rev agent`, the hand-over to a running Rev, Install CLI, the icon as PNG |

### Dependency rule

The CMake targets state the graph; a module includes only what is below it:

```
rev_base <- rev_os <- rev_core (net, text, workspace) <- rev_ai (ai)
rev_os <- rev_telemetry (telemetry)
rev_os + SDL3 <- rev_window
rev_base + FreeType/HarfBuzz/Metal or GL <- rev_gfx
everything <- rev (src/app)
```

Nothing outside `src/app` includes `app/app.h`.

## Rules that hold everywhere

Breaking one of these is a design error, not a style issue.

- **The interface is immediate-mode, and every event runs all of it.** `pass()` in `main.c`
  runs `root()` once per event with `g.painting` false, and once more to paint. A view function
  therefore both handles input and draws; it must give the same layout in the two passes.
  State lives in `g`, in the `Page`, or in a view struct (`DiffView`, `FilesView`), never in
  locals that are expected to survive.
- **After an action that changes what is laid out, return.** A click that deletes a draft,
  reverts a hunk or navigates must not keep iterating over rows built before it. Pop the clips
  you pushed first.
- **`g.frame` is the main thread's, and lives for one pass.** `fmt()`, `sfmt()`, `store_path()`
  allocate in it. A background job never touches it and never keeps a pointer into it: jobs get
  their own arena and copies of what they need.
- **Background work reaches the interface only through `pool_post_main`.** A job (git, an HTTP
  exchange) fills its own struct and posts a completion; the completion, on the main thread,
  updates `g`. A job never writes to `g`, an `Item`, or a view. A view that can be freed while
  a job runs is found again by id (`dv_alive`, `job_take`), never by a pointer kept in the job.
- **An item's data is replaced whole.** `ItemData` lives in its own arena and is swapped by
  `gh_parse_item`; do not keep pointers into it across passes, and do not patch it in place.
  To show something before GitHub confirms it, read the outbox (as replies and comments do).
- **Everything that changes GitHub goes through the outbox.** No view calls GitHub directly to
  comment, review, merge, resolve or mark done: it adds an `OutEntry` (`outbox_add`, then
  `outbox_push`). That is what makes it work offline, retried, and visible in the sync panel.
- **Keys without a modifier use `ui_key`**, which is silent while a text field has the keys.
  `ui_key_any_focus` is for Escape, Cmd chords and menus only. A shortcut shown to the person
  is declared where its button is (`ui_button`, `ui_tab`, `ui_hint`), so that `/` shows it.
- **Input from outside is hostile**: GitHub's answers, git's output, the threads file an agent
  writes. Parsers return failure or skip what they cannot read; they never assert on it.
- **The agent of the panel only reads.** Its tools (`src/ai/tools.c`) list, read and search;
  none writes a file or runs a command, and an external agent's writes and commands are
  refused. What it proposes becomes a comment only when the person accepts it, and then as a
  draft or a local comment: it reaches GitHub through the review and the outbox like any
  other. The key of a model is read from the environment and never written anywhere.
- **Rev downloads one program, and checks it.** `src/ai/install.c` fetches `claude-agent-acp`
  when the person chooses Claude Agent and allows it (`download_agents`): over HTTPS, checked
  against the SHA-256 its release lists before it runs. No test downloads anything from
  outside. Do not add another download of something that runs without the same checks. The
  other download is of pictures (`images.c`): images of discussions and avatars, over HTTPS,
  bounded in size, never with the token, and only ever decoded, never run.
- **Local review never changes the repository by itself.** Marking reviewed stages nothing.
  Only Revert and Save (of the built-in editor) write to the worktree, each on an explicit
  action. Neither writes git's index, and neither writes over what changed on disk after Rev
  read it: Revert reads the diff again first, Save compares the file with the one it opened.
- **Almost everything is written by hand.** Allowed libraries: SDL3, FreeType, HarfBuzz,
  OpenSSL 3 (TLS only), Metal or OpenGL. Do not add a dependency.

## C conventions

Formatting is `.clang-format` (LLVM base, 4 spaces, 100 columns, includes not sorted).
`src/app` and `tests` are formatted uniformly: `make format` rewrites only those two folders
and is safe to run. Never run `clang-format` on the other source folders: they are not
formatted uniformly.

- **Standard**: C11, with `_POSIX_C_SOURCE=200809L`, `_DARWIN_C_SOURCE` and `_DEFAULT_SOURCE`
  defined globally. Must build with clang on macOS; keep it buildable on Linux.
- **Warnings**: `-Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes`. In practice:
  every function used in one file is `static`, every other one has its prototype in `app.h`;
  functions without parameters are declared `(void)`; no shadowed locals.
- **Types** from `base/base.h`: `u8 u16 u32 u64 i8 i16 i32 i64 usize f32 f64`. Macros there:
  `ARRAY_LEN MIN MAX CLAMP KB MB`.
- **Assertions**: `ASSERT` is on in every build. Use it for invariants of our own code
  (an allocation, an index we computed), never for input from outside.
- **Strings** are `Str` (pointer + length, not NUL-terminated, never owning). `S("literal")`,
  `CS(cstr)`, `STR_ARG(s)` with `"%.*s"`, `str_fmt(arena, ...)`, `str_cstr(arena, s)` when a C
  API needs a terminator. Fixed `char` buffers in structs are filled with `copy_str` or
  `snprintf`, never `strcpy`.
- **Memory**: lifetimes are grouped in arenas (`base/arena.h`). Per-pass temporaries use
  `g.frame`. Growable arrays are `Array(T)` from `base/array.h` (`array_push`, `array_free`).
  What is `strdup`ed into a model struct (`OutEntry`, `Draft`, `LocalThread`) is freed by that
  struct's free function.
- **Sizes are in points**: wrap every length in `px()`, which scales to framebuffer pixels.
  Colors come from the theme `T`; do not write a color literal in a view.
- **Names**: `snake_case` functions prefixed by their area (`dv_`, `gh_`, `sync_`, `ui_`,
  `te_`, `nav_`, `local_`), `PascalCase` types declared as `typedef struct Name { ... } Name;`,
  `UPPER_CASE` enum values and macros, `k_` for static constant tables, `g_` for file-level
  state.
- **Headers**: includes relative to `src/` (`#include "app/app.h"`), the project's headers
  first and system headers after a blank line. Each file opens with a comment saying what it
  is.
- **Errors**: functions return `bool` (or `NULL`) and, where a message helps, fill a `Str
  *error` or a `char error[]`. What the person should know is shown with `ui_toast` or in the
  page, in a plain sentence. No `exit` outside `main` and `cli.c`.
- **Comments** say why, or what the reader cannot see from the code, in plain sentences. No
  banners, no restating the line below, no names of people, tickets or dates.
- **Platform code** stays in `src/platform`. In `src/app` the only `#ifdef __APPLE__` are the
  `MOD_CMD` definition, the font paths, the symbols of the key hints, the data folder, and
  finding the program's own path. Do not add others.

## Tests

There are two kinds. Unit tests and property tests (`tests/test_*.c`, one program,
`rev_tests`) call the code directly: the layers, and the logic of `src/app` that needs no
window (`tests/test_app.c`: what `store.c` saves and reads, the keymap and the files of
`config.c`, the inbox's groups, the diffs and the lexer of `repo.c`, the parser of
`gh.c`). The rest of the application is tested by running
it: hidden, driven by a script, against `tests/fake_github.py` and the repositories of
`tests/make_fixture.sh`. [documentation/testing.md](documentation/testing.md) describes the
pieces and every script command;
[documentation/property-and-mutation-tests.md](documentation/property-and-mutation-tests.md)
the property framework and `tools/mutate.py`.

- Logic that can be called without a window gets a unit test or a property in
  `tests/test_app.c`, not only a scripted step. A reader of a file or of an answer from
  outside gets a property that feeds it any content (`gen_hostile`).
- A test of `src/app` starts with `app_begin()`, which gives it the frame arena and a
  throwaway data folder. It never calls `outbox_push`, `sync_*` or anything that draws.
- A test writes only in the folder of its run: its paths come from `test_temp_path`
  (`tests/test.h`), never from a literal `/tmp/...`. The runner removes that folder however the
  run ends.
- After adding tests for a file, run `make mutate` on the functions they are for and read the
  survivors: each is a behaviour no test pins down.

```sh
make test                                   # everything, with its checks
tests/make_fixture.sh /tmp/revtest          # by hand: the fixture
tests/run.sh /tmp/revtest my.script         # the inbox
tests/run.sh /tmp/revtest my.script review /tmp/revtest/work   # a local review
```

A script is one command per line: `key <k> [cmd+shift]`, `text <text>`, `click x y`,
`cmdclick x y`, `move x y`, `press x y`, `release x y`, `scroll x y dy [dx]`, `wait <ms>`,
`wait idle`, `menu <path>`, `shot <file.bmp>`, `quit`. Coordinates are in points; the tests use a 1400x900 window.

To see what a change looks like, take a picture and read it:

```sh
sips -s format png -Z 1400 shot.bmp --out shot.png    # macOS; then open the PNG
```

`smoke.sh` checks outcomes, not pictures: the requests the stand-in received
(`<fixture>/requests.log`), the files in the data folder, the worktree, the output and exit
codes of `rev agent`. Prefer such a check to a picture whenever the behaviour leaves a trace.

Rules for running the application from an agent:

- **Always with `--script`** (which hides the window) or through `tests/run.sh`. A visible test
  window receives the person's real keystrokes.
- **Always a throwaway `REV_DATA_DIR`**, so the person's inbox, token, outbox and reviews are
  never touched. `tests/run.sh` sets it to `<fixture>/data`.
- **Always `REV_API_BASE` pointing at the stand-in**, with a placeholder `REV_TOKEN`. Never
  point a test at `api.github.com`: an outbox entry would comment, merge or close for real.
- Never run `rev review` without `--script` on a repository of the person's from a test: it
  hands the repository to their running Rev.
- Reverting and saving in a local review write to the worktree: only use them on the fixture.
- Redirect the run's output (`</dev/null >log 2>&1`): git may leave a background process that
  keeps a pipe open.

Environment: `REV_DATA_DIR`, `REV_CONFIG_DIR` (unset: `config` inside a given data folder),
`REV_TOKEN`, `REV_API_BASE` (plain `http` only for `localhost`
and `127.0.0.1`), `REV_CLONE_BASE` (a folder of bare repositories cloned from instead of
github.com). Flags: `--script`, `--size WxH`, `--write-icon FILE SIZE`, `--help`, `--version`.

## Recipes

`src/app/*.c` is globbed by `CMakeLists.txt`; the other folders list their files by hand.

**A source file in `src/app`.** Create it, include `app/app.h`, put its prototypes in `app.h`
under a comment naming the file. Re-run `make` (the glob is re-checked). Add it to the table in
this file and in `documentation/building.md`.

**A key.** Give it to the button it belongs to (`ui_button(&x, y, "Label", 'k', MOD_SHIFT,
style)`) or test it with `ui_key` beside a `ui_hint`, so that `/` shows it. Add it to the
feature's page and to `documentation/keyboard.md`. To let the person change it, give it a row
in `k_defaults` (`keymap.c`): its context, its key and a name; the views keep testing the
default key. List the name in `documentation/keymap.md`.

**An item of the menu bar.** A row in `k_bar` (`menus.c`) with the key the interface already
hears: choosing the item presses that key. An action without a key gets a branch in
`menus_action`. When it is not always possible, say so in `menus_enabled`. Add the row to
`documentation/menus.md`.

**A page or a section.** A `PageKind` or a section enum value in `app.h`, the view function
called from `root()` in `main.c` (or from the page's view), its entry in `goto_overlay` if it
is a section, its label in the tab bar (`main.c`). State goes in `Page` and is freed in
`page_free`.

**An overlay** (a menu, a dialog). A value in `Overlay`, a case in `overlays()` in `main.c`.
The pages under it get no event while it is open; it closes itself on Escape or a click
outside.

**Something sent to GitHub.** A value in `OutKind`, the request in `out_run` (`sync.c`), its
sentence in the sync panel (`launcher.c`), and how the page shows it while it waits. Saved
fields go through `outbox_save` and `outbox_load` in `store.c`. Add the endpoint to
`tests/fake_github.py` and a check of `requests.log` to `tests/smoke.sh`.

**Something read from GitHub.** Add the request to `gh_fetch_item` under a new key of the
combined document, read it in `gh_parse_item`, and serve it from `tests/fake_github.py`. A
document cached by an older version lacks the key: treat it as empty.

**A setting.** A field in `Settings` (`app.h`), its default and its reading in `settings_load`,
its writing in `write_settings` (`store.c`), its control in `settings_view` (`launcher.c`), and
the key in the `settings.json` example of `documentation/settings.md` and, with its comment, in
`documentation/settings.example.jsonc` (a unit test fails when the two sets of keys differ).
What Rev remembers by itself goes in `state.json` instead (`read_state`, `settings_save`).
Unknown keys are ignored.

**An icon.** A value in `Icon` (`app.h`) and its SVG string in `k_icons` (`ui.c`): one color,
paths and simple shapes only (see `src/base/svg.h`). The files in `icons/` are embedded by the
build but not used by the interface.

**A picture of the README.** Its steps in `tests/screenshots.sh`, then `make screenshots`,
and the image in `README.md`. Take them again when a change alters what they show.

**The logo.** `assets/logo.svg` is the source; its three layers are also written in
`logo_render` (`ui.c`), because the rasterizer draws one color at a time. Change both.
`logo_glyph` draws the same strokes alone, for the system's menu bar. `logo_icon` adds the
margin and shadow of an application icon (the Dock, `make app`).

**A command of `rev agent`.** In `agent_main` (`cli.c`), a line in `agent_help`, the table in
`documentation/agents.md`, a `check` in the agent part of `tests/smoke.sh`.

**A unit test or a property.** `TEST(area_what)` or `PROP(area_prop_what, cases)` in
`tests/test_app.c` (the application) or the file of its layer; `tests/test_*.c` is globbed.
Add the property to the table in `documentation/property-and-mutation-tests.md`.

**A test check.** Steps in `tests/github.script` or `tests/review.script`, then in
`tests/smoke.sh` a line `check "what is true" <command>`; the command succeeds when it holds.
Add the row to the table in `documentation/testing.md`.

**A dependency, a file read at run time, or the version.** `packaging/nix/package.nix` names
the libraries, patches the Linux font paths of `src/app/main.c` (the build fails if that text
is gone) and reads the version from `REV_VERSION` in `app.h`: keep it in step. The version is
written in two places, `REV_VERSION` and the two version keys of `packaging/macos/Info.plist`;
change both.

**A make target.** The target, its name in `.PHONY` and in the comment at the top of the
`Makefile`, a row in `documentation/building.md` and in the Commands table here.

**A dependency brought up to date.** When a feature leans on something Rev does not write
itself, check first whether it is up to date and whether a newer version is one the feature
needs: a fix for a bug the feature would hit, a function or behaviour it wants. That covers
the libraries found through pkg-config (SDL3, FreeType, HarfBuzz) and OpenSSL 3, the actions
and the `clang-format` version pinned in `.github/workflows/ci.yml`, the image and packages of
`packaging/ci/Dockerfile`, and the inputs of `packaging/nix/package.nix`. Read the release
notes for breaking changes, then change the version everywhere it is written (`grep -rn` the
old number outside `build/`), and run the checks of "What to run before calling a change
done". Say which dependencies were left behind, and why.

## Do not edit

- `src/base`, `src/platform`, `src/gfx`, `src/net`, `src/text`, `src/workspace`, `src/ai`,
  `src/telemetry`: the
  layers under the application. They are general and hold more than Rev uses; some have unit tests
  (see [documentation/testing.md](documentation/testing.md)), some none. Fix a bug there only
  when Rev cannot work around it, with the smallest change and a test, and say so in your
  report.
- `LICENSE`: GPLv3.
- Anything under `build/`: generated, and also the scratch space of tests and demos.
  `compile_commands.json` at the root is a symlink into it.

## Documentation

- **Every change that a person can see updates [documentation/](documentation/README.md) in
  the same change**: a new feature gets its own page there (and a line in its index), and a
  changed one has its page corrected. That covers a new or changed key, button, setting, flag,
  environment variable, file in the data folder, or limit. The code is the reference: check
  names, keys and defaults against the sources rather than against another page.
- A page says what the feature is, how to use it, and its **Limits**: what is not done. A
  change in behaviour corrects all of them.
- State is reported honestly: what a check shows and what still needs a person, or the real
  GitHub. Do not upgrade a claim you did not verify.
- A new make target or flag also goes in the README.
- Prose is plain English in short sentences, wrapped at 100 columns, tables for keys and
  commands. No marketing words, no emoji.
- Do not create planning or summary documents unless asked.

## Secrets

The one secret Rev handles is the GitHub token.

- Never write a real token into a file, a script, a test or a log. Tests use a placeholder
  (`ghp_testtoken`) against the stand-in. The same holds for the key of a model: tests use
  `test-key` against `tests/fake_model.c`, and never ask a real service.
- The token reaches git through the environment of that one git (`GIT_CONFIG_*`, given by
  `repo_git_auth` in `repo.c`), never the command line and never Rev's own environment, which
  every program Rev starts inherits. It reaches GitHub only over HTTPS
  (`hosting_token_allowed`). Keep all three.
- Never print the token, and never put it in an error shown to the person.
- The saved token is the file `token` in the data folder, mode 0600. Do not read the person's
  data folder from a test or a script.
- Do not make a request to the real GitHub from a test.

## Git

- Commit only when asked. Subject in the imperative, capitalised, no trailing period ("Add the
  merge queue"); body in prose paragraphs saying what changed for the person, wrapped at about
  72 columns.
- Never commit `build/`, `compile_commands.json`, or anything from a data folder.
- No force push without being asked.
- `.github/workflows/ci.yml` runs on GitHub for every pull request and push to `main`:
  `make headless` on Linux with clang and with gcc, and on macOS `make werror`, `make unit`,
  `make test`, the release build, the bundle and the OpenGL renderer; `make format-check`;
  every night, `make properties`. A failure of `make test` fails the run. `make check` on a
  machine with a display is still what to run before pushing; `make ci-linux`, where Docker
  runs, adds the two Linux jobs, for a change outside `src/app`.
- A global gitignore can hide a new file from git (a rule `local.*` once kept a test script
  out of the repository, and the run on GitHub failed for it): after adding a file, check
  that `git status` shows it.
