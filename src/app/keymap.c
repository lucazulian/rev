// keymap: the keys as named actions, and the person's own keys from keymap.json.
//
// The interface tests keys where it draws (ui_key, ui_button), each action at the key it has by
// default. A key the person bound to an action is therefore turned, before the interface sees
// it, into that action's default key: the views never know that the keys were changed.
#include "app/app.h"

#include "base/json.h"
#include "platform/os.h"

#include <stdio.h>
#include <string.h>

// The default keys: a context ("" for anywhere), the key and the action it runs. Within a
// context an action is listed once for each key that runs it, the one to show first.
static const struct {
    const char *context, *keys, *action;
} k_defaults[] = {
    {"", "cmd-t", "new-tab"},
    {"", "cmd-o", "open-local-repository"},
    {"", "cmd-w", "close-tab"},
    {"", "cmd-shift-t", "reopen-closed-tab"},
    {"", "ctrl-tab", "next-tab"},
    {"", "ctrl-shift-tab", "previous-tab"},
    {"", "cmd-[", "back"},
    {"", "cmd-]", "forward"},
    {"", "cmd-1", "tab-1"},
    {"", "cmd-2", "tab-2"},
    {"", "cmd-3", "tab-3"},
    {"", "cmd-4", "tab-4"},
    {"", "cmd-5", "tab-5"},
    {"", "cmd-6", "tab-6"},
    {"", "cmd-7", "tab-7"},
    {"", "cmd-8", "tab-8"},
    {"", "cmd-9", "tab-9"},
    {"", "cmd-,", "open-settings"},
    {"", "cmd-r", "refresh"},
    {"", "cmd-shift-f", "search-in-repository"},
    {"", "cmd-q", "quit"},
    {"", "/", "toggle-shortcut-hints"},
    {"", "g", "go-to-section"},
    {"", "j", "next-row"},
    {"", "down", "next-row"},
    {"", "k", "previous-row"},
    {"", "up", "previous-row"},
    {"", "ctrl-k", "cursor-to-top"},
    {"", "ctrl-m", "cursor-to-middle"},
    {"", "ctrl-j", "cursor-to-bottom"},
    {"", "ctrl-d", "half-page-down"},
    {"", "ctrl-u", "half-page-up"},
    {"", "w", "switch-pane"},
    {"", "shift-a", "toggle-agent"},
    {"", "enter", "open"},
    {"", "cmd-enter", "open-in-new-tab"},

    {"inbox", "s", "toggle-preview"},
    {"inbox", "c", "open-changes"},
    {"inbox", "shift-d", "done"},
    {"inbox", "shift-l", "later"},
    {"inbox", "m", "item-menu"},
    {"inbox", "f", "filter-by-repository"},

    {"pull", "d", "discussion"},
    {"pull", "c", "changes"},
    {"pull", "o", "commits"},
    {"pull", "x", "checks"},
    {"pull", "n", "next-activity"},
    {"pull", "p", "previous-activity"},
    {"pull", "r", "write-comment"},
    {"pull", "shift-d", "done"},
    {"pull", "shift-l", "later"},
    {"pull", "shift-m", "merge"},
    {"pull", "shift-c", "reply-to-thread"},
    {"pull", "shift-s", "resolve-thread"},
    {"pull", "m", "item-menu"},

    {"diff", "1", "show-unreviewed"},
    {"diff", "2", "show-reviewed"},
    {"diff", "3", "show-all"},
    {"diff", "e", "toggle-unchanged-lines"},
    {"diff", "shift-r", "toggle-reviewed"},
    {"diff", "shift-c", "comment-on-line"},
    {"diff", "shift-s", "resolve-thread"},
    {"diff", "shift-e", "edit-or-suggest"},
    {"diff", "shift-x", "explain-with-agent"},
    {"diff", "shift-q", "ask-agent"},
    {"diff", "n", "next-thread"},
    {"diff", "p", "previous-thread"},
    {"diff", "r", "review"},

    {"files", "b", "toggle-blame"},
    {"files", "h", "file-history"},

    {"field", "cmd-enter", "send"},
    {"field", "cmd-p", "preview-markdown"},
    {"field", "cmd-s", "save"},
};

typedef struct Binding {
    char context[16];
    u32 key, mods;
    char action[48]; // "" when the key is unbound
} Binding;

static Binding g_defaults[ARRAY_LEN(k_defaults)];
static Array(Binding) g_user;
static bool g_ready;

bool keymap_parse_keys(Str s, u32 *key, u32 *mods) {
    *key = *mods = 0;
    for (;;) {
        static const struct {
            const char *name;
            u32 mod;
        } k_mods[] = {
            {"cmd-", MOD_CMD}, {"ctrl-", MOD_CTRL}, {"alt-", MOD_ALT}, {"shift-", MOD_SHIFT}};
        bool took = false;
        for (usize i = 0; i < ARRAY_LEN(k_mods); i++) {
            Str name = str_from_cstr(k_mods[i].name);
            // A modifier is followed by something: "cmd--" is Command and the minus key.
            if (s.len > name.len && str_starts_with(s, name)) {
                *mods |= k_mods[i].mod;
                s = str_sub(s, name.len, s.len);
                took = true;
                break;
            }
        }
        if (!took) break;
    }
    u32 k = key_from_name(s);
    if (k >= 'A' && k <= 'Z') k += 32;
    // One key only: a sequence of two ("cmd-k cmd-s") is not read.
    if (k == KEY_UNKNOWN || (s.len == 1 && ((u8)s.ptr[0] >= 0x80 || (u8)s.ptr[0] <= ' ')))
        return false;
    *key = k;
    return true;
}

const char *keymap_keys_name(u32 key, u32 mods) {
    char name[16];
    if (!key_to_name(key, name, sizeof name)) return "";
    // Outside macOS cmd is Control, and is written once.
    u32 rest = mods & ~(u32)MOD_CMD;
    return fmt("%s%s%s%s%s", (rest & MOD_CTRL) ? "ctrl-" : "", (rest & MOD_ALT) ? "alt-" : "",
               (mods & MOD_CMD) == MOD_CMD ? "cmd-" : "", (rest & MOD_SHIFT) ? "shift-" : "", name);
}

static void defaults_init(void) {
    if (g_ready) return;
    g_ready = true;
    for (usize i = 0; i < ARRAY_LEN(k_defaults); i++) {
        Binding *b = &g_defaults[i];
        snprintf(b->context, sizeof b->context, "%s", k_defaults[i].context);
        snprintf(b->action, sizeof b->action, "%s", k_defaults[i].action);
        bool ok = keymap_parse_keys(str_from_cstr(k_defaults[i].keys), &b->key, &b->mods);
        ASSERT(ok);
    }
}

// The contexts that apply now, the most particular first, "" last.
static u32 active_contexts(const char *out[4]) {
    u32 n = 0;
    if (g.focus) out[n++] = "field";
    const Page *p = page_cur();
    if (p) switch (p->kind) {
        case PG_INBOX:
            out[n++] = "inbox";
            break;
        case PG_ITEM:
            if (p->section != SEC_DISCUSSION) out[n++] = "diff";
            out[n++] = "pull";
            break;
        case PG_REPO:
            if (p->section == RS_FILES) out[n++] = "files";
            break;
        case PG_LOCAL:
            if (p->section == LS_REVIEW || p->section == LS_COMMITS) out[n++] = "diff";
            if (p->section == LS_FILES) out[n++] = "files";
            break;
        default:
            break;
        }
    out[n++] = "";
    return n;
}

static bool context_active(const char *context, const char *const *active, u32 n) {
    for (u32 i = 0; i < n; i++)
        if (strcmp(context, active[i]) == 0) return true;
    return false;
}

// The default key of an action where the keyboard now is.
static const Binding *default_of(const char *action, const char *const *active, u32 n) {
    for (u32 c = 0; c < n; c++)
        for (usize i = 0; i < ARRAY_LEN(g_defaults); i++)
            if (strcmp(g_defaults[i].context, active[c]) == 0 &&
                strcmp(g_defaults[i].action, action) == 0)
                return &g_defaults[i];
    return NULL;
}

// The action a default key runs where the keyboard now is.
static const Binding *default_at(u32 key, u32 mods, const char *const *active, u32 n) {
    for (u32 c = 0; c < n; c++)
        for (usize i = 0; i < ARRAY_LEN(g_defaults); i++)
            if (strcmp(g_defaults[i].context, active[c]) == 0 && g_defaults[i].key == key &&
                g_defaults[i].mods == mods)
                return &g_defaults[i];
    return NULL;
}

static bool action_exists(const char *action) {
    for (usize i = 0; i < ARRAY_LEN(g_defaults); i++)
        if (strcmp(g_defaults[i].action, action) == 0) return true;
    return false;
}

void keymap_load(void) {
    defaults_init();
    g_user.len = 0;
    Arena *a = arena_new(KB(64));
    Str text, error = {0};
    if (os_read_file(a, config_path("keymap.json"), &text)) {
        JsonValue *v = json_parse(a, text, &error);
        if (!v) {
            ui_toast("keymap.json: %.*s", (int)MIN(error.len, 160), error.ptr);
        } else if (v->type != JSON_ARRAY) {
            ui_toast("keymap.json: must be a list of groups");
        } else {
            for (u32 i = 0; i < v->item_count; i++) {
                const JsonValue *group = v->items[i];
                const JsonValue *bindings = json_get(group, "bindings");
                if (!bindings || bindings->type != JSON_OBJECT) continue;
                Str context = json_str(json_get(group, "context"), S(""));
                for (u32 k = 0; k < bindings->member_count; k++) {
                    Binding b = {0};
                    Str keys = bindings->members[k].key;
                    if (context.len >= sizeof b.context ||
                        !keymap_parse_keys(keys, &b.key, &b.mods)) {
                        ui_toast("keymap: cannot read \"%.*s\"", (int)MIN(keys.len, 60), keys.ptr);
                        continue;
                    }
                    memcpy(b.context, context.ptr, context.len);
                    // Anything that is not a name unbinds the key.
                    Str action = json_str(bindings->members[k].value, S(""));
                    if (action.len < sizeof b.action) memcpy(b.action, action.ptr, action.len);
                    array_push(&g_user, b);
                }
            }
        }
    }
    arena_free(a);
}

// The key last pressed that became another: its release becomes the release of that one, so
// that what is held (the lines selected for a comment) ends when the key is let go.
static u32 g_held_from, g_held_to;

bool keymap_translate(Event *ev) {
    defaults_init();
    if (ev->kind == EV_KEY_UP && g_held_from && ev->key == g_held_from) {
        ev->key = g_held_to;
        ev->key_char = 0;
        g_held_from = 0;
        return true;
    }
    if (ev->kind != EV_KEY_DOWN || !g.connected || g.overlay != OV_NONE) return true;
    // A text field takes the plain keys: they are text, not actions.
    if (g.focus && !(ev->mods & (MOD_CMD | MOD_CTRL))) return true;
    const char *active[4];
    u32 n = active_contexts(active);
    for (usize i = 0; i < g_user.len; i++) {
        const Binding *b = &g_user.items[i];
        // As the interface does: the key, or the character it types on this layout.
        bool same =
            (b->key == ev->key && b->mods == ev->mods) ||
            (ev->key_char && b->key == ev->key_char && (ev->mods & ~(u32)MOD_SHIFT) == b->mods);
        if (!same || !context_active(b->context, active, n)) continue;
        if (!b->action[0]) return false; // unbound
        // Already a key of that action: left as it is.
        const Binding *own = default_at(b->key, b->mods, active, n);
        if (own && strcmp(own->action, b->action) == 0) return true;
        const Binding *d = default_of(b->action, active, n);
        if (!d) {
            if (!action_exists(b->action)) ui_toast("unknown action \"%s\"", b->action);
            return false;
        }
        g_held_from = ev->key;
        g_held_to = d->key;
        ev->key = d->key;
        ev->mods = d->mods;
        ev->key_char = 0;
        return true;
    }
    return true;
}

static void shown(u32 *key, u32 *mods, const char *const *active, u32 n) {
    const Binding *d = default_at(*key, *mods, active, n);
    if (!d) return;
    // The first of the person's keys for the action; else the default, unless they took it.
    for (usize i = 0; i < g_user.len; i++) {
        const Binding *b = &g_user.items[i];
        if (context_active(b->context, active, n) && strcmp(b->action, d->action) == 0) {
            *key = b->key, *mods = b->mods;
            return;
        }
    }
    for (usize i = 0; i < g_user.len; i++) {
        const Binding *b = &g_user.items[i];
        if (context_active(b->context, active, n) && b->key == *key && b->mods == *mods) {
            *key = *mods = 0;
            return;
        }
    }
}

void keymap_shown(u32 *key, u32 *mods) {
    defaults_init();
    if (!g_user.len || g.overlay != OV_NONE) return;
    const char *active[4];
    u32 n = active_contexts(active);
    shown(key, mods, active, n);
}

void keymap_shown_anywhere(u32 *key, u32 *mods) {
    defaults_init();
    const char *active[1] = {""};
    if (g_user.len) shown(key, mods, active, 1);
}

// The default keys in the form of keymap.json: one group for each context, in the order they
// are tried.
void keymap_default_text(ByteBuf *out) {
    defaults_init();
    static const char *const k_order[] = {"field", "diff", "files", "inbox", "pull", ""};
    const char *head = "// The keys Rev has before keymap.json changes them. This is not a "
                       "file: copy a\n// binding from here into keymap.json to change it.\n[\n";
    array_append(out, (const u8 *)head, strlen(head));
    for (usize c = 0; c < ARRAY_LEN(k_order); c++) {
        const char *open =
            k_order[c][0] ? fmt("    {\n        \"context\": \"%s\",\n", k_order[c]) : "    {\n";
        array_append(out, (const u8 *)open, strlen(open));
        const char *b = "        \"bindings\": {\n";
        array_append(out, (const u8 *)b, strlen(b));
        for (usize i = 0; i < ARRAY_LEN(g_defaults); i++) {
            if (strcmp(g_defaults[i].context, k_order[c]) != 0) continue;
            const char *keys = keymap_keys_name(g_defaults[i].key, g_defaults[i].mods);
            const char *line = fmt("            \"%s%s\": \"%s\",\n",
                                   strcmp(keys, "\\") == 0 ? "\\" : "", keys, g_defaults[i].action);
            array_append(out, (const u8 *)line, strlen(line));
        }
        const char *close = "        },\n    },\n";
        array_append(out, (const u8 *)close, strlen(close));
    }
    array_append(out, (const u8 *)"]\n", 2);
}

void keymap_template_text(ByteBuf *out) {
    const char *text = "// Rev keymap. Bindings here win over the defaults; null unbinds a key.\n"
                       "// Open Default Keymap lists every key and the name of its action.\n"
                       "[\n"
                       "    {\n"
                       "        \"bindings\": {\n"
                       "            // \"cmd-shift-r\": \"refresh\"\n"
                       "        }\n"
                       "    },\n"
                       "    {\n"
                       "        \"context\": \"inbox\",\n"
                       "        \"bindings\": {\n"
                       "            // \"x\": \"done\"\n"
                       "        }\n"
                       "    }\n"
                       "]\n";
    array_append(out, (const u8 *)text, strlen(text));
}
