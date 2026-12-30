# Files, commits and search

Every repository Rev shows, on GitHub or local, can be browsed: its files at a revision, their
blame and history, its commits, and a search across all files.

## Using it

### Where from

| Page | Files are those of |
| --- | --- |
| A GitHub repository > Files | The default branch |
| Cmd Click on a line of a pull request's Changes | The pull request's head |
| A local repository > Files | The working tree, as it is on disk, with untracked files (ignored ones left out) |
| Cmd Click on a line of a commit's diff | That commit |

### The file tree

On the left. `J` and `K` move, Enter opens a folder or shows a file, `W` moves the keys to the
file and back. Cmd Click on a file opens it in a new tab.

### A file

Shown with line numbers and syntax colors. `J` and `K` move a line cursor, Ctrl `D` and Ctrl
`U` half a page.

| Button | Key | What it does |
| --- | --- | --- |
| Blame | `B` | A column with the author and age of each line's last change. Hover a line for the commit and its subject. `B` again hides it |
| History | `H` | The commits that touched this file; Cmd Click for a new tab |
| Open in editor | | Local repositories only: opens the file at the cursor's line in your editor. Cmd Shift Click on a line does the same |

In a local repository, blame shows "Not Committed" for lines changed since the last commit.

### Commits

The last 300 commits reachable from the revision: the short hash, the subject, the author and
the age. `J` and `K` move; Enter or a click opens the commit's diff, Cmd Enter in a new tab.

A commit's diff is the same view as the [Changes](changes.md): files, hunks, reviewed marks.
In a local repository you can comment on a commit's lines; those comments stay with the commit
(see [local-review.md](local-review.md)).

### Search all files

Cmd Shift `F`, from any page of a repository, opens the search. Type and press Enter.

- The text is searched as written, not as a pattern, ignoring case.
- In a pull request it searches the files at the pull request's head; in a repository's page,
  the default branch; in a local repository, the working tree including untracked files,
  from the page of one of its commits too.
- Up and Down choose a result; Enter opens the file at that line, Cmd Enter in a new tab.

The last search is kept while you stay in the same repository.

## Limits

- At most 500 results are listed, and at most 100 lines of one file.
- No regular expressions, no whole-word option, no filter by path, no replace.
- Files over 8 MB, and binary files, are not shown. The size is asked first: a larger file
  is not read.
- Images are not rendered.
- The file tree lists folders and files together in name order.
- The log shows 300 commits and has no search.
- The history of a file does not follow renames.
- Files cannot be edited here; in a local review, Shift `E` on a line of the diff edits its file.
