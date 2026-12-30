// store: what Rev keeps on disk, all under one folder: the settings, the inbox, the outbox,
// the token, draft comments, and the threads of local reviews.
#include "app/app.h"

#include "platform/os.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void mkdirs(const char *path) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0700);
            *p = '/';
        }
    mkdir(tmp, 0700);
}

void store_init(void) {
    const char *over = getenv("REV_DATA_DIR");
    const char *home = getenv("HOME");
    if (!home) home = "/tmp";
    if (over && *over) {
        snprintf(g.data_dir, sizeof g.data_dir, "%s", over);
    } else {
#ifdef __APPLE__
        snprintf(g.data_dir, sizeof g.data_dir, "%s/Library/Application Support/Rev", home);
#else
        const char *xdg = getenv("XDG_DATA_HOME");
        if (xdg && *xdg)
            snprintf(g.data_dir, sizeof g.data_dir, "%s/rev", xdg);
        else
            snprintf(g.data_dir, sizeof g.data_dir, "%s/.local/share/rev", home);
#endif
    }
    mkdirs(g.data_dir);
    // The configuration folder, where the person's own files are. With a data folder given
    // and no configuration folder, it is inside the data folder, so that a test or a demo
    // that names a throwaway data folder never reads the person's settings.
    const char *config = getenv("REV_CONFIG_DIR");
    const char *xdg_config = getenv("XDG_CONFIG_HOME");
    if (config && *config)
        snprintf(g.config_dir, sizeof g.config_dir, "%s", config);
    else if (over && *over)
        snprintf(g.config_dir, sizeof g.config_dir, "%s/config", over);
    else if (xdg_config && *xdg_config)
        snprintf(g.config_dir, sizeof g.config_dir, "%s/rev", xdg_config);
    else
        snprintf(g.config_dir, sizeof g.config_dir, "%s/.config/rev", home);
    mkdirs(g.config_dir);
    static const char *const subs[] = {"cache", "repos", "review", "drafts", "threads", "ipc"};
    for (u32 i = 0; i < ARRAY_LEN(subs); i++) {
        char p[1100];
        snprintf(p, sizeof p, "%s/%s", g.data_dir, subs[i]);
        mkdirs(p);
    }
}

const char *store_path(const char *name) {
    return fmt("%s/%s", g.data_dir, name);
}

const char *config_path(const char *name) {
    return fmt("%s/%s", g.config_dir, name);
}

// The files whose last write failed, by the hash of their path: the person is told once for
// each, not at every save of a file that is written again and again.
static u64 g_unsaved[16];

bool store_write(const char *path, Str data) {
    u64 key = hash_cstr(path);
    u32 known = ARRAY_LEN(g_unsaved), spare = 0;
    for (u32 i = 0; i < ARRAY_LEN(g_unsaved); i++) {
        if (g_unsaved[i] == key) known = i;
        if (!g_unsaved[i]) spare = i;
    }
    if (os_write_file(path, data)) {
        if (known < ARRAY_LEN(g_unsaved)) g_unsaved[known] = 0;
        return true;
    }
    int why = errno;
    if (known == ARRAY_LEN(g_unsaved)) {
        g_unsaved[spare] = key;
        const char *name = strrchr(path, '/');
        ui_toast("Could not save %s: %s", name ? name + 1 : path, strerror(why));
    }
    errno = why;
    return false;
}

static void jcopy(char *out, usize cap, const JsonValue *v) {
    copy_str(out, cap, json_str(v, S("")));
}

static void wstr(JsonWriter *w, const char *key, const char *value) {
    json_key(w, key);
    json_write_str(w, str_from_cstr(value ? value : ""));
}

static void wint(JsonWriter *w, const char *key, i64 value) {
    json_key(w, key);
    json_write_int(w, value);
}

static void wbool(JsonWriter *w, const char *key, bool value) {
    json_key(w, key);
    json_write_bool(w, value);
}

static JsonValue *read_json(Arena *arena, const char *path) {
    Str text;
    if (!os_read_file(arena, path, &text)) return NULL;
    return json_parse(arena, text, NULL);
}

// --- settings ---------------------------------------------------------------------------------

static void settings_defaults(Settings *s) {
    *s = (Settings){.own_pulls = true,
                    .own_issues = false,
                    .download_agents = true,
                    .status_bar = true,
                    .menu_bar_icon = true,
                    .telemetry = {.hang_ms = 2000, .status_bar = true},
                    .notifications = true,
                    .preview = true,
                    .theme = THEME_DARK};
    snprintf(s->editor, sizeof s->editor, "code -g {file}:{line}");
    s->group_count = 2;
    s->groups[0] = (Group){.name = "Requires me", .notify = true, .count = true, .rule_count = 1};
    s->groups[0].rules[0] = (Rule){.new_ping = PING_MENTION | PING_REVIEW | PING_TEAM};
    s->groups[1] = (Group){.name = "Everything else", .notify = false, .count = true};
}

// "theme": a name, or { "mode": "system", "light": NAME, "dark": NAME }. A number is what
// earlier versions wrote. False when it names a theme Rev does not have.
static bool read_theme(const JsonValue *v, u8 *theme) {
    if (!v) return true;
    if (v->type == JSON_NUMBER) {
        i64 n = json_int(v, THEME_DARK);
        if (n >= THEME_SYSTEM && n <= THEME_LIGHT) *theme = (u8)n;
        return true;
    }
    if (v->type == JSON_OBJECT) {
        Str mode = json_str(json_get(v, "mode"), S("system"));
        Str light = json_str(json_get(v, "light"), S("rev-light"));
        Str dark = json_str(json_get(v, "dark"), S("rev-dark"));
        if (!str_eq(light, S("rev-light")) || !str_eq(dark, S("rev-dark"))) return false;
        *theme = str_eq(mode, S("light"))  ? THEME_LIGHT
                 : str_eq(mode, S("dark")) ? THEME_DARK
                                           : THEME_SYSTEM;
        return true;
    }
    if (v->type != JSON_STRING) return true; // a value of the wrong type is ignored
    if (str_eq(v->string, S("rev-dark")))
        *theme = THEME_DARK;
    else if (str_eq(v->string, S("rev-light")))
        *theme = THEME_LIGHT;
    else
        return false;
    return true;
}

// The settings in an object; what it leaves out keeps the value it has.
static void read_settings(const JsonValue *v, Settings *s) {
    s->own_pulls = json_bool(json_get(v, "own_pulls"), s->own_pulls);
    s->own_issues = json_bool(json_get(v, "own_issues"), s->own_issues);
    s->download_agents = json_bool(json_get(v, "download_agents"), s->download_agents);
    s->status_bar = json_bool(json_get(v, "status_bar"), s->status_bar);
    s->menu_bar_icon = json_bool(json_get(v, "menu_bar_icon"), s->menu_bar_icon);
    // "telemetry": true, or { "metrics": true, "diagnostics": true, "hang_ms": 2000, ... }
    const JsonValue *tel = json_get(v, "telemetry");
    if (tel && tel->type == JSON_BOOL)
        s->telemetry.metrics = s->telemetry.diagnostics = tel->boolean;
    if (tel && tel->type == JSON_OBJECT) {
        s->telemetry.metrics = json_bool(json_get(tel, "metrics"), s->telemetry.metrics);
        s->telemetry.diagnostics =
            json_bool(json_get(tel, "diagnostics"), s->telemetry.diagnostics);
        s->telemetry.status_bar = json_bool(json_get(tel, "status_bar"), s->telemetry.status_bar);
        i64 hang = json_int(json_get(tel, "hang_ms"), s->telemetry.hang_ms);
        s->telemetry.hang_ms = hang <= 0 ? 0 : (u32)CLAMP(hang, 100, 600000);
    }
    s->notifications = json_bool(json_get(v, "notifications"), s->notifications);
    if (!read_theme(json_get(v, "theme"), &s->theme))
        ui_toast("theme \"%.*s\" not found",
                 (int)MIN(json_str(json_get(v, "theme"), S("")).len, 60),
                 json_str(json_get(v, "theme"), S("")).ptr);
    if (json_get(v, "editor")) jcopy(s->editor, sizeof s->editor, json_get(v, "editor"));
    JsonValue *groups = json_get(v, "groups");
    if (groups && groups->type == JSON_ARRAY && groups->item_count) {
        s->group_count = 0;
        for (u32 i = 0; i < groups->item_count && s->group_count < MAX_GROUPS; i++) {
            JsonValue *gv = groups->items[i];
            Group *gr = &s->groups[s->group_count++];
            *gr = (Group){0};
            jcopy(gr->name, sizeof gr->name, json_get(gv, "name"));
            gr->notify = json_bool(json_get(gv, "notify"), false);
            gr->count = json_bool(json_get(gv, "count"), true);
            JsonValue *rules = json_get(gv, "rules");
            for (u32 k = 0; rules && k < rules->item_count && gr->rule_count < MAX_RULES; k++) {
                JsonValue *rv = rules->items[k];
                Rule *r = &gr->rules[gr->rule_count++];
                jcopy(r->repos, sizeof r->repos, json_get(rv, "repos"));
                jcopy(r->authors, sizeof r->authors, json_get(rv, "authors"));
                r->type = (u8)json_int(json_get(rv, "type"), 0);
                r->item_ping = (u8)json_int(json_get(rv, "item_ping"), 0);
                r->new_ping = (u8)json_int(json_get(rv, "new_ping"), 0);
            }
        }
        // The last group is the fallback.
        s->groups[s->group_count - 1].rule_count = 0;
    }
}

// What Rev itself remembers, apart from the settings a person writes: read from state.json,
// or from the settings file of an earlier version, which held both.
static void read_state(const JsonValue *v, Settings *s) {
    s->preview = json_bool(json_get(v, "preview"), s->preview);
    f64 width = json_num(json_get(v, "agent_width"), 0);
    s->agent_width = width >= 200 && width <= 4000 ? (f32)width : 0;
    s->recent_count = s->large_ok_count = 0;
    JsonValue *recent = json_get(v, "recent");
    for (u32 i = 0; recent && i < recent->item_count && i < ARRAY_LEN(s->recent); i++)
        jcopy(s->recent[s->recent_count++], sizeof s->recent[0], recent->items[i]);
    JsonValue *large = json_get(v, "large_ok");
    for (u32 i = 0; large && i < large->item_count && i < ARRAY_LEN(s->large_ok); i++)
        jcopy(s->large_ok[s->large_ok_count++], sizeof s->large_ok[0], large->items[i]);
}

// The settings as the text of settings.json.
// "command": ["program", "word"...] as words that end with NULL; NULL when it is not that.
static char **words_of(const JsonValue *v) {
    if (!v || v->type != JSON_ARRAY || !v->item_count || v->item_count > 64) return NULL;
    char **out = calloc(v->item_count + 1, sizeof *out);
    ASSERT(out);
    for (u32 i = 0; i < v->item_count; i++) {
        Str s = json_str(v->items[i], S(""));
        if (v->items[i]->type != JSON_STRING || memchr(s.ptr ? s.ptr : "", 0, s.len) ||
            (i == 0 && !s.len)) {
            for (u32 k = 0; k < i; k++) free(out[k]);
            free(out);
            return NULL;
        }
        out[i] = strndup(s.ptr ? s.ptr : "", s.len);
        ASSERT(out[i]);
    }
    return out;
}

// { "NAME": "value" } as NAME=value. A value "$OTHER" is taken from Rev's own environment,
// so that a secret need not be written in the settings.
static char **env_of(const JsonValue *v) {
    u32 count = v && v->type == JSON_OBJECT ? MIN(v->member_count, 64) : 0;
    char **out = calloc(count + 1, sizeof *out);
    ASSERT(out);
    u32 n = 0;
    for (u32 i = 0; i < count; i++) {
        Str key = v->members[i].key, value = json_str(v->members[i].value, S(""));
        if (!key.len || memchr(key.ptr, '=', key.len) || memchr(key.ptr, 0, key.len) ||
            memchr(value.ptr ? value.ptr : "", 0, value.len))
            continue;
        const char *text = str_cstr(g.frame, value);
        if (text[0] == '$') text = getenv(text + 1);
        if (!text) continue;
        Str line = sfmt("%.*s=%s", STR_ARG(key), text);
        out[n] = strndup(line.ptr, line.len);
        ASSERT(out[n]);
        n++;
    }
    return out;
}

static void agents_free(void) {
    for (usize i = 0; i < g.agents.len; i++) {
        AgentDef *d = &g.agents.items[i];
        for (char **w = d->argv; w && *w; w++) free(*w);
        for (char **w = d->env; w && *w; w++) free(*w);
        free(d->argv);
        free(d->env);
    }
    g.agents.len = 0;
    free(g.agents_json);
    g.agents_json = NULL;
}

static void free_words(char **w) {
    for (char **p = w; p && *p; p++) free(*p);
    free(w);
}

static void mcp_free(void) {
    for (usize i = 0; i < g.mcp.len; i++) {
        free_words(g.mcp.items[i].argv);
        free_words(g.mcp.items[i].env);
        free_words(g.mcp.items[i].tools);
    }
    g.mcp.len = 0;
    free(g.mcp_json);
    g.mcp_json = NULL;
}

// "mcp" of settings.json: { "name": { "command": [...], "env": {...}, "tools": [...] } }.
// Without "tools", Rev Agent is offered none of the server's tools.
static void read_mcp(const JsonValue *v) {
    mcp_free();
    const JsonValue *mcp = v ? json_get(v, "mcp") : NULL;
    for (u32 i = 0; mcp && mcp->type == JSON_OBJECT && i < mcp->member_count && i < 16; i++) {
        Str name = mcp->members[i].key;
        const JsonValue *entry = mcp->members[i].value, *tools = json_get(entry, "tools");
        McpDef d = {.argv = words_of(json_get(entry, "command"))};
        if (!d.argv || !name.len || memchr(name.ptr, 0, name.len)) {
            free_words(d.argv);
            ui_toast("mcp: \"%.*s\" needs a \"command\" that is a list of words",
                     (int)MIN(name.len, 60), name.ptr);
            continue;
        }
        d.tools = words_of(tools);
        if (tools && !(tools->type == JSON_ARRAY && (d.tools || !tools->item_count)))
            ui_toast("mcp: the \"tools\" of \"%.*s\" must be a list of names",
                     (int)MIN(name.len, 60), name.ptr);
        d.env = env_of(json_get(entry, "env"));
        copy_str(d.name, sizeof d.name, name);
        array_push(&g.mcp, d);
    }
    if (mcp && mcp->type == JSON_OBJECT && mcp->member_count) {
        ByteBuf text = {0};
        JsonWriter w = json_writer(&text);
        json_write_value(&w, mcp);
        array_push(&text, 0);
        g.mcp_json = (char *)text.items;
    }
}

// "ai" and "agents" of settings.json (v may be NULL: the defaults). Claude Agent is always
// among the agents, as the program claude-agent-acp that Rev finds or downloads, unless an
// entry has its name.
static void read_agents(const JsonValue *v) {
    ai_config_load(&g.ai, v ? json_get(v, "ai") : NULL);
    read_mcp(v);
    agents_free();
    const JsonValue *agents = v ? json_get(v, "agents") : NULL;
    bool claude = false;
    for (u32 i = 0; agents && agents->type == JSON_OBJECT && i < agents->member_count; i++) {
        Str name = agents->members[i].key;
        AgentDef d = {.argv = words_of(json_get(agents->members[i].value, "command"))};
        if (!d.argv || !name.len) {
            if (d.argv) {
                for (char **w = d.argv; *w; w++) free(*w);
                free(d.argv);
            }
            ui_toast("agents: \"%.*s\" needs a \"command\" that is a list of words",
                     (int)MIN(name.len, 60), name.ptr);
            continue;
        }
        d.env = env_of(json_get(agents->members[i].value, "env"));
        copy_str(d.name, sizeof d.name, name);
        claude |= strcmp(d.name, "Claude Agent") == 0;
        array_push(&g.agents, d);
    }
    if (agents && agents->type == JSON_OBJECT && agents->member_count) {
        ByteBuf text = {0};
        JsonWriter w = json_writer(&text);
        json_write_value(&w, agents);
        array_push(&text, 0);
        g.agents_json = (char *)text.items;
    }
    if (!claude) {
        AgentDef d = {.name = "Claude Agent", .builtin = true};
        d.argv = calloc(2, sizeof *d.argv);
        d.env = calloc(1, sizeof *d.env);
        ASSERT(d.argv && d.env);
        d.argv[0] = strdup("claude-agent-acp");
        ASSERT(d.argv[0]);
        array_push(&g.agents, d);
    }
}

static void write_settings(ByteBuf *out, const Settings *s, const char *comment) {
    array_append(out, (const u8 *)comment, strlen(comment));
    JsonWriter w = json_writer_pretty(out, 4);
    json_begin_object(&w);
    json_key(&w, "theme");
    if (s->theme == THEME_SYSTEM) {
        json_begin_object(&w);
        wstr(&w, "mode", "system");
        wstr(&w, "light", "rev-light");
        wstr(&w, "dark", "rev-dark");
        json_end_object(&w);
    } else {
        json_write_str(&w, s->theme == THEME_LIGHT ? S("rev-light") : S("rev-dark"));
    }
    wstr(&w, "editor", s->editor);
    wbool(&w, "notifications", s->notifications);
    wbool(&w, "own_pulls", s->own_pulls);
    wbool(&w, "own_issues", s->own_issues);
    json_key(&w, "groups");
    json_begin_array(&w);
    for (u32 i = 0; i < s->group_count; i++) {
        const Group *gr = &s->groups[i];
        json_begin_object(&w);
        wstr(&w, "name", gr->name);
        wbool(&w, "notify", gr->notify);
        wbool(&w, "count", gr->count);
        json_key(&w, "rules");
        json_begin_array(&w);
        for (u32 k = 0; k < gr->rule_count; k++) {
            const Rule *r = &gr->rules[k];
            json_begin_object(&w);
            wstr(&w, "repos", r->repos);
            wstr(&w, "authors", r->authors);
            wint(&w, "type", r->type);
            wint(&w, "item_ping", r->item_ping);
            wint(&w, "new_ping", r->new_ping);
            json_end_object(&w);
        }
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    // The agent. In the defaults, the "ai" of a file that has none and no agent.
    bool defaults = s != &g.settings;
    AiConfig standard = {0};
    if (defaults) ai_config_default(&standard);
    json_key(&w, "ai");
    json_begin_object(&w);
    ai_config_write(&w, defaults ? &standard : &g.ai);
    json_end_object(&w);
    wbool(&w, "download_agents", s->download_agents);
    wbool(&w, "status_bar", s->status_bar);
    wbool(&w, "menu_bar_icon", s->menu_bar_icon);
    json_key(&w, "telemetry");
    json_begin_object(&w);
    wbool(&w, "metrics", s->telemetry.metrics);
    wbool(&w, "diagnostics", s->telemetry.diagnostics);
    json_key(&w, "hang_ms");
    json_write_int(&w, s->telemetry.hang_ms);
    wbool(&w, "status_bar", s->telemetry.status_bar);
    json_end_object(&w);
    json_key(&w, "agents");
    Str error;
    const JsonValue *agents =
        !defaults && g.agents_json ? json_parse(g.frame, CS(g.agents_json), &error) : NULL;
    if (agents) {
        json_write_value(&w, agents);
    } else {
        json_begin_object(&w);
        json_end_object(&w);
    }
    json_key(&w, "mcp");
    const JsonValue *mcp =
        !defaults && g.mcp_json ? json_parse(g.frame, CS(g.mcp_json), &error) : NULL;
    if (mcp) {
        json_write_value(&w, mcp);
    } else {
        json_begin_object(&w);
        json_end_object(&w);
    }
    json_end_object(&w);
    array_push(out, '\n');
}

#define SETTINGS_COMMENT "// Rev settings. Saved changes apply at once.\n"

void settings_default_text(ByteBuf *out) {
    Settings *s = malloc(sizeof *s);
    ASSERT(s);
    settings_defaults(s);
    write_settings(out, s,
                   "// The settings Rev uses when settings.json leaves a key out. This "
                   "is not a file:\n// copy a key from here into settings.json to "
                   "change it.\n");
    free(s);
}

// The text settings.json has when it says what the settings now are: compared before writing,
// so that a file the person wrote, with its comments, is only replaced when a setting changed.
static ByteBuf g_settings_text;

static void remember_settings_text(void) {
    g_settings_text.len = 0;
    write_settings(&g_settings_text, &g.settings, SETTINGS_COMMENT);
}

// The settings.json there is could not be understood: it holds what the person wrote, which
// the defaults used meanwhile must not replace. What was refused is kept, to say so once.
static bool g_settings_unread;
static ByteBuf g_settings_refused;

void settings_load(void) {
    settings_defaults(&g.settings);
    g_settings_unread = false;
    g_settings_refused.len = 0;
    Arena *a = arena_new(KB(64));
    const char *path = config_path("settings.json");
    bool old_place = false;
    if (!os_file_info(path).exists && os_file_info(store_path("settings.json")).exists) {
        // An earlier version kept the settings, and what Rev remembers, in the data folder.
        path = store_path("settings.json");
        old_place = true;
    }
    Str text, error = {0};
    bool agents_read = false;
    if (os_read_file(a, path, &text)) {
        JsonValue *v = json_parse(a, text, &error);
        if (v && v->type == JSON_OBJECT) {
            read_agents(v);
            agents_read = true;
            read_settings(v, &g.settings);
            if (old_place) read_state(v, &g.settings);
        } else if (v) {
            g_settings_unread = true;
            ui_toast("settings.json: must be an object");
        } else {
            g_settings_unread = true;
            ui_toast("settings.json: %.*s", (int)MIN(error.len, 160), error.ptr);
        }
    } else if (os_file_info(path).exists) {
        g_settings_unread = true;
        ui_toast("settings.json could not be read: %s", strerror(errno));
    }
    if (!agents_read) read_agents(NULL);
    if (!old_place) {
        JsonValue *state = read_json(a, store_path("state.json"));
        if (state && state->type == JSON_OBJECT) read_state(state, &g.settings);
    }
    arena_free(a);
    // The old file goes only when it was understood and the new ones hold what it said: a
    // file that could not be read, or could not be moved, is still there at the next start.
    if (old_place && agents_read && settings_write_file())
        os_remove_file(store_path("settings.json"));
    else
        remember_settings_text();
}

bool settings_write_file(void) {
    g_settings_text.len = 0;
    return settings_save();
}

bool settings_save(void) {
    const Settings *s = &g.settings;
    ByteBuf out = {0};
    write_settings(&out, s, SETTINGS_COMMENT);
    bool ok = true;
    bool changed =
        out.len != g_settings_text.len || memcmp(out.items, g_settings_text.items, out.len) != 0;
    if (changed && g_settings_unread) {
        ok = false;
        if (out.len != g_settings_refused.len ||
            memcmp(out.items, g_settings_refused.items, out.len) != 0) {
            g_settings_refused.len = 0;
            array_append(&g_settings_refused, out.items, out.len);
            ui_toast("Not saved: settings.json could not be read, and is left as it is. "
                     "Correct it first (Open Settings)");
        }
    } else if (changed) {
        ok = store_write(config_path("settings.json"), (Str){(char *)out.items, out.len});
        // A file that was not written is written again at the next save.
        if (ok) remember_settings_text();
    }
    out.len = 0;
    JsonWriter w = json_writer_pretty(&out, 2);
    json_begin_object(&w);
    wbool(&w, "preview", s->preview);
    json_key(&w, "agent_width");
    json_write_int(&w, (i64)s->agent_width);
    json_key(&w, "recent");
    json_begin_array(&w);
    for (u32 i = 0; i < s->recent_count; i++) json_write_str(&w, str_from_cstr(s->recent[i]));
    json_end_array(&w);
    json_key(&w, "large_ok");
    json_begin_array(&w);
    for (u32 i = 0; i < s->large_ok_count; i++) json_write_str(&w, str_from_cstr(s->large_ok[i]));
    json_end_array(&w);
    json_end_object(&w);
    ok = store_write(store_path("state.json"), (Str){(char *)out.items, out.len}) && ok;
    array_free(&out);
    return ok;
}

void settings_add_recent(const char *what) {
    Settings *s = &g.settings;
    u32 at = s->recent_count;
    for (u32 i = 0; i < s->recent_count; i++)
        if (strcmp(s->recent[i], what) == 0) at = i;
    if (at == ARRAY_LEN(s->recent)) at--;
    if (at == s->recent_count) s->recent_count++;
    memmove(s->recent[1], s->recent[0], at * sizeof s->recent[0]);
    snprintf(s->recent[0], sizeof s->recent[0], "%s", what);
    settings_save();
}

// --- the token -----------------------------------------------------------------------------------

bool token_load(void) {
    Arena *a = arena_new(KB(4));
    Str text;
    bool ok = os_read_file(a, store_path("token"), &text);
    if (ok) {
        text = str_trim(text);
        ok = text.len > 0 && text.len <= HOST_MAX_TOKEN;
        if (ok) copy_str(g.token, sizeof g.token, text);
    }
    arena_free(a);
    return ok;
}

bool token_forget(void) {
    return os_remove_file(store_path("token")) || errno == ENOENT;
}

bool token_save(void) {
    const char *path = store_path("token");
    if (!g.token[0]) return token_forget();
    // The write keeps the permissions of the file it replaces: closed to the others before
    // the token is in it, not after.
    int fd = open(path, O_WRONLY | O_CREAT, 0600);
    bool closed = fd >= 0 && fchmod(fd, 0600) == 0;
    if (fd >= 0) close(fd);
    if (!closed) {
        ui_toast("Could not save the token: %s", strerror(errno));
        return false;
    }
    return store_write(path, str_from_cstr(g.token));
}

// --- items and the inbox
// ---------------------------------------------------------------------------

Item *item_find(const char *owner, const char *repo, u32 number) {
    for (usize i = 0; i < g.items.len; i++) {
        Item *it = g.items.items[i];
        if (it->number == number && strcasecmp(it->owner, owner) == 0 &&
            strcasecmp(it->repo, repo) == 0)
            return it;
    }
    return NULL;
}

Item *item_get(const char *owner, const char *repo, u32 number, ItemKind kind) {
    Item *it = item_find(owner, repo, number);
    if (it) return it;
    it = calloc(1, sizeof *it);
    ASSERT(it);
    snprintf(it->owner, sizeof it->owner, "%s", owner);
    snprintf(it->repo, sizeof it->repo, "%s", repo);
    it->number = number;
    it->kind = kind;
    array_push(&g.items, it);
    return it;
}

void inbox_load(void) {
    Arena *a = arena_new(KB(256));
    JsonValue *v = read_json(a, store_path("inbox.json"));
    JsonValue *items = json_get(v, "items");
    for (u32 i = 0; items && i < items->item_count; i++) {
        JsonValue *iv = items->items[i];
        Str owner = json_str(json_get(iv, "owner"), S("")),
            repo = json_str(json_get(iv, "repo"), S(""));
        u32 number = (u32)json_int(json_get(iv, "number"), 0);
        // The names make the paths of the cache, the drafts and the clone.
        if (!gh_name_ok(owner) || !gh_name_ok(repo) || !number) continue;
        Item *it = item_get(str_cstr(a, owner), str_cstr(a, repo), number,
                            json_int(json_get(iv, "kind"), 0) ? IT_ISSUE : IT_PULL);
        jcopy(it->title, sizeof it->title, json_get(iv, "title"));
        jcopy(it->thread_id, sizeof it->thread_id, json_get(iv, "thread_id"));
        jcopy(it->reason, sizeof it->reason, json_get(iv, "reason"));
        jcopy(it->done_sha, sizeof it->done_sha, json_get(iv, "done_sha"));
        if (!gh_sha_ok(CS(it->done_sha))) it->done_sha[0] = 0; // it becomes an argument of git
        it->in_inbox = json_bool(json_get(iv, "in_inbox"), false);
        it->later = json_bool(json_get(iv, "later"), false);
        it->unread = json_bool(json_get(iv, "unread"), false);
        it->own = json_bool(json_get(iv, "own"), false);
        it->notified = true;
        it->notif_time = json_int(json_get(iv, "notif_time"), 0);
        it->done_at = json_int(json_get(iv, "done_at"), 0);
        it->later_at = json_int(json_get(iv, "later_at"), 0);
    }
    arena_free(a);
}

bool inbox_save(void) {
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 1);
    json_begin_object(&w);
    json_key(&w, "items");
    json_begin_array(&w);
    for (usize i = 0; i < g.items.len; i++) {
        const Item *it = g.items.items[i];
        // Items only looked at are not kept.
        if (!it->in_inbox && !it->done_at) continue;
        json_begin_object(&w);
        wstr(&w, "owner", it->owner);
        wstr(&w, "repo", it->repo);
        wint(&w, "number", it->number);
        wint(&w, "kind", it->kind);
        wstr(&w, "title", it->d ? str_cstr(g.frame, it->d->title) : it->title);
        wstr(&w, "thread_id", it->thread_id);
        wstr(&w, "reason", it->reason);
        wstr(&w, "done_sha", it->done_sha);
        wbool(&w, "in_inbox", it->in_inbox);
        wbool(&w, "later", it->later);
        wbool(&w, "unread", it->unread);
        wbool(&w, "own", it->own);
        wint(&w, "notif_time", it->notif_time);
        wint(&w, "done_at", it->done_at);
        wint(&w, "later_at", it->later_at);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    bool ok = store_write(store_path("inbox.json"), (Str){(char *)out.items, out.len});
    array_free(&out);
    return ok;
}

static bool list_has(const char *list, const char *value, bool repo_pattern) {
    const char *p = list;
    while (*p) {
        while (*p == ' ' || *p == ',') p++;
        const char *e = p;
        while (*e && *e != ',') e++;
        const char *t = e;
        while (t > p && t[-1] == ' ') t--;
        usize n = (usize)(t - p);
        if (n) {
            if (strlen(value) == n && strncasecmp(p, value, n) == 0) return true;
            if (repo_pattern) {
                // "owner" and "owner/*" match every repository of the owner.
                usize on = n;
                if (n > 2 && p[n - 1] == '*' && p[n - 2] == '/') on = n - 2;
                const char *slash = strchr(value, '/');
                if (slash && (usize)(slash - value) == on && strncasecmp(p, value, on) == 0 &&
                    (on != n || !memchr(p, '/', n)))
                    return true;
            }
        }
        p = e;
    }
    return false;
}

static u8 item_pings(const Item *it, bool only_new) {
    u8 pings = 0;
    const ItemData *d = it->d;
    if (d) {
        if (only_new ? d->new_mention : d->mentions_me) pings |= PING_MENTION;
        if (only_new ? d->new_review_request : d->review_requested) pings |= PING_REVIEW;
        if (only_new ? d->new_team_ping : d->team_ping) pings |= PING_TEAM;
    }
    // What the notification said, while it is unread.
    if (!only_new || it->unread) {
        if (strcmp(it->reason, "mention") == 0) pings |= PING_MENTION;
        if (strcmp(it->reason, "review_requested") == 0) pings |= PING_REVIEW;
        if (strcmp(it->reason, "team_mention") == 0) pings |= PING_TEAM;
    }
    return pings;
}

bool item_is_new_ping(const Item *it) {
    return item_pings(it, true) != 0;
}

ReviewMark item_review_mark(const Item *it) {
    if (it->kind != IT_PULL) return RM_NONE;
    const ItemData *d = it->d;
    // Before the data, only the notification can say; it does not tell a team from the person.
    if (!d) return strcmp(it->reason, "review_requested") == 0 ? RM_ASKED : RM_NONE;
    if (d->review_requested) return RM_ASKED;
    if (d->my_review && d->my_review != RV_DISMISSED + 1) return RM_REVIEWED;
    if (d->team_ping) return RM_TEAM;
    return RM_NONE;
}

static bool rule_matches(const Rule *r, const Item *it) {
    if (r->repos[0]) {
        char full[200];
        snprintf(full, sizeof full, "%s/%s", it->owner, it->repo);
        if (!list_has(r->repos, full, true)) return false;
    }
    if (r->authors[0]) {
        if (!it->d) return false;
        if (!list_has(r->authors, str_cstr(g.frame, it->d->author), false)) return false;
    }
    if (r->type == 1 && it->kind != IT_PULL) return false;
    if (r->type == 2 && it->kind != IT_ISSUE) return false;
    if (r->item_ping && !(item_pings(it, false) & r->item_ping)) return false;
    if (r->new_ping && !(item_pings(it, true) & r->new_ping)) return false;
    return true;
}

u32 item_group(const Item *it) {
    const Settings *s = &g.settings;
    for (u32 i = 0; i + 1 < s->group_count; i++)
        for (u32 k = 0; k < s->groups[i].rule_count; k++)
            if (rule_matches(&s->groups[i].rules[k], it)) return i;
    return s->group_count - 1;
}

// --- the outbox
// -----------------------------------------------------------------------------------

bool outbox_save(void) {
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 1);
    json_begin_object(&w);
    wint(&w, "next_id", (i64)g.out_next_id);
    json_key(&w, "entries");
    json_begin_array(&w);
    for (usize i = 0; i < g.outbox.len; i++) {
        const OutEntry *e = g.outbox.items[i];
        json_begin_object(&w);
        wint(&w, "id", (i64)e->id);
        wint(&w, "kind", e->kind);
        wstr(&w, "owner", e->owner);
        wstr(&w, "repo", e->repo);
        wint(&w, "number", e->number);
        wstr(&w, "login", e->login);
        wstr(&w, "body", e->body);
        wint(&w, "target", (i64)e->target);
        wstr(&w, "node_id", e->node_id);
        wstr(&w, "commit", e->commit);
        wint(&w, "event", e->event);
        wstr(&w, "thread_id", e->thread_id);
        wstr(&w, "title", e->title);
        wstr(&w, "head", e->head);
        wstr(&w, "base", e->base);
        wbool(&w, "failed", e->failed);
        wstr(&w, "error", e->error);
        wint(&w, "created", e->created);
        json_key(&w, "drafts");
        json_begin_array(&w);
        for (u32 k = 0; k < e->draft_count; k++) {
            json_begin_object(&w);
            wstr(&w, "path", e->drafts[k].path);
            wstr(&w, "body", e->drafts[k].body);
            wint(&w, "line", e->drafts[k].line);
            wint(&w, "start_line", e->drafts[k].start_line);
            wbool(&w, "left", e->drafts[k].left);
            json_end_object(&w);
        }
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    bool ok = store_write(store_path("outbox.json"), (Str){(char *)out.items, out.len});
    array_free(&out);
    return ok;
}

static char *jdup(const JsonValue *v) {
    Str s = json_str(v, S(""));
    char *out = malloc(s.len + 1);
    ASSERT(out);
    memcpy(out, s.ptr, s.len);
    out[s.len] = 0;
    return out;
}

void outbox_load(void) {
    Arena *a = arena_new(KB(256));
    JsonValue *v = read_json(a, store_path("outbox.json"));
    g.out_next_id = (u64)json_int(json_get(v, "next_id"), 1);
    if (!g.out_next_id) g.out_next_id = 1;
    JsonValue *entries = json_get(v, "entries");
    for (u32 i = 0; entries && i < entries->item_count; i++) {
        JsonValue *ev = entries->items[i];
        // An entry of no repository GitHub could have is of no use, and its names make paths
        // and addresses.
        if (!gh_name_ok(json_str(json_get(ev, "owner"), S(""))) ||
            !gh_name_ok(json_str(json_get(ev, "repo"), S(""))))
            continue;
        OutEntry *e = calloc(1, sizeof *e);
        ASSERT(e);
        e->id = (u64)json_int(json_get(ev, "id"), 0);
        e->kind = (OutKind)json_int(json_get(ev, "kind"), 0);
        jcopy(e->owner, sizeof e->owner, json_get(ev, "owner"));
        jcopy(e->repo, sizeof e->repo, json_get(ev, "repo"));
        e->number = (u32)json_int(json_get(ev, "number"), 0);
        jcopy(e->login, sizeof e->login, json_get(ev, "login"));
        e->body = jdup(json_get(ev, "body"));
        e->target = (u64)json_int(json_get(ev, "target"), 0);
        e->node_id = jdup(json_get(ev, "node_id"));
        e->commit = jdup(json_get(ev, "commit"));
        e->event = (u8)json_int(json_get(ev, "event"), 0);
        jcopy(e->thread_id, sizeof e->thread_id, json_get(ev, "thread_id"));
        e->title = jdup(json_get(ev, "title"));
        jcopy(e->head, sizeof e->head, json_get(ev, "head"));
        jcopy(e->base, sizeof e->base, json_get(ev, "base"));
        e->failed = json_bool(json_get(ev, "failed"), false);
        jcopy(e->error, sizeof e->error, json_get(ev, "error"));
        e->created = json_int(json_get(ev, "created"), 0);
        JsonValue *drafts = json_get(ev, "drafts");
        if (drafts && drafts->item_count) {
            e->draft_count = drafts->item_count;
            e->drafts = calloc(e->draft_count, sizeof *e->drafts);
            ASSERT(e->drafts);
            for (u32 k = 0; k < e->draft_count; k++) {
                JsonValue *dv = drafts->items[k];
                e->drafts[k].path = jdup(json_get(dv, "path"));
                e->drafts[k].body = jdup(json_get(dv, "body"));
                e->drafts[k].line = (u32)json_int(json_get(dv, "line"), 0);
                e->drafts[k].start_line = (u32)json_int(json_get(dv, "start_line"), 0);
                e->drafts[k].left = json_bool(json_get(dv, "left"), false);
            }
        }
        array_push(&g.outbox, e);
    }
    arena_free(a);
}

// --- drafts
// -----------------------------------------------------------------------------------------

typedef struct DraftSet {
    char key[200];
    Drafts drafts;
    u64 next_id;
} DraftSet;
static Array(DraftSet *) g_drafts;

static void draft_key(const Item *it, char *out, usize cap) {
    snprintf(out, cap, "%s_%s_%u", it->owner, it->repo, it->number);
}

static DraftSet *draft_set(const Item *it) {
    char key[200];
    draft_key(it, key, sizeof key);
    for (usize i = 0; i < g_drafts.len; i++)
        if (strcmp(g_drafts.items[i]->key, key) == 0) return g_drafts.items[i];
    DraftSet *set = calloc(1, sizeof *set);
    ASSERT(set);
    snprintf(set->key, sizeof set->key, "%s", key);
    set->next_id = 1;
    Arena *a = arena_new(KB(64));
    JsonValue *v = read_json(a, fmt("%s/drafts/%s.json", g.data_dir, key));
    JsonValue *list = json_get(v, "drafts");
    for (u32 i = 0; list && i < list->item_count; i++) {
        JsonValue *dv = list->items[i];
        Draft d = {.id = set->next_id++,
                   .path = jdup(json_get(dv, "path")),
                   .body = jdup(json_get(dv, "body")),
                   .quote = jdup(json_get(dv, "quote")),
                   .line = (u32)json_int(json_get(dv, "line"), 0),
                   .start_line = (u32)json_int(json_get(dv, "start_line"), 0),
                   .left = json_bool(json_get(dv, "left"), false)};
        array_push(&set->drafts, d);
    }
    arena_free(a);
    array_push(&g_drafts, set);
    return set;
}

Drafts *drafts_of(const Item *it) {
    return &draft_set(it)->drafts;
}

bool drafts_save(const Item *it) {
    DraftSet *set = draft_set(it);
    const char *path = fmt("%s/drafts/%s.json", g.data_dir, set->key);
    if (!set->drafts.len) return os_remove_file(path) || errno == ENOENT;
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 1);
    json_begin_object(&w);
    json_key(&w, "drafts");
    json_begin_array(&w);
    for (usize i = 0; i < set->drafts.len; i++) {
        const Draft *d = &set->drafts.items[i];
        json_begin_object(&w);
        wstr(&w, "path", d->path);
        wstr(&w, "body", d->body);
        wstr(&w, "quote", d->quote);
        wint(&w, "line", d->line);
        wint(&w, "start_line", d->start_line);
        wbool(&w, "left", d->left);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    bool ok = store_write(path, (Str){(char *)out.items, out.len});
    array_free(&out);
    return ok;
}

static void draft_free(Draft *d) {
    free(d->path);
    free(d->body);
    free(d->quote);
}

Draft *draft_add(const Item *it, const char *path, u32 line, u32 start, bool left, const char *body,
                 const char *quote) {
    DraftSet *set = draft_set(it);
    Draft d = {.id = set->next_id++,
               .path = strdup(path),
               .body = strdup(body),
               .quote = strdup(quote ? quote : ""),
               .line = line,
               .start_line = start,
               .left = left};
    array_push(&set->drafts, d);
    if (!drafts_save(it)) {
        // A draft only in memory would be lost at Quit without a word: it is not made, and the
        // caller still holds what the person wrote.
        int why = errno;
        draft_free(&array_last(&set->drafts));
        set->drafts.len--;
        errno = why;
        return NULL;
    }
    return &array_last(&set->drafts);
}

bool draft_remove(const Item *it, u64 id) {
    DraftSet *set = draft_set(it);
    for (usize i = 0; i < set->drafts.len; i++)
        if (set->drafts.items[i].id == id) {
            draft_free(&set->drafts.items[i]);
            array_remove(&set->drafts, i);
            break;
        }
    return drafts_save(it);
}

bool drafts_clear(const Item *it) {
    DraftSet *set = draft_set(it);
    for (usize i = 0; i < set->drafts.len; i++) draft_free(&set->drafts.items[i]);
    set->drafts.len = 0;
    return drafts_save(it);
}

// --- local threads
// ------------------------------------------------------------------------------------

void local_threads_path(const char *top, char *out, usize cap) {
    snprintf(out, cap, "%s/threads/%016llx.json", g.data_dir, (unsigned long long)hash_cstr(top));
}

void local_threads_free(LocalThreads *t) {
    for (usize i = 0; i < t->threads.len; i++) {
        LocalThread *th = &t->threads.items[i];
        free(th->path);
        free(th->commit);
        free(th->quote);
        for (usize k = 0; k < th->comments.len; k++) {
            free(th->comments.items[k].author);
            free(th->comments.items[k].body);
        }
        array_free(&th->comments);
    }
    array_free(&t->threads);
    t->next_id = 1;
}

bool local_threads_load(LocalThreads *t, const char *top) {
    char path[1024];
    local_threads_path(top, path, sizeof path);
    FileInfo info = os_file_info(path);
    if (t->path[0] && strcmp(t->path, path) == 0 && info.mtime_ns == t->mtime_ns) return false;
    local_threads_free(t);
    snprintf(t->path, sizeof t->path, "%s", path);
    t->mtime_ns = info.mtime_ns;
    t->review_requested = false;
    t->request_note[0] = 0;
    if (!info.exists) return true;
    Arena *a = arena_new(KB(64));
    JsonValue *v = read_json(a, path);
    t->next_id = (u64)json_int(json_get(v, "next_id"), 1);
    t->review_requested = json_bool(json_get(v, "review_requested"), false);
    jcopy(t->request_note, sizeof t->request_note, json_get(v, "request_note"));
    JsonValue *list = json_get(v, "threads");
    for (u32 i = 0; list && i < list->item_count; i++) {
        JsonValue *tv = list->items[i];
        LocalThread th = {.id = (u64)json_int(json_get(tv, "id"), 0),
                          .path = jdup(json_get(tv, "path")),
                          .line = (u32)json_int(json_get(tv, "line"), 0),
                          .start_line = (u32)json_int(json_get(tv, "start_line"), 0),
                          .left = json_bool(json_get(tv, "left"), false),
                          .resolved = json_bool(json_get(tv, "resolved"), false),
                          .resolved_at = json_int(json_get(tv, "resolved_at"), 0),
                          .commit = jdup(json_get(tv, "commit")),
                          .quote = jdup(json_get(tv, "quote"))};
        JsonValue *comments = json_get(tv, "comments");
        for (u32 k = 0; comments && k < comments->item_count; k++) {
            JsonValue *cv = comments->items[k];
            LocalComment c = {.id = (u64)json_int(json_get(cv, "id"), 0),
                              .author = jdup(json_get(cv, "author")),
                              .body = jdup(json_get(cv, "body")),
                              .time = json_int(json_get(cv, "time"), 0),
                              .delivered = json_bool(json_get(cv, "delivered"), false)};
            array_push(&th.comments, c);
        }
        array_push(&t->threads, th);
    }
    arena_free(a);
    return true;
}

// The file is replaced with what `t` holds. Rev and `rev agent` both do it, so it is only
// done between local_threads_begin and local_threads_commit.
static bool threads_write(const LocalThreads *t) {
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 1);
    json_begin_object(&w);
    wint(&w, "next_id", (i64)t->next_id);
    wbool(&w, "review_requested", t->review_requested);
    wstr(&w, "request_note", t->request_note);
    json_key(&w, "threads");
    json_begin_array(&w);
    for (usize i = 0; i < t->threads.len; i++) {
        const LocalThread *th = &t->threads.items[i];
        json_begin_object(&w);
        wint(&w, "id", (i64)th->id);
        wstr(&w, "path", th->path);
        wint(&w, "line", th->line);
        wint(&w, "start_line", th->start_line);
        wbool(&w, "left", th->left);
        wbool(&w, "resolved", th->resolved);
        wint(&w, "resolved_at", th->resolved_at);
        wstr(&w, "commit", th->commit);
        wstr(&w, "quote", th->quote);
        json_key(&w, "comments");
        json_begin_array(&w);
        for (usize k = 0; k < th->comments.len; k++) {
            const LocalComment *c = &th->comments.items[k];
            json_begin_object(&w);
            wint(&w, "id", (i64)c->id);
            wstr(&w, "author", c->author);
            wstr(&w, "body", c->body);
            wint(&w, "time", c->time);
            wbool(&w, "delivered", c->delivered);
            json_end_object(&w);
        }
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    bool ok = os_write_file(t->path, (Str){(char *)out.items, out.len});
    array_free(&out);
    return ok;
}

static void threads_unsaved(void) {
    int why = errno;
    ui_toast("The comments could not be saved: %s", strerror(why));
    errno = why;
}

bool local_threads_begin(LocalThreads *t, const char *top) {
    char path[1024], lock[1100];
    local_threads_path(top, path, sizeof path);
    snprintf(lock, sizeof lock, "%s.lock", path);
    int fd = os_lock(lock);
    if (fd < 0) {
        threads_unsaved();
        return false;
    }
    // Read whatever the time of the file says: two writes can carry the same one.
    t->path[0] = 0;
    local_threads_load(t, top);
    t->lock = fd;
    return true;
}

bool local_threads_commit(LocalThreads *t) {
    bool ok = threads_write(t);
    if (ok) {
        t->mtime_ns = os_file_info(t->path).mtime_ns;
    } else {
        threads_unsaved();
        // What is not in the file is not shown as if it were: the next look reads it again.
        t->path[0] = 0;
    }
    int why = errno;
    os_unlock(t->lock);
    errno = why;
    return ok;
}

LocalThread *local_thread_find(LocalThreads *t, u64 id) {
    for (usize i = 0; i < t->threads.len; i++)
        if (t->threads.items[i].id == id) return &t->threads.items[i];
    return NULL;
}

LocalThread *local_thread_add(LocalThreads *t, const char *path, u32 line, u32 start, bool left,
                              const char *commit, const char *quote) {
    if (!t->next_id) t->next_id = 1;
    LocalThread th = {.id = t->next_id++,
                      .path = strdup(path),
                      .line = line,
                      .start_line = start,
                      .left = left,
                      .commit = strdup(commit ? commit : ""),
                      .quote = strdup(quote ? quote : "")};
    array_push(&t->threads, th);
    return &array_last(&t->threads);
}

void local_thread_reply(LocalThreads *t, LocalThread *th, const char *author, const char *body) {
    if (!t->next_id) t->next_id = 1;
    LocalComment c = {.id = t->next_id++,
                      .author = strdup(author),
                      .body = strdup(body),
                      .time = (i64)time(NULL)};
    array_push(&th->comments, c);
}

bool local_agent_listening(const char *top) {
    char path[1100], beat[1200];
    local_threads_path(top, path, sizeof path);
    snprintf(beat, sizeof beat, "%s.agent", path);
    FileInfo info = os_file_info(beat);
    if (!info.exists) return false;
    i64 age = (i64)time(NULL) - info.mtime_ns / 1000000000ll;
    return age < 5;
}

void local_agent_disconnect(const char *top) {
    char path[1100], flag[1200];
    local_threads_path(top, path, sizeof path);
    snprintf(flag, sizeof flag, "%s.disconnect", path);
    os_write_file(flag, S("1"));
}
