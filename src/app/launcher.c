// launcher: what floats over the pages (the launcher, the Go to menu, the sync panel, the base
// chooser), the screen that connects to GitHub, and the settings page.
#include "app/app.h"

#include "version.h"

#include <math.h>

#include "base/fuzzy.h"
#include "platform/os.h"
#include "workspace/git.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

static void overlay_close(void) {
    g.overlay = OV_NONE;
    g.focus = 0;
    g.dirty = true;
}

// A panel over a dimmed page. A click outside closes it.
static bool panel_begin(RectF r, bool dim) {
    if (dim) draw_rect((RectF){0, 0, (f32)g.w, (f32)g.h}, T.shadow);
    draw_box((RectF){r.x - px(1), r.y + px(3), r.w + px(2), r.h + px(4)},
             color_alpha(T.shadow, 0.5f), px(12), 0, T.shadow);
    draw_box(r, T.raised, px(10), px(1), T.border);
    if (ui_key_any_focus(KEY_ESCAPE, 0)) {
        overlay_close();
        return false;
    }
    if (g.ev.kind == EV_MOUSE_DOWN && !rect_contains(r, g.ev.x, g.ev.y)) {
        ui_use();
        overlay_close();
        return false;
    }
    return true;
}

// --- the launcher
// ---------------------------------------------------------------------------------

typedef enum LaunchKind {
    LA_INBOX,
    LA_SETTINGS,
    LA_OPEN_FOLDER,
    LA_REFRESH,
    LA_SYNC,
    LA_ABOUT,
    LA_CONFIG, // number: CFG_*
    LA_REPO,
    LA_ITEM,
    LA_LOCAL,
} LaunchKind;

typedef struct LaunchEntry {
    LaunchKind kind;
    Icon icon;
    const char *label, *detail;
    char owner[64], repo[104];
    u32 number;
    bool is_issue, typed;
    const char *path;
    i32 score;
} LaunchEntry;

static void launch(const LaunchEntry *e) {
    overlay_close();
    switch (e->kind) {
    case LA_INBOX:
        g.tab = 0;
        break;
    case LA_SETTINGS:
        nav_settings(SET_GENERAL);
        break;
    case LA_OPEN_FOLDER:
        window_open_dialog(g.window, true, NULL);
        break;
    case LA_REFRESH:
        sync_now();
        break;
    case LA_ABOUT:
        about_open();
        break;
    case LA_CONFIG:
        config_open(e->number);
        break;
    case LA_SYNC:
        g.overlay = OV_SYNC;
        break;
    case LA_REPO:
        nav_repo(e->owner, e->repo, RS_HOME, true);
        break;
    case LA_ITEM:
        nav_item(e->owner, e->repo, e->number, e->is_issue ? IT_ISSUE : IT_PULL, SEC_DISCUSSION,
                 true);
        break;
    case LA_LOCAL:
        nav_local(e->path, LS_REVIEW, true);
        break;
    }
}

static Icon hit_icon(const HistoryHit *h) {
    if (h->kind == IT_ISSUE) return h->state == ST_CLOSED ? IC_ISSUE_CLOSED : IC_ISSUE;
    return h->state == ST_MERGED   ? IC_MERGED
           : h->state == ST_CLOSED ? IC_PULL_CLOSED
           : h->state == ST_DRAFT  ? IC_DRAFT
                                   : IC_PULL;
}

static const char *expand_home(Str path) {
    if (path.len && path.ptr[0] == '~') {
        const char *home = getenv("HOME");
        return fmt("%s%.*s", home ? home : "", (int)path.len - 1, path.ptr + 1);
    }
    return str_cstr(g.frame, path);
}

void launcher_overlay(void) {
    f32 w = MIN(px(580), (f32)g.w - px(40));
    LaunchEntry entries[40];
    u32 n = 0;
    Str q = str_trim(te_str(&g.launcher));

    // What was typed, read as an address.
    if (q.len) {
        LaunchEntry e = {0};
        if (q.ptr[0] == '/' || q.ptr[0] == '~' || q.ptr[0] == '.') {
            e.kind = LA_LOCAL;
            e.icon = IC_FOLDER;
            e.path = expand_home(q);
            e.label = fmt("Review %s", e.path);
            e.detail = "Local repository";
            entries[n++] = e;
        } else if (gh_parse_ref(q, e.owner, sizeof e.owner, e.repo, sizeof e.repo, &e.number,
                                &e.is_issue, &e.typed)) {
            if (e.number) {
                e.kind = LA_ITEM;
                e.icon = e.is_issue ? IC_ISSUE : IC_PULL;
                e.label = fmt("%s/%s #%u", e.owner, e.repo, e.number);
                e.detail =
                    e.typed ? (e.is_issue ? "Issue" : "Pull request") : "Pull request or issue";
                // Seen before: its title says which it is.
                const HistoryHit *h = history_find(e.owner, e.repo, e.number);
                if (h && h->title[0]) {
                    e.label = fmt("%s/%s #%u  %s", e.owner, e.repo, e.number, h->title);
                    e.is_issue = h->kind == IT_ISSUE;
                    e.icon = hit_icon(h);
                }
            } else {
                e.kind = LA_REPO;
                e.icon = IC_REPO;
                e.label = fmt("%s/%s", e.owner, e.repo);
                e.detail = "Repository";
            }
            entries[n++] = e;
        }
    }
    // The pull requests and issues seen before, or found on GitHub, by any of their words.
    if (q.len) {
        HistoryHit hits[12];
        u32 hn = history_search(q, hits, ARRAY_LEN(hits));
        for (u32 i = 0; i < hn && n < ARRAY_LEN(entries); i++) {
            const HistoryHit *h = &hits[i];
            if (n && entries[0].kind == LA_ITEM && entries[0].number == h->number &&
                !strcasecmp(entries[0].owner, h->owner) && !strcasecmp(entries[0].repo, h->repo))
                continue;
            LaunchEntry e = {.kind = LA_ITEM,
                             .icon = hit_icon(h),
                             .number = h->number,
                             .is_issue = h->kind == IT_ISSUE,
                             .label = h->title[0] ? fmt("%s", h->title) : fmt("#%u", h->number)};
            copy_str(e.owner, sizeof e.owner, CS(h->owner));
            copy_str(e.repo, sizeof e.repo, CS(h->repo));
            e.detail =
                fmt("%s/%s #%u%s%s", h->owner, h->repo, h->number,
                    h->reviewed ? " \xc2\xb7 reviewed" : "", h->remote ? " \xc2\xb7 GitHub" : "");
            entries[n++] = e;
        }
    }
    static const struct {
        LaunchKind kind;
        Icon icon;
        const char *label, *detail;
        u32 number;
    } actions[] = {
        {LA_INBOX, IC_INBOX, "Inbox", "Action", 0},
        {LA_OPEN_FOLDER, IC_FOLDER, "Open local repository\xe2\x80\xa6", "Action", 0},
        {LA_SETTINGS, IC_SETTINGS, "Settings page", "Action", 0},
        {LA_CONFIG, IC_SETTINGS, "Open Settings", "settings.json", CFG_SETTINGS},
        {LA_CONFIG, IC_SETTINGS, "Open Default Settings", "Action", CFG_DEFAULT_SETTINGS},
        {LA_CONFIG, IC_SETTINGS, "Open Keymap", "keymap.json", CFG_KEYMAP},
        {LA_CONFIG, IC_SETTINGS, "Open Default Keymap", "Action", CFG_DEFAULT_KEYMAP},
        {LA_REFRESH, IC_REFRESH, "Refresh", "Action", 0},
        {LA_SYNC, IC_CLOUD, "Sync status", "Action", 0},
        {LA_ABOUT, IC_SETTINGS, "About Rev", "Action", 0},
    };
    u32 first_scored = n;
    for (u32 i = 0; i < ARRAY_LEN(actions) && n < ARRAY_LEN(entries); i++) {
        i32 score = 0;
        if (q.len && !fuzzy_match(q, CS(actions[i].label), &score, NULL)) continue;
        entries[n++] = (LaunchEntry){.kind = actions[i].kind,
                                     .icon = actions[i].icon,
                                     .label = actions[i].label,
                                     .detail = actions[i].detail,
                                     .number = actions[i].number,
                                     .score = score};
    }
    for (u32 i = 0; i < g.settings.recent_count && n < ARRAY_LEN(entries); i++) {
        const char *recent = g.settings.recent[i];
        i32 score = 0;
        if (q.len && !fuzzy_match(q, CS(recent), &score, NULL)) continue;
        LaunchEntry e = {.label = recent, .score = score - (i32)i};
        if (recent[0] == '/') {
            e.kind = LA_LOCAL;
            e.icon = IC_FOLDER;
            e.path = recent;
            e.detail = "Recent local repository";
        } else {
            e.kind = LA_REPO;
            e.icon = IC_REPO;
            e.detail = "Recent repository";
            const char *slash = strchr(recent, '/');
            if (!slash) continue;
            copy_str(e.owner, sizeof e.owner, (Str){recent, (usize)(slash - recent)});
            snprintf(e.repo, sizeof e.repo, "%s", slash + 1);
        }
        entries[n++] = e;
    }
    // The best matches first, when something was typed.
    if (q.len)
        for (u32 i = first_scored + 1; i < n; i++)
            for (u32 k = i; k > first_scored && entries[k].score > entries[k - 1].score; k--) {
                LaunchEntry tmp = entries[k];
                entries[k] = entries[k - 1];
                entries[k - 1] = tmp;
            }

    f32 row = px(34), field_h = px(40);
    // As many rows as the window has room for.
    u32 room = (u32)MAX(((f32)g.h - px(90) - field_h - px(60)) / row, 1);
    n = MIN(n, room);
    f32 h = field_h + px(16) + row * (f32)MAX(n, 1) + px(8);
    RectF r = {((f32)g.w - w) / 2, px(90), w, h};
    if (!panel_begin(r, true)) return;
    if (g.launcher_cursor >= n) g.launcher_cursor = n ? n - 1 : 0;
    if (ui_key_any_focus(KEY_DOWN, 0) || ui_key_any_focus('n', MOD_CTRL))
        g.launcher_cursor = n ? (g.launcher_cursor + 1) % n : 0;
    if (ui_key_any_focus(KEY_UP, 0) || ui_key_any_focus('p', MOD_CTRL))
        g.launcher_cursor = n ? (g.launcher_cursor + n - 1) % n : 0;
    if (ui_key_any_focus('t', MOD_CMD)) {
        overlay_close();
        return;
    }
    u64 id = ui_id("launcher", 0);
    if (g.focus != id) ui_focus(id);
    usize before = g.launcher.buf.len;
    bool enter = te_field(&g.launcher, id, (RectF){r.x + px(8), r.y + px(8), w - px(16), field_h},
                          "Search pull requests by title, author or branch, paste a link, type "
                          "owner/repo or a path",
                          false);
    if (history_searching() && q.len)
        draw_text(F_SMALL, S("Searching\xe2\x80\xa6"),
                  r.x + w - px(18) - text_w(F_SMALL, S("Searching\xe2\x80\xa6")),
                  r.y + px(8) + (field_h - fm(F_SMALL).line_height) / 2, T.faint);
    if (g.launcher.buf.len != before) g.launcher_cursor = 0;
    f32 y = r.y + field_h + px(16);
    if (!n) draw_text(F_UI, S("Nothing matches"), r.x + px(16), y + px(8), T.faint);
    for (u32 i = 0; i < n; i++) {
        RectF rr = {r.x + px(6), y, w - px(12), row};
        if (ui_hover(rr) && g.ev.kind == EV_MOUSE_MOVE) g.launcher_cursor = i;
        if (i == g.launcher_cursor) draw_box(rr, T.sel, px(6), 0, T.sel);
        draw_icon(entries[i].icon, rr.x + px(10), rr.y + px(9), px(16), T.dim);
        f32 dw = text_w(F_SMALL, CS(entries[i].detail));
        draw_text(F_UI, text_fit(F_UI, CS(entries[i].label), rr.w - dw - px(60)), rr.x + px(36),
                  rr.y + (row - fm(F_UI).line_height) / 2, T.text);
        draw_text(F_SMALL, CS(entries[i].detail), rr.x + rr.w - dw - px(10),
                  rr.y + (row - fm(F_SMALL).line_height) / 2, T.faint);
        if (ui_click(rr)) {
            launch(&entries[i]);
            return;
        }
        y += row;
    }
    if (enter && n) launch(&entries[g.launcher_cursor]);
}

// --- the Go to menu
// ------------------------------------------------------------------------------------

typedef struct GotoEntry {
    const char *label;
    u32 key;
    u8 section;
    Icon icon;
} GotoEntry;

void goto_overlay(void) {
    Page *p = page_cur();
    if (!p) {
        overlay_close();
        return;
    }
    static const GotoEntry repo_entries[] = {{"Home", 'h', RS_HOME, IC_REPO},
                                             {"Files", 'f', RS_FILES, IC_FILE},
                                             {"Commits", 'c', RS_COMMITS, IC_COMMIT},
                                             {"Pull requests", 'p', RS_PULLS, IC_PULL},
                                             {"Issues", 'i', RS_ISSUES, IC_ISSUE}};
    static const GotoEntry local_entries[] = {{"Review", 'r', LS_REVIEW, IC_DIFF},
                                              {"Files", 'f', LS_FILES, IC_FILE},
                                              {"Commits", 'c', LS_COMMITS, IC_COMMIT},
                                              {"Discussion", 'd', LS_DISCUSSION, IC_COMMENT}};
    bool local = p->kind == PG_LOCAL;
    const GotoEntry *entries = local ? local_entries : repo_entries;
    u32 n = local ? ARRAY_LEN(local_entries) : ARRAY_LEN(repo_entries);
    f32 row = px(32), w = px(240);
    RectF r = {px(16), px(38) + px(44), w, row * (f32)n + px(44)};
    if (!panel_begin(r, false)) return;
    draw_text(F_SMALL, g.goto_new_tab ? S("GO TO, IN A NEW TAB") : S("GO TO"), r.x + px(14),
              r.y + px(10), T.faint);
    {
        bool saved = g.hints;
        g.hints = true;
        ui_hint(r.x + w - px(30), r.y + px(8), 'g', 0);
        g.hints = saved;
    }
    if (ui_key_any_focus('g', 0)) g.goto_new_tab = !g.goto_new_tab;
    f32 y = r.y + px(34);
    for (u32 i = 0; i < n; i++) {
        RectF rr = {r.x + px(6), y, w - px(12), row};
        bool hover = ui_hover(rr);
        if (hover) draw_box(rr, T.hover, px(6), 0, T.hover);
        draw_icon(entries[i].icon, rr.x + px(8), rr.y + px(8), px(16), T.dim);
        draw_text(F_UI, CS(entries[i].label), rr.x + px(34),
                  rr.y + (row - fm(F_UI).line_height) / 2, T.text);
        bool saved = g.hints;
        g.hints = true;
        ui_hint(rr.x + rr.w - px(28), rr.y + px(7), entries[i].key, 0);
        g.hints = saved;
        bool new_tab = g.goto_new_tab;
        bool hit = ui_click(rr);
        if (hit && nav_new_tab_click()) new_tab = true;
        if (!hit) hit = ui_key_any_focus(entries[i].key, 0);
        if (hit) {
            overlay_close();
            if (local) {
                // One tab per worktree: a section of it is shown in the tab it has.
                p->section = entries[i].section;
            } else if (p->kind == PG_REPO && !new_tab) {
                p->section = entries[i].section;
            } else {
                nav_repo(p->owner, p->repo, entries[i].section, new_tab);
            }
            return;
        }
        y += row;
    }
}

// --- sync: the cloud at the bottom right, and its panel
// -----------------------------------------------------

static u32 outbox_failed(void) {
    u32 n = 0;
    for (usize i = 0; i < g.outbox.len; i++)
        if (g.outbox.items[i]->failed) n++;
    return n;
}

void sync_indicator(RectF r) {
    bool hover = ui_hover(r);
    u32 failed = outbox_failed();
    Color c = failed || g.sync_error[0] ? T.red : (g.outbox.len || g.jobs) ? T.accent : T.dim;
    const char *tip = failed   ? "Some changes could not be sent"
                      : g.jobs ? "Syncing"
                               : "Sync status";
    if (r.h < px(30)) {
        // In the status bar: a small box, with what waits to be sent beside the cloud.
        draw_box(r, hover ? T.hover : T.raised, px(5), px(1), T.border);
        f32 size = px(14), ty = r.y + (r.h - fm(F_SMALL).line_height) / 2;
        draw_icon(IC_CLOUD, r.x + px(6), r.y + (r.h - size) / 2, size, c);
        if (g.outbox.len)
            draw_text(F_SMALL, CS(fmt("%u", (u32)g.outbox.len)), r.x + px(6) + size + px(4), ty,
                      failed ? T.red : T.accent);
        if (hover) {
            ui_tip(r, tip);
            g.tip_y = r.y - fm(F_SMALL).line_height - px(14);
        }
        if (ui_click(r)) g.overlay = OV_SYNC;
        return;
    }
    draw_box(r, hover ? T.hover : T.raised, r.h / 2, px(1), T.border);
    draw_icon(IC_CLOUD, r.x + px(8), r.y + px(8), px(18), c);
    if (g.outbox.len) {
        const char *num = fmt("%u", (u32)g.outbox.len);
        f32 nw = MAX(px(15), text_w(F_SMALL, CS(num)) + px(8));
        draw_box((RectF){r.x + r.w - nw + px(3), r.y - px(4), nw, px(15)},
                 failed ? T.red : T.accent, px(7.5f), 0, T.accent);
        draw_text_bold(F_SMALL, CS(num),
                       r.x + r.w - nw + px(3) + (nw - text_w(F_SMALL, CS(num))) / 2, r.y - px(4),
                       T.on_accent);
    }
    ui_tip(r, tip);
    if (ui_click(r)) g.overlay = OV_SYNC;
}

static const char *out_describe(const OutEntry *e) {
    const char *where = fmt("%s/%s #%u", e->owner, e->repo, e->number);
    switch (e->kind) {
    case OUT_COMMENT:
        return fmt("Comment on %s", where);
    case OUT_REPLY:
        return fmt("Reply on %s", where);
    case OUT_REVIEW:
        return fmt("%s on %s",
                   e->event == HOST_REVIEW_APPROVE           ? "Approval"
                   : e->event == HOST_REVIEW_REQUEST_CHANGES ? "Request for changes"
                                                             : "Review",
                   where);
    case OUT_MERGE:
        return fmt("Merge %s", where);
    case OUT_CLOSE:
        return fmt("Close %s", where);
    case OUT_REOPEN:
        return fmt("Reopen %s", where);
    case OUT_RESOLVE:
        return fmt("Resolve a thread on %s", where);
    case OUT_UNRESOLVE:
        return fmt("Unresolve a thread on %s", where);
    case OUT_DONE:
        return fmt("Mark %s as Done", where);
    case OUT_READY:
        return fmt("Mark %s as ready for review", where);
    case OUT_REACT:
    case OUT_UNREACT: {
        i32 k = react_from_name(CS(e->body));
        const char *what = k >= 0 ? react_emoji((u32)k) : "a reaction";
        return e->kind == OUT_REACT ? fmt("React with %s on %s", what, where)
                                    : fmt("Take back %s on %s", what, where);
    }
    case OUT_EDIT_COMMENT:
        return fmt("Edit %s on %s", e->event == CM_REVIEW ? "a review" : "a comment", where);
    case OUT_DELETE_COMMENT:
        return fmt("Delete a comment on %s", where);
    case OUT_EDIT_TITLE:
        return fmt("Change the title of %s", where);
    case OUT_EDIT_BODY:
        return fmt("Edit the description of %s", where);
    case OUT_LABEL:
        return fmt("Add the label %s to %s", e->body, where);
    case OUT_UNLABEL:
        return fmt("Remove the label %s from %s", e->body, where);
    case OUT_ASSIGN:
        return fmt("Assign %s to %s", e->body, where);
    case OUT_UNASSIGN:
        return fmt("Unassign %s from %s", e->body, where);
    case OUT_AUTO_MERGE:
        return fmt("Turn auto-merge on for %s", where);
    case OUT_NO_AUTO_MERGE:
        return fmt("Turn auto-merge off for %s", where);
    case OUT_UPDATE_BRANCH:
        return fmt("Update the branch of %s", where);
    case OUT_CREATE_PULL:
        return fmt("Create a pull request in %s/%s from %s", e->owner, e->repo, e->head);
    }
    return where;
}

enum { SYNC_ROWS = 8 };

void sync_overlay(void) {
    f32 w = px(400), row = px(46);
    u32 n = (u32)g.outbox.len;
    f32 h = px(150) + (n ? row * (f32)MIN(n, SYNC_ROWS) : px(30)) + (g.sync_error[0] ? px(40) : 0) +
            (n > SYNC_ROWS ? px(24) : 0);
    // Above the cloud that opens it: at the left over the status bar, or at the bottom right
    // when the bar is hidden.
    f32 bar = status_bar_h();
    RectF r = {(f32)g.w - w - px(12), (f32)g.h - h - px(56), w, h};
    if (bar > 0) r.x = px(8), r.y = (f32)g.h - bar - h - px(6);
    if (!panel_begin(r, false)) return;
    f32 x = r.x + px(16), y = r.y + px(14);
    draw_text(F_SMALL, S("FROM GITHUB"), x, y, T.faint);
    y += px(22);
    Page *p = page_cur();
    const char *what = "Inbox";
    i64 when = g.last_sync_ok;
    if (p && p->kind == PG_ITEM) {
        Item *it = item_find(p->owner, p->repo, p->number);
        what = fmt("%s/%s #%u", p->owner, p->repo, p->number);
        when = it && it->d ? it->d->fetched : 0;
    } else if (p && p->kind == PG_REPO) {
        what = fmt("%s/%s", p->owner, p->repo);
    } else if (p && p->kind == PG_LOCAL) {
        what = "Local repository (nothing is fetched)";
        when = 0;
    }
    draw_text(F_UI, text_fit(F_UI, CS(what), w - px(140)), x, y, T.text);
    const char *state = g.syncing || g.jobs ? "Fetching\xe2\x80\xa6"
                        : when              ? fmt("Fetched %s ago", time_ago(when))
                                            : "";
    if (when && g.now - when < 60 && !g.jobs) state = "Fetched just now";
    draw_text(F_SMALL, CS(state), x, y + px(20), T.dim);
    f32 bx = r.x + w - ui_button_w("Refresh", 0, 0) - px(14);
    if (ui_button(&bx, y - px(2), "Refresh", 0, 0, BTN_PLAIN)) sync_now();
    y += px(46);
    if (g.sync_error[0]) {
        text_wrap(
            F_SMALL,
            CS(fmt("Last refresh failed: %s. What was fetched before is kept.", g.sync_error)), x,
            y, w - px(32), T.red);
        y += px(40);
    }
    draw_rect((RectF){r.x, y, w, MAX(1, px(1))}, T.border);
    y += px(12);
    draw_text(F_SMALL, S("TO GITHUB"), x, y, T.faint);
    y += px(22);
    if (!n) draw_text(F_UI, S("Everything is sent."), x, y, T.dim);
    // Those that failed first, so that each can be tried again or discarded however many
    // wait; then the others, in the order they are sent.
    OutEntry *listed[SYNC_ROWS];
    u32 shown = 0;
    for (u32 failed = 1; failed-- > 0 || shown == 0;) {
        for (u32 i = 0; i < n && shown < SYNC_ROWS; i++)
            if (g.outbox.items[i]->failed == (failed != 0)) listed[shown++] = g.outbox.items[i];
        if (!failed) break;
    }
    for (u32 i = 0; i < shown; i++) {
        OutEntry *e = listed[i];
        RectF rr = {r.x + px(6), y, w - px(12), row - px(2)};
        bool hover = ui_hover(rr);
        if (hover) draw_box(rr, T.hover, px(6), 0, T.hover);
        f32 right = rr.x + rr.w - px(6);
        bool mine = out_is_mine(e);
        if (e->failed) {
            f32 dx = right - ui_button_w("Discard", 0, 0);
            f32 rx = dx - ui_button_w("Retry", 0, 0) - px(6);
            f32 t = rx;
            if (ui_button(&t, rr.y + px(9), "Retry", 0, 0, BTN_PLAIN)) {
                outbox_retry(e);
                return;
            }
            t = dx;
            if (ui_button(&t, rr.y + px(9), "Discard", 0, 0, BTN_DANGER)) {
                outbox_discard(e);
                return;
            }
            right = rx - px(8);
        } else if (!mine && !e->sending) {
            f32 dx = right - ui_button_w("Discard", 0, 0);
            f32 t = dx;
            if (ui_button(&t, rr.y + px(9), "Discard", 0, 0, BTN_DANGER)) {
                outbox_discard(e);
                return;
            }
            right = dx - px(8);
        }
        draw_text(F_UI, text_fit(F_UI, CS(out_describe(e)), right - x), x, rr.y + px(4), T.text);
        const char *st = e->failed    ? fmt("Failed: %s", e->error)
                         : e->sending ? "Sending\xe2\x80\xa6"
                         : !mine ? fmt("Made as %s: only sent when they are connected", e->login)
                         : out_held_by(e) ? "Waiting for the one before it"
                         : e->error[0]    ? fmt("Will try again: %s", e->error)
                                          : "Waiting";
        draw_text(F_SMALL, text_fit(F_SMALL, CS(st), right - x), x, rr.y + px(23),
                  e->failed ? T.red : T.dim);
        if (e->failed) ui_tip(rr, e->error);
        // A pull request still to be created has no page yet.
        if (e->number && ui_click(rr)) {
            overlay_close();
            nav_item(e->owner, e->repo, e->number, IT_PULL, SEC_DISCUSSION, false);
            return;
        }
        y += row;
    }
    if (n > shown)
        draw_text(F_SMALL, CS(fmt("and %u more, shown as these go", n - shown)), x, y + px(4),
                  T.faint);
}

// --- connecting to GitHub
// ----------------------------------------------------------------------------------

void connect_view(RectF r) {
    f32 w = px(460), x = r.x + (r.w - w) / 2, y = r.y + r.h * 0.2f;
    draw_logo(x, y - px(76), px(64));
    draw_text_bold(F_BIG, S(REV_NAME), x, y, T.text);
    y += px(34);
    y += text_wrap(F_UI,
                   S("Work through GitHub pull requests and issues: an inbox kept on this "
                     "computer, discussions, and diffs reviewed change by change."),
                   x, y, w, T.dim) +
         px(18);
    if (g.connecting) {
        draw_text(F_UI, S("Connecting to GitHub\xe2\x80\xa6"), x, y, T.text);
        return;
    }
    draw_text_bold(F_UI, S("Connect with the GitHub CLI"), x, y, T.text);
    y += px(22);
    y += text_wrap(F_SMALL, S("Run this in a terminal, then connect:"), x, y, w, T.dim) + px(4);
    RectF code = {x, y, w, px(30)};
    draw_box(code, T.code_bg, px(6), px(1), T.border);
    draw_text(F_MONO, S("gh auth login --hostname github.com --scopes repo,read:org"), x + px(10),
              y + px(6), T.text);
    y += px(40);
    f32 bx = x;
    if (ui_button(&bx, y, "Connect with GitHub CLI", 0, 0, BTN_PRIMARY)) {
        g.token[0] = 0;
        sync_connect();
    }
    y += px(50);
    draw_text_bold(F_UI, S("Use a personal access token"), x, y, T.text);
    y += px(22);
    y += text_wrap(F_SMALL,
                   S("A classic token with the scopes repo and read:org. Fine-grained tokens "
                     "cannot read notifications."),
                   x, y, w, T.dim) +
         px(6);
    u64 id = ui_id("token", 0);
    bool enter =
        te_field(&g.token_field, id, (RectF){x, y, w - px(96), px(30)}, "ghp_\xe2\x80\xa6", true);
    bx = x + w - px(88);
    if (ui_button(&bx, y + px(2), "Connect", 0, 0, BTN_PLAIN) || enter) {
        copy_str(g.token, sizeof g.token, str_trim(te_str(&g.token_field)));
        if (g.token[0]) sync_connect();
    }
    y += px(44);
    if (g.connect_error[0])
        text_wrap(F_UI, CS(fmt("Could not connect: %s", g.connect_error)), x, y, w, T.red);
}

// --- the base of a local review
// ------------------------------------------------------------------------------

static struct {
    char names[48][160];
    u32 count;
    char dir[1024];
} g_bases;

static void bases_load(const char *dir) {
    if (strcmp(g_bases.dir, dir) == 0 && g_bases.count) return;
    snprintf(g_bases.dir, sizeof g_bases.dir, "%s", dir);
    g_bases.count = 0;
    Arena *a = arena_new(KB(64));
    Str def = review_default_branch(a, dir);
    if (def.len) copy_str(g_bases.names[g_bases.count++], 160, def);
    snprintf(g_bases.names[g_bases.count++], 160, "HEAD");
    Str out, err;
    const char *args[] = {
        "for-each-ref", "--sort=-committerdate", "--count=40", "--format=%(refname:short)",
        "refs/heads",   "refs/remotes",          NULL};
    if (repo_git(a, dir, &out, &err, args)) {
        while (out.len && g_bases.count < ARRAY_LEN(g_bases.names)) {
            usize nl = str_find_char(out, '\n');
            Str name = str_trim(nl == STR_NPOS ? out : str_sub(out, 0, nl));
            out = nl == STR_NPOS ? S("") : str_sub(out, nl + 1, out.len);
            bool dup = !name.len || str_ends_with(name, S("/HEAD"));
            for (u32 i = 0; i < g_bases.count && !dup; i++)
                if (str_eq(name, CS(g_bases.names[i]))) dup = true;
            if (!dup) copy_str(g_bases.names[g_bases.count++], 160, name);
        }
    }
    arena_free(a);
}

void base_overlay(void) {
    Page *p = page_cur();
    if (!p || p->kind != PG_LOCAL) {
        overlay_close();
        return;
    }
    // Just opened: the branches made or fetched since the last time are listed.
    u64 id = ui_id("base", 0);
    if (g.focus != id) g_bases.dir[0] = 0;
    bases_load(p->path);
    Str q = str_trim(te_str(&g.launcher));
    const char *shown[50];
    u32 n = 0;
    for (u32 i = 0; i < g_bases.count; i++) {
        i32 score;
        if (q.len && !fuzzy_match(q, CS(g_bases.names[i]), &score, NULL)) continue;
        shown[n++] = g_bases.names[i];
    }
    bool typed = q.len > 0;
    for (u32 i = 0; i < n; i++)
        if (str_eq(q, CS(shown[i]))) typed = false;
    if (typed) shown[n++] = str_cstr(g.frame, q);
    f32 w = px(420), row = px(30), field_h = px(36);
    f32 h = field_h + px(20) + row * (f32)MAX(1, MIN(n, 14)) + px(8);
    RectF r = {((f32)g.w - w) / 2, px(110), w, h};
    if (!panel_begin(r, true)) return;
    if (g.launcher_cursor >= n) g.launcher_cursor = n ? n - 1 : 0;
    if (ui_key_any_focus(KEY_DOWN, 0)) g.launcher_cursor = n ? (g.launcher_cursor + 1) % n : 0;
    if (ui_key_any_focus(KEY_UP, 0)) g.launcher_cursor = n ? (g.launcher_cursor + n - 1) % n : 0;
    if (g.focus != id) ui_focus(id);
    bool enter = te_field(&g.launcher, id, (RectF){r.x + px(8), r.y + px(8), w - px(16), field_h},
                          "Compare with: a branch, a tag, a commit, or HEAD", false);
    f32 y = r.y + field_h + px(18);
    const char *chosen = NULL;
    for (u32 i = 0; i < n && i < 14; i++) {
        RectF rr = {r.x + px(6), y, w - px(12), row};
        if (ui_hover(rr) && g.ev.kind == EV_MOUSE_MOVE) g.launcher_cursor = i;
        if (i == g.launcher_cursor) draw_box(rr, T.sel, px(6), 0, T.sel);
        draw_icon(IC_BRANCH, rr.x + px(8), rr.y + px(7), px(16), T.dim);
        draw_text(F_UI, text_fit(F_UI, CS(shown[i]), rr.w - px(150)), rr.x + px(32),
                  rr.y + (row - fm(F_UI).line_height) / 2, T.text);
        const char *note = strcmp(shown[i], "HEAD") == 0 ? "uncommitted changes only" : "";
        draw_text(F_SMALL, CS(note), rr.x + rr.w - text_w(F_SMALL, CS(note)) - px(8),
                  rr.y + (row - fm(F_SMALL).line_height) / 2, T.faint);
        if (ui_click(rr)) chosen = shown[i];
        y += row;
    }
    if (enter && n) chosen = shown[g.launcher_cursor];
    if (chosen) {
        snprintf(p->base, sizeof p->base, "%s", chosen);
        if (p->dv) {
            dv_free(p->dv);
            p->dv = NULL;
        }
        overlay_close();
    }
}

// --- the About panel: the logo, the version and the commit it was built from

void about_version(char *out, usize cap) {
    snprintf(out, cap, "%s+%s.%s.%.12s%s", REV_VERSION, REV_CHANNEL, REV_COMMIT_NUMBER, REV_COMMIT,
             REV_MODIFIED ? ".modified" : "");
}

void about_open(void) {
    g.overlay = OV_ABOUT;
    g.about_button = 0;
    g.focus = 0;
}

static void centered(int font, Str s, f32 center, f32 y, Color c) {
    draw_text(font, s, roundf(center - text_w(font, s) / 2), y, c);
}

void about_overlay(void) {
    char version[160];
    about_version(version, sizeof version);
    f32 pad = px(16);
    f32 w = MAX(px(440), text_w(F_UI, S(REV_COMMIT)) + 3 * pad), h = px(300);
    w = MIN(w, (f32)g.w - pad);
    RectF r = {roundf(((f32)g.w - w) / 2), roundf(MAX((f32)g.h - h, 0) * 0.4f), w, h};
    if (!panel_begin(r, true)) return;

    int press = -1;
    if (ui_key_any_focus(KEY_TAB, 0) || ui_key_any_focus(KEY_LEFT, 0) ||
        ui_key_any_focus(KEY_RIGHT, 0))
        g.about_button = !g.about_button;
    if (ui_key_any_focus(KEY_ENTER, 0) || ui_key_any_focus(' ', 0)) press = g.about_button;
    if (ui_key_any_focus('c', MOD_CMD)) press = 1;

    f32 center = r.x + w / 2, y = r.y + px(24);
    draw_logo(center - px(28), y, px(56));
    y += px(68);
    centered(F_BIG, S(REV_NAME " " REV_VERSION), center, y, T.text);
    y += px(40);
    clip_push(r);
    centered(F_SMALL, S("Commit"), center, y, T.dim);
    y += px(20);
    centered(F_UI, S(REV_COMMIT), center, y, T.text);
    y += px(30);
    centered(F_SMALL, S("Version"), center, y, T.dim);
    y += px(20);
    centered(F_UI, CS(version), center, y, T.text);
    clip_pop();

    f32 gap = px(8), bw = (w - 2 * pad - gap) / 2, bh = px(30);
    for (int i = 0; i < 2; i++) {
        RectF b = {r.x + pad + (f32)i * (bw + gap), r.y + h - pad - bh, bw, bh};
        bool focused = g.about_button == i;
        draw_box(b, ui_hover(b) ? T.hover : T.panel, px(4), MAX(1, px(1)),
                 focused ? T.accent : T.border);
        centered(F_UI, i ? S("Copy") : S("OK"), b.x + bw / 2, b.y + (bh - fm(F_UI).line_height) / 2,
                 focused ? T.accent : T.text);
        if (ui_click(b)) press = i;
    }
    if (press == 1) {
        clipboard_set(CS(
            fmt("%s %s\nCommit: %s\nVersion: %s\n", REV_NAME, REV_VERSION, REV_COMMIT, version)));
        ui_toast("Version copied");
    }
    if (press >= 0) overlay_close();
}

// --- settings
// ---------------------------------------------------------------------------------------------------

// A text field over a fixed buffer: one TextEdit is shared by whichever has the keys.
static bool buf_field(const char *name, u64 salt, char *buf, usize cap, RectF r,
                      const char *placeholder) {
    u64 id = ui_id(name, salt);
    bool changed = false;
    if (g.focus == id) {
        if (g.fields_for != id) {
            te_set(&g.fields[0], CS(buf));
            g.fields_for = id;
        }
        te_field(&g.fields[0], id, r, placeholder, false);
        Str now = te_str(&g.fields[0]);
        if (!str_eq(now, CS(buf))) {
            copy_str(buf, cap, now);
            changed = true;
            // Longer than what is kept: the field shows what is kept, and is not found
            // changed again at every pass.
            if (!str_eq(now, CS(buf))) te_set(&g.fields[0], CS(buf));
        }
    } else {
        if (g.fields_for == id) g.fields_for = 0;
        draw_box(r, T.input, px(6), px(1), T.border);
        clip_push((RectF){r.x + px(4), r.y, r.w - px(8), r.h});
        f32 ty = r.y + (r.h - fm(F_UI).line_height) / 2;
        if (buf[0])
            draw_text(F_UI, CS(buf), r.x + px(8), ty, T.text);
        else if (placeholder)
            draw_text(F_UI, CS(placeholder), r.x + px(8), ty, T.faint);
        clip_pop();
        if (ui_click(r)) {
            ui_focus(id);
            te_set(&g.fields[0], CS(buf));
            g.fields_for = id;
        }
    }
    return changed;
}

static bool chip(f32 *x, f32 y, const char *label, bool on) {
    f32 w = text_w(F_SMALL, CS(label)) + px(16), h = px(22);
    RectF r = {*x, y, w, h};
    draw_box(r, on ? T.sel : (Color){0}, h / 2, px(1), on ? T.accent : T.border);
    draw_text(F_SMALL, CS(label), r.x + px(8), r.y + (h - fm(F_SMALL).line_height) / 2,
              on ? T.text : T.dim);
    *x += w + px(5);
    return ui_click(r);
}

static f32 setting_row(f32 x, f32 y, f32 w, const char *title, const char *detail, bool *value) {
    draw_text(F_UI, CS(title), x, y, T.text);
    f32 dh = detail ? text_wrap(F_SMALL, CS(detail), x, y + px(20), w - px(70), T.dim) : 0;
    bool changed = ui_switch(x + w - px(34), y + px(2), value);
    if (changed) settings_save();
    return px(24) + dh + px(14);
}

typedef struct CloneRow {
    char owner[64], repo[104], dir[1024];
    u64 kb;
} CloneRow;
static Array(CloneRow) g_clones;
static bool g_clones_loaded;

static u64 dir_kb(const char *path, int depth) {
    u64 total = 0;
    DIR *d = opendir(path);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char child[1400];
        snprintf(child, sizeof child, "%s/%s", path, e->d_name);
        struct stat st;
        if (lstat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 12) total += dir_kb(child, depth + 1);
        } else {
            total += (u64)st.st_blocks / 2;
        }
    }
    closedir(d);
    return total;
}

static void remove_tree(const char *path, int depth) {
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            char child[1400];
            snprintf(child, sizeof child, "%s/%s", path, e->d_name);
            struct stat st;
            if (lstat(child, &st) != 0) continue;
            if (S_ISDIR(st.st_mode) && depth < 64)
                remove_tree(child, depth + 1);
            else
                remove(child);
        }
        closedir(d);
    }
    remove(path);
}

static void clones_load(void) {
    array_clear(&g_clones);
    g_clones_loaded = true;
    char root[1024];
    snprintf(root, sizeof root, "%s/repos", g.data_dir);
    DIR *d = opendir(root);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char od[1200];
        snprintf(od, sizeof od, "%s/%s", root, e->d_name);
        DIR *d2 = opendir(od);
        if (!d2) continue;
        struct dirent *e2;
        while ((e2 = readdir(d2))) {
            usize len = strlen(e2->d_name);
            if (len < 5 || strcmp(e2->d_name + len - 4, ".git") != 0) continue;
            CloneRow row = {0};
            snprintf(row.owner, sizeof row.owner, "%s", e->d_name);
            copy_str(row.repo, sizeof row.repo, (Str){e2->d_name, len - 4});
            snprintf(row.dir, sizeof row.dir, "%s/%s", od, e2->d_name);
            row.kb = dir_kb(row.dir, 0);
            array_push(&g_clones, row);
        }
        closedir(d2);
    }
    closedir(d);
}

static f32 rule_editor(Group *gr, u32 gi, u32 ri, f32 x, f32 y, f32 w, bool *removed) {
    Rule *r = &gr->rules[ri];
    u64 salt = gi * 100 + ri;
    f32 fh = px(26), label_w = px(118);
    bool changed = false;
    RectF card = {x, y, w, px(150)};
    draw_box(card, T.panel, px(8), px(1), T.border);
    f32 cx = x + px(12), cy = y + px(10);
    draw_text(F_SMALL, CS(fmt("RULE %u", ri + 1)), cx, cy, T.faint);
    f32 del = x + w - ui_button_w("Remove", 0, 0) - px(4);
    if (ui_button(&del, cy - px(6), "Remove", 0, 0, BTN_GHOST)) {
        memmove(&gr->rules[ri], &gr->rules[ri + 1], (gr->rule_count - ri - 1) * sizeof(Rule));
        gr->rule_count--;
        settings_save();
        *removed = true;
        return 0;
    }
    cy += px(22);
    draw_text(F_UI, S("Repository"), cx, cy + px(4), T.dim);
    changed |= buf_field("rule-repos", salt, r->repos, sizeof r->repos,
                         (RectF){cx + label_w, cy, w - label_w - px(24), fh},
                         "any (owner/repo, owner/*, separated by commas)");
    cy += px(30);
    draw_text(F_UI, S("Author"), cx, cy + px(4), T.dim);
    changed |= buf_field("rule-authors", salt, r->authors, sizeof r->authors,
                         (RectF){cx + label_w, cy, px(220), fh}, "anyone");
    f32 tx = cx + label_w + px(236);
    draw_text(F_UI, S("Type"), tx, cy + px(4), T.dim);
    tx += px(40);
    static const char *const types[] = {"Any", "Pull requests", "Issues"};
    for (u8 t = 0; t < 3; t++)
        if (chip(&tx, cy + px(2), types[t], r->type == t)) r->type = t, changed = true;
    cy += px(30);
    static const char *const pings[] = {"Mention", "Review request", "Team"};
    static const u8 bits[] = {PING_MENTION, PING_REVIEW, PING_TEAM};
    draw_text(F_UI, S("Item \xe2\x86\x92 Ping"), cx, cy + px(3), T.dim);
    tx = cx + label_w;
    for (u32 b = 0; b < 3; b++)
        if (chip(&tx, cy, pings[b], r->item_ping & bits[b]))
            r->item_ping ^= bits[b], changed = true;
    tx += px(18);
    draw_text(F_UI, S("New activity \xe2\x86\x92 Ping"), tx, cy + px(3), T.dim);
    tx += px(138);
    for (u32 b = 0; b < 3; b++)
        if (chip(&tx, cy, pings[b], r->new_ping & bits[b])) r->new_ping ^= bits[b], changed = true;
    if (changed) settings_save();
    return card.h + px(8);
}

void settings_view(Page *p, RectF r) {
    static const char *const sections[] = {"General", "Inbox", "Notifications", "Storage", "About"};
    f32 nav_w = px(190);
    draw_rect((RectF){r.x, r.y, nav_w, r.h}, T.panel);
    draw_rect((RectF){r.x + nav_w, r.y, MAX(1, px(1)), r.h}, T.border);
    f32 y = r.y + px(16);
    draw_text_bold(F_BIG, S("Settings"), r.x + px(16), y, T.text);
    y += px(40);
    for (u32 i = 0; i < ARRAY_LEN(sections); i++) {
        RectF rr = {r.x + px(8), y, nav_w - px(16), px(30)};
        bool active = g.settings_section == i;
        if (active)
            draw_box(rr, T.sel, px(6), 0, T.sel);
        else if (ui_hover(rr))
            draw_box(rr, T.hover, px(6), 0, T.hover);
        draw_text(F_UI, CS(sections[i]), rr.x + px(10), rr.y + px(6), active ? T.text : T.dim);
        if (ui_click(rr)) {
            g.settings_section = i;
            g.focus = 0;
            g_clones_loaded = false;
            p->scroll = 0;
        }
        y += px(32);
    }
    RectF body = {r.x + nav_w + 1, r.y, r.w - nav_w - 1, r.h};
    f32 w = MIN(px(720), body.w - px(64));
    f32 x = body.x + px(32);
    clip_push(body);
    ui_scroll(body, p->scroll2, &p->scroll);
    y = body.y + px(24) - p->scroll;
    f32 top = y;
    Settings *s = &g.settings;
    draw_text_bold(F_BIG, CS(sections[g.settings_section]), x, y, T.text);
    y += px(40);
    switch (g.settings_section) {
    case SET_GENERAL: {
        draw_text(F_UI, S("Editor"), x, y, T.text);
        y += px(22);
        y += text_wrap(F_SMALL,
                       S("The command that opens a file at a line, for Cmd Shift Click on a "
                         "line of a local review. {file} and {line} are replaced."),
                       x, y, w, T.dim) +
             px(6);
        if (buf_field("editor", 0, s->editor, sizeof s->editor, (RectF){x, y, w, px(30)},
                      "code -g {file}:{line}"))
            settings_save();
        y += px(52);
        draw_text(F_UI, S("Appearance"), x, y, T.text);
        y += px(26);
        static const char *const themes[] = {"System", "Dark", "Light"};
        f32 tx = x;
        for (u8 t = 0; t < 3; t++)
            if (chip(&tx, y, themes[t], s->theme == t)) {
                s->theme = t;
                settings_save();
                apply_theme();
            }
        y += px(50);
        y += setting_row(x, y, w, "Download Claude Agent",
                         "When claude-agent-acp is not in the PATH, the agent's panel downloads "
                         "it from its releases on GitHub, checked against their SHA-256.",
                         &s->download_agents);
        y += setting_row(x, y, w, "Status bar",
                         "The bar at the bottom: the time of the frames, the processor and the "
                         "memory Rev uses. A click on a meter opens the performance panel.",
                         &s->status_bar);
        y += setting_row(x, y, w, "Menu bar icon",
                         "On macOS, an icon in the system's menu bar while Rev runs, with the "
                         "count of the inbox and a menu to open it, refresh it and open its "
                         "first items.",
                         &s->menu_bar_icon);
        draw_text(F_UI, S("GitHub account"), x, y, T.text);
        y += px(22);
        draw_text(F_SMALL, CS(fmt("Connected as %s", g.login)), x, y, T.dim);
        f32 bx = x + px(260);
        if (ui_button(&bx, y - px(6), "Disconnect", 0, 0, BTN_DANGER)) {
            g.connected = false;
            g.token[0] = 0;
            token_save();
            te_set(&g.token_field, S(""));
            clip_pop();
            return;
        }
        y += px(40);
        break;
    }
    case SET_INBOX: {
        y += setting_row(x, y, w, "My own pull requests",
                         "Open pull requests you wrote are added to the inbox, and come back "
                         "when something happens on them.",
                         &s->own_pulls);
        y += setting_row(x, y, w, "My own issues", "The same for the issues you opened.",
                         &s->own_issues);
        y += px(10);
        draw_text_bold(F_UI, S("Groups and rules"), x, y, T.text);
        y += px(22);
        y += text_wrap(F_SMALL,
                       S("Each item is in one group. Rules are checked from the top; the first "
                         "that matches wins, so put specific rules above broad ones. All the "
                         "conditions of a rule must match; a condition with several values "
                         "matches any one of them. What matches no rule goes to the last group."),
                       x, y, w, T.dim) +
             px(14);
        for (u32 gi = 0; gi < s->group_count; gi++) {
            Group *gr = &s->groups[gi];
            bool fallback = gi + 1 == s->group_count;
            draw_rect((RectF){x, y, w, MAX(1, px(1))}, T.border);
            y += px(14);
            if (buf_field("group-name", gi, gr->name, sizeof gr->name,
                          (RectF){x, y, px(230), px(28)}, "Group name"))
                settings_save();
            f32 sx = x + px(250);
            draw_text(F_UI, S("Notify"), sx, y + px(5), T.dim);
            if (ui_switch(sx + px(48), y + px(5), &gr->notify)) settings_save();
            sx += px(100);
            draw_text(F_UI, S("Count"), sx, y + px(5), T.dim);
            if (ui_switch(sx + px(46), y + px(5), &gr->count)) settings_save();
            f32 bx = x + w;
            if (!fallback) {
                bx -= ui_button_w("Delete", 0, 0);
                f32 t = bx;
                if (ui_button(&t, y + px(1), "Delete", 0, 0, BTN_GHOST)) {
                    memmove(&s->groups[gi], &s->groups[gi + 1],
                            (s->group_count - gi - 1) * sizeof(Group));
                    s->group_count--;
                    settings_save();
                    clip_pop();
                    return;
                }
                if (gi > 0) {
                    bx -= ui_button_w("Move up", 0, 0) + px(4);
                    t = bx;
                    if (ui_button(&t, y + px(1), "Move up", 0, 0, BTN_GHOST)) {
                        Group tmp = s->groups[gi];
                        s->groups[gi] = s->groups[gi - 1];
                        s->groups[gi - 1] = tmp;
                        settings_save();
                        g.focus = 0;
                        clip_pop();
                        return;
                    }
                }
            }
            y += px(40);
            if (fallback) {
                draw_text(F_SMALL, S("Everything that matches no rule above."), x, y, T.faint);
                y += px(30);
                continue;
            }
            for (u32 ri = 0; ri < gr->rule_count; ri++) {
                bool removed = false;
                y += rule_editor(gr, gi, ri, x, y, w, &removed);
                // The rules after it moved up: they are laid out again at the next pass.
                if (removed) {
                    clip_pop();
                    return;
                }
            }
            f32 ax = x;
            if (gr->rule_count < MAX_RULES && ui_button(&ax, y, "Add rule", 0, 0, BTN_PLAIN)) {
                gr->rules[gr->rule_count++] = (Rule){0};
                settings_save();
            }
            y += px(42);
        }
        f32 ax = x;
        if (s->group_count < MAX_GROUPS && ui_button(&ax, y, "Add group", 0, 0, BTN_PLAIN)) {
            // Above the fallback.
            s->groups[s->group_count] = s->groups[s->group_count - 1];
            s->groups[s->group_count - 1] = (Group){.name = "New group", .count = true};
            s->group_count++;
            settings_save();
        }
        y += px(50);
        break;
    }
    case SET_NOTIFICATIONS:
        y += setting_row(x, y, w, "System notifications",
                         "Shown when new activity arrives in a group whose Notify switch is "
                         "on (Settings > Inbox), while Rev is in the background. The system "
                         "must allow them too. Review requests from your agent are announced "
                         "the same way.",
                         &s->notifications);
        y += text_wrap(F_SMALL,
                       S("What reaches the inbox is decided by GitHub: in your notification "
                         "settings, \"on GitHub\" must be among the places you are notified, "
                         "and a repository you manage is best watched with All Activity."),
                       x, y, w, T.dim);
        break;
    case SET_STORAGE: {
        if (!g_clones_loaded) clones_load();
        y += text_wrap(F_SMALL,
                       S("Rev keeps a copy of each repository it shows diffs of. Removing one "
                         "does not touch your own checkout; it is cloned again when needed, "
                         "and what you marked as reviewed in it may be forgotten."),
                       x, y, w, T.dim) +
             px(14);
        if (!g_clones.len) draw_text(F_UI, S("No repository is kept yet."), x, y, T.faint);
        for (usize i = 0; i < g_clones.len; i++) {
            CloneRow *c = &g_clones.items[i];
            draw_icon(IC_REPO, x, y + px(5), px(16), T.dim);
            draw_text(F_UI, CS(fmt("%s/%s", c->owner, c->repo)), x + px(24), y + px(4), T.text);
            const char *size = c->kb >= 1024 ? fmt("%.1f MB", (double)c->kb / 1024.0)
                                             : fmt("%llu KB", (unsigned long long)c->kb);
            draw_text(F_SMALL, CS(size), x + w - px(190), y + px(6), T.dim);
            f32 bx = x + w - ui_button_w("Remove", 0, 0);
            if (ui_button(&bx, y, "Remove", 0, 0, BTN_DANGER)) {
                if (sync_cloning(c->owner, c->repo)) {
                    ui_toast("This repository is being fetched; try again in a moment");
                } else {
                    remove_tree(c->dir, 0);
                    if (os_file_info(c->dir).exists)
                        ui_toast("%s/%s could not be removed whole: some of it is still in %s",
                                 c->owner, c->repo, c->dir);
                    g_clones_loaded = false;
                    g.repo_generation++;
                }
                break;
            }
            y += px(36);
        }
        break;
    }
    case SET_ABOUT: {
        draw_logo(x, y, px(48));
        {
            char version[160];
            about_version(version, sizeof version);
            draw_text_bold(F_UI, S(REV_NAME " " REV_VERSION), x + px(62), y + px(4), T.text);
            draw_text(F_SMALL, CS(version), x + px(62), y + px(26), T.dim);
            f32 ax = x + w - ui_button_w("About Rev", 0, 0);
            if (ui_button(&ax, y + px(8), "About Rev", 0, 0, BTN_PLAIN)) about_open();
        }
        y += px(64);
        y += text_wrap(F_SMALL,
                       S("A desktop application for working through GitHub pull requests, "
                         "written in C. Repository copies "
                         "and review data stay on this computer; Rev talks to GitHub directly."),
                       x, y, w, T.dim) +
             px(18);
        draw_text(F_UI, S("Command line"), x, y, T.text);
        y += px(22);
        y += text_wrap(F_SMALL,
                       S("rev review opens the review of the repository you are in, rev open "
                         "its files, and rev agent lets a coding agent read and answer your "
                         "comments."),
                       x, y, w, T.dim) +
             px(8);
        f32 bx = x;
        if (ui_button(&bx, y, "Install CLI", 0, 0, BTN_PLAIN)) {
            char where[1024], error[300];
            if (cli_install(where, sizeof where, error, sizeof error))
                ui_toast("Installed: %s", where);
            else
                ui_toast("Could not install: %s", error);
        }
        y += px(40);
        draw_text(F_SMALL, CS(fmt("Data: %s", g.data_dir)), x, y, T.faint);
        y += px(30);
        break;
    }
    }
    p->scroll2 = y - top + px(60);
    ui_scrollbar(body, p->scroll2, p->scroll);
    clip_pop();
}
