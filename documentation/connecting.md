# Connecting to GitHub

Rev talks to GitHub directly, with a token of yours. Until it has one that works, it shows the
connection page instead of the inbox.

## Using it

### With the GitHub CLI

Run this in a terminal, then press **Connect with GitHub CLI**:

```sh
gh auth login --hostname github.com --scopes repo,read:org
```

Rev asks `gh` for its token each time it starts. The token is not written to Rev's data folder.

### With a personal access token

Under **Use a personal access token**, paste a classic token with the scopes `repo` and
`read:org`, and press Connect or Enter. Fine-grained tokens do not work: GitHub does not let
them read notifications.

A pasted token is kept in the file `token` of the [data folder](storage.md), readable by you
only, and used again at the next start.

### Which token is used

In order:

1. the environment variable `REV_TOKEN`, when set (never saved);
2. the token saved from the connection page;
3. the GitHub CLI.

The token is then checked by asking GitHub who it belongs to. The answer is the login shown in
Settings > General, used to tell your own comments and pull requests from others'.

### Disconnecting

Settings > General > GitHub account > **Disconnect** forgets the saved token and returns to the
connection page. The inbox, the outbox and the copies of repositories stay on disk. What waits
in the outbox is only ever sent as the account that made it (see [sync.md](sync.md)).

Disconnecting does not sign the GitHub CLI out: when it is signed in and `REV_TOKEN` is not
set, Rev connects through it again at the next start. A clone or a fetch already running when
you disconnect ends with the token it began with; those that start after use none.

### git

Clones and fetches use the same token. It reaches git through the environment of that git
alone, never the command line, so it does not show in the list of processes. It is not in
Rev's own environment: the editor, an agent or an MCP server Rev starts does not get it from
Rev.

## Limits

- github.com only. `REV_API_BASE` (see [command-line.md](command-line.md)) can name the API of
  a GitHub Enterprise Server, whose links are then opened and whose pictures and avatars are
  asked of that host, but repositories are always cloned from github.com and git is given the
  token for github.com alone: Changes, Files and Commits do not work there. None of it was run
  against a GitHub Enterprise Server.
- One account at a time.
- No OAuth sign-in from Rev itself.
- A token is only sent over HTTPS, or to `localhost` for the tests.
