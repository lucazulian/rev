# Keyboard

Everything in Rev can be done from the keyboard. Keys without a modifier act on what is shown;
they are not heard while you type in a text field (Cmd chords still are).

## Using it

The keys below are the defaults. They can be changed in `keymap.json`: see
[keymap.md](keymap.md).

### Shortcut hints

`/` shows, beside every button and action on screen, the key that triggers it. `/` again hides
them. The hints are contextual: they show the keys of what the pointer or the cursor is on.
The keys of the inbox's list that have no button (`J`, `K`, `C`, `M`, `F`, `S`, `W`) are shown
in a strip at the bottom of the list.

### The cursor

Lists and diffs have a cursor, moved with `J` and `K` (or the arrows). Where the pointer was
moved last, the row under the pointer is the target of contextual keys instead; pressing `J` or
`K` gives the target back to the cursor.

| Key | What it does |
| --- | --- |
| `J`, Down | Next row |
| `K`, Up | Previous row |
| Ctrl `K` / Ctrl `M` / Ctrl `J` | Cursor to the top, the middle, the bottom of the view |
| Ctrl `D` / Ctrl `U` | Half a page down, up |
| `H`, `L`, Left, Right | In a diff: the code to the left, to the right |
| `W` | Switch between the two panes (list and preview, tree and diff, tree and file) |
| Enter | Open the row; with Cmd, in a new tab |

### Everywhere

| Key | What it does |
| --- | --- |
| Cmd `T` | The launcher |
| Cmd `O` | Pick a folder and open its local review |
| Cmd `W` | Close the tab |
| Cmd Shift `T` | Reopen the tab closed last |
| Ctrl Tab, Ctrl Shift Tab | Next, previous tab |
| Cmd `1` to `9` | That tab; Cmd `1` is the inbox |
| Cmd `[`, Cmd `]` | Back, forward in the tab's history |
| `G` | The Go to menu; `G` again for a new tab |
| Cmd Shift `F` | Search all files of the repository shown |
| Cmd `R` | Refresh |
| Cmd `,` | Open `settings.json` (see [settings.md](settings.md)) |
| `/` | Shortcut hints |
| Cmd `Q` | Quit |
| Escape | Close a menu or a dialog, cancel a comment |

On macOS the same actions are in the [menu bar](menus.md).

### Inbox

| Key | What it does |
| --- | --- |
| `S` | Show or hide the preview pane |
| `F` | Filter by repository; Enter keeps it, Escape out of the field clears it |
| Enter | Open the item in a new tab |
| `C` | Open a pull request's Changes in a new tab |
| Shift `D` | Done |
| Shift `L` | Mark for later, or bring back |
| `M` | The item's menu |
| `W` | Keys go to the preview pane, or back to the list |

### A pull request or an issue

| Key | What it does |
| --- | --- |
| `D`, `C`, `O`, `X` | Discussion, Changes, Commits, Checks |
| `N`, `P` | Next, previous new activity (Discussion); next, previous thread (Changes) |
| `R` | Discussion: write a comment. Changes, Commits and Checks: the Review dialog |
| `J`, `K` | Checks: the next, the previous check. Ctrl `D`, Ctrl `U` scroll its log |
| Shift `D` | Done |
| Shift `L` | Mark for later |
| Shift `M` | Merge, with the method shown on the button |
| Shift `U` | Update the branch, when it is out of date with its base |
| Shift `A` | Open or close [the agent's panel](agent.md); also in a local review |
| `M` | The menu: Done, Mark for later, Add to inbox, Refresh (`R`), Edit title (`E`), Review with agent (`V`, a pull request), Copy GitHub link (`L`), Open on GitHub (`O`) |

The keys in the menu's parentheses work only while the menu is open.

### A diff

| Key | What it does |
| --- | --- |
| `1`, `2`, `3` | Unreviewed, Reviewed, All |
| `E` | Show or hide the unchanged lines |
| Shift `R` | Mark the file as reviewed, or not |
| Shift `C` | On a line: comment. Held while the pointer moves: select several lines. On a thread: reply. On a proposal of the agent: discuss it |
| Shift `X` | Ask [the agent](agent.md) to explain the line; held while the pointer moves, several lines; on a file's or a hunk's header, its changes |
| Shift `Q` | The same selection, kept above the agent's field for a question of yours |
| Enter | In the agent's field, and in the field under a proposal of the agent: send. Shift Enter: a new line |
| Shift `S` | On a thread: resolve, or unresolve |
| Shift `E` | On a line of a pull request: suggest an edit. In a local review: edit the file |
| `N`, `P` | Next, previous thread |
| Shift `P` | Local review of a branch: [create a pull request](local-review.md) |
| Enter | On a file's header: fold or unfold it |
| Cmd Click | On a line: the whole file at that line, in a new tab |
| Cmd Shift Click | Local review: the line in your editor |

The field of a new comment has buttons without a key for the agent: Explain (Ask agent once
something is written) and Review. So have the choices of an external agent in the panel, and
the panel's left edge, which is dragged.

### A text field

| Key | What it does |
| --- | --- |
| Cmd Enter | Send: the comment, the reply, the review |
| Cmd `P` | Preview the Markdown, or go back to editing |
| Escape | Leave the field; again, cancel |
| Cmd `S` | While editing a file in a local review: save |
| `R`, `O`, Escape | When Save found the file changed on disk: reload it from disk, overwrite it, cancel |

### Files

| Key | What it does |
| --- | --- |
| `B` | Blame on or off |
| `H` | The file's history |

## Limits

- Only the keys listed in Open Default Keymap can be changed: see the Limits of
  [keymap.md](keymap.md).
- There is no command palette: actions are in the launcher, the menus and the hints.
- Keys follow the character typed, so `/`, `[` and `]` are where your layout puts them.
