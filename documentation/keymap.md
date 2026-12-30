# Keymap

The keys of Rev can be changed in `keymap.json`, a file in the configuration folder (see
[settings.md](settings.md)). Rev > Settings > **Open Keymap** opens it in a tab; **Open Default
Keymap** shows every key that can be changed and the name of its action. Both are also actions
of the launcher.

## Using it

The file is a list of groups. A group has `bindings`, from keys to the name of an action, and
may have a `context`, which says where they hold.

```json
// Rev keymap. Bindings here win over the defaults; null unbinds a key.
[
    {
        "bindings": {
            "cmd-shift-r": "refresh",
            "cmd-w": null
        }
    },
    {
        "context": "inbox",
        "bindings": {
            "x": "done"
        }
    }
]
```

Cmd `S` saves the file and applies it. The shortcut hints (`/`) and the menu bar then show
your keys.

- A binding of yours wins over the default one for the same key.
- The default key of an action keeps working beside yours. To free it, bind it to `null`, or
  to another action.
- `null` makes a key do nothing.

### Keys

Modifiers, then the key, joined by `-`: `cmd-shift-p`, `ctrl-tab`, `shift-d`, `/`.

| Part | Names |
| --- | --- |
| Modifiers | `cmd` (Command on macOS, Control on Linux), `ctrl`, `alt`, `shift` |
| Named keys | `left` `right` `up` `down` `home` `end` `pageup` `pagedown` `enter` `tab` `backspace` `delete` `escape` `space`, `f1` to `f12` |
| Other keys | The character the key types without Shift: `a`, `1`, `/`, `[`, `,` |

### Contexts

| Context | Where it holds |
| --- | --- |
| (none) | Everywhere |
| `inbox` | The inbox |
| `pull` | A pull request or an issue |
| `diff` | Every section of a pull request but its Discussion (Changes, Commits, Checks), and the Review and Commits of a local repository |
| `files` | The Files of a repository |
| `field` | While a text field has the keys |

Where two contexts hold, the more particular wins: `field`, then `diff` or `files`, then
`inbox` or `pull`, then the bindings without a context.

A key without Cmd or Ctrl is text while a text field has the keys: it is never an action
there, whatever the keymap says.

### Actions

The names are those of Open Default Keymap. Without a context: `new-tab`,
`open-local-repository`, `close-tab`, `reopen-closed-tab`, `next-tab`, `previous-tab`, `back`,
`forward`, `tab-1` to `tab-9`, `open-settings`, `refresh`, `search-in-repository`, `quit`,
`toggle-shortcut-hints`, `go-to-section`, `next-row`, `previous-row`, `cursor-to-top`,
`cursor-to-middle`, `cursor-to-bottom`, `half-page-down`, `half-page-up`, `switch-pane`,
`toggle-agent`, `open`, `open-in-new-tab`.

| Context | Actions |
| --- | --- |
| `inbox` | `toggle-preview`, `open-changes`, `done`, `later`, `item-menu`, `filter-by-repository` |
| `pull` | `discussion`, `changes`, `commits`, `checks`, `next-activity`, `previous-activity`, `write-comment`, `done`, `later`, `merge`, `reply-to-thread`, `resolve-thread`, `item-menu` |
| `diff` | `show-unreviewed`, `show-reviewed`, `show-all`, `toggle-unchanged-lines`, `toggle-reviewed`, `comment-on-line`, `resolve-thread`, `edit-or-suggest`, `explain-with-agent`, `ask-agent`, `next-thread`, `previous-thread`, `review` |
| `files` | `toggle-blame`, `file-history` |
| `field` | `send`, `preview-markdown`, `save` |

An action is bound in a context where it exists: `done` bound without a context works in the
inbox and in a pull request, and does nothing elsewhere.

### Messages

| Message | Meaning |
| --- | --- |
| `keymap.json: ...` | The file is not JSON, or is not a list of groups. No binding of it is used |
| `keymap: cannot read "KEYS"` | The keys of one binding are not understood. The others are used |
| `unknown action "NAME"` | Shown when the key is pressed: no action has that name |

## Limits

- One key for a binding: sequences of two keys (`cmd-k cmd-s`) are not read.
- Only the keys listed in Open Default Keymap can be changed. The keys inside a menu, a dialog,
  the launcher, the review dialog and the About panel are fixed, and so are the keys of a text
  field (the arrows, copy and paste), Escape, and the keys of the pages not named under
  Contexts (the lists of a repository, the discussion of a local repository).
- A key held down (Shift `C`, Shift `X` and Shift `Q` on the lines of a diff) is released as
  the default key of its action too, so the lines selected while it is held end with it. Only
  the key pressed last is remembered: with two bound keys held at once, the first is released
  as itself.
- A key works by pressing, for the interface, the default key of its action. The default key
  of an action in one context is not told apart from the same key in a wider one.
- The menu bar shows your key for the actions that hold everywhere; a key without Cmd or Ctrl
  is not shown there, as before.
- Reading the file, its messages, what a key becomes on every page and which key is shown for
  an action are covered by unit tests and properties, and one key of a `keymap.json` by
  `make test`. The drawing of a changed key in the hints and in the menu bar was not checked,
  and neither was anything on Linux.
