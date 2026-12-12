// config: settings.json and keymap.json opened in a tab to be edited as code (colors, numbered
// lines, what is wrong with the text said as it is typed), the defaults of the two shown
// beside them, and the two files read again when they change.
#include "app/app.h"

#include "platform/os.h"

#include <stdlib.h>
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

void config_colors(Str text, u8 *out) {
    memset(out, SYN_NONE, text.len);
    usize i = 0;
    while (i < text.len) {
        char c = text.ptr[i];
        if (c == '/' && i + 1 < text.len && text.ptr[i + 1] == '/') {
            usize e = i;
            while (e < text.len && text.ptr[e] != '\n') e++;
            memset(out + i, SYN_COMMENT, e - i);
            i = e;
        } else if (c == '/' && i + 1 < text.len && text.ptr[i + 1] == '*') {
            usize e = i + 2;
            while (e < text.len && !(text.ptr[e - 1] == '*' && text.ptr[e] == '/' && e > i + 2))
                e++;
            e = MIN(e + 1, text.len);
            memset(out + i, SYN_COMMENT, e - i);
            i = e;
        } else if (c == '"') {
            usize e = i + 1;
            while (e < text.len && text.ptr[e] != '"' && text.ptr[e] != '\n')
                e += text.ptr[e] == '\\' && e + 1 < text.len && text.ptr[e + 1] != '\n' ? 2 : 1;
            if (e < text.len && text.ptr[e] == '"') e++;
            e = MIN(e, text.len);
            // A string before a colon is a key.
            usize k = e;
            while (k < text.len && (text.ptr[k] == ' ' || text.ptr[k] == '\t')) k++;
            memset(out + i, k < text.len && text.ptr[k] == ':' ? SYN_FUNC : SYN_STRING, e - i);
            i = e;
        } else if ((c >= '0' && c <= '9') || (c == '-' && i + 1 < text.len &&
                                              text.ptr[i + 1] >= '0' && text.ptr[i + 1] <= '9')) {
            usize e = i + 1;
            while (e < text.len && ((text.ptr[e] >= '0' && text.ptr[e] <= '9') ||
                                    text.ptr[e] == '.' || text.ptr[e] == 'e' ||
                                    text.ptr[e] == 'E' || text.ptr[e] == '+' || text.ptr[e] == '-'))
                e++;
            memset(out + i, SYN_NUMBER, e - i);
            i = e;
        } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
            usize e = i;
            while (e < text.len && ((text.ptr[e] >= 'a' && text.ptr[e] <= 'z') ||
                                    (text.ptr[e] >= 'A' && text.ptr[e] <= 'Z')))
                e++;
            Str word = str_sub(text, i, e);
            if (str_eq(word, S("true")) || str_eq(word, S("false")) || str_eq(word, S("null")))
                memset(out + i, SYN_KEYWORD, e - i);
            i = e;
        } else {
            i++;
        }
    }
}

static const JsonValue *member(const JsonValue *object, Str key) {
    if (!object || object->type != JSON_OBJECT) return NULL;
    for (u32 i = 0; i < object->member_count; i++)
        if (str_eq(object->members[i].key, key)) return object->members[i].value;
    return NULL;
}

// The keys of settings.json Rev does not read: those of the top level, and those inside an
// object whose keys are fixed (the default of it names them all). Found by the colors, which
// know a key from a string and a comment from both.
typedef Array(ConfigNote) ConfigNotes;

static void unknown_keys(Arena *arena, Str text, ConfigNotes *notes) {
    ByteBuf def = {0};
    settings_default_text(&def);
    const JsonValue *known = json_parse(arena, (Str){(char *)def.items, def.len}, NULL);
    array_free(&def);
    if (!known) return;
    u8 *styles = arena_push(arena, text.len + 1, 1);
    config_colors(text, styles);
    char stack[8];
    u32 depth = 0, line = 1;
    const JsonValue *inside = NULL; // the default of the top-level key we are in
    for (usize i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (c == '\n') line++;
        if (styles[i] == SYN_NONE && (c == '{' || c == '[')) {
            if (depth < ARRAY_LEN(stack)) stack[depth] = c;
            depth++;
        } else if (styles[i] == SYN_NONE && (c == '}' || c == ']')) {
            if (depth) depth--;
        } else if (styles[i] == SYN_FUNC && (i == 0 || styles[i - 1] != SYN_FUNC)) {
            usize e = i + 1;
            while (e < text.len && styles[e] == SYN_FUNC) e++;
            if (e - i < 2) continue;
            Str key = str_sub(text, i + 1, e - 1);
            if (depth == 1) {
                inside = member(known, key);
                if (inside) continue;
            } else if (depth == 2 && stack[1] == '{' && inside && inside->type == JSON_OBJECT &&
                       inside->member_count) {
                if (member(inside, key)) continue;
            } else {
                continue;
            }
            array_push(notes,
                       ((ConfigNote){line, false,
                                     str_fmt(arena, "\"%.*s\" is not a setting: it is ignored",
                                             (int)MIN(key.len, 60), key.ptr)}));
            if (notes->len >= 20) return;
        }
    }
}

u32 config_check(Arena *arena, u32 which, Str text, ConfigNote **out) {
    ConfigNotes notes = {0};
    Str error = {0};
    const JsonValue *v = json_parse(arena, text, &error);
    if (!v) {
        // "line 3, column 7: expected ':'"
        u32 line = 0;
        if (str_starts_with(error, S("line ")))
            for (usize i = 5; i < error.len && error.ptr[i] >= '0' && error.ptr[i] <= '9'; i++)
                line = MIN(line * 10 + (u32)(error.ptr[i] - '0'), 10000000u);
        array_push(&notes, ((ConfigNote){MAX(line, 1), true, error.len ? error : S("not JSON")}));
    } else if (which == CFG_SETTINGS && v->type != JSON_OBJECT) {
        array_push(&notes, ((ConfigNote){1, true, S("the settings must be an object: { }")}));
    } else if (which == CFG_KEYMAP && v->type != JSON_ARRAY) {
        array_push(&notes, ((ConfigNote){1, true, S("the keymap must be a list of groups: [ ]")}));
    } else if (which == CFG_SETTINGS) {
        unknown_keys(arena, text, &notes);
    }
    ConfigNote *copy =
        arena_push(arena, (notes.len + 1) * sizeof(ConfigNote), _Alignof(ConfigNote));
    if (notes.len) memcpy(copy, notes.items, notes.len * sizeof(ConfigNote));
    u32 n = (u32)notes.len;
    array_free(&notes);
    *out = copy;
    return n;
}

// The notes of the text last looked at: checked again only when it changes.
static struct {
    const Page *page;
    u64 hash;
    Arena *arena;
    ConfigNote *notes;
    u32 count;
} g_check;
static usize g_followed; // where the cursor was when the view last followed it

static u32 notes_of(const Page *p, Str text, ConfigNote **out) {
    u64 hash = 1469598103934665603ull ^ text.len;
    for (usize i = 0; i < text.len; i++) hash = (hash ^ (u8)text.ptr[i]) * 1099511628211ull;
    if (g_check.page != p || g_check.hash != hash || !g_check.arena) {
        if (g_check.arena) arena_free(g_check.arena);
        g_check.arena = arena_new(KB(64));
        g_check.page = p;
        g_check.hash = hash;
        g_check.count = config_check(g_check.arena, p->section, text, &g_check.notes);
    }
    *out = g_check.notes;
    return g_check.count;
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
    }
    draw_rect((RectF){r.x, r.y + head, r.w, px(1)}, T.border);
    // What is wrong with the text, in a strip at the bottom: a click goes to the line.
    Str text = te_str(&p->comment);
    ConfigNote *notes = NULL;
    u32 count = file ? notes_of(p, text, &notes) : 0;
    u32 shown = MIN(count, 4);
    f32 row = fm(F_SMALL).line_height + px(8);
    f32 foot = row * (f32)MAX(shown, 1) + px(8);
    RectF strip = {r.x, r.y + r.h - foot, r.w, foot};
    draw_rect(strip, T.panel);
    draw_rect((RectF){strip.x, strip.y, strip.w, px(1)}, T.border);
    f32 ny = strip.y + px(5);
    if (!count) {
        const char *ok = file ? "No problems" : "Read-only: copy a key from here into the file";
        if (file) draw_icon(IC_CHECK, strip.x + px(14), ny + px(3), px(14), T.green);
        draw_text(F_SMALL, CS(ok), strip.x + (file ? px(36) : px(16)), ny + px(4), T.dim);
    }
    for (u32 i = 0; i < shown; i++, ny += row) {
        const ConfigNote *note = &notes[i];
        RectF nr = {strip.x, ny, strip.w, row};
        if (ui_hover(nr)) draw_rect(nr, T.hover);
        Color c = note->error ? T.red : T.yellow;
        draw_icon(IC_WARN, strip.x + px(14), ny + px(3), px(14), c);
        const char *more =
            i + 1 == shown && count > shown ? fmt("  (and %u more)", count - shown) : "";
        // The message of a text that is not JSON already names its line.
        const char *what = note->error && str_starts_with(note->text, S("line "))
                               ? fmt("%.*s%s", STR_ARG(note->text), more)
                               : fmt("line %u: %.*s%s", note->line, STR_ARG(note->text), more);
        draw_text(F_SMALL, text_fit(F_SMALL, CS(what), strip.w - px(52)), strip.x + px(36),
                  ny + px(4), note->error ? T.red : T.text);
        if (ui_click(nr)) {
            usize at = 0;
            for (u32 line = 1; line < note->line && at < text.len; at++)
                if (text.ptr[at] == '\n') line++;
            p->comment.cur = p->comment.anchor = MIN(at, text.len);
            g_followed = (usize)-1;
            ui_focus(id);
        }
    }
    RectF body = {r.x, r.y + head + px(1), r.w, r.h - head - px(1) - foot};
    draw_rect(body, T.input);
    clip_push(body);
    ui_scroll(body, p->config_h, &p->scroll);
    u8 *styles = arena_push(g.frame, text.len + 1, 1);
    config_colors(text, styles);
    CodeMark *marks = arena_push(g.frame, (count + 1) * sizeof(CodeMark), _Alignof(CodeMark));
    for (u32 i = 0; i < count; i++) marks[i] = (CodeMark){notes[i].line, notes[i].error};
    f32 h, cursor_y, lh = fm(F_MONO).line_height;
    te_code(&p->comment, id, body.x, body.y - p->scroll, body.w - px(10), !file, styles, marks,
            count, &h, &cursor_y);
    p->config_h = h + px(60);
    // The view follows the cursor when it moved, and only then: the wheel is left alone.
    if (g.focus == id && p->comment.cur != g_followed) {
        g_followed = p->comment.cur;
        f32 was = p->scroll;
        if (cursor_y < body.y + lh) p->scroll -= body.y + lh - cursor_y;
        if (cursor_y + 2 * lh > body.y + body.h) p->scroll += cursor_y + 2 * lh - body.y - body.h;
        p->scroll = MAX(0, p->scroll);
        if (p->scroll != was) g.dirty = true;
    }
    ui_scrollbar(body, p->config_h, p->scroll);
    clip_pop();
}
