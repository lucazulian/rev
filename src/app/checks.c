// checks: the Checks section of a pull request: the checks of its head, as they are now, and
// the log of the one chosen.
#include "app/app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

const Check *item_checks(const Item *it, u32 *count) {
    *count = 0;
    if (!it->d) return NULL;
    if (it->checks) {
        *count = it->checks->count;
        return it->checks->checks;
    }
    *count = it->d->check_count;
    return it->d->checks;
}

bool item_checks_pending(const Item *it) {
    u32 n;
    const Check *checks = item_checks(it, &n);
    for (u32 i = 0; i < n; i++)
        if (checks[i].state == CK_PENDING) return true;
    return false;
}

// GitHub tells of a check that ends with no notification: while one runs they are asked for
// often, and otherwise now and then, for one that starts later.
#define CHECKS_SOON 10
#define CHECKS_LATER 60

i64 item_checks_due(const Item *it) {
    const ItemData *d = it->d;
    if (!d || it->kind != IT_PULL || !d->head_sha.len) return 0;
    if (d->state == ST_MERGED || d->state == ST_CLOSED) return 0;
    return MAX(d->fetched, it->checks_asked) +
           (item_checks_pending(it) ? CHECKS_SOON : CHECKS_LATER);
}

// --- the log of a job
// ---------------------------------------------------------------------------------

// A line is drawn up to here: a log may hold one of megabytes.
#define LOG_LINE_MAX 2000

// One log is kept: that of the check last shown, in any tab.
typedef struct CheckLog {
    char key[200]; // the repository and the job
    Arena *arena;  // of the text and its lines
    Str text;
    Str *lines;
    u32 count;
    u32 widest;      // the longest line drawn, in bytes
    u32 first_error; // the line the view opens at
    bool place;      // the view has not been put there yet
    bool loading, truncated;
    char error[200];
    u64 request;
} CheckLog;
static CheckLog g_log;

void checks_open(Item *it, Page *p, u64 check) {
    if (!p) {
        nav_item(it->owner, it->repo, it->number, it->kind, SEC_CHECKS, true);
        p = page_cur();
    }
    p->section = SEC_CHECKS;
    p->check = check;
    p->log_scroll = p->log_scroll_x = 0;
    // A log already kept is put at its first error again, as one just fetched is.
    g_log.place = true;
}

typedef struct LogJob {
    u64 request;
    char owner[64], repo[104];
    u64 job;
    Arena *arena;
    Str text;
    bool truncated;
    char token[HOST_MAX_TOKEN + 1]; // of the account connected when the log was asked for
    char error[200];
} LogJob;

static void log_split(CheckLog *l) {
    u32 n = 1;
    for (usize i = 0; i < l->text.len; i++)
        if (l->text.ptr[i] == '\n') n++;
    l->lines = arena_alloc_n(l->arena, Str, n);
    l->count = l->widest = 0;
    l->first_error = UINT32_MAX;
    usize start = 0;
    for (usize i = 0; i <= l->text.len; i++) {
        if (i < l->text.len && l->text.ptr[i] != '\n') continue;
        if (i == l->text.len && start == i) break;
        Str line = str_sub(l->text, start, i);
        if (l->first_error == UINT32_MAX && str_starts_with(line, S("Error: ")))
            l->first_error = l->count;
        // Cut between two characters, not inside one.
        usize shown = MIN(line.len, (usize)LOG_LINE_MAX);
        while (shown < line.len && shown && ((u8)line.ptr[shown] & 0xc0) == 0x80) shown--;
        line.len = shown;
        l->widest = MAX(l->widest, (u32)line.len);
        l->lines[l->count++] = line;
        start = i + 1;
    }
}

static void log_done(void *arg) {
    LogJob *j = arg;
    if (g.jobs) g.jobs--;
    g.dirty = true;
    if (j->request != g_log.request) {
        arena_free(j->arena);
        free(j);
        return;
    }
    g_log.loading = false;
    g_log.arena = j->arena;
    g_log.text = j->text;
    g_log.truncated = j->truncated;
    snprintf(g_log.error, sizeof g_log.error, "%s", j->error);
    log_split(&g_log);
    g_log.place = true;
    free(j);
}

static void log_run(void *arg) {
    LogJob *j = arg;
    j->arena = arena_new(MB(1));
    HostClient c = gh_client(j->arena, j->token, j->owner, j->repo);
    Str raw, error = S("");
    if (hosting_fetch_job_log(j->arena, &c, j->job, &raw, &j->truncated, &error))
        j->text = hosting_log_clean(j->arena, raw);
    else
        copy_str(j->error, sizeof j->error, error.len ? error : S("no answer"));
    pool_post_main(g.pool, log_done, j);
}

static void log_fetch(const Item *it, u64 job, const char *key) {
    if (g_log.arena) arena_free(g_log.arena);
    u64 request = g_log.request + 1;
    g_log = (CheckLog){.request = request, .loading = true};
    snprintf(g_log.key, sizeof g_log.key, "%s", key);
    LogJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->request = request;
    j->job = job;
    snprintf(j->owner, sizeof j->owner, "%s", it->owner);
    snprintf(j->repo, sizeof j->repo, "%s", it->repo);
    snprintf(j->token, sizeof j->token, "%s", g.token);
    g.jobs++;
    pool_submit_named(g.pool, "Log", log_run, j);
}

// --- the section
// --------------------------------------------------------------------------------------

static Icon check_icon(u8 state, Color *c) {
    *c = state == CK_PASSED ? T.green : state == CK_FAILED ? T.red : T.yellow;
    if (state == CK_SKIPPED) *c = T.dim;
    return state == CK_PASSED    ? IC_CHECK
           : state == CK_FAILED  ? IC_X
           : state == CK_PENDING ? IC_CLOCK
                                 : IC_DOT;
}

static const char *span(i64 seconds) {
    if (seconds < 0) seconds = 0;
    if (seconds < 60) return fmt("%llds", (long long)seconds);
    if (seconds < 3600)
        return fmt("%lldm %02llds", (long long)seconds / 60, (long long)seconds % 60);
    return fmt("%lldh %02lldm", (long long)seconds / 3600, (long long)seconds / 60 % 60);
}

// How long a check ran, or has been running; empty when it has not started.
static const char *check_span(const Check *c) {
    if (!c->started) return "";
    if (c->state == CK_PENDING) return span((i64)time(NULL) - c->started);
    return c->completed >= c->started ? span(c->completed - c->started) : "";
}

static const char *check_sentence(const Check *c) {
    const char *took = check_span(c);
    if (c->state == CK_PENDING) return *took ? fmt("Running for %s", took) : "Waiting to start";
    const char *word = c->state == CK_PASSED   ? "Passed"
                       : c->state == CK_FAILED ? "Failed"
                                               : "Skipped";
    const char *s = *took ? fmt("%s in %s", word, took) : word;
    return c->completed ? fmt("%s \xc2\xb7 %s ago", s, time_ago(c->completed)) : s;
}

// The list at the left. True when another check was chosen.
static bool checks_list(Page *p, RectF r, const Check *checks, u32 n, u32 cur) {
    f32 row = px(34);
    u32 chosen = cur;
    if (ui_key('j', 0) || ui_key(KEY_DOWN, 0)) chosen = MIN(cur + 1, n - 1);
    if (ui_key('k', 0) || ui_key(KEY_UP, 0)) chosen = cur ? cur - 1 : 0;
    if (chosen != cur) {
        f32 cy = (f32)chosen * row;
        if (cy < p->check_scroll) p->check_scroll = cy;
        if (cy + row > p->check_scroll + r.h - px(16)) p->check_scroll = cy + row - r.h + px(16);
    }
    f32 content_h = row * (f32)n + px(20);
    ui_scroll(r, content_h, &p->check_scroll);
    clip_push(r);
    f32 y = r.y + px(10) - p->check_scroll;
    for (u32 i = 0; i < n; i++, y += row) {
        const Check *c = &checks[i];
        RectF rr = {r.x + px(10), y, r.w - px(20), row - px(4)};
        if (ui_click(rr)) chosen = i;
        if (!clip_visible(y, row)) continue;
        if (i == cur)
            draw_box(rr, T.sel, px(8), px(1), T.accent);
        else if (ui_hover(rr))
            draw_box(rr, T.hover, px(8), 0, T.hover);
        Color ic;
        Icon icon = check_icon(c->state, &ic);
        draw_icon(icon, rr.x + px(10), rr.y + px(8), px(14), ic);
        const char *took = check_span(c);
        f32 tw = *took ? text_w(F_SMALL, CS(took)) + px(10) : 0;
        draw_text(F_UI, text_fit(F_UI, c->name, rr.w - px(44) - tw), rr.x + px(32), rr.y + px(6),
                  T.text);
        if (*took) draw_text(F_SMALL, CS(took), rr.x + rr.w - tw, rr.y + px(8), T.dim);
    }
    ui_scrollbar(r, content_h, p->check_scroll);
    clip_pop();
    if (chosen == cur) return false;
    p->check = checks[chosen].id;
    p->log_scroll = p->log_scroll_x = 0;
    return true;
}

static void log_lines(Page *p, RectF r) {
    CheckLog *l = &g_log;
    f32 lh = fm(F_MONO).line_height, cw = text_w(F_MONO, S("M"));
    f32 gutter = cw * (f32)strlen(fmt("%u", l->count)) + px(24);
    f32 content_h = lh * (f32)l->count + px(24);
    RectF code = {r.x + gutter, r.y, r.w - gutter, r.h};
    f32 content_w = cw * (f32)l->widest + px(24);
    if (l->place) {
        // A job that failed says why at its first error; another is read from its start.
        l->place = false;
        p->log_scroll =
            l->first_error == UINT32_MAX ? 0 : MAX(0, (f32)l->first_error * lh - r.h / 3);
    }
    if (ui_key('d', MOD_CTRL)) p->log_scroll += r.h / 2;
    if (ui_key('u', MOD_CTRL)) p->log_scroll -= r.h / 2;
    ui_scroll_x(code, content_w, &p->log_scroll_x);
    ui_scroll(r, content_h, &p->log_scroll);
    u32 first = (u32)(p->log_scroll / lh);
    f32 y = r.y + px(8) - p->log_scroll + (f32)first * lh;
    for (u32 i = first; i < l->count && y < r.y + r.h; i++, y += lh) {
        Str line = l->lines[i];
        Color c = str_starts_with(line, S("Error: "))     ? T.red
                  : str_starts_with(line, S("Warning: ")) ? T.yellow
                                                          : T.text;
        clip_push(code);
        draw_text(F_MONO, line, code.x - p->log_scroll_x, y, c);
        clip_pop();
        const char *number = fmt("%u", i + 1);
        draw_text(F_MONO, CS(number), code.x - px(12) - text_w(F_MONO, CS(number)), y, T.faint);
    }
    ui_scrollbar(r, content_h, p->log_scroll);
    ui_scrollbar_x(code, content_w, p->log_scroll_x);
}

// The pane at the right: what the chosen check is doing, and its log when there is one.
static void check_pane(Page *p, const Item *it, RectF r, const Check *c) {
    f32 x = r.x + px(20), y = r.y + px(14);
    const char *key = fmt("%s/%s/%llu", it->owner, it->repo, (unsigned long long)c->id);
    bool readable = c->has_log && c->state != CK_PENDING;
    if (readable && strcmp(key, g_log.key) != 0) log_fetch(it, c->id, key);
    bool failed = readable && !g_log.loading && g_log.error[0];
    bool shown = readable && !g_log.loading && !failed;

    f32 bx = r.x + r.w - px(16);
    if (c->url.len) {
        bx -= ui_button_w("Open on GitHub", 0, 0);
        f32 t = bx;
        if (ui_button(&t, y - px(2), "Open on GitHub", 0, 0, BTN_GHOST))
            open_url(str_cstr(g.frame, c->url));
        bx -= px(6);
    }
    if (shown && g_log.count) {
        bx -= ui_button_w("Copy log", 0, 0);
        f32 t = bx;
        if (ui_button(&t, y - px(2), "Copy log", 0, 0, BTN_GHOST))
            ui_toast(clipboard_set(g_log.text) ? "Copied the log" : "The log could not be copied");
    }
    Color ic;
    Icon icon = check_icon(c->state, &ic);
    draw_icon(icon, x, y + px(2), px(16), ic);
    draw_text_bold(F_UI, text_fit_bold(F_UI, c->name, bx - x - px(40)), x + px(26), y, T.text);
    y += px(24);
    draw_text(F_SMALL, CS(check_sentence(c)), x + px(26), y, T.dim);
    y += px(26);
    draw_rect((RectF){r.x, y, r.w, MAX(1, px(1))}, T.border);
    RectF body = {r.x, y + 1, r.w, r.y + r.h - y - 1};

    const char *why = NULL;
    if (!c->has_log)
        why = "This check is not a job of GitHub Actions: its log is on its own page.";
    else if (c->state == CK_PENDING)
        why = "GitHub gives the log of a job once the job has ended.";
    else if (g_log.loading)
        why = "Fetching the log\xe2\x80\xa6";
    else if (g_log.error[0])
        why = fmt("Could not fetch the log: %s", g_log.error);
    else if (!g_log.count)
        why = "The log is empty.";
    if (why) {
        text_wrap(F_UI, CS(why), body.x + px(24), body.y + px(20), body.w - px(48),
                  failed ? T.red : T.dim);
        f32 tx = body.x + px(24);
        // Forgetting the log asks for it again at the next pass.
        if (failed && ui_button(&tx, body.y + px(76), "Try again", 0, 0, BTN_PLAIN))
            g_log.key[0] = 0;
        return;
    }
    if (g_log.truncated) {
        draw_text(F_SMALL, S("The log is long: this is its end."), body.x + px(24), body.y + px(6),
                  T.yellow);
        body.y += px(26);
        body.h -= px(26);
    }
    clip_push(body);
    log_lines(p, body);
    clip_pop();
}

void checks_section(Page *p, Item *it, RectF r) {
    u32 n;
    const Check *checks = item_checks(it, &n);
    if (it->checks_error[0]) {
        draw_text(F_SMALL,
                  text_fit(F_SMALL, CS(fmt("Could not ask the checks again: %s", it->checks_error)),
                           r.w - px(48)),
                  r.x + px(24), r.y + px(8), T.red);
        r.y += px(26);
        r.h -= px(26);
    }
    if (!n) {
        draw_text(F_UI, S("No checks on the last commit."), r.x + px(24), r.y + px(24), T.dim);
        return;
    }
    u32 cur = 0;
    for (u32 i = 0; i < n; i++)
        if (p->check && checks[i].id == p->check) cur = i;
    f32 list_w = CLAMP(r.w * 0.3f, px(220), px(360));
    RectF list = {r.x, r.y, list_w, r.h};
    if (checks_list(p, list, checks, n, cur)) return;
    draw_rect((RectF){r.x + list_w, r.y, MAX(1, px(1)), r.h}, T.border);
    check_pane(p, it, (RectF){r.x + list_w + 1, r.y, r.w - list_w - 1, r.h}, &checks[cur]);
}
