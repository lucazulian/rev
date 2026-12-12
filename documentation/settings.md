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
program is read again within a few seconds, and applied. Comments (`//`) and a comma after the
last element are allowed. A key left out has its default; a key Rev does not know is ignored.
A file that cannot be read as JSON is reported in a message, and the defaults are used until
it is corrected.

## The Settings page

The launcher's **Settings page**, or the button of that name in the tab of `settings.json`.

### General

| Setting | What it does |
| --- | --- |
| Editor | The command that opens a file at a line, for Cmd Shift Click in a [local review](local-review.md) and "Open in editor" in its files. `{file}` and `{line}` are replaced; the file is quoted for the shell |
| Appearance | System (follows the system's light or dark mode), Dark, Light |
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
    ]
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

A theme with another name gives the message `theme "NAME" not found` and the default. The
themes and their colors are in [themes.md](themes.md).

What Rev remembers by itself (whether the inbox shows its preview, the repositories opened
recently, the large repositories you agreed to copy) is not a setting: it is in `state.json`
in the [data folder](storage.md).

A `settings.json` of an earlier version, in the data folder, is moved to the configuration
folder at the first start, and its numbers for `theme` (0 system, 1 dark, 2 light) are read.

## Limits

- No settings for fonts or sizes. There are two themes, `rev-dark` and `rev-light`; a theme
  cannot be written or added.
- A change made in the Settings page writes the whole of `settings.json` again: comments and
  the order of the keys you wrote are lost. Until such a change, the file is left as you wrote
  it.
- The editor of the tab is a plain text field: no undo beyond the field's own, no syntax
  colors, no check before saving. What was typed and not saved is lost when the file changes
  on disk, and when the tab is closed.
- `make test` opens `settings.json` from the empty inbox, replaces its text, saves it and checks the
  file and the theme applied; unit tests cover the files written when missing, one tab for
  each, and the reading of a file changed by another program. The read-only tabs are only
  looked at in a picture, and the Settings page has no check.
- At most 12 groups, each with at most 8 rules.
