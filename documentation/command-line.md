# Command line

The program is `rev`. Without arguments it opens the application.

```
rev                    Open the application
rev review [path]      Review the changes of a local repository (default: .)
rev open [path]        Browse the files of a local repository
rev agent              Instructions for a coding agent
rev --help             The usage
rev --version          The version
```

## Using it

### Installing the command

Settings > About > **Install CLI** links the running program as `rev` into `/usr/local/bin`,
or into `~/.local/bin` when the first cannot be written to. An existing link is replaced; an
existing file that is not a link is left alone and reported.

`make install` does the same from the sources (see [building.md](building.md)).

### review and open

`rev review [path]` opens the [local review](local-review.md) of the repository `path` is in;
`rev open [path]` opens its files. The path can be any folder or file inside the repository.

When Rev is already running, the command hands the repository to it and returns at once: the
running window opens (or switches to) the tab of that repository. Otherwise the command starts
the application.

Both fail, with exit code 1, when the path does not exist or is not in a git repository.

### agent

`rev agent` prints the instructions a coding agent follows. Its subcommands are in
[agents.md](agents.md).

### Other flags

| Flag | What it does |
| --- | --- |
| `--script <file>` | Runs the application hidden, driven by a script of keys and clicks. See [testing.md](testing.md) |
| `--size <W>x<H>` | The window's size in points (default 1280x820) |
| `--write-icon <file.png> <size>` | Writes the logo as a PNG and exits. Used by `make app` |

### Environment variables

| Variable | What it does |
| --- | --- |
| `REV_DATA_DIR` | The [data folder](storage.md), instead of the default |
| `REV_CONFIG_DIR` | The folder of `settings.json` and `keymap.json` (see [settings.md](settings.md)). Without it, and with `REV_DATA_DIR` set, it is `config` inside the data folder |
| `REV_TOKEN` | The GitHub token, instead of the saved one or the GitHub CLI's |
| `REV_API_BASE` | The address of the GitHub API (default `https://api.github.com`). Plain `http` is accepted for `localhost` and `127.0.0.1` only |
| `REV_CLONE_BASE` | A folder of bare repositories (`<owner>/<repo>.git`) cloned from instead of github.com |

The last two exist for the tests.

### Exit codes

| Code | Meaning |
| --- | --- |
| 0 | Done |
| 1 | A wrong argument, a path that is not a repository, an unknown command |
| 2, 3 | `rev agent wait` only: see [agents.md](agents.md) |

## Limits

- `rev review` started from a terminal stays in the foreground until the window closes, unless
  Rev was already running.
- The hand-over to a running Rev is a file in the data folder, read twice a second: there is a
  short delay.
- No command opens a pull request by its address; paste it in the launcher instead.
