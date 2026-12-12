# Settings

Cmd `,` opens the settings in a tab. They are kept in `settings.json` in the
[data folder](storage.md) and saved as you change them.

## Using it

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

### settings.json

The file can be edited while Rev is closed.

```json
{
  "own_pulls": true,
  "own_issues": true,
  "notifications": true,
  "preview": true,
  "theme": 0,
  "editor": "code -g {file}:{line}",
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
  "recent": [],
  "large_ok": []
}
```

| Key | Values |
| --- | --- |
| `theme` | 0 system, 1 dark, 2 light |
| `preview` | Whether the inbox shows its preview pane |
| `groups[].rules[].type` | 0 any, 1 pull requests, 2 issues |
| `item_ping`, `new_ping` | A sum of 1 (mention), 2 (review request), 4 (team) |
| `recent` | Repositories opened recently, newest first |
| `large_ok` | Repositories over 100 MB you agreed to copy |

## Limits

- No settings for fonts, sizes or colors.
- The file is read once, at start: editing it while Rev runs is overwritten by the next change
  made in the settings.
- At most 12 groups, each with at most 8 rules.
