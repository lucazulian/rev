# The agent's panel

A conversation with an agent beside a pull request, an issue or a local review. The agent is
told what you are looking at: the title, the description, the discussion and the diff. You can
ask it about the changes, have a file or some lines explained, and ask it for a review. A
comment it proposes is yours to accept, to discuss until it reads right, or to dismiss.

Nothing an agent writes reaches GitHub by itself. An accepted proposal is a draft comment of
your review, sent when you submit the review, as any draft is (see [reviews.md](reviews.md)).

This is not the agent of [agents.md](agents.md): that one is a coding agent of yours that
changes the code of a local repository and answers your comments. This one reads and talks.

## Using it

### Opening the panel

**Agent**, at the top right of a pull request, an issue or a local review, or Shift A. The
panel takes the right side of the page; the same button, Shift A or the cross closes it. Each
pull request and each local repository has its own conversation, which is kept: it is there
again the next time the page is opened.

### Choosing the agent

The name of the agent, first in the row of controls inside the frame of the field, opens the
list of agents.

| Agent | What it is |
| --- | --- |
| Rev Agent | A model asked by Rev itself: Anthropic's, or a server that speaks the chat completions format, such as Ollama. Set in `"ai"` of `settings.json` |
| Claude Agent | The program `claude-agent-acp`, which uses your own sign-in to Claude Code: a subscription, no API key. Rev finds it in the PATH, or downloads it (see below) |
| An entry of `"agents"` | Any program that speaks the Agent Client Protocol, named in `settings.json` |

Rev Agent is chosen at first when its model can be asked; otherwise the first external agent
is. Choosing another agent keeps what was said on screen; the new agent is told the
conversation so far with your next message.

The first time Claude Agent is asked something, Rev looks for `claude-agent-acp`: in the PATH,
then among the copies it downloaded before, then on GitHub. The download is the release
archive for your system from `agentclientprotocol/claude-agent-acp`, fetched with `curl`,
checked against the SHA-256 the release lists before anything in it runs, and never a release
published less than three days ago. It goes to `programs/claude-agent-acp/<version>` in the
[data folder](storage.md); the panel shows "Claude Agent: downloading 40%" meanwhile. Once a
week a newer version is looked for in the background and used from the next time on; the two
newest are kept. **Download Claude Agent** in Settings > General (`"download_agents"` in
`settings.json`) turns the download off: then only the PATH and earlier downloads are used.
Sign in to Claude Code first (`claude`, then `/login`): Rev does not sign you in.

Rev Agent with Anthropic needs a key in the environment Rev is started from:

```sh
ANTHROPIC_API_KEY=... rev
```

The key is read from the variable named by `"api_key_env"`, and from nowhere else: it is never
written to a file. With Ollama no key is needed:

```json
{ "ai": { "provider": "ollama", "model": "qwen3-coder" } }
```

An external agent:

```json
{ "agents": { "Gemini CLI": { "command": ["gemini", "--experimental-acp"] } } }
```

Every key is in [settings.md](settings.md) and, with comments, in
[settings.example.jsonc](settings.example.jsonc). When no model is set the panel says so and
offers **Open Settings**.

### Asking

The field and its controls share one frame at the bottom of the panel: the text on top and,
under it, a row of controls without frames of their own. Write in the field and press Enter:
there is no button to send. Shift Enter starts a new line. While the agent works, **Stop**
shows at the right of the row and gives up the answer; a message sent meanwhile waits and
goes when the answer ends.

| Control | Where | What it does |
| --- | --- | --- |
| The agent's name | Left | The list of agents |
| Review | Left | Asks for a review of the changes: its comments come back as proposals. Not on an issue, nor while the agent works |
| Explain | Left | Asks what the changes do and why, file by file. On an issue: a summary of it and of its discussion |
| An external agent's switches and other choices | Left | See below |
| An external agent's mode | Right | See below |
| The model | Right | An external agent's: the list of its models. Rev Agent's: only shown, as the settings name it |
| Stop | Right, while the agent works | Gives up the answer |

The controls go onto more rows when the panel is too narrow for one.

**New**, at the top, forgets the conversation and starts another.

Drag the left edge of the panel to make it wider or narrower. Rev remembers the width.

### What an external agent lets you choose

An external agent can offer choices of its own: its model, a mode such as asking before it
acts, how hard it thinks, switches. It says which only once it runs, so Rev starts it when
its panel shows, before any message: each choice then shows as a control in that row, with its
current value. Claude Agent is started this way only when a copy of it is already here; it is
never downloaded before your first message. For a pull request, starting the agent makes the
folder with the pull request's files.

| Control | What a click does |
| --- | --- |
| The mode, the model, "Name: value" | Opens the list of its values; click one to choose it. Escape or a click elsewhere closes the list |
| A switch (an option whose two values are on and off) | Turns it on or off. Its name is lit while it is on |

What is listed is what the agent sends, so it differs from one agent to another, and an agent
that offers nothing shows no control. If the agent refuses a change, Rev says so.

### The line of figures

The line above the frame, at the right, says what the conversation used, as far as the agent
tells:
`in 14.2M (14.0M cached) · out 63k · ~26 tok/s · ctx 13k/1.0M · $5.82`.

| Part | Meaning |
| --- | --- |
| `in` | Tokens the model read, those served from its cache in brackets |
| `out` | Tokens it wrote. `~` marks a figure guessed from the length of the text |
| `tok/s` | The speed of the answer being written, or of the last one |
| `ctx` | How much of the model's window the conversation fills |
| `$` | The cost so far, when the agent reports one |

A part the agent does not report is left out, and so is the line before anything was used.

Rev Agent can list the files of the repository, read one and search them all: each call shows
as a line in the conversation. It reads the pull request's head commit in the copy Rev keeps,
or the files of your worktree in a local review. It has no way to change a file, run a
command or write to GitHub.

### Proposals

When the agent proposes a comment, it shows as a numbered card in the panel, with the file and
the line, and also under that line in Changes, marked "Proposed by the agent".

| Button | What it does |
| --- | --- |
| Accept | Pull request: adds the comment to your review as a draft. Local review: adds it to the comments of the review, as yours |
| Discuss | Lets you answer: what you write goes to the agent, which answers in a few sentences and may write the comment again. The card then shows the new text, and "Rewritten" |
| Dismiss | Hides it from Changes and folds its card. **Restore** brings it back |
| Copy | Copies its text |

What is said about a proposal stays with it. Your answer and the agent's show under the
comment in Changes, as "you" and "Agent", and in its card in the panel, as "You:" and
"Agent:"; they are not repeated in the conversation of the panel. While the agent's answer is
on its way, "…" stands in its place.

In Changes, Shift C on a proposal is Discuss. The field that opens under the comment has no
button to send either: Enter sends what you wrote to the agent, Shift Enter starts a new
line, Escape or **Cancel** closes it. In the panel, clicking the file and line of a
card opens Changes there.

A proposal for the overall text of the review shows **Use as summary** instead of Accept: the
text becomes that of the Review dialog, where you can still change it before submitting. In a
local review, which has no summary, it is copied.

A proposal on a line the diff does not show, or on a whole file, cannot be a comment on a
line: Accept copies its text instead and says so.

### Explaining a part of the changes

In Changes, and in a local review:

| Key | What it does |
| --- | --- |
| Shift X | Asks the agent to explain the line under the cursor or the pointer. Held while the pointer moves: the lines from the first to the last. On a file's header: the file's changes. On a hunk's header: the hunk |
| Shift Q | The same selection, without a question: it waits above the field, "About src/a.c:10-12", for the question you write. The cross beside it drops it |

The same can be asked from the field of a new comment on a line or on several lines (Shift C,
or the `+` beside the line), with the buttons after Cancel:

| Button | What it does |
| --- | --- |
| Explain | Asks the agent to explain those lines. Shown while the field is empty |
| Ask agent | Sends what you wrote in the field to the agent as a question about those lines. Shown once the field has text |
| Review | Asks for a review of those lines only: its comments come back as proposals |

Each closes the field without adding a comment, and opens the panel. They are not shown when
you reply to a thread, edit a draft or write a suggestion.

The keys can be changed: `toggle-agent`, `explain-with-agent` and `ask-agent` in
[keymap.md](keymap.md).

## Limits

- The checks run this page against stand-ins only: a scripted model and a scripted external
  agent (see [testing.md](testing.md)). Rev Agent has never been run against Anthropic's
  service or a real Ollama. Of the real external agents only Claude Agent was started from
  Rev, once and by hand.
- The agent is sent the title, description, discussion and diff of what you review, and the
  files it asks to read. With Anthropic or another hosted model that text leaves your
  computer. Do not use one on code you may not share.
- The download of Claude Agent was run once by hand (macOS, arm64: found, checked, unpacked);
  no test downloads anything. Claude Agent started from Rev answered once, on a pull
  request, with the sign-in of Claude Code; no check covers it. The download needs `curl`
  and `unzip` (or `bsdtar`; `tar` on Linux). GitHub limits requests without a token to 60 an
  hour for an address: past that, the download fails until the hour ends.
- There is no page of settings for the agent: `"ai"` and `"agents"` are edited in
  `settings.json`. The model of Rev Agent cannot be changed from the panel; that of an
  external agent can, when it offers the choice.
- What you choose for an external agent (model, mode, options) lasts for that conversation
  with it: Rev does not keep it, and a new run of the agent starts from the agent's own
  defaults. The controls were run against the scripted agent only, which offers a model and
  a mode; a switch was never drawn in a test. That they show before the first message was
  looked at in a picture with the scripted agent, in a local review; no check covers it, and
  it was not tried with Claude Agent.
- The lists of choices have no keyboard: they are chosen with the pointer.
- The panel is never narrower than 280 points and leaves 300 to the page beside it.
- The diff the agent is given is cut after 200 KB, the description after 16 KB, the discussion
  after about 16 KB. Rev Agent can read the rest with its tools; an external agent has the
  files.
- The diff comes from the copy of the repository Rev keeps: before Changes has been opened
  once there may be none, and the agent is told that the diff is not available. An external
  agent then cannot be started on a pull request: the panel says to open Changes first.
- A local review gives the agent `git diff` against the base: files git does not track yet are
  not in it.
- A model can name a line that is not in the diff, most of all a small local one. Such a
  proposal stays in the panel and cannot be accepted as a comment on a line.
- A proposal accepted before Changes was opened is not checked against the diff: if its line
  is not there, the draft shows as detached and must be repositioned or deleted before the
  review is submitted.
- Proposals are numbered in the order the agent made them, by reading its answers. An answer
  that was cut, or a block the agent did not close, gives no proposal.
- An external agent is a program on your computer with your permissions and its own tools.
  Rev lends it the files to read, refuses every write and every command it asks Rev for, and
  asks it to only read; what it does by its own means Rev cannot prevent. On a pull request
  it works in a folder of its own, `agent/work/<owner>/<repo>/<number>` in the data folder,
  a worktree of the copy Rev keeps at the head commit. In a local review it works in your
  worktree. When it asks for a permission, the question and its answers show above the field.
- The worktrees made for external agents are not removed when a pull request is closed.
- An external agent does not remember a conversation from an earlier run of Rev: it is told
  it again, as text, with the next message. So is Rev Agent.
- Images cannot be sent, and the agent's answers are not streamed into Changes: a proposal
  shows there once its block is complete.
- One conversation per pull request or local repository; there is no list of earlier ones.
- On an issue there is nothing to comment on a line of: a proposal made there can only be
  copied.
