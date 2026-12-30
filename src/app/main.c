// main: the window, the event loop, tabs and their histories, and the keys that work
// everywhere.
#include "app/app.h"

#include "platform/os.h"
#include "platform/process.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

App g;

static const char *const k_ui_fonts[] = {
#ifdef __APPLE__
    "/System/Library/Fonts/HelveticaNeue.ttc",
    "/System/Library/Fonts/SFNS.ttf",
    "/System/Library/Fonts/Apple Color Emoji.ttc",
    "/System/Library/Fonts/Apple Symbols.ttf",
    "/System/Library/Fonts/Menlo.ttc",
    "/System/Library/Fonts/Hiragino Sans GB.ttc",
    "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
#else
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
#endif
};

static const char *const k_mono_fonts[] = {
#ifdef __APPLE__
    "/System/Library/Fonts/Menlo.ttc",
    "/System/Library/Fonts/Monaco.ttf",
    "/System/Library/Fonts/Apple Color Emoji.ttc",
    "/System/Library/Fonts/Apple Symbols.ttf",
    "/System/Library/Fonts/Hiragino Sans GB.ttc",
    "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
#else
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
    "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
    "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
#endif
};

static const f32 k_font_points[F_COUNT] = {
    [F_UI] = 13, [F_SMALL] = 11, [F_MONO] = 12, [F_BIG] = 17};

static u32 existing(const char *const *paths, u32 n, const char **out) {
    u32 count = 0;
    for (u32 i = 0; i < n; i++)
        if (os_file_info(paths[i]).exists) out[count++] = paths[i];
    return count;
}

static bool fonts_init(void) {
    const char *ui[ARRAY_LEN(k_ui_fonts)], *mono[ARRAY_LEN(k_mono_fonts)];
    u32 un = existing(k_ui_fonts, ARRAY_LEN(k_ui_fonts), ui);
    u32 mn = existing(k_mono_fonts, ARRAY_LEN(k_mono_fonts), mono);
    if (!un && !mn) return false;
    if (!un) memcpy(ui, mono, sizeof(char *) * mn), un = mn;
    if (!mn) memcpy(mono, ui, sizeof(char *) * un), mn = un;
    g.fonts[F_UI] = fontset_new(ui, un, k_font_points[F_UI] * g.scale);
    if (!g.fonts[F_UI]) return false;
    g.fonts[F_SMALL] = fontset_new_shared(g.fonts[F_UI], ui, un, k_font_points[F_SMALL] * g.scale);
    g.fonts[F_BIG] = fontset_new_shared(g.fonts[F_UI], ui, un, k_font_points[F_BIG] * g.scale);
    g.fonts[F_MONO] = fontset_new_shared(g.fonts[F_UI], mono, mn, k_font_points[F_MONO] * g.scale);
    for (int i = 0; i < F_COUNT; i++)
        if (!g.fonts[i]) return false;
    fontset_set_line_height(g.fonts[F_MONO], 1.5f);
    return true;
}

static void fonts_resize(void) {
    for (int i = 0; i < F_COUNT; i++) fontset_set_size(g.fonts[i], k_font_points[i] * g.scale);
    md_cache_clear();
}

void apply_theme(void) {
    bool dark = g.settings.theme == THEME_DARK || (g.settings.theme == THEME_SYSTEM &&
                                                   (g.hidden || window_dark_appearance(g.window)));
    theme_set(dark);
}

// --- pages and tabs -----------------------------------------------------------------------------

Page *page_new(PageKind kind) {
    Page *p = calloc(1, sizeof *p);
    ASSERT(p);
    p->kind = kind;
    return p;
}

void page_free(Page *p) {
    if (!p) return;
    if (p->dv) dv_free(p->dv);
    if (p->fv) {
        if (p->fv->arena) arena_free(p->fv->arena);
        if (p->fv->file_arena) arena_free(p->fv->file_arena);
        array_free(&p->fv->tree);
        array_free(&p->fv->open);
        free(p->fv);
    }
    if (p->cv) {
        if (p->cv->arena) arena_free(p->cv->arena);
        free(p->cv);
    }
    if (p->lv) {
        if (p->lv->arena) arena_free(p->lv->arena);
        free(p->lv);
    }
    if (p->readme_arena) arena_free(p->readme_arena);
    agent_free(p->agent);
    te_free(&p->comment);
    te_free(&p->reply);
    local_threads_free(&p->threads);
    free(p);
}

Page *page_cur(void) {
    if (!g.tabs.len) return NULL;
    Tab *t = &g.tabs.items[g.tab];
    return t->hist.len ? t->hist.items[t->pos] : NULL;
}

void nav_to(Page *p, bool new_tab) {
    g.focus = 0;
    g.overlay = OV_NONE;
    // The inbox keeps its tab: what is opened from it goes to a tab of its own.
    if (new_tab || g.tab == 0) {
        Tab t = {0};
        array_push(&t.hist, p);
        array_push(&g.tabs, t);
        g.tab = (u32)g.tabs.len - 1;
    } else {
        Tab *t = &g.tabs.items[g.tab];
        while (t->hist.len > t->pos + 1) page_free(array_pop(&t->hist));
        array_push(&t->hist, p);
        t->pos = (u32)t->hist.len - 1;
    }
    g.dirty = true;
}

void nav_item(const char *owner, const char *repo, u32 number, ItemKind kind, u8 section,
              bool new_tab) {
    Page *p = page_new(PG_ITEM);
    snprintf(p->owner, sizeof p->owner, "%s", owner);
    snprintf(p->repo, sizeof p->repo, "%s", repo);
    p->number = number;
    p->section = section;
    Item *it = item_get(owner, repo, number, kind);
    if (!it->d && !it->cache_tried) {
        it->cache_tried = true;
        sync_item_cached(it);
    }
    sync_item(it);
    nav_to(p, new_tab);
}

void nav_repo(const char *owner, const char *repo, u8 section, bool new_tab) {
    Page *p = page_new(PG_REPO);
    snprintf(p->owner, sizeof p->owner, "%s", owner);
    snprintf(p->repo, sizeof p->repo, "%s", repo);
    p->section = section;
    settings_add_recent(fmt("%s/%s", owner, repo));
    nav_to(p, new_tab);
}

// One tab per worktree: goes to the tab that shows it, when there is one, and gives its page.
static Page *local_tab_show(const char *top) {
    for (u32 i = 1; i < g.tabs.len; i++) {
        Tab *t = &g.tabs.items[i];
        Page *cur = t->hist.items[t->pos];
        if (cur->kind != PG_LOCAL || strcmp(cur->path, top) != 0) continue;
        g.tab = i;
        // Nothing of the tab left stays open or holds the keys over this one.
        g.focus = 0;
        g.overlay = OV_NONE;
        g.dirty = true;
        return cur;
    }
    return NULL;
}

void nav_local(const char *path, u8 section, bool new_tab) {
    char top[1024];
    if (!repo_top(path, top, sizeof top)) {
        ui_toast("%s is not in a git repository", path);
        return;
    }
    Page *open = local_tab_show(top);
    if (open) {
        open->section = section;
        return;
    }
    Page *p = page_new(PG_LOCAL);
    snprintf(p->path, sizeof p->path, "%s", top);
    p->section = section;
    settings_add_recent(top);
    nav_to(p, true);
}

void nav_settings(u32 section) {
    g.settings_section = section;
    for (u32 i = 1; i < g.tabs.len; i++) {
        Tab *t = &g.tabs.items[i];
        if (t->hist.items[t->pos]->kind == PG_SETTINGS) {
            g.tab = i;
            g.overlay = OV_NONE;
            return;
        }
    }
    nav_to(page_new(PG_SETTINGS), true);
}

void nav_back(void) {
    Tab *t = &g.tabs.items[g.tab];
    if (t->pos > 0) t->pos--;
    g.focus = 0;
}

void nav_forward(void) {
    Tab *t = &g.tabs.items[g.tab];
    if (t->pos + 1 < t->hist.len) t->pos++;
    g.focus = 0;
}

enum { CLOSED_TABS_MAX = 20 };

// What a page shows, without its views: enough to open it again.
static void page_copy_place(Page *to, const Page *from) {
    to->number = from->number;
    to->section = from->section;
    memcpy(to->owner, from->owner, sizeof to->owner);
    memcpy(to->repo, from->repo, sizeof to->repo);
    memcpy(to->path, from->path, sizeof to->path);
    memcpy(to->range_old, from->range_old, sizeof to->range_old);
    memcpy(to->range_new, from->range_new, sizeof to->range_new);
    memcpy(to->range_title, from->range_title, sizeof to->range_title);
    memcpy(to->base, from->base, sizeof to->base);
}

void tab_close(u32 i) {
    if (i == 0 || i >= g.tabs.len) return; // the inbox stays
    Tab *t = &g.tabs.items[i];
    Page *cur = t->hist.items[t->pos];
    ClosedTab c = {0};
    c.page.kind = cur->kind;
    page_copy_place(&c.page, cur);
    // Only the last ones can be asked for again.
    if (g.closed.len >= CLOSED_TABS_MAX) array_remove(&g.closed, 0);
    array_push(&g.closed, c);
    for (usize k = 0; k < t->hist.len; k++) page_free(t->hist.items[k]);
    array_free(&t->hist);
    array_remove(&g.tabs, i);
    if (g.tab >= i) g.tab--;
    g.focus = 0;
}

static void tab_reopen(void) {
    if (!g.closed.len) return;
    ClosedTab c = array_pop(&g.closed);
    if (c.page.kind == PG_LOCAL && local_tab_show(c.page.path)) return;
    Page *p = page_new(c.page.kind);
    page_copy_place(p, &c.page);
    nav_to(p, true);
}

bool nav_new_tab_click(void) {
    return (g.ev.mods & MOD_CMD) != 0;
}

void open_url(const char *url) {
    window_open_url(g.window, url);
}

void open_in_editor(const char *file, u32 line) {
    const char *tpl = g.settings.editor;
    if (!tpl[0]) {
        ui_toast("No editor set: Settings > General > Editor");
        return;
    }
    // {file} and {line} are replaced; the file is quoted for the shell.
    ByteBuf cmd = {0};
    for (const char *c = tpl; *c;) {
        if (strncmp(c, "{file}", 6) == 0) {
            array_push(&cmd, '\'');
            for (const char *f = file; *f; f++) {
                if (*f == '\'')
                    array_append(&cmd, (const u8 *)"'\\''", 4);
                else
                    array_push(&cmd, (u8)*f);
            }
            array_push(&cmd, '\'');
            c += 6;
        } else if (strncmp(c, "{line}", 6) == 0) {
            const char *n = fmt("%u", line ? line : 1);
            array_append(&cmd, (const u8 *)n, strlen(n));
            c += 6;
        } else {
            array_push(&cmd, (u8)*c++);
        }
    }
    array_push(&cmd, 0);
    char *argv[] = {"/bin/sh", "-c", (char *)cmd.items, NULL};
    if (!process_spawn_detached(argv, NULL)) ui_toast("The editor could not be started");
    array_free(&cmd);
}

// --- the tab bar
// -------------------------------------------------------------------------------------

static const char *tab_title(const Page *p, Icon *icon, Color *color) {
    *color = T.dim;
    switch (p->kind) {
    case PG_INBOX:
        *icon = IC_INBOX;
        return "Inbox";
    case PG_ITEM: {
        Item *it = item_find(p->owner, p->repo, p->number);
        *icon = it && it->kind == IT_ISSUE ? IC_ISSUE : IC_PULL;
        if (it && it->d) {
            ItemState st = it->d->state;
            *color = st == ST_MERGED   ? T.purple
                     : st == ST_CLOSED ? T.red
                     : st == ST_DRAFT  ? T.dim
                                       : T.green;
            if (it->kind == IT_PULL)
                *icon = st == ST_MERGED   ? IC_MERGED
                        : st == ST_CLOSED ? IC_PULL_CLOSED
                        : st == ST_DRAFT  ? IC_DRAFT
                                          : IC_PULL;
            else
                *icon = st == ST_CLOSED ? IC_ISSUE_CLOSED : IC_ISSUE;
        }
        return fmt("#%u %s", p->number, it ? it->title : "");
    }
    case PG_REPO:
        *icon = IC_REPO;
        return fmt("%s/%s", p->owner, p->repo);
    case PG_LOCAL: {
        *icon = IC_FOLDER;
        const char *slash = strrchr(p->path, '/');
        return slash ? slash + 1 : p->path;
    }
    case PG_SETTINGS:
        *icon = IC_SETTINGS;
        return "Settings";
    case PG_CONFIG: {
        static const char *const names[] = {"settings.json", "keymap.json", "Default Settings",
                                            "Default Keymap"};
        *icon = IC_SETTINGS;
        return names[p->section % ARRAY_LEN(names)];
    }
    }
    return "";
}

static f32 tab_bar(void) {
    f32 buttons_end = 0;
    f32 title_h = window_titlebar_height(g.window, &buttons_end) * g.scale;
    f32 h = MAX(px(38), title_h);
    RectF bar = {0, 0, (f32)g.w, h};
    draw_rect(bar, T.panel);
    draw_rect((RectF){0, h - MAX(1, px(1)), (f32)g.w, MAX(1, px(1))}, T.border);
    f32 x = MAX(px(10), buttons_end * g.scale + px(12));
    f32 bh = px(26), by = (h - bh) / 2;
    Tab *cur = &g.tabs.items[g.tab];
    // Back and forward, of the tab's own history.
    RectF back = {x, by, bh, bh}, fwd = {x + bh + px(2), by, bh, bh};
    bool can_back = cur->pos > 0, can_fwd = cur->pos + 1 < cur->hist.len;
    if (ui_hover(back) && can_back) draw_box(back, T.hover, px(6), 0, T.hover);
    if (ui_hover(fwd) && can_fwd) draw_box(fwd, T.hover, px(6), 0, T.hover);
    draw_icon(IC_BACK, back.x + px(5), back.y + px(5), px(16), can_back ? T.dim : T.faint);
    draw_icon(IC_FORWARD, fwd.x + px(5), fwd.y + px(5), px(16), can_fwd ? T.dim : T.faint);
    if (ui_click(back)) nav_back();
    if (ui_click(fwd)) nav_forward();
    x = fwd.x + bh + px(10);

    f32 room = (f32)g.w - x - px(50);
    f32 tw = CLAMP(room / (f32)MAX(1, g.tabs.len), px(60), px(210));
    u32 close = UINT32_MAX;
    for (u32 i = 0; i < g.tabs.len; i++) {
        Tab *t = &g.tabs.items[i];
        Page *p = t->hist.items[t->pos];
        Icon icon;
        Color color;
        const char *title = tab_title(p, &icon, &color);
        f32 w = i == 0 ? px(104) : tw;
        RectF r = {x, by, w, bh};
        bool active = i == g.tab, hover = ui_hover(r);
        if (active)
            draw_box(r, T.bg, px(6), px(1), T.border);
        else if (hover)
            draw_box(r, T.hover, px(6), 0, T.hover);
        draw_icon(icon, r.x + px(8), r.y + px(5), px(16), active || i ? color : T.dim);
        f32 tx = r.x + px(29), ty = r.y + (bh - fm(F_UI).line_height) / 2;
        f32 right = r.x + r.w - px(8);
        if (i == 0) {
            u32 n = inbox_count();
            tx = draw_text_style(F_UI, S("Inbox"), tx, ty, active ? T.text : T.dim,
                                 active ? FONT_BOLD : FONT_REGULAR);
            if (n) {
                const char *num = fmt("%u", n);
                f32 nw = text_w(F_SMALL, CS(num)) + px(10), nh = fm(F_SMALL).line_height + px(2);
                draw_box((RectF){tx + px(7), r.y + (bh - nh) / 2, nw, nh}, T.accent, nh / 2, 0,
                         T.accent);
                draw_text_bold(F_SMALL, CS(num), tx + px(12), r.y + (bh - nh) / 2 + px(1),
                               T.on_accent);
            }
        } else {
            RectF xr = {r.x + r.w - px(22), r.y + px(4), px(18), px(18)};
            if (hover || active) {
                if (ui_hover(xr)) draw_box(xr, T.border, px(4), 0, T.border);
                draw_icon(IC_X, xr.x + px(3), xr.y + px(3), px(12), T.dim);
                right = xr.x - px(2);
                if (ui_click(xr)) close = i;
            }
            clip_push((RectF){tx, r.y, right - tx, r.h});
            draw_text(F_UI, text_fit(F_UI, CS(title), right - tx), tx, ty, active ? T.text : T.dim);
            clip_pop();
        }
        if (ui_click_button(r, 2)) close = i;
        if (ui_click(r)) {
            g.tab = i;
            g.focus = 0;
        }
        x += w + px(4);
    }
    if (close != UINT32_MAX) tab_close(close);
    RectF plus = {x + px(2), by, bh, bh};
    if (ui_hover(plus)) draw_box(plus, T.hover, px(6), 0, T.hover);
    draw_icon(IC_PLUS, plus.x + px(5), plus.y + px(5), px(16), T.dim);
    ui_tip(plus, "New tab");
    f32 hx = ui_hint(plus.x + bh + px(2), by + px(5), 't', MOD_CMD);
    UNUSED(hx);
    if (ui_click(plus)) {
        g.overlay = OV_LAUNCHER;
        te_set(&g.launcher, S(""));
        g.launcher_cursor = 0;
    }
    return h;
}

// --- one pass over the interface
// ------------------------------------------------------------------------

static void global_keys(void) {
    if (ui_key('t', MOD_CMD)) {
        g.overlay = OV_LAUNCHER;
        te_set(&g.launcher, S(""));
        g.launcher_cursor = 0;
        g.focus = 0;
        return;
    }
    if (ui_key('o', MOD_CMD)) window_open_dialog(g.window, true, NULL);
    if (ui_key('w', MOD_CMD)) tab_close(g.tab);
    if (ui_key('t', MOD_CMD | MOD_SHIFT)) tab_reopen();
    if (ui_key_any_focus(KEY_TAB, MOD_CTRL)) g.tab = (g.tab + 1) % (u32)g.tabs.len, g.focus = 0;
    if (ui_key_any_focus(KEY_TAB, MOD_CTRL | MOD_SHIFT))
        g.tab = (g.tab + (u32)g.tabs.len - 1) % (u32)g.tabs.len, g.focus = 0;
    if (ui_key('[', MOD_CMD)) nav_back();
    if (ui_key(']', MOD_CMD)) nav_forward();
    if (ui_key_any_focus(',', MOD_CMD)) config_open(CFG_SETTINGS);
    if (ui_key('r', MOD_CMD)) {
        sync_now();
        ui_toast("Refreshing");
    }
    for (u32 i = 0; i < 9; i++)
        if (ui_key('1' + i, MOD_CMD) && i < g.tabs.len) g.tab = i, g.focus = 0;
    if (ui_key('/', 0)) g.hints = !g.hints;
    if (ui_key_any_focus('f', MOD_CMD | MOD_SHIFT)) search_open(NULL, NULL, false);
    Page *p = page_cur();
    if (p && (p->kind == PG_ITEM || p->kind == PG_REPO || p->kind == PG_LOCAL) && ui_key('g', 0)) {
        g.overlay = OV_GOTO;
        g.goto_new_tab = false;
    }
}

static void overlays(void) {
    switch (g.overlay) {
    case OV_LAUNCHER:
        launcher_overlay();
        break;
    case OV_GOTO:
        goto_overlay();
        break;
    case OV_ITEM_MENU:
        item_menu();
        break;
    case OV_REVIEW:
        review_dialog();
        break;
    case OV_SYNC:
        sync_overlay();
        break;
    case OV_SEARCH:
        search_overlay();
        break;
    case OV_MERGE_MENU:
        merge_menu();
        break;
    case OV_BASE:
        base_overlay();
        break;
    case OV_ABOUT:
        about_overlay();
        break;
    case OV_REACT:
        react_menu();
        break;
    case OV_LABELS:
        labels_menu();
        break;
    case OV_ASSIGNEES:
        assignees_menu();
        break;
    case OV_NEW_PULL:
        new_pull_dialog();
        break;
    default:
        break;
    }
}

static void root(void) {
    draw_rect((RectF){0, 0, (f32)g.w, (f32)g.h}, T.bg);
    if (!g.connected) {
        connect_view((RectF){0, 0, (f32)g.w, (f32)g.h});
    } else {
        Overlay modal = g.overlay;
        Event saved = g.ev;
        f32 smx = g.mx, smy = g.my;
        if (modal) {
            // What is under an overlay neither hears the event nor feels the pointer.
            g.ev.kind = EV_NONE;
            g.mx = g.my = -1e6f;
        }
        // A panel of the status bar hears the event before the page under it.
        if (!g.painting && !modal) status_panels();
        global_keys();
        f32 top = tab_bar();
        f32 bar = status_bar_h();
        RectF r = {0, top, (f32)g.w, (f32)g.h - top - bar};
        Page *p = page_cur();
        // Nor does the page feel the pointer while it is over such a panel.
        f32 pmx = g.mx, pmy = g.my;
        if (!modal && status_covers(g.mx, g.my)) g.mx = g.my = -1e6f;
        // Without the bar the state of the sync floats over the page, at the bottom right. It
        // hears the event first and keeps the pointer: otherwise what is under it (a
        // scrollbar, the agent's panel) takes the click.
        RectF cloud = {(f32)g.w - px(46), (f32)g.h - px(46), px(34), px(34)};
        if (!bar && !modal) {
            if (!g.painting) sync_indicator(cloud);
            if (ui_hover(cloud)) g.mx = g.my = -1e6f;
        }
        clip_push(r);
        if (p) switch (p->kind) {
            case PG_INBOX:
                inbox_view(r);
                break;
            case PG_ITEM: {
                RectF side, left = agent_split(p, r, &side);
                item_view(p, left);
                if (p->agent_open && page_cur() == p) agent_view(p, side);
                break;
            }
            case PG_REPO:
                repo_view(p, r);
                break;
            case PG_LOCAL: {
                RectF side, left = agent_split(p, r, &side);
                local_view(p, left);
                if (p->agent_open && page_cur() == p) agent_view(p, side);
                break;
            }
            case PG_SETTINGS:
                settings_view(p, r);
                break;
            case PG_CONFIG:
                config_view(p, r);
                break;
            }
        clip_pop();
        if (!modal) g.mx = pmx, g.my = pmy;
        if (!bar && (g.painting || modal)) sync_indicator(cloud);
        status_bar((RectF){0, (f32)g.h - bar, (f32)g.w, bar});
        // With the bar, the state of the sync is in it, at the left.
        if (bar) {
            f32 sw = px(26) +
                     (g.outbox.len ? text_w(F_SMALL, CS(fmt("%u", (u32)g.outbox.len))) + px(6) : 0);
            sync_indicator((RectF){px(8), (f32)g.h - bar + px(2), sw, bar - px(4)});
        }
        if (g.painting) status_panels();
        if (modal) {
            g.ev = saved;
            g.mx = smx, g.my = smy;
            if (g.overlay == modal) overlays();
        } else if (g.overlay) {
            // Opened during this pass: drawn from the next one on.
            g.dirty = true;
        }
    }
    if (g.toast[0] && g.now_ns < g.toast_until_ns) {
        Str s = CS(g.toast);
        f32 w = text_w(F_UI, s) + px(28), h = px(34);
        RectF r = {((f32)g.w - w) / 2, (f32)g.h - h - px(24), w, h};
        draw_box(r, T.raised, px(8), px(1), T.border);
        draw_text(F_UI, s, r.x + px(14), r.y + (h - fm(F_UI).line_height) / 2, T.text);
    }
    if (g.painting && g.tooltip[0]) {
        Str s = CS(g.tooltip);
        f32 w = text_w(F_SMALL, s) + px(14), h = fm(F_SMALL).line_height + px(8);
        f32 x = CLAMP(g.tip_x - w / 2, px(4), (f32)g.w - w - px(4));
        f32 y = MIN(g.tip_y, (f32)g.h - h - px(4));
        draw_box((RectF){x, y, w, h}, T.raised, px(5), px(1), T.border);
        draw_text(F_SMALL, s, x + px(7), y + px(4), T.text);
    }
}

static void pass(const Event *ev, bool paint) {
    arena_clear(g.frame);
    g.now_ns = os_now_ns();
    g.now = (i64)time(NULL);
    g.ev = ev ? *ev : (Event){0};
    g.painting = paint;
    g.ev_used = false;
    g.clip_count = 0;
    g.focus_req = false;
    g.tooltip[0] = 0;
    u64 focus_before = g.focus;
    bool on_scrollbar = ui_scroll_begin();
    if (ev) {
        if (ev->kind == EV_MOUSE_MOVE || ev->kind == EV_MOUSE_DOWN || ev->kind == EV_MOUSE_UP)
            g.mx = ev->x, g.my = ev->y;
        if (ev->kind == EV_MOUSE_DOWN && ev->button == 1) {
            g.mouse_down = true;
            // A press on a scrollbar leaves the keys with the field that has them.
            if (!on_scrollbar) {
                g.focus_req = true;
                g.focus_next = 0;
            }
        }
        if (ev->kind == EV_MOUSE_UP && ev->button == 1) {
            g.mouse_down = false;
            g.te_drag = 0;
        }
        if (ev->kind == EV_KEY_DOWN) g.swallow_text = false;
    }
    u32 generation = 0;
    if (paint) {
        g.any_field = false;
        for (int i = 0; i < F_COUNT; i++) fontset_begin_frame(g.fonts[i]);
        generation = fontset_atlas_generation(g.fonts[F_UI]);
        gfx_begin(g.r, g.w, g.h, T.bg);
    }
    // The pointer is an arrow unless what is under it says otherwise during the pass.
    g.cursor_shape = MOUSE_ARROW;
    root();
    window_set_cursor(g.window, g.cursor_shape);
    if (ev && ev->kind == EV_KEY_DOWN && g.ev_used && !focus_before) g.swallow_text = true;
    if (g.focus_req) g.focus = g.focus_next;
    if (paint) {
        int aw, ah, y0, y1;
        const u8 *atlas = fontset_atlas(g.fonts[F_UI], &aw, &ah, &y0, &y1);
        gfx_atlas_update(g.r, atlas, aw, ah, y0, y1);
        fontset_atlas_clean(g.fonts[F_UI]);
        gfx_end(g.r);
        if (fontset_atlas_generation(g.fonts[F_UI]) != generation) g.dirty = true;
        if (g.focus && !g.any_field && !g.focus_req) g.focus = 0;
    }
}

static void resize(void) {
    f32 scale;
    window_size(g.window, &g.w, &g.h, &scale);
    if (scale != g.scale) {
        g.scale = scale;
        fonts_resize();
    }
    g.dirty = true;
}

static void paint(void) {
    u64 start = os_now_ns(), cpu = os_thread_cpu_ns();
    tel_set_activity("frame");
    g.dirty = false;
    pass(NULL, true);
    gfx_present(g.r);
    status_frame(start, os_thread_cpu_ns() - cpu);
    window_swap(g.window);
}

static void tick(void) {
    sync_tick();
    ipc_poll();
    config_poll();
    window_set_badge(g.window, inbox_count());
    menus_status_update();
    g.dirty = true;
}

// A key chosen from the menu bar is already the default key of its action.
static bool g_untranslated;

static void handle(const Event *given) {
    Event translated = *given;
    const Event *ev = &translated;
    if (!g_untranslated && !keymap_translate(&translated)) return;
    if (ev->kind == EV_KEY_DOWN || ev->kind == EV_TEXT || ev->kind == EV_MOUSE_DOWN ||
        ev->kind == EV_SCROLL)
        status_input();
    status_tick();
    agent_poll_all();
    switch (ev->kind) {
    case EV_QUIT:
        g.quit = true;
        break;
    case EV_RESIZE:
        resize();
        break;
    case EV_TIMER:
        tick();
        break;
    case EV_WAKE:
    case EV_NONE:
        break;
    case EV_APPEARANCE:
        apply_theme();
        g.dirty = true;
        break;
    case EV_REDRAW:
        g.dirty = true;
        break;
    case EV_FILE_DROP:
        // A dialog or a menu is open, perhaps with text in it: it is not closed from outside.
        if (g.overlay != OV_NONE)
            ui_toast("Close what is open first");
        else if (g.connected)
            nav_local(ev->text, LS_REVIEW, true);
        g.dirty = true;
        break;
    case EV_ACTION:
        menus_action(ev->text);
        break;
    default:
        // Quit is heard on every screen, the connection page included.
        if (ev->kind == EV_KEY_DOWN && ev->key == 'q' && ev->mods == MOD_CMD) {
            g.quit = true;
            break;
        }
        pass(ev, false);
        g.dirty = true;
    }
}

void app_key(u32 key, u32 mods) {
    Event ev = {.kind = EV_KEY_DOWN, .key = key, .mods = mods};
    g_untranslated = true;
    handle(&ev);
    ev.kind = EV_KEY_UP;
    handle(&ev);
    g_untranslated = false;
}

static void live_redraw(void *user) {
    resize();
    paint();
}

static void wake_main(void *user) {
    window_wake(user);
}

void app_wake(void *user) {
    window_wake(user);
}

// --- scripted runs, for tests: keys, clicks and screenshots without a person
// ------------------------------

static void settle(u32 ms) {
    u64 until = os_now_ns() + (u64)ms * 1000000ull;
    do {
        Event ev;
        while (window_poll(g.window, &ev)) handle(&ev);
        if (pool_run_main(g.pool)) g.dirty = true;
        paint();
        os_sleep_ms(5);
    } while (os_now_ns() < until);
}

static u32 script_mods(const char *s) {
    u32 mods = 0;
    if (strstr(s, "cmd")) mods |= MOD_CMD;
    if (strstr(s, "shift")) mods |= MOD_SHIFT;
    if (strstr(s, "ctrl")) mods |= MOD_CTRL;
    if (strstr(s, "alt")) mods |= MOD_ALT;
    return mods;
}

static void run_script(const char *path) {
    Arena *a = arena_new(KB(64));
    Str text;
    if (!os_read_file(a, path, &text)) {
        fprintf(stderr, "rev: cannot read %s\n", path);
        arena_free(a);
        return;
    }
    settle(300);
    while (text.len && !g.quit) {
        usize nl = str_find_char(text, '\n');
        Str line = str_trim(nl == STR_NPOS ? text : str_sub(text, 0, nl));
        text = nl == STR_NPOS ? S("") : str_sub(text, nl + 1, text.len);
        if (!line.len || line.ptr[0] == '#') continue;
        char cmd[32] = "", arg[900] = "", arg2[64] = "";
        char *l = str_cstr(a, line);
        sscanf(l, "%31s", cmd);
        const char *rest = l + strlen(cmd);
        while (*rest == ' ') rest++;
        if (strcmp(cmd, "key") == 0) {
            sscanf(rest, "%899s %63s", arg, arg2);
            Event ev = {.kind = EV_KEY_DOWN, .mods = script_mods(arg2)};
            ev.key = strlen(arg) == 1 ? (u32)(u8)arg[0] : key_from_name(CS(arg));
            handle(&ev);
            if (strlen(arg) == 1 && !(ev.mods & (MOD_CMD | MOD_CTRL))) {
                Event tv = {.kind = EV_TEXT};
                tv.text[0] = (ev.mods & MOD_SHIFT) && arg[0] >= 'a' && arg[0] <= 'z'
                                 ? (char)(arg[0] - 32)
                                 : arg[0];
                handle(&tv);
            }
            ev.kind = EV_KEY_UP;
            handle(&ev);
            settle(60);
        } else if (strcmp(cmd, "text") == 0) {
            Event ev = {.kind = EV_TEXT};
            g.swallow_text = false; // typed text follows key presses of its own
            snprintf(ev.text, sizeof ev.text, "%s", rest);
            handle(&ev);
            settle(60);
        } else if (strcmp(cmd, "click") == 0 || strcmp(cmd, "cmdclick") == 0) {
            float x = 0, y = 0;
            sscanf(rest, "%f %f", &x, &y);
            Event mv = {.kind = EV_MOUSE_MOVE, .x = x * g.scale, .y = y * g.scale};
            handle(&mv);
            Event ev = {.kind = EV_MOUSE_DOWN, .x = mv.x, .y = mv.y, .button = 1, .clicks = 1};
            if (cmd[0] == 'c' && cmd[1] == 'm') ev.mods = MOD_CMD;
            handle(&ev);
            ev.kind = EV_MOUSE_UP;
            handle(&ev);
            settle(60);
        } else if (strcmp(cmd, "press") == 0 || strcmp(cmd, "release") == 0) {
            float x = 0, y = 0;
            sscanf(rest, "%f %f", &x, &y);
            Event mv = {.kind = EV_MOUSE_MOVE, .x = x * g.scale, .y = y * g.scale};
            handle(&mv);
            Event ev = {.kind = cmd[0] == 'p' ? EV_MOUSE_DOWN : EV_MOUSE_UP,
                        .x = mv.x,
                        .y = mv.y,
                        .button = 1,
                        .clicks = 1};
            handle(&ev);
            settle(60);
        } else if (strcmp(cmd, "move") == 0) {
            float x = 0, y = 0;
            sscanf(rest, "%f %f", &x, &y);
            Event mv = {.kind = EV_MOUSE_MOVE, .x = x * g.scale, .y = y * g.scale};
            handle(&mv);
            settle(30);
        } else if (strcmp(cmd, "scroll") == 0) {
            float x = 0, y = 0, dy = 0, dx = 0;
            sscanf(rest, "%f %f %f %f", &x, &y, &dy, &dx);
            Event ev = {.kind = EV_SCROLL,
                        .x = x * g.scale,
                        .y = y * g.scale,
                        .scroll_x = dx * g.scale,
                        .scroll_y = dy * g.scale};
            g.mx = ev.x, g.my = ev.y;
            handle(&ev);
            settle(30);
        } else if (strcmp(cmd, "wait") == 0) {
            if (strcmp(rest, "idle") == 0) {
                settle(150);
                for (int i = 0; i < 400 && (g.jobs || !pool_idle(g.pool)); i++) settle(50);
                settle(100);
            } else {
                settle((u32)atoi(rest));
            }
        } else if (strcmp(cmd, "shot") == 0) {
            paint();
            paint();
            u8 *pixels = malloc((usize)g.w * (usize)g.h * 4);
            gfx_read_pixels(g.r, pixels);
            window_save_bmp(rest, pixels, g.w, g.h);
            free(pixels);
        } else if (strcmp(cmd, "menu") == 0) {
            static const char *const k_result[] = {"not found", "chosen", "disabled"};
            int res = window_menu_click(g.window, rest);
            printf("menu %s: %s\n", rest, k_result[CLAMP(res, 0, 2)]);
            settle(100);
        } else if (strcmp(cmd, "quit") == 0) {
            break;
        } else {
            fprintf(stderr, "rev: unknown script command: %s\n", cmd);
        }
    }
    arena_free(a);
}

int rev_main(int argc, char **argv) {
    g.frame = arena_new(MB(1));
    store_init();
    bool run_app = true;
    CliArgs args;
    int code = cli_main(argc, argv, &run_app, &args);
    if (!run_app) return code;

    int width = args.width ? args.width : 1280, height = args.height ? args.height : 820;
    g.script = args.script;
    g.hidden = g.script != NULL;
    const char *api = getenv("REV_API_BASE");
    snprintf(g.api_base, sizeof g.api_base, "%s", api && *api ? api : "https://api.github.com");

    g.window = window_open((WindowOptions){
        .title = REV_NAME, .width = width, .height = height, .hidden = g.hidden, .vsync = true});
    if (!g.window) return 1;
    g.r = gfx_new(window_surface(g.window));
    if (!g.r) return 1;
    window_size(g.window, &g.w, &g.h, &g.scale);
    if (!fonts_init()) {
        fprintf(stderr, "rev: no font could be loaded\n");
        return 1;
    }
    if (!g.hidden) {
        enum { ICON = 512 };
        u8 *icon = malloc(ICON * ICON * 4);
        ASSERT(icon);
        logo_icon(ICON, icon);
        window_set_icon(g.window, icon, ICON, ICON);
        free(icon);
    }
    g.pool = pool_new(0);
    pool_set_wake(g.pool, wake_main, g.window);

    config_reload();
    inbox_load();
    history_start();
    outbox_load();
    token_load();
    Tab inbox = {0};
    array_push(&inbox.hist, page_new(PG_INBOX));
    array_push(&g.tabs, inbox);
    ipc_listen();
    sync_connect();
    if (args.command)
        nav_local(args.local, strcmp(args.command, "open") == 0 ? LS_FILES : LS_REVIEW, true);

    g.timer = window_timer_add(g.window, 500);
    g.dirty = true;
    if (g.script) {
        run_script(g.script);
    } else {
        window_set_live_redraw(g.window, live_redraw, NULL);
        while (!g.quit) {
            Event ev;
            // Waiting for an event is not being busy: the watchdog of hangs is told.
            tel_main_busy();
            if (!g.dirty) {
                tel_set_activity("waiting for input");
                tel_main_idle();
            }
            bool got = window_wait(g.window, &ev, g.dirty ? 0 : -1);
            tel_main_busy();
            tel_set_activity("input");
            while (got) {
                handle(&ev);
                got = window_poll(g.window, &ev);
            }
            if (pool_run_main(g.pool)) g.dirty = true;
            if (g.dirty) paint();
        }
    }
    ipc_close();
    sync_shutdown();
    inbox_save();
    settings_save();
    status_shutdown();
    images_shutdown();
    agent_shutdown();
    pool_free(g.pool);
    window_close(g.window);
    return 0;
}
