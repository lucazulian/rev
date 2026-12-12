# Repositories

A GitHub repository has a page of its own, and Rev keeps a copy of the repositories whose code
it shows.

## Using it

### Opening one

Type `owner/repo` or paste its link in the launcher (Cmd `T`); click the repository's name in
the breadcrumbs of a pull request; or pick it among the recent ones in the launcher.

### The sections

`G` opens the Go to menu; the tabs under the breadcrumbs do the same with the pointer.

| Section | Key in Go to | What it shows |
| --- | --- | --- |
| Home | `H` | The README, rendered |
| Files | `F` | The files at the default branch, with blame and history |
| Commits | `C` | The last 300 commits of the default branch; Enter opens one's diff |
| Pull requests | `P` | The open pull requests, most recently updated first |
| Issues | `I` | The open issues |

Files, Commits and search are described in [files-and-search.md](files-and-search.md). In the
two lists, `J` and `K` move, Enter opens the item and Cmd Enter opens it in a new tab.

**Open on GitHub** at the top right opens the repository in the browser.

### The copies Rev keeps

Diffs, files, blame and search are computed on this computer, from a copy of the repository: a
bare clone in the [data folder](storage.md), apart from any checkout of yours.

| When | What happens |
| --- | --- |
| A pull request of a repository up to 100 MB reaches the inbox | The repository is cloned in the background, and the pull request's commits fetched |
| The repository is larger | Nothing, until you open its Changes and press **Fetch the repository**. You are asked once per repository |
| A repository's page is opened | It is cloned if it is not yet, whatever its size |
| A pull request gets new commits | They are fetched when its page is refreshed |
| Cmd `R` on a repository's page | Its branches are fetched again |

One clone or fetch runs at a time. While one runs the page says "Fetching…"; if it fails, the
reason is shown with **Try again**.

Settings > Storage lists the copies with their size. **Remove** deletes one. Nothing of yours
is lost: it is cloned again when needed.

## Limits

- Only open pull requests and issues are listed, up to 100 of each, without search or filters.
- Files and commits are those of the default branch; another branch cannot be chosen (a pull
  request's files are reached with Cmd Click from its Changes).
- Clones are full, not shallow or partial: a large repository takes its whole size on disk.
- Git LFS files are shown as their pointers.
- Submodules are not fetched.
- Removing a copy may also forget what you marked as reviewed in commits of that repository
  opened from its page.
