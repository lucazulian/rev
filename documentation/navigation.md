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
| A GitHub link (`https://github.com/owner/repo/pull/12`, `.../issues/3`, `.../owner/repo`, with or without `https://` and `www.`) | What it points to; a pull request or issue seen before shows its title |
| A link of GitHub Enterprise (`https://git.example.com/owner/repo/pull/12`) | That pull request or issue, asked of the API Rev is connected to |
| A path (`~/code/project`, `/abs/path`, `.`) | The local review of the repository there |
| Words of a title, an author, a branch, a label | The pull requests and issues that match, then the actions and recent repositories |
| `#12`, `12`, `@login` | The pull requests and issues with that number, or by that author |

### Finding a pull request reviewed before

The launcher finds pull requests and issues that are no longer in the inbox: reviewed, marked
Done, closed or merged. It looks in two places.

- What Rev has seen: the items of the inbox, and every pull request or issue opened before,
  whose document is kept in `cache/` of the data folder (see [Storage](storage.md)). Rev
  reads that folder when it starts and again once connected; an item opened or refreshed
  later is added as it arrives. Every word typed must be found in the item's title, number,
  `owner/repo`, author, branch, base or labels; when no item has them all, the title is
  matched loosely (letters in order) from three characters on.
- GitHub: when Rev is connected, 400 ms after the last key, the text is searched among the
  pull requests and issues the person reviewed (`reviewed-by:`), then among those they are
  involved in (`involves:`: wrote, were asked to review, commented on, were mentioned in),
  20 of each at most, the most recently updated first. "Searching…" shows at the right of
  the field meanwhile. A text shorter than three characters, a path or an address is not
  searched.

Each row shows `owner/repo #N`, "reviewed" when the person sent a review to it, and "GitHub"
when it was found only by the search. Those Rev has seen come first, the best match first; at
most 12 are listed.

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
`F` in a new tab. Cmd Click on a row does the same. A local repository has one tab: its
sections always open in it.

### Scrolling

A list or a page longer than its place scrolls with the wheel or the trackpad, and shows a bar
along its right edge. The bar's thumb can be dragged: it lights under the pointer, and a press
on it is the bar's, not the row's under it. The diff has a second bar along its bottom, for
lines wider than the view (see [changes.md](changes.md)).

## Limits

- Tabs cannot be reordered or pinned.
- Only the last 20 closed tabs can be reopened, each on the page it showed, without its
  history. A local repository that is open again is switched to instead.
- A click on a scrollbar outside its thumb does nothing: it does not jump there, nor move by a
  page. Dragging a thumb is checked by unit tests of the scrolling itself; in the application it
  was looked at in pictures of the two bars of a local review's diff, and on no other list.
- The open tabs are not restored when Rev starts again: it starts on the inbox. Recent
  repositories are in the launcher.
- Only the last 12 repositories are remembered as recent.
- The launcher does not search repositories on GitHub: a repository is opened by its full
  `owner/repo`.
- "Reviewed" in the list of what Rev has seen comes from the reviews in the cached document
  and from the outbox: a review sent from the website to a pull request Rev never opened is
  only known through the search of GitHub.
- The search of GitHub uses its search of issues, with the text as it was typed: GitHub's
  own rules decide what matches (whole words, no loose matching), and it is limited to 30
  searches a minute. It was only run against the stand-in for GitHub, never against GitHub.
- An item that was never opened and is not in the inbox is found only by the search of
  GitHub, so not while offline.
- The list of what Rev has seen is read again only when Rev starts or connects: a document
  removed from `cache/` stays listed until then.
