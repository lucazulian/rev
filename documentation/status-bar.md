# Status bar, performance and telemetry

The bar at the bottom of the window shows what Rev uses: the time of its frames, the
processor and the memory. A click on a meter opens a panel with two minutes of each. Rev can
also measure itself in more detail (how long it takes to answer a key, each request to GitHub,
each git command) and write a report when it crashes or stops answering: that is telemetry.
All of it stays on this computer. Nothing is sent anywhere, and telemetry is off until the
settings turn it on.

At its left is the cloud of the sync (see [sync.md](sync.md)); at its right, the meters.

## The meters

From the right edge:

| Meter | What it shows |
| --- | --- |
| `3.60 ms 110 fps` and a graph | The time Rev spent producing each of the last 120 frames, averaged, and how many it draws a second. Green within 8 ms, the budget; red over it. One bar per frame: green under half the budget, yellow under it, red over it. The graph is as wide on every display, so on one without high-density pixels it has room for only the last 60 |
| `CPU 2%`, `RAM 238 MB` and two graphs | The processor Rev uses, as a share of one core (above 100% with several threads busy; yellow from 90%), and its memory, each over the last half minute, sampled twice a second |
| `Input 17.6 ms` | Only while telemetry is on: see below |

Rev draws only when something changes, so few frames a second is the usual reading while
nothing moves.

A click on either of the first two, or View > Performance in the menu bar of macOS, opens
the **performance panel** above the bar; a click on
a meter again, Escape, or a click elsewhere closes it. It holds:

- four charts of the last 120 seconds: the frame time (with the longest frame of each half
  second behind, fainter, and the 8 ms budget as a line), frames per second, CPU and memory,
  each with its value now, its average and its peak;
- **CPU by part**: who used the processor over the last two seconds. The parts of Rev are
  Drawing, the rest of the main thread, the background jobs by what they are for (Git, Diff,
  Request, Agent...) and its other threads; the programs Rev started (git, an agent) are
  marked "program";
- **Memory by part**: what holds the memory now. Rev's own parts are estimated (≈) from what
  they hold: the pull requests and issues it has loaded, and the fonts; "Other" is what its
  footprint holds beyond them. The programs it started are measured by the system.

The two breakdowns are sampled only while the panel is open.

**Status bar** in Settings > General, or `"status_bar": false` in `settings.json`, hides the
bar with its meters and panels.

## Telemetry

```jsonc
{
    "telemetry": {
        "metrics": false,     // latencies, counts and gauges, in memory for the session;
                              // default: false
        "diagnostics": false, // the event log, and crash and hang reports on disk;
                              // default: false
        "hang_ms": 2000,      // the main thread busy this long is a hang: 100..600000 ms,
                              // 0 for no hang reports; default: 2000
        "status_bar": true    // the telemetry button left of the CPU meter, while metrics or
                              // diagnostics are on; default: true
    }
}
```

`"telemetry": true` turns both on with the other keys at their defaults, and `false` turns
both off. A change to the file applies within half a second. Turning diagnostics off stops
the watchdog and removes the crash handler.

While metrics or diagnostics are on, the status bar has a button left of the CPU and memory
meter. With metrics on it shows the 95th percentile of *input to frame*: the time from a key,
a click or a scroll to the frame that shows its effect. It turns yellow above 16 ms and red
above 50 ms. Before anything was measured, and with diagnostics alone, it reads "Telemetry".
A warning sign and a number follow it when warnings or errors were logged since the panel was
last opened. With diagnostics on, their place is kept while there are none, so the button is as
wide with them as without and the meters beside it do not move.

A click on the button, or View > Telemetry, opens the **telemetry panel** above the bar, in
the same place as the performance panel; opening one closes the other. Escape or a click elsewhere closes it, and
the wheel scrolls its lists. It has three pages.

**Metrics.** A chart of the chosen series on top: its last 120 samples on the left, with the
samples above its 95th percentile in yellow, and for a latency how all its samples spread, as
a histogram from the fastest to the slowest. Below the chart is a table of every series,
under the name of its group. A latency shows its count, average, median, 95th percentile and
maximum. A counter shows its total, and a gauge its latest value and maximum. The last column
is a small graph of the recent samples. A click on a row shows that series in the chart.

**Events.** The event log, newest first: time, level (`info`, `warn`, `error`), group and
text. It keeps the last 256 events, and says how many older ones were pushed out.

**Reports.** The crash and hang reports in the diagnostics folder, newest first. A click on
one puts its path on the clipboard and, when an editor is set (Settings > General), opens it
there. Above them are the earlier sessions that did not end cleanly: a session that crashed,
or was killed. At start Rev also says so in a message.

| Button | What it does |
| --- | --- |
| Export | Writes everything measured to a JSON file in the data folder; its path goes to the clipboard and, when an editor is set, the file opens there |
| Clear | Forgets every series and event of this session |

### What is measured

| Group | Series | Kind |
| --- | --- | --- |
| `input` | `input to frame` | latency |
| `app` | `frame` (time to produce a frame), `frames over budget` (over 8 ms) | latency, counter |
| `github` | `request`, each request to GitHub; `requests without an answer`, `requests refused` | latency, counter |
| `git` | `git WORD` per command, by its first word (`git diff`, `git fetch`); `commands that failed` | latency, counter |
| `system` | `cpu %`, `memory MB` (the status bar meters), `hangs`, `main thread blocked` | gauge, counter, latency |

Events are logged when telemetry or diagnostics are turned on, when a frame takes more than
250 ms, when the main thread is blocked and when it recovers, and when an earlier session did
not end cleanly. Names and events never hold a path, the name of a repository or the content
of a file.

### Files

Diagnostics write to `diagnostics` in the [data folder](storage.md):

| File | When |
| --- | --- |
| `session-PID.lock` | While a session with diagnostics on runs; removed when it ends cleanly |
| `crash-PID-TIME.txt` | Written by the crash handler: the signal, the faulting address, a backtrace, the failed assertion if any, what the main thread was doing, the last 40 events |
| `hang-PID-TIME.txt` | Written when the main thread has been busy for `hang_ms`: the main thread's backtrace, what it was doing, the last 40 events |

Each report begins with the version of Rev and the system. The newest 20 reports are kept and
older ones are removed. Export writes `telemetry/telemetry-YYYYMMDD-HHMMSS.json` in the data
folder: every series with its histogram and recent samples, and every event, in a versioned
format (`"format": "rev-telemetry", "version": 1`).

## Limits

- The meters and the panels have no key. On macOS the View menu has Status Bar, Performance
  and Telemetry (see [menus.md](menus.md)); elsewhere they are used with the pointer.
- Metrics are kept in memory for the session only; they are not read back at the next start.
- At most 512 series. A series' name is cut at 63 bytes, an event's text at 191.
- The groups `sync` and `ai` exist but nothing records into them yet: the agent's exchanges
  and the polling of notifications are not measured apart from their requests to GitHub and
  their git commands.
- Memory by part names only two parts of Rev, both estimates; the rest is "Other".
- The frame time is the time Rev spends producing a frame, not the time until the screen
  shows it.
- On a display without high-density pixels the graph of the frames shows the last 60 frames,
  not 120: a bar is at least one pixel wide.
- The watchdog measures time spent busy, not time spent waiting for input: Rev left idle is
  not hung. It reports a hang once, and logs how long it lasted when it ends.
- A crash report has the backtrace of the thread that crashed; a hang report has the main
  thread's. On systems without `backtrace` (not macOS or glibc) a report says so instead.
- Rev has no viewer for a report or an exported file: they open in your editor, or you paste
  the path.
- Checked by `make test`: the two panels are drawn, Export writes the file with the measured
  series, a session that ends well leaves no lock, and nothing is written while telemetry is
  off. The crash and hang reports are checked by the unit tests of `src/telemetry`, not from
  the application. Never checked: the Reports page with a report in it, Clear, the warning
  count on the button, the bar on Linux.
