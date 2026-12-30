# Themes

Rev has two themes, a dark one and a light one. The dark one is the default.

## Using it

The theme is the `theme` key of `settings.json` (Cmd `,`; see [settings.md](settings.md)), or
Appearance in the Settings page > General.

| `theme` | Appearance | What you get |
| --- | --- | --- |
| `"rev-dark"` | Dark | The dark theme. The default |
| `"rev-light"` | Light | The light theme |
| `{"mode": "system", "light": "rev-light", "dark": "rev-dark"}` | System | The one that matches the system's light or dark mode, changing with it |

`mode` can also be `"light"` or `"dark"`, which is the same as naming that theme. A saved
change applies at once, to every tab.

### The colors

| Part | `rev-dark` | `rev-light` |
| --- | --- | --- |
| Background | `#282c33` | `#fafafa` |
| Panels, bars, hunk headers | `#2f343e` | `#eceef1` |
| Text fields | `#21252b` | `#ffffff` |
| Borders | `#464b57` | `#d0d2d5` |
| Text | `#acb2be` | `#24292e` |
| Secondary text | `#878a98` | `#6b737c` |
| Accent (links, the cursor, primary buttons) | `#74ade8` | `#1d6fe0` |
| Selection | `#3a4b5e` | `#cadcf8` |
| Added lines, and the words added in them | `#39413e`, `#52604e` | `#e3f1e6`, `#bbdec4` |
| Removed lines, and the words removed in them | `#40363d`, `#63444b` | `#f8e3e3`, `#f0bfbf` |
| Green, red, purple (open, closed, merged) | `#a1c181`, `#d07277`, `#b477cf` | `#2a9d4a`, `#d03a3a`, `#7048e8` |
| Yellow, orange | `#dec184`, `#bf956a` | `#b7791f`, `#e67700` |
| Text on yellow (a key's hint, a banner) | `#1a1300` | `#1a1300` |
| The knob of a switch | `#ffffff` | `#ffffff` |

Code is colored by a small lexer (see [changes.md](changes.md)):

| Kind | `rev-dark` | `rev-light` |
| --- | --- | --- |
| Keywords | `#b477cf` | `#a626a4` |
| Strings | `#a1c181` | `#50a14f` |
| Comments | `#5d636f` | `#9ca0a8` |
| Numbers | `#bf956a` | `#986801` |
| Types | `#6eb4bf` | `#c18401` |
| Functions | `#73ade9` | `#4078f2` |

## Limits

- The two themes are part of the program (`theme_set` in `src/app/ui.c`). A theme cannot be
  written, added or changed, and there is no folder of themes. A `theme` with another name
  gives the message `theme "NAME" not found` and the default.
- In System mode a script, which runs Rev hidden, always gets the dark theme.
- `make test` checks that the application starts dark and turns light when `settings.json`
  says so, by the brightness of a picture; a unit test checks a few colors of each theme. No
  check compares a whole picture, and following the system's mode was not checked by a test.
