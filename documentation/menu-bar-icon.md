# The menu bar icon

On macOS, while Rev runs, an icon sits at the right of the system's menu bar: the mark of Rev's
logo, two lines that join into one, in the one color the menu bar gives its icons. Beside it is
the number of items in the inbox, the same the Inbox tab and the Dock icon show. It is there to
see that number, and to reach the inbox, without bringing Rev to the front.

## Using it

A click on the icon opens a menu.

| Row | What it does |
| --- | --- |
| Open Rev | Brings Rev's window to the front, out of the Dock when it was minimised |
| Refresh | Asks GitHub again, as Cmd `R` does, without bringing Rev to the front |
| A pull request or issue | Brings Rev to the front and opens it in a new tab. The first eight of the inbox are listed, in the inbox's order, each with its title, repository and number |
| and N more | How many more the inbox holds; it cannot be chosen |
| The inbox is empty | Said in place of the list; it cannot be chosen |
| Quit Rev | Quits |

Items marked Later are neither counted nor listed. An item of a group whose Count switch is off
(see [inbox-rules.md](inbox-rules.md)) is not either.

Before Rev is connected to GitHub the menu holds only Open Rev and Quit Rev, and no number.

## Settings

"Menu bar icon" in Settings > General turns it off and on; it is `menu_bar_icon` in
[`settings.json`](settings.md), `true` by default. The icon goes or comes within a second.

## Limits

- Only macOS. On Linux there is nothing.
- The icon is there only while Rev runs: it is not a program of its own, and shows nothing
  after Rev quits.
- The number is the one Rev last had from GitHub, which it asks every 60 seconds.
- A row of a pull request does nothing but bring Rev to the front while a dialog or a menu is
  open in Rev: Rev says to close it first.
- The rows carry no keys.
- The icon and its menu are drawn by the system, and a hidden window, as the tests use, has
  none: no check of `make test` covers them, and they were not looked at in a picture. Unit
  tests cover which rows there are and what each says, and the shape of the icon Rev hands to
  the system.
