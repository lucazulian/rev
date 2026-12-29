# Changes

The Changes of a pull request are its diff, read change by change. The same view shows the diff
of one commit, the "New changes" since you last marked a pull request Done, and the changes of
a [local repository](local-review.md).

## Using it

### The repository's copy

To show a diff Rev keeps a copy of the repository (see [repositories.md](repositories.md)).
Repositories up to 100 MB are copied without asking, as soon as a pull request of theirs is in
the inbox. For a larger one the Changes show its size and **Fetch the repository**, once.

### The layout

On the left, the changed files as a tree, with `A`, `M`, `D` or `R` for added, modified,
deleted, renamed, and a check for files wholly reviewed (a dot for partly). On the right, the
files one after the other, each with its hunks. `W` moves the keys between the two; in the
tree, `J` and `K` choose a file and Enter jumps to it.

The header of the file at the top of the view stays in sight while its lines scroll. A click on
a header folds the file.

Inside a changed line, the words that changed are marked. Code is colored by its language.

A line wider than the view stays inside it. The wheel or the trackpad moved sideways, or `H`
and `L` (or Left and Right), move the code of every file together under the line numbers,
which stay; a bar at the bottom of the view shows how far, and can be dragged. The code goes
as far as the end of the widest line painted so far, so the bar shortens when a wider line
comes into view. Changing the filter, folding or unfolding a file, and a diff read again put
the code back at its left edge; so does jumping to a file from the tree.

`E`, or "Show unchanged lines", shows each file whole instead of three lines around each
change; `E` again goes back.

### Reviewed

Every hunk has **Mark as reviewed**, and every file a **Reviewed** box that marks all its hunks
(Shift `R` with the pointer or the cursor anywhere in the file). The bar at the top filters:

| Tab | Key | Shows |
| --- | --- | --- |
| Unreviewed | `1` | What is left to read. Marking something makes it leave the list |
| Reviewed | `2` | What you marked |
| All | `3` | Everything |

Each tab shows its count. When nothing is left, Unreviewed says "All changes reviewed".

What is reviewed is remembered by the content of the change, not by its position or commit. So
after a rebase or a force-push, the changes you read are still marked, and only what is really
new shows as unreviewed. A hunk that was edited counts as new.

Two hunks of a file that make the same change are two changes: each has its own mark. They are
told apart by their order in the file, the first, the second and so on, not by their lines.

A file with no lines to show (a binary file, a file whose mode alone changed, a rename, an
empty file) is marked as a whole. Its mark is of what changed: the two versions git names, the
modes, the name it had. A binary file changed again is unreviewed again.

A last line that does not end with a line break says so after its text ("No line break at the
end"), so that a change of that alone can be read.

The marks are kept on this computer (see [storage.md](storage.md)); they are not GitHub's
"Viewed" checkboxes.

### Moving

| Key | What it does |
| --- | --- |
| `J`, `K` | Next, previous line, thread or file header |
| Ctrl `K`, Ctrl `M`, Ctrl `J` | The cursor to the top, middle, bottom of the view |
| Ctrl `D`, Ctrl `U` | Half a page |
| `H`, `L`, Left, Right | The code to the left, to the right |
| `N`, `P` | Next, previous thread |

Contextual keys act on the line under the pointer, when the pointer moved last, else on the
cursor's line.

### Comments on lines

Shift `C` on a line, or a click on the `+` that appears at its left, opens a box under it.

To comment on several lines, press the `+` of the first (or of the last), drag to the other end
and release: the lines between are highlighted while you drag, and the box opens under the
last. From the keyboard, hold Shift `C` on one end, move the pointer to the other and release
the key. The comment quotes all the lines.

On a pull request such a comment is a draft of your [review](reviews.md). Threads already on
the pull request are shown under their lines, with Reply (Shift `C`) and Resolve (Shift `S`).

### The agent

Shift A opens [the agent's panel](agent.md) beside the changes. Comments the agent proposes
show under their lines, marked "Proposed by the agent", with **Accept** (the comment becomes a
draft of your review), **Discuss** and **Dismiss**. What you and the agent say about a proposal
shows under it, like the replies of a thread. Shift X asks it to explain the line, the
lines, the hunk or the file under the pointer; Shift Q keeps that selection for a question of
yours. The field of a new comment has the same under it: **Explain** (or **Ask agent**, once
you wrote a question there) and **Review**, about the lines of the comment.

### The whole file

Cmd Click on a line opens the file at that line in a new tab, at the pull request's head, with
its blame and history (see [files-and-search.md](files-and-search.md)). Cmd Shift `F` searches
all files at that revision.

### One commit, and New changes

A commit opened from the Commits section, and the "New changes" opened from the inbox, use the
same view with a banner saying what is compared, and **Show all changes** to return to the
whole pull request. Reviewed marks are shared: a hunk read in a commit is read in the whole.

In the diff of one commit, only the threads that sit exactly on its lines are shown.

## Limits

- One column only: no side-by-side view.
- Whole files that are binary are named but not shown; images are not rendered.
- A selection of several lines does not scroll the view: both ends must be on screen. Its
  lines must be of one file, and on a pull request of one hunk (see [reviews.md](reviews.md)).
  The button released elsewhere comments on the line it was pressed on.
- Dragging from the `+` is checked by `make test` in a local review, not on a pull request;
  holding Shift `C` has no check.
- Lines longer than 10000 bytes are cut there, as are those of the Files view.
- Long lines are not wrapped. A wheel without a sideways axis needs the keys, the bar, or
  Shift where the system turns that into a sideways scroll (macOS does); the wheel moves the
  code sideways only with the pointer over the code, not over the line numbers. What is past
  the 10000 bytes of a cut line cannot be reached.
- Marking something reviewed while a filter is on brings the code back to its left edge:
  what is shown changed, and its width is learned again. No check covers it, and it was not
  looked at in a picture.
- When one of several equal hunks of a file goes away, those after it take the marks of those
  before: with the first of two marked and then removed, the one that is left shows as
  reviewed.
- A mark of a binary file that git does not track yet is of its size and the time it was
  written: writing it again with the same bytes makes it unreviewed. Once git tracks the
  file, it is a new mark.
- Marks made by an earlier version on files with no lines to show (binary, mode only, renamed,
  empty) are not found again: those files show as unreviewed once.
- A carriage return at the end of a line is not shown. A change that only turns the line
  endings of a file from one kind to the other shows pairs of equal lines.
- A copy is not looked for: a copied file shows as added.
- The wheel and the bars are checked by unit tests of the scrolling itself, not in the diff:
  that the code stays inside its file, that the numbers stay, the keys, and the return to the
  left edge were looked at in pictures of a local review, with lines of Chinese and Japanese
  characters and emoji. None of it was tried with a real trackpad, nor on a pull request.
- Whitespace changes cannot be hidden.
- Syntax colors come from a small built-in lexer (keywords, strings, comments, numbers), not a
  grammar per language.
- Renames are detected by git; a file both renamed and heavily edited may show as a deletion
  and an addition.
