# Local review

Rev reviews the changes of a repository on this computer the way it reviews a pull request:
change by change, with comments under the lines. Nothing is sent anywhere. It is made for
reading what you, or a coding agent, wrote before it is committed or pushed.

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

Untracked files are part of the review, as added files; ignored files are not.

When the tab opens, the base is the repository's main branch (`origin/HEAD`, else `main`,
`master` or `develop`) when you are on another branch, and the last commit when you are on the
main branch itself. Click the base to choose another: the list has `HEAD` and the 40 most
recently committed branches, and any revision can be typed.

### Reading

The view is the one described in [changes.md](changes.md): the file tree, hunks, filters,
`E` for unchanged lines, marks.

- The diff follows the files: it is read again every two seconds, and changes on screen only
  when something differs. It waits while you write a comment or edit a file.
- Marking a change as reviewed stages nothing and touches no file. A change edited after you
  marked it shows as unreviewed again.
- The marks belong to the worktree and its branch: another branch, or another worktree of the
  same repository, has its own.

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

Cmd Shift Click on a line opens it in your own editor instead, at that line. The command is in
Settings > General > Editor.

### Reverting a change

In a review of the working tree, every hunk has **Revert**. Click it, then click "Click again
to revert" within four seconds. The hunk's lines go back to what they were at the base.

| The change | Reverting it |
| --- | --- |
| Lines changed in a file | Puts the old lines back |
| A new file | Deletes the file |
| A deleted file | Restores it |

## Limits

- Reverting cannot be undone from Rev. A reverted new file that was never committed is gone.
- Rev does not stage, commit, stash, switch branches or push.
- The editor inside Rev is plain: no syntax colors, no undo history beyond the text field's,
  files up to 512 KB, text only.
- Comments are kept per worktree, outside the repository: they are not shared with other
  people or machines, and deleting the data folder deletes them.
- Comments cannot be edited or deleted, only resolved.
- A repository with no commits yet cannot be reviewed.
