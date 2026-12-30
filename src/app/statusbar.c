// The status bar at the bottom of the window and the two panels above it. On its right, three
// meters: the time of the frames, the processor and the memory Rev uses, and, while telemetry
// is on, the delay from an input to its frame. The first two open the performance panel (two
// minutes of each, and who uses the processor and the memory); the third the telemetry panel
// (the metrics with a chart of the one chosen, the event log, the crash and hang reports).
// Nothing is sent anywhere; recording lives in src/telemetry, this file only reads it.
#include "app/app.h"
#include "platform/os.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>
#include <time.h>

typedef enum TelPage { PAGE_METRICS, PAGE_EVENTS, PAGE_REPORTS, PAGE_COUNT } TelPage;

#define REFRESH_NS 500000000ull // the panel and the button follow the numbers twice a second
#define SLOW_FRAME_MS 250.0

static Color clear_of(Color c) {
    return color_alpha(c, 0);
}

// Text whose line box starts at y, cut at `room`; returns where it ends.
static f32 text_at(int font, Str s, f32 x, f32 y, Color c, f32 room) {
    return draw_text(font, text_fit(font, s, room), x, y, c);
}

static void text_right(int font, const char *s, f32 right, f32 y, Color c) {
    draw_text(font, CS(s), right - ceilf(text_w(font, CS(s))), y, c);
}

// --- the meters -------------------------------------------------------------------------------

static void meter_push(FrameMeter *m, f32 work_ms, f32 interval_ms) {
    m->work_ms[m->head] = work_ms;
    m->head = (m->head + 1) % METER_SAMPLES;
    if (m->count < METER_SAMPLES) m->count++;
    m->interval_sum_ms += interval_ms;
    m->period_frames++;
    m->period_work_ms += work_ms;
    m->period_max_ms = MAX(m->period_max_ms, work_ms);
    if (++m->frames_since_refresh >= 12 || m->shown_fps == 0) {
        // Show the average over the window, not a flickering instant value.
        f32 sum = 0;
        for (u32 i = 0; i < m->count; i++) sum += m->work_ms[i];
        m->shown_work_ms = sum / (f32)m->count;
        f64 mean_interval = m->interval_sum_ms / (f64)m->frames_since_refresh;
        m->shown_fps = mean_interval > 0 ? (f32)(1000.0 / mean_interval) : 0;
        m->frames_since_refresh = 0;
        m->interval_sum_ms = 0;
    }
}

static bool usage_sample(UsageMeter *u, FrameMeter *frames, u64 now_ns) {
    if (u->last_ns && now_ns - u->last_ns < (u64)(USAGE_PERIOD_S * 1e9)) return false;
    OsUsage now;
    if (!os_process_usage(&now)) return false;
    if (u->last_ns) {
        f64 wall = (f64)(now_ns - u->last_ns);
        f64 cpu = now.cpu_ns > u->last_cpu_ns ? (f64)(now.cpu_ns - u->last_cpu_ns) : 0;
        u->cpu[u->head] = (f32)(cpu / wall * 100.0);
        u->memory[u->head] = (f32)((f64)now.memory / (1024.0 * 1024.0));
        u32 n = frames->period_frames;
        u->fps[u->head] = (f32)((f64)n / (wall / 1e9));
        u->frame_ms[u->head] = n ? frames->period_work_ms / (f32)n : 0;
        u->frame_max_ms[u->head] = frames->period_max_ms;
        u->head = (u->head + 1) % USAGE_HISTORY;
        if (u->count < USAGE_HISTORY) u->count++;
    }
    frames->period_frames = 0;
    frames->period_work_ms = frames->period_max_ms = 0;
    u->last_ns = now_ns;
    u->last_cpu_ns = now.cpu_ns;
    u->last_memory = now.memory;
    return true;
}

static void usage_parts_reset(UsageMeter *u) {
    u->parts_head = u->parts_count = u->share_count = u->memory_count = 0;
    u->rev_percent = u->processes_percent = 0;
    u->memory_programs = 0;
}

static void usage_sample_parts(UsageMeter *u, ThreadPool *pool, u64 now_ns) {
    CpuSample *s = &u->parts[u->parts_head];
    *s = (CpuSample){.at_ns = now_ns};
    // Rev's main thread: drawing, and everything else it does (input, messages, the agent).
    u64 main_ns = os_thread_cpu_ns(), draw_ns = MIN(u->draw_cpu_ns, main_ns);
    cpu_sample_add(s, CPU_REV, "Drawing", draw_ns);
    cpu_sample_add(s, CPU_REV, "Main thread", main_ns - draw_ns);
    // The thread pool's jobs, by what they are for.
    PoolCpu jobs[POOL_CPU_NAMES];
    u32 n = pool ? pool_cpu(pool, jobs, ARRAY_LEN(jobs)) : 0;
    u64 pool_ns = 0;
    for (u32 i = 0; i < n; i++) {
        cpu_sample_add(s, CPU_REV, jobs[i].name, jobs[i].cpu_ns);
        pool_ns += jobs[i].cpu_ns;
    }
    // The rest of the process's time: threads of its own that are not the pool's (the
    // network, an agent's pipes, the window).
    u64 known = main_ns + pool_ns;
    cpu_sample_add(s, CPU_REV, "Other threads",
                   u->last_cpu_ns > known ? u->last_cpu_ns - known : 0);
    // The programs it started, each with what they started in turn.
    OsChildUsage *kids = u->children;
    u32 k = u->child_count = os_children_usage(kids, ARRAY_LEN(u->children));
    for (u32 i = 0; i < k; i++)
        cpu_sample_add_process(s, kids[i].pid, kids[i].name, kids[i].cpu_ns);
    // The shares since the oldest sample kept.
    u32 ring = ARRAY_LEN(u->parts);
    if (u->parts_count < ring) u->parts_count++;
    const CpuSample *oldest = &u->parts[(u->parts_head + ring - (u->parts_count - 1)) % ring];
    u->parts_head = (u->parts_head + 1) % ring;
    u->share_count = u->parts_count > 1 ? cpu_shares(oldest, s, u->shares, CPU_PARTS_MAX) : 0;
    u->rev_percent = u->processes_percent = 0;
    for (u32 i = 0; i < u->share_count; i++)
        *(u->shares[i].group == CPU_PROCESS ? &u->processes_percent : &u->rev_percent) +=
            u->shares[i].percent;
}

// The i-th of the last n samples (0 the oldest of them); n <= count.
static f32 usage_at(const UsageMeter *u, const f32 *series, u32 n, u32 i) {
    return series[(u->head + USAGE_HISTORY - n + i) % USAGE_HISTORY];
}

// What holds the memory: Rev's own parts, counted from what they hold, and the programs it
// started, measured by the system.
static void sample_memory(void) {
    UsageMeter *u = &g.usage;
    MemoryPart parts[MEMORY_PARTS_MAX];
    u32 n = 0;
    u64 items = 0, fonts = 0;
    for (usize i = 0; i < g.items.len; i++) {
        const Item *it = g.items.items[i];
        if (it->d && it->d->arena) items += arena_used(it->d->arena);
    }
    // The glyph atlases, once each however many sets draw into them: an image in memory and
    // its copy on the graphics card.
    const u8 *seen[F_COUNT];
    u32 seen_count = 0;
    for (int i = 0; i < F_COUNT; i++) {
        if (!g.fonts[i]) continue;
        int w, h, y0, y1;
        const u8 *atlas = fontset_atlas(g.fonts[i], &w, &h, &y0, &y1);
        bool again = false;
        for (u32 k = 0; k < seen_count && !again; k++) again = seen[k] == atlas;
        if (!atlas || again) continue;
        seen[seen_count++] = atlas;
        fonts += (u64)w * (u64)h * 4 * 2;
    }
    const struct {
        const char *name;
        u64 bytes;
    } own[] = {{"Pull requests and issues", items}, {"Fonts", fonts}};
    for (u32 i = 0; i < ARRAY_LEN(own); i++) {
        parts[n] = (MemoryPart){.group = MEMORY_REV, .bytes = own[i].bytes, .estimated = true};
        snprintf(parts[n++].name, MEMORY_NAME_MAX, "%s", own[i].name);
    }
    u->memory_programs = 0;
    for (u32 i = 0; i < u->child_count && n < MEMORY_PARTS_MAX; i++) {
        parts[n] = (MemoryPart){.group = MEMORY_PROCESS, .bytes = u->children[i].memory};
        snprintf(parts[n++].name, MEMORY_NAME_MAX, "%s", u->children[i].name);
        u->memory_programs += u->children[i].memory;
    }
    u->memory_count =
        memory_parts(parts, n, u->last_memory, u->memory_parts, ARRAY_LEN(u->memory_parts));
}

// A graph of the bar is as wide in points at every scale, so the items of the bar are where
// they are whatever the display: bars of whole pixels, as many of the newest samples as fit.
typedef struct BarGraph {
    f32 bar_w, w;
    u32 slots;
} BarGraph;

static BarGraph bar_graph(f32 points_per_sample, u32 samples) {
    BarGraph b;
    b.w = px(points_per_sample * (f32)samples);
    b.bar_w = MAX(1, roundf(g.scale * points_per_sample));
    b.slots = MIN(samples, (u32)(b.w / b.bar_w));
    return b;
}

// The newest samples that fit, one bar each, oldest on the left, scaled to `full`.
static void sparkline(const UsageMeter *u, const f32 *values, f32 full, f32 x, f32 base, f32 h,
                      BarGraph b, Color c) {
    u32 n = MIN(u->count, USAGE_SAMPLES), shown = MIN(n, b.slots);
    f32 right = x + b.w;
    for (u32 i = n - shown; i < n; i++) {
        f32 v = usage_at(u, values, n, i);
        f32 bh = MAX(1, roundf(h * CLAMP(v / full, 0.04f, 1.0f)));
        draw_rect((RectF){right - (f32)(n - i) * b.bar_w, base - bh, b.bar_w, bh}, c);
    }
}

static f32 pill_h(void) {
    return fm(F_SMALL).line_height + px(6);
}

// The processor and the memory, with its top-right corner at (right, top). Returns its left
// edge.
static f32 usage_draw(const UsageMeter *u, f32 right, f32 top) {
    if (!u->count) return right;
    f32 pad = px(6);
    BarGraph graph = bar_graph(1.0f, USAGE_SAMPLES);
    f32 graph_w = graph.w;
    f32 cpu = usage_at(u, u->cpu, 1, 0), mem = usage_at(u, u->memory, 1, 0);
    const char *cs = fmt("CPU %.0f%%", (double)cpu);
    const char *ms =
        mem >= 1024 ? fmt("RAM %.2f GB", (double)mem / 1024) : fmt("RAM %.0f MB", (double)mem);
    // As wide as the widest values in their usual range, so the box and the items left of it
    // stay still while the numbers change: a proportional font draws "1" narrower than "8".
    f32 cw = ceilf(MAX(text_w(F_SMALL, CS(cs)), text_w(F_SMALL, S("CPU 888%"))));
    f32 mw = ceilf(MAX(text_w(F_SMALL, CS(ms)),
                       MAX(text_w(F_SMALL, S("RAM 888 MB")), text_w(F_SMALL, S("RAM 88.88 GB")))));
    f32 w = cw + mw + 2 * graph_w + 6 * pad;
    f32 h = pill_h();
    f32 x = right - w, y = top;
    draw_box((RectF){x, y, w, h}, T.raised, px(5), MAX(1, px(1)), T.border);
    f32 ty = y + pad * 0.5f, base = y + h - pad, gh = h - 2 * pad;
    // CPU on a scale of one core, or of the highest sample when more were busy.
    f32 cpu_full = 100, mem_full = 1;
    for (u32 i = 0, n = MIN(u->count, USAGE_SAMPLES); i < n; i++) {
        cpu_full = MAX(cpu_full, usage_at(u, u->cpu, n, i));
        mem_full = MAX(mem_full, usage_at(u, u->memory, n, i));
    }
    f32 cx = x + pad;
    draw_text(F_SMALL, CS(cs), cx, ty, cpu >= 90 ? T.yellow : T.text);
    cx += cw + pad;
    sparkline(u, u->cpu, cpu_full, cx, base, gh, graph, T.accent);
    cx += graph_w + 2 * pad;
    draw_text(F_SMALL, CS(ms), cx, ty, T.text);
    cx += mw + pad;
    // Memory relative to the most it reached, so growth shows.
    sparkline(u, u->memory, mem_full, cx, base, gh, graph, color_alpha(T.green, 0.9f));
    return x;
}

// The time of the frames. Returns its left edge.
static f32 meter_draw(const FrameMeter *m, f32 right, f32 top, f32 budget_ms) {
    f32 pad = px(6);
    BarGraph graph = bar_graph(0.5f, METER_SAMPLES);
    f32 graph_w = graph.w, bar_w = graph.bar_w;
    const char *label = fmt("%.2f ms %3.0f fps", (double)m->shown_work_ms, (double)m->shown_fps);
    // As wide as the widest usual reading, so the box does not move as the numbers change.
    f32 label_w = ceilf(MAX(text_w(F_SMALL, CS(label)), text_w(F_SMALL, S("88.88 ms 888 fps"))));
    f32 w = graph_w + label_w + 3 * pad;
    f32 h = pill_h();
    f32 x = right - w, y = top;
    draw_box((RectF){x, y, w, h}, T.raised, px(5), MAX(1, px(1)), T.border);
    draw_text(F_SMALL, CS(label), x + pad, y + pad * 0.5f,
              m->shown_work_ms <= budget_ms ? T.green : T.red);
    // One bar per frame, the newest that fit, oldest on the left; full height is twice the
    // budget.
    f32 graph_x = x + 2 * pad + label_w;
    f32 graph_h = h - 2 * pad;
    f32 base = y + h - pad;
    u32 shown = MIN(m->count, graph.slots);
    for (u32 i = m->count - shown; i < m->count; i++) {
        u32 idx = (m->head + METER_SAMPLES - m->count + i) % METER_SAMPLES;
        f32 ms = m->work_ms[idx];
        f32 frac = CLAMP(ms / (budget_ms * 2), 0.06f, 1.0f);
        Color c = ms <= budget_ms * 0.5f ? T.green : ms <= budget_ms ? T.yellow : T.red;
        f32 bh = MAX(1, roundf(graph_h * frac));
        draw_rect((RectF){graph_x + graph_w - (f32)(m->count - i) * bar_w, base - bh, bar_w, bh},
                  c);
    }
    draw_rect((RectF){graph_x, base - roundf(graph_h * 0.5f), graph_w, MAX(1, px(1))}, T.border);
    return x;
}

// --- telemetry: its settings, and what the main loop reports ----------------------------------

static const char *diagnostics_dir(void) {
    return store_path("diagnostics");
}

static void start_diagnostics(u32 hang_ms) {
    StatusView *t = &g.status;
    const char *dir = diagnostics_dir();
    char version[160], header[512];
    about_version(version, sizeof version);
    struct utsname u;
    if (uname(&u) != 0) memset(&u, 0, sizeof u);
    snprintf(header, sizeof header, "Rev %s\nsystem: %s %s %s\n\n", version, u.sysname, u.release,
             u.machine);
    TelReport previous[ARRAY_LEN(t->previous)];
    u32 n = 0;
    if (!tel_diag_start(dir, header, hang_ms, previous, ARRAY_LEN(previous), &n)) {
        ui_toast("Telemetry: cannot write diagnostics to %s", dir);
        return;
    }
    // Kept for the Reports page: the next start of diagnostics finds none.
    if (n) {
        memcpy(t->previous, previous, n * sizeof *previous);
        t->previous_count = n;
        ui_toast("The last session did not end cleanly: Telemetry > Reports");
        for (u32 i = 0; i < n; i++)
            tel_event(TEL_WARN, TEL_APP, "the session of process %d ended %s", previous[i].pid,
                      previous[i].kind == TEL_REPORT_CRASH ? "in a crash"
                                                           : "without closing (no report)");
    }
    tel_event(TEL_INFO, TEL_APP, "diagnostics on; hang reports %s", hang_ms ? "on" : "off");
}

// Applies "telemetry" of the settings when it changed since it was last applied.
static void configure(void) {
    StatusView *t = &g.status;
    bool metrics = g.settings.telemetry.metrics, diagnostics = g.settings.telemetry.diagnostics;
    u32 hang_ms = g.settings.telemetry.hang_ms;
    if (t->configured && metrics == t->metrics && diagnostics == t->diagnostics &&
        hang_ms == t->hang_ms)
        return;
    bool was_on = tel_metrics_on() || tel_diagnostics_on();
    tel_configure(metrics, diagnostics);
    if (diagnostics && !tel_diag_running()) {
        start_diagnostics(hang_ms);
    } else if (!diagnostics && tel_diag_running()) {
        tel_diag_stop();
    } else if (diagnostics && hang_ms != t->hang_ms) {
        tel_diag_set_hang_ms(hang_ms);
    }
    t->configured = true;
    t->metrics = metrics, t->diagnostics = diagnostics, t->hang_ms = hang_ms;
    if (!was_on && (metrics || diagnostics)) {
        char version[160];
        about_version(version, sizeof version);
        tel_event(TEL_INFO, TEL_APP, "telemetry on in Rev %s", version);
    }
    g.dirty = true;
}

void status_shutdown(void) {
    tel_diag_stop(); // a clean end: the session's lock goes with it
}

void status_input(void) {
    if (!g.status.input_ns) g.status.input_ns = tel_now();
}

void status_frame(u64 start_ns, u64 draw_cpu_ns) {
    StatusView *t = &g.status;
    u64 end_ns = os_now_ns();
    f32 work_ms = (f32)((f64)(end_ns - start_ns) / 1e6);
    f32 interval_ms = t->last_frame_ns ? (f32)((f64)(start_ns - t->last_frame_ns) / 1e6) : 0;
    t->last_frame_ns = start_ns;
    g.usage.draw_cpu_ns += draw_cpu_ns;
    meter_push(&g.meter, work_ms, interval_ms);
    if (!tel_metrics_on()) {
        t->input_ns = 0;
        return;
    }
    tel_record_ms(TEL_APP, "frame", work_ms);
    if (work_ms > FRAME_BUDGET_MS) tel_count(TEL_APP, "frames over budget", 1);
    if (work_ms > SLOW_FRAME_MS)
        tel_event(TEL_WARN, TEL_APP, "a frame took %.0f ms", (double)work_ms);
    if (t->input_ns) {
        tel_record_since(TEL_INPUT, "input to frame", t->input_ns);
        t->input_ns = 0;
    }
}

static void telemetry_tick(u64 now_ns) {
    StatusView *t = &g.status;
    if (!tel_metrics_on() && !tel_diagnostics_on()) {
        t->input_ns = 0;
        return;
    }
    // The meters of the status bar, as gauges, each time they take a sample.
    const UsageMeter *u = &g.usage;
    if (u->count && u->last_ns != t->usage_ns) {
        t->usage_ns = u->last_ns;
        tel_gauge(TEL_SYSTEM, "cpu %", usage_at(u, u->cpu, 1, 0));
        tel_gauge(TEL_SYSTEM, "memory MB", usage_at(u, u->memory, 1, 0));
    }
    u64 generation = tel_generation();
    if (generation == t->checked_generation || now_ns - t->checked_ns < REFRESH_NS) return;
    t->checked_generation = generation;
    t->checked_ns = now_ns;
    Arena *arena = arena_new(0);
    TelSnapshot *snap = tel_snapshot(arena);
    u32 unseen = 0;
    for (u32 i = 0; i < snap->event_count; i++) {
        const TelEvent *e = &snap->events[i];
        if (e->level < TEL_WARN) continue;
        t->problem_uptime = MAX(t->problem_uptime, e->uptime);
        if (e->uptime > t->seen_uptime) unseen++;
    }
    f64 p95 = 0;
    for (u32 i = 0; i < snap->series_count; i++)
        if (snap->series[i].group == TEL_INPUT && !strcmp(snap->series[i].name, "input to frame"))
            p95 = tel_percentile(&snap->series[i], 0.95);
    arena_free(arena);
    // A redraw only for what can be seen: the panel, or the button's numbers changing.
    char before[32], after[32];
    snprintf(before, sizeof before, "%.1f", t->input_p95);
    snprintf(after, sizeof after, "%.1f", p95);
    if (t->tel_open || unseen != t->unseen || strcmp(before, after) != 0) g.dirty = true;
    t->unseen = unseen;
    t->input_p95 = p95;
    if (t->tel_open) t->seen_uptime = t->problem_uptime, t->unseen = 0;
}

void status_tick(void) {
    configure();
    u64 now_ns = os_now_ns();
    if (usage_sample(&g.usage, &g.meter, now_ns)) {
        // Who used the processor is looked at only while the performance panel shows it.
        if (g.status.perf_open) {
            usage_sample_parts(&g.usage, g.pool, now_ns);
            sample_memory();
        }
        g.dirty = true;
    }
    telemetry_tick(now_ns);
}

// --- formatting -------------------------------------------------------------------------------

static void format_ms(char *out, usize cap, f64 ms) {
    if (ms < 10)
        snprintf(out, cap, "%.2f ms", ms);
    else if (ms < 100)
        snprintf(out, cap, "%.1f ms", ms);
    else if (ms < 10000)
        snprintf(out, cap, "%.0f ms", ms);
    else
        snprintf(out, cap, "%.1f s", ms / 1000);
}

static void format_series(char *out, usize cap, const TelSeries *s, f64 v) {
    if (s->kind == TEL_LATENCY)
        format_ms(out, cap, v);
    else if (v == floor(v) && fabs(v) < 1e15)
        snprintf(out, cap, "%.0f", v);
    else
        snprintf(out, cap, "%.2f", v);
}

static void format_clock(char *out, usize cap, i64 when, bool date) {
    time_t tt = (time_t)when;
    struct tm tm;
    localtime_r(&tt, &tm);
    strftime(out, cap, date ? "%Y-%m-%d %H:%M:%S" : "%H:%M:%S", &tm);
}

static Color level_color(u8 level) {
    return level == TEL_ERROR ? T.red : level == TEL_WARN ? T.yellow : T.dim;
}

// Sizes as the Memory chart writes them: kilobytes, megabytes, gigabytes.
static void format_bytes(char *out, usize cap, u64 bytes) {
    f64 mb = (f64)bytes / (1024.0 * 1024.0);
    if (mb >= 1024)
        snprintf(out, cap, "%.2f GB", mb / 1024);
    else if (mb >= 10)
        snprintf(out, cap, "%.0f MB", mb);
    else if (mb >= 1)
        snprintf(out, cap, "%.1f MB", mb);
    else
        snprintf(out, cap, "%.0f KB", (f64)bytes / 1024);
}

// --- the bar ----------------------------------------------------------------------------------

f32 status_bar_h(void) {
    return g.settings.status_bar ? pill_h() + px(4) : 0;
}

static void set_tel_open(bool open) {
    StatusView *t = &g.status;
    t->tel_open = open;
    if (open) {
        t->perf_open = false; // the two panels take the same place
        t->seen_uptime = t->problem_uptime;
        t->unseen = 0;
        t->checked_ns = 0;
    }
    g.dirty = true;
}

static void perf_toggle(void) {
    g.status.perf_open = !g.status.perf_open;
    usage_parts_reset(&g.usage);
    if (g.status.perf_open) g.status.tel_open = false;
    g.dirty = true;
}

void status_toggle(bool telemetry) {
    if (telemetry)
        set_tel_open(!g.status.tel_open);
    else
        perf_toggle();
}

// The telemetry button, while telemetry is on: the 95th percentile of input to frame, and how
// many warnings and errors were logged since the panel was last open. Returns its left edge.
static f32 telemetry_item(f32 right, f32 top, f32 h) {
    StatusView *t = &g.status;
    t->pills[2] = (RectF){0};
    if (!g.settings.telemetry.status_bar || (!tel_metrics_on() && !tel_diagnostics_on()))
        return right;
    char label[48];
    Color color = T.text;
    if (tel_metrics_on() && t->input_p95 > 0) {
        char ms[24];
        format_ms(ms, sizeof ms, t->input_p95);
        snprintf(label, sizeof label, "Input %s", ms);
        if (t->input_p95 > 50)
            color = T.red;
        else if (t->input_p95 > 2 * FRAME_BUDGET_MS)
            color = T.yellow;
    } else {
        snprintf(label, sizeof label, "Telemetry");
    }
    const char *count = t->unseen ? fmt("%u", MIN(t->unseen, 999u)) : "";
    // The place of the warning and its count is kept while there is none, when there can be
    // one: the button is as wide with it as without.
    f32 pad = px(6), icon = tel_diagnostics_on() || t->unseen ? px(14) : 0;
    // As wide as the widest reading format_ms gives under ten seconds, so the button and what
    // is left of it stay still while the number changes.
    f32 label_w = MAX(text_w(F_SMALL, CS(label)), MAX(text_w(F_SMALL, S("Input 88.88 ms")),
                                                      text_w(F_SMALL, S("Input 8888 ms"))));
    f32 w = ceilf(label_w) + 2 * pad;
    if (icon > 0)
        w += icon + pad / 2 + ceilf(MAX(text_w(F_SMALL, CS(count)), text_w(F_SMALL, S("888"))));
    RectF box = {right - w, top, w, h};
    draw_box(box, T.raised, px(5), MAX(1, px(1)), T.border);
    f32 ty = top + (h - fm(F_SMALL).line_height) / 2;
    draw_text(F_SMALL, CS(label), box.x + pad, ty, color);
    if (t->unseen) {
        f32 x = box.x + pad + ceilf(label_w) + pad / 2;
        draw_icon(IC_WARN, x, top + (h - px(12)) / 2, px(12), T.yellow);
        draw_text(F_SMALL, CS(count), x + icon, ty, T.yellow);
    }
    t->pills[2] = box;
    return box.x;
}

static void pill_tip(RectF r, const char *text) {
    if (!ui_hover(r)) return;
    ui_tip(r, text);
    g.tip_y = r.y - fm(F_SMALL).line_height - px(14); // above: the bar is at the bottom
}

void status_bar(RectF s) {
    StatusView *t = &g.status;
    if (s.h <= 0) {
        memset(t->pills, 0, sizeof t->pills);
        return;
    }
    draw_rect(s, T.panel);
    draw_rect((RectF){s.x, s.y, s.w, MAX(1, px(1))}, T.border);
    // Right, from the edge inwards.
    f32 meter_right = s.x + s.w - px(8), top = s.y + px(2), h = pill_h();
    f32 meter_left = meter_draw(&g.meter, meter_right, top, FRAME_BUDGET_MS);
    f32 usage_right = meter_left - px(6);
    f32 usage_left = usage_draw(&g.usage, usage_right, top);
    telemetry_item(usage_left - px(6), top, h);
    t->pills[0] = (RectF){meter_left, top, meter_right - meter_left, h};
    t->pills[1] = (RectF){usage_left, top, usage_right - usage_left, h};
    // The first two open the performance panel, the third the telemetry panel; each is
    // outlined under the pointer and while its panel is open.
    for (int i = 0; i < 3; i++) {
        RectF r = t->pills[i];
        if (r.w <= 0) continue;
        bool open = i == 2 ? t->tel_open : t->perf_open;
        if (ui_hover(r) || open) draw_box(r, clear_of(T.raised), px(5), MAX(1, px(1)), T.accent);
        if (!t->perf_open && !t->tel_open)
            pill_tip(r, i == 2 ? tel_metrics_on() ? "Telemetry: input to frame, 95th percentile"
                                                  : "Telemetry"
                               : "CPU, memory and frame times");
        if (!ui_click(r)) continue;
        if (i == 2)
            set_tel_open(!t->tel_open);
        else
            perf_toggle();
        return;
    }
}

// --- the performance panel --------------------------------------------------------------------
//
// The meters of the status bar in full: two minutes of frame times, frames per second, CPU
// and memory, each with its scale, average and peak.

typedef struct Chart {
    const char *title, *unit;
    const f32 *series, *peaks; // peaks may be NULL: drawn behind, fainter
    f32 floor_full;            // the scale is at least this
    f32 budget;                // a line across, 0 for none
    Color color;
    u32 decimals;
} Chart;

static void format_value(char *out, usize cap, f32 v, const Chart *c) {
    if (!strcmp(c->unit, "MB") && v >= 1024)
        snprintf(out, cap, "%.2f GB", (double)v / 1024);
    else
        snprintf(out, cap, "%.*f%s%s", (int)c->decimals, (double)v, strcmp(c->unit, "%") ? " " : "",
                 c->unit);
}

static void usage_chart(const Chart *c, RectF box) {
    FontMetrics m = fm(F_UI);
    const UsageMeter *u = &g.usage;
    u32 n = u->count;
    f32 now = n ? usage_at(u, c->series, n, n - 1) : 0, sum = 0, peak = 0;
    for (u32 i = 0; i < n; i++) {
        f32 v = usage_at(u, c->series, n, i);
        sum += v;
        peak = MAX(peak, c->peaks ? usage_at(u, c->peaks, n, i) : v);
    }
    // Title and the value now on the first line, average and peak dim after it.
    char value[48], avg[48], top[48];
    format_value(value, sizeof value, now, c);
    format_value(avg, sizeof avg, n ? sum / (f32)n : 0, c);
    format_value(top, sizeof top, peak, c);
    f32 x = draw_text(F_UI, CS(c->title), box.x, box.y, T.text);
    draw_text(F_UI, CS(value), x + px(10), box.y, c->color);
    text_right(F_UI, fmt("average %s   peak %s", avg, top), box.x + box.w, box.y, T.dim);
    // The plot: bars over a faint ground, scaled so the peak fits.
    RectF plot = {box.x, box.y + m.line_height + px(4), box.w, box.h - m.line_height - px(4)};
    draw_box(plot, color_alpha(T.bg, 0.6f), px(4), MAX(1, px(1)), T.border);
    f32 full = MAX(c->floor_full, peak * 1.1f);
    if (c->budget > 0) full = MAX(full, c->budget * 1.25f);
    f32 inner_h = plot.h - px(8), base = plot.y + plot.h - px(4);
    f32 bar_w = (plot.w - px(8)) / (f32)USAGE_HISTORY;
    f32 x0 = plot.x + px(4) + (f32)(USAGE_HISTORY - n) * bar_w;
    for (u32 i = 0; i < n; i++) {
        f32 bx = floorf(x0 + (f32)i * bar_w), bw = MAX(1, floorf(x0 + (f32)(i + 1) * bar_w) - bx);
        if (c->peaks) {
            f32 ph = roundf(inner_h * CLAMP(usage_at(u, c->peaks, n, i) / full, 0, 1));
            if (ph > 0) draw_rect((RectF){bx, base - ph, bw, ph}, color_alpha(c->color, 0.3f));
        }
        f32 bh = roundf(inner_h * CLAMP(usage_at(u, c->series, n, i) / full, 0, 1));
        bh = MAX(bh, 1);
        Color col = c->budget > 0 && usage_at(u, c->series, n, i) > c->budget ? T.red : c->color;
        draw_rect((RectF){bx, base - bh, bw, bh}, col);
    }
    // Lines at half and at the top of the scale, and the budget, with their values.
    f32 marks[3] = {full * 0.5f, full, c->budget};
    // The half line gives way to the budget when their labels would collide.
    if (c->budget > 0 && fabsf(marks[0] - c->budget) * inner_h / full < m.line_height * 1.2f)
        marks[0] = 0;
    for (int i = 0; i < 3; i++) {
        if (marks[i] <= 0) continue;
        f32 y = roundf(base - inner_h * marks[i] / full);
        Color lc = i == 2 ? color_alpha(T.yellow, 0.8f) : color_alpha(T.border, 0.9f);
        draw_rect((RectF){plot.x + px(4), y, plot.w - px(8), MAX(1, px(1))}, lc);
        char label[64];
        format_value(label, sizeof label, marks[i], c);
        if (i == 2) snprintf(label + strlen(label), sizeof label - strlen(label), " budget");
        // Under its line, inside the plot.
        draw_text(F_UI, CS(label), plot.x + px(8), y + px(1), i == 2 ? T.yellow : T.dim);
    }
}

// The rows of "CPU by part" and "Memory by part": at most this many each.
#define PERF_PARTS 10

// A row of a breakdown: its name, a bar filled to its share of the largest, its value.
typedef struct PartRow {
    const char *name;
    bool program;   // a program Rev started, told apart by a dim note after its name
    f32 fill;       // 0..1
    char value[24]; // with "≈ " before it when it is an estimate
    Color color;
} PartRow;

// A breakdown in box: its title, a dim note at its right (the totals), then the rows, or
// `empty` when there are none.
static void part_rows(RectF box, const char *title, const char *note, const PartRow *rows, u32 n,
                      const char *empty) {
    FontMetrics m = fm(F_UI);
    f32 row_h = m.line_height + px(6);
    f32 tw = draw_text(F_UI, CS(title), box.x, box.y, T.text) - box.x;
    Str fit = text_fit(F_UI, CS(note), box.w - tw - px(12));
    draw_text(F_UI, fit, box.x + box.w - text_w(F_UI, fit), box.y, T.dim);
    f32 y = box.y + m.line_height + px(8);
    if (!n) {
        draw_text(F_UI, CS(empty), box.x, y, T.dim);
        return;
    }
    f32 value_w = 0;
    for (u32 i = 0; i < n; i++) value_w = MAX(value_w, ceilf(text_w(F_UI, CS(rows[i].value))));
    f32 name_w = MIN(box.w * 0.42f, px(220));
    f32 bar_x = box.x + name_w + px(8), bar_w = MAX(0, box.w - name_w - value_w - px(16));
    f32 note_w = ceilf(text_w(F_UI, S("  program")));
    for (u32 i = 0; i < n; i++, y += row_h) {
        const PartRow *row = &rows[i];
        f32 ty = y + roundf((row_h - m.line_height) * 0.5f);
        f32 after =
            text_at(F_UI, CS(row->name), box.x, ty, T.text, name_w - (row->program ? note_w : 0));
        if (row->program) draw_text(F_UI, S("  program"), after, ty, T.dim);
        f32 bh = roundf(row_h * 0.45f), by = y + roundf((row_h - bh) * 0.5f);
        Color ground = color_alpha(T.bg, 0.6f);
        draw_box((RectF){bar_x, by, bar_w, bh}, ground, px(2), 0, ground);
        f32 fill = MAX(1, roundf(bar_w * CLAMP(row->fill, 0, 1)));
        draw_box((RectF){bar_x, by, fill, bh}, row->color, px(2), 0, row->color);
        text_right(F_UI, row->value, box.x + box.w, ty, T.dim);
    }
}

// Who used the processor over the last two seconds: the parts of Rev and the programs it
// started, the largest first, each with a bar on the scale of the largest (or of one core).
static void cpu_parts(RectF box) {
    const UsageMeter *u = &g.usage;
    PartRow rows[PERF_PARTS];
    u32 n = 0;
    f32 full = u->share_count ? MAX(100, u->shares[0].percent) : 100;
    for (u32 i = 0; i < u->share_count && n < PERF_PARTS; i++) {
        const CpuShare *s = &u->shares[i];
        if (s->percent < 0.1f) break; // sorted: the rest are smaller
        PartRow *row = &rows[n++];
        *row = (PartRow){.name = s->name,
                         .program = s->group == CPU_PROCESS,
                         .fill = s->percent / full,
                         .color = s->group == CPU_PROCESS ? T.syn_type : T.accent};
        snprintf(row->value, sizeof row->value, s->percent < 10 ? "%.1f%%" : "%.0f%%",
                 (double)s->percent);
    }
    part_rows(
        box, "CPU by part",
        fmt("Rev %.0f%%   programs %.0f%%", (double)u->rev_percent, (double)u->processes_percent),
        rows, n, u->parts_count > 1 ? "Nothing busy." : "Measuring\xe2\x80\xa6");
}

// What holds the memory now: the parts of Rev, estimated, what its footprint holds beyond
// them as "Other", and the programs it started, measured.
static void memory_rows(RectF box) {
    const UsageMeter *u = &g.usage;
    PartRow rows[PERF_PARTS];
    u32 n = 0;
    u64 full = u->memory_count ? MAX(1, u->memory_parts[0].bytes) : 1;
    for (u32 i = 0; i < u->memory_count && n < PERF_PARTS; i++) {
        const MemoryPart *p = &u->memory_parts[i];
        PartRow *row = &rows[n++];
        *row = (PartRow){.name = p->name,
                         .program = p->group == MEMORY_PROCESS,
                         .fill = (f32)((f64)p->bytes / (f64)full),
                         .color = p->group == MEMORY_PROCESS ? T.syn_type : T.accent};
        char size[20];
        format_bytes(size, sizeof size, p->bytes);
        snprintf(row->value, sizeof row->value, "%s%s", p->estimated ? "\xe2\x89\x88 " : "", size);
    }
    char own[20], programs[20];
    format_bytes(own, sizeof own, u->last_memory);
    format_bytes(programs, sizeof programs, u->memory_programs);
    part_rows(box, "Memory by part", fmt("Rev %s   programs %s", own, programs), rows, n,
              "Measuring\xe2\x80\xa6");
}

// Where a panel of this size goes: above the bar, at the right.
static RectF panel_rect(f32 w, f32 h) {
    f32 bar_y = (f32)g.h - status_bar_h();
    f32 x = (f32)g.w - px(8) - w, y = bar_y - px(6) - h;
    if (y < px(8)) y = px(8);
    return (RectF){x, y, w, h};
}

static void panel_ground(RectF r) {
    draw_box((RectF){r.x + px(2), r.y + px(4), r.w, r.h}, T.shadow, px(8), 0, T.shadow);
    draw_box(r, T.raised, px(8), MAX(1, px(1)), T.border);
}

static void perf_panel(void) {
    StatusView *t = &g.status;
    FontMetrics m = fm(F_UI);
    UsageMeter *u = &g.usage;
    f32 pad = px(12), chart_h = px(92), gap = px(14);
    const Chart charts[] = {
        {"Frame time", "ms", u->frame_ms, u->frame_max_ms, FRAME_BUDGET_MS * 0.5f, FRAME_BUDGET_MS,
         T.green, 2},
        {"Frames per second", "fps", u->fps, NULL, 60, 0, T.syn_func, 0},
        {"CPU", "%", u->cpu, NULL, 100, 0, T.accent, 0},
        {"Memory", "MB", u->memory, NULL, 64, 0, T.syn_type, 0},
    };
    u32 count = ARRAY_LEN(charts);
    f32 w = MIN(px(720), (f32)g.w - px(16));
    f32 parts_h = gap + m.line_height + px(8) + PERF_PARTS * (m.line_height + px(6));
    f32 h = 2 * pad + (f32)count * chart_h + (f32)(count - 1) * gap + m.line_height * 2 + px(8) +
            parts_h;
    t->perf_rect = panel_rect(w, h);
    f32 x = t->perf_rect.x, y = t->perf_rect.y;
    panel_ground(t->perf_rect);
    clip_push(t->perf_rect);
    f32 cy = y + pad;
    draw_text(F_UI, S("Performance"), x + pad, cy, T.text);
    text_right(F_UI,
               fmt("the last %.0f s, every %.1f s", USAGE_HISTORY * USAGE_PERIOD_S, USAGE_PERIOD_S),
               x + w - pad, cy, T.dim);
    cy += m.line_height + px(8);
    for (u32 i = 0; i < count; i++) {
        usage_chart(&charts[i], (RectF){x + pad, cy, w - 2 * pad, chart_h});
        cy += chart_h + gap;
    }
    // The time axis, under the last chart.
    cy -= gap - px(4);
    draw_text(F_UI, CS(fmt("%.0f s ago", USAGE_HISTORY * USAGE_PERIOD_S)), x + pad, cy, T.dim);
    text_right(F_UI, "now", x + w - pad, cy, T.dim);
    cy += m.line_height + gap;
    // The two breakdowns side by side.
    f32 col_gap = px(24), col_w = floorf((w - 2 * pad - col_gap) * 0.5f);
    cpu_parts((RectF){x + pad, cy, col_w, parts_h - gap});
    memory_rows((RectF){x + w - pad - col_w, cy, col_w, parts_h - gap});
    clip_pop();
}

// --- the telemetry panel ----------------------------------------------------------------------

// A small button in the header; `right` becomes its left edge. True when clicked.
static bool header_button(const char *label, f32 *right, f32 y) {
    f32 pad = px(8), w = ceilf(text_w(F_UI, CS(label))) + 2 * pad;
    RectF box = {*right - w, y - px(3), w, fm(F_UI).line_height + px(6)};
    draw_box(box, ui_hover(box) ? T.hover : clear_of(T.raised), px(4), MAX(1, px(1)), T.border);
    draw_text(F_UI, CS(label), box.x + pad, y, T.text);
    *right = box.x;
    return ui_click(box);
}

static const TelSeries *find_series(const TelSnapshot *snap, u8 group, const char *name) {
    for (u32 i = 0; i < snap->series_count; i++)
        if (snap->series[i].group == group && !strcmp(snap->series[i].name, name))
            return &snap->series[i];
    return NULL;
}

// The chosen series, or else the first that says the most: input to frame, the frame, any
// latency, anything.
static const TelSeries *chosen_series(const TelSnapshot *snap) {
    StatusView *t = &g.status;
    const TelSeries *s = t->sel_name[0] ? find_series(snap, t->sel_group, t->sel_name) : NULL;
    if (!s) s = find_series(snap, TEL_INPUT, "input to frame");
    if (!s) s = find_series(snap, TEL_APP, "frame");
    for (u32 i = 0; !s && i < snap->series_count; i++)
        if (snap->series[i].kind == TEL_LATENCY) s = &snap->series[i];
    if (!s && snap->series_count) s = &snap->series[0];
    return s;
}

static void series_chart(const TelSeries *s, RectF box) {
    FontMetrics m = fm(F_UI);
    char a[24], b[24], c[24], d[24];
    const char *stats;
    if (s->kind == TEL_LATENCY) {
        format_ms(a, sizeof a, s->count ? s->sum / (f64)s->count : 0);
        format_ms(b, sizeof b, tel_percentile(s, 0.5));
        format_ms(c, sizeof c, tel_percentile(s, 0.95));
        format_ms(d, sizeof d, s->max);
        stats = fmt("%llu samples   average %s   median %s   p95 %s   max %s",
                    (unsigned long long)s->count, a, b, c, d);
    } else if (s->kind == TEL_COUNTER) {
        format_series(a, sizeof a, s, s->sum);
        stats = fmt("total %s in %llu changes", a, (unsigned long long)s->count);
    } else {
        format_series(a, sizeof a, s, s->last);
        format_series(b, sizeof b, s, s->min);
        format_series(c, sizeof c, s, s->max);
        stats =
            fmt("now %s   min %s   max %s   %llu samples", a, b, c, (unsigned long long)s->count);
    }
    text_at(F_UI, CS(fmt("%s \xc2\xb7 %s", tel_group_name((TelGroup)s->group), s->name)), box.x,
            box.y, T.text, box.w * 0.45f);
    text_right(F_UI, stats, box.x + box.w, box.y, T.dim);

    // The last samples on the left; for a latency, how they spread on the right.
    f32 top = box.y + m.line_height + px(6), h = box.h - (top - box.y);
    bool histogram = s->kind == TEL_LATENCY;
    f32 gap = px(10), plot_w = histogram ? floorf((box.w - gap) * 0.62f) : box.w;
    RectF plot = {box.x, top, plot_w, h};
    draw_box(plot, color_alpha(T.bg, 0.6f), px(4), MAX(1, px(1)), T.border);
    f32 peak = 0;
    for (u32 i = 0; i < s->recent_count; i++) peak = MAX(peak, s->recent[i]);
    f32 full = peak > 0 ? peak * 1.1f : 1;
    f32 inner = plot.h - px(8), base = plot.y + plot.h - px(4);
    f32 bar_w = (plot.w - px(8)) / (f32)TEL_RECENT;
    f32 x0 = plot.x + px(4) + (f32)(TEL_RECENT - s->recent_count) * bar_w;
    f32 p95 = histogram ? (f32)tel_percentile(s, 0.95) : 0;
    for (u32 i = 0; i < s->recent_count; i++) {
        f32 bx = floorf(x0 + (f32)i * bar_w), bw = MAX(1, floorf(x0 + (f32)(i + 1) * bar_w) - bx);
        f32 bh = MAX(1, roundf(inner * CLAMP(s->recent[i] / full, 0, 1)));
        draw_rect((RectF){bx, base - bh, bw, bh},
                  histogram && s->recent[i] > p95 ? T.yellow : T.accent);
    }
    char label[48];
    format_series(label, sizeof label, s, full);
    draw_text(F_UI, CS(label), plot.x + px(6), plot.y + px(3), T.dim);
    text_right(F_UI, fmt("last %u", s->recent_count), plot.x + plot.w - px(6), plot.y + px(3),
               T.dim);
    if (!histogram) return;

    RectF hist = {plot.x + plot.w + gap, top, box.w - plot_w - gap, h};
    draw_box(hist, color_alpha(T.bg, 0.6f), px(4), MAX(1, px(1)), T.border);
    u32 lo = TEL_BUCKETS, hi = 0, most = 0;
    for (u32 i = 0; i < TEL_BUCKETS; i++) {
        if (!s->buckets[i]) continue;
        lo = MIN(lo, i), hi = MAX(hi, i), most = MAX(most, s->buckets[i]);
    }
    if (!most) return;
    f32 label_h = m.line_height + px(2);
    f32 hb = hist.y + hist.h - px(4) - label_h, hh = hb - hist.y - px(6);
    u32 n = hi - lo + 1;
    f32 w = (hist.w - px(8)) / (f32)n;
    for (u32 i = 0; i < n; i++) {
        u32 v = s->buckets[lo + i];
        if (!v) continue;
        f32 bx = floorf(hist.x + px(4) + (f32)i * w);
        f32 bw = MAX(1, floorf(hist.x + px(4) + (f32)(i + 1) * w) - bx - (w > 3 ? 1 : 0));
        f32 bh = MAX(1, roundf(hh * (f32)v / (f32)most));
        draw_rect((RectF){bx, hb - bh, bw, bh}, color_alpha(T.syn_type, 0.9f));
    }
    format_ms(a, sizeof a, s->min);
    format_ms(b, sizeof b, s->max);
    draw_text(F_UI, CS(a), hist.x + px(6), hb + px(2), T.dim);
    text_right(F_UI, b, hist.x + hist.w - px(6), hb + px(2), T.dim);
}

static void page_off(RectF body, const char *what, const char *key) {
    f32 line = fm(F_UI).line_height;
    draw_text(F_UI, CS(fmt("%s are off.", what)), body.x, body.y, T.text);
    draw_text(F_UI, CS(fmt("Turn them on in settings.json:  \"telemetry\": { \"%s\": true }", key)),
              body.x, body.y + line * 1.5f, T.dim);
    draw_text(F_UI, S("Nothing is sent anywhere: it stays in memory, and on disk for reports."),
              body.x, body.y + line * 2.7f, T.dim);
}

static void metrics_page(const TelSnapshot *snap, RectF body) {
    StatusView *t = &g.status;
    FontMetrics m = fm(F_UI);
    if (!snap->metrics) {
        page_off(body, "Metrics", "metrics");
        return;
    }
    if (!snap->series_count) {
        draw_text(F_UI, S("Nothing measured yet."), body.x, body.y, T.dim);
        return;
    }
    const TelSeries *chosen = chosen_series(snap);
    f32 chart_h = MIN(px(170), body.h * 0.45f);
    if (chosen) series_chart(chosen, (RectF){body.x, body.y, body.w, chart_h});

    // The table: a header, then one row per series under the name of its group.
    f32 y = body.y + chart_h + px(12), row_h = m.line_height + px(4);
    f32 cols[6] = {body.w * 0.40f, body.w * 0.49f, body.w * 0.60f,
                   body.w * 0.71f, body.w * 0.82f, body.w * 0.93f};
    static const char *const heads[] = {"count", "average", "median", "p95", "max"};
    draw_text(F_UI, S("series"), body.x, y, T.dim);
    for (u32 i = 0; i < ARRAY_LEN(heads); i++)
        text_right(F_UI, heads[i], body.x + cols[i + 1], y, T.dim);
    y += row_h;
    draw_rect((RectF){body.x, y - px(2), body.w, MAX(1, px(1))}, T.border);
    RectF list = {body.x, y, body.w, body.y + body.h - y};

    // Rows: a group header is the series' index with the top bit set.
    u32 rows = 0;
    u32 *row = arena_alloc_n(g.frame, u32, 2 * (snap->series_count + 1));
    for (u32 i = 0; i < snap->series_count; i++) {
        if (i == 0 || snap->series[i].group != snap->series[i - 1].group)
            row[rows++] = 0x80000000u | i;
        row[rows++] = i;
    }
    ui_scroll(list, (f32)rows * row_h, &t->scroll);
    clip_push(list);
    for (u32 k = 0; k < rows; k++) {
        f32 ry = list.y + (f32)k * row_h - t->scroll;
        if (ry + row_h < list.y || ry > list.y + list.h) continue;
        u32 i = row[k] & 0x7fffffffu;
        const TelSeries *s = &snap->series[i];
        if (row[k] & 0x80000000u) {
            draw_text(F_UI, CS(tel_group_name((TelGroup)s->group)), list.x, ry + px(2), T.accent);
            continue;
        }
        RectF hit = {list.x, ry, list.w, row_h};
        bool on = s == chosen;
        if (on || ui_hover(hit)) draw_box(hit, on ? T.sel : T.hover, px(3), 0, T.sel);
        if (ui_click(hit)) {
            t->sel_group = s->group;
            memcpy(t->sel_name, s->name, sizeof t->sel_name);
        }
        f32 ty = ry + px(2);
        text_at(F_UI, CS(s->name), list.x + px(12), ty, T.text, cols[0] - px(12));
        char v[5][24];
        snprintf(v[0], sizeof v[0], "%llu", (unsigned long long)s->count);
        if (s->kind == TEL_LATENCY) {
            format_ms(v[1], sizeof v[1], s->count ? s->sum / (f64)s->count : 0);
            format_ms(v[2], sizeof v[2], tel_percentile(s, 0.5));
            format_ms(v[3], sizeof v[3], tel_percentile(s, 0.95));
            format_ms(v[4], sizeof v[4], s->max);
        } else {
            // A counter's total and a gauge's latest value, where a latency has its average.
            format_series(v[1], sizeof v[1], s, s->kind == TEL_COUNTER ? s->sum : s->last);
            v[2][0] = v[3][0] = 0;
            format_series(v[4], sizeof v[4], s, s->max);
        }
        for (u32 c = 0; c < 5; c++) text_right(F_UI, v[c], list.x + cols[c + 1], ty, T.text);
        // Its recent samples, in a line of small bars.
        f32 sx = list.x + cols[5] + px(6), sw = list.w - cols[5] - px(6);
        u32 n = MIN(s->recent_count, 40u);
        f32 peak = 0;
        for (u32 j = s->recent_count - n; j < s->recent_count; j++) peak = MAX(peak, s->recent[j]);
        f32 bw = sw / 40, base = ry + row_h - px(3), bh_full = row_h - px(6);
        for (u32 j = 0; j < n && peak > 0; j++) {
            f32 val = s->recent[s->recent_count - n + j];
            f32 bh = MAX(1, roundf(bh_full * val / peak));
            draw_rect(
                (RectF){floorf(sx + (f32)(40 - n + j) * bw), base - bh, MAX(1, floorf(bw)), bh},
                color_alpha(T.accent, 0.8f));
        }
    }
    clip_pop();
    ui_scrollbar(list, (f32)rows * row_h, t->scroll);
}

static void events_page(const TelSnapshot *snap, RectF body) {
    StatusView *t = &g.status;
    if (!snap->diagnostics && !snap->event_count) {
        page_off(body, "Diagnostics", "diagnostics");
        return;
    }
    f32 row_h = fm(F_UI).line_height + px(4);
    RectF list = body;
    if (snap->events_dropped) {
        draw_text(F_UI,
                  CS(fmt("%llu older events were pushed out of the log",
                         (unsigned long long)snap->events_dropped)),
                  body.x, body.y, T.dim);
        list.y += row_h;
        list.h -= row_h;
    }
    if (!snap->event_count) {
        draw_text(F_UI, S("Nothing logged yet."), list.x, list.y, T.dim);
        return;
    }
    f32 time_w = ceilf(text_w(F_UI, S("00:00:00"))) + px(12);
    f32 level_w = ceilf(text_w(F_UI, S("error"))) + px(12);
    f32 group_w = ceilf(text_w(F_UI, S("github"))) + px(12);
    ui_scroll(list, (f32)snap->event_count * row_h, &t->scroll);
    clip_push(list);
    // Newest first.
    for (u32 k = 0; k < snap->event_count; k++) {
        f32 y = list.y + (f32)k * row_h - t->scroll + px(2), x = list.x;
        if (y + row_h < list.y || y > list.y + list.h) continue;
        const TelEvent *e = &snap->events[snap->event_count - 1 - k];
        char clock[16];
        format_clock(clock, sizeof clock, e->time, false);
        draw_text(F_UI, CS(clock), x, y, T.dim);
        x += time_w;
        draw_text(F_UI, CS(tel_level_name((TelLevel)e->level)), x, y, level_color(e->level));
        x += level_w;
        draw_text(F_UI, CS(tel_group_name((TelGroup)e->group)), x, y, T.dim);
        x += group_w;
        text_at(F_UI, CS(e->text), x, y, e->level == TEL_INFO ? T.text : level_color(e->level),
                list.x + list.w - x);
    }
    clip_pop();
    ui_scrollbar(list, (f32)snap->event_count * row_h, t->scroll);
}

// A file Rev wrote for the person: its path goes to the clipboard, and the file to their
// editor when one is set.
static void hand_over(const char *path, const char *what) {
    clipboard_set(CS(path));
    if (g.settings.editor[0]) {
        open_in_editor(path, 1);
        ui_toast("%s opened in your editor; its path is on the clipboard", what);
    } else {
        ui_toast("%s: its path is on the clipboard", what);
    }
}

// The reports of the diagnostics folder, read at most once a second: the panel that lists and
// counts them is laid out at every event.
static struct {
    TelReport items[TEL_KEEP_REPORTS];
    u32 count;
    u64 read_ns;
} g_reports;

static u32 reports_now(const TelReport **items) {
    u64 now = os_now_ns();
    if (!g_reports.read_ns || now - g_reports.read_ns >= 1000000000ull) {
        g_reports.count =
            tel_diag_reports(diagnostics_dir(), g_reports.items, ARRAY_LEN(g_reports.items));
        g_reports.read_ns = now;
    }
    if (items) *items = g_reports.items;
    return g_reports.count;
}

static void reports_page(const TelSnapshot *snap, RectF body) {
    StatusView *t = &g.status;
    if (!snap->diagnostics) {
        page_off(body, "Diagnostics", "diagnostics");
        return;
    }
    const char *dir = diagnostics_dir();
    f32 row_h = fm(F_UI).line_height + px(4), y = body.y;
    text_at(F_UI, CS(fmt("In %s; the newest %d are kept.", dir, TEL_KEEP_REPORTS)), body.x, y,
            T.dim, body.w);
    y += row_h * 1.4f;
    for (u32 i = 0; i < t->previous_count; i++) {
        const TelReport *p = &t->previous[i];
        char when[32];
        format_clock(when, sizeof when, p->time, true);
        text_at(F_UI,
                CS(fmt("The session of %s (process %d) did not end cleanly%s.", when, p->pid,
                       p->kind == TEL_REPORT_CRASH ? ": it crashed" : "")),
                body.x, y, T.yellow, body.w);
        y += row_h;
    }
    if (t->previous_count) y += row_h * 0.4f;
    const TelReport *reports;
    u32 n = reports_now(&reports);
    if (!n) {
        draw_text(F_UI, S("No crash or hang reports."), body.x, y, T.dim);
        return;
    }
    RectF list = {body.x, y, body.w, body.y + body.h - y};
    ui_scroll(list, (f32)n * row_h, &t->scroll);
    clip_push(list);
    for (u32 k = 0; k < n; k++) {
        const TelReport *rep = &reports[k];
        RectF hit = {list.x, list.y + (f32)k * row_h - t->scroll, list.w, row_h};
        if (hit.y + row_h < list.y || hit.y > list.y + list.h) continue;
        if (ui_hover(hit)) draw_box(hit, T.hover, px(3), 0, T.hover);
        char when[32];
        format_clock(when, sizeof when, rep->time, true);
        f32 ty = hit.y + px(2);
        bool crash = rep->kind == TEL_REPORT_CRASH;
        draw_text(F_UI, crash ? S("crash") : S("hang"), list.x + px(4), ty,
                  crash ? T.red : T.yellow);
        draw_text(F_UI, CS(when), list.x + px(64), ty, T.text);
        const char *name = strrchr(rep->path, '/');
        text_at(F_UI, CS(name ? name + 1 : rep->path), list.x + px(224), ty, T.dim,
                list.w - px(224));
        if (ui_click(hit)) {
            set_tel_open(false);
            hand_over(rep->path, crash ? "The crash report" : "The hang report");
            break;
        }
    }
    clip_pop();
    ui_scrollbar(list, (f32)n * row_h, t->scroll);
}

static void export_snapshot(void) {
    Arena *arena = arena_new(0);
    Str json = tel_snapshot_encode(arena, tel_snapshot(arena));
    const char *dir = store_path("telemetry");
    char stamp[32];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
    const char *path = fmt("%s/telemetry-%s.json", dir, stamp);
    if (!os_make_dir(dir) || !os_write_file(path, json)) {
        ui_toast("Telemetry: cannot write %s", path);
    } else {
        set_tel_open(false);
        hand_over(path, "The telemetry file");
    }
    arena_free(arena);
}

static void clear_all(void) {
    StatusView *t = &g.status;
    tel_reset();
    t->sel_name[0] = 0;
    t->scroll = 0;
    t->seen_uptime = t->problem_uptime = 0;
    t->unseen = 0;
    t->input_p95 = 0;
    ui_toast("Telemetry cleared");
}

static void tel_panel(void) {
    StatusView *t = &g.status;
    FontMetrics m = fm(F_UI);
    TelSnapshot *snap = tel_snapshot(g.frame);
    f32 pad = px(12);
    f32 bar_y = (f32)g.h - status_bar_h();
    f32 w = MIN(px(820), (f32)g.w - px(16));
    f32 h = MIN(px(600), bar_y - px(16));
    t->tel_rect = panel_rect(w, h);
    f32 x = t->tel_rect.x, y = t->tel_rect.y;
    panel_ground(t->tel_rect);
    clip_push(t->tel_rect);

    // Title, what is on, and the two buttons.
    f32 cy = y + pad, right = x + w - pad;
    draw_text(F_UI, S("Telemetry"), x + pad, cy, T.text);
    bool clear = header_button("Clear", &right, cy);
    right -= px(6);
    bool export = header_button("Export", &right, cy);
    right -= px(10);
    char since[16];
    format_clock(since, sizeof since, snap->started, false);
    text_right(F_UI,
               fmt("metrics %s \xc2\xb7 diagnostics %s \xc2\xb7 since %s \xc2\xb7 stays on this "
                   "machine",
                   snap->metrics ? "on" : "off", snap->diagnostics ? "on" : "off", since),
               right, cy, T.dim);
    cy += m.line_height + px(12);
    if (clear || export) {
        if (clear)
            clear_all();
        else
            export_snapshot();
        clip_pop();
        return;
    }

    // The pages, as tabs.
    u32 counts[PAGE_COUNT] = {snap->series_count, snap->event_count, 0};
    if (snap->diagnostics) counts[PAGE_REPORTS] = reports_now(NULL);
    static const char *const names[PAGE_COUNT] = {"Metrics", "Events", "Reports"};
    f32 tx = x + pad;
    for (u32 i = 0; i < PAGE_COUNT; i++) {
        Str s = CS(fmt("%s %u", names[i], counts[i]));
        f32 tw = ceilf(text_w(F_UI, s)) + px(16);
        RectF tab = {tx, cy - px(4), tw, m.line_height + px(10)};
        bool on = t->page == i;
        draw_text(F_UI, s, tx + px(8), cy, on ? T.text : T.dim);
        if (on) draw_rect((RectF){tab.x, tab.y + tab.h - px(2), tab.w, px(2)}, T.accent);
        if (ui_click(tab)) {
            t->page = (u8)i;
            t->scroll = 0;
        }
        tx += tw + px(4);
    }
    cy += m.line_height + px(6);
    draw_rect((RectF){x + pad, cy, w - 2 * pad, MAX(1, px(1))}, T.border);
    cy += px(10);

    RectF body = {x + pad, cy, w - 2 * pad, y + h - pad - cy};
    if (t->page == PAGE_METRICS)
        metrics_page(snap, body);
    else if (t->page == PAGE_EVENTS)
        events_page(snap, body);
    else
        reports_page(snap, body);
    t->checked_generation = tel_generation();
    clip_pop();
}

// --- the panel that is open -------------------------------------------------------------------

bool status_covers(f32 x, f32 y) {
    const StatusView *t = &g.status;
    return (t->perf_open && rect_contains(t->perf_rect, x, y)) ||
           (t->tel_open && rect_contains(t->tel_rect, x, y));
}

void status_panels(void) {
    StatusView *t = &g.status;
    if (!t->perf_open && !t->tel_open) {
        t->perf_rect = t->tel_rect = (RectF){0};
        return;
    }
    if (!status_bar_h()) {
        t->perf_open = t->tel_open = false;
        return;
    }
    if (!g.painting && ui_key_any_focus(KEY_ESCAPE, 0)) {
        t->perf_open = t->tel_open = false;
        return;
    }
    if (t->perf_open)
        perf_panel();
    else
        tel_panel();
    if (g.painting) return;
    bool pressed = g.ev.kind == EV_MOUSE_DOWN, wheel = g.ev.kind == EV_SCROLL;
    if (!pressed && !wheel) return;
    if (status_covers(g.ev.x, g.ev.y)) {
        ui_use(); // what is under the panel does not hear it
        return;
    }
    if (!pressed) return;
    // A click on its meter toggles it; anywhere else closes the panel and goes on.
    for (int i = 0; i < 3; i++)
        if (rect_contains(t->pills[i], g.ev.x, g.ev.y)) return;
    t->perf_open = t->tel_open = false;
}
