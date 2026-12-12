# Navigation

Rev shows one page per tab: the inbox, a pull request, an issue, a repository, a local
repository, the settings. Every tab has its own history.

## Using it

### Tabs

The inbox is always the first tab and cannot be closed. Its badge counts the items of the
groups whose Count switch is on (see [inbox-rules.md](inbox-rules.md)).

| Action | How |
| --- | --- |
| New tab | Cmd `T`, or the `+` at the end of the tab bar: both open the launcher |
| Close | Cmd `W`, the `×` of the tab, or a middle click on it |
| Reopen the tab closed last | Cmd Shift `T` |
| Next, previous | Ctrl Tab, Ctrl Shift Tab |
| A tab by its place | Cmd `1` to `9` |

A click on a link or a row opens it in the current tab; with Cmd held (or Cmd Enter from the
keyboard) it opens in a new tab. From the inbox, items always open in a new tab, so the inbox
stays where it is.

A local repository has one tab: opening it again switches to that tab.

### History

Cmd `[` goes back and Cmd `]` forward, within the tab. The two arrows at the left of the tab
bar do the same. Each page remembers where it was scrolled.

### The launcher

Cmd `T` opens it. Type, then Enter; Up and Down (or Ctrl `P`, Ctrl `N`) choose a row; Cmd `T`
again or Escape closes it.

| What you type | What opens |
| --- | --- |
| `owner/repo` | That repository's page |
| `owner/repo#12` | That pull request or issue |
| A GitHub link (`https://github.com/owner/repo/pull/12`, `.../issues/3`, `.../owner/repo`) | What it points to |
| A path (`~/code/project`, `/abs/path`, `.`) | The local review of the repository there |
| Part of a name | The actions and recent repositories that match |

With nothing typed it lists the actions (Inbox, Open local repository…, Settings page, Open
Settings, Open Default Settings, Open Keymap, Open Default Keymap, Refresh, Sync status, About
Rev) and the repositories opened recently, GitHub and local.

A folder dropped on the window opens its local review.

### Breadcrumbs

At the top of a page: the repository, the section, and what is shown.

- The repository's name goes to its Home (a local repository: its Review).
- The section opens the Go to menu.

### Go to

`G` opens a menu of the sections of the repository the page belongs to. Press the letter of a
section, or click it.

| Page | Sections |
| --- | --- |
| A GitHub repository, a pull request, an issue | Home `H`, Files `F`, Commits `C`, Pull requests `P`, Issues `I` |
| A local repository | Review `R`, Files `F`, Commits `C`, Discussion `D` |

`G` a second time switches the menu to "in a new tab": `G` `F` shows the files here, `G` `G`
`F` in a new tab. Cmd Click on a row does the same.

## Limits

- Tabs cannot be reordered or pinned.
- The open tabs are not restored when Rev starts again: it starts on the inbox. Recent
  repositories are in the launcher.
- Only the last 12 repositories are remembered as recent.
- The launcher does not search GitHub: a repository is opened by its full `owner/repo`.
