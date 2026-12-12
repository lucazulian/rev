// config: settings.json and keymap.json opened in a tab to be edited, the defaults of the two
// shown beside them, and the two files read again when they change.
#include "app/app.h"

#include "platform/os.h"

#include <string.h>

static const char *const k_files[] = {"settings.json", "keymap.json"};
static i64 g_seen[2]; // when each file was last changed, as of the last reading

static i64 changed_at(u32 i) {
    FileInfo info = os_file_info(config_path(k_files[i]));
    return info.exists ? info.mtime_ns : 0;
}

void config_reload(void) {
    settings_load();
    keymap_load();
    for (u32 i = 0; i < 2; i++) g_seen[i] = changed_at(i);
    if (g.window) {
        apply_theme();
        menus_install();
    }
    g.dirty = true;
}

void config_poll(void) {
    for (u32 i = 0; i < 2; i++)
        if (changed_at(i) != g_seen[i]) {
            config_reload();
            // A tab showing a file shows what it now holds.
            for (u32 t = 0; t < g.tabs.len; t++)
                for (usize k = 0; k < g.tabs.items[t].hist.len; k++) {
                    Page *p = g.tabs.items[t].hist.items[k];
                    if (p->kind == PG_CONFIG) p->config_loaded = false;
                }
            return;
        }
}

static void config_read(Page *p) {
    p->config_loaded = true;
    ByteBuf text = {0};
    if (p->section == CFG_DEFAULT_SETTINGS) {
        settings_default_text(&text);
    } else if (p->section == CFG_DEFAULT_KEYMAP) {
        keymap_default_text(&text);
    } else {
        Arena *a = arena_new(KB(64));
        Str file;
        if (os_read_file(a, config_path(k_files[p->section]), &file))
            array_append(&text, (const u8 *)file.ptr, file.len);
        arena_free(a);
    }
    te_set(&p->comment, (Str){(char *)text.items, text.len});
    array_free(&text);
}

void config_open(u32 which) {
    if (!g.connected || which > CFG_DEFAULT_KEYMAP) return;
    g.overlay = OV_NONE;
    g.focus = 0;
    if (which <= CFG_KEYMAP && !os_file_info(config_path(k_files[which])).exists) {
        if (which == CFG_SETTINGS) {
            settings_write_file();
        } else {
            ByteBuf text = {0};
            keymap_template_text(&text);
            os_write_file(config_path(k_files[which]), (Str){(char *)text.items, text.len});
            array_free(&text);
        }
        g_seen[which] = changed_at(which);
    }
    for (u32 i = 1; i < g.tabs.len; i++) {
        const Tab *t = &g.tabs.items[i];
        const Page *p = t->hist.items[t->pos];
        if (p->kind == PG_CONFIG && p->section == which) {
            g.tab = i;
            return;
        }
    }
    Page *p = page_new(PG_CONFIG);
    p->section = (u8)which;
    nav_to(p, true);
}

void config_view(Page *p, RectF r) {
    if (p->section > CFG_DEFAULT_KEYMAP) return;
    if (!p->config_loaded) config_read(p);
    bool file = p->section <= CFG_KEYMAP;
    u64 id = ui_id("config", (u64)(usize)p);
    f32 head = px(44);
    draw_rect((RectF){r.x, r.y, r.w, head}, T.panel);
    draw_icon(file ? IC_PENCIL : IC_SETTINGS, r.x + px(16), r.y + px(13), px(16), T.dim);
    const char *title = file                                 ? config_path(k_files[p->section])
                        : p->section == CFG_DEFAULT_SETTINGS ? "Default Settings (read-only)"
                                                             : "Default Keymap (read-only)";
    f32 bx = r.x + r.w - px(16);
    if (file) {
        bx -= ui_button_w("Save", 's', MOD_CMD);
        if (p->section == CFG_SETTINGS) bx -= ui_button_w("Settings page", 0, 0) + px(6);
    }
    draw_text(F_MONO, text_fit(F_MONO, CS(title), bx - r.x - px(60)), r.x + px(42), r.y + px(11),
              T.text);
    if (file) {
        if (p->section == CFG_SETTINGS &&
            ui_button(&bx, r.y + px(9), "Settings page", 0, 0, BTN_PLAIN)) {
            nav_settings(SET_GENERAL);
            return;
        }
        if (ui_button(&bx, r.y + px(9), "Save", 's', MOD_CMD, BTN_PRIMARY)) {
            if (os_write_file(config_path(k_files[p->section]), te_str(&p->comment))) {
                ui_toast("Saved");
                // What the file cannot say is told by a message of its own.
                config_reload();
            } else {
                ui_toast("Could not write the file");
            }
            return;
        }
        if (g.focus == id && ui_key_any_focus(KEY_ESCAPE, 0)) g.focus = 0;
    }
    RectF body = {r.x, r.y + head, r.w, r.h - head};
    clip_push(body);
    ui_scroll(body, p->config_h, &p->scroll);
    f32 x = body.x + px(12), y = body.y + px(10) - p->scroll;
    if (file) {
        f32 h;
        te_area(&p->comment, id, x, y, body.w - px(24), 10, NULL, &h, true);
        p->config_h = h + px(60);
    } else {
        Str text = te_str(&p->comment);
        f32 line_h = fm(F_MONO).line_height;
        f32 y0 = y;
        while (text.len) {
            usize nl = str_find_char(text, '\n');
            Str line = nl == STR_NPOS ? text : str_sub(text, 0, nl);
            text = nl == STR_NPOS ? S("") : str_sub(text, nl + 1, text.len);
            if (g.painting && y + line_h > body.y && y < body.y + body.h) {
                Str t = str_trim(line);
                bool comment = t.len >= 2 && t.ptr[0] == '/' && t.ptr[1] == '/';
                draw_text(F_MONO, line, x, y, comment ? T.faint : T.text);
            }
            y += line_h;
        }
        p->config_h = y - y0 + px(60);
    }
    ui_scrollbar(body, p->config_h, p->scroll);
    clip_pop();
}
