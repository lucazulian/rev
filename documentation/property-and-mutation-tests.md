# Property tests and mutation testing

Two ways of testing the tests, both in the repository:

- **Property tests** check that something holds for every input, on hundreds of generated
  inputs, and shrink a failing input to a small counterexample. The framework is
  `tests/prop.h` (with `tests/prop.c`); the properties are in `tests/test_properties.c` (the
  layers under the application) and `tests/test_app.c` (the application's own logic), and run
  with the unit tests.
- **Mutation testing** makes small deliberate bugs in a source file, one at a time, and checks
  that a test fails for each. A bug no test notices shows a behaviour that nothing pins down.
  The tool is `tools/mutate.py`.

## Running them

```sh
make unit                                     # the properties run with every unit test run
build/debug/rev_tests _prop_                  # only the properties
build/debug/rev_tests settings_               # the settings' examples and properties together
make properties                               # every property with 20 times its cases
make properties PROP_SCALE=200                # ...or 200 times, for a long run

make mutate SRC=src/app/store.c FILTER=inbox_ MUTATE_ARGS="--function item_group --function list_has"
make mutate SRC=src/base/json.c FILTER=json MUTATE_ARGS="--function 'json_write_*' --jobs 4"
python3 tools/mutate.py src/text/diff.c --filter diff --diff main   # only lines changed since main
python3 tools/mutate.py src/base/utf8.c --list                      # list the mutants and stop
python3 tools/mutate.py --help
```

`make properties` runs on `build/sanopt` (optimised, ASan and UBSan). `make mutate` uses its
own build folder, `build/mutate`, configured the same way the first time; that first build
takes as long as a `make sanopt`. Neither opens a window, so neither needs a display.

## Property tests

### Writing one

```c
#include "prop.h"

PROP(settings_prop_saved_settings_load_back, 200) {
    app_begin();
    Settings *want = arena_alloc(prop_arena(p), Settings);
    gen_settings(p, want);
    g.settings = *want;
    settings_save();
    memset(&g.settings, 0xa5, sizeof g.settings);
    settings_load();
    check_settings_equal(p, want, &g.settings);
}
```

`PROP(name, cases)` registers an ordinary unit test, so the runner's filter finds it by name;
start the name with the area and put `_prop_` in it. A test of `src/app` calls `app_begin()`
first (in `tests/test_app.c`): it gives the application its frame arena and a throwaway data
folder, removed when the run ends, so nothing of yours is read or written. The body gets
`Prop *p`. `PROP_CHECK`, `PROP_CHECK_EQ` and `PROP_CHECK_STR` record a failure and carry on, as
`CHECK` does, so the cleanup at the end still runs; `prop_failed(p)` says whether a check already
failed.

| Generator | Gives | Simplest value |
| --- | --- | --- |
| `prop_u64(p, max)`, `prop_u32(p, max)` | An integer in `[0, max]`, often 0, 1, `max` or a small number | 0 |
| `prop_range_u32(p, lo, hi)` | An integer in `[lo, hi]` | `lo` |
| `prop_i64(p, lo, hi)` | A signed integer in `[lo, hi]` | the one closest to 0 |
| `prop_bool(p)`, `prop_chance(p, percent)` | A boolean; true about `percent`% of the time | false |
| `prop_pick(p, n)`, `prop_weighted(p, weights, n)` | An index, uniform or weighted | 0 (list the simplest first) |
| `prop_f64(p)` | A finite double: small integers, fractions, extremes, any bit pattern | 0.0 |
| `prop_more(p, &count, average, max)` | Whether a list goes on; call before each element | stop |
| `prop_bytes(p, max_len)` | Any bytes | empty |
| `prop_ascii(p, max_len)` | Printable ASCII, newline and tab | empty |
| `prop_from(p, alphabet, max_len)` | Bytes taken from `alphabet` | empty |
| `prop_utf8(p, max_len)` | Valid UTF-8: ASCII, newlines, 2, 3 and 4-byte characters | empty |
| `prop_codepoint(p)` | A Unicode scalar value, never a surrogate | `a` |
| `prop_lines(p, max_lines, max_line)` | Lines, mostly from a small vocabulary, so that diffs find matches | empty |
| `prop_one_of(p, options, n)` | One of the given strings | the first |

Strings live in the property's arena, `prop_arena(p)`, which is emptied between cases.
Generated sizes start small and grow over the run: the first cases are near empty, and the
largest come from half way through.

| Helper | What it does |
| --- | --- |
| `prop_assume(p, cond)` | Drops the case when `cond` is false; it is not counted. A property that drops more than ten cases for each one it keeps gives up and fails |
| `prop_note(p, fmt, ...)` | Text printed with the counterexample: what the case did, step by step |
| `prop_label(p, "name")` | Counts the cases with this label; `REV_PROP_VERBOSE=1` prints the share of each, to show that the generators reach the interesting cases |
| `prop_case(p)` | The case number, from 0 |

### How it shrinks

Generators do not call the random generator directly. Each draw is recorded as a number, and
each generator turns a smaller number into a simpler value. To shrink, the runner edits the
recorded numbers and runs the property again on them: it removes runs of 8, 4, 2 and 1
numbers (which removes list elements), sets runs to zero, lowers each number by bisection,
swaps neighbours that are out of order, and moves value from one number to the next. It keeps
an edit when the property still fails and the sequence got simpler (shorter, or smaller at the
first difference). It stops when no edit helps, or after 5000 runs. So every generator built
from the ones above shrinks, with no shrinker to write.

### When one fails

```
FAIL outbox_prop_saved_entries_load_back
    tests/test_app.c:508: property outbox_prop_saved_entries_load_back failed on case 1
    (seed 257547996108003065), shrunk 6 times: test_app.c:558: g.outbox.len == n (0 vs 1)
    replay: REV_PROP_REPLAY="1" rev_tests outbox_prop_saved_entries_load_back
    rerun:  REV_PROP_SEED=257547996108003065 rev_tests outbox_prop_saved_entries_load_back
```

When the property wrote notes with `prop_note`, they are printed above, under
`counterexample:`.

The `replay` line runs only the shrunk counterexample, which is the fastest way to debug it,
in a debugger too. The `rerun` line runs the whole property again from the same seed. Runs are
reproducible without either: the default seed comes from the property's name.

### Environment variables

| Variable | Default | What it does |
| --- | --- | --- |
| `REV_PROP_SEED` | from the name | The base seed, a number; `random` picks one and prints it |
| `REV_PROP_SCALE` | 1 | Multiplies every property's number of cases |
| `REV_PROP_REPLAY` | unset | A list of numbers, as printed by a failure: runs only that case |
| `REV_PROP_VERBOSE` | unset | Prints the seed, the number of cases, discarded cases, shrinking steps and labels |
| `REV_PROP_SHRINK` | 5000 | The most runs shrinking may spend; 0 reports the first failing case as it is |

### What is covered

The layers under the application (`tests/test_properties.c`):

| Area | Properties |
| --- | --- |
| UTF-8 | sanitizing gives valid text and keeps valid text; decoding walks the whole text, re-encodes to the same bytes, and agrees with `utf8_count` and `utf8_utf16_len` |
| Base64 | encoding then decoding gives the bytes back; decoding accepts only what encoding produces |
| Strings | `str_find` agrees with a naive search |
| JSON | written values parse back to the same values and reach a fixed point when written again; damaged text parses or fails with a message |
| Diff | the hunks rebuild the new text and are the shortest script; changed words are ordered ranges inside the lines |
| git | blame labels fill their column; cleaned messages are tidy; branches and logs written parse back; graph lines meet; staging lines in two parts |
| Review bases | sides and their composition round trip; a composed base parses |
| GitHub | remotes written are parsed back; cleaned logs only drop text; references stay inside the text; times agree with counting days; threads hold every comment once; review requests and comments read back; the parsers bound what they keep from any JSON |

The readers of what comes from the network (`tests/test_http.c`, `tests/test_formats.c`):

| Area | Properties |
| --- | --- |
| Addresses | an address that is accepted has a host made only of what a host is made of |
| HTTP responses | any bytes given as a response, cut into reads of any size, give the same outcome as the bytes whole, a body within the limit, and nothing read or written out of bounds |
| Server-sent events | any bytes, however they are cut, give the same events |
| PNG | any bytes, and a true image with some of its bytes changed, give an image within the limits or nothing, every pixel of which can be read |
| Markdown | any text, with what Markdown is made of in plenty, gives blocks whose fields hold together: a heading of level 1 to 6, a table with its cells, text of one line except the description of an image |

The application's own logic (`tests/test_app.c`):

| Area | Properties |
| --- | --- |
| Settings | saved settings load back the same; a `settings.json` of any content gives usable settings (a fallback group, counts within their arrays) that survive another save and load; any `"mcp"` keeps at most 16 servers, each with a command that names a program and an environment of `NAME=value` lines |
| Keymap | the name of any key reads back as the same key; a `keymap.json` of any content is read without harm, and a key pressed after it is a key or nothing |
| Inbox groups | an item is in the first group whose rule names its repository, exactly or by its owner, whatever the case of the letters; a rule for another owner never takes it |
| Local threads | saved threads load back the same; a threads file of any content (it is written by an agent) is read without harm and can be written and read again unchanged; two writers that each hold their own copy, changing the file in any order, keep every comment of both, each with a number of its own |
| Outbox | saved entries of every kind load back the same, in order, with their drafts, the account that made them and the fields of a pull request to create; an `outbox.json` of any content is read without harm |
| Diffs | in a real git repository, the hunks Rev reads turn the old text into the new one, line numbers are the lines' places, counts are the lines added and removed, and each hunk is a patch `git apply -R` accepts, as Revert uses it; the texts end their lines with a line break, with a carriage return before it in all or some, and some have no line break after their last line |
| Names in diffs | a file of any name, written as git writes it (as it is, with a tab after it, or in quotes with escapes), is read with that name when it is changed, renamed, deleted or has only its mode changed, and so is the file after it; the patch of its hunk names it so that it is read back |
| Diffs of any content | any text given as a diff, made of pieces of diffs in any order and of any bytes, is read without harm: every file has a name, the counts are those of the lines, no two changes of a file share a key, and every hunk can be written as a patch |
| Syntax colors | any line of any file gets one known color for each byte, and nothing is written past the line |
| Results of a search | anything given as what `git grep` printed, of its separators or of any bytes, is read without harm: at most 500 results, each with a name that is a piece of the text and holds no NUL |
| The tabs of settings | any text is colored with one known color for each byte and nothing written past it, and checked without harm: text that is not JSON gets exactly one error, a warning names a line of the text |
| GitHub's answers | an item's combined document of any content gives nothing or an item whose lists can be walked, each assignee once; any text as a git remote gives nothing or an owner and a repository without a slash |
| HTML in comments | any mix of `<details>`, `<summary>`, `<picture>`, emphasis, code and stray brackets is prepared to at most twice its length, and every section found lies inside the text, each split leaving less |
| Scrolling | whatever the wheel and the pointer do, on content that changes size meanwhile, the offset stays within the content, down or sideways |
| The launcher's search | any word of a pull request's title finds it |
| States of the inbox | any answer to the request of the states of several items, of any bytes or of JSON with its keys, is read without harm: a state is one of the four, and an item not told of is left as it was |
| Checks | any answer to the request of a commit's checks, of any bytes or of JSON with its keys, is read without harm: each check read has a name, an id and one of the four states |
| Images | a picture of one color made smaller fits the size asked, is never larger than it was, and keeps its color; any address, redirect and login is judged without harm, and a redirect followed is a full address; any answer of GitHub gives a list of at most 200 signed addresses, each with a picture's id |
| The agent's answers | any text, with pieces of proposal blocks in any order, is scanned without harm: no more proposals than there is room for, numbered from 1, each with a text, a first line before its last; a conversation file of any content is read without harm |

The agent's layer (`tests/test_ai.c`): a path made of any parts that Rev Agent's tools accept
has no `..` and no `.git` part, is not absolute, and cannot be read by git as an option or a
revision; the turn begun by a message of the person's ends at the latest time of the notes
after it, marks of changed settings left out; the place a tool call's locations name is the
last one with a path, and its line only a line number.

The framework's own tests are in `tests/test_prop.c` (`rev_tests prop_`).

The properties that read "any content" are the check of the rule that input from outside is
hostile: they run under ASan and UBSan, so a read past a buffer or a wrong assumption about
the shape of a file fails the test. At `make properties` (20 times the cases) all of them
pass.

## Mutation testing

### What it does

For each source file given, `tools/mutate.py` lists the places where a small change makes a
plausible bug, then for each one: writes the mutated file under the build folder, compiles it
with the file's own command from `compile_commands.json`, relinks the test program, and runs
the tests. The source tree is never written. The mutant is:

| Outcome | Meaning |
| --- | --- |
| `killed` | A test failed, crashed, or a sanitizer reported something |
| `timeout` | The tests ran over `--timeout-factor` times the time they take without a mutant, plus 10 s; counted as killed |
| `survived` | Every test passed: the change went unnoticed |
| `invalid` | It did not compile; not counted |

The score is killed and timed out mutants over all valid ones. Each survivor is printed with
its file, line, function and change. Some survivors are equivalent mutants: changes that cannot
alter the behaviour, such as `>` to `>=` where the two sides are never equal. Mark such a line
with a comment containing `mutate: ignore` and the reason.

Before the mutants, the tests run once without any, and must pass. When the run ends, or is
interrupted with Ctrl-C, the mutated objects are deleted and rebuilt from the real sources.

### Operators

| Name | Change |
| --- | --- |
| `ror` | `<` to `<=`, `<=` to `<`, `>` to `>=`, `>=` to `>`, `==` and `!=` swapped |
| `aor` | binary `+` and `-` swapped, `*` and `/` swapped, `%` to `*` |
| `asg` | `+=` and `-=`, `*=` and `/=`, `\|=` and `&=`, `<<=` and `>>=` swapped |
| `inc` | `++` and `--` swapped |
| `lcr` | `&&` and `\|\|` swapped |
| `bit` | binary `&` and `\|` swapped, `^` to `\|`, `<<` and `>>` swapped |
| `not` | a `!` removed |
| `neg` | the condition of an `if` or a `while` negated |
| `con` | an integer constant: 0 and 1 swapped, any other n to n+1 and n-1 |
| `bool` | `true` and `false` swapped |
| `mnx` | `MIN` and `MAX` swapped |
| `del` | a statement deleted: a call, an assignment, an increment, `break`, `continue` |
| `ret` | the value of a `return` replaced by 0, `false` or `NULL` |

Only code inside function bodies is mutated. Assertions (`ASSERT`, `DASSERT`,
`static_assert`), `sizeof`, preprocessor lines, comments, strings, array sizes in declarations
and `case` labels are left alone.

### Options

| Option | What it does |
| --- | --- |
| `FILE...` | The `.c` files to mutate (built by CMake, not under `build/`) |
| `--filter WORDS` | The `rev_tests` filter of the default test command |
| `--test CMD` | A test command instead of the default, run by the shell; `{build}` is the build folder. Repeatable: they run in order and the first failure kills. Example: `--test '{build}/rev_tests settings_' --test '{build}/rev_tests inbox_'` |
| `--target NAME` | What to relink; by default every `{build}/NAME` the commands run |
| `--operators LIST` | Comma-separated operators (default: all) |
| `--function GLOB` | Only inside functions matching the glob; repeatable |
| `--lines 10-20,35` | Only these lines |
| `--diff REV` | Only lines changed since a Git revision |
| `--sample N --seed S` | A random sample of N mutants |
| `--max N` | At most N mutants |
| `--jobs N` | N mutants at once, each in its own build folder (`build/mutate-2`...), each built in full the first time |
| `--build DIR` | The build folder (default `build/mutate`) |
| `--flavor sanopt\|release` | How a new build folder is configured (default `sanopt`, so a memory error a mutant causes kills it) |
| `--timeout-factor F` | The time limit, as a multiple of the tests' time without a mutant (default 5) |
| `--list`, `--show ID` | List the mutants, or print one as a diff, and stop |
| `--json PATH` | Every mutant and its outcome, as JSON |
| `--threshold P` | Exit with 1 when the score is below P percent |
| `--quiet` | Print only survivors and the summary |
| `--self-test` | The tool's own tests; also run by `ctest` when Python 3 is found |

`make mutate` passes `SRC` as the files, `FILTER` as `--filter`, and `MUTATE_ARGS` as the rest.
Runs set `REV_PROP_SHRINK=0`, since a property that fails is enough to kill a mutant.

### What it showed so far

| File | Functions | Tests | Score |
| --- | --- | --- | --- |
| `src/base/base64.c` | all | `base64` | 92.8% of 249 mutants |
| `src/app/store.c` | the inbox's groups (`list_has`, `rule_matches`, `item_pings`, `item_group`) | `inbox_` | 94.1% of 136 mutants |
| `src/app/keymap.c` | all | `keymap_` | 85.0% of 267 mutants |
| `src/app/agentpanel.c` | reading the agent's answers and writing what it is told (`agent_scan`, `attribute`, `number`, `find`, `agent_context`, `add_diff`) | `agent_` | 77.4% of 221 mutants |

The first run on the inbox's groups scored 86.0%: nothing told the three pings apart, and no
group had a second rule. Two tests were added for that. Eight survivors are left; most cannot
change the behaviour (the index of the last group, which has no rules) or need a one-letter
pattern to show.

The first run on the keymap scored 68.2%: no test went through the pages and their contexts,
read a file with parts that cannot be read, or looked at the messages. Tests were added for
the three. Of the 40 survivors, most are lengths of messages and of buffers, the second
initialisation of the default table, and the text of the default keymap beyond what reading it
back shows.

The first run on the agent's panel scored 66.4%: no test had a review in the discussion, an
attribute without quotes, a name that only ends like an attribute's, or a number too long to
be a line. Tests were added for those, and a number of more than nine digits is now no line
at all. Of the 50 survivors, most are the sizes at which the description, the discussion and
the names are cut, and blank lines between the parts of what the agent is told. The rest of
the file, the panel itself, is not covered by unit tests. No other file has been run yet.

## Limits

- The application's views (`ui.c`, `inbox.c`, `pull.c`, `diffview.c`, `files.c`, `launcher.c`,
  `menus.c`), `sync.c` and `cli.c` have no unit test: they draw, or talk to GitHub. What
  covers them is the scripted run of `make test`. A mutant there can only be killed with
  `--test` running those scripts, which needs a display and takes seconds per mutant; it has
  not been tried.
- Only the test programs named in the commands are relinked. The helper the tests start as a
  child process (`fake_github`) keeps the real code.
- Mutants of headers, and of code in `static inline` functions in headers, are not made.
- A mutant costs one compile, one link and one test run: one to two seconds for a filtered
  test command, more for a large file or a broad filter. Narrow the selection with
  `--function`, `--lines`, `--diff` or `--sample`.
- Equivalent mutants are not detected; they show as survivors until marked `mutate: ignore`.
- Property tests run in one process: a property that crashes (an `ASSERT`, a sanitizer report)
  stops the run before shrinking. Rerun it with the printed or default seed in a debugger.
- The diff property runs git several times per case, so it has 40 cases where others have
  hundreds.
- The tool needs Python 3.8 or later. It is not run in CI; its own tests are.
