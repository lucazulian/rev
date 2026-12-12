# The menu bar

On macOS Rev has a menu bar. It holds the actions that do not depend on what the cursor is on;
everything else is in the launcher, the Go to menu and the shortcut hints.

## Using it

| Menu | Item | Key | What it does |
| --- | --- | --- | --- |
| Rev | About Rev | | The About panel (see [settings.md](settings.md)) |
| | Settings > Open Settings | Cmd `,` | `settings.json` in a tab (see [settings.md](settings.md)) |
| | Settings > Open Default Settings | | Every setting at its default, read-only |
| | Settings > Open Keymap | | `keymap.json` in a tab (see [keymap.md](keymap.md)) |
| | Settings > Open Default Keymap | | Every key and its action, read-only |
| | Install Command Line Tool | | Links `rev` into your PATH (see [command-line.md](command-line.md)) |
| | Hide Rev, Hide Others, Show All | Cmd `H`, Alt Cmd `H` | The system's |
| | Quit Rev | Cmd `Q` | Quits |
| File | New Tab | Cmd `T` | The launcher |
| | Open Local Repository… | Cmd `O` | Picks a folder and opens its local review |
| | Close Tab | Cmd `W` | Closes the tab; the inbox stays |
| | Reopen Closed Tab | Cmd Shift `T` | The tab closed last |
| Edit | Cut, Copy, Paste, Select All | Cmd `X`, `C`, `V`, `A` | In the text field that has the keys |
| View | Inbox | Cmd `1` | The inbox tab |
| | Filter Inbox by Repository… | | The filter of the inbox (see [inbox.md](inbox.md)); the key is `F` |
| | Refresh | Cmd `R` | Asks GitHub again |
| | Sync Status | | The sync panel (see [sync.md](sync.md)) |
| | Agent Panel | | Opens or closes [the agent's panel](agent.md) beside a pull request, an issue or a local review; the key is Shift `A` |
| | Status Bar | | Shows or hides the bar at the bottom (see [status-bar.md](status-bar.md)); the same as the setting |
| | Performance | | Opens or closes the performance panel above the status bar |
| | Telemetry | | Opens or closes the telemetry panel above the status bar; while telemetry is off it says how to turn it on |
| | Shortcut Hints | | Shows or hides the keys beside the buttons; the key is `/` |
| | Enter Full Screen | Ctrl Cmd `F` | The system's |
| Go | Back, Forward | Cmd `[`, Cmd `]` | In the tab's history |
| | Next Tab, Previous Tab | Ctrl Tab, Ctrl Shift Tab | |
| | Go to Section… | | The Go to menu; the key is `G` |
| | Search in Repository… | Cmd Shift `F` | Search in the files of the repository shown |
| Window | Minimize, Zoom, Bring All to Front | Cmd `M` | The system's |
| Help | Shortcut Hints | | The same as in View |

An item is grey when it cannot be used: Back with no history, Close Tab on the inbox, Go to
Section outside a repository, Agent Panel outside a pull request, an issue or a local review,
Performance and Telemetry while the status bar is hidden, the Edit items with no text field. While a menu or a dialog of
Rev is open, and on the page that connects to GitHub, only Quit and the Edit items work.

Choosing an item with a key presses that key in Rev, so the menu and the keyboard always do
the same thing.

## Limits

- Only macOS has a menu bar. On Linux the same actions are reached with their keys and the
  launcher.
- Keys without Cmd or Ctrl (`/`, `G`, `F`, Shift `A`) are not shown beside their items: the system would take
  the letter from the text you are typing.
- There are no menus for a pull request or a diff (Done, Merge, Review, comment): those act on
  what the cursor is on, and are in the page's buttons and the item's menu (`M`).
- The name in the menu bar comes from a property list linked into the program
  (`packaging/macos/embedded.plist`) when Rev is started outside `Rev.app`. That it reads Rev
  there has been checked through the system's answer for the name, not by looking at the bar.
- Edit has no Undo: text fields do not have one.
- `make test` chooses items of the menu bar and checks which are grey. The shortcuts typed on a
  real keyboard, and how the bar looks, have not been checked: the tests run with a hidden
  window.
