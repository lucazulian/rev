# Building and running

Rev is written in C11 and built with CMake and Ninja. The `Makefile` wraps the common tasks.

## Dependencies

| What | Why |
| --- | --- |
| CMake 3.20+, Ninja, pkg-config, a C compiler (clang or gcc) | The build |
| SDL3 | The window, input, the clipboard |
| FreeType, HarfBuzz | Text |
| OpenSSL 3 | The TLS layer (`src/platform/tls.c`), which the build links and the tests run; the requests themselves go through curl |
| git | At run time: clones, diffs, blame, search |
| curl | At run time: every request over HTTPS (GitHub, pictures, a model, a download) |
| Python 3 | Only for `make unit`, `make test`, `make mutate` and `make demo` |
| clang-format | Only for `make format` |

On macOS: `brew install cmake ninja pkg-config sdl3 freetype harfbuzz openssl@3`. Rendering uses Metal on
macOS and OpenGL elsewhere.

## Make targets

| Target | What it does |
| --- | --- |
| `make` | Debug build with ASan and UBSan, in `build/debug` |
| `make release` | Optimised build, in `build/release` |
| `make run` | Builds the optimised program and opens it; `make run ARGS="review ."` passes arguments |
| `make demo` | Opens Rev against a stand-in for GitHub, with a pull request, an issue and a local repository. No account is needed and none of your data is touched (everything is in `build/demo`) |
| `make unit` | Unit tests and property tests under ASan and UBSan. No display needed. See [testing.md](testing.md) |
| `make headless` | The layers under the application and their tests, without the application: no SDL3, FreeType or HarfBuzz needed. Optimised, with ASan and UBSan, in `build/headless`. `WERROR=ON` makes warnings errors. This is what builds on Linux |
| `make properties` | Every property test with `PROP_SCALE` times its cases (default 20), on an optimised build with sanitizers, `build/sanopt`. See [property-and-mutation-tests.md](property-and-mutation-tests.md) |
| `make mutate SRC=file.c FILTER=word` | Mutation testing of a source file, in `build/mutate` |
| `make test` | `make unit`, then drives the application with scripts and checks what it did. Needs a display. See [testing.md](testing.md) |
| `make screenshots` | macOS: takes the pictures of the README again (`tests/screenshots.sh`), from the fixture and the stand-in for GitHub, into `documentation/screenshots`. Needs a display |
| `make app` | macOS: `build/Rev.app`, with its icon, signed ad hoc |
| `make install` | Links the program into `PREFIX/bin` (default `~/.local`) |
| `make format` | clang-format on Rev's own sources and the tests (`src/app`, `tests`) |
| `make format-check` | Fails if they are not formatted |
| `make werror` | Debug build with warnings as errors, in `build/werror` |
| `make check` | `format-check`, `werror` and `test`, stopping at the first failure |
| `make ci-linux` | The Linux jobs GitHub runs, in a container: `make headless` with clang and warnings as errors, then with gcc. Needs Docker running. `CI_CC=gcc` runs one of them. See [testing.md](testing.md#on-your-machine-as-on-github) |
| `make ci-linux-shell` | A shell in that container, on the build of clang (`CI_CC=gcc` for the other) |
| `make clean` | Removes `build` |

`PORT` (default 8765) is the port of the stand-in for GitHub in `make demo` and `make test`.

Without make:

```sh
cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/release
build/release/rev
```

`-DREV_SANITIZE=address,undefined` turns the sanitizers on. `-DREV_APP=OFF` leaves the
application, its window and its renderer out: what `make headless` builds.

## Nix

Without Homebrew or a distribution's packages, Nix builds Rev on macOS and Linux from the
checkout, with every dependency taken from nixpkgs:

```sh
nix-build              # Rev in ./result: ./result/bin/rev
nix-env -if .          # or install it in your profile
```

`default.nix` at the root takes nixpkgs from `<nixpkgs>` (pass another with
`--arg pkgs 'import /path/to/nixpkgs {}'`) and calls `packaging/nix/package.nix`, an ordinary
`callPackage` derivation that an overlay or a flake can call too. It builds only `rev`, in
nixpkgs' `Release` build type, and installs:

| System | What | Where |
| --- | --- | --- |
| macOS | The application bundle, as `make app` makes it, with an ad-hoc signature | `result/Applications/Rev.app`, and `result/bin/rev` pointing into it |
| Linux | The program, its icon at seven sizes and a desktop entry | `result/bin/rev`, `result/share/icons`, `result/share/applications` |

The version is the one `src/app/app.h` states (`REV_VERSION`); the build has no git checkout,
so the About panel shows the commit as `unknown`. On Linux the package points the
default fonts at nixpkgs' DejaVu fonts, since NixOS has no `/usr/share/fonts`, and puts
nixpkgs' git after the `PATH` of the program, so a git of your own is used when there is one.

## The macOS application

`make app` puts the program in a bundle so that macOS shows its name and icon in the Dock and
the Finder, and lets it show notifications. The icon is drawn by the program itself
(`rev --write-icon <file.png> <size>`) from the logo in `assets/logo.svg`.

## The sources

| Folder | What is in it |
| --- | --- |
| `src/app` | Rev itself: the interface, the model, sync, the command line |
| `src/base`, `src/platform`, `src/gfx`, `src/net`, `src/text`, `src/workspace` | The layers under the application: strings and JSON, the window, rendering, HTTP and the GitHub requests, diff and Markdown, git |
| `src/ai` | The agent, without a window: talking to a model (`provider.c`), Rev Agent and its conversation (`agent.c`), its three read-only tools (`tools.c`), external agents (`acp.c`, `mcp.c`), a repository's rules file (`rules.c`), finding or downloading Claude Agent (`install.c`) |
| `src/telemetry` | What Rev measures about itself, without a window: series and events (`telemetry.c`), crash and hang reports (`diagnostics.c`), who uses the processor (`cpu.c`) and the memory (`memory.c`) |
| `assets`, `icons` | The logo, and icons embedded in the program |
| `tests` | Unit and property tests, the stand-ins for GitHub, for a model and for an external agent, the fixture and the scripts of `make test` |
| `tools` | `mutate.py`, the mutation testing tool |
| `cmake` | `version.cmake`, run at every build: it writes `generated/version.h` in the build folder with the commit being built |
| `packaging/macos` | `Info.plist` of the bundle; `embedded.plist`, linked into the program so that the menu bar says Rev when it is started outside the bundle |
| `packaging/nix`, `default.nix` | The Nix package |

In `src/app`:

| File | What it holds |
| --- | --- |
| `app.h` | Every type and function shared by the files below |
| `entry.c` | `main`; apart so that the tests can link the rest |
| `main.c` | Start-up, the event loop, tabs and history, global keys, the script runner |
| `ui.c` | The theme, text, icons, buttons, text fields, Markdown, the logo |
| `store.c` | Settings, the inbox, the outbox, drafts and local comments on disk |
| `keymap.c` | The default keys, `keymap.json` |
| `config.c` | `settings.json` and `keymap.json` in a tab, with colors and a check of the text, and their defaults |
| `gh.c` | Requests to GitHub and reading their answers |
| `sync.c` | Connecting, polling, clones, the outbox worker |
| `repo.c` | git, reading diffs, syntax colors |
| `inbox.c`, `pull.c`, `checks.c`, `diffview.c`, `files.c`, `launcher.c` | The views |
| `agentpanel.c` | The agent's panel: the conversation, the proposals, an external agent's choices, the line of figures, its width, what is kept of them |
| `statusbar.c` | The status bar and its meters, the performance panel, the telemetry panel |
| `menus.c` | The menu bar of macOS, and the icon in the system's menu bar |
| `history.c` | The pull requests and issues seen before, read from the cache, and the search of GitHub that finds them for the launcher |
| `images.c` | Pictures from the network: the images of Markdown and the avatars, downloaded, kept on disk, made into textures |
| `cli.c` | `rev review`, `rev open`, `rev agent`, installing the command |

## Limits

- Tested on macOS only. On Linux the layers under the application have been built and tested
  in a container (`make ci-linux`); the application has not been built there.
- No Windows build.
- The logo is written into `src/app/ui.c` as well as `assets/logo.svg`: changing one does not
  change the other.
- The Nix package has not been built: Nix is not installed where Rev was written. There is no
  `flake.nix`: use `default.nix`, or call `packaging/nix/package.nix` from a flake of your own.
- In a Nix installation on Linux, Settings > About > Install CLI links the program without the
  wrapper that adds git to its `PATH`. It is not needed there: `rev` is already on the `PATH`.
- Rev is GPLv3.
