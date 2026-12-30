# Settings

The settings are a file, `settings.json`, in the configuration folder. Cmd `,` (Rev > Settings >
Open Settings) opens it in a tab to be edited; saving it applies it at once. The same settings
can be changed with switches and fields in the **Settings page**. The keys are in a second
file, `keymap.json`: see [keymap.md](keymap.md).

## The files

| Menu item (Rev > Settings) | Key | What it opens |
| --- | --- | --- |
| Open Settings | Cmd `,` | `settings.json`, to be edited. Written first when there is none |
| Open Default Settings | | Every setting at its default. Not a file: it cannot be changed |
| Open Keymap | | `keymap.json`, to be edited. Written first when there is none |
| Open Default Keymap | | Every key and the name of its action. Not a file |

The four are also actions of the launcher (Cmd `T`), with **Settings page**. On Linux, which
has no menu bar, the launcher and Cmd `,` are the way to them.

The configuration folder is the first of these that applies:

| Folder | When |
| --- | --- |
| The value of `REV_CONFIG_DIR` | When set |
| `config` inside `REV_DATA_DIR` | When `REV_DATA_DIR` is set: a test or a demo never reads your own settings |
| `$XDG_CONFIG_HOME/rev` | When `XDG_CONFIG_HOME` is set |
| `~/.config/rev` | Otherwise, on macOS too |

In the tab of a file, Cmd `S` (**Save**) writes it and applies it. A file changed by another
program is read again within a few seconds, and applied. Comments (`//` and `/* */`) and a
comma after the last element are allowed. A key left out has its default; a key Rev does not
know is ignored. A file that cannot be read as JSON is reported in a message, and the defaults
are used until it is corrected. Meanwhile the file is left as it is: a change made in the
Settings page, or from a menu, is not written over it, and Rev says "Not saved" once for each
such change. The change holds until Rev is closed or the file is read again.

### The tab of a file

The four tabs show the text as code: the lines are numbered, and keys, strings, numbers,
`true`, `false`, `null` and comments each have their color. The two default tabs are
read-only: the text can be selected and copied.

The text of `settings.json` and `keymap.json` is checked as you type, before it is saved. The
strip at the bottom of the tab says what was found, or "No problems":

| What | How it shows |
| --- | --- |
| The text is not JSON | In red, with the line and the column where it stops being read (`line 8, column 9: expected ':'`); the line is marked red |
| `settings.json` is not an object, or `keymap.json` not a list | In red, on line 1 |
| A key of `settings.json` Rev does not read | In yellow: `line 6: "own_pull" is not a setting: it is ignored`; the line is marked yellow. Looked for at the top level and inside the objects whose keys are fixed, such as `ai` and `telemetry`; not inside `groups` or `agents` |

A click on a message puts the cursor on its line. At most four messages show; the last says
how many more there are. Save writes the file whatever the strip says.

| Key | What it does |
| --- | --- |
| Enter | A new line that starts where this one does, four spaces further in after `{` or `[` |
| Tab | Four spaces |
| Up, Down, Left, Right, Home, End, with Shift to select | Move the cursor; the view follows it |
| Alt Left, Alt Right; Cmd Left, Cmd Right | By word; to the start or end of the line |
| Cmd `A`, Cmd `C`, Cmd `X`, Cmd `V` | Select all, copy, cut, paste |
| A double click | Selects the word |
| Escape | Leaves the field |

## The Settings page

The launcher's **Settings page**, or the button of that name in the tab of `settings.json`.

### General

| Setting | What it does |
| --- | --- |
| Editor | The command that opens a file at a line, for Cmd Shift Click in a [local review](local-review.md) and "Open in editor" in its files. `{file}` and `{line}` are replaced; the file is quoted for the shell |
| Appearance | System (follows the system's light or dark mode), Dark, Light |
| Download Claude Agent | Whether [the agent's panel](agent.md) may download `claude-agent-acp` when it is not in the PATH |
| Status bar | Whether the bar at the bottom shows, with [its meters](status-bar.md) |
| Menu bar icon | On macOS, whether [the icon in the system's menu bar](menu-bar-icon.md) shows while Rev runs |
| GitHub account | The login connected, and Disconnect. See [connecting.md](connecting.md) |

Editor commands:

| Editor | Command |
| --- | --- |
| VS Code | `code -g {file}:{line}` |
| Zed | `zed {file}:{line}` |
| Sublime Text | `subl {file}:{line}` |

### Inbox

"My own pull requests" and "My own issues" add what you opened to the inbox. Below them are
the groups and their rules: see [inbox-rules.md](inbox-rules.md).

### Notifications

"System notifications" shows a notification when new activity arrives in a group whose Notify
switch is on, while Rev is not the front window, and when your agent asks for a review. The
system must allow notifications from Rev too; on macOS that needs the bundle of `make app`.

What reaches the inbox at all is decided by GitHub: in your notification settings on
github.com, "On GitHub" must be among the places you are notified.

### Storage

The copies of repositories Rev keeps, with their size, and Remove for each. See
[repositories.md](repositories.md).

### About

The version, **About Rev**, **Install CLI** (see [command-line.md](command-line.md)) and the
path of the data folder.

**About Rev**, also an action of the launcher, opens a panel with the logo, the version, the
commit the program was built from and the full version string:
`<version>+<channel>.<number of commits>.<first 12 characters of the commit>`, followed by
`.modified` when it was built with changes not in the commit. The channel is `release` for
`make release`, `make app` and the Nix package, `debug` otherwise.

| Key | What it does |
| --- | --- |
| Tab, Left, Right | Move between OK and Copy |
| Enter, Space | Press the one that has the focus |
| Cmd `C` | Copy |
| Escape, or a click outside | Close |

Copy puts the three lines (name and version, commit, version string) on the clipboard and
closes the panel.

Limits of the panel:

- Built from a folder that is not a git checkout, or where git is not found, the commit is
  `unknown` and the number of commits `0`. That is the case of the Nix package.
- It has been looked at in a picture taken by a script; no check of `make test` covers it.

## settings.json

[settings.example.jsonc](settings.example.jsonc) is a file with every key, example values and
a comment on each: copy from it. The same in short:

```json
// Rev settings. Saved changes apply at once.
{
    "theme": "rev-dark",
    "editor": "code -g {file}:{line}",
    "notifications": true,
    "own_pulls": true,
    "own_issues": false,
    "groups": [
        {
            "name": "Requires me",
            "notify": true,
            "count": true,
            "rules": [
                { "repos": "", "authors": "", "type": 0, "item_ping": 0, "new_ping": 7 }
            ]
        },
        { "name": "Everything else", "notify": false, "count": true, "rules": [] }
    ],
    "ai": {
        "provider": "anthropic",
        "model": "claude-fable-5-2",
        "base_url": "https://api.anthropic.com",
        "api_key_env": "ANTHROPIC_API_KEY",
        "effort": "",
        "refusal_fallback": true,
        "max_tokens": 64000
    },
    "download_agents": true,
    "status_bar": true,
    "menu_bar_icon": true,
    "telemetry": {
        "metrics": false,
        "diagnostics": false,
        "hang_ms": 2000,
        "status_bar": true
    },
    "agents": {},
    "mcp": {}
}
```

| Key | Values |
| --- | --- |
| `theme` | `"rev-dark"` (the default), `"rev-light"`, or `{"mode": "system", "light": "rev-light", "dark": "rev-dark"}` to follow the system; `mode` can also be `"light"` or `"dark"` |
| `editor` | The command of General > Editor |
| `notifications` | System notifications |
| `own_pulls`, `own_issues` | Whether what you opened is in the inbox |
| `groups[].rules[].type` | 0 any, 1 pull requests, 2 issues |
| `item_ping`, `new_ping` | A sum of 1 (mention), 2 (review request), 4 (team) |
| `ai.provider` | `"anthropic"` (the default), or `"openai"`, `"openai-compatible"`, `"ollama"` for a server that speaks the chat completions format |
| `ai.model` | The model of Rev Agent, in [the agent's panel](agent.md). Default `claude-fable-5-2` for Anthropic; none for the others, where it must be given |
| `ai.base_url` | Default `https://api.anthropic.com`, or `http://localhost:11434/v1` for the others |
| `ai.api_key_env` | The environment variable the key is read from: `ANTHROPIC_API_KEY`, or `OPENAI_API_KEY` for the others. The key itself is never read from this file nor written to one |
| `ai.effort` | `""` (the model's default), `low`, `medium`, `high`, `xhigh`, `max` |
| `ai.refusal_fallback` | Default `true` |
| `ai.max_tokens` | 256 to 128000; default 64000, or 8192 for the others |
| `download_agents` | Whether Rev may download `claude-agent-acp` when Claude Agent is asked something and the program is not in the PATH nor downloaded before. Nothing is downloaded when the panel only shows. Default `true`. See [agent.md](agent.md) |
| `status_bar` | The bar at the bottom of the window, with the cloud of the sync and the meters. Without it the cloud floats at the bottom right. Default `true`. See [status-bar.md](status-bar.md) |
| `menu_bar_icon` | On macOS, the icon in the system's menu bar with the count of the inbox. Default `true`. See [menu-bar-icon.md](menu-bar-icon.md) |
| `telemetry` | What Rev measures about itself, kept on this computer: `true` for metrics and diagnostics together, or an object. See [status-bar.md](status-bar.md) |
| `telemetry.metrics` | Latencies, counts and gauges, in memory for the session. Default `false` |
| `telemetry.diagnostics` | The event log, and crash and hang reports in `diagnostics` of the data folder. Default `false` |
| `telemetry.hang_ms` | The main thread busy this long is a hang: 100 to 600000, `0` for no hang reports. Default `2000` |
| `telemetry.status_bar` | The telemetry button in the status bar while either is on. Default `true` |
| `agents` | External agents by name: `{"NAME": {"command": ["program", "argument"], "env": {"NAME": "value"}}}`. In `env`, a value `"$NAME"` is taken from Rev's environment. Claude Agent (`claude-agent-acp`) is always there unless an entry has its name |
| `mcp` | MCP servers by name: `{"NAME": {"command": ["program", "argument"], "env": {"NAME": "$VAR"}, "tools": ["tool"]}}`. Rev Agent is offered only the tools of `tools`, none without it; an external agent is given the servers and is not limited by `tools`. At most 16. See [agent.md](agent.md) |

An entry of `agents` whose `command` is not a list of words is left out, with the message
`agents: "NAME" needs a "command" that is a list of words`. The same holds for `mcp`, with
`mcp: "NAME" needs a "command" that is a list of words`; a `tools` that is not a list of
names gives `mcp: the "tools" of "NAME" must be a list of names`, and no tool of that server
is offered.

A theme with another name gives the message `theme "NAME" not found` and the default. The
themes and their colors are in [themes.md](themes.md).

What Rev remembers by itself (whether the inbox shows its preview, the width of the agent's
panel, the repositories opened recently, the large repositories you agreed to copy) is not a
setting: it is in `state.json` in the [data folder](storage.md).

A `settings.json` of an earlier version, in the data folder, is moved to the configuration
folder at the first start, and its numbers for `theme` (0 system, 1 dark, 2 light) are read.
The old file is removed only once it was read as JSON and `settings.json` and `state.json`
were written: one that cannot be read, or cannot be moved, stays where it is and is tried
again at the next start.

## Limits

- No settings for fonts or sizes. There are two themes, `rev-dark` and `rev-light`; a theme
  cannot be written or added.
- A change made in the Settings page writes the whole of `settings.json` again: comments and
  the order of the keys you wrote are lost. Until such a change, the file is left as you wrote
  it.
- `ai`, `agents` and `mcp` have no controls in the Settings page (only the download of Claude Agent
  has one): they are edited in the file. A change of them applies to the next conversation,
  or to the next agent chosen in the panel. The model, mode and options an external agent
  offers are chosen in the panel and are not kept in any file.
- `telemetry` has no controls in the Settings page either: it is edited in the file.
- The editor of the tab is a small one: no undo, no search, no closing of brackets, no
  completion of keys, and the lists of choices of a key are not offered. A long line is
  wrapped, not scrolled sideways.
- The check knows JSON and the names of the settings, not their values: a value of the wrong
  type or out of range is not reported, and is ignored or brought into range when read.
  Unknown keys inside `groups`, `agents` and `mcp` are not reported, nor anything of `keymap.json`
  beyond its being a list: a key or an action it cannot read is told in a message when the
  file is saved. What was typed and not saved is lost when the file changes
  on disk, and when the tab is closed.
- `make test` opens `settings.json` from the empty inbox, replaces its text, saves it and checks the
  file and the theme applied; unit tests cover the files written when missing, one tab for
  each, the reading of a file changed by another program, the colors and what the check
  says of a text. The numbered lines, the marks, the strip of messages and the read-only
  tabs are only looked at in a picture, and the Settings page has no check.
- At most 12 groups, each with at most 8 rules.
