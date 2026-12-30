# Local review

Rev reviews the changes of a repository on this computer the way it reviews a pull request:
change by change, with comments under the lines. Nothing is sent anywhere, unless you create a
pull request from it. It is made for reading what you, or a coding agent, wrote before it is
committed or pushed.

## Using it

### Opening one

| How | |
| --- | --- |
| `rev review [path]` | From a terminal; see [command-line.md](command-line.md) |
| A path typed in the launcher (Cmd `T`) | `~/code/project`, or any folder inside the repository |
| "Open local repository…" in the launcher | A folder chooser |
| A folder dropped on the window | |
| A recent repository in the launcher | |

A repository has one tab. Its sections are Review, Files, Commits and Discussion (`G`, then
`R`, `F`, `C` or `D`).

### What is compared

Under the breadcrumbs: the branch checked out, "since", and the base as a button. The review
shows everything that differs between the base and the files on disk.

| Base | What the review shows |
| --- | --- |
| A branch, a tag or a commit | Everything since the point where your branch left it (the merge base): the commits of your branch and what is not committed yet |
| last commit (`HEAD`) | Only what is not committed |

Untracked files are part of the review, as added files; ignored files are not. The first 500
are: past them the review says "N more untracked files are not shown" under the last file, and
Unreviewed says that instead of "All changes reviewed" when nothing else is left.

An untracked symbolic link is shown as git would keep it: one line, the path it names. What
it leads to is not read, whether a file, a folder or nothing.

Files are found under any name git allows: with blanks, quotes, colons, backslashes, tabs, or
letters outside ASCII. That holds for the review, for the Files tree and for the search.

Before the first commit the review compares with nothing: every file is new, whether added to
git or not, and the tab names the branch the first commit will be on.

When the tab opens, the base is the repository's main branch (`origin/HEAD`, else `main`,
`master` or `develop`) when you are on another branch, and the last commit when you are on the
main branch itself. Click the base to choose another: the list has `HEAD` and the 40 most
recently committed branches, and any revision can be typed.

### Reading

The view is the one described in [changes.md](changes.md): the file tree, hunks, filters,
`E` for unchanged lines, marks.

- The diff follows the files: it is read again every two seconds, and changes on screen only
  when something differs. It waits while you write a comment or edit a file.
- When the changes cannot be read again (the base was deleted, git fails), the diff read before
  stays, under a red line that says so with git's reason. Until a reading succeeds, there is no
  Revert and Shift `E` opens nothing: neither acts on a diff that may no longer be true.
- Marking a change as reviewed stages nothing and touches no file. A change edited after you
  marked it shows as unreviewed again.
- The marks belong to the worktree and its branch: another branch, or another worktree of the
  same repository, has its own. When another branch is checked out while the tab is open, the
  review goes on with that branch's marks, within two seconds.

### Comments

Shift `C` on a line, or its `+`, writes a comment; dragging from the `+`, or holding Shift
`C`, selects several lines (see [changes.md](changes.md)). It is saved at once, on this
computer only; there are no drafts and no review to submit.

Comments follow the code: when the file changes, a comment is placed where the text of its line
is now. When that text is gone it is labelled **Code changed** and stays at its old line
number, or **Detached** at the end of the file when the line no longer exists.

The Discussion section lists every thread, Open or Resolved, with its file and line. Click the
place to go to it in the Review. There you can reply, resolve, or **Copy and resolve**: the
thread's text is put on the clipboard, ready to paste to an agent or into a note, and the
thread is resolved.

A coding agent can read these comments and answer them: see [agents.md](agents.md).

### The agent's panel

**Agent**, at the top right, or Shift A, opens [the agent's panel](agent.md): a conversation
with a model about these changes. A comment it proposes and you accept becomes a comment of
this review, signed "you". The field of a new comment also has **Explain** (or **Ask agent**,
once you wrote a question there) and **Review**, which send its lines to the agent instead of
adding a comment. It is not the coding agent of **Connect agent**, which changes the
code: see [agents.md](agents.md).

### Commits

The Commits section lists the last 300 commits of the branch. Enter opens one's diff. Comments
made there are about that commit and stay with it: they are not shown in the Review of the
working tree, but they are in the Discussion.

### Editing a file

Shift `E` on a line opens its file in an editor inside Rev. Cmd `S` (or Save) writes it;
Discard, or Escape, leaves it as it was. The review then shows the new diff.

Save writes only over the file that was opened. When the file on disk is no longer the one
Rev read (an agent, your editor or git wrote it meanwhile, or it was deleted), nothing is
written and a line under the path says so, with three choices:

| Choice | Key | |
| --- | --- | --- |
| Reload from disk | `R` | The editor takes the file as it is now; what you typed is dropped |
| Overwrite | `O` | Your text is written; what was written outside is lost |
| Cancel | Escape | Back to the editor, nothing written |

The keys are heard while the text field does not have them, as it is when the line appears.

Cmd Shift Click on a line opens it in your own editor instead, at that line. The command is in
Settings > General > Editor.

### Reverting a change

In a review of the working tree, every hunk has **Revert**. Click it, then click "Click again
to revert" within four seconds. The files in the folder go back to what the diff shows as the
old side: the commit the review compares with, which for a base other than the last commit is
the point where your branch left it, not where the base is now.

Revert writes the folder only, never git's index: what you staged stays staged, and nothing
gets staged.

| The change | Reverting it | What git then says |
| --- | --- | --- |
| Lines changed in a file | Puts the old lines back in the file (`git apply -R`) | Staged lines stay staged |
| A new file, untracked | Deletes the file | Nothing |
| A new file, staged with `git add` | Deletes the file from the folder | Still staged as new, and deleted in the folder (`AD`) |
| A new file committed on your branch | Deletes the file from the folder | Deleted, not staged |
| A deleted file | Writes it back as it was at the old side (`git restore --worktree`) | No change, when the old side is the last commit |
| A deleted file whose deletion is staged (`git rm`) | Writes it back in the folder; a toast says the deletion is still staged | Deletion staged, and the file untracked: the review shows both until you `git add` it or unstage |

Before writing, Revert reads the changes again. When they are no longer what the diff shows
(a file was edited, deleted or created again meanwhile), nothing is written: a toast says so
and the diff shows the files as they are. A deleted file is not written over one that is in
the folder again.

### Creating a pull request

When a branch is reviewed against another, **Create pull request** (Shift `P`) is beside the
base. It opens a dialog:

| Field | What it holds at first |
| --- | --- |
| The base, after "into" | The base of the review, without `origin/`; `main` when the review is of the last commit |
| Title | The commit's subject when the branch has one commit since the base; otherwise the branch's name, with `-` and `_` as spaces and a capital first letter |
| Description | The commit's body when there is one commit; otherwise empty. Markdown; Cmd `P` previews it |
| Create as a draft | Off |

**Create pull request**, Cmd Enter, or Enter in the title or the base sends it through the
[outbox](sync.md); a title and a base are needed. The page says "Creating the pull request…"
until GitHub answers; then a toast gives its number, and the pull request is in the inbox.

The repository is the one the remote `origin` names on github.com
(`git@github.com:owner/repo.git`, `https://github.com/owner/repo`, `ssh://...`). The dialog says
why it cannot be made when there is no `origin`, when `origin` is not on github.com, or when
the branch has no `origin/<branch>` (it gives the `git push -u origin <branch>` to run). When
commits of the branch are not on `origin` yet, it says how many: the pull request will not have
them until you push.

## Limits

- At most 500 untracked files are shown, the first by the order git lists them in. The others
  are counted, not read: add them to `.gitignore`, or to git, to see them. The count of the
  Review tab does not include them. The sentence under the last file was looked at in a
  picture, with 505 untracked files; the one in place of "All changes reviewed" was not, and
  no scripted check has that many files.
- An untracked file larger than 1 MB, or with a zero byte in it, is named as binary and not
  shown.
- Reverting cannot be undone from Rev. A reverted new file that was never committed or staged
  is gone.
- Revert and Save compare with the disk just before they write, not in the same instant: a
  program that writes the file in the few milliseconds between the two is still written over.
  Save compares the content, so a file written again with the same content counts as
  unchanged.
- Revert never changes the index, so it does not unstage: after reverting a file you had
  staged, `git status` shows the staged state against the folder, as the table above says.
- Rev does not stage, commit, stash, switch branches or push. To create a pull request, the
  branch must be pushed first, by you; Rev reads `origin` and its remote branches as git last
  fetched them, and never fetches.
- A pull request is created only from a branch of the repository `origin` names, on github.com:
  not from a fork into its parent, not on an installation of your own, not with reviewers,
  labels or a template. Creating it was checked against the stand-in for GitHub only, never
  against github.com.
- The editor inside Rev is plain: no syntax colors, no undo history beyond the text field's,
  files up to 512 KB, text only. Only a regular file is opened: for a symbolic link Rev says
  "This file cannot be edited here", since its target may be outside the repository and
  saving would put a file in place of the link.
- Comments are kept per worktree, outside the repository: they are not shared with other
  people or machines, and deleting the data folder deletes them.
- Comments cannot be edited or deleted, only resolved.
- A comment, a reply or a Resolve that cannot be saved is not kept: Rev says why, a comment
  or a reply stays in its field, and the threads are shown as their file has them.
- A repository with no commits yet has no Commits, and its base cannot be chosen: there is
  nothing to compare with but the empty tree. A unit test reads its diff; no scripted check
  opens one.
- The diff is the text git keeps: a program set in git to convert a file before comparing it
  (`textconv`) is not run, and a submodule is shown as the change of its commit, whatever
  `diff.submodule` says.
