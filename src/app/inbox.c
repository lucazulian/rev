// inbox: the items that need attention, in their groups, with a preview pane.
#include "app/app.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

void item_icon(const Item *it, Icon *icon, Color *color) {
    ItemState st = it->d ? it->d->state : ST_OPEN;
    if (it->kind == IT_PULL) {
        *icon = st == ST_MERGED   ? IC_MERGED
                : st == ST_CLOSED ? IC_PULL_CLOSED
                : st == ST_DRAFT  ? IC_DRAFT
                                  : IC_PULL;
    } else {
        *icon = st == ST_CLOSED ? IC_ISSUE_CLOSED : IC_ISSUE;
    }
    *color = st == ST_MERGED   ? T.purple
             : st == ST_CLOSED ? T.red
             : st == ST_DRAFT  ? T.dim
                               : T.green;
    if (it->kind == IT_ISSUE && st == ST_CLOSED) *color = T.purple;
}

static i64 item_time(const Item *it) {
    i64 t = it->notif_time;
    if (it->d && it->d->updated > t) t = it->d->updated;
    return t;
}

static int item_cmp(const void *x, const void *y) {
    const Item *a = *(Item *const *)x, *b = *(Item *const *)y;
    u32 ga = item_group(a), gb = item_group(b);
    if (ga != gb) return ga < gb ? -1 : 1;
    // Marked for later: at the end of the group.
    if (a->later != b->later) return a->later ? 1 : -1;
    i64 ta = a->later ? -a->later_at : item_time(a), tb = b->later ? -b->later_at : item_time(b);
    if (ta != tb) return ta > tb ? -1 : 1;
    return a->number < b->number ? -1 : a->number > b->number;
}

u32 inbox_first(const Item **out, u32 cap) {
    Item **items = arena_alloc_n(g.frame, Item *, g.items.len + 1);
    u32 n = 0;
    for (usize i = 0; i < g.items.len; i++) {
        Item *it = g.items.items[i];
        if (it->in_inbox && !it->later && g.settings.groups[item_group(it)].count) items[n++] = it;
    }
    qsort(items, n, sizeof *items, item_cmp);
    for (u32 i = 0; i < n && i < cap; i++) out[i] = items[i];
    return n;
}

static void open_new_changes(Item *it) {
    Page *p = page_new(PG_ITEM);
    snprintf(p->owner, sizeof p->owner, "%s", it->owner);
    snprintf(p->repo, sizeof p->repo, "%s", it->repo);
    p->number = it->number;
    p->section = SEC_CHANGES;
    if (it->done_sha[0] && it->d && !str_eq(CS(it->done_sha), it->d->head_sha)) {
        snprintf(p->range_old, sizeof p->range_old, "%s", it->done_sha);
        copy_str(p->range_new, sizeof p->range_new, it->d->head_sha);
        snprintf(p->range_title, sizeof p->range_title, "New changes since you marked this Done");
    }
    nav_to(p, true);
}

// Whether the item's "owner/repo" holds the text, whatever the case of the letters.
static bool repo_matches(const Item *it, Str want) {
    if (!want.len) return true;
    const char *name = fmt("%s/%s", it->owner, it->repo);
    usize len = strlen(name);
    for (usize i = 0; i + want.len <= len; i++) {
        usize k = 0;
        while (k < want.len && tolower((u8)name[i + k]) == tolower((u8)want.ptr[k])) k++;
        if (k == want.len) return true;
    }
    return false;
}

void inbox_filter_open(void) {
    g.inbox_filter_open = true;
    ui_focus(ui_id("inbox-filter", 0));
}

// One row of the empty inbox: a name, and a key or a path at the right. True when chosen.
static bool empty_row(f32 x, f32 *y, f32 w, Str label, Str detail) {
    RectF row = {x - px(10), *y, w + px(20), px(28)};
    bool hover = ui_hover(row);
    if (hover) draw_box(row, T.hover, px(6), 0, T.hover);
    f32 ty = *y + (px(28) - fm(F_UI).line_height) / 2;
    f32 lw = text_w(F_UI, label);
    draw_text(F_UI, label, x, ty, hover ? T.text : T.dim);
    detail = text_fit(F_UI, detail, w - lw - px(24));
    draw_text(F_UI, detail, x + w - text_w(F_UI, detail), ty, T.faint);
    *y += px(29);
    return ui_click(row);
}

// The inbox with nothing in it: the logo, what can be done from here, what was opened lately.
// True when something was chosen: the pass is over for the inbox.
static bool inbox_empty(RectF list) {
    enum { OPEN, LOCAL, REFRESH, SETTINGS, KEYMAP, HINTS };
    static const struct {
        const char *label;
        u32 key, mods;
    } k_actions[] = {
        [OPEN] = {"Open a Repository or a Pull Request", 't', MOD_CMD},
        [LOCAL] = {"Review a Local Repository", 'o', MOD_CMD},
        [REFRESH] = {"Refresh", 'r', MOD_CMD},
        [SETTINGS] = {"Open Settings", ',', MOD_CMD},
        [KEYMAP] = {"Open Keymap", 0, 0},
        [HINTS] = {"Shortcut Hints", '/', 0},
    };
    const Settings *s = &g.settings;
    u32 recent = MIN(s->recent_count, 5);
    f32 w = MIN(px(300), list.w - px(48));
    f32 total = px(64 + 22 + 30) + (f32)ARRAY_LEN(k_actions) * px(29) +
                (recent ? px(42) + (f32)recent * px(29) : 0);
    f32 x = list.x + (list.w - w) / 2;
    f32 y = list.y + MAX(px(24), (list.h - total) * 0.42f);
    draw_logo(list.x + list.w / 2 - px(32), y, px(64));
    y += px(64 + 22);
    Str msg = g.syncing ? S("Checking GitHub\xe2\x80\xa6") : S("All caught up");
    draw_text(F_UI, msg, list.x + (list.w - text_w(F_UI, msg)) / 2, y, T.faint);
    y += px(30);
    for (u32 i = 0; i < ARRAY_LEN(k_actions); i++) {
        const char *key = k_actions[i].key ? ui_key_text(k_actions[i].key, k_actions[i].mods) : "";
        if (!empty_row(x, &y, w, CS(k_actions[i].label), CS(key))) continue;
        switch (i) {
        case OPEN:
            g.overlay = OV_LAUNCHER;
            te_set(&g.launcher, S(""));
            g.launcher_cursor = 0;
            break;
        case LOCAL:
            window_open_dialog(g.window, true, NULL);
            break;
        case REFRESH:
            sync_now();
            ui_toast("Refreshing");
            break;
        case SETTINGS:
            config_open(CFG_SETTINGS);
            break;
        case KEYMAP:
            config_open(CFG_KEYMAP);
            break;
        case HINTS:
            g.hints = !g.hints;
            break;
        }
        return true;
    }
    if (!recent) return false;
    y += px(14);
    draw_text(F_SMALL, S("Recent"), x, y, T.faint);
    y += px(28);
    for (u32 i = 0; i < recent; i++) {
        const char *what = s->recent[i];
        const char *slash = strrchr(what, '/');
        if (!slash) continue;
        bool local = what[0] == '/';
        // By its name, and in full at the right: a folder with ~ for the home folder.
        const char *home = getenv("HOME");
        usize hl = home ? strlen(home) : 0;
        const char *where = local && hl && strncmp(what, home, hl) == 0 && what[hl] == '/'
                                ? fmt("~%s", what + hl)
                                : what;
        if (!empty_row(x, &y, w, CS(slash + 1), CS(where))) continue;
        if (local) {
            nav_local(what, LS_REVIEW, true);
        } else {
            char owner[64], repo[104];
            copy_str(owner, sizeof owner, (Str){what, (usize)(slash - what)});
            copy_str(repo, sizeof repo, CS(slash + 1));
            nav_repo(owner, repo, RS_HOME, true);
        }
        return true;
    }
    return false;
}

// Why a row is in the inbox, as the labels of its second line, in the order they are drawn.
u32 inbox_chips(const Item *it, RowChip out[ROW_CHIPS_MAX]) {
    const ItemData *d = it->d;
    Color dim = it->later ? T.faint : T.dim;
    u32 n = 0;
    bool by_mention = strcmp(it->reason, "mention") == 0;
    if ((d && d->mentions_me) || by_mention) {
        bool fresh = (d && d->new_mention) || (it->unread && by_mention);
        out[n++] = (RowChip){.icon = IC_MENTION,
                             .color = fresh ? T.yellow : dim,
                             .name = "mentioned",
                             .tip = "You were mentioned"};
    }
    ReviewMark mark = item_review_mark(it);
    if (mark == RM_ASKED) {
        bool fresh = d ? d->new_review_request || item_is_new_ping(it) : it->unread;
        out[n++] =
            (RowChip){.icon = IC_EYE,
                      .color = fresh ? T.yellow : dim,
                      .name = "review requested",
                      .tip = d ? "You are asked to review, by name" : "Your review is requested"};
    } else if (mark == RM_TEAM) {
        out[n++] = (RowChip){.icon = IC_TEAM,
                             .color = d->new_team_ping ? T.yellow : dim,
                             .name = "team review",
                             .tip = "A team is asked to review; you are not named"};
    } else if (mark == RM_REVIEWED) {
        bool approved = d->my_review == RV_APPROVED + 1, changes = d->my_review == RV_CHANGES + 1;
        const char *what = approved  ? "You approved it"
                           : changes ? "You asked for changes"
                                     : "You reviewed it";
        // Commits came after: the review may need to be done again.
        const char *since = d->commits_since_review
                                ? fmt(", %u commit%s since", d->commits_since_review,
                                      d->commits_since_review == 1 ? "" : "s")
                                : "";
        const char *at = time_ago(d->my_review_at);
        out[n++] = (RowChip){
            .icon = approved  ? IC_CHECK
                    : changes ? IC_X
                              : IC_PENCIL,
            .color = approved  ? T.green
                     : changes ? T.red
                               : dim,
            .name = approved  ? "approved"
                    : changes ? "changes requested"
                              : "reviewed",
            .tip = fmt("%s%s%s%s%s", what, at[0] ? " (" : "", at, at[0] ? ")" : "", since),
            .dot = d->commits_since_review != 0};
    }
    if (d && d->new_count)
        out[n++] = (RowChip){.icon = IC_COMMENT,
                             .color = T.blue,
                             .name = fmt("%u new", d->new_count),
                             .tip = fmt("%u new comment%s since you marked this Done", d->new_count,
                                        d->new_count == 1 ? "" : "s")};
    if (d && d->new_commits && it->kind == IT_PULL)
        out[n++] = (RowChip){.icon = IC_DIFF,
                             .color = T.blue,
                             .name = "new changes",
                             .tip = "New changes since you marked this Done",
                             .opens_changes = true};
    if (it->later)
        out[n++] = (RowChip){
            .icon = IC_CLOCK, .color = T.faint, .name = "later", .tip = "Saved for later"};
    return n;
}

static f32 chip_w(const RowChip *c, bool named) {
    return named ? px(22) + text_w(F_SMALL, CS(c->name)) + px(8) : px(24);
}

// What a cell does, with the key that does it as the keymap now has it.
static const char *tip_with_key(const char *what, u32 key, u32 mods) {
    const char *shown = ui_key_text(key, mods);
    return shown[0] ? fmt("%s (%s)", what, shown) : what;
}

// The keys of the list, which have no button of their own: shown with the other hints, in a
// strip at its bottom.
static void list_hints(RectF list, bool preview, const Item *sel) {
    if (!g.hints) return;
    static const struct {
        u32 key, mods;
        const char *what;
    } k_keys[] = {{'j', 0, "Down"},   {'k', 0, "Up"},      {'c', 0, "Changes"},   {'m', 0, "Menu"},
                  {'f', 0, "Filter"}, {'s', 0, "Preview"}, {'w', 0, "Other pane"}};
    f32 h = px(26);
    RectF bar = {list.x, list.y + list.h - h, list.w, h};
    draw_rect(bar, T.panel);
    draw_rect((RectF){bar.x, bar.y, bar.w, MAX(1, px(1))}, T.border);
    clip_push(bar);
    f32 x = bar.x + px(10), y = bar.y + px(5);
    for (u32 i = 0; i < ARRAY_LEN(k_keys); i++) {
        // Only what the key does now: Changes on a pull request, the panes when there are two.
        if (k_keys[i].key == 'c' && !(sel && sel->kind == IT_PULL)) continue;
        if (k_keys[i].key == 'm' && !sel) continue;
        if (k_keys[i].key == 'w' && !preview) continue;
        x = ui_hint(x, y, k_keys[i].key, k_keys[i].mods) + px(3);
        Str what = CS(k_keys[i].what);
        draw_text(F_SMALL, what, x, y + px(1), T.dim);
        x += text_w(F_SMALL, what) + px(12);
    }
    clip_pop();
}

// One cell of the strip a row shows under the pointer. True when it was clicked.
static bool row_action(RectF r, Icon icon, const char *name, Color c, const char *tip) {
    draw_box(r, color_alpha(c, ui_hover(r) ? 0.38f : 0.2f), px(6), 0, c);
    draw_icon(icon, r.x + (r.w - px(14)) / 2, r.y + px(5), px(14), c);
    draw_text(F_SMALL, CS(name), r.x + (r.w - text_w(F_SMALL, CS(name))) / 2, r.y + px(23), c);
    ui_tip(r, tip);
    return ui_click(r);
}

void inbox_view(RectF r) {
    // What is kept on disk is read a few items at a time, so the first frame comes at once.
    u32 loaded = 0;
    for (usize i = 0; i < g.items.len; i++) {
        Item *it = g.items.items[i];
        if (!it->in_inbox || it->d) continue;
        if (!it->cache_tried && loaded < 6) {
            it->cache_tried = true;
            sync_item_cached(it);
            loaded++;
            g.dirty = true;
        } else if (it->cache_tried && !it->loading && !it->error[0]) {
            sync_item(it);
        }
    }

    Item **items = arena_alloc_n(g.frame, Item *, g.items.len + 1);
    u32 n = 0, total = 0;
    Str want = g.inbox_filter_open ? str_trim(te_str(&g.inbox_filter)) : S("");
    for (usize i = 0; i < g.items.len; i++) {
        Item *it = g.items.items[i];
        if (!it->in_inbox) continue;
        total++;
        if (repo_matches(it, want)) items[n++] = it;
    }
    qsort(items, n, sizeof *items, item_cmp);
    if (g.inbox_cursor >= n) g.inbox_cursor = n ? n - 1 : 0;
    Item *sel = n ? items[g.inbox_cursor] : NULL;

    // An empty inbox has nothing to preview: its actions take the whole width.
    bool preview = g.settings.preview && r.w > px(760) && (n || (want.len && total));
    f32 list_w = preview ? MAX(px(400), roundf(r.w * 0.42f)) : r.w;
    RectF list = {r.x, r.y, list_w, r.h};
    RectF pane = {r.x + list_w, r.y, r.w - list_w, r.h};
    f32 row_h = px(50), head_h = px(34);

    // Keys.
    bool list_focus = !g.inbox_pane_focus || !preview;
    if (ui_key('s', 0)) {
        g.settings.preview = !g.settings.preview;
        settings_save();
    }
    if (preview && ui_key('w', 0)) g.inbox_pane_focus = !g.inbox_pane_focus;
    bool moved = false;
    if (list_focus && n) {
        if (ui_key('j', 0) || ui_key(KEY_DOWN, 0)) {
            if (g.inbox_cursor + 1 < n) g.inbox_cursor++;
            moved = true;
        }
        if (ui_key('k', 0) || ui_key(KEY_UP, 0)) {
            if (g.inbox_cursor > 0) g.inbox_cursor--;
            moved = true;
        }
        u32 page_rows = MAX(1, (u32)(r.h / row_h));
        u32 first_vis = (u32)(g.inbox_scroll / row_h);
        if (ui_key('k', MOD_CTRL)) g.inbox_cursor = MIN(first_vis, n - 1), moved = true;
        if (ui_key('m', MOD_CTRL))
            g.inbox_cursor = MIN(first_vis + page_rows / 2, n - 1), moved = true;
        if (ui_key('j', MOD_CTRL))
            g.inbox_cursor = MIN(first_vis + page_rows - 2, n - 1), moved = true;
        if (ui_key('d', MOD_CTRL))
            g.inbox_cursor = MIN(g.inbox_cursor + page_rows / 2, n - 1), moved = true;
        if (ui_key('u', MOD_CTRL))
            g.inbox_cursor = g.inbox_cursor > page_rows / 2 ? g.inbox_cursor - page_rows / 2 : 0,
            moved = true;
        if (moved) g.preview_scroll = 0;
        sel = items[g.inbox_cursor];
    }
    if (sel) {
        if (ui_key(KEY_ENTER, 0) || ui_key(KEY_ENTER, MOD_CMD)) {
            nav_item(sel->owner, sel->repo, sel->number, sel->kind, SEC_DISCUSSION, true);
            return;
        } else if (sel->kind == IT_PULL && ui_key('c', 0)) {
            nav_item(sel->owner, sel->repo, sel->number, sel->kind, SEC_CHANGES, true);
            return;
        } else if (ui_key('d', MOD_SHIFT)) {
            if (item_done(sel)) ui_toast("Done");
            return;
        } else if (ui_key('l', MOD_SHIFT)) {
            item_later(sel);
            ui_toast(sel->later ? "Saved for later" : "Back in the inbox");
            return;
        } else if (ui_key('m', 0)) {
            g.overlay = OV_ITEM_MENU;
            g.menu_item = sel;
            g.menu_x = list.x + list_w - px(230);
            g.menu_y = list.y + px(60);
        }
    }

    // The filter: a field above the list, which then holds only the repositories it names.
    if (ui_key('f', 0)) inbox_filter_open();
    if (g.inbox_filter_open) {
        f32 bar_h = px(44);
        f32 bx = list.x + list.w - px(12) - ui_button_w("Clear", KEY_ESCAPE, 0);
        f32 field_w = bx - px(8) - (list.x + px(12));
        f32 t = bx;
        bool clear = ui_button(&t, list.y + px(8), "Clear", KEY_ESCAPE, 0, BTN_PLAIN);
        u64 id = ui_id("inbox-filter", 0);
        usize before = g.inbox_filter.buf.len;
        // Enter gives the keys back to the list.
        if (te_field(&g.inbox_filter, id, (RectF){list.x + px(12), list.y + px(7), field_w, px(30)},
                     "Filter by repository: owner/repo, or a part of it", false))
            ui_focus(0);
        if (g.inbox_filter.buf.len != before) {
            g.inbox_cursor = 0;
            g.inbox_scroll = g.preview_scroll = 0;
        }
        if (want.len) {
            Str count = CS(fmt("%u of %u", n, total));
            draw_text(F_SMALL, count, bx - px(18) - text_w(F_SMALL, count), list.y + px(15),
                      T.faint);
        }
        if (clear) {
            g.inbox_filter_open = false;
            te_set(&g.inbox_filter, S(""));
            g.inbox_cursor = 0;
            g.inbox_scroll = 0;
            return;
        }
        list.y += bar_h, list.h -= bar_h;
    }

    // The list.
    clip_push(list);
    f32 y = list.y - g.inbox_scroll;
    f32 content_top = y;
    u32 group = UINT32_MAX;
    f32 cursor_y = 0;
    if (!n && want.len && total) {
        f32 cy = list.y + list.h * 0.35f;
        Str msg = S("Nothing matches");
        Str sub = S("No item of the inbox is in a repository with that name.");
        draw_text_bold(F_BIG, msg, list.x + (list.w - text_w(F_BIG, msg)) / 2, cy + px(44), T.text);
        draw_text(F_UI, sub, list.x + (list.w - text_w(F_UI, sub)) / 2, cy + px(74), T.dim);
    } else if (!n && inbox_empty(list)) {
        clip_pop();
        return;
    }
    for (u32 i = 0; i < n; i++) {
        Item *it = items[i];
        u32 gi = item_group(it);
        if (gi != group) {
            group = gi;
            u32 count = 0;
            for (u32 k = i; k < n && item_group(items[k]) == gi; k++) count++;
            if (clip_visible(y, head_h)) {
                f32 tx = draw_text_bold(F_SMALL, CS(g.settings.groups[gi].name), list.x + px(18),
                                        y + px(14), T.dim);
                draw_text(F_SMALL, CS(fmt("%u", count)), tx + px(8), y + px(14), T.faint);
            }
            y += head_h;
        }
        RectF row = {list.x + px(8), y, list.w - px(16), row_h - px(2)};
        if (i == g.inbox_cursor) cursor_y = y;
        if (clip_visible(y, row_h)) {
            bool active = i == g.inbox_cursor, hover = ui_hover(row);
            if (active)
                draw_box(row, T.sel, px(8), list_focus ? px(1) : 0, T.accent);
            else if (hover)
                draw_box(row, T.hover, px(8), 0, T.hover);
            Color dim = it->later ? T.faint : T.dim, text = it->later ? T.dim : T.text;
            Icon icon;
            Color ic;
            item_icon(it, &icon, &ic);
            bool is_new = it->unread || (it->d && (it->d->new_count || it->d->new_commits));
            if (is_new && !it->later)
                draw_box((RectF){row.x + px(3), row.y + px(21), px(6), px(6)}, T.blue, px(3), 0,
                         T.blue);
            draw_icon(icon, row.x + px(14), row.y + px(8), px(16), it->later ? T.faint : ic);
            f32 right = row.x + row.w - px(10);
            // Later and Done are a strip at the row's right edge, shown under the pointer. Its
            // place is kept free of labels at all times, so that nothing moves when it shows.
            f32 cell_w = px(56), cell_gap = px(2);
            RectF later_r = {row.x + row.w - px(3) - 2 * cell_w - cell_gap, row.y + px(3), cell_w,
                             row.h - px(6)};
            RectF done_r = {later_r.x + cell_w + cell_gap, later_r.y, cell_w, later_r.h};
            f32 title_right = later_r.x - px(8);
            if (hover) {
                if (row_action(done_r, IC_ARCHIVE, "Done", T.green,
                               tip_with_key("Done", 'd', MOD_SHIFT))) {
                    if (item_done(it)) ui_toast("Done");
                    clip_pop();
                    return;
                }
                bool later = it->later
                                 ? row_action(later_r, IC_INBOX, "Unmark", T.yellow,
                                              tip_with_key("Back in the inbox", 'l', MOD_SHIFT))
                                 : row_action(later_r, IC_MOON, "Later", T.yellow,
                                              tip_with_key("Later", 'l', MOD_SHIFT));
                if (later) {
                    item_later(it);
                    ui_toast(it->later ? "Saved for later" : "Back in the inbox");
                    clip_pop();
                    return;
                }
            } else {
                const char *when = time_ago(item_time(it));
                f32 ww = text_w(F_SMALL, CS(when));
                draw_text(F_SMALL, CS(when), right - ww, row.y + px(8), dim);
                title_right = right - ww - px(10);
            }
            f32 tx = row.x + px(38);
            Str title = CS(it->d ? str_cstr(g.frame, it->d->title) : it->title);
            u32 style = is_new && !it->later ? FONT_BOLD : FONT_REGULAR;
            draw_text_style(F_UI, text_fit_style(F_UI, title, title_right - tx, style), tx,
                            row.y + px(6), text, style);
            // The second line: where it is, then why it is here, one label for each reason.
            f32 cx = draw_text(F_SMALL, CS(fmt("%s/%s #%u", it->owner, it->repo, it->number)), tx,
                               row.y + px(27), dim) +
                     px(10);
            RowChip chips[ROW_CHIPS_MAX];
            u32 chip_n = inbox_chips(it, chips);
            f32 chip_gap = px(5), chips_right = later_r.x - px(8);
            for (u32 k = 0; k < chip_n; k++) {
                const RowChip *c = &chips[k];
                // A label gives up its name when the ones after it would not fit as icons.
                f32 after = 0;
                for (u32 j = k + 1; j < chip_n; j++) after += chip_gap + chip_w(&chips[j], false);
                bool named = cx + chip_w(c, true) + after <= chips_right;
                RectF cr = {cx, row.y + px(25), chip_w(c, named), px(18)};
                bool lit = c->opens_changes && ui_hover(cr);
                draw_box(cr, color_alpha(c->color, lit ? 0.32f : 0.15f), px(9), 0, c->color);
                draw_icon(c->icon, cr.x + px(6), cr.y + px(3), px(12), c->color);
                if (c->dot)
                    draw_box((RectF){cr.x + px(15), cr.y + px(1), px(5), px(5)}, T.blue, px(2.5f),
                             0, T.blue);
                if (named)
                    draw_text(F_SMALL, CS(c->name), cr.x + px(22),
                              cr.y + (cr.h - fm(F_SMALL).line_height) / 2, c->color);
                ui_tip(cr, c->tip);
                if (c->opens_changes && ui_click(cr)) {
                    open_new_changes(it);
                    clip_pop();
                    return;
                }
                cx += cr.w + chip_gap;
            }
            if (it->loading)
                draw_text(F_SMALL, S("\xe2\x80\xa6"), row.x + px(24), row.y + px(27), T.faint);
            if (ui_click(row)) {
                g.inbox_cursor = i;
                g.inbox_pane_focus = false;
                g.preview_scroll = 0;
                if (g.ev.clicks >= 2 || nav_new_tab_click() || !preview) {
                    nav_item(it->owner, it->repo, it->number, it->kind, SEC_DISCUSSION, true);
                    clip_pop();
                    return;
                }
            }
        }
        y += row_h;
    }
    f32 content_h = y - content_top + px(60);
    if (moved) {
        // The cursor stays in sight.
        f32 cy = cursor_y + g.inbox_scroll - list.y;
        if (cy < g.inbox_scroll + head_h) g.inbox_scroll = MAX(0, cy - head_h);
        if (cy + row_h > g.inbox_scroll + list.h) g.inbox_scroll = cy + row_h - list.h + px(8);
    }
    ui_scroll(list, content_h, &g.inbox_scroll);
    ui_scrollbar(list, content_h, g.inbox_scroll);
    clip_pop();
    list_hints(list, preview, sel);

    if (!preview) return;
    draw_rect((RectF){pane.x, pane.y, MAX(1, px(1)), pane.h}, T.border);
    pane.x += 1, pane.w -= 1;
    if (!sel) return;
    // The preview: the item's discussion, with what can be done to it.
    f32 hx = pane.x + px(20), hy = pane.y + px(14);
    f32 bx = pane.x + pane.w - px(14);
    bx -= ui_button_w("Open", KEY_ENTER, 0);
    f32 t = bx;
    if (ui_button(&t, hy - px(2), "Open", KEY_ENTER, 0, BTN_PLAIN)) {
        nav_item(sel->owner, sel->repo, sel->number, sel->kind, SEC_DISCUSSION, true);
        return;
    }
    bx -= ui_button_w("Later", 'l', MOD_SHIFT) + px(6);
    t = bx;
    if (ui_button(&t, hy - px(2), sel->later ? "Unmark" : "Later", 'l', MOD_SHIFT, BTN_PLAIN)) {
        item_later(sel);
        return;
    }
    bx -= ui_button_w("Done", 'd', MOD_SHIFT) + px(6);
    t = bx;
    if (ui_button(&t, hy - px(2), "Done", 'd', MOD_SHIFT, BTN_PRIMARY)) {
        item_done(sel);
        return;
    }
    Icon icon;
    Color ic;
    item_icon(sel, &icon, &ic);
    draw_icon(icon, hx, hy + px(2), px(18), ic);
    Str title = CS(sel->d ? str_cstr(g.frame, sel->d->title) : sel->title);
    draw_text_bold(F_UI, text_fit_bold(F_UI, title, bx - hx - px(40)), hx + px(26), hy + px(2),
                   T.text);
    draw_text(F_SMALL, CS(fmt("%s/%s #%u", sel->owner, sel->repo, sel->number)), hx + px(26),
              hy + px(22), T.dim);
    f32 head = px(52);
    draw_rect((RectF){pane.x, pane.y + head, pane.w, MAX(1, px(1))}, T.border);
    RectF body = {pane.x, pane.y + head + 1, pane.w, pane.h - head - 1};
    if (g.inbox_pane_focus) draw_rect((RectF){pane.x, body.y, px(2), body.h}, T.accent);
    discussion_view(sel, body, &g.preview_scroll, &g.preview_h, &g.preview_reply, NULL,
                    g.inbox_pane_focus);
}
