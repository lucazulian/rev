// Examples and properties of the application's own logic (src/app): what it saves and reads
// back, the rules of the inbox, the diffs it reads from git, the lexer, and what it makes of
// GitHub's answers. No window is opened. Everything is written to a throwaway data folder.
#include "prop.h"

#include "app/app.h"
#include "base/json.h"
#include "base/utf8.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// The application's globals, as rev_main leaves them before the window: the frame arena and a
// data folder. Made once; the frame is emptied at every call.
static void app_begin(void) {
    static bool made;
    if (!made) {
        made = true;
        static char dir[TEST_TEMP_PATH_MAX];
        test_temp_path(dir, "data-XXXXXX");
        if (!mkdtemp(dir)) {
            fprintf(stderr, "rev_tests: no temporary folder\n");
            exit(2);
        }
        setenv("REV_DATA_DIR", dir, 1);
        g.frame = arena_new(MB(1));
        store_init();
    }
    arena_clear(g.frame);
}

// Text that fits a fixed field: valid UTF-8 without a NUL, cut at a character.
static void gen_field(Prop *p, char *out, usize cap, u32 max_len) {
    Str s = prop_utf8(p, max_len);
    usize n = 0;
    for (usize i = 0; i < s.len;) {
        u32 cp;
        bool valid;
        u32 len = utf8_decode((const u8 *)s.ptr + i, s.len - i, &cp, &valid);
        if (cp && n + len < cap) {
            memcpy(out + n, s.ptr + i, len);
            n += len;
        }
        i += len;
    }
    out[n] = 0;
}

static char *gen_cstr(Prop *p, u32 max_len) {
    char *out = arena_alloc_n(prop_arena(p), char, max_len * 4 + 1);
    gen_field(p, out, max_len * 4 + 1, max_len);
    return out;
}

// A JSON document of any shape whose keys are the ones the readers look for, so that they meet
// a number where they expect a list, a list where they expect text, and so on.
static void gen_json(Prop *p, ByteBuf *out, const char *const *keys, u32 key_count, u32 depth) {
    static const char *const k_scalars[] = {"null",
                                            "true",
                                            "false",
                                            "0",
                                            "1",
                                            "-1",
                                            "7",
                                            "1e300",
                                            "\"\"",
                                            "\"a\"",
                                            "\"x/y\"",
                                            "\"closed\"",
                                            "\"2024-05-06T07:08:09Z\""};
    u32 kind = depth ? prop_pick(p, 5) : 0;
    if (kind <= 2) {
        Str s = prop_one_of(p, k_scalars, ARRAY_LEN(k_scalars));
        array_append(out, (const u8 *)s.ptr, s.len);
        return;
    }
    array_push(out, kind == 3 ? '[' : '{');
    u32 n = 0;
    while (prop_more(p, &n, 3, 6)) {
        if (n > 1) array_push(out, ',');
        if (kind == 4) {
            Str key = prop_one_of(p, keys, key_count);
            array_push(out, '"');
            array_append(out, (const u8 *)key.ptr, key.len);
            array_append(out, (const u8 *)"\":", 2);
        }
        gen_json(p, out, keys, key_count, depth - 1);
    }
    array_push(out, kind == 3 ? ']' : '}');
}

// What a file can hold when it was not written by Rev: any bytes, or JSON of the wrong shape,
// sometimes cut short.
static Str gen_hostile(Prop *p, const char *const *keys, u32 key_count) {
    if (prop_chance(p, 15)) return prop_bytes(p, 80);
    ByteBuf out = {0};
    gen_json(p, &out, keys, key_count, 5);
    if (out.len && prop_chance(p, 15)) out.len = prop_u32(p, (u32)out.len - 1);
    Str s = str_dup(prop_arena(p), (Str){(char *)out.items, out.len});
    array_free(&out);
    return s;
}

// --- settings --------------------------------------------------------------------------------

static void gen_settings(Prop *p, Settings *s) {
    memset(s, 0, sizeof *s);
    s->own_pulls = prop_bool(p);
    s->own_issues = prop_bool(p);
    s->download_agents = prop_bool(p);
    s->status_bar = prop_bool(p);
    s->menu_bar_icon = prop_bool(p);
    s->telemetry.metrics = prop_bool(p);
    s->telemetry.diagnostics = prop_bool(p);
    s->telemetry.status_bar = prop_bool(p);
    s->telemetry.hang_ms = prop_bool(p) ? 0 : 100 + prop_u32(p, 5000);
    s->notifications = prop_bool(p);
    s->preview = prop_bool(p);
    s->agent_width = prop_bool(p) ? 0 : (f32)(200 + prop_u32(p, 3800));
    s->theme = (u8)prop_u32(p, 2);
    gen_field(p, s->editor, sizeof s->editor, 30);
    s->group_count = 1 + prop_u32(p, MAX_GROUPS - 1);
    for (u32 i = 0; i < s->group_count; i++) {
        Group *gr = &s->groups[i];
        gen_field(p, gr->name, sizeof gr->name, 12);
        gr->notify = prop_bool(p);
        gr->count = prop_bool(p);
        // The last group is the fallback: it has no rules.
        gr->rule_count = i + 1 == s->group_count ? 0 : prop_u32(p, MAX_RULES);
        for (u32 k = 0; k < gr->rule_count; k++) {
            Rule *r = &gr->rules[k];
            gen_field(p, r->repos, sizeof r->repos, 24);
            gen_field(p, r->authors, sizeof r->authors, 16);
            r->type = (u8)prop_u32(p, 2);
            r->item_ping = (u8)prop_u32(p, 7);
            r->new_ping = (u8)prop_u32(p, 7);
        }
    }
    s->recent_count = prop_u32(p, ARRAY_LEN(s->recent));
    for (u32 i = 0; i < s->recent_count; i++) gen_field(p, s->recent[i], sizeof s->recent[0], 20);
    s->large_ok_count = prop_u32(p, 5);
    for (u32 i = 0; i < s->large_ok_count; i++)
        gen_field(p, s->large_ok[i], sizeof s->large_ok[0], 20);
}

static void check_settings_equal(Prop *p, const Settings *a, const Settings *b) {
    PROP_CHECK_EQ(a->own_pulls, b->own_pulls);
    PROP_CHECK_EQ(a->own_issues, b->own_issues);
    PROP_CHECK_EQ(a->download_agents, b->download_agents);
    PROP_CHECK_EQ(a->status_bar, b->status_bar);
    PROP_CHECK_EQ(a->menu_bar_icon, b->menu_bar_icon);
    PROP_CHECK_EQ(a->telemetry.metrics, b->telemetry.metrics);
    PROP_CHECK_EQ(a->telemetry.diagnostics, b->telemetry.diagnostics);
    PROP_CHECK_EQ(a->telemetry.status_bar, b->telemetry.status_bar);
    PROP_CHECK_EQ(a->telemetry.hang_ms, b->telemetry.hang_ms);
    PROP_CHECK_EQ(a->notifications, b->notifications);
    PROP_CHECK_EQ(a->preview, b->preview);
    PROP_CHECK_EQ((u32)a->agent_width, (u32)b->agent_width);
    PROP_CHECK_EQ(a->theme, b->theme);
    PROP_CHECK_STR(CS(a->editor), CS(b->editor));
    PROP_CHECK_EQ(a->group_count, b->group_count);
    for (u32 i = 0; i < a->group_count && i < b->group_count; i++) {
        const Group *x = &a->groups[i], *y = &b->groups[i];
        PROP_CHECK_STR(CS(x->name), CS(y->name));
        PROP_CHECK_EQ(x->notify, y->notify);
        PROP_CHECK_EQ(x->count, y->count);
        PROP_CHECK_EQ(x->rule_count, y->rule_count);
        for (u32 k = 0; k < x->rule_count && k < y->rule_count; k++) {
            PROP_CHECK_STR(CS(x->rules[k].repos), CS(y->rules[k].repos));
            PROP_CHECK_STR(CS(x->rules[k].authors), CS(y->rules[k].authors));
            PROP_CHECK_EQ(x->rules[k].type, y->rules[k].type);
            PROP_CHECK_EQ(x->rules[k].item_ping, y->rules[k].item_ping);
            PROP_CHECK_EQ(x->rules[k].new_ping, y->rules[k].new_ping);
        }
    }
    PROP_CHECK_EQ(a->recent_count, b->recent_count);
    for (u32 i = 0; i < a->recent_count && i < b->recent_count; i++)
        PROP_CHECK_STR(CS(a->recent[i]), CS(b->recent[i]));
    PROP_CHECK_EQ(a->large_ok_count, b->large_ok_count);
    for (u32 i = 0; i < a->large_ok_count && i < b->large_ok_count; i++)
        PROP_CHECK_STR(CS(a->large_ok[i]), CS(b->large_ok[i]));
}

// Settings saved are the settings read at the next start.
PROP(settings_prop_saved_settings_load_back, 200) {
    app_begin();
    Settings *want = arena_alloc(prop_arena(p), Settings);
    gen_settings(p, want);
    g.settings = *want;
    settings_save();
    memset(&g.settings, 0xa5, sizeof g.settings);
    settings_load();
    check_settings_equal(p, want, &g.settings);
}

static bool settings_are_usable(const Settings *s) {
    if (s->group_count < 1 || s->group_count > MAX_GROUPS) return false;
    if (s->groups[s->group_count - 1].rule_count != 0) return false;
    for (u32 i = 0; i < s->group_count; i++)
        if (s->groups[i].rule_count > MAX_RULES) return false;
    if (s->recent_count > ARRAY_LEN(s->recent)) return false;
    if (s->large_ok_count > ARRAY_LEN(s->large_ok)) return false;
    for (u32 i = 0; i < s->recent_count; i++)
        if (!memchr(s->recent[i], 0, sizeof s->recent[0])) return false;
    return memchr(s->editor, 0, sizeof s->editor) != NULL;
}

// A settings file edited by hand, cut short or of another program is read without harm: what
// comes out always has a fallback group and counts within their arrays.
PROP(settings_prop_any_file_gives_usable_settings, 400) {
    app_begin();
    static const char *const k_keys[] = {
        "groups",  "rules",     "name",      "notify",   "count",      "repos",
        "authors", "type",      "recent",    "large_ok", "editor",     "theme",
        "preview", "own_pulls", "item_ping", "new_ping", "own_issues", "notifications"};
    Str text = gen_hostile(p, k_keys, ARRAY_LEN(k_keys));
    prop_note(p, "settings.json: %.*s", STR_ARG(text));
    PROP_CHECK(os_write_file(config_path("settings.json"), text));
    settings_load();
    PROP_CHECK(settings_are_usable(&g.settings));
    // And they survive being written and read once more.
    Settings *first = arena_alloc(prop_arena(p), Settings);
    *first = g.settings;
    settings_save();
    settings_load();
    check_settings_equal(p, first, &g.settings);
}

TEST(settings_missing_file_gives_the_defaults) {
    app_begin();
    os_remove_file(config_path("settings.json"));
    os_remove_file(store_path("state.json"));
    settings_load();
    CHECK_EQ(g.settings.theme, THEME_DARK);
    CHECK_EQ(g.settings.group_count, 2);
    CHECK_STR(CS(g.settings.groups[0].name), S("Requires me"));
    CHECK_EQ(g.settings.groups[0].rule_count, 1);
    CHECK_EQ(g.settings.groups[0].rules[0].new_ping, PING_MENTION | PING_REVIEW | PING_TEAM);
    CHECK_STR(CS(g.settings.groups[1].name), S("Everything else"));
    CHECK_EQ(g.settings.groups[1].rule_count, 0);
    CHECK(g.settings.own_pulls && !g.settings.own_issues);
    CHECK(g.settings.notifications && g.settings.preview);
    CHECK_STR(CS(g.settings.editor), S("code -g {file}:{line}"));
}

static u8 theme_of(const char *json) {
    CHECK(os_write_file(config_path("settings.json"), str_from_cstr(json)));
    settings_load();
    return g.settings.theme;
}

TEST(settings_theme_is_a_name_or_a_mode_with_two_names) {
    app_begin();
    CHECK_EQ(theme_of("{\"theme\": \"rev-light\"}"), THEME_LIGHT);
    CHECK_EQ(theme_of("{\"theme\": \"rev-dark\"}"), THEME_DARK);
    CHECK_EQ(theme_of("{\"theme\": {\"mode\": \"system\", \"light\": \"rev-light\", "
                      "\"dark\": \"rev-dark\"}}"),
             THEME_SYSTEM);
    CHECK_EQ(theme_of("{\"theme\": {\"mode\": \"light\"}}"), THEME_LIGHT);
    // A theme Rev does not have leaves the default.
    CHECK_EQ(theme_of("{\"theme\": \"solarized\"}"), THEME_DARK);
    CHECK_EQ(theme_of("// a comment\n{\n}\n"), THEME_DARK);
    os_remove_file(config_path("settings.json"));
}

// A file the person wrote, comments included, is left alone until a setting changes.
TEST(settings_file_is_rewritten_only_when_a_setting_changed) {
    app_begin();
    Str mine = S("// mine\n{\"theme\": \"rev-light\"}\n");
    CHECK(os_write_file(config_path("settings.json"), mine));
    settings_load();
    settings_add_recent("acme/widgets");
    Str now;
    CHECK(os_read_file(g.frame, config_path("settings.json"), &now));
    CHECK_STR(now, mine);
    g.settings.theme = THEME_DARK;
    settings_save();
    CHECK(os_read_file(g.frame, config_path("settings.json"), &now));
    CHECK(!str_eq(now, mine));
    settings_load();
    CHECK_EQ(g.settings.theme, THEME_DARK);
    CHECK_STR(CS(g.settings.recent[0]), S("acme/widgets"));
    os_remove_file(config_path("settings.json"));
}

// A file that cannot be understood holds what the person wrote: a change made in the Settings
// page does not put the defaults in its place.
TEST(settings_file_that_does_not_parse_is_never_written_over) {
    app_begin();
    Str mine = S("{\"theme\": \"rev-light\", \"groups\": [,\n");
    CHECK(os_write_file(config_path("settings.json"), mine));
    settings_load();
    g.settings.theme = THEME_LIGHT;
    CHECK(!settings_save());
    Str now;
    CHECK(os_read_file(g.frame, config_path("settings.json"), &now));
    CHECK_STR(now, mine);
    // Nor by what Rev remembers by itself, which goes to its own file.
    settings_add_recent("acme/widgets");
    CHECK(os_read_file(g.frame, config_path("settings.json"), &now));
    CHECK_STR(now, mine);
    // Corrected, it is read, and a change is written again.
    CHECK(os_write_file(config_path("settings.json"), S("{\"theme\": \"rev-light\"}\n")));
    settings_load();
    CHECK_EQ(g.settings.theme, THEME_LIGHT);
    g.settings.theme = THEME_DARK;
    CHECK(settings_save());
    settings_load();
    CHECK_EQ(g.settings.theme, THEME_DARK);
    os_remove_file(config_path("settings.json"));
}

TEST(settings_default_text_reads_as_the_defaults) {
    app_begin();
    ByteBuf text = {0};
    settings_default_text(&text);
    CHECK(os_write_file(config_path("settings.json"), (Str){(char *)text.items, text.len}));
    array_free(&text);
    os_remove_file(store_path("state.json"));
    settings_load();
    Settings *read = arena_alloc(g.frame, Settings);
    *read = g.settings;
    os_remove_file(config_path("settings.json"));
    settings_load();
    CHECK(memcmp(read, &g.settings, sizeof *read) == 0);
}

// The example in the documentation is a settings.json: it is read without a message, says
// what its comments say, and names every key Rev writes and no other.
TEST(settings_example_of_the_documentation_is_read) {
    app_begin();
    Str text;
    CHECK(os_read_file(g.frame, REV_SOURCE_DIR "/documentation/settings.example.jsonc", &text));
    CHECK(os_write_file(config_path("settings.json"), text));
    g.toast[0] = 0;
    settings_load();
    CHECK_STR(CS(g.toast), S(""));
    const Settings *s = &g.settings;
    CHECK_EQ(s->theme, THEME_SYSTEM);
    CHECK_STR(CS(s->editor), S("zed {file}:{line}"));
    CHECK(s->notifications && s->own_pulls && s->own_issues);
    CHECK_EQ(s->group_count, 3);
    CHECK_STR(CS(s->groups[0].name), S("Requires me"));
    CHECK(s->groups[0].notify && s->groups[0].count);
    CHECK_EQ(s->groups[0].rule_count, 1);
    CHECK_EQ(s->groups[0].rules[0].new_ping, PING_MENTION | PING_REVIEW | PING_TEAM);
    CHECK_STR(CS(s->groups[1].name), S("Work"));
    CHECK_EQ(s->groups[1].rule_count, 2);
    CHECK_STR(CS(s->groups[1].rules[0].repos), S("acme/*"));
    CHECK_EQ(s->groups[1].rules[0].type, 1);
    CHECK_STR(CS(s->groups[1].rules[1].authors), S("grace, linus"));
    CHECK_EQ(s->groups[1].rules[1].item_ping, PING_MENTION | PING_REVIEW);
    CHECK_STR(CS(s->groups[2].name), S("Everything else"));
    CHECK_EQ(s->groups[2].rule_count, 0);

    Str error = {0};
    const JsonValue *example = json_parse(g.frame, text, &error);
    ByteBuf written = {0};
    settings_default_text(&written);
    const JsonValue *defaults =
        json_parse(g.frame, (Str){(char *)written.items, written.len}, &error);
    CHECK(example && example->type == JSON_OBJECT && defaults && defaults->type == JSON_OBJECT);
    if (example && defaults) {
        CHECK_EQ(example->member_count, defaults->member_count);
        for (u32 i = 0; i < defaults->member_count; i++) {
            Str key = defaults->members[i].key;
            if (!json_get(example, str_cstr(g.frame, key)))
                fprintf(stderr, "settings.example.jsonc lacks \"%.*s\"\n", STR_ARG(key));
            CHECK(json_get(example, str_cstr(g.frame, key)) != NULL);
        }
    }
    array_free(&written);
    os_remove_file(config_path("settings.json"));
    settings_load();
}

// --- the keymap ------------------------------------------------------------------------------

static void keymap_is(const char *json) {
    g.connected = true;
    g.overlay = OV_NONE;
    g.focus = 0;
    if (json)
        CHECK(os_write_file(config_path("keymap.json"), str_from_cstr(json)));
    else
        os_remove_file(config_path("keymap.json"));
    keymap_load();
}

// What a key becomes: "" when it does nothing.
static const char *pressed(const char *keys) {
    Event ev = {.kind = EV_KEY_DOWN};
    CHECK(keymap_parse_keys(str_from_cstr(keys), &ev.key, &ev.mods));
    if (!keymap_translate(&ev)) return "";
    return keymap_keys_name(ev.key, ev.mods);
}

static void on_page(PageKind kind, u8 section) {
    Tab t = {0};
    Page *p = page_new(kind);
    p->section = section;
    array_push(&t.hist, p);
    array_push(&g.tabs, t);
    g.tab = (u32)g.tabs.len - 1;
}

static void off_page(void) {
    Tab t = array_pop(&g.tabs);
    page_free(t.hist.items[0]);
    array_free(&t.hist);
    g.tab = 0;
}

TEST(keymap_keys_are_read) {
    app_begin();
    u32 key, mods;
    CHECK(keymap_parse_keys(S("cmd-shift-p"), &key, &mods));
    CHECK_EQ(key, 'p');
    CHECK_EQ(mods, MOD_CMD | MOD_SHIFT);
    CHECK(keymap_parse_keys(S("ctrl-alt-pagedown"), &key, &mods));
    CHECK_EQ(key, KEY_PAGE_DOWN);
    CHECK_EQ(mods, MOD_CTRL | MOD_ALT);
    CHECK(keymap_parse_keys(S("cmd--"), &key, &mods));
    CHECK_EQ(key, '-');
    CHECK(keymap_parse_keys(S("P"), &key, &mods));
    CHECK_EQ(key, 'p');
    CHECK(keymap_parse_keys(S("f12"), &key, &mods));
    CHECK_EQ(key, KEY_F12);
    CHECK(!keymap_parse_keys(S(""), &key, &mods));
    CHECK(!keymap_parse_keys(S("cmd-"), &key, &mods));
    CHECK(!keymap_parse_keys(S("cmd-k cmd-s"), &key, &mods));
    CHECK(!keymap_parse_keys(S("hyper-p"), &key, &mods));
    CHECK(!keymap_parse_keys(S("f13"), &key, &mods));
    CHECK(!keymap_parse_keys(S(" "), &key, &mods));
    CHECK(!keymap_parse_keys(S("\x80"), &key, &mods));
    CHECK(!keymap_parse_keys(S("\x1f"), &key, &mods));
    CHECK(keymap_parse_keys(S("!"), &key, &mods));
    CHECK(keymap_parse_keys(S("~"), &key, &mods));
    CHECK(keymap_parse_keys(S("A"), &key, &mods));
    CHECK_EQ(key, 'a');
    CHECK(keymap_parse_keys(S("Z"), &key, &mods));
    CHECK_EQ(key, 'z');
    CHECK(keymap_parse_keys(S("@"), &key, &mods));
    CHECK_EQ(key, '@');
    CHECK(keymap_parse_keys(S("["), &key, &mods));
    CHECK_EQ(key, '[');
    CHECK(keymap_parse_keys(S("space"), &key, &mods));
    CHECK_EQ(key, ' ');
    // A modifier alone is the name of nothing; twice, it is still one modifier.
    CHECK(!keymap_parse_keys(S("shift-"), &key, &mods));
    CHECK(keymap_parse_keys(S("cmd-cmd-p"), &key, &mods));
    CHECK_EQ(mods, MOD_CMD);
}

TEST(keymap_without_a_file_leaves_every_key) {
    app_begin();
    // What an earlier file bound is forgotten with the file.
    keymap_is("[{\"bindings\": {\"x\": \"next-row\", \"y\": \"previous-row\"}}]");
    keymap_is(NULL);
    CHECK_STR(CS(pressed("y")), S("y"));
    CHECK_STR(CS(pressed("cmd-t")), S("cmd-t"));
    CHECK_STR(CS(pressed("x")), S("x"));
}

TEST(keymap_a_bound_key_presses_the_default_key_of_its_action) {
    app_begin();
    keymap_is("// mine\n[{\"bindings\": {\"cmd-shift-r\": \"refresh\", \"x\": \"next-row\",},},]");
    CHECK_STR(CS(pressed("cmd-shift-r")), S("cmd-r"));
    CHECK_STR(CS(pressed("x")), S("j"));
    // The default key still works, and a key nobody bound is itself.
    CHECK_STR(CS(pressed("cmd-r")), S("cmd-r"));
    CHECK_STR(CS(pressed("z")), S("z"));
    keymap_is(NULL);
}

// What follows `rev`, read as the terminal and the application both read it.
static bool parsed(CliArgs *args, const char *a, const char *b, const char *c, const char *d) {
    char *argv[6] = {"rev", (char *)a, (char *)b, (char *)c, (char *)d, NULL};
    int argc = 1;
    while (argc < 5 && argv[argc]) argc++;
    char error[300] = "";
    bool ok = cli_parse(argc, argv, args, error, sizeof error);
    CHECK(ok == !error[0]);
    return ok;
}

TEST(cli_arguments_are_read_wherever_they_are_written) {
    app_begin();
    CliArgs args;
    CHECK(parsed(&args, NULL, NULL, NULL, NULL));
    CHECK(!args.command && !args.script && !args.width && !args.height);
    CHECK(parsed(&args, "review", NULL, NULL, NULL));
    CHECK_STR(CS(args.command), S("review"));
    CHECK_STR(CS(args.path), S("."));
    CHECK(parsed(&args, "open", "some/where", "--script", "x.script"));
    CHECK_STR(CS(args.command), S("open"));
    CHECK_STR(CS(args.path), S("some/where"));
    CHECK_STR(CS(args.script), S("x.script"));
    // An option after the command is an option, not its folder: the script is still one.
    CHECK(parsed(&args, "review", "--script", "x.script", NULL));
    CHECK_STR(CS(args.path), S("."));
    CHECK_STR(CS(args.script), S("x.script"));
    CHECK(parsed(&args, "--size", "1400x900", "review", "repo"));
    CHECK_EQ(args.width, 1400);
    CHECK_EQ(args.height, 900);
    CHECK_STR(CS(args.path), S("repo"));
}

TEST(cli_arguments_that_are_not_known_are_refused) {
    app_begin();
    CliArgs args;
    CHECK(!parsed(&args, "frobnicate", NULL, NULL, NULL));
    CHECK(!parsed(&args, "--frobnicate", NULL, NULL, NULL));
    CHECK(!parsed(&args, "review", ".", "--frobnicate", NULL));
    CHECK(!parsed(&args, "review", ".", "open", NULL));
    CHECK(!parsed(&args, "--script", NULL, NULL, NULL));
    CHECK(!parsed(&args, "--size", NULL, NULL, NULL));
    static const char *const sizes[] = {"1400", "1400x",     "x900",      "10x900", "1400x-4",
                                        "0x0",  "99999x900", "1400x900z", "",       "axb"};
    for (usize i = 0; i < ARRAY_LEN(sizes); i++)
        CHECK(!parsed(&args, "--size", sizes[i], NULL, NULL));
}

TEST(keymap_the_release_of_a_bound_key_is_the_release_of_the_default_key) {
    app_begin();
    keymap_is("[{\"context\": \"diff\", \"bindings\": {\"v\": \"comment-on-line\"}}]");
    on_page(PG_LOCAL, LS_REVIEW);
    CHECK_STR(CS(pressed("v")), S("shift-c"));
    // The lines selected while it is held end at the release of the key the view waits for.
    Event up = {.kind = EV_KEY_UP, .key = 'v', .key_char = 'v'};
    CHECK(keymap_translate(&up));
    CHECK_EQ(up.key, (u32)'c');
    CHECK_EQ(up.key_char, 0u);
    // Only that release: the next one of the same key is its own.
    Event again = {.kind = EV_KEY_UP, .key = 'v'};
    CHECK(keymap_translate(&again));
    CHECK_EQ(again.key, (u32)'v');
    // A key nobody bound is released as itself.
    CHECK_STR(CS(pressed("z")), S("z"));
    Event plain = {.kind = EV_KEY_UP, .key = 'z'};
    CHECK(keymap_translate(&plain));
    CHECK_EQ(plain.key, (u32)'z');
    off_page();
    keymap_is(NULL);
}

TEST(keymap_null_unbinds_and_an_unknown_action_does_nothing) {
    app_begin();
    keymap_is("[{\"bindings\": {\"cmd-w\": null, \"cmd-y\": \"no-such-action\"}}]");
    CHECK_STR(CS(pressed("cmd-w")), S(""));
    CHECK_STR(CS(pressed("cmd-y")), S(""));
    keymap_is(NULL);
}

TEST(keymap_a_context_holds_only_on_its_page) {
    app_begin();
    keymap_is("[{\"context\": \"inbox\", \"bindings\": {\"x\": \"done\"}},"
              " {\"context\": \"diff\", \"bindings\": {\"x\": \"toggle-reviewed\"}},"
              " {\"bindings\": {\"y\": \"done\"}}]");
    on_page(PG_INBOX, 0);
    CHECK_STR(CS(pressed("x")), S("shift-d"));
    CHECK_STR(CS(pressed("y")), S("shift-d"));
    off_page();
    on_page(PG_LOCAL, LS_REVIEW);
    CHECK_STR(CS(pressed("x")), S("shift-r"));
    // Done is not an action of a local review.
    CHECK_STR(CS(pressed("y")), S(""));
    off_page();
    on_page(PG_SETTINGS, 0);
    CHECK_STR(CS(pressed("x")), S("x"));
    off_page();
    keymap_is(NULL);
}

TEST(keymap_every_page_has_its_contexts) {
    app_begin();
    keymap_is("[{\"context\": \"pull\", \"bindings\": {\"x\": \"merge\"}},"
              " {\"context\": \"diff\", \"bindings\": {\"y\": \"review\"}},"
              " {\"context\": \"files\", \"bindings\": {\"z\": \"toggle-blame\"}}]");
    static const struct {
        PageKind kind;
        u8 section;
        const char *x, *y, *z;
    } k_pages[] = {
        {PG_INBOX, 0, "x", "y", "z"},
        {PG_ITEM, SEC_DISCUSSION, "shift-m", "y", "z"},
        {PG_ITEM, SEC_CHANGES, "shift-m", "r", "z"},
        {PG_ITEM, SEC_COMMITS, "shift-m", "r", "z"},
        {PG_ITEM, SEC_CHECKS, "shift-m", "r", "z"},
        {PG_REPO, RS_HOME, "x", "y", "z"},
        {PG_REPO, RS_FILES, "x", "y", "b"},
        {PG_REPO, RS_COMMITS, "x", "y", "z"},
        {PG_LOCAL, LS_REVIEW, "x", "r", "z"},
        {PG_LOCAL, LS_FILES, "x", "y", "b"},
        {PG_LOCAL, LS_COMMITS, "x", "r", "z"},
        {PG_LOCAL, LS_DISCUSSION, "x", "y", "z"},
        {PG_SETTINGS, 0, "x", "y", "z"},
    };
    for (usize i = 0; i < ARRAY_LEN(k_pages); i++) {
        on_page(k_pages[i].kind, k_pages[i].section);
        CHECK_STR(CS(pressed("x")), CS(k_pages[i].x));
        CHECK_STR(CS(pressed("y")), CS(k_pages[i].y));
        CHECK_STR(CS(pressed("z")), CS(k_pages[i].z));
        off_page();
    }
    // In a pull request's changes the diff's key wins over the pull request's.
    keymap_is("[{\"context\": \"pull\", \"bindings\": {\"x\": \"merge\"}},"
              " {\"context\": \"diff\", \"bindings\": {\"q\": \"resolve-thread\"}}]");
    on_page(PG_ITEM, SEC_CHANGES);
    CHECK_STR(CS(pressed("q")), S("shift-s"));
    off_page();
    keymap_is(NULL);
}

TEST(keymap_what_cannot_be_read_is_left_out) {
    app_begin();
    // Not a list: nothing is bound.
    keymap_is("{\"bindings\": {\"x\": \"next-row\"}}");
    CHECK_STR(CS(pressed("x")), S("x"));
    keymap_is("[{\"bindings\": {\"x\": \"next-row\"}");
    CHECK_STR(CS(pressed("x")), S("x"));
    // A group without bindings, keys that name none and a context too long are skipped; the
    // bindings around them are read. A value that is not a name unbinds.
    keymap_is("[7, {\"context\": \"inbox\"}, {\"bindings\": [1]},"
              " {\"bindings\": {\"hyper-q\": \"refresh\", \"x\": \"next-row\", \"y\": 3}},"
              " {\"context\": \"a-context-far-too-long\", \"bindings\": {\"z\": \"refresh\"}},"
              " {\"bindings\": {\"q\": \"previous-row\"}}]");
    CHECK_STR(CS(pressed("x")), S("j"));
    CHECK_STR(CS(pressed("y")), S(""));
    CHECK_STR(CS(pressed("z")), S("z"));
    CHECK_STR(CS(pressed("q")), S("k"));
    // The first binding of a key is the one that holds; its release is that of the key it
    // became, and no other key up is changed.
    keymap_is("[{\"bindings\": {\"x\": \"next-row\"}}, {\"bindings\": {\"x\": \"refresh\"}}]");
    CHECK_STR(CS(pressed("x")), S("j"));
    Event other = {.kind = EV_KEY_UP, .key = 'q'};
    CHECK(keymap_translate(&other));
    CHECK_EQ(other.key, 'q');
    Event up = {.kind = EV_KEY_UP, .key = 'x'};
    CHECK(keymap_translate(&up));
    CHECK_EQ(up.key, 'j');
    // Before the connection there are no pages, and no keys of theirs.
    g.connected = false;
    CHECK_STR(CS(pressed("x")), S("x"));
    // The character a key types counts as the key, Shift aside.
    g.connected = true;
    Event ev = {.kind = EV_KEY_DOWN, .key = '7', .mods = MOD_SHIFT, .key_char = 'x'};
    CHECK(keymap_translate(&ev));
    CHECK_EQ(ev.key, 'j');
    CHECK_EQ(ev.mods, 0);
    CHECK_EQ(ev.key_char, 0);
    keymap_is(NULL);
}

TEST(keymap_the_key_shown_follows_the_page) {
    app_begin();
    keymap_is("[{\"context\": \"inbox\", \"bindings\": {\"x\": \"done\", \"s\": null}}]");
    u32 key = 'd', mods = MOD_SHIFT;
    keymap_shown(&key, &mods);
    CHECK_EQ(mods, MOD_SHIFT);
    on_page(PG_INBOX, 0);
    keymap_shown(&key, &mods);
    CHECK_EQ(key, 'x');
    CHECK_EQ(mods, 0);
    key = 's', mods = 0;
    keymap_shown(&key, &mods);
    CHECK_EQ(key, 0);
    // A menu or a dialog shows its own keys.
    g.overlay = OV_ABOUT;
    key = 'd', mods = MOD_SHIFT;
    keymap_shown(&key, &mods);
    CHECK_EQ(key, 'd');
    g.overlay = OV_NONE;
    off_page();
    key = 'd', mods = MOD_SHIFT;
    keymap_shown_anywhere(&key, &mods);
    CHECK_EQ(key, 'd');
    keymap_is(NULL);
}

TEST(keymap_says_what_it_cannot_read) {
    app_begin();
    g.toast[0] = 0;
    keymap_is("[{\"bindings\": {\"x\": \"next-row\"}}]");
    CHECK_STR(CS(g.toast), S(""));
    keymap_is("[{\"bindings\": {\"hyper-q\": \"refresh\"}}]");
    CHECK_STR(CS(g.toast), S("keymap: cannot read \"hyper-q\""));
    keymap_is("{}");
    CHECK_STR(CS(g.toast), S("keymap.json: must be a list of groups"));
    g.toast[0] = 0;
    keymap_is("[{");
    CHECK(str_starts_with(CS(g.toast), S("keymap.json: ")));
    // An action of another page is not an unknown one: the key does nothing, in silence.
    keymap_is("[{\"bindings\": {\"x\": \"merge\", \"y\": \"no-such-action\"}}]");
    g.toast[0] = 0;
    CHECK_STR(CS(pressed("x")), S(""));
    CHECK_STR(CS(g.toast), S(""));
    CHECK_STR(CS(pressed("y")), S(""));
    CHECK_STR(CS(g.toast), S("unknown action \"no-such-action\""));
    g.toast[0] = 0;
    keymap_is(NULL);
}

TEST(keymap_a_text_field_keeps_the_plain_keys) {
    app_begin();
    keymap_is("[{\"bindings\": {\"x\": \"next-row\", \"cmd-e\": \"refresh\"}},"
              " {\"context\": \"field\", \"bindings\": {\"cmd-d\": \"send\"}}]");
    CHECK_STR(CS(pressed("cmd-d")), S("cmd-d"));
    g.focus = 7;
    CHECK_STR(CS(pressed("x")), S("x"));
    CHECK_STR(CS(pressed("cmd-e")), S("cmd-r"));
    CHECK_STR(CS(pressed("cmd-d")), S("cmd-enter"));
    g.focus = 0;
    // A menu or a dialog hears its own keys.
    g.overlay = OV_ABOUT;
    CHECK_STR(CS(pressed("x")), S("x"));
    keymap_is(NULL);
}

TEST(keymap_the_key_shown_is_the_persons) {
    app_begin();
    keymap_is("[{\"bindings\": {\"cmd-shift-r\": \"refresh\", \"cmd-w\": null}}]");
    u32 key = 'r', mods = MOD_CMD;
    keymap_shown_anywhere(&key, &mods);
    CHECK_STR(CS(keymap_keys_name(key, mods)), S("cmd-shift-r"));
    key = 'w', mods = MOD_CMD;
    keymap_shown_anywhere(&key, &mods);
    CHECK_EQ(key, 0);
    key = 't', mods = MOD_CMD;
    keymap_shown(&key, &mods);
    CHECK_STR(CS(keymap_keys_name(key, mods)), S("cmd-t"));
    keymap_is(NULL);
}

// The default keymap is a keymap.json: read as one, it changes no key.
TEST(keymap_default_text_is_a_keymap_that_changes_nothing) {
    app_begin();
    ByteBuf text = {0};
    keymap_default_text(&text);
    array_push(&text, 0);
    Arena *a = arena_new(KB(64));
    Str error = {0};
    JsonValue *v = json_parse(a, (Str){(char *)text.items, text.len - 1}, &error);
    CHECK(v && v->type == JSON_ARRAY);
    u32 seen = 0;
    keymap_is((const char *)text.items);
    for (u32 i = 0; v && i < v->item_count; i++) {
        const JsonValue *b = json_get(v->items[i], "bindings");
        Str context = json_str(json_get(v->items[i], "context"), S(""));
        g.focus = str_eq(context, S("field")) ? 7 : 0;
        if (str_eq(context, S("inbox"))) on_page(PG_INBOX, 0);
        if (str_eq(context, S("pull"))) on_page(PG_ITEM, SEC_DISCUSSION);
        if (str_eq(context, S("diff"))) on_page(PG_LOCAL, LS_REVIEW);
        if (str_eq(context, S("files"))) on_page(PG_LOCAL, LS_FILES);
        for (u32 k = 0; b && k < b->member_count; k++, seen++) {
            const char *keys = str_cstr(a, b->members[k].key);
            // In a field the plain keys are text.
            if (g.focus && !strstr(keys, "cmd-") && !strstr(keys, "ctrl-")) continue;
            CHECK_STR(CS(pressed(keys)), CS(keys));
        }
        if (context.len && !str_eq(context, S("field"))) off_page();
    }
    CHECK(seen > 60);
    g.focus = 0;
    arena_free(a);
    array_free(&text);
    keymap_is(NULL);
}

TEST(keymap_template_is_read_and_binds_nothing) {
    app_begin();
    ByteBuf text = {0};
    keymap_template_text(&text);
    array_push(&text, 0);
    keymap_is((const char *)text.items);
    array_free(&text);
    CHECK_STR(CS(pressed("x")), S("x"));
    CHECK_STR(CS(pressed("cmd-shift-r")), S("cmd-shift-r"));
    keymap_is(NULL);
}

// Any name of a key that is read is written back as a name that reads the same.
PROP(keymap_prop_keys_read_back, 300) {
    app_begin();
    static const char *const names[] = {"a",     "z",    "0",      "/",     "[",   "-",
                                        ",",     "left", "pageup", "enter", "tab", "escape",
                                        "space", "f1",   "f12",    "delete"};
    const char *name = names[prop_range_u32(p, 0, (u32)ARRAY_LEN(names) - 1)];
    u32 m = prop_range_u32(p, 0, 15);
    const char *keys = fmt("%s%s%s%s%s", (m & 1) ? "ctrl-" : "", (m & 2) ? "alt-" : "",
                           (m & 4) ? "cmd-" : "", (m & 8) ? "shift-" : "", name);
    prop_note(p, "keys: %s", keys);
    u32 key, mods, key2, mods2;
    PROP_CHECK(keymap_parse_keys(str_from_cstr(keys), &key, &mods));
    const char *back = keymap_keys_name(key, mods);
    prop_note(p, "back: %s", back);
    PROP_CHECK(keymap_parse_keys(str_from_cstr(back), &key2, &mods2));
    PROP_CHECK(key == key2 && mods == mods2);
}

// --- the files in a tab ------------------------------------------------------------------------

static bool same_color(Color a, Color b) {
    return memcmp(&a, &b, sizeof a) == 0;
}

TEST(theme_dark_and_light_are_the_two_palettes) {
    app_begin();
    theme_set(true);
    CHECK(same_color(T.bg, color_rgb(0x282c33)));
    CHECK(same_color(T.text, color_rgb(0xacb2be)));
    CHECK(same_color(T.accent, color_rgb(0x74ade8)));
    CHECK(same_color(T.add_bg, color_rgb(0x39413e)));
    CHECK(same_color(T.del_bg, color_rgb(0x40363d)));
    CHECK(same_color(T.syn_keyword, color_rgb(0xb477cf)));
    theme_set(false);
    CHECK(same_color(T.bg, color_rgb(0xfafafa)));
    CHECK(same_color(T.text, color_rgb(0x24292e)));
    CHECK(same_color(T.accent, color_rgb(0x1d6fe0)));
    theme_set(true);
}

// The tabs a test opened, closed again; the first stands for the inbox.
static void tabs_begin(void) {
    g.connected = true;
    g.overlay = OV_NONE;
    g.focus = 0;
    on_page(PG_INBOX, 0);
}

static void tabs_end(void) {
    while (g.tabs.len) off_page();
}

// The colors of the tab of a file: a string before a colon is a key, and what is in a comment
// is neither a key nor a string.
TEST(config_colors_tell_keys_strings_and_comments) {
    app_begin();
    Str text =
        S("{ \"a\": \"b\", // \"c\": 1\n  \"n\": -1.5e3, \"t\": true, /* \"x\" */ \"u\": nul }");
    u8 *c = arena_push(g.frame, text.len + 1, 1);
    config_colors(text, c);
    CHECK_EQ(c[0], SYN_NONE);
    CHECK_EQ(c[2], SYN_FUNC);
    CHECK_EQ(c[4], SYN_FUNC);
    CHECK_EQ(c[5], SYN_NONE);
    CHECK_EQ(c[7], SYN_STRING);
    CHECK_EQ(c[9], SYN_STRING);
    usize nl = str_find_char(text, '\n');
    for (usize i = 12; i < nl; i++) CHECK_EQ(c[i], SYN_COMMENT);
    CHECK_EQ(c[nl], SYN_NONE); // the line break ends the comment
    usize n = str_find(text, S("-1.5e3"));
    for (usize i = n; i < n + 6; i++) CHECK_EQ(c[i], SYN_NUMBER);
    CHECK_EQ(c[n + 6], SYN_NONE);
    usize t = str_find(text, S("true"));
    CHECK_EQ(c[t], SYN_KEYWORD);
    CHECK_EQ(c[t + 3], SYN_KEYWORD);
    usize b = str_find(text, S("/*"));
    for (usize i = b; i < b + 9; i++) CHECK_EQ(c[i], SYN_COMMENT);
    CHECK_EQ(c[b + 9], SYN_NONE);
    CHECK_EQ(c[b + 10], SYN_FUNC);
    // A word that is no value has no color.
    CHECK_EQ(c[str_find(text, S("nul"))], SYN_NONE);
    // A string left open ends with its line.
    Str open = S("\"abc\n1");
    config_colors(open, c);
    CHECK_EQ(c[3], SYN_STRING);
    CHECK_EQ(c[4], SYN_NONE);
    CHECK_EQ(c[5], SYN_NUMBER);
}

// What the tab says of a text: where it stops being JSON, what the whole must be, and the
// keys of the settings Rev does not read.
TEST(config_check_says_what_is_wrong_and_where) {
    app_begin();
    ConfigNote *notes;
    CHECK_EQ(config_check(g.frame, CFG_SETTINGS, S("{\n  \"editor\": \"\",\n}\n"), &notes), 0);
    CHECK_EQ(config_check(g.frame, CFG_KEYMAP, S("[ { \"bindings\": {} } ]"), &notes), 0);
    CHECK_EQ(config_check(g.frame, CFG_SETTINGS, S("{\n\n  \"editor\" \"\"\n}"), &notes), 1);
    CHECK(notes[0].error);
    CHECK_EQ(notes[0].line, 3);
    CHECK(str_starts_with(notes[0].text, S("line 3")));
    CHECK_EQ(config_check(g.frame, CFG_SETTINGS, S("[]"), &notes), 1);
    CHECK(notes[0].error && notes[0].line == 1);
    CHECK_EQ(config_check(g.frame, CFG_KEYMAP, S("{}"), &notes), 1);
    CHECK(notes[0].error);
    CHECK_EQ(config_check(g.frame, CFG_SETTINGS, S(""), &notes), 1);
    CHECK(notes[0].error && notes[0].line >= 1);
    // Unknown keys: of the top level and of an object whose keys are fixed, not of the
    // agents, which are named freely, nor inside a comment or a list.
    Str text = S("{\n"
                 "  \"editr\": \"x\",\n"
                 "  // \"nothing\": 1,\n"
                 "  \"telemetry\": { \"metrics\": true,\n"
                 "    \"metric\": true },\n"
                 "  \"agents\": { \"Mine\": { \"command\": [\"a\"] } },\n"
                 "  \"groups\": [ { \"name\": \"A\", \"other\": 1 } ],\n"
                 "  \"status_bar\": false\n"
                 "}\n");
    CHECK_EQ(config_check(g.frame, CFG_SETTINGS, text, &notes), 2);
    CHECK(!notes[0].error && notes[0].line == 2);
    CHECK(str_find(notes[0].text, S("\"editr\"")) != STR_NPOS);
    CHECK(!notes[1].error && notes[1].line == 5);
    CHECK(str_find(notes[1].text, S("\"metric\"")) != STR_NPOS);
    // The keymap's keys are free.
    CHECK_EQ(config_check(g.frame, CFG_KEYMAP, S("[ { \"anything\": 1 } ]"), &notes), 0);
    // Every key of the defaults is known.
    ByteBuf def = {0};
    settings_default_text(&def);
    CHECK_EQ(config_check(g.frame, CFG_SETTINGS, (Str){(char *)def.items, def.len}, &notes), 0);
    array_free(&def);
}

// Any text can be in the tab while it is typed: it is colored and checked without harm, and
// what is said of it names a line of it.
PROP(config_prop_any_text_is_colored_and_checked, 300) {
    app_begin();
    static const char *const k_keys[] = {"theme", "editor", "telemetry", "metrics", "agents",
                                         "ai",    "groups", "bindings",  "context", "nothing"};
    Str text = gen_hostile(p, k_keys, ARRAY_LEN(k_keys));
    prop_note(p, "text: %.*s", STR_ARG(text));
    u8 *c = arena_push(g.frame, text.len + 1, 1);
    c[text.len] = 0x55;
    config_colors(text, c);
    PROP_CHECK(c[text.len] == 0x55);
    for (usize i = 0; i < text.len; i++) PROP_CHECK(c[i] <= SYN_FUNC);
    u32 lines = 1;
    for (usize i = 0; i < text.len; i++) lines += text.ptr[i] == '\n';
    for (u32 which = CFG_SETTINGS; which <= CFG_KEYMAP; which++) {
        ConfigNote *notes;
        u32 n = config_check(g.frame, which, text, &notes);
        PROP_CHECK(n <= 20);
        for (u32 i = 0; i < n; i++) {
            PROP_CHECK(notes[i].line >= 1 && notes[i].text.len > 0);
            if (!notes[i].error) PROP_CHECK(notes[i].line <= lines);
        }
        // Text that is read as JSON has no error, and text that is not has exactly one.
        Str error = {0};
        bool json = json_parse(g.frame, text, &error) != NULL;
        u32 errors = 0;
        for (u32 i = 0; i < n; i++) errors += notes[i].error;
        if (!json) PROP_CHECK(errors == 1 && n == 1);
    }
}

TEST(config_open_writes_the_file_there_is_not) {
    app_begin();
    tabs_begin();
    os_remove_file(config_path("settings.json"));
    os_remove_file(config_path("keymap.json"));
    settings_load();
    config_open(CFG_SETTINGS);
    config_open(CFG_KEYMAP);
    Str text;
    CHECK(os_read_file(g.frame, config_path("settings.json"), &text));
    CHECK(str_find(text, S("\"theme\": \"rev-dark\"")) != STR_NPOS);
    CHECK(os_read_file(g.frame, config_path("keymap.json"), &text));
    CHECK(str_starts_with(text, S("// Rev keymap.")));
    // The defaults are not files.
    config_open(CFG_DEFAULT_SETTINGS);
    config_open(CFG_DEFAULT_KEYMAP);
    CHECK_EQ(g.tabs.len, 5);
    CHECK_EQ(g.tabs.items[4].hist.items[0]->kind, PG_CONFIG);
    CHECK_EQ(g.tabs.items[4].hist.items[0]->section, CFG_DEFAULT_KEYMAP);
    tabs_end();
    os_remove_file(config_path("settings.json"));
    os_remove_file(config_path("keymap.json"));
}

TEST(config_open_keeps_the_file_there_is_and_one_tab_for_it) {
    app_begin();
    tabs_begin();
    Str mine = S("// mine\n[]\n");
    CHECK(os_write_file(config_path("keymap.json"), mine));
    config_open(CFG_KEYMAP);
    config_open(CFG_DEFAULT_KEYMAP);
    config_open(CFG_KEYMAP);
    CHECK_EQ(g.tabs.len, 3);
    CHECK_EQ(g.tab, 1);
    Str text;
    CHECK(os_read_file(g.frame, config_path("keymap.json"), &text));
    CHECK_STR(text, mine);
    // What is not one of the four opens nothing, and neither does the connection page.
    config_open(CFG_DEFAULT_KEYMAP + 1);
    g.connected = false;
    config_open(CFG_SETTINGS);
    CHECK_EQ(g.tabs.len, 3);
    tabs_end();
    os_remove_file(config_path("keymap.json"));
}

// A file changed by another program is read again, and a tab showing it reads it again too.
TEST(config_poll_applies_a_file_that_changed) {
    app_begin();
    tabs_begin();
    CHECK(os_write_file(config_path("settings.json"), S("{\"theme\": \"rev-light\"}")));
    os_remove_file(config_path("keymap.json"));
    config_reload();
    CHECK_EQ(g.settings.theme, THEME_LIGHT);
    CHECK_STR(CS(pressed("x")), S("x"));
    config_open(CFG_SETTINGS);
    Page *tab = g.tabs.items[1].hist.items[0];
    tab->config_loaded = true;
    // Nothing changed: nothing is read.
    g.settings.theme = THEME_SYSTEM;
    config_poll();
    CHECK_EQ(g.settings.theme, THEME_SYSTEM);
    CHECK(tab->config_loaded);
    usleep(20000);
    CHECK(os_write_file(config_path("settings.json"), S("{\"theme\": \"rev-dark\"}")));
    config_poll();
    CHECK_EQ(g.settings.theme, THEME_DARK);
    CHECK(!tab->config_loaded);
    // The keymap appearing is a change as well.
    CHECK(os_write_file(config_path("keymap.json"), S("[{\"bindings\": {\"x\": \"next-row\"}}]")));
    config_poll();
    CHECK_STR(CS(pressed("x")), S("j"));
    os_remove_file(config_path("keymap.json"));
    config_poll();
    CHECK_STR(CS(pressed("x")), S("x"));
    tabs_end();
    os_remove_file(config_path("settings.json"));
    settings_load();
}

// A keymap.json of any content is read without harm, and a key then pressed is a key or nothing.
PROP(keymap_prop_any_file_is_read, 400) {
    app_begin();
    static const char *const k_keys[] = {"context", "bindings", "cmd-t", "j",     "shift-d",
                                         "inbox",   "refresh",  "done",  "cmd-,", "enter"};
    Str text = gen_hostile(p, k_keys, ARRAY_LEN(k_keys));
    prop_note(p, "keymap.json: %.*s", STR_ARG(text));
    PROP_CHECK(os_write_file(config_path("keymap.json"), text));
    g.connected = true;
    g.overlay = OV_NONE;
    g.focus = 0;
    keymap_load();
    static const char *const tries[] = {"j", "cmd-t", "shift-d", "enter", "cmd-,"};
    for (usize i = 0; i < ARRAY_LEN(tries); i++) {
        Event ev = {.kind = EV_KEY_DOWN};
        PROP_CHECK(keymap_parse_keys(str_from_cstr(tries[i]), &ev.key, &ev.mods));
        if (keymap_translate(&ev)) PROP_CHECK(keymap_keys_name(ev.key, ev.mods)[0] != 0);
    }
    os_remove_file(config_path("keymap.json"));
    keymap_load();
}

TEST(settings_recent_keeps_the_newest_first_and_once) {
    app_begin();
    os_remove_file(config_path("settings.json"));
    os_remove_file(store_path("state.json"));
    settings_load();
    settings_add_recent("acme/widgets");
    settings_add_recent("acme/gears");
    settings_add_recent("acme/widgets");
    CHECK_EQ(g.settings.recent_count, 2);
    CHECK_STR(CS(g.settings.recent[0]), S("acme/widgets"));
    CHECK_STR(CS(g.settings.recent[1]), S("acme/gears"));
    for (u32 i = 0; i < 40; i++) settings_add_recent(fmt("acme/r%u", i));
    CHECK_EQ(g.settings.recent_count, ARRAY_LEN(g.settings.recent));
    CHECK_STR(CS(g.settings.recent[0]), S("acme/r39"));
}

// --- the groups of the inbox -------------------------------------------------------------------

static void two_groups(const Rule *rule) {
    memset(&g.settings, 0, sizeof g.settings);
    g.settings.group_count = 2;
    snprintf(g.settings.groups[0].name, sizeof g.settings.groups[0].name, "First");
    g.settings.groups[0].rule_count = 1;
    g.settings.groups[0].rules[0] = *rule;
    snprintf(g.settings.groups[1].name, sizeof g.settings.groups[1].name, "Rest");
}

static Item item_of(const char *owner, const char *repo, ItemKind kind) {
    Item it = {.kind = kind, .number = 1};
    snprintf(it.owner, sizeof it.owner, "%s", owner);
    snprintf(it.repo, sizeof it.repo, "%s", repo);
    return it;
}

TEST(inbox_group_repository_patterns) {
    app_begin();
    Item it = item_of("acme", "widgets", IT_PULL);
    static const struct {
        const char *repos;
        u32 group;
    } k_cases[] = {
        {"acme/widgets", 0},
        {"ACME/Widgets", 0},
        {"acme/*", 0},
        {"acme", 0},
        {"other/x, acme/widgets", 0},
        {"  other/x ,  acme/* ", 0},
        {"acme/widget", 1},
        {"acme/widgets2", 1},
        {"acm", 1},
        {"acm/*", 1},
        {"widgets", 1},
        {"other/widgets", 1},
        {"other/*", 1},
        {",, ,", 1},
        {"", 0}, // no condition: every repository
    };
    for (u32 i = 0; i < ARRAY_LEN(k_cases); i++) {
        Rule r = {0};
        snprintf(r.repos, sizeof r.repos, "%s", k_cases[i].repos);
        two_groups(&r);
        if (item_group(&it) != k_cases[i].group)
            test_fail(__FILE__, __LINE__, "repos \"%s\": group %u, expected %u", k_cases[i].repos,
                      item_group(&it), k_cases[i].group);
    }
}

TEST(inbox_group_type_author_and_pings) {
    app_begin();
    Item pull = item_of("acme", "widgets", IT_PULL), issue = item_of("acme", "widgets", IT_ISSUE);
    Rule r = {.type = 1};
    two_groups(&r);
    CHECK_EQ(item_group(&pull), 0);
    CHECK_EQ(item_group(&issue), 1);
    r.type = 2;
    two_groups(&r);
    CHECK_EQ(item_group(&pull), 1);
    CHECK_EQ(item_group(&issue), 0);

    // An author is only known once the item's data is there.
    r = (Rule){.authors = "grace, dependabot[bot]"};
    two_groups(&r);
    CHECK_EQ(item_group(&pull), 1);
    ItemData d = {.author = S("Grace")};
    pull.d = &d;
    CHECK_EQ(item_group(&pull), 0);
    d.author = S("linus");
    CHECK_EQ(item_group(&pull), 1);
    d.author = S("dependabot[bot]");
    CHECK_EQ(item_group(&pull), 0);

    // Item pings count all the activity; new pings only what came after Done.
    r = (Rule){.item_ping = PING_MENTION};
    two_groups(&r);
    d = (ItemData){.mentions_me = true};
    CHECK_EQ(item_group(&pull), 0);
    r = (Rule){.new_ping = PING_MENTION};
    two_groups(&r);
    CHECK_EQ(item_group(&pull), 1);
    d.new_mention = true;
    CHECK_EQ(item_group(&pull), 0);
    CHECK(item_is_new_ping(&pull));
    d = (ItemData){.review_requested = true, .new_team_ping = true};
    CHECK_EQ(item_group(&pull), 1);
    r = (Rule){.new_ping = PING_TEAM | PING_REVIEW};
    two_groups(&r);
    CHECK_EQ(item_group(&pull), 0);

    // The notification's reason counts as new while it is unread.
    pull.d = NULL;
    snprintf(pull.reason, sizeof pull.reason, "review_requested");
    CHECK_EQ(item_group(&pull), 1);
    CHECK(!item_is_new_ping(&pull));
    pull.unread = true;
    CHECK_EQ(item_group(&pull), 0);
    r = (Rule){.item_ping = PING_REVIEW};
    two_groups(&r);
    pull.unread = false;
    CHECK_EQ(item_group(&pull), 0);
    snprintf(pull.reason, sizeof pull.reason, "team_mention");
    CHECK_EQ(item_group(&pull), 1);
}

// Each ping alone, from each of the places that can say it, is the one the rule asks for.
TEST(inbox_group_each_ping_is_told_apart) {
    app_begin();
    static const u8 k_pings[] = {PING_MENTION, PING_REVIEW, PING_TEAM};
    static const char *const k_reasons[] = {"mention", "review_requested", "team_mention"};
    for (u32 have = 0; have < 3; have++) {
        for (u32 ask = 0; ask < 3; ask++) {
            u32 want = have == ask ? 0 : 1;
            // From the item's data: across all activity, and since Done.
            ItemData all = {
                .mentions_me = have == 0, .review_requested = have == 1, .team_ping = have == 2};
            ItemData fresh = {.new_mention = have == 0,
                              .new_review_request = have == 1,
                              .new_team_ping = have == 2};
            Item it = item_of("acme", "widgets", IT_PULL);
            Rule r = {.item_ping = k_pings[ask]};
            two_groups(&r);
            it.d = &all;
            CHECK_EQ(item_group(&it), want);
            it.d = &fresh;
            CHECK_EQ(item_group(&it), 1);
            r = (Rule){.new_ping = k_pings[ask]};
            two_groups(&r);
            CHECK_EQ(item_group(&it), want);
            CHECK(item_is_new_ping(&it));
            it.d = &all;
            CHECK_EQ(item_group(&it), 1);
            CHECK(!item_is_new_ping(&it));
            // From the notification's reason: new only while unread.
            it.d = NULL;
            snprintf(it.reason, sizeof it.reason, "%s", k_reasons[have]);
            CHECK_EQ(item_group(&it), 1);
            it.unread = true;
            CHECK_EQ(item_group(&it), want);
            r = (Rule){.item_ping = k_pings[ask]};
            two_groups(&r);
            it.unread = false;
            CHECK_EQ(item_group(&it), want);
        }
    }
    Item plain = item_of("acme", "widgets", IT_PULL);
    snprintf(plain.reason, sizeof plain.reason, "subscribed");
    plain.unread = true;
    CHECK(!item_is_new_ping(&plain));
}

// The labels of a row say each reason once, in the order they are drawn.
TEST(inbox_chips_say_why_a_row_is_there) {
    app_begin();
    RowChip c[ROW_CHIPS_MAX];
    Item pull = item_of("acme", "widgets", IT_PULL);
    snprintf(pull.reason, sizeof pull.reason, "subscribed");
    CHECK_EQ(inbox_chips(&pull, c), 0);

    // Before the pull request is read, the notification's reason is all there is.
    snprintf(pull.reason, sizeof pull.reason, "mention");
    CHECK_EQ(inbox_chips(&pull, c), 1);
    CHECK_EQ(c[0].icon, IC_MENTION);

    ItemData d = {.mentions_me = true, .review_requested = true, .new_count = 2, .new_commits = 1};
    pull.d = &d;
    pull.later = true;
    CHECK_EQ(inbox_chips(&pull, c), 5);
    CHECK_EQ(c[0].icon, IC_MENTION);
    CHECK_EQ(c[1].icon, IC_EYE);
    CHECK_EQ(c[2].icon, IC_COMMENT);
    CHECK(strcmp(c[2].name, "2 new") == 0);
    CHECK_EQ(c[3].icon, IC_DIFF);
    CHECK(c[3].opens_changes && !c[2].opens_changes);
    CHECK_EQ(c[4].icon, IC_CLOCK);

    // A review the person gave, with commits after it.
    snprintf(pull.reason, sizeof pull.reason, "subscribed");
    pull.later = false;
    d = (ItemData){.my_review = RV_APPROVED + 1, .commits_since_review = 2};
    CHECK_EQ(inbox_chips(&pull, c), 1);
    CHECK_EQ(c[0].icon, IC_CHECK);
    CHECK(c[0].dot);
    CHECK(strstr(c[0].tip, "2 commits since") != NULL);
    d = (ItemData){.my_review = RV_CHANGES + 1};
    CHECK_EQ(inbox_chips(&pull, c), 1);
    CHECK_EQ(c[0].icon, IC_X);
    CHECK(!c[0].dot);
    d = (ItemData){.team_ping = true};
    CHECK_EQ(inbox_chips(&pull, c), 1);
    CHECK_EQ(c[0].icon, IC_TEAM);

    // An issue has no changes to open.
    Item issue = item_of("acme", "widgets", IT_ISSUE);
    d = (ItemData){.new_commits = 1};
    issue.d = &d;
    CHECK_EQ(inbox_chips(&issue, c), 0);
}

// A group takes an item when any of its rules does, and groups are tried from the top.
TEST(inbox_group_any_rule_of_the_first_group_that_matches) {
    app_begin();
    Item it = item_of("acme", "widgets", IT_ISSUE);
    Settings *s = &g.settings;
    memset(s, 0, sizeof *s);
    s->group_count = 4;
    s->groups[0].rule_count = 2;
    snprintf(s->groups[0].rules[0].repos, sizeof s->groups[0].rules[0].repos, "other/x");
    s->groups[0].rules[1].type = 1;
    s->groups[1].rule_count = 3;
    snprintf(s->groups[1].rules[0].repos, sizeof s->groups[1].rules[0].repos, "other/y");
    snprintf(s->groups[1].rules[1].repos, sizeof s->groups[1].rules[1].repos, "other/z");
    snprintf(s->groups[1].rules[2].repos, sizeof s->groups[1].rules[2].repos, "a/*, acme/*");
    s->groups[2].rule_count = 1; // would match too, but comes later
    CHECK_EQ(item_group(&it), 1);
    s->groups[1].rule_count = 2; // the matching rule is no longer counted
    CHECK_EQ(item_group(&it), 2);
    s->groups[2].rules[0].type = 1;
    CHECK_EQ(item_group(&it), 3);
    // A group without rules takes nothing, unless it is the last.
    s->groups[2].rule_count = 0;
    CHECK_EQ(item_group(&it), 3);
    // An owner of one letter, and a pattern that is only the wildcard.
    Item small = item_of("a", "b", IT_ISSUE);
    CHECK_EQ(item_group(&small), 3);
    s->groups[1].rule_count = 3;
    CHECK_EQ(item_group(&small), 1);
    snprintf(s->groups[1].rules[2].repos, sizeof s->groups[1].rules[2].repos, "/*");
    CHECK_EQ(item_group(&small), 3);
}

static void gen_name(Prop *p, char *out, usize cap) {
    Str s = prop_from(p, S("abcAB-_.9"), 6);
    snprintf(out, cap, "%.*s", STR_ARG(s));
    // Not a name GitHub gives, and one Rev refuses: it is a folder.
    if (!out[0] || !strcmp(out, ".") || !strcmp(out, "..")) snprintf(out, cap, "a");
}

static void flip_case(Prop *p, char *s) {
    for (; *s; s++)
        if (prop_bool(p)) *s = (char)(*s >= 'a' && *s <= 'z' ? *s - 32 : *s);
}

// Whatever the rules, an item is in exactly one group, the first whose rule names its
// repository; a rule that names another owner never takes it.
PROP(inbox_prop_group_follows_the_repository, 400) {
    app_begin();
    char owner[16], repo[16], other[16];
    gen_name(p, owner, sizeof owner);
    gen_name(p, repo, sizeof repo);
    gen_name(p, other, sizeof other);
    Item it = item_of(owner, repo, prop_bool(p) ? IT_PULL : IT_ISSUE);
    Settings *s = &g.settings;
    memset(s, 0, sizeof *s);
    s->group_count = 2 + prop_u32(p, 4);
    u32 want = s->group_count - 1;
    prop_note(p, "item %s/%s", owner, repo);
    for (u32 i = 0; i + 1 < s->group_count; i++) {
        Rule *r = &s->groups[i].rules[0];
        s->groups[i].rule_count = 1;
        char mine[64], theirs[64];
        switch (prop_pick(p, 4)) {
        case 0: // another owner's, with the same repository name
            snprintf(theirs, sizeof theirs, "%s%s/%s", owner, "x", repo);
            snprintf(r->repos, sizeof r->repos, "%s, %sx/*", theirs, owner);
            break;
        case 1: // this owner's other repository
            snprintf(r->repos, sizeof r->repos, "%s/%s%s", owner, repo, other);
            break;
        case 2: // the repository itself, among others
            snprintf(mine, sizeof mine, "%s/%s", owner, repo);
            flip_case(p, mine);
            snprintf(r->repos, sizeof r->repos, "%sx/%s ,%s", other, repo, mine);
            if (want == s->group_count - 1) want = i;
            break;
        default: // every repository of the owner
            snprintf(mine, sizeof mine, "%s", owner);
            flip_case(p, mine);
            snprintf(r->repos, sizeof r->repos, "%s%s", mine, prop_bool(p) ? "/*" : "");
            if (want == s->group_count - 1) want = i;
            break;
        }
        prop_note(p, "group %u: repos \"%s\"", i, r->repos);
    }
    PROP_CHECK_EQ(item_group(&it), want);
}

// --- local threads -----------------------------------------------------------------------------

static void check_threads_equal(Prop *p, const LocalThreads *a, const LocalThreads *b) {
    PROP_CHECK_EQ(a->next_id, b->next_id);
    PROP_CHECK_EQ(a->review_requested, b->review_requested);
    PROP_CHECK_STR(CS(a->request_note), CS(b->request_note));
    PROP_CHECK_EQ(a->threads.len, b->threads.len);
    for (usize i = 0; i < a->threads.len && i < b->threads.len; i++) {
        const LocalThread *x = &a->threads.items[i], *y = &b->threads.items[i];
        PROP_CHECK_EQ(x->id, y->id);
        PROP_CHECK_STR(CS(x->path), CS(y->path));
        PROP_CHECK_EQ(x->line, y->line);
        PROP_CHECK_EQ(x->start_line, y->start_line);
        PROP_CHECK_EQ(x->left, y->left);
        PROP_CHECK_EQ(x->resolved, y->resolved);
        PROP_CHECK_EQ(x->resolved_at, y->resolved_at);
        PROP_CHECK_STR(CS(x->commit), CS(y->commit));
        PROP_CHECK_STR(CS(x->quote), CS(y->quote));
        PROP_CHECK_EQ(x->comments.len, y->comments.len);
        for (usize k = 0; k < x->comments.len && k < y->comments.len; k++) {
            const LocalComment *c = &x->comments.items[k], *e = &y->comments.items[k];
            PROP_CHECK_EQ(c->id, e->id);
            PROP_CHECK_STR(CS(c->author), CS(e->author));
            PROP_CHECK_STR(CS(c->body), CS(e->body));
            PROP_CHECK_EQ(c->time, e->time);
            PROP_CHECK_EQ(c->delivered, e->delivered);
        }
    }
}

// The comments of a local review are what Rev and `rev agent` exchange through a file: what
// one writes, the other reads, whatever the text.
PROP(threads_prop_saved_threads_load_back, 200) {
    app_begin();
    const char *top = "/tmp/rev-tests-worktree";
    char path[1024];
    local_threads_path(top, path, sizeof path);
    os_remove_file(path);
    LocalThreads t = {0};
    PROP_CHECK(local_threads_begin(&t, top));
    u32 n = 0;
    while (prop_more(p, &n, 3, 8)) {
        LocalThread *th =
            local_thread_add(&t, gen_cstr(p, 12), prop_u32(p, 5000), prop_u32(p, 5000),
                             prop_bool(p), gen_cstr(p, 10), prop_bool(p) ? gen_cstr(p, 40) : NULL);
        th->resolved = prop_bool(p);
        th->resolved_at = prop_i64(p, 0, 4000000000ll);
        u32 c = 0;
        while (prop_more(p, &c, 2, 5)) {
            local_thread_reply(&t, th, prop_bool(p) ? "you" : "agent", gen_cstr(p, 60));
            array_last(&th->comments).delivered = prop_bool(p);
        }
    }
    t.review_requested = prop_bool(p);
    gen_field(p, t.request_note, sizeof t.request_note, 40);
    PROP_CHECK(local_threads_commit(&t));

    LocalThreads back = {0};
    PROP_CHECK(local_threads_load(&back, top));
    check_threads_equal(p, &t, &back);
    // Nothing changed on disk: a second look reads nothing.
    PROP_CHECK(!local_threads_load(&back, top));
    for (usize i = 0; i < t.threads.len; i++)
        PROP_CHECK(local_thread_find(&back, t.threads.items[i].id) == &back.threads.items[i]);
    PROP_CHECK(local_thread_find(&back, t.next_id + 7) == NULL);
    local_threads_free(&t);
    local_threads_free(&back);
}

// The threads file is written by a program Rev does not control. Anything in it is read
// without harm, and what was read can be written and read again unchanged.
PROP(threads_prop_any_file_is_read_without_harm, 400) {
    app_begin();
    static const char *const k_keys[] = {"threads",
                                         "comments",
                                         "id",
                                         "path",
                                         "line",
                                         "left",
                                         "resolved",
                                         "commit",
                                         "quote",
                                         "author",
                                         "body",
                                         "time",
                                         "next_id",
                                         "delivered",
                                         "start_line",
                                         "resolved_at",
                                         "review_requested",
                                         "request_note"};
    const char *top = "/tmp/rev-tests-hostile";
    char path[1024];
    local_threads_path(top, path, sizeof path);
    Str text = gen_hostile(p, k_keys, ARRAY_LEN(k_keys));
    prop_note(p, "threads file: %.*s", STR_ARG(text));
    PROP_CHECK(os_write_file(path, text));
    LocalThreads t = {0};
    PROP_CHECK(local_threads_begin(&t, top));
    for (usize i = 0; i < t.threads.len; i++) {
        const LocalThread *th = &t.threads.items[i];
        PROP_CHECK(th->path && th->commit && th->quote);
        for (usize k = 0; k < th->comments.len; k++)
            PROP_CHECK(th->comments.items[k].author && th->comments.items[k].body);
    }
    PROP_CHECK(local_threads_commit(&t));
    LocalThreads back = {0};
    PROP_CHECK(local_threads_load(&back, top));
    check_threads_equal(p, &t, &back);
    local_threads_free(&t);
    local_threads_free(&back);
    os_remove_file(path);
}

// Rev and `rev agent` each hold their own copy of the threads. A comment one of them writes
// is kept by a change the other then makes from a copy read before it, and the two comments
// get different numbers.
PROP(threads_prop_two_writers_keep_each_other_s_comments, 100) {
    app_begin();
    const char *top = "/tmp/rev-tests-two-writers";
    char path[1024];
    local_threads_path(top, path, sizeof path);
    os_remove_file(path);
    LocalThreads writers[2] = {{0}, {0}};
    local_threads_load(&writers[0], top);
    local_threads_load(&writers[1], top);
    u32 written = 0, turns = 2 + prop_pick(p, 6);
    for (u32 i = 0; i < turns; i++) {
        // Whoever writes holds what it read at its own last turn, or at the start.
        LocalThreads *t = &writers[prop_pick(p, 2)];
        PROP_CHECK(local_threads_begin(t, top));
        PROP_CHECK_EQ(t->threads.len, written);
        if (written && prop_bool(p)) {
            LocalThread *th = &t->threads.items[prop_pick(p, written)];
            local_thread_reply(t, th, "agent", fmt("reply %u", i));
        } else {
            LocalThread *th = local_thread_add(t, "a.c", i + 1, 0, false, "", "");
            local_thread_reply(t, th, "you", fmt("comment %u", i));
            written++;
        }
        PROP_CHECK(local_threads_commit(t));
    }
    LocalThreads back = {0};
    PROP_CHECK(local_threads_load(&back, top));
    u64 seen[64];
    u32 seen_count = 0, comments = 0;
    for (usize i = 0; i < back.threads.len; i++) {
        const LocalThread *th = &back.threads.items[i];
        seen[seen_count++] = th->id;
        for (usize k = 0; k < th->comments.len; k++) seen[seen_count++] = th->comments.items[k].id;
        comments += (u32)th->comments.len;
    }
    PROP_CHECK_EQ(comments, turns);
    PROP_CHECK_EQ(back.threads.len, written);
    for (u32 i = 0; i < seen_count; i++)
        for (u32 k = i + 1; k < seen_count; k++) PROP_CHECK(seen[i] != seen[k]);
    local_threads_free(&writers[0]);
    local_threads_free(&writers[1]);
    local_threads_free(&back);
    os_remove_file(path);
}

// The data and configuration folders as ones nothing can be written in, for as long as the
// test says: what a full disk or a folder taken away does to a save.
static char g_real_data_dir[sizeof g.data_dir], g_real_config_dir[sizeof g.config_dir];

static void folders_unwritable(bool on) {
    if (on) {
        memcpy(g_real_data_dir, g.data_dir, sizeof g.data_dir);
        memcpy(g_real_config_dir, g.config_dir, sizeof g.config_dir);
        snprintf(g.data_dir, sizeof g.data_dir, "%s/not-a-folder", g_real_data_dir);
        snprintf(g.config_dir, sizeof g.config_dir, "%s/not-a-folder", g_real_data_dir);
    } else {
        memcpy(g.data_dir, g_real_data_dir, sizeof g.data_dir);
        memcpy(g.config_dir, g_real_config_dir, sizeof g.config_dir);
    }
}

// A comment that could not be written is not shown as if it were kept: the save says so, and
// the next look reads the file as it is.
TEST(threads_unsaved_change_is_reported_and_read_again) {
    app_begin();
    const char *top = "/tmp/rev-tests-unsaved";
    char path[1024];
    local_threads_path(top, path, sizeof path);
    os_remove_file(path);
    LocalThreads t = {0};
    CHECK(local_threads_begin(&t, top));
    local_thread_reply(&t, local_thread_add(&t, "a.c", 1, 0, false, "", ""), "you", "kept");
    CHECK(local_threads_commit(&t));

    CHECK(local_threads_begin(&t, top));
    local_thread_reply(&t, local_thread_add(&t, "a.c", 2, 0, false, "", ""), "you", "lost");
    // The file's folder goes away between the lock and the write.
    snprintf(t.path, sizeof t.path, "%s/not-a-folder/threads.json", g.data_dir);
    g.toast[0] = 0;
    CHECK(!local_threads_commit(&t));
    CHECK(strstr(g.toast, "could not be saved") != NULL);
    CHECK(local_threads_load(&t, top));
    CHECK_EQ(t.threads.len, 1);
    if (t.threads.len == 1 && t.threads.items[0].comments.len == 1)
        CHECK_STR(CS(t.threads.items[0].comments.items[0].body), S("kept"));

    folders_unwritable(true);
    g.toast[0] = 0;
    bool locked = local_threads_begin(&t, top);
    folders_unwritable(false);
    CHECK(!locked);
    CHECK(strstr(g.toast, "could not be saved") != NULL);
    local_threads_free(&t);
    os_remove_file(path);
    g.toast[0] = 0;
}

// --- saving -------------------------------------------------------------------------------------

// Every save says whether its file was written.
TEST(store_saves_report_what_was_not_written) {
    app_begin();
    settings_load();
    Item it = {.owner = "acme", .repo = "unsaved", .number = 4};
    Draft *d = draft_add(&it, "a.c", 1, 0, false, "kept in memory", "");
    u64 draft = d->id;
    CHECK(inbox_save() && outbox_save() && settings_write_file() && drafts_save(&it));

    folders_unwritable(true);
    CHECK(!inbox_save());
    CHECK(!outbox_save());
    CHECK(!settings_save());
    CHECK(!settings_write_file());
    CHECK(!drafts_save(&it));
    // A draft that cannot be saved is not made, and one deleted says its file did not follow.
    CHECK(draft_add(&it, "b.c", 2, 0, false, "not kept", "") == NULL);
    CHECK_EQ(drafts_of(&it)->len, 1);
    snprintf(g.token, sizeof g.token, "ghp_testtoken");
    g.toast[0] = 0;
    CHECK(!token_save());
    CHECK(strstr(g.toast, "token") != NULL && strstr(g.toast, "ghp_") == NULL);
    folders_unwritable(false);

    // What failed is written by the next save that can.
    os_remove_file(config_path("settings.json"));
    CHECK(settings_save());
    CHECK(os_file_info(config_path("settings.json")).exists);
    CHECK(inbox_save() && outbox_save() && drafts_save(&it));
    CHECK(draft_remove(&it, draft));
    CHECK(draft_add(&it, "c.c", 3, 0, false, "one", "") &&
          draft_add(&it, "c.c", 4, 0, false, "two", ""));
    CHECK(drafts_clear(&it));
    CHECK_EQ(drafts_of(&it)->len, 0);
    os_remove_file(config_path("settings.json"));
    g.token[0] = 0;
    g.toast[0] = 0;
}

// The person is told of a file that was not written: once, however often it is saved, and
// again after a save of it that worked.
TEST(store_write_tells_of_a_failure_once_per_file) {
    app_begin();
    // A folder in the file's place: nothing can be renamed over it, whoever runs the test.
    const char *path = store_path("unsaved.json");
    CHECK(mkdir(path, 0700) == 0);
    g.toast[0] = 0;
    CHECK(!store_write(path, S("{}")));
    CHECK(strstr(g.toast, "Could not save unsaved.json: ") != NULL);
    g.toast[0] = 0;
    CHECK(!store_write(path, S("{}")));
    CHECK_STR(CS(g.toast), S(""));
    // Another file is told of on its own.
    const char *other = store_path("unsaved-too.json");
    CHECK(mkdir(other, 0700) == 0);
    CHECK(!store_write(other, S("{}")));
    CHECK(strstr(g.toast, "Could not save unsaved-too.json: ") != NULL);
    CHECK(rmdir(other) == 0);

    CHECK(rmdir(path) == 0);
    g.toast[0] = 0;
    CHECK(store_write(path, S("{}")));
    CHECK_STR(CS(g.toast), S(""));
    Str text;
    CHECK(os_read_file(g.frame, path, &text));
    CHECK_STR(text, S("{}"));
    CHECK(os_remove_file(path));
    CHECK(mkdir(path, 0700) == 0);
    CHECK(!store_write(path, S("{}")));
    CHECK(strstr(g.toast, "Could not save unsaved.json: ") != NULL);
    CHECK(rmdir(path) == 0);
    g.toast[0] = 0;
}

// Settings an earlier version kept in the data folder move to the configuration folder; the
// old file goes only once the new one holds what it said.
TEST(settings_old_file_is_kept_until_it_has_moved) {
    app_begin();
    const char *old = store_path("settings.json");
    os_remove_file(config_path("settings.json"));
    os_remove_file(store_path("state.json"));

    // Not understood: nothing is written in its place, and it stays to be mended.
    Str broken = S("{\"theme\": \"rev-light\", ");
    CHECK(os_write_file(old, broken));
    settings_load();
    Str now;
    CHECK(os_read_file(g.frame, old, &now));
    CHECK_STR(now, broken);
    CHECK(!os_file_info(config_path("settings.json")).exists);

    // Understood, with nowhere to write it: it stays, and is read again at the next start.
    Str mine = S("{\"theme\": \"rev-light\", \"recent\": [\"acme/widgets\"]}");
    CHECK(os_write_file(old, mine));
    snprintf(g_real_config_dir, sizeof g_real_config_dir, "%s", g.config_dir);
    snprintf(g.config_dir, sizeof g.config_dir, "%s/not-a-folder", g.data_dir);
    settings_load();
    snprintf(g.config_dir, sizeof g.config_dir, "%s", g_real_config_dir);
    CHECK_EQ(g.settings.theme, THEME_LIGHT);
    CHECK(os_read_file(g.frame, old, &now));
    CHECK_STR(now, mine);
    CHECK(!os_file_info(config_path("settings.json")).exists);

    // Moved: the new files say what the old one did, and the old one is gone.
    settings_load();
    CHECK(!os_file_info(old).exists);
    CHECK(os_file_info(config_path("settings.json")).exists);
    settings_load();
    CHECK_EQ(g.settings.theme, THEME_LIGHT);
    CHECK_STR(CS(g.settings.recent[0]), S("acme/widgets"));
    os_remove_file(config_path("settings.json"));
    os_remove_file(store_path("state.json"));
    settings_load();
    g.toast[0] = 0;
}

// The token is for the person alone from the first moment it is on disk, and stays so when
// it is replaced.
TEST(token_file_is_closed_to_the_others) {
    app_begin();
    const char *path = store_path("token");
    os_remove_file(path);
    snprintf(g.token, sizeof g.token, "ghp_testtoken");
    CHECK(token_save());
    struct stat st;
    CHECK(stat(path, &st) == 0);
    CHECK_EQ(st.st_mode & 0777, 0600);
    // Left open by an older version: closed again by the next save.
    CHECK(chmod(path, 0644) == 0);
    CHECK(token_save());
    CHECK(stat(path, &st) == 0);
    CHECK_EQ(st.st_mode & 0777, 0600);
    g.token[0] = 0;
    CHECK(token_save());
    CHECK(!os_file_info(path).exists);
    CHECK(token_save());
}

// --- the outbox --------------------------------------------------------------------------------

static void outbox_empty(void) {
    while (g.outbox.len) {
        g.outbox.items[0]->sending = false;
        outbox_discard(g.outbox.items[0]);
    }
}

static void react_wait(OutKind kind, const Item *it, const char *subject, const char *name) {
    OutEntry *e = outbox_add(kind, it);
    free(e->body), free(e->node_id);
    e->body = strdup(name);
    e->node_id = strdup(subject);
    // Straight into the list: outbox_push would also start sending.
    array_push(&g.outbox, e);
}

// What the person gave shows before GitHub has it: what waits in the outbox, then what GitHub
// took until the item is fetched again. Each counts once, whatever the data already says.
TEST(react_effective_applies_what_waits_and_what_was_taken) {
    app_begin();
    outbox_empty();
    array_clear(&g.reacted);
    Item it = item_of("acme", "widgets", IT_PULL), other = item_of("acme", "gadgets", IT_PULL);
    Reactions base = {.mine = 1u << RE_THUMBS_UP};
    base.count[RE_THUMBS_UP] = 2;
    react_wait(OUT_UNREACT, &it, "IC_1", "THUMBS_UP");
    react_wait(OUT_REACT, &it, "IC_1", "ROCKET");
    react_wait(OUT_REACT, &it, "IC_1", "ROCKET");
    react_wait(OUT_REACT, &it, "IC_2", "HEART");
    react_wait(OUT_REACT, &other, "IC_1", "HEART");
    react_wait(OUT_REACT, &it, "IC_1", "shrug");
    react_wait(OUT_REACT, &it, "IC_1", "EYES");
    g.outbox.items[g.outbox.len - 1]->failed = true;
    Reactions r = react_effective(&it, S("IC_1"), &base);
    CHECK_EQ(r.count[RE_THUMBS_UP], 1);
    CHECK_EQ(r.count[RE_ROCKET], 1);
    CHECK_EQ(r.count[RE_HEART], 0);
    CHECK_EQ(r.count[RE_EYES], 0);
    CHECK_EQ(r.mine, 1u << RE_ROCKET);
    // Nothing to give a reaction to: the data as it is.
    r = react_effective(&it, S(""), &base);
    CHECK_EQ(r.count[RE_THUMBS_UP], 2);
    outbox_empty();

    Reacted taken = {.number = it.number,
                     .kind = RE_HEART,
                     .on = true,
                     .until_generation = it.generation + 1,
                     .until_ns = os_now_ns() + 60ull * 1000000000ull};
    snprintf(taken.owner, sizeof taken.owner, "%s", it.owner);
    snprintf(taken.repo, sizeof taken.repo, "%s", it.repo);
    snprintf(taken.subject, sizeof taken.subject, "IC_1");
    array_push(&g.reacted, taken);
    r = react_effective(&it, S("IC_1"), &base);
    CHECK_EQ(r.count[RE_HEART], 1);
    CHECK(r.mine & (1u << RE_HEART));
    // The data already has it: counted once.
    Reactions has = base;
    has.count[RE_HEART] = 1;
    has.mine |= 1u << RE_HEART;
    CHECK_EQ(react_effective(&it, S("IC_1"), &has).count[RE_HEART], 1);
    CHECK_EQ(react_effective(&other, S("IC_1"), &base).count[RE_HEART], 0);
    CHECK_EQ(g.reacted.len, 1);
    // Fetched again since: the data says.
    it.generation++;
    CHECK_EQ(react_effective(&it, S("IC_1"), &base).count[RE_HEART], 0);
    CHECK_EQ(g.reacted.len, 0);
    // Or a while has passed.
    taken.until_generation = 1000;
    taken.until_ns = 0;
    array_push(&g.reacted, taken);
    CHECK_EQ(react_effective(&it, S("IC_1"), &base).count[RE_HEART], 0);
    CHECK_EQ(g.reacted.len, 0);
}

// Clicked twice before the first left, a reaction is not sent at all.
TEST(react_set_cancels_what_has_not_left) {
    app_begin();
    outbox_empty();
    Item it = item_of("acme", "widgets", IT_PULL);
    react_wait(OUT_REACT, &it, "IC_1", "HEART");
    react_wait(OUT_REACT, &it, "IC_1", "ROCKET");
    react_set(&it, S("IC_1"), RE_HEART, false);
    CHECK_EQ(g.outbox.len, 1);
    if (g.outbox.len) CHECK(strcmp(g.outbox.items[0]->body, "ROCKET") == 0);
    outbox_empty();
}

// What waits to be sent to GitHub survives a restart: every entry, in order, with its drafts.
PROP(outbox_prop_saved_entries_load_back, 150) {
    app_begin();
    outbox_empty();
    typedef struct Want {
        OutEntry e;
        OutDraft drafts[4];
    } Want;
    Want *want = arena_alloc_n(prop_arena(p), Want, 6);
    u32 n = 0;
    Item it = item_of("acme", "widgets", IT_PULL);
    while (prop_more(p, &n, 3, 6)) {
        Want *w = &want[n - 1];
        gen_name(p, it.owner, sizeof it.owner);
        gen_name(p, it.repo, sizeof it.repo);
        it.number = 1 + prop_u32(p, 9000);
        OutEntry *e = outbox_add((OutKind)prop_u32(p, OUT_CREATE_PULL), &it);
        // Straight into the list: outbox_push would also start sending.
        array_push(&g.outbox, e);
        free(e->body), free(e->node_id), free(e->commit), free(e->title);
        e->body = strdup(gen_cstr(p, 60));
        e->title = strdup(gen_cstr(p, 30));
        gen_field(p, e->head, sizeof e->head, 20);
        gen_field(p, e->base, sizeof e->base, 20);
        e->target = prop_u64(p, 1ull << 40);
        e->node_id = strdup(gen_cstr(p, 12));
        e->commit = strdup(gen_cstr(p, 12));
        e->event = (u8)prop_u32(p, 3);
        gen_name(p, e->login, sizeof e->login);
        gen_field(p, e->thread_id, sizeof e->thread_id, 10);
        e->failed = prop_bool(p);
        gen_field(p, e->error, sizeof e->error, 30);
        e->draft_count = prop_u32(p, 4);
        if (e->draft_count) e->drafts = calloc(e->draft_count, sizeof *e->drafts);
        for (u32 k = 0; k < e->draft_count; k++) {
            e->drafts[k] = (OutDraft){.path = strdup(gen_cstr(p, 12)),
                                      .body = strdup(gen_cstr(p, 40)),
                                      .line = prop_u32(p, 9000),
                                      .start_line = prop_u32(p, 9000),
                                      .left = prop_bool(p)};
            w->drafts[k] = e->drafts[k];
            w->drafts[k].path = str_cstr(prop_arena(p), CS(e->drafts[k].path));
            w->drafts[k].body = str_cstr(prop_arena(p), CS(e->drafts[k].body));
        }
        w->e = *e;
        w->e.body = str_cstr(prop_arena(p), CS(e->body));
        w->e.node_id = str_cstr(prop_arena(p), CS(e->node_id));
        w->e.commit = str_cstr(prop_arena(p), CS(e->commit));
        w->e.title = str_cstr(prop_arena(p), CS(e->title));
    }
    u64 next_id = g.out_next_id;
    outbox_save();
    Str saved;
    PROP_CHECK(os_read_file(prop_arena(p), store_path("outbox.json"), &saved));
    outbox_empty();
    PROP_CHECK(os_write_file(store_path("outbox.json"), saved));
    outbox_load();

    PROP_CHECK_EQ(g.out_next_id, next_id);
    PROP_CHECK_EQ(g.outbox.len, n);
    for (u32 i = 0; i < n && i < g.outbox.len; i++) {
        const OutEntry *x = &want[i].e, *y = g.outbox.items[i];
        PROP_CHECK_EQ(x->id, y->id);
        PROP_CHECK_EQ(x->kind, y->kind);
        PROP_CHECK_STR(CS(x->owner), CS(y->owner));
        PROP_CHECK_STR(CS(x->repo), CS(y->repo));
        PROP_CHECK_EQ(x->number, y->number);
        PROP_CHECK_STR(CS(x->login), CS(y->login));
        PROP_CHECK_STR(CS(x->body), CS(y->body));
        PROP_CHECK_EQ(x->target, y->target);
        PROP_CHECK_STR(CS(x->node_id), CS(y->node_id));
        PROP_CHECK_STR(CS(x->commit), CS(y->commit));
        PROP_CHECK_EQ(x->event, y->event);
        PROP_CHECK_STR(CS(x->thread_id), CS(y->thread_id));
        PROP_CHECK_STR(CS(x->title), CS(y->title));
        PROP_CHECK_STR(CS(x->head), CS(y->head));
        PROP_CHECK_STR(CS(x->base), CS(y->base));
        PROP_CHECK_EQ(x->failed, y->failed);
        PROP_CHECK_STR(CS(x->error), CS(y->error));
        PROP_CHECK_EQ(x->created, y->created);
        PROP_CHECK(!y->sending);
        PROP_CHECK_EQ(x->draft_count, y->draft_count);
        for (u32 k = 0; k < x->draft_count && k < y->draft_count; k++) {
            PROP_CHECK_STR(CS(want[i].drafts[k].path), CS(y->drafts[k].path));
            PROP_CHECK_STR(CS(want[i].drafts[k].body), CS(y->drafts[k].body));
            PROP_CHECK_EQ(want[i].drafts[k].line, y->drafts[k].line);
            PROP_CHECK_EQ(want[i].drafts[k].start_line, y->drafts[k].start_line);
            PROP_CHECK_EQ(want[i].drafts[k].left, y->drafts[k].left);
        }
    }
    outbox_empty();
}

// An outbox file of any content is read without harm, and every entry read has its texts.
PROP(outbox_prop_any_file_is_read_without_harm, 400) {
    app_begin();
    outbox_empty();
    static const char *const k_keys[] = {"entries", "drafts", "id",     "kind",       "owner",
                                         "repo",    "number", "body",   "target",     "node_id",
                                         "commit",  "event",  "failed", "thread_id",  "error",
                                         "created", "path",   "line",   "start_line", "left",
                                         "next_id", "title",  "head",   "base",       "login"};
    Str text = gen_hostile(p, k_keys, ARRAY_LEN(k_keys));
    prop_note(p, "outbox.json: %.*s", STR_ARG(text));
    PROP_CHECK(os_write_file(store_path("outbox.json"), text));
    outbox_load();
    PROP_CHECK(g.out_next_id >= 1);
    for (usize i = 0; i < g.outbox.len; i++) {
        const OutEntry *e = g.outbox.items[i];
        PROP_CHECK(e->body && e->node_id && e->commit && e->title);
        PROP_CHECK(memchr(e->owner, 0, sizeof e->owner) && memchr(e->repo, 0, sizeof e->repo));
        PROP_CHECK(memchr(e->head, 0, sizeof e->head) && memchr(e->base, 0, sizeof e->base));
        PROP_CHECK(memchr(e->login, 0, sizeof e->login) != NULL);
        PROP_CHECK(!e->draft_count || e->drafts);
        for (u32 k = 0; k < e->draft_count; k++) PROP_CHECK(e->drafts[k].path && e->drafts[k].body);
    }
    outbox_empty();
}

static void out_wait(OutKind kind, const Item *it, const char *body, u64 target, u8 event) {
    OutEntry *e = outbox_add(kind, it);
    free(e->body);
    e->body = strdup(body);
    e->target = target;
    e->event = event;
    // Straight into the list: outbox_push would also start sending.
    array_push(&g.outbox, e);
}

// A review whose entry cannot be saved is not queued: nothing of it is left in the outbox to
// be sent beside the review the person submits again from the drafts they still have.
TEST(outbox_push_queues_nothing_it_could_not_save) {
    app_begin();
    outbox_empty();
    Item it = item_of("acme", "widgets", IT_PULL);
    out_wait(OUT_COMMENT, &it, "already waiting", 0, 0);
    CHECK(outbox_save());
    OutEntry *e = outbox_add(OUT_REVIEW, &it);
    e->draft_count = 1;
    e->drafts = calloc(1, sizeof *e->drafts);
    e->drafts[0] = (OutDraft){.path = strdup("a.c"), .body = strdup("a draft"), .line = 3};
    // Safe here, where nothing is connected: what fails to be saved never starts sending.
    folders_unwritable(true);
    g.toast[0] = 0;
    bool queued = outbox_push(e);
    folders_unwritable(false);
    CHECK(!queued);
    CHECK(strstr(g.toast, "The review was not queued") != NULL);
    CHECK_EQ(g.outbox.len, 1);
    CHECK_STR(CS(g.outbox.items[0]->body), S("already waiting"));
    // The file still says what it said before.
    Str saved;
    CHECK(os_read_file(g.frame, store_path("outbox.json"), &saved));
    CHECK(str_find(saved, S("already waiting")) != STR_NPOS);
    CHECK(str_find(saved, S("a draft")) == STR_NPOS);
    outbox_empty();
    g.toast[0] = 0;
}

// An entry is its maker's: made as the account connected, kept in the file, and not another
// account's to send. One of a file older than that is whoever's is connected.
TEST(outbox_entry_belongs_to_the_account_that_made_it) {
    app_begin();
    outbox_empty();
    char was[sizeof g.login];
    snprintf(was, sizeof was, "%s", g.login);
    Item it = item_of("acme", "widgets", IT_PULL);
    snprintf(g.login, sizeof g.login, "grace");
    out_wait(OUT_COMMENT, &it, "Hello", 0, 0);
    outbox_save();
    Str saved;
    CHECK(os_read_file(g.frame, store_path("outbox.json"), &saved));
    outbox_empty(); // which saves the outbox empty
    CHECK(os_write_file(store_path("outbox.json"), saved));
    outbox_load();
    CHECK_EQ(g.outbox.len, 1);
    if (g.outbox.len == 1) {
        const OutEntry *e = g.outbox.items[0];
        CHECK_STR(CS(e->login), S("grace"));
        CHECK(out_is_mine(e));
        snprintf(g.login, sizeof g.login, "Grace");
        CHECK(out_is_mine(e));
        snprintf(g.login, sizeof g.login, "linus");
        CHECK(!out_is_mine(e));
        g.login[0] = 0;
        CHECK(!out_is_mine(e));
    }
    outbox_empty();
    CHECK(os_write_file(store_path("outbox.json"),
                        S("{\"entries\":[{\"id\":1,\"kind\":0,\"owner\":\"acme\","
                          "\"repo\":\"widgets\",\"number\":7,\"body\":\"Old\"}]}")));
    outbox_load();
    CHECK_EQ(g.outbox.len, 1);
    snprintf(g.login, sizeof g.login, "linus");
    if (g.outbox.len == 1) CHECK(out_is_mine(g.outbox.items[0]));
    outbox_empty();
    snprintf(g.login, sizeof g.login, "%s", was);
}

// An item's entries leave in the order they were made: one waits for any before it, failed
// ones too. Other items, pull requests to create and another account's entries hold nothing.
TEST(outbox_entry_waits_for_the_one_before_it_on_the_same_item) {
    app_begin();
    outbox_empty();
    char was[sizeof g.login];
    snprintf(was, sizeof was, "%s", g.login);
    snprintf(g.login, sizeof g.login, "grace");
    Item it = item_of("acme", "widgets", IT_PULL), other = item_of("acme", "gadgets", IT_PULL);
    Item same = item_of("Acme", "Widgets", IT_PULL), none = item_of("acme", "widgets", IT_PULL);
    other.number = it.number;
    same.number = it.number;
    none.number = 0;
    out_wait(OUT_EDIT_TITLE, &it, "First", 0, 0);
    out_wait(OUT_EDIT_TITLE, &other, "Elsewhere", 0, 0);
    out_wait(OUT_EDIT_TITLE, &same, "Second", 0, 0);
    out_wait(OUT_CREATE_PULL, &none, "", 0, 0);
    out_wait(OUT_CREATE_PULL, &none, "", 0, 0);
    OutEntry **e = g.outbox.items;
    CHECK(out_held_by(e[0]) == NULL);
    CHECK(out_held_by(e[1]) == NULL);
    CHECK(out_held_by(e[2]) == e[0]);
    CHECK(out_held_by(e[4]) == NULL);
    e[0]->retry_at_ns = os_now_ns() + 60ull * 1000000000ull;
    CHECK(out_held_by(e[2]) == e[0]);
    e[0]->failed = true;
    CHECK(out_held_by(e[2]) == e[0]);
    // Another account's is not sent, and holds nothing back.
    snprintf(e[0]->login, sizeof e[0]->login, "linus");
    CHECK(out_held_by(e[2]) == NULL);
    outbox_empty();
    snprintf(g.login, sizeof g.login, "%s", was);
}

// What makes something new is not sent twice when nobody knows whether GitHub took it; what
// sets a state is. A refusal is never tried again; a rate limit and a request that never
// left always are.
TEST(outbox_unknown_outcome_is_retried_only_when_harmless) {
    for (int k = 0; k <= OUT_CREATE_PULL; k++) {
        OutKind kind = (OutKind)k;
        bool creates = kind == OUT_COMMENT || kind == OUT_REPLY || kind == OUT_REVIEW ||
                       kind == OUT_CREATE_PULL;
        CHECK_EQ(out_tries_again(kind, 0, S("the service did not answer in time")), !creates);
        CHECK_EQ(out_tries_again(kind, 0, S("the connection was lost")), !creates);
        CHECK_EQ(out_tries_again(kind, 0, S("")), !creates);
        CHECK_EQ(out_tries_again(kind, 500, S("500")), !creates);
        CHECK_EQ(out_tries_again(kind, 502, S("502: Bad Gateway")), !creates);
        CHECK(out_tries_again(kind, 429, S("429")));
        CHECK(out_tries_again(kind, 0, S("cannot find api.github.com: unknown host")));
        CHECK(out_tries_again(kind, 0, S("cannot connect to 127.0.0.1:1: refused")));
        CHECK(out_tries_again(kind, 0, S("curl: (6) Could not resolve host: api.github.com")));
        CHECK(out_tries_again(kind, 0, S("curl: (7) Failed to connect to api.github.com")));
        CHECK(out_tries_again(kind, 0, S("cannot run curl: No such file")));
        // GitHub's rate limits come as 403 too, and say what they are: nothing was done.
        CHECK(out_tries_again(kind, 403, S("403: API rate limit exceeded for user ID 1.")));
        CHECK(out_tries_again(kind, 403, S("403: You have exceeded a secondary rate limit.")));
        CHECK(!out_tries_again(kind, 403, S("403: Resource not accessible by integration")));
        CHECK(!out_tries_again(kind, 403, S("status 403")));
        CHECK(!out_tries_again(kind, 422, S("422: rate limit")));
        CHECK(!out_tries_again(kind, 401, S("401")));
        CHECK(!out_tries_again(kind, 404, S("404")));
        CHECK(!out_tries_again(kind, 422, S("422")));
        CHECK(!out_tries_again(kind, 499, S("cannot connect to")));
        // Said by GitHub, not by the network: the words alone do not make it safe.
        CHECK_EQ(out_tries_again(kind, 503, S("cannot connect to the database")), !creates);
        CHECK_EQ(out_tries_again(kind, 0, S("curl: (28) Operation timed out")), !creates);
        CHECK_EQ(out_tries_again(kind, 0, S("it cannot find x")), !creates);
    }
}

// What waits in the outbox is shown over the item's data, in order; what failed is not.
TEST(outbox_changes_are_shown_over_the_data) {
    app_begin();
    outbox_empty();
    ItemKind kind = IT_PULL;
    Str doc = S("{\"issue\":{\"number\":1,\"title\":\"Old\",\"body\":\"Was\","
                "\"labels\":[{\"name\":\"bug\"}],\"assignees\":[{\"login\":\"grace\"}]},"
                "\"pull\":{\"auto_merge\":{\"merge_method\":\"merge\"}}}");
    Item it = item_of("acme", "widgets", IT_PULL);
    it.d = gh_parse_item(doc, &kind, 0, "tester");
    CHECK(it.d != NULL);
    if (!it.d) return;
    Item other = item_of("acme", "other", IT_PULL);

    CHECK_STR(item_title_shown(&it), S("Old"));
    out_wait(OUT_EDIT_TITLE, &it, "First", 0, 0);
    out_wait(OUT_EDIT_TITLE, &it, "Second", 0, 0);
    out_wait(OUT_EDIT_TITLE, &other, "Not this one", 0, 0);
    CHECK_STR(item_title_shown(&it), S("Second"));
    g.outbox.items[1]->failed = true;
    CHECK_STR(item_title_shown(&it), S("First"));
    out_wait(OUT_EDIT_BODY, &it, "Is", 0, 0);
    CHECK_STR(item_body_shown(&it), S("Is"));

    // Labels given and taken off, by name whatever its case.
    out_wait(OUT_LABEL, &it, "docs", 0, 0);
    out_wait(OUT_UNLABEL, &it, "BUG", 0, 0);
    out_wait(OUT_LABEL, &it, "docs", 0, 0);
    u32 n;
    Str *labels = item_labels_shown(&it, &n);
    CHECK_EQ(n, 1);
    if (n == 1) CHECK_STR(labels[0], S("docs"));
    out_wait(OUT_ASSIGN, &it, "linus", 0, 0);
    out_wait(OUT_UNASSIGN, &it, "grace", 0, 0);
    Str *people = item_assignees_shown(&it, &n);
    CHECK_EQ(n, 1);
    if (n == 1) CHECK_STR(people[0], S("linus"));

    CHECK_STR(item_auto_merge_shown(&it), S("merge"));
    out_wait(OUT_NO_AUTO_MERGE, &it, "", 0, 0);
    CHECK_EQ(item_auto_merge_shown(&it).len, 0);
    out_wait(OUT_AUTO_MERGE, &it, "squash", 0, 0);
    CHECK_STR(item_auto_merge_shown(&it), S("squash"));

    // A comment edited, then another deleted; the same id of the other kind is left alone.
    Str body = S("before");
    const char *tag;
    out_wait(OUT_EDIT_COMMENT, &it, "after", 41, CM_ISSUE);
    CHECK(comment_shown(&it, CM_ISSUE, 41, &body, &tag));
    CHECK_STR(body, S("after"));
    CHECK(tag != NULL);
    body = S("before");
    CHECK(comment_shown(&it, CM_LINE, 41, &body, &tag));
    CHECK_STR(body, S("before"));
    CHECK(tag == NULL);
    out_wait(OUT_DELETE_COMMENT, &it, "", 42, CM_ISSUE);
    CHECK(!comment_shown(&it, CM_ISSUE, 42, &body, &tag));
    // A deletion that failed leaves the comment, and says so.
    g.outbox.items[g.outbox.len - 1]->failed = true;
    CHECK(comment_shown(&it, CM_ISSUE, 42, &body, &tag));
    CHECK(tag != NULL);

    outbox_empty();
    item_data_free(it.d);
}

// --- diffs -------------------------------------------------------------------------------------

typedef Array(Str) LineList;

// The lines of a text, as they are between the line breaks: the last one too when no break
// ends it.
static void lines_of(Str text, LineList *out) {
    usize start = 0;
    for (usize i = 0; i < text.len; i++)
        if (text.ptr[i] == '\n') {
            array_push(out, str_sub(text, start, i));
            start = i + 1;
        }
    if (start < text.len) array_push(out, str_sub(text, start, text.len));
}

static bool ends_open(Str text) {
    return text.len && text.ptr[text.len - 1] != '\n';
}

// A line of the diff is the line of the file: its text without the carriage return that ended
// it, which it remembers, and whether it is the last line of a file with no line break after it.
static void check_line(Prop *p, const DLine *l, Str line, bool no_eol) {
    bool cr = line.len && line.ptr[line.len - 1] == '\r';
    PROP_CHECK_STR(l->text, str_sub(line, 0, line.len - cr));
    PROP_CHECK_EQ(l->cr, cr);
    PROP_CHECK_EQ(l->no_eol, no_eol);
}

static bool git_ok(const char *dir, const char *const *args) {
    Str out, err;
    return repo_git(g.frame, dir, &out, &err, args);
}

// A new repository in a folder of its own: dir is a template for mkdtemp.
static bool repo_make(char *dir) {
    if (!mkdtemp(dir)) return false;
    const char *init[] = {"init", "-q", "-b", "main", NULL};
    const char *name[] = {"config", "user.name", "Ada Lovelace", NULL};
    const char *mail[] = {"config", "user.email", "ada@example.com", NULL};
    const char *sign[] = {"config", "commit.gpgsign", "false", NULL};
    return git_ok(dir, init) && git_ok(dir, name) && git_ok(dir, mail) && git_ok(dir, sign);
}

// A repository made once and committed to again by each case.
static const char *diff_repo(void) {
    static char dir[TEST_TEMP_PATH_MAX];
    static bool made, ok;
    if (!made) {
        test_temp_path(dir, "rev-tests-repo-XXXXXX");
        ok = repo_make(dir);
    }
    made = true;
    return ok ? dir : NULL;
}

// The worktree of diff_repo as a commit, with nothing left over from the case before.
static bool diff_repo_commit(const char *dir) {
    const char *add[] = {"add", "-A", NULL};
    const char *commit[] = {"commit", "-q", "--allow-empty", "-m", "case", NULL};
    return git_ok(dir, add) && git_ok(dir, commit);
}

static Diff *diff_of_worktree(const char *dir) {
    DiffSpec spec = {0};
    snprintf(spec.dir, sizeof spec.dir, "%s", dir);
    snprintf(spec.old_rev, sizeof spec.old_rev, "HEAD");
    return diff_load(&spec);
}

static const DFile *diff_file(const Diff *d, Str path) {
    for (u32 i = 0; d && i < d->file_count; i++)
        if (str_eq(d->files[i].path, path)) return &d->files[i];
    return NULL;
}

// A hunk alone is a patch that takes its change back out of the worktree, as Revert does.
static bool hunk_reverts(const char *dir, const DFile *f, const DHunk *h) {
    char tmp[TEST_TEMP_PATH_MAX];
    test_temp_path(tmp, "rev-tests-patch-XXXXXX");
    int fd = mkstemp(tmp);
    if (fd < 0) return false;
    close(fd);
    const char *check[] = {"apply", "-R", "--check", "--whitespace=nowarn", tmp, NULL};
    bool ok = os_write_file(tmp, diff_hunk_patch(g.frame, f, h)) && git_ok(dir, check);
    os_remove_file(tmp);
    return ok;
}

// Lines with no carriage return inside them, which git may treat apart. Their ends vary: a
// line break, a carriage return before it in all or in some, and a last line with none.
static Str gen_text(Prop *p, u32 max_lines) {
    Str s = prop_lines(p, max_lines, 12);
    u32 cr_percent = prop_chance(p, 70) ? 0 : prop_bool(p) ? 100 : 50;
    char *out = arena_alloc_n(prop_arena(p), char, 2 * s.len + 3);
    usize n = 0;
    for (usize i = 0; i <= s.len; i++) {
        // The text ends with a line break, unless it is taken away below.
        char c = i < s.len ? s.ptr[i] : '\n';
        if (c == '\r' || (i == s.len && (!n || out[n - 1] == '\n'))) continue;
        if (c == '\n' && cr_percent && prop_chance(p, cr_percent)) out[n++] = '\r';
        out[n++] = c;
    }
    if (n && prop_chance(p, 25)) n--;
    return (Str){out, n};
}

// The diff Rev shows is the change that was made: its hunks, applied to the old text, give the
// new text; its line numbers are the lines' places in the two files; its counts are the lines
// added and removed; and each hunk is a patch that git can take back out of the worktree.
PROP(diff_prop_hunks_turn_the_old_text_into_the_new, 40) {
    app_begin();
    const char *dir = diff_repo();
    PROP_CHECK(dir != NULL);
    if (prop_failed(p)) return;
    Str old_text = gen_text(p, 24), new_text = gen_text(p, 24);
    bool full = prop_bool(p);
    prop_note(p, "old:\n%.*snew:\n%.*s%s", STR_ARG(old_text), STR_ARG(new_text),
              full ? "with the unchanged lines" : "");
    const char *file = fmt("%s/f.txt", dir);
    PROP_CHECK(os_write_file(file, old_text));
    PROP_CHECK(diff_repo_commit(dir));
    PROP_CHECK(os_write_file(file, new_text));
    if (prop_failed(p)) return;

    DiffSpec spec = {.full = full};
    snprintf(spec.dir, sizeof spec.dir, "%s", dir);
    snprintf(spec.old_rev, sizeof spec.old_rev, "HEAD");
    Diff *d = diff_load(&spec);
    PROP_CHECK(d && !d->error.len);
    if (!d || prop_failed(p)) {
        diff_free(d);
        return;
    }
    if (str_eq(old_text, new_text)) {
        PROP_CHECK_EQ(d->file_count, 0);
        diff_free(d);
        return;
    }
    PROP_CHECK_EQ(d->file_count, 1);
    if (prop_failed(p)) {
        diff_free(d);
        return;
    }
    const DFile *f = &d->files[0];
    PROP_CHECK_STR(f->path, S("f.txt"));
    PROP_CHECK_EQ(f->status, 'M');
    PROP_CHECK(!f->binary);

    LineList olds = {0}, news = {0};
    lines_of(old_text, &olds);
    lines_of(new_text, &news);
    u32 at_old = 0, at_new = 0, added = 0, removed = 0;
    for (u32 h = 0; h < f->hunk_count && !prop_failed(p); h++) {
        const DHunk *hk = &f->hunks[h];
        // What lies between two hunks is unchanged.
        u32 first_old = hk->old_count ? hk->old_start - 1 : hk->old_start;
        PROP_CHECK(first_old >= at_old && first_old <= olds.len);
        if (prop_failed(p)) break;
        for (; at_old < first_old; at_old++, at_new++) {
            PROP_CHECK(at_new < news.len);
            if (prop_failed(p)) break;
            PROP_CHECK_STR(olds.items[at_old], news.items[at_new]);
        }
        u32 hunk_old = 0, hunk_new = 0;
        for (u32 i = 0; i < hk->line_count && !prop_failed(p); i++) {
            const DLine *l = &hk->lines[i];
            if (l->kind != '+') {
                PROP_CHECK(at_old < olds.len);
                if (prop_failed(p)) break;
                // An unchanged line is checked once, below, as a line of the new text.
                if (l->kind == '-')
                    check_line(p, l, olds.items[at_old],
                               at_old + 1 == olds.len && ends_open(old_text));
                else if (at_new < news.len)
                    PROP_CHECK_STR(olds.items[at_old], news.items[at_new]);
                PROP_CHECK_EQ(l->old_no, at_old + 1);
                at_old++, hunk_old++;
            } else {
                PROP_CHECK_EQ(l->old_no, 0);
            }
            if (l->kind != '-') {
                PROP_CHECK(at_new < news.len);
                if (prop_failed(p)) break;
                check_line(p, l, news.items[at_new], at_new + 1 == news.len && ends_open(new_text));
                PROP_CHECK_EQ(l->new_no, at_new + 1);
                at_new++, hunk_new++;
            } else {
                PROP_CHECK_EQ(l->new_no, 0);
            }
            PROP_CHECK(l->kind == ' ' || l->kind == '+' || l->kind == '-');
            added += l->kind == '+';
            removed += l->kind == '-';
        }
        PROP_CHECK_EQ(hunk_old, hk->old_count);
        PROP_CHECK_EQ(hunk_new, hk->new_count);

        PROP_CHECK(hunk_reverts(dir, f, hk));
    }
    if (!prop_failed(p)) {
        for (; at_old < olds.len; at_old++, at_new++) {
            PROP_CHECK(at_new < news.len);
            if (prop_failed(p)) break;
            PROP_CHECK_STR(olds.items[at_old], news.items[at_new]);
        }
        PROP_CHECK_EQ(at_new, news.len);
        PROP_CHECK_EQ(added, f->added);
        PROP_CHECK_EQ(removed, f->removed);
        PROP_CHECK_EQ(d->added, f->added);
        PROP_CHECK_EQ(d->removed, f->removed);
        PROP_CHECK(f->hunk_count >= 1);
        // With the unchanged lines, the one hunk is the whole of both files.
        if (full) {
            PROP_CHECK_EQ(f->hunk_count, 1);
            PROP_CHECK_EQ(f->hunks[0].old_count, olds.len);
            PROP_CHECK_EQ(f->hunks[0].new_count, news.len);
        }
    }
    array_free(&olds);
    array_free(&news);
    diff_free(d);
}

// --- names ---------------------------------------------------------------------------------

// A name as git prints it: in quotes, with the escapes of C, when it holds a quote, a
// backslash or a control character.
static void put_git_name(Prop *p, ByteBuf *out, const char *side, Str name) {
    static const char k_named[] = "\a\b\f\n\r\t\v";
    bool quoted = false;
    for (usize i = 0; i < name.len; i++) {
        u8 c = (u8)name.ptr[i];
        quoted |= c < 0x20 || c == 0x7f || c == '"' || c == '\\';
    }
    if (quoted) array_push(out, '"');
    array_append(out, (const u8 *)side, strlen(side));
    for (usize i = 0; i < name.len; i++) {
        u8 c = (u8)name.ptr[i];
        const char *named = strchr(k_named, (char)c);
        char esc[8] = {(char)c, 0};
        if (c == '"' || c == '\\')
            snprintf(esc, sizeof esc, "\\%c", c);
        else if (named && prop_bool(p))
            snprintf(esc, sizeof esc, "\\%c", "abfnrtv"[named - k_named]);
        else if (c < 0x20 || c == 0x7f)
            snprintf(esc, sizeof esc, "\\%03o", c);
        array_append(out, (const u8 *)esc, strlen(esc));
    }
    if (quoted) array_push(out, '"');
}

static void put_text(ByteBuf *out, const char *text) {
    array_append(out, (const u8 *)text, strlen(text));
}

// The line that names one side of a file with lines: a tab follows a name with a blank.
static void put_side_line(Prop *p, ByteBuf *out, const char *sign, const char *side, Str name) {
    put_text(out, sign);
    put_git_name(p, out, side, name);
    if (memchr(name.ptr, ' ', name.len)) array_push(out, '\t');
    array_push(out, '\n');
}

static Str gen_file_name(Prop *p) {
    Str name = prop_chance(p, 60) ? prop_from(p, S("ab \"\\\t\n\r\x01\x7f/.-\xc3\xa9"), 12)
                                  : prop_bytes(p, 16);
    char *out = arena_alloc_n(prop_arena(p), char, name.len + 1);
    for (usize i = 0; i < name.len; i++) out[i] = name.ptr[i] ? name.ptr[i] : 'z';
    if (!name.len) out[0] = 'f';
    return (Str){out, MAX(name.len, 1)};
}

// Whatever bytes a name is made of, and however git writes it, the file is read with that
// name: changed, with only its mode changed, renamed, or deleted. The file after it too.
PROP(diff_prop_any_name_is_read_back, 400) {
    Str name = gen_file_name(p), from = gen_file_name(p);
    u32 form = prop_u32(p, 3);
    ByteBuf text = {0};
    put_text(&text, "diff --git ");
    put_git_name(p, &text, "a/", form == 2 ? from : name);
    put_text(&text, " ");
    put_git_name(p, &text, "b/", name);
    put_text(&text, "\n");
    if (form == 0) {
        put_text(&text, "index 1111111..2222222 100644\n");
        put_side_line(p, &text, "--- ", "a/", name);
        put_side_line(p, &text, "+++ ", "b/", name);
        put_text(&text, "@@ -1 +1 @@\n-a\n+b\n");
    } else if (form == 1) {
        put_text(&text, "old mode 100644\nnew mode 100755\n");
    } else if (form == 2) {
        put_text(&text, "similarity index 100%\nrename from ");
        put_git_name(p, &text, "", from);
        put_text(&text, "\nrename to ");
        put_git_name(p, &text, "", name);
        put_text(&text, "\n");
    } else {
        put_text(&text, "deleted file mode 100644\nindex 1111111..0000000\n");
        put_side_line(p, &text, "--- ", "a/", name);
        put_text(&text, "+++ /dev/null\n@@ -1 +0,0 @@\n-a\n");
    }
    put_text(&text, "diff --git a/last one b/last one\nold mode 100644\nnew mode 100755\n");
    prop_note(p, "form %u:\n%.*s", form, (int)text.len, (char *)text.items);

    Diff *d = diff_parse((Str){(char *)text.items, text.len});
    PROP_CHECK_EQ(d->file_count, 2);
    if (d->file_count == 2) {
        const DFile *f = &d->files[0];
        PROP_CHECK_STR(f->path, name);
        PROP_CHECK_STR(f->from, form == 2 ? from : S(""));
        PROP_CHECK_EQ(f->status, "MMRD"[form]);
        PROP_CHECK_EQ(f->hunk_count, form == 0 || form == 3);
        PROP_CHECK_STR(d->files[1].path, S("last one"));
        // The patch of a hunk names the file as git would, so the name is read back from it.
        if (f->hunk_count) {
            // A patch has no "diff --git" line: it is given one to be read as a file.
            Str patch = str_fmt(prop_arena(p), "diff --git a/x b/x\n%.*s",
                                STR_ARG(diff_hunk_patch(prop_arena(p), f, &f->hunks[0])));
            Diff *again = diff_parse(patch);
            PROP_CHECK_EQ(again->file_count, 1);
            if (again->file_count == 1) PROP_CHECK_STR(again->files[0].path, name);
            diff_free(again);
        }
    }
    diff_free(d);
    array_free(&text);
}

static bool is_key(const char *key) {
    for (u32 i = 0; i < 32; i++)
        if (!strchr("0123456789abcdef", key[i]) || !key[i]) return false;
    return key[32] == 0;
}

// Whatever is read as a diff, what comes of it holds together: every file has a name, the
// counts are those of the lines, no two changes of a file share a key, and a hunk can be
// written as a patch.
PROP(diff_prop_any_text_is_read, 600) {
    static const char *const k_lines[] = {
        "diff --git a/f b/f",
        "diff --git \"a/q\\\"\\t\" \"b/q\\\"\\t\"",
        "diff --git \"a/open",
        "diff --git a/one b/two",
        "index 1111111..2222222 100644",
        "old mode 100644",
        "new file mode 100644",
        "deleted file mode 100644",
        "rename from \"a\\101\\",
        "rename to b c\t",
        "copy to \"\\000\"",
        "Binary files a/f and b/f differ",
        "--- a/f",
        "--- /dev/null",
        "+++ b/f\t",
        "+++ \"b/\\777\"",
        "@@ -1,2 +1,2 @@ section",
        "@@ -99999999999 +0,0 @@",
        "@@",
        " same",
        "-old",
        "+new",
        "+new\r",
        "\\ No newline at end of file",
        "",
    };
    ByteBuf text = {0};
    if (prop_chance(p, 15)) {
        Str any = prop_bytes(p, 200);
        array_append(&text, (const u8 *)any.ptr, any.len);
    }
    u32 n = 0;
    while (prop_more(p, &n, 12, 60)) {
        Str line =
            prop_chance(p, 90) ? prop_one_of(p, k_lines, ARRAY_LEN(k_lines)) : prop_bytes(p, 30);
        array_append(&text, (const u8 *)line.ptr, line.len);
        if (prop_chance(p, 95)) array_push(&text, '\n');
    }
    // A copy of its exact size, so that a read past its end is caught by the sanitizer.
    char *copy = malloc(text.len ? text.len : 1);
    memcpy(copy, text.items, text.len);
    prop_note(p, "%.*s", (int)text.len, copy);
    Diff *d = diff_parse((Str){copy, text.len});
    PROP_CHECK(d && !d->error.len);
    u32 added = 0, removed = 0;
    for (u32 i = 0; d && i < d->file_count && !prop_failed(p); i++) {
        const DFile *f = &d->files[i];
        PROP_CHECK(f->path.len > 0);
        PROP_CHECK(!memchr(f->path.ptr, 0, f->path.len));
        PROP_CHECK(strchr("AMDR", f->status) && f->status);
        if (!f->hunk_count) PROP_CHECK(is_key(f->key));
        u32 plus = 0, minus = 0;
        for (u32 h = 0; h < f->hunk_count; h++) {
            const DHunk *hk = &f->hunks[h];
            PROP_CHECK(is_key(hk->key));
            for (u32 k = 0; k < h; k++) PROP_CHECK(strcmp(hk->key, f->hunks[k].key) != 0);
            for (u32 l = 0; l < hk->line_count; l++) {
                PROP_CHECK(strchr(" +-", hk->lines[l].kind) && hk->lines[l].kind);
                plus += hk->lines[l].kind == '+';
                minus += hk->lines[l].kind == '-';
            }
            PROP_CHECK(diff_hunk_patch(prop_arena(p), f, hk).len > 0);
        }
        PROP_CHECK_EQ(f->added, plus);
        PROP_CHECK_EQ(f->removed, minus);
        added += plus, removed += minus;
    }
    if (d) PROP_CHECK_EQ(d->added, added);
    if (d) PROP_CHECK_EQ(d->removed, removed);
    diff_free(d);
    free(copy);
    array_free(&text);
}

static Str first_path(Arena *arena, const char *text) {
    Diff *d = diff_parse(CS(text));
    Str path = d->file_count ? str_dup(arena, d->files[0].path) : S("");
    diff_free(d);
    return path;
}

#define MODE "\nold mode 100644\nnew mode 100755\n"

// A name that cannot be read leaves the file out; it is never half read.
TEST(diff_names_that_are_not_names) {
    app_begin();
    CHECK_STR(first_path(g.frame, "diff --git a/f g b/f g" MODE), S("f g"));
    CHECK_STR(first_path(g.frame, "diff --git \"a/\\303\\251\\t\" \"b/\\303\\251\\t\"" MODE),
              S("\xc3\xa9\t"));
    // The two names differ and nothing after them says which it is.
    CHECK_STR(first_path(g.frame, "diff --git a/one b/two" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git a/ab b/a" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git a/f x/f" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git x/f b/f" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git \"a/f\" \"b/g\"" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git" MODE), S(""));
    // Quotes that do not close, and escapes git does not write.
    CHECK_STR(first_path(g.frame, "diff --git \"a/f\" \"b/f" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git \"a/f\" \"b/f\\" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git \"a/f\\q\" \"b/f\\q\"" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git \"a/f\\000\" \"b/f\\000\"" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git \"a/f\\400\" \"b/f\\400\"" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git \"a/f\\18\" \"b/f\\18\"" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git \"a/f\\189\" \"b/f\\189\"" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git \"a/f\\1\" \"b/f\\1\"" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git \"a/f\\11\" \"b/f\\11\"" MODE), S(""));
    CHECK_STR(first_path(g.frame, "diff --git \"a/f\\111\" \"b/f\\111\"" MODE), S("fI"));
    // The lines after the first say the name of a file renamed or copied, and only they.
    CHECK_STR(first_path(g.frame, "diff --git a/one b/two\nrename from one\nrename to two\n"),
              S("two"));
    CHECK_STR(first_path(g.frame, "diff --git a/one b/two\ncopy from one\ncopy to t w o\n"),
              S("t w o"));
    CHECK_STR(first_path(g.frame, "diff --git a/f b/f\n--- a/f\n+++ c/g\n@@ -1 +1 @@\n-a\n+b\n"),
              S("f"));
    CHECK_STR(
        first_path(g.frame, "diff --git a/f b/f\n--- a/e\n+++ /dev/null\n@@ -1 +0,0 @@\n-a\n"),
        S("f"));
    Diff *d = diff_parse(S("diff --git a/one b/two\ncopy from \"o\\tne\"\ncopy to two\n"));
    CHECK_EQ(d->file_count, 1);
    if (d->file_count == 1) CHECK_STR(d->files[0].from, S("o\tne"));
    diff_free(d);
}

static void first_key(const char *text, char out[33]) {
    Diff *d = diff_parse(CS(text));
    snprintf(out, 33, "%s", d->file_count ? d->files[0].key : "");
    diff_free(d);
}

// What git says of a file without lines is what its key is of: each of these lines alone
// makes another change of it, and nothing of the file before it does.
TEST(diff_key_of_a_file_without_lines_is_of_what_git_says) {
    static const char *const k_changes[] = {
        "diff --git a/f b/f\nindex 1111111..2222222 100644\nBinary files a/f and b/f differ\n",
        "diff --git a/f b/f\nindex 1111111..3333333 100644\nBinary files a/f and b/f differ\n",
        "diff --git a/f b/f\nindex 1111111..2222222 100755\nBinary files a/f and b/f differ\n",
        "diff --git a/f b/f\nindex 1111111..2222222 100644\n",
        "diff --git a/f b/f\nold mode 100644\nnew mode 100755\n",
        "diff --git a/f b/f\nold mode 100755\nnew mode 100644\n",
        "diff --git a/f b/f\nold mode 100644\n",
        "diff --git a/f b/f\nnew file mode 100644\n",
        "diff --git a/f b/f\nnew file mode 100755\n",
        "diff --git a/f b/f\ndeleted file mode 100644\n",
        "diff --git a/f b/f\ndeleted file mode 100755\n",
        "diff --git a/e b/f\nrename from e\nrename to f\n",
        "diff --git a/d b/f\nrename from d\nrename to f\n",
        "diff --git a/d b/f\ncopy from d\ncopy to f\n",
        "diff --git a/f b/f\n",
    };
    app_begin();
    char keys[ARRAY_LEN(k_changes)][33];
    for (u32 i = 0; i < ARRAY_LEN(k_changes); i++) {
        first_key(k_changes[i], keys[i]);
        CHECK(is_key(keys[i]));
        for (u32 k = 0; k < i; k++) CHECK(strcmp(keys[i], keys[k]) != 0);
    }
    // The second of two files has the key it has alone.
    Diff *d = diff_parse(CS(fmt("%s%s", k_changes[0], k_changes[4])));
    CHECK_EQ(d->file_count, 2);
    if (d->file_count == 2) CHECK_STR(CS(d->files[1].key), CS(keys[4]));
    diff_free(d);
    // A file of which git says nothing, as one Rev lists itself when it is empty, keeps the
    // key such files had before.
    char plain[33];
    review_hunk_key(S("f"), S(""), S("no lines"), plain);
    CHECK_STR(CS(keys[ARRAY_LEN(k_changes) - 1]), CS(plain));
    // The lines are kept apart: two of them are not one longer line.
    char joined[33];
    review_hunk_key(S("f"), S("old mode 100644\nnew mode 100755\n"), S("no lines"), joined);
    CHECK_STR(CS(keys[4]), CS(joined));
}

// Files whose names git writes in its own ways, in a real repository: each is in the review
// under its name, and its change can be taken back.
TEST(diff_names_with_blanks_quotes_and_tabs) {
    app_begin();
    const char *dir = diff_repo();
    CHECK(dir != NULL);
    if (!dir) return;
    static const char *const k_names[] = {
        "a b.txt",    "q\"t.txt", "back\\slash.txt", "tab\there", "caf\xc3\xa9 \xe6\x97\xa5.txt",
        "line\nbreak"};
    for (u32 i = 0; i < ARRAY_LEN(k_names); i++)
        CHECK(os_write_file(fmt("%s/%s", dir, k_names[i]), S("one\ntwo\n")));
    CHECK(os_write_file(fmt("%s/bin one.dat", dir), (Str){"\0\1", 2}));
    CHECK(os_write_file(fmt("%s/old name.txt", dir), S("kept\nas\nit\nis\n")));
    CHECK(diff_repo_commit(dir));
    for (u32 i = 0; i < ARRAY_LEN(k_names); i++)
        CHECK(os_write_file(fmt("%s/%s", dir, k_names[i]), S("one\n2\n")));
    CHECK(os_write_file(fmt("%s/bin one.dat", dir), (Str){"\0\2", 2}));
    const char *move[] = {"mv", "old name.txt", "new \"name\".txt", NULL};
    CHECK(git_ok(dir, move));
    CHECK(os_write_file(fmt("%s/not tracked \"yet\"", dir), S("new\n")));

    Diff *d = diff_of_worktree(dir);
    CHECK(d && !d->error.len);
    CHECK_EQ(d ? d->file_count : 0, ARRAY_LEN(k_names) + 3);
    for (u32 i = 0; i < ARRAY_LEN(k_names); i++) {
        const DFile *f = diff_file(d, CS(k_names[i]));
        CHECK(f != NULL);
        if (!f) continue;
        CHECK_EQ(f->hunk_count, 1);
        CHECK_EQ(f->added, 1);
        CHECK(f->hunk_count == 1 && hunk_reverts(dir, f, &f->hunks[0]));
    }
    // The patch names the file as git does.
    const DFile *blank = diff_file(d, S("a b.txt")), *quote = diff_file(d, S("q\"t.txt"));
    if (blank && blank->hunk_count == 1)
        CHECK(str_starts_with(diff_hunk_patch(g.frame, blank, &blank->hunks[0]),
                              S("--- a/a b.txt\t\n+++ b/a b.txt\t\n@@ -1,2 +1,2 @@\n")));
    if (quote && quote->hunk_count == 1)
        CHECK(str_starts_with(diff_hunk_patch(g.frame, quote, &quote->hunks[0]),
                              S("--- \"a/q\\\"t.txt\"\n+++ \"b/q\\\"t.txt\"\n@@")));
    const DFile *bin = diff_file(d, S("bin one.dat"));
    CHECK(bin && bin->binary && bin->hunk_count == 0);
    const DFile *moved = diff_file(d, S("new \"name\".txt"));
    CHECK(moved && moved->status == 'R' && moved->hunk_count == 0);
    if (moved) CHECK_STR(moved->from, S("old name.txt"));
    const DFile *fresh = diff_file(d, S("not tracked \"yet\""));
    CHECK(fresh && fresh->status == 'A' && fresh->added == 1);
    diff_free(d);
    const char *clean[] = {"clean", "-fdq", NULL};
    CHECK(git_ok(dir, clean));
}

// The person's git may be set to print other prefixes than a/ and b/, or none.
TEST(diff_does_not_depend_on_the_prefixes_git_is_set_to) {
    app_begin();
    char dir[TEST_TEMP_PATH_MAX];
    test_temp_path(dir, "rev-tests-prefix-XXXXXX");
    CHECK(repo_make(dir));
    const char *mnemonic[] = {"config", "diff.mnemonicPrefix", "true", NULL};
    const char *none[] = {"config", "diff.noprefix", "true", NULL};
    CHECK(os_write_file(fmt("%s/f.txt", dir), S("one\n")));
    // Its mode alone changes: only the first line of its diff says its name.
    CHECK(os_write_file(fmt("%s/run it.sh", dir), S("echo\n")));
    CHECK(diff_repo_commit(dir));
    CHECK(os_write_file(fmt("%s/f.txt", dir), S("two\n")));
    CHECK(chmod(fmt("%s/run it.sh", dir), 0755) == 0);
    for (u32 i = 0; i < 2; i++) {
        CHECK(git_ok(dir, i ? none : mnemonic));
        Diff *d = diff_of_worktree(dir);
        CHECK_EQ(d ? d->file_count : 0, 2);
        if (d && d->file_count == 2) {
            CHECK_STR(d->files[0].path, S("f.txt"));
            CHECK_STR(d->files[1].path, S("run it.sh"));
        }
        diff_free(d);
    }
}

// --- what a mark is of -------------------------------------------------------------------------

// Two hunks of a file that make the same change are two changes to read: each has a key. The
// first has the key of the content alone, which is the one a mark made before holds.
TEST(diff_equal_hunks_have_their_own_keys) {
    Str text = S("diff --git a/f.c b/f.c\n--- a/f.c\n+++ b/f.c\n"
                 "@@ -1,2 +1,2 @@\n-old\n+new\n same\n"
                 "@@ -10,2 +10,2 @@\n-other\n+else\n same\n"
                 "@@ -20,2 +20,2 @@\n-old\n+new\n same\n"
                 "@@ -30,2 +30,2 @@\n-old\n+new\n same\n"
                 "diff --git a/g.c b/g.c\n--- a/g.c\n+++ b/g.c\n"
                 "@@ -1,2 +1,2 @@\n-old\n+new\n same\n");
    Diff *d = diff_parse(text);
    CHECK_EQ(d->file_count, 2);
    if (d->file_count == 2 && d->files[0].hunk_count == 4) {
        const DHunk *h = d->files[0].hunks;
        char legacy[33], other[33];
        review_hunk_key(S("f.c"), S("old\n"), S("new\n"), legacy);
        review_hunk_key(S("f.c"), S("other\n"), S("else\n"), other);
        CHECK_STR(CS(h[0].key), CS(legacy));
        CHECK_STR(CS(h[1].key), CS(other));
        // What a mark of the second and of the third holds, which must stay what it is.
        char second[33], third[33];
        review_hunk_key(S("f.c"), CS(legacy), S("repeated 1"), second);
        review_hunk_key(S("f.c"), CS(legacy), S("repeated 2"), third);
        CHECK_STR(CS(h[2].key), CS(second));
        CHECK_STR(CS(h[3].key), CS(third));
        // The same change of another file is another change, as before.
        CHECK(strcmp(d->files[1].hunks[0].key, legacy) != 0);
        // Read again, or found at other lines, they keep their keys.
        Diff *again = diff_parse(S("diff --git a/f.c b/f.c\n--- a/f.c\n+++ b/f.c\n"
                                   "@@ -5,2 +5,2 @@\n-old\n+new\n same\n"
                                   "@@ -70,2 +70,2 @@\n-old\n+new\n same\n"
                                   "@@ -90,2 +93,2 @@\n-old\n+new\n same\n"));
        CHECK_EQ(again->files[0].hunk_count, 3);
        if (again->files[0].hunk_count == 3) {
            CHECK_STR(CS(again->files[0].hunks[0].key), CS(legacy));
            CHECK_STR(CS(again->files[0].hunks[1].key), CS(h[2].key));
            CHECK_STR(CS(again->files[0].hunks[2].key), CS(h[3].key));
        }
        diff_free(again);
    } else {
        CHECK_EQ(d->file_count == 2 ? d->files[0].hunk_count : 0, 4);
    }
    diff_free(d);
}

static void key_of(const char *dir, Str path, char out[33]) {
    Diff *d = diff_of_worktree(dir);
    const DFile *f = diff_file(d, path);
    snprintf(out, 33, "%s", f && !f->hunk_count ? f->key : "");
    diff_free(d);
}

// A file without lines to show is marked as a whole, so its key is of what changed: a binary
// file changed again, or a mode changed back, is a change that was not read.
TEST(diff_file_without_lines_has_the_key_of_its_change) {
    app_begin();
    const char *dir = diff_repo();
    CHECK(dir != NULL);
    if (!dir) return;
    const char *bin = fmt("%s/picture.bin", dir), *raw = fmt("%s/raw.bin", dir);
    const char *script = fmt("%s/run.sh", dir);
    CHECK(os_write_file(bin, (Str){"\0one", 4}));
    CHECK(os_write_file(script, S("echo\n")));
    CHECK(diff_repo_commit(dir));
    char first[33], second[33], same[33], mode[33], untracked[33], grown[33];

    CHECK(os_write_file(bin, (Str){"\0two", 4}));
    key_of(dir, S("picture.bin"), first);
    key_of(dir, S("picture.bin"), same);
    CHECK(os_write_file(bin, (Str){"\0six", 4}));
    key_of(dir, S("picture.bin"), second);
    CHECK(is_key(first) && is_key(second));
    CHECK_STR(CS(same), CS(first));
    CHECK(strcmp(first, second) != 0);

    CHECK(chmod(script, 0755) == 0);
    key_of(dir, S("run.sh"), mode);
    CHECK(is_key(mode));
    char no_lines[33];
    review_hunk_key(S("run.sh"), S(""), S("no lines"), no_lines);
    CHECK(strcmp(mode, no_lines) != 0);

    // A file git does not track has no blob: its size and time stand for it.
    CHECK(os_write_file(raw, (Str){"\0a", 2}));
    key_of(dir, S("raw.bin"), untracked);
    CHECK(os_write_file(raw, (Str){"\0abc", 4}));
    key_of(dir, S("raw.bin"), grown);
    CHECK(is_key(untracked) && is_key(grown));
    CHECK(strcmp(untracked, grown) != 0);
    // An empty one has no lines either, and is not binary.
    CHECK(os_write_file(fmt("%s/empty.txt", dir), S("")));
    Diff *d = diff_of_worktree(dir);
    const DFile *raw_file = diff_file(d, S("raw.bin")), *empty = diff_file(d, S("empty.txt"));
    CHECK(raw_file && raw_file->binary && raw_file->status == 'A' && !raw_file->hunk_count);
    CHECK(empty && !empty->binary && empty->status == 'A' && !empty->hunk_count);
    diff_free(d);
    os_remove_file(fmt("%s/empty.txt", dir));
    os_remove_file(raw);
}

// --- the ends of lines ---------------------------------------------------------------------------

// A last line without a line break, and lines that end with a carriage return, are kept as
// they are: the patch of a hunk says them, or git would not take it.
TEST(diff_patch_keeps_how_lines_end) {
    app_begin();
    const char *dir = diff_repo();
    CHECK(dir != NULL);
    if (!dir) return;
    CHECK(os_write_file(fmt("%s/open.txt", dir), S("x\ny")));
    CHECK(os_write_file(fmt("%s/closed.txt", dir), S("x\ny\n")));
    CHECK(os_write_file(fmt("%s/dos.txt", dir), S("a\r\nb\r\nc\r\n")));
    CHECK(diff_repo_commit(dir));
    CHECK(os_write_file(fmt("%s/open.txt", dir), S("x\nY")));
    CHECK(os_write_file(fmt("%s/closed.txt", dir), S("x\ny")));
    CHECK(os_write_file(fmt("%s/dos.txt", dir), S("a\r\nB\r\nc\r\n")));
    CHECK(os_write_file(fmt("%s/fresh.txt", dir), S("n\r\nm")));
    CHECK(os_write_file(fmt("%s/byte.txt", dir), S("x")));

    Diff *d = diff_of_worktree(dir);
    const DFile *open = diff_file(d, S("open.txt")), *closed = diff_file(d, S("closed.txt"));
    const DFile *dos = diff_file(d, S("dos.txt")), *fresh = diff_file(d, S("fresh.txt"));
    CHECK(open && closed && dos && fresh);
    if (open && closed && dos && fresh && open->hunk_count == 1 && closed->hunk_count == 1 &&
        dos->hunk_count == 1 && fresh->hunk_count == 1) {
        CHECK_STR(diff_hunk_patch(g.frame, open, &open->hunks[0]),
                  S("--- a/open.txt\n+++ b/open.txt\n@@ -1,2 +1,2 @@\n x\n-y\n"
                    "\\ No newline at end of file\n+Y\n\\ No newline at end of file\n"));
        CHECK(hunk_reverts(dir, open, &open->hunks[0]));
        // Only the last line break went: the two lines are told apart by it.
        const DLine *l = closed->hunks[0].lines;
        CHECK_EQ(closed->hunks[0].line_count, 3);
        CHECK(l[1].kind == '-' && !l[1].no_eol && l[2].kind == '+' && l[2].no_eol);
        CHECK_STR(l[1].text, l[2].text);
        CHECK(hunk_reverts(dir, closed, &closed->hunks[0]));
        CHECK(dos->hunks[0].lines[1].cr && dos->hunks[0].lines[2].cr);
        CHECK_STR(dos->hunks[0].lines[2].text, S("B"));
        CHECK(hunk_reverts(dir, dos, &dos->hunks[0]));
        // A file git does not track is read by Rev, in the same way.
        CHECK_EQ(fresh->hunks[0].line_count, 2);
        CHECK(fresh->hunks[0].lines[0].cr && !fresh->hunks[0].lines[0].no_eol);
        CHECK(!fresh->hunks[0].lines[1].cr && fresh->hunks[0].lines[1].no_eol);
        CHECK_STR(fresh->hunks[0].lines[0].text, S("n"));
        CHECK_EQ(fresh->hunks[0].lines[1].new_no, 2);
        CHECK_EQ(fresh->hunks[0].new_count, 2);
    } else {
        CHECK(false);
    }
    const DFile *byte = diff_file(d, S("byte.txt"));
    CHECK(byte && byte->hunk_count == 1 && byte->hunks[0].line_count == 1);
    if (byte && byte->hunk_count == 1 && byte->hunks[0].line_count == 1)
        CHECK(byte->hunks[0].lines[0].no_eol);
    diff_free(d);
    os_remove_file(fmt("%s/byte.txt", dir));
    os_remove_file(fmt("%s/fresh.txt", dir));
}

// --- what is compared ----------------------------------------------------------------------------

// Untracked files past the limit are not read, and are counted so that the review can say so.
TEST(diff_counts_the_untracked_files_it_leaves_out) {
    app_begin();
    char dir[TEST_TEMP_PATH_MAX];
    test_temp_path(dir, "rev-tests-many-XXXXXX");
    CHECK(repo_make(dir));
    CHECK(os_write_file(fmt("%s/tracked.txt", dir), S("one\n")));
    CHECK(diff_repo_commit(dir));
    for (u32 i = 0; i < DIFF_UNTRACKED_MAX; i++)
        CHECK(os_write_file(fmt("%s/new%04u.txt", dir, i), S("x\n")));
    Diff *d = diff_of_worktree(dir);
    CHECK_EQ(d ? d->file_count : 0, DIFF_UNTRACKED_MAX);
    CHECK_EQ(d ? d->untracked_left_out : 1, 0);
    diff_free(d);
    for (u32 i = 0; i < 3; i++) CHECK(os_write_file(fmt("%s/zz%u.txt", dir, i), S("x\n")));
    CHECK(os_write_file(fmt("%s/tracked.txt", dir), S("two\n")));
    d = diff_of_worktree(dir);
    CHECK_EQ(d ? d->file_count : 0, DIFF_UNTRACKED_MAX + 1);
    CHECK_EQ(d ? d->untracked_left_out : 0, 3);
    CHECK(diff_file(d, S("tracked.txt")) != NULL);
    diff_free(d);
}

// A review against a base shows what the branch did since it left the base, not what the base
// did since: the revision compared with is where the two parted. Against HEAD it is HEAD.
TEST(diff_old_rev_is_where_the_branch_left_the_base) {
    app_begin();
    char dir[TEST_TEMP_PATH_MAX];
    test_temp_path(dir, "rev-tests-base-XXXXXX");
    CHECK(repo_make(dir));
    Str parted, head, err = S("");
    const char *rev_head[] = {"rev-parse", "HEAD", NULL};
    const char *branch[] = {"checkout", "-q", "-b", "feature", NULL};
    const char *to_main[] = {"checkout", "-q", "main", NULL};
    const char *to_feature[] = {"checkout", "-q", "feature", NULL};

    DiffSpec spec = {.merge_base = true};
    snprintf(spec.dir, sizeof spec.dir, "%s", dir);
    // Before the first commit, the worktree is compared with the empty tree.
    CHECK_STR(CS(diff_old_rev(g.frame, &spec, &err)),
              S("4b825dc642cb6eb9a060e54bf8d69288fbee4904"));

    CHECK(os_write_file(fmt("%s/f.txt", dir), S("one\n")));
    CHECK(diff_repo_commit(dir));
    CHECK(repo_git(g.frame, dir, &parted, &err, rev_head));
    CHECK(git_ok(dir, branch));
    CHECK(os_write_file(fmt("%s/mine.txt", dir), S("mine\n")));
    CHECK(diff_repo_commit(dir));
    CHECK(repo_git(g.frame, dir, &head, &err, rev_head));
    CHECK(git_ok(dir, to_main));
    CHECK(os_write_file(fmt("%s/theirs.txt", dir), S("theirs\n")));
    CHECK(diff_repo_commit(dir));
    CHECK(git_ok(dir, to_feature));

    snprintf(spec.old_rev, sizeof spec.old_rev, "main");
    const char *rev = diff_old_rev(g.frame, &spec, &err);
    CHECK(rev != NULL);
    if (rev) CHECK_STR(CS(rev), str_trim(parted));
    spec.merge_base = false;
    rev = diff_old_rev(g.frame, &spec, &err);
    if (rev) CHECK_STR(CS(rev), S("main"));
    spec.merge_base = true;
    snprintf(spec.old_rev, sizeof spec.old_rev, "HEAD");
    rev = diff_old_rev(g.frame, &spec, &err);
    CHECK(rev != NULL);
    if (rev) CHECK_STR(CS(rev), str_trim(head));
    // What the main branch did since is not a change of this branch.
    snprintf(spec.old_rev, sizeof spec.old_rev, "main");
    Diff *d = diff_load(&spec);
    CHECK_EQ(d ? d->file_count : 0, 1);
    if (d && d->file_count == 1) CHECK_STR(d->files[0].path, S("mine.txt"));
    diff_free(d);

    snprintf(spec.old_rev, sizeof spec.old_rev, "no-such-revision");
    err = S("");
    CHECK(diff_old_rev(g.frame, &spec, &err) == NULL);
    CHECK(err.len > 0);
}

TEST(diff_new_deleted_and_untracked_files) {
    app_begin();
    const char *dir = diff_repo();
    CHECK(dir != NULL);
    if (!dir) return;
    const char *add[] = {"add", "-A", NULL};
    const char *commit[] = {"commit", "-q", "--allow-empty", "-m", "files", NULL};
    CHECK(os_write_file(fmt("%s/f.txt", dir), S("one\ntwo\n")));
    CHECK(os_write_file(fmt("%s/gone.txt", dir), S("bye\n")));
    CHECK(git_ok(dir, add) && git_ok(dir, commit));
    os_remove_file(fmt("%s/gone.txt", dir));
    CHECK(os_write_file(fmt("%s/new.txt", dir), S("hello\nworld\n")));

    DiffSpec spec = {0};
    snprintf(spec.dir, sizeof spec.dir, "%s", dir);
    snprintf(spec.old_rev, sizeof spec.old_rev, "HEAD");
    Diff *d = diff_load(&spec);
    CHECK(d && !d->error.len);
    if (d && d->file_count == 2) {
        // In the order of their paths.
        CHECK_STR(d->files[0].path, S("gone.txt"));
        CHECK_EQ(d->files[0].status, 'D');
        CHECK_EQ(d->files[0].removed, 1);
        CHECK_STR(d->files[1].path, S("new.txt"));
        CHECK_EQ(d->files[1].status, 'A');
        CHECK_EQ(d->files[1].added, 2);
        CHECK_EQ(d->files[1].hunk_count, 1);
        CHECK_STR(d->files[1].hunks[0].lines[1].text, S("world"));
        CHECK_EQ(d->added, 2);
        CHECK_EQ(d->removed, 1);
    } else {
        CHECK_EQ(d ? d->file_count : 0, 2);
    }
    diff_free(d);
    os_remove_file(fmt("%s/new.txt", dir));

    // A revision that does not exist is an error to show, not a diff.
    snprintf(spec.old_rev, sizeof spec.old_rev, "no-such-revision");
    d = diff_load(&spec);
    CHECK(d && d->error.len > 0);
    CHECK_EQ(d ? d->file_count : 1, 0);
    diff_free(d);
}

// Revert restores from the commit the diff says its old side was read from: with a merge base,
// where the branch left the other one, not where that one is now.
TEST(diff_names_the_commit_of_its_old_side) {
    app_begin();
    const char *dir = diff_repo();
    CHECK(dir != NULL);
    if (!dir) return;
    const char *add[] = {"add", "-A", NULL};
    const char *commit[] = {"commit", "-q", "--allow-empty", "-m", "step", NULL};
    // Another message: two commits alike in all, made in the same second, are one commit.
    const char *other[] = {"commit", "-q", "--allow-empty", "-m", "on main", NULL};
    const char *branch[] = {"checkout", "-q", "-B", "side", NULL};
    const char *to_main[] = {"checkout", "-q", "main", NULL};
    const char *to_side[] = {"checkout", "-q", "side", NULL};
    const char *parent[] = {"rev-parse", "side^", NULL};
    const char *delete[] = {"branch", "-q", "-D", "side", NULL};
    CHECK(git_ok(dir, add) && git_ok(dir, commit));
    // One commit on a branch, then one more on main, which it left.
    CHECK(git_ok(dir, branch) && git_ok(dir, commit));
    CHECK(git_ok(dir, to_main) && git_ok(dir, other) && git_ok(dir, to_side));
    Str left_at = S(""), err;
    CHECK(repo_git(g.frame, dir, &left_at, &err, parent));

    DiffSpec spec = {.merge_base = true};
    snprintf(spec.dir, sizeof spec.dir, "%s", dir);
    snprintf(spec.old_rev, sizeof spec.old_rev, "main");
    Diff *d = diff_load(&spec);
    CHECK(d && !d->error.len);
    if (d && d->old_rev) CHECK_STR(CS(d->old_rev), str_trim(left_at));
    diff_free(d);
    // Without one, the revision asked for.
    spec.merge_base = false;
    d = diff_load(&spec);
    if (d && d->old_rev) CHECK_STR(CS(d->old_rev), S("main"));
    diff_free(d);
    CHECK(git_ok(dir, to_main) && git_ok(dir, delete));
}

// A draft of a review is on a line the pull request's diff shows, or on one it does not; while
// there is no diff, it has not been checked.
TEST(draft_check_valid_detached_unchecked) {
    app_begin();
    const char *dir = diff_repo();
    CHECK(dir != NULL);
    if (!dir) return;
    const char *add[] = {"add", "-A", NULL};
    const char *commit[] = {"commit", "-q", "--allow-empty", "-m", "drafts", NULL};
    CHECK(os_write_file(fmt("%s/f.txt", dir), S("one\ntwo\nthree\n")));
    CHECK(git_ok(dir, add) && git_ok(dir, commit));
    CHECK(os_write_file(fmt("%s/f.txt", dir), S("one\nTWO\nthree\nfour\n")));

    DiffSpec spec = {0};
    snprintf(spec.dir, sizeof spec.dir, "%s", dir);
    snprintf(spec.old_rev, sizeof spec.old_rev, "HEAD");
    Diff *d = diff_load(&spec);
    CHECK(d && !d->error.len);
    Draft added = {.path = "f.txt", .line = 4};
    Draft removed = {.path = "f.txt", .line = 2, .left = true};
    Draft beyond = {.path = "f.txt", .line = 40};
    Draft old_side_of_new_line = {.path = "f.txt", .line = 4, .left = true};
    Draft no_line = {.path = "f.txt"};
    Draft other_file = {.path = "gone.txt", .line = 1};
    if (d && !d->error.len) {
        CHECK_EQ(draft_check(d, &added), DRAFT_VALID);
        CHECK_EQ(draft_check(d, &removed), DRAFT_VALID);
        CHECK_EQ(draft_check(d, &beyond), DRAFT_DETACHED);
        CHECK_EQ(draft_check(d, &old_side_of_new_line), DRAFT_DETACHED);
        CHECK_EQ(draft_check(d, &no_line), DRAFT_DETACHED);
        CHECK_EQ(draft_check(d, &other_file), DRAFT_DETACHED);
    }
    CHECK_EQ(draft_check(NULL, &added), DRAFT_UNCHECKED);
    CHECK_EQ(draft_check(NULL, &other_file), DRAFT_UNCHECKED);
    diff_free(d);
    const char *restore[] = {"checkout", "-q", "--", "f.txt", NULL};
    CHECK(git_ok(dir, restore));
}

// A draft on several lines holds only when they are of one hunk: GitHub refuses the review
// otherwise.
TEST(draft_check_several_lines_stay_in_one_hunk) {
    app_begin();
    Diff *d = diff_parse(S("diff --git a/f.txt b/f.txt\n"
                           "index 1111111..2222222 100644\n"
                           "--- a/f.txt\n"
                           "+++ b/f.txt\n"
                           "@@ -1,3 +1,3 @@\n"
                           " one\n"
                           "-two\n"
                           "+TWO\n"
                           " three\n"
                           "@@ -20,3 +20,3 @@\n"
                           " twenty\n"
                           "-more\n"
                           "+MORE\n"
                           " last\n"));
    CHECK(d && d->file_count == 1 && d->files[0].hunk_count == 2);
    Draft in_one = {.path = "f.txt", .line = 3, .start_line = 1};
    Draft in_the_second = {.path = "f.txt", .line = 22, .start_line = 21};
    Draft across = {.path = "f.txt", .line = 21, .start_line = 2};
    Draft starts_nowhere = {.path = "f.txt", .line = 3, .start_line = 9};
    // The first line is on the same side as the last.
    Draft old_side = {.path = "f.txt", .line = 3, .start_line = 2, .left = true};
    if (d && d->file_count == 1) {
        CHECK_EQ(draft_check(d, &in_one), DRAFT_VALID);
        CHECK_EQ(draft_check(d, &in_the_second), DRAFT_VALID);
        CHECK_EQ(draft_check(d, &across), DRAFT_DETACHED);
        CHECK_EQ(draft_check(d, &starts_nowhere), DRAFT_DETACHED);
        CHECK_EQ(draft_check(d, &old_side), DRAFT_VALID);
    }
    diff_free(d);
}

// --- the lexer ---------------------------------------------------------------------------------

// Any line of any file gets one known color for each of its bytes, and none beyond them.
PROP(syntax_prop_every_byte_gets_a_color, 500) {
    static const char *const k_paths[] = {"a.c",      "x.py",  "m.go",    "lib.rs",
                                          "app.js",   "q.sql", "t.md",    "core.clj",
                                          "Makefile", "",      "a/b.d/c", ".h"};
    Str path = prop_chance(p, 80) ? prop_one_of(p, k_paths, ARRAY_LEN(k_paths)) : prop_ascii(p, 12);
    Str line =
        prop_chance(p, 60) ? prop_from(p, S("ab \"'/*#-`\\(0x1f.{}\n"), 60) : prop_bytes(p, 80);
    prop_note(p, "path \"%.*s\" line \"%.*s\"", STR_ARG(path), STR_ARG(line));
    // Exactly as long as the line, so that a write past it is caught by the sanitizer.
    u8 *out = malloc(line.len ? line.len : 1);
    char *copy = malloc(line.len ? line.len : 1);
    memcpy(copy, line.ptr, line.len);
    memset(out, 0xee, line.len);
    syntax_line(path, (Str){copy, line.len}, out);
    for (usize i = 0; i < line.len; i++) PROP_CHECK(out[i] <= SYN_FUNC);
    free(copy);
    free(out);
}

TEST(syntax_colors_of_a_c_line) {
    Str line = S("if (x == 42) return \"no\"; // done");
    u8 out[64];
    syntax_line(S("src/main.c"), line, out);
    CHECK_EQ(out[0], SYN_KEYWORD);
    CHECK_EQ(out[1], SYN_KEYWORD);
    CHECK_EQ(out[2], SYN_NONE);
    CHECK_EQ(out[9], SYN_NUMBER);
    CHECK_EQ(out[13], SYN_KEYWORD);
    CHECK_EQ(out[20], SYN_STRING);
    CHECK_EQ(out[23], SYN_STRING);
    CHECK_EQ(out[24], SYN_NONE);
    CHECK_EQ(out[26], SYN_COMMENT);
    CHECK_EQ(out[line.len - 1], SYN_COMMENT);
    // Prose is left alone, and a script's comment starts with its own sign.
    syntax_line(S("notes.md"), line, out);
    for (usize i = 0; i < line.len; i++) CHECK_EQ(out[i], SYN_NONE);
    Str py = S("x = 1 # one // two");
    syntax_line(S("a.py"), py, out);
    CHECK_EQ(out[4], SYN_NUMBER);
    CHECK_EQ(out[6], SYN_COMMENT);
    CHECK_EQ(out[py.len - 1], SYN_COMMENT);
}

TEST(syntax_an_apostrophe_left_open_is_not_a_string) {
    u8 out[64];
    Str prose = S("x = don't(1)");
    syntax_line(S("a.py"), prose, out);
    for (usize i = 7; i < prose.len; i++) CHECK(out[i] != SYN_STRING);
    CHECK_EQ(out[prose.len - 2], SYN_NUMBER);
    // One that is closed is a string, as is a double quote left open.
    Str closed = S("c = 'a'; s = \"open");
    syntax_line(S("a.c"), closed, out);
    CHECK_EQ(out[4], SYN_STRING);
    CHECK_EQ(out[6], SYN_STRING);
    CHECK_EQ(out[7], SYN_NONE);
    CHECK_EQ(out[closed.len - 1], SYN_STRING);
}

// --- what git is asked, and what it lists --------------------------------------------------------

// A revision comes from GitHub's answer: one written as an option of git is refused as a
// revision, and git writes nothing where it says.
TEST(diff_a_revision_that_begins_with_a_dash_is_no_option) {
    app_begin();
    char dir[TEST_TEMP_PATH_MAX];
    test_temp_path(dir, "rev-tests-dash-XXXXXX");
    CHECK(repo_make(dir));
    const char *add[] = {"add", "-A", NULL};
    const char *commit[] = {"commit", "-q", "-m", "one", NULL};
    CHECK(os_write_file(fmt("%s/f.txt", dir), S("one\n")));
    CHECK(git_ok(dir, add) && git_ok(dir, commit));
    CHECK(os_write_file(fmt("%s/f.txt", dir), S("two\n")));
    CHECK(git_ok(dir, add) && git_ok(dir, commit));
    const char *written = fmt("%s/written.txt", dir);

    DiffSpec spec = {0};
    snprintf(spec.dir, sizeof spec.dir, "%s", dir);
    snprintf(spec.old_rev, sizeof spec.old_rev, "HEAD~1");
    snprintf(spec.new_rev, sizeof spec.new_rev, "--output=%s", written);
    Diff *d = diff_load(&spec);
    CHECK(d && d->error.len > 0);
    CHECK_EQ(d ? d->file_count : 1, 0);
    CHECK(!os_file_info(written).exists);
    diff_free(d);

    snprintf(spec.old_rev, sizeof spec.old_rev, "--output=%s", written);
    snprintf(spec.new_rev, sizeof spec.new_rev, "HEAD");
    d = diff_load(&spec);
    CHECK(d && d->error.len > 0);
    CHECK(!os_file_info(written).exists);
    diff_free(d);
    spec.merge_base = true;
    snprintf(spec.old_rev, sizeof spec.old_rev, "HEAD~1");
    snprintf(spec.new_rev, sizeof spec.new_rev, "--output=%s", written);
    d = diff_load(&spec);
    CHECK(d && d->error.len > 0);
    CHECK(!os_file_info(written).exists);
    diff_free(d);
}

// Before the first commit everything is new: the files are the review.
TEST(diff_of_a_repository_without_a_commit) {
    app_begin();
    char dir[TEST_TEMP_PATH_MAX];
    test_temp_path(dir, "rev-tests-unborn-XXXXXX");
    CHECK(repo_make(dir));
    const char *add[] = {"add", "staged.txt", NULL};
    CHECK(os_write_file(fmt("%s/staged.txt", dir), S("one\n")));
    CHECK(git_ok(dir, add));
    CHECK(os_write_file(fmt("%s/loose.txt", dir), S("two\nthree\n")));

    DiffSpec spec = {0};
    snprintf(spec.dir, sizeof spec.dir, "%s", dir);
    snprintf(spec.old_rev, sizeof spec.old_rev, "HEAD");
    Diff *d = diff_load(&spec);
    CHECK(d && !d->error.len);
    CHECK_EQ(d ? d->file_count : 0, 2);
    if (d && d->file_count == 2) {
        CHECK_STR(d->files[0].path, S("loose.txt"));
        CHECK_EQ(d->files[0].status, 'A');
        CHECK_EQ(d->files[0].added, 2);
        CHECK_STR(d->files[1].path, S("staged.txt"));
        CHECK_EQ(d->files[1].status, 'A');
    }
    diff_free(d);
}

// A link git does not track is what it says, as git would keep it: the file it leads to,
// which may be outside the repository, is not read.
TEST(diff_an_untracked_link_is_not_followed) {
    app_begin();
    char dir[TEST_TEMP_PATH_MAX];
    test_temp_path(dir, "rev-tests-link-XXXXXX");
    CHECK(repo_make(dir));
    char outside[TEST_TEMP_PATH_MAX];
    test_temp_path(outside, "rev-tests-outside-XXXXXX");
    CHECK(os_temp_file(outside));
    CHECK(os_write_file(outside, S("a secret\nof another place\n")));
    CHECK_EQ(symlink(outside, fmt("%s/link", dir)), 0);
    CHECK_EQ(symlink("nowhere", fmt("%s/dangling", dir)), 0);
    CHECK_EQ(symlink("/tmp", fmt("%s/folder", dir)), 0);

    DiffSpec spec = {0};
    snprintf(spec.dir, sizeof spec.dir, "%s", dir);
    snprintf(spec.old_rev, sizeof spec.old_rev, "HEAD");
    Diff *d = diff_load(&spec);
    CHECK(d && !d->error.len);
    CHECK_EQ(d ? d->file_count : 0, 3);
    if (d && d->file_count == 3) {
        const DFile *f = &d->files[2];
        CHECK_STR(d->files[0].path, S("dangling"));
        CHECK_STR(d->files[0].hunks[0].lines[0].text, S("nowhere"));
        CHECK_STR(d->files[1].path, S("folder"));
        CHECK_STR(f->path, S("link"));
        CHECK_EQ(f->status, 'A');
        CHECK_EQ(f->added, 1);
        CHECK_STR(f->hunks[0].lines[0].text, CS(outside));
        CHECK(f->hunks[0].lines[0].no_eol);
    }
    diff_free(d);
    os_remove_file(outside);
}

TEST(files_names_are_the_bytes_git_lists) {
    app_begin();
    u32 n = 0;
    static const char listed[] = "a\tb\0c:d.txt\0say \"hi\".txt\0two\nlines\0";
    Str *names = files_split_names(g.frame, (Str){listed, sizeof listed - 1}, &n);
    CHECK_EQ(n, 4);
    if (n == 4) {
        CHECK_STR(names[0], S("a\tb"));
        CHECK_STR(names[1], S("c:d.txt"));
        CHECK_STR(names[2], S("say \"hi\".txt"));
        CHECK_STR(names[3], S("two\nlines"));
    }
    // The last one need not be ended, and nothing gives no name.
    names = files_split_names(g.frame, S("only"), &n);
    CHECK_EQ(n, 1);
    if (n == 1) CHECK_STR(names[0], S("only"));
    files_split_names(g.frame, S(""), &n);
    CHECK_EQ(n, 0);
}

TEST(search_results_keep_names_with_a_colon_a_tab_or_a_quote) {
    app_begin();
    SearchHit *hits;
    bool more = true;
    static const char out[] = "c:d.txt\0"
                              "12\0"
                              "  a hit\n"
                              "a\tb\0"
                              "3\0"
                              "x: y\n"
                              "say \"hi\".txt\0"
                              "7\0"
                              "end";
    u32 n = search_parse(g.frame, (Str){out, sizeof out - 1}, 0, &hits, &more);
    CHECK_EQ(n, 3);
    CHECK(!more);
    if (n == 3) {
        CHECK_STR(hits[0].path, S("c:d.txt"));
        CHECK_EQ(hits[0].line, 12);
        CHECK_STR(hits[0].text, S("a hit"));
        CHECK_STR(hits[1].path, S("a\tb"));
        CHECK_STR(hits[1].text, S("x: y"));
        CHECK_STR(hits[2].path, S("say \"hi\".txt"));
        CHECK_EQ(hits[2].line, 7);
        CHECK_STR(hits[2].text, S("end"));
    }
    // At a revision the name comes after it; a line that is no number is left out.
    static const char at[] = "abc123:src/a.c\0"
                             "4\0"
                             "int x;\n"
                             "abc123:b\0"
                             "4x\0"
                             "no\n";
    n = search_parse(g.frame, (Str){at, sizeof at - 1}, 7, &hits, &more);
    CHECK_EQ(n, 1);
    if (n == 1) {
        CHECK_STR(hits[0].path, S("src/a.c"));
        CHECK_EQ(hits[0].line, 4);
    }
}

TEST(search_keeps_no_more_results_than_its_limit) {
    app_begin();
    ByteBuf out = {0};
    for (u32 i = 0; i < SEARCH_HITS_MAX + 5; i++) {
        static const char rec[] = "f\0"
                                  "1\0"
                                  "x\n";
        for (usize k = 0; k < sizeof rec - 1; k++) array_push(&out, (u8)rec[k]);
    }
    SearchHit *hits;
    bool more = false;
    u32 n = search_parse(g.frame, (Str){(char *)out.items, out.len}, 0, &hits, &more);
    CHECK_EQ(n, SEARCH_HITS_MAX);
    CHECK(more);
    array_free(&out);
}

// What git grep printed is read whatever it holds: every result is a piece of it.
PROP(search_prop_any_output_is_read, 500) {
    app_begin();
    Str out = prop_chance(p, 70) ? prop_from(p, (Str){"a:\0\n19x ", 8}, 120) : prop_bytes(p, 200);
    usize skip = prop_u32(p, 12);
    SearchHit *hits;
    bool more;
    u32 n = search_parse(g.frame, out, skip, &hits, &more);
    PROP_CHECK(n <= SEARCH_HITS_MAX);
    for (u32 i = 0; i < n; i++) {
        PROP_CHECK(hits[i].path.len > 0 && hits[i].path.ptr >= out.ptr &&
                   hits[i].path.ptr + hits[i].path.len <= out.ptr + out.len);
        PROP_CHECK(hits[i].text.len <= 240);
        PROP_CHECK(!memchr(hits[i].path.ptr, 0, hits[i].path.len));
    }
}

// --- GitHub's answers --------------------------------------------------------------------------

// The combined document of an item comes from the network and from a cache on disk. Whatever
// it holds, reading it gives nothing or an item whose lists can be walked.
PROP(gh_prop_any_document_is_read_without_harm, 600) {
    app_begin();
    static const char *const k_keys[] = {"issue",
                                         "pull",
                                         "repo",
                                         "number",
                                         "title",
                                         "user",
                                         "login",
                                         "labels",
                                         "name",
                                         "state",
                                         "body",
                                         "comments",
                                         "reviews",
                                         "timeline",
                                         "commits",
                                         "checks",
                                         "event",
                                         "actor",
                                         "label",
                                         "id",
                                         "path",
                                         "line",
                                         "side",
                                         "head",
                                         "base",
                                         "sha",
                                         "ref",
                                         "created_at",
                                         "commit",
                                         "author",
                                         "date",
                                         "message",
                                         "merged",
                                         "draft",
                                         "check_runs",
                                         "review_comments",
                                         "thread_states",
                                         "in_reply_to_id",
                                         "requested_reviewers",
                                         "requested_teams",
                                         "diff_hunk",
                                         "submitted_at",
                                         "conclusion",
                                         "status",
                                         "rename",
                                         "from",
                                         "to",
                                         "source",
                                         "pull_request_review_id",
                                         "original_line",
                                         "start_line",
                                         "commit_id",
                                         "node_id",
                                         "reactions",
                                         "+1",
                                         "heart",
                                         "data",
                                         "repository",
                                         "issueOrPullRequest",
                                         "nodes",
                                         "viewerCanReact",
                                         "reactionGroups",
                                         "content",
                                         "THUMBS_UP",
                                         "viewerHasReacted",
                                         "reactors",
                                         "totalCount",
                                         "assignees",
                                         "auto_merge",
                                         "merge_method",
                                         "repo_labels",
                                         "assignable",
                                         "permissions",
                                         "allow_auto_merge",
                                         "triage",
                                         "push"};
    Str doc = gen_hostile(p, k_keys, ARRAY_LEN(k_keys));
    // Often with the one thing a document must have, so that the rest is read.
    if (prop_chance(p, 70))
        doc =
            str_fmt(prop_arena(p), "{\"issue\":{\"number\":3,\"x\":%.*s},\"pull\":%.*s,\"x\":%.*s",
                    STR_ARG(gen_hostile(p, k_keys, ARRAY_LEN(k_keys))),
                    STR_ARG(gen_hostile(p, k_keys, ARRAY_LEN(k_keys))),
                    STR_ARG(str_sub(doc, doc.len ? 1 : 0, doc.len)));
    prop_note(p, "document: %.*s", STR_ARG(doc));
    ItemKind kind = IT_ISSUE;
    ItemData *d = gh_parse_item(doc, &kind, prop_i64(p, 0, 2000000000), "tester");
    if (d) {
        PROP_CHECK(kind == IT_PULL || kind == IT_ISSUE);
        PROP_CHECK(!d->label_count || d->labels);
        PROP_CHECK(!d->assignee_count || d->assignees);
        PROP_CHECK(!d->repo_label_count || d->repo_labels);
        PROP_CHECK(!d->assignable_count || d->assignable);
        usize total = d->title.len + d->author.len + d->body.len;
        for (u32 i = 0; i < d->label_count; i++) total += d->labels[i].len;
        // Each name once, none empty.
        for (u32 i = 0; i < d->assignee_count; i++) {
            PROP_CHECK(d->assignees[i].len > 0);
            for (u32 k = 0; k < i; k++) PROP_CHECK(!str_eq(d->assignees[k], d->assignees[i]));
        }
        PROP_CHECK(total < doc.len + 1);
        // A reaction of the person's is counted.
        for (u32 i = 0; i < d->entry_count; i++)
            for (u32 k = 0; k < RE_COUNT; k++)
                PROP_CHECK(!(d->entries[i].react.mine & (1u << k)) ||
                           d->entries[i].react.count[k] > 0);
    }
    item_data_free(d);
}

// Reactions come from GraphQL, which says which are the person's, found again by the node ids of
// REST's answers; without its answer the counts of REST are shown, none the person's.
TEST(gh_parse_reads_reactions) {
    app_begin();
    const char *rest =
        "{\"issue\":{\"number\":7,\"title\":\"x\",\"state\":\"open\",\"reactions\":{\"+1\":2,"
        "\"total_count\":2,\"url\":\"u\"}},\"pull\":{\"node_id\":\"PR_1\"},"
        "\"timeline\":[[{\"event\":\"commented\",\"id\":1,\"node_id\":\"IC_1\",\"body\":\"a\","
        "\"user\":{\"login\":\"grace\"},\"reactions\":{\"heart\":1,\"rocket\":-4}},"
        "{\"event\":\"reviewed\",\"id\":5,\"node_id\":\"PRR_5\",\"state\":\"commented\","
        "\"body\":\"b\",\"user\":{\"login\":\"linus\"}}]],"
        "\"review_comments\":[[{\"id\":10,\"node_id\":\"PRRC_10\",\"path\":\"a.c\",\"line\":3,"
        "\"pull_request_review_id\":5,\"body\":\"c\",\"reactions\":{\"rocket\":1}}]],"
        "\"reactions\":%s}";
    const char *graphql =
        "{\"data\":{\"repository\":{\"issueOrPullRequest\":{\"id\":\"PR_1\","
        "\"viewerCanReact\":true,\"reactionGroups\":[{\"content\":\"THUMBS_UP\","
        "\"viewerHasReacted\":true,\"reactors\":{\"totalCount\":3}},{\"content\":\"SHRUG\","
        "\"viewerHasReacted\":true,\"reactors\":{\"totalCount\":9}}],"
        "\"comments\":{\"nodes\":[{\"id\":\"IC_1\",\"viewerCanReact\":false,"
        "\"reactionGroups\":[{\"content\":\"HEART\",\"viewerHasReacted\":false,"
        "\"reactors\":{\"totalCount\":4}}]},{\"id\":\"IC_unknown\",\"reactionGroups\":[]}]},"
        "\"reviews\":{\"nodes\":[{\"id\":\"PRR_5\",\"reactionGroups\":[{\"content\":\"EYES\","
        "\"viewerHasReacted\":false,\"reactors\":{\"totalCount\":1}}],"
        "\"comments\":{\"nodes\":[{\"id\":\"PRRC_10\",\"reactionGroups\":[{\"content\":"
        "\"LAUGH\",\"viewerHasReacted\":true,\"reactors\":{\"totalCount\":2}}]}]}}]}}}}}";
    ItemKind kind = IT_PULL;
    ItemData *d = gh_parse_item(str_fmt(g.frame, rest, graphql), &kind, 0, "tester");
    CHECK(d != NULL);
    if (d && d->entry_count == 3 && d->thread_count == 1 && d->threads[0].count == 1) {
        const Entry *body = &d->entries[0], *comment = &d->entries[1], *review = &d->entries[2];
        CHECK_STR(body->subject, S("PR_1"));
        CHECK_EQ(body->react.count[RE_THUMBS_UP], 3);
        CHECK_EQ(body->react.mine, 1u << RE_THUMBS_UP);
        CHECK(!body->react.locked);
        CHECK_STR(comment->subject, S("IC_1"));
        CHECK_EQ(comment->react.count[RE_HEART], 4);
        CHECK_EQ(comment->react.mine, 0);
        CHECK(comment->react.locked);
        CHECK_STR(review->subject, S("PRR_5"));
        CHECK_EQ(review->react.count[RE_EYES], 1);
        const ThreadComment *line = &d->threads[0].comments[0];
        CHECK_STR(line->subject, S("PRRC_10"));
        CHECK_EQ(line->react.count[RE_LAUGH], 2);
        CHECK_EQ(line->react.count[RE_ROCKET], 0);
        CHECK_EQ(line->react.mine, 1u << RE_LAUGH);
    } else {
        CHECK(false);
    }
    item_data_free(d);

    // A document cached before reactions were asked for, or whose request failed.
    d = gh_parse_item(str_fmt(g.frame, rest, "null"), &kind, 0, "tester");
    CHECK(d != NULL);
    if (d && d->entry_count == 3 && d->thread_count == 1 && d->threads[0].count == 1) {
        CHECK_EQ(d->entries[0].react.count[RE_THUMBS_UP], 2);
        CHECK_EQ(d->entries[0].react.mine, 0);
        CHECK_EQ(d->entries[1].react.count[RE_HEART], 1);
        CHECK_EQ(d->entries[1].react.count[RE_ROCKET], 0);
        CHECK(!d->entries[1].react.locked);
        CHECK_EQ(d->threads[0].comments[0].react.count[RE_ROCKET], 1);
    } else {
        CHECK(false);
    }
    item_data_free(d);
}

TEST(react_names_of_graphql_and_of_rest) {
    for (u32 k = 0; k < RE_COUNT; k++) {
        CHECK_EQ(react_from_name(CS(react_name(k))), (i32)k);
        CHECK(react_emoji(k)[0] && react_words(k)[0]);
    }
    CHECK_EQ(react_from_name(S("+1")), RE_THUMBS_UP);
    CHECK_EQ(react_from_name(S("-1")), RE_THUMBS_DOWN);
    CHECK_EQ(react_from_name(S("hooray")), RE_HOORAY);
    CHECK_EQ(react_from_name(S("total_count")), -1);
    CHECK_EQ(react_from_name(S("thumbs_up")), -1);
    CHECK_EQ(react_from_name(S("")), -1);
    CHECK_STR(CS(react_name(RE_COUNT)), S(""));
}

TEST(gh_parse_reads_an_issue_and_a_pull_request) {
    app_begin();
    ItemKind kind = IT_PULL;
    Str issue = S("{\"issue\":{\"number\":3,\"title\":\"Negative sizes\",\"state\":\"closed\","
                  "\"user\":{\"login\":\"linus\"},\"body\":\"It prints garbage.\",\"comments\":2,"
                  "\"labels\":[{\"name\":\"bug\"},{\"name\":\"good first issue\"}]}}");
    ItemData *d = gh_parse_item(issue, &kind, 0, "tester");
    CHECK(d != NULL);
    if (d) {
        CHECK_EQ(kind, IT_ISSUE);
        CHECK_STR(d->title, S("Negative sizes"));
        CHECK_STR(d->author, S("linus"));
        CHECK_STR(d->body, S("It prints garbage."));
        CHECK_EQ(d->state, ST_CLOSED);
        CHECK_EQ(d->comment_count, 2);
        CHECK_EQ(d->label_count, 2);
        if (d->label_count == 2) CHECK_STR(d->labels[1], S("good first issue"));
    }
    item_data_free(d);

    Str pull = S("{\"issue\":{\"number\":7,\"title\":\"Add scaling\",\"state\":\"open\"},"
                 "\"pull\":{\"node_id\":\"PR_1\",\"draft\":false}}");
    d = gh_parse_item(pull, &kind, 0, "tester");
    CHECK(d != NULL);
    if (d) {
        CHECK_EQ(kind, IT_PULL);
        CHECK_EQ(d->state, ST_OPEN);
        CHECK_STR(d->node_id, S("PR_1"));
    }
    item_data_free(d);

    // Not a document of an item: no issue, an issue without a number, not JSON at all.
    CHECK(gh_parse_item(S("{\"pull\":{}}"), &kind, 0, "tester") == NULL);
    CHECK(gh_parse_item(S("{\"issue\":{\"title\":\"x\"}}"), &kind, 0, "tester") == NULL);
    CHECK(gh_parse_item(S("{\"issue\":[1,2]}"), &kind, 0, "tester") == NULL);
    CHECK(gh_parse_item(S("not json"), &kind, 0, "tester") == NULL);
    CHECK(gh_parse_item(S(""), &kind, 0, "tester") == NULL);
}

// Who is assigned, whether auto-merge is on and with which method, what can be chosen, and
// whether the person may choose: a document cached before these were read has none of them.
TEST(gh_parse_reads_assignees_auto_merge_and_what_can_be_chosen) {
    app_begin();
    ItemKind kind = IT_PULL;
    Str doc =
        S("{\"issue\":{\"number\":7,\"title\":\"t\",\"state\":\"open\","
          "\"labels\":[{\"name\":\"bug\"},{\"name\":\"bug\"},{\"name\":\"\"}],"
          "\"assignees\":[{\"login\":\"grace\"},{\"login\":\"linus\"},{\"login\":\"grace\"}]},"
          "\"pull\":{\"node_id\":\"PR_7\",\"auto_merge\":{\"merge_method\":\"squash\"}},"
          "\"repo\":{\"allow_auto_merge\":true,\"permissions\":{\"triage\":true}},"
          "\"repo_labels\":[[{\"name\":\"bug\"},{\"name\":\"docs\"}],[{\"name\":\"docs\"}]],"
          "\"assignable\":[[{\"login\":\"grace\"}],[{\"login\":\"tester\"}]]}");
    ItemData *d = gh_parse_item(doc, &kind, 0, "tester");
    CHECK(d != NULL);
    if (d) {
        CHECK_EQ(d->label_count, 1);
        CHECK_EQ(d->assignee_count, 2);
        if (d->assignee_count == 2) CHECK_STR(d->assignees[1], S("linus"));
        CHECK_STR(d->auto_merge, S("squash"));
        CHECK(d->allow_auto_merge);
        CHECK(d->can_triage);
        // Across pages, each once.
        CHECK_EQ(d->repo_label_count, 2);
        CHECK_EQ(d->assignable_count, 2);
        if (d->assignable_count == 2) CHECK_STR(d->assignable[1], S("tester"));
    }
    item_data_free(d);

    // Auto-merge on without a method says merge; only reading gives no right to triage.
    doc = S("{\"issue\":{\"number\":7,\"title\":\"t\",\"state\":\"open\"},"
            "\"pull\":{\"auto_merge\":{}},\"repo\":{\"permissions\":{\"pull\":true}}}");
    d = gh_parse_item(doc, &kind, 0, "tester");
    CHECK(d != NULL);
    if (d) {
        CHECK_STR(d->auto_merge, S("merge"));
        CHECK(!d->can_triage);
        CHECK(!d->allow_auto_merge);
        CHECK_EQ(d->repo_label_count, 0);
        CHECK_EQ(d->assignable_count, 0);
        CHECK_EQ(d->assignee_count, 0);
    }
    item_data_free(d);

    // Off.
    doc = S("{\"issue\":{\"number\":7,\"title\":\"t\"},\"pull\":{\"auto_merge\":null}}");
    d = gh_parse_item(doc, &kind, 0, "tester");
    CHECK(d != NULL);
    if (d) CHECK_EQ(d->auto_merge.len, 0);
    item_data_free(d);
}

// The row of a pull request says whether the person is asked to review it by name, whether only
// a team is, or what their own last review was and whether commits came after it.
TEST(gh_parse_and_the_row_say_what_the_person_reviewed) {
    app_begin();
    ItemKind kind = IT_PULL;
    Item it = {.kind = IT_PULL};
    // Approved, then a comment: the approval stays the last word; one commit came after.
    Str reviewed = S(
        "{\"issue\":{\"number\":7,\"title\":\"x\",\"state\":\"open\"},\"pull\":{\"node_id\":\"P\"},"
        "\"reviews\":[[{\"user\":{\"login\":\"Tester\"},\"state\":\"APPROVED\","
        "\"submitted_at\":\"2026-01-02T00:00:00Z\"},{\"user\":{\"login\":\"tester\"},"
        "\"state\":\"COMMENTED\",\"submitted_at\":\"2026-01-03T00:00:00Z\"},"
        "{\"user\":{\"login\":\"linus\"},\"state\":\"CHANGES_REQUESTED\","
        "\"submitted_at\":\"2026-01-05T00:00:00Z\"}]],"
        "\"timeline\":[[{\"event\":\"committed\",\"sha\":\"a\",\"message\":\"old\","
        "\"author\":{\"date\":\"2026-01-01T00:00:00Z\"},"
        "\"committer\":{\"date\":\"2026-01-01T00:00:00Z\"}},"
        "{\"event\":\"committed\",\"sha\":\"b\",\"message\":\"new\","
        "\"author\":{\"date\":\"2026-01-01T00:00:00Z\"},"
        "\"committer\":{\"date\":\"2026-01-04T00:00:00Z\"}}]]}");
    it.d = gh_parse_item(reviewed, &kind, 0, "tester");
    CHECK(it.d != NULL);
    if (it.d) {
        CHECK_EQ(it.d->my_review, RV_APPROVED + 1);
        CHECK(it.d->my_review_at > 0);
        CHECK_EQ(it.d->commits_since_review, 1);
        CHECK_EQ(item_review_mark(&it), RM_REVIEWED);
    }
    item_data_free(it.d);
    // Asked again by name after the review: asked wins.
    Str again = S("{\"issue\":{\"number\":7,\"title\":\"x\",\"state\":\"open\"},"
                  "\"pull\":{\"requested_reviewers\":[{\"login\":\"tester\"}],"
                  "\"requested_teams\":[{\"slug\":\"core\"}]},"
                  "\"reviews\":[[{\"user\":{\"login\":\"tester\"},\"state\":\"CHANGES_REQUESTED\","
                  "\"submitted_at\":\"2026-01-02T00:00:00Z\"}]]}");
    it.d = gh_parse_item(again, &kind, 0, "tester");
    CHECK(it.d && it.d->my_review == RV_CHANGES + 1);
    CHECK_EQ(item_review_mark(&it), RM_ASKED);
    item_data_free(it.d);
    // Only a team is asked, and the person never reviewed it.
    Str team = S("{\"issue\":{\"number\":7,\"title\":\"x\",\"state\":\"open\"},"
                 "\"pull\":{\"requested_reviewers\":[{\"login\":\"grace\"}],"
                 "\"requested_teams\":[{\"slug\":\"core\"}]}}");
    it.d = gh_parse_item(team, &kind, 0, "tester");
    CHECK(it.d && it.d->my_review == 0 && it.d->commits_since_review == 0);
    CHECK_EQ(item_review_mark(&it), RM_TEAM);
    item_data_free(it.d);
    // A dismissed review is not a word that stands; nobody is asked.
    Str dismissed = S("{\"issue\":{\"number\":7,\"title\":\"x\",\"state\":\"open\"},\"pull\":{},"
                      "\"reviews\":[[{\"user\":{\"login\":\"tester\"},\"state\":\"DISMISSED\"}]]}");
    it.d = gh_parse_item(dismissed, &kind, 0, "tester");
    CHECK_EQ(item_review_mark(&it), RM_NONE);
    item_data_free(it.d);
    // Before the data, the notification's reason; an issue has no review.
    it.d = NULL;
    snprintf(it.reason, sizeof it.reason, "review_requested");
    CHECK_EQ(item_review_mark(&it), RM_ASKED);
    it.kind = IT_ISSUE;
    CHECK_EQ(item_review_mark(&it), RM_NONE);
}

// --- the agent's panel (agentpanel.c) ----------------------------------------------------------

TEST(agent_scan_reads_the_proposals_out_of_an_answer) {
    app_begin();
    AgentProposal list[8];
    u32 count = 0;
    Str said = S("Two things.\n\n<rev-comment path=\"src/a.c\" line=\"12\">\nNeeds a test.\n"
                 "</rev-comment>\n\nAnd:\n<rev-comment path='src/b.c' start=\"3\" line=\"5\" "
                 "side=\"left\">Old **code**.</rev-comment>\n<rev-summary>\nFine overall.\n"
                 "</rev-summary>\nBye.");
    Str shown = agent_scan(g.frame, said, list, &count, 8);
    CHECK_EQ(count, 3);
    CHECK_STR(list[0].path, S("src/a.c"));
    CHECK_EQ(list[0].line, 12);
    CHECK_EQ(list[0].start, 0);
    CHECK(!list[0].left && !list[0].summary);
    CHECK_STR(list[0].body, S("Needs a test."));
    CHECK_STR(list[1].path, S("src/b.c"));
    CHECK_EQ(list[1].line, 5);
    CHECK_EQ(list[1].start, 3);
    CHECK(list[1].left);
    CHECK_STR(list[1].body, S("Old **code**."));
    CHECK(list[2].summary);
    CHECK_STR(list[2].body, S("Fine overall."));
    CHECK_EQ(list[2].id, 3);
    // Where each block was, its number between two marks; the tags are not shown.
    CHECK_STR(shown, S("Two things.\n\n\n\x1f"
                       "1\x1f\n\n\nAnd:\n\n\x1f"
                       "2\x1f\n\n\n\x1f"
                       "3\x1f\n\nBye."));
    // A later answer rewrites one: the same proposal, its new text, no second mark.
    shown = agent_scan(g.frame,
                       S("Again.\n<rev-comment id=\"2\">Old code, **removed**."
                         "</rev-comment>"),
                       list, &count, 8);
    CHECK_EQ(count, 3);
    CHECK_STR(list[1].body, S("Old code, **removed**."));
    CHECK_EQ(list[1].revisions, 1);
    CHECK_STR(list[1].path, S("src/b.c"));
    CHECK_STR(shown, S("Again.\n"));
    // The last one too.
    agent_scan(g.frame, S("<rev-summary id=\"3\">Fine.</rev-summary>"), list, &count, 8);
    CHECK_EQ(count, 3);
    CHECK_STR(list[2].body, S("Fine."));
}

TEST(agent_scan_leaves_out_what_is_not_a_proposal) {
    app_begin();
    AgentProposal list[2];
    u32 count = 0;
    // Still being written: neither text nor a proposal.
    Str shown =
        agent_scan(g.frame, S("Wait.\n<rev-comment path=\"a\" line=\"1\">half"), list, &count, 2);
    CHECK_EQ(count, 0);
    CHECK_STR(shown, S("Wait.\n"));
    shown = agent_scan(g.frame, S("x <rev-comment"), list, &count, 2);
    CHECK_STR(shown, S("x "));
    // An empty block, an id that names nothing, a start after the line.
    agent_scan(g.frame, S("<rev-comment path=\"a\" line=\"1\">  </rev-comment>"), list, &count, 2);
    CHECK_EQ(count, 0);
    agent_scan(g.frame,
               S("<rev-comment id=\"9\" path=\"a\" line=\"4\" start=\"7\">x</rev-comment>"), list,
               &count, 2);
    CHECK_EQ(count, 1);
    CHECK_EQ(list[0].start, 0);
    CHECK_EQ(list[0].line, 4);
    // No more than there is room for.
    agent_scan(g.frame,
               S("<rev-summary>a</rev-summary><rev-summary>b</rev-summary>"
                 "<rev-summary>c</rev-summary>"),
               list, &count, 2);
    CHECK_EQ(count, 2);
    // A line that is not a number is no line.
    static const char *const lines[] = {"-3", "", "12a", "1234567890", " 4"};
    for (usize i = 0; i < ARRAY_LEN(lines); i++) {
        count = 0;
        agent_scan(g.frame, sfmt("<rev-comment path=\"a\" line=\"%s\">x</rev-comment>", lines[i]),
                   list, &count, 2);
        CHECK_EQ(count, 1);
        CHECK_EQ(list[0].line, 0);
    }
    count = 0;
    agent_scan(g.frame, S("<rev-comment path=\"a\" line=\"123456789\">x</rev-comment>"), list,
               &count, 2);
    CHECK_EQ(list[0].line, 123456789);
    // Attributes without quotes, and names that only end like one.
    count = 0;
    agent_scan(g.frame, S("<rev-comment path=src/c.c line=9>x</rev-comment>"), list, &count, 2);
    CHECK_STR(list[0].path, S("src/c.c"));
    CHECK_EQ(list[0].line, 9);
    count = 0;
    agent_scan(g.frame,
               S("<rev-comment xpath=\"no\" path=\"yes\" outline=\"5\" line=\"6\" "
                 "restart=\"2\">x</rev-comment>"),
               list, &count, 2);
    CHECK_STR(list[0].path, S("yes"));
    CHECK_EQ(list[0].line, 6);
    CHECK_EQ(list[0].start, 0);
    // A tag with nothing in it, and one whose attribute has no value.
    count = 0;
    agent_scan(g.frame, S("<rev-comment>x</rev-comment><rev-comment path line=>y</rev-comment>"),
               list, &count, 2);
    CHECK_EQ(count, 2);
    CHECK_STR(list[0].path, S(""));
    CHECK_STR(list[1].path, S(""));
    CHECK_EQ(list[1].line, 0);
}

PROP(agent_prop_any_answer_is_scanned_without_harm, 600) {
    app_begin();
    static const char *const pieces[] = {"<rev-comment",
                                         "</rev-comment>",
                                         "<rev-summary>",
                                         "</rev-summary>",
                                         " path=\"a/b.c\"",
                                         " line=\"7\"",
                                         " start=\"3\"",
                                         " id=\"1\"",
                                         " id=\"99\"",
                                         ">",
                                         "\"",
                                         "'",
                                         " side=\"left\"",
                                         "text ",
                                         "\n",
                                         "\x1f",
                                         " line=\"99999999999\""};
    ByteBuf said = {0};
    u32 n = prop_u32(p, 24);
    for (u32 i = 0; i < n; i++) {
        Str part =
            prop_chance(p, 15) ? prop_bytes(p, 6) : prop_one_of(p, pieces, (u32)ARRAY_LEN(pieces));
        array_append(&said, (const u8 *)part.ptr, part.len);
    }
    Str text = {(char *)said.items, said.len};
    prop_note(p, "said \"%.*s\"", STR_ARG(text));
    AgentProposal list[4];
    u32 count = 0;
    Str shown = agent_scan(g.frame, text, list, &count, 4);
    PROP_CHECK(count <= 4);
    PROP_CHECK(shown.len <= text.len + 16 * (usize)count);
    for (u32 i = 0; i < count; i++) {
        PROP_CHECK_EQ(list[i].id, i + 1);
        PROP_CHECK(list[i].body.len > 0);
        PROP_CHECK(list[i].start < list[i].line || list[i].start == 0);
        PROP_CHECK(!list[i].summary || (list[i].path.len == 0 && list[i].line == 0));
    }
    array_free(&said);
}

TEST(agent_context_says_what_is_reviewed) {
    app_begin();
    Item it = {.owner = "acme", .repo = "widgets", .number = 7, .kind = IT_PULL};
    snprintf(it.title, sizeof it.title, "Add scaling");
    Str context = agent_context(g.frame, &it, S("diff --git a/a.c b/a.c\n+new\n"));
    CHECK(str_starts_with(context, S("# Pull request acme/widgets#7\n")));
    CHECK(str_find(context, S("Title: Add scaling")) != STR_NPOS);
    CHECK(str_find(context, S("## The diff\n\ndiff --git a/a.c b/a.c\n+new\n")) != STR_NPOS);
    // Without a copy of the repository the agent is told so.
    context = agent_context(g.frame, &it, S(""));
    CHECK(str_find(context, S("Not available")) != STR_NPOS);

    ThreadComment said = {.author = S("grace"), .body = S("Why 3?")};
    Thread thread = {.path = S("src/a.c"), .line = 4, .comments = &said, .count = 1};
    Entry entries[] = {{.kind = EN_COMMENT, .author = S("linus"), .body = S("Looks odd.")},
                       {.kind = EN_EVENT, .author = S("bot"), .text = S("merged")},
                       {.kind = EN_COMMIT, .author = S("eve"), .body = S("not said aloud")},
                       {.kind = EN_REVIEW, .author = S("ada"), .body = S("Please split.")},
                       {.kind = EN_REVIEW, .author = S("mute"), .body = S("")}};
    ItemData d = {.title = S("Add scaling, really"),
                  .author = S("grace"),
                  .body = S("It multiplies."),
                  .head_ref = S("feature"),
                  .base_ref = S("main"),
                  .changed_files = 2,
                  .additions = 5,
                  .deletions = 1,
                  .entries = entries,
                  .entry_count = 5,
                  .threads = &thread,
                  .thread_count = 1};
    it.d = &d;
    context = agent_context(g.frame, &it, S("+x\n"));
    CHECK(str_find(context, S("Title: Add scaling, really\nAuthor: grace\n")) != STR_NPOS);
    CHECK(str_find(context, S("Branch: feature into main\nChanges: 2 files, +5 -1\n")) != STR_NPOS);
    CHECK(str_find(context, S("## Description\n\nIt multiplies.")) != STR_NPOS);
    CHECK(str_find(context, S("\n\n## Discussion\n\nlinus:\nLooks odd.\n\nada (review):\n"
                              "Please split.\n\nThread on src/a.c:4:\n  grace: Why 3?\n\n")) !=
          STR_NPOS);
    CHECK(str_find(context, S("merged")) == STR_NPOS);
    CHECK(str_find(context, S("not said aloud")) == STR_NPOS);
    CHECK(str_find(context, S("mute")) == STR_NPOS);
    CHECK(str_find(context, S("(none)")) == STR_NPOS);
    // A resolved thread says so; with nothing said, the discussion is "(none)".
    thread.resolved = true;
    context = agent_context(g.frame, &it, S("+x\n"));
    CHECK(str_find(context, S("Thread on src/a.c:4 (resolved):\n")) != STR_NPOS);
    d.entry_count = 0, d.thread_count = 0, d.body = S("");
    context = agent_context(g.frame, &it, S("+x\n"));
    CHECK(str_find(context, S("## Description\n\n(none)\n\n## Discussion\n\n(none)\n")) !=
          STR_NPOS);
    d.entry_count = 5, d.thread_count = 1;
    // What is long is cut: a title, a description.
    ByteBuf longer = {0};
    for (usize i = 0; i < KB(20); i++) array_push(&longer, 'x');
    d.title = (Str){(char *)longer.items, 500};
    d.body = (Str){(char *)longer.items, longer.len};
    context = agent_context(g.frame, &it, S("+x\n"));
    usize title_at = str_find(context, S("Title: "));
    CHECK_EQ(str_find_char(str_sub(context, title_at, context.len), '\n'), 7 + 400);
    CHECK(str_find(context, S("x\n(cut here)\n\n## Discussion")) != STR_NPOS);
    CHECK(context.len < KB(18));
    array_free(&longer);
    d.title = S("Add scaling, really"), d.body = S("It multiplies.");

    // A long diff is cut at the end of a line, and the agent told where the rest is.
    ByteBuf big = {0};
    while (big.len < KB(260)) array_append(&big, (const u8 *)"+a line of the diff\n", 20);
    context = agent_context(g.frame, &it, (Str){(char *)big.items, big.len});
    CHECK(context.len < KB(210));
    CHECK(str_find(context, S("+a line of the diff\n\n(The diff is longer")) != STR_NPOS);
    array_free(&big);
    // An issue has no diff.
    it.kind = IT_ISSUE;
    context = agent_context(g.frame, &it, S("+x\n"));
    CHECK(str_starts_with(context, S("# Issue acme/widgets#7\n")));
    CHECK(str_find(context, S("## The diff")) == STR_NPOS);
}

// Both briefs ask for comments that read as a colleague's, and still say how to propose one.
TEST(agent_brief_asks_for_natural_comments) {
    bool locals[] = {true, false};
    for (usize i = 0; i < ARRAY_LEN(locals); i++) {
        Str brief = CS(agent_brief(locals[i]));
        CHECK(str_find(brief, S("experienced colleague")) != STR_NPOS);
        CHECK(str_find(brief, S("plain, natural sentences")) != STR_NPOS);
        CHECK(str_find(brief, S("<rev-comment path=")) != STR_NPOS);
        CHECK(str_find(brief, S("Be brief. Name code as path:line.\n\nWrite comments")) !=
              STR_NPOS);
    }
    CHECK(str_find(CS(agent_brief(true)), S("local repository")) != STR_NPOS);
    CHECK(str_find(CS(agent_brief(false)), S("<rev-summary>")) != STR_NPOS);
}

// A conversation kept on disk comes back with the page; a proposal accepted is a draft of the
// review, and what was accepted or dismissed is remembered.
TEST(agent_accepted_proposal_is_a_draft_of_the_review) {
    app_begin();
    os_make_dir(store_path("agent"));
    Str talk = S("{\"agent\": \"Rev Agent\", \"notes\": ["
                 "{\"kind\": 0, \"text\": \"Review this pull request\"},"
                 "{\"kind\": 1, \"text\": \"<rev-comment path=\\\"src/a.c\\\" line=\\\"4\\\">"
                 "Needs a test.</rev-comment><rev-comment path=\\\"src/a.c\\\" start=\\\"6\\\" "
                 "line=\\\"8\\\">Three lines.</rev-comment>\"},"
                 "{\"kind\": 99, \"text\": \"not a note\"}, 7],"
                 "\"marks\": [{\"id\": 2, \"state\": 9}], \"replies\": \"none\"}");
    CHECK(os_write_file(store_path("agent/acme--gadgets--31.json"), talk));
    Item *it = item_get("acme", "gadgets", 31, IT_PULL);
    Page *p = page_new(PG_ITEM);
    snprintf(p->owner, sizeof p->owner, "acme");
    snprintf(p->repo, sizeof p->repo, "gadgets");
    p->number = 31;
    AgentProposal *list;
    CHECK_EQ(agent_proposals(p, &list), 0); // no panel yet
    agent_toggle(p);
    CHECK(p->agent_open && p->agent != NULL);
    CHECK_EQ(agent_proposals(p, &list), 2);
    CHECK_EQ(list[0].state, AP_OPEN);
    CHECK_EQ(list[1].state, AP_OPEN); // a state that is none is not kept
    usize before = drafts_of(it)->len;
    agent_accept(p, 2);
    Drafts *drafts = drafts_of(it);
    CHECK_EQ(drafts->len, before + 1);
    if (drafts->len) {
        const Draft *d = &drafts->items[drafts->len - 1];
        CHECK_STR(CS(d->path), S("src/a.c"));
        CHECK_EQ(d->line, 8);
        CHECK_EQ(d->start_line, 6);
        CHECK(!d->left);
        CHECK_STR(CS(d->body), S("Three lines."));
    }
    agent_dismiss(p, 1);
    agent_accept(p, 9); // names nothing
    agent_dismiss(p, 0);
    CHECK_EQ(drafts_of(it)->len, before + 1);
    CHECK_EQ(agent_proposals(p, &list), 2);
    CHECK_EQ(list[0].state, AP_DISMISSED);
    CHECK_EQ(list[1].state, AP_ACCEPTED);
    AgentSaid *said;
    CHECK_EQ(agent_said(p, &said), 0);
    page_free(p);
    // Another page of the same pull request finds it all again.
    p = page_new(PG_ITEM);
    snprintf(p->owner, sizeof p->owner, "acme");
    snprintf(p->repo, sizeof p->repo, "gadgets");
    p->number = 31;
    agent_toggle(p);
    CHECK_EQ(agent_proposals(p, &list), 2);
    CHECK_EQ(list[0].state, AP_DISMISSED);
    CHECK_EQ(list[1].state, AP_ACCEPTED);
    CHECK_STR(list[0].body, S("Needs a test."));
    page_free(p);
    draft_remove(it, drafts_of(it)->items[drafts_of(it)->len - 1].id);
}

// The person's text for a proposal is the one accepted, is kept with the conversation, and
// gives way when the agent writes the proposal again.
TEST(agent_edited_proposal_is_what_is_accepted) {
    app_begin();
    os_make_dir(store_path("agent"));
    Str talk =
        S("{\"agent\": \"Rev Agent\", \"notes\": ["
          "{\"kind\": 0, \"text\": \"Review this pull request\"},"
          "{\"kind\": 1, \"text\": \"<rev-comment path=\\\"src/a.c\\\" line=\\\"4\\\">"
          "Needs a test.</rev-comment><rev-comment path=\\\"src/a.c\\\" "
          "line=\\\"8\\\">Two.</rev-comment>\"},"
          "{\"kind\": 1, \"text\": \"<rev-comment id=\\\"2\\\">Two, again.</rev-comment>\"}],"
          "\"marks\": [{\"id\": 2, \"state\": 0, \"body\": \"Mine, of the first.\", "
          "\"rev\": 0}, {\"id\": 1, \"state\": 0, \"body\": 7}]}");
    CHECK(os_write_file(store_path("agent/acme--gadgets--35.json"), talk));
    Item *it = item_get("acme", "gadgets", 35, IT_PULL);
    Page *p = page_new(PG_ITEM);
    snprintf(p->owner, sizeof p->owner, "acme");
    snprintf(p->repo, sizeof p->repo, "gadgets");
    p->number = 35;
    agent_toggle(p);
    AgentProposal *list;
    CHECK_EQ(agent_proposals(p, &list), 2);
    // Written again by the agent after the person's edit: the agent's text shows.
    CHECK_STR(list[1].body, S("Two, again."));
    CHECK(!list[1].edited);
    CHECK(!list[0].edited); // a body that is not text is no edit
    agent_edit(p, 1, S("  Please add a test for the loop.\n"));
    agent_edit(p, 2, S("   ")); // nothing: left as it was
    agent_edit(p, 9, S("x"));   // names nothing
    CHECK_EQ(agent_proposals(p, &list), 2);
    CHECK(list[0].edited);
    CHECK_STR(list[0].body, S("Please add a test for the loop."));
    CHECK_STR(list[1].body, S("Two, again."));
    CHECK_EQ(list[0].state, AP_OPEN);
    usize before = drafts_of(it)->len;
    agent_accept(p, 1);
    Drafts *drafts = drafts_of(it);
    CHECK_EQ(drafts->len, before + 1);
    if (drafts->len)
        CHECK_STR(CS(drafts->items[drafts->len - 1].body), S("Please add a test for the loop."));
    page_free(p);
    // Another page of the same pull request finds the edit, and its state, again.
    p = page_new(PG_ITEM);
    snprintf(p->owner, sizeof p->owner, "acme");
    snprintf(p->repo, sizeof p->repo, "gadgets");
    p->number = 35;
    agent_toggle(p);
    CHECK_EQ(agent_proposals(p, &list), 2);
    CHECK(list[0].edited);
    CHECK_STR(list[0].body, S("Please add a test for the loop."));
    CHECK_EQ(list[0].state, AP_ACCEPTED);
    page_free(p);
    draft_remove(it, drafts_of(it)->items[drafts_of(it)->len - 1].id);
}

// What is said about a proposal, by the person and back by the agent, belongs to the
// proposal: it is what shows under its comment.
TEST(agent_discussion_of_a_proposal_stays_with_it) {
    app_begin();
    os_make_dir(store_path("agent"));
    Str talk = S("{\"agent\": \"Rev Agent\", \"notes\": ["
                 "{\"kind\": 0, \"text\": \"Review this pull request\"},"
                 "{\"kind\": 1, \"text\": \"Read. <rev-comment path=\\\"src/a.c\\\" "
                 "line=\\\"4\\\">One.</rev-comment><rev-comment path=\\\"src/a.c\\\" "
                 "line=\\\"8\\\">Two.</rev-comment>\"},"
                 "{\"kind\": 0, \"text\": \"On proposal 2: Why?\"},"
                 "{\"kind\": 1, \"text\": \"Because of the loop. <rev-comment "
                 "id=\\\"2\\\">Two, again.</rev-comment>\"},"
                 "{\"kind\": 0, \"text\": \"Thanks\"},"
                 "{\"kind\": 1, \"text\": \"You are welcome.\"},"
                 "{\"kind\": 0, \"text\": \"On proposal 9: nothing has this number\"},"
                 "{\"kind\": 1, \"text\": \"There is none.\"},"
                 "{\"kind\": 0, \"text\": \"On proposal 1: And this?\"}]}");
    CHECK(os_write_file(store_path("agent/acme--gadgets--33.json"), talk));
    Page *p = page_new(PG_ITEM);
    snprintf(p->owner, sizeof p->owner, "acme");
    snprintf(p->repo, sizeof p->repo, "gadgets");
    p->number = 33;
    agent_toggle(p);
    AgentProposal *list;
    CHECK_EQ(agent_proposals(p, &list), 2);
    CHECK_STR(list[1].body, S("Two, again."));
    AgentSaid *said;
    u32 n = agent_said(p, &said);
    CHECK_EQ(n, 3);
    if (n == 3) {
        CHECK(said[0].id == 2 && !said[0].agent);
        CHECK_STR(said[0].text, S("Why?"));
        // The agent's words, without the comment it wrote again.
        CHECK(said[1].id == 2 && said[1].agent);
        CHECK_STR(said[1].text, S("Because of the loop."));
        // Asked and not answered: nothing is on its way, so nothing is added.
        CHECK(said[2].id == 1 && !said[2].agent);
        CHECK_STR(said[2].text, S("And this?"));
    }
    page_free(p);
    os_remove_file(store_path("agent/acme--gadgets--33.json"));
}

PROP(agent_prop_any_conversation_file_is_read_without_harm, 300) {
    app_begin();
    static const char *const keys[] = {"agent", "notes", "kind",  "text",
                                       "marks", "id",    "state", "replies"};
    Str text = gen_hostile(p, keys, (u32)ARRAY_LEN(keys));
    os_make_dir(store_path("agent"));
    CHECK(os_write_file(store_path("agent/acme--gadgets--32.json"), text));
    Page *page = page_new(PG_ITEM);
    snprintf(page->owner, sizeof page->owner, "acme");
    snprintf(page->repo, sizeof page->repo, "gadgets");
    page->number = 32;
    agent_toggle(page);
    AgentProposal *list;
    u32 count = agent_proposals(page, &list);
    for (u32 i = 0; i < count; i++) PROP_CHECK(list[i].state <= AP_DISMISSED);
    AgentSaid *said;
    u32 said_count = agent_said(page, &said);
    for (u32 i = 0; i < said_count; i++) PROP_CHECK(said[i].id >= 1 && said[i].id <= count);
    page_free(page);
    os_remove_file(store_path("agent/acme--gadgets--32.json"));
}

TEST(settings_ai_and_agents_are_read_and_written_back) {
    app_begin();
    setenv("REV_TEST_AGENT_KEY", "sk-agent-secret", 1);
    setenv("REV_TEST_MODEL_KEY", "sk-model-secret", 1);
    Str text = S("{\"ai\": {\"provider\": \"anthropic\", \"model\": \"some-model\", "
                 "\"api_key_env\": \"REV_TEST_MODEL_KEY\", \"effort\": \"high\"},\n"
                 " \"agents\": {\"Gemini CLI\": {\"command\": [\"gemini\", \"--acp\"], "
                 "\"env\": {\"KEY\": \"$REV_TEST_AGENT_KEY\", \"PLAIN\": \"1\"}},\n"
                 "  \"Broken\": {\"command\": \"not a list\"}}}");
    CHECK(os_write_file(config_path("settings.json"), text));
    g.toast[0] = 0;
    settings_load();
    CHECK_STR(CS(g.ai.model), S("some-model"));
    CHECK_STR(CS(g.ai.effort), S("high"));
    CHECK(g.ai.api_key && strcmp(g.ai.api_key, "sk-model-secret") == 0);
    CHECK(str_find(CS(g.toast), S("Broken")) != STR_NPOS);
    // The entry that can be started, and Claude Agent, which is always there.
    CHECK_EQ(g.agents.len, 2);
    if (g.agents.len == 2) {
        const AgentDef *d = &g.agents.items[0];
        CHECK_STR(CS(d->name), S("Gemini CLI"));
        CHECK_STR(CS(d->argv[0]), S("gemini"));
        CHECK_STR(CS(d->argv[1]), S("--acp"));
        CHECK(d->argv[2] == NULL);
        // A value that names a variable is taken from the environment.
        bool key = false, plain = false;
        for (u32 i = 0; d->env && d->env[i]; i++) {
            if (strcmp(d->env[i], "KEY=sk-agent-secret") == 0) key = true;
            if (strcmp(d->env[i], "PLAIN=1") == 0) plain = true;
        }
        CHECK(key && plain);
        CHECK_STR(CS(g.agents.items[1].name), S("Claude Agent"));
        CHECK_STR(CS(g.agents.items[1].argv[0]), S("claude-agent-acp"));
    }
    // Written again, the file names the agents as the person did, and no key.
    settings_write_file();
    Str written;
    CHECK(os_read_file(g.frame, config_path("settings.json"), &written));
    CHECK(str_find(written, S("\"Gemini CLI\"")) != STR_NPOS);
    CHECK(str_find(written, S("$REV_TEST_AGENT_KEY")) != STR_NPOS);
    CHECK(str_find(written, S("\"model\": \"some-model\"")) != STR_NPOS);
    CHECK(str_find(written, S("sk-agent-secret")) == STR_NPOS);
    CHECK(str_find(written, S("sk-model-secret")) == STR_NPOS);
    // An entry named Claude Agent takes the place of the one built in.
    CHECK(os_write_file(config_path("settings.json"),
                        S("{\"agents\": {\"Claude Agent\": {\"command\": [\"my-claude\"]}}}")));
    settings_load();
    CHECK_EQ(g.agents.len, 1);
    if (g.agents.len) CHECK_STR(CS(g.agents.items[0].argv[0]), S("my-claude"));
    os_remove_file(config_path("settings.json"));
    settings_load();
    CHECK_EQ(g.agents.len, 1);
    CHECK_STR(CS(g.ai.model), S("claude-fable-5-2"));
    unsetenv("REV_TEST_AGENT_KEY");
    unsetenv("REV_TEST_MODEL_KEY");
}

// "mcp" names servers as "agents" names agents: a command, an environment whose secrets come
// from Rev's own, and the tools Rev Agent may call. Written back as it was, without a secret.
TEST(settings_mcp_servers_are_read_and_written_back) {
    app_begin();
    setenv("REV_TEST_MCP_KEY", "lin-secret", 1);
    Str text = S("{\"mcp\": {\"linear\": {\"command\": [\"npx\", \"-y\", \"linear-mcp\"], "
                 "\"env\": {\"LINEAR_API_KEY\": \"$REV_TEST_MCP_KEY\"}, "
                 "\"tools\": [\"get_issue\", \"search_issues\"]},\n"
                 " \"db\": {\"command\": [\"db-mcp\"]},\n"
                 " \"odd\": {\"command\": [\"x\"], \"tools\": \"get_issue\"},\n"
                 " \"broken\": {\"command\": []}}}");
    CHECK(os_write_file(config_path("settings.json"), text));
    g.toast[0] = 0;
    settings_load();
    CHECK(str_find(CS(g.toast), S("broken")) != STR_NPOS);
    CHECK_EQ(g.mcp.len, 3);
    if (g.mcp.len == 3) {
        const McpDef *d = &g.mcp.items[0];
        CHECK_STR(CS(d->name), S("linear"));
        CHECK_STR(CS(d->argv[2]), S("linear-mcp"));
        CHECK(d->argv[3] == NULL);
        CHECK(d->env[0] && strcmp(d->env[0], "LINEAR_API_KEY=lin-secret") == 0);
        CHECK(d->tools && d->tools[0] && d->tools[1] && !d->tools[2]);
        if (d->tools) CHECK_STR(CS(d->tools[1]), S("search_issues"));
        // Without a list of tools, none of them is offered.
        CHECK(g.mcp.items[1].tools == NULL);
        CHECK(g.mcp.items[2].tools == NULL);
    }
    settings_write_file();
    Str written;
    CHECK(os_read_file(g.frame, config_path("settings.json"), &written));
    CHECK(str_find(written, S("\"linear-mcp\"")) != STR_NPOS);
    CHECK(str_find(written, S("$REV_TEST_MCP_KEY")) != STR_NPOS);
    CHECK(str_find(written, S("lin-secret")) == STR_NPOS);
    os_remove_file(config_path("settings.json"));
    settings_load();
    CHECK_EQ(g.mcp.len, 0);
    unsetenv("REV_TEST_MCP_KEY");
}

// Any "mcp" is read without harm: each server kept can be started (a command whose program has
// a name), its environment is of NAME=value lines, and there are at most 16.
PROP(settings_prop_any_mcp_is_read_without_harm, 300) {
    app_begin();
    static const char *const keys[] = {"mcp", "command", "env", "tools", "linear", "x"};
    Str inner = gen_hostile(p, keys, (u32)ARRAY_LEN(keys));
    Str text = prop_bool(p) ? inner : str_fmt(g.frame, "{\"mcp\": %.*s}", STR_ARG(inner));
    prop_note(p, "settings.json: %.*s", STR_ARG(text));
    PROP_CHECK(os_write_file(config_path("settings.json"), text));
    settings_load();
    PROP_CHECK(g.mcp.len <= 16);
    for (usize i = 0; i < g.mcp.len; i++) {
        const McpDef *d = &g.mcp.items[i];
        PROP_CHECK(d->name[0] && d->argv && d->argv[0] && d->argv[0][0]);
        for (char **e = d->env; e && *e; e++) PROP_CHECK(strchr(*e, '=') != NULL);
        for (char **t = d->tools; t && *t; t++) PROP_CHECK(*t != NULL);
    }
    os_remove_file(config_path("settings.json"));
    settings_load();
}

// --- images.c --------------------------------------------------------------------------------

TEST(images_avatar_url_by_host) {
    app_begin();
    CHECK_STR(avatar_url(g.frame, S("https://api.github.com"), S("octocat"), 96),
              S("https://avatars.githubusercontent.com/octocat?s=96"));
    // A bot's avatar is its account's.
    CHECK_STR(avatar_url(g.frame, S("https://api.github.com/"), S("coderabbitai[bot]"), 64),
              S("https://avatars.githubusercontent.com/coderabbitai?s=64"));
    CHECK_STR(avatar_url(g.frame, S("https://git.example.com/api/v3"), S("ada"), 96),
              S("https://git.example.com/ada.png?size=96"));
    CHECK_STR(avatar_url(g.frame, S("http://127.0.0.1:8765"), S("grace"), 96),
              S("http://127.0.0.1:8765/grace.png?size=96"));
    // Not a login: a name with a space, a path, nothing.
    CHECK_EQ(avatar_url(g.frame, S("https://api.github.com"), S("Ada Lovelace"), 96).len, 0);
    CHECK_EQ(avatar_url(g.frame, S("https://api.github.com"), S("../x"), 96).len, 0);
    CHECK_EQ(avatar_url(g.frame, S("https://api.github.com"), S("a/b"), 96).len, 0);
    CHECK_EQ(avatar_url(g.frame, S("https://api.github.com"), S(""), 96).len, 0);
    // The letters of a login, at the ends of their ranges, and nothing next to them.
    const char *ok[] = {"a", "z", "A", "Z", "0", "9", "-", "_", ".", "aZ09-_."};
    for (usize i = 0; i < ARRAY_LEN(ok); i++)
        CHECK(avatar_url(g.frame, S("https://api.github.com"), CS(ok[i]), 96).len > 0);
    const char *bad[] = {"`", "{", "@", "[", "/", ":", "~", "a b", "\xc3\xa8"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++)
        CHECK_EQ(avatar_url(g.frame, S("https://api.github.com"), CS(bad[i]), 96).len, 0);
    char login[101];
    memset(login, 'x', sizeof login);
    CHECK(avatar_url(g.frame, S("https://api.github.com"), (Str){login, 100}, 96).len > 0);
    CHECK_EQ(avatar_url(g.frame, S("https://api.github.com"), (Str){login, 101}, 96).len, 0);
}

TEST(images_shrink_averages_what_it_joins) {
    // Four pixels in a row, made two: each the average of a pair, rounded.
    u8 *rgba = malloc(4 * 1 * 4);
    ASSERT(rgba);
    const u8 v[4] = {0, 101, 200, 251};
    for (int i = 0; i < 4; i++) memset(rgba + i * 4, v[i], 4);
    int w = 4, h = 1;
    rgba = image_shrink(rgba, &w, &h, 2);
    CHECK_EQ(w, 2);
    CHECK_EQ(h, 1);
    CHECK_EQ(rgba[0], 51);  // (0 + 101) / 2, rounded
    CHECK_EQ(rgba[4], 226); // (200 + 251) / 2, rounded
    free(rgba);
    // A column of three made one: the three together.
    rgba = malloc(1 * 3 * 4);
    ASSERT(rgba);
    for (int i = 0; i < 3; i++) memset(rgba + i * 4, (u8)(i * 30), 4);
    w = 1, h = 3;
    rgba = image_shrink(rgba, &w, &h, 1);
    CHECK_EQ(w, 1);
    CHECK_EQ(h, 1);
    CHECK_EQ(rgba[3], 30);
    free(rgba);
    // A square of four made one, each pixel of a channel of its own.
    rgba = calloc(2 * 2 * 4, 1);
    ASSERT(rgba);
    rgba[0] = 40, rgba[4 + 1] = 80, rgba[8 + 2] = 120, rgba[12 + 3] = 200;
    w = 2, h = 2;
    rgba = image_shrink(rgba, &w, &h, 1);
    CHECK_EQ(rgba[0], 10);
    CHECK_EQ(rgba[1], 20);
    CHECK_EQ(rgba[2], 30);
    CHECK_EQ(rgba[3], 50);
    free(rgba);
}

TEST(images_only_https_and_this_machine) {
    char saved[sizeof g.api_base];
    memcpy(saved, g.api_base, sizeof saved);
    // With the real service, nothing on this machine is asked for a picture.
    snprintf(g.api_base, sizeof g.api_base, "https://api.github.com");
    CHECK(image_url_allowed(S("https://example.com/a.png")));
    CHECK(!image_url_allowed(S("http://127.0.0.1:8765/a.png")));
    CHECK(!image_url_allowed(S("http://localhost/a.png")));
    // With the stand-in of the tests, which is on this machine, it is.
    snprintf(g.api_base, sizeof g.api_base, "http://127.0.0.1:8765");
    CHECK(image_url_allowed(S("http://127.0.0.1:8765/a.png")));
    CHECK(image_url_allowed(S("http://localhost/a.png")));
    CHECK(!image_url_allowed(S("http://example.com/a.png")));
    CHECK(!image_url_allowed(S("file:///etc/passwd")));
    CHECK(!image_url_allowed(S("data:image/png;base64,AAAA")));
    CHECK(!image_url_allowed(S("/relative.png")));
    CHECK(!image_url_allowed(S("https://example.com/a b.png")));
    CHECK(!image_url_allowed(S("https://example.com/a\n.png")));
    CHECK(!image_url_allowed(S("")));
    CHECK(!image_url_allowed(S("https://example.com/a\x7f.png")));
    CHECK(!image_url_allowed(S("https://example.com/a\t.png")));
    CHECK(image_url_allowed(S("https://example.com/~a\xc3\xa8.png")));
    // Up to what a job can hold.
    char long_url[2100];
    memset(long_url, 'a', sizeof long_url);
    memcpy(long_url, "https://e.com/", 14);
    CHECK(image_url_allowed((Str){long_url, 2047}));
    CHECK(!image_url_allowed((Str){long_url, 2048}));
    memcpy(g.api_base, saved, sizeof saved);
}

TEST(images_redirects_are_followed_to_full_addresses) {
    app_begin();
    CHECK_STR(image_redirect(g.frame, S("https://a.com/x"), S("https://b.com/y")),
              S("https://b.com/y"));
    CHECK_STR(image_redirect(g.frame, S("https://a.com:444/x/y?q"), S("/z.png")),
              S("https://a.com:444/z.png"));
    CHECK_STR(image_redirect(g.frame, S("https://a.com"), S("/z")), S("https://a.com/z"));
    CHECK_EQ(image_redirect(g.frame, S("https://a.com/x"), S("//evil.com/z")).len, 0);
    CHECK_EQ(image_redirect(g.frame, S("https://a.com/x"), S("z.png")).len, 0);
    CHECK_EQ(image_redirect(g.frame, S("https://a.com/x"), S("")).len, 0);
}

TEST(images_round_clears_the_corners) {
    int w = 10, h = 10;
    u8 *px4 = malloc((usize)w * (usize)h * 4);
    ASSERT(px4);
    memset(px4, 255, (usize)w * (usize)h * 4);
    image_round(px4, w, h);
    CHECK_EQ(px4[3], 0);                      // a corner
    CHECK_EQ(px4[(5 * 10 + 5) * 4 + 3], 255); // the middle
    // Premultiplied: no color is left where there is no coverage.
    CHECK_EQ(px4[0], 0);
    free(px4);
    // Wider than tall: the circle is as wide as the height, in the middle.
    w = 10, h = 8;
    px4 = malloc((usize)w * (usize)h * 4);
    ASSERT(px4);
    memset(px4, 200, (usize)w * (usize)h * 4);
    image_round(px4, w, h);
#define PX(x, y, c) px4[((y) * w + (x)) * 4 + (c)]
    for (int c = 0; c < 4; c++) {
        CHECK_EQ(PX(0, 4, c), 0);
        CHECK_EQ(PX(9, 4, c), 0);
        CHECK_EQ(PX(5, 0, c), PX(4, 7, c)); // top and bottom alike
        CHECK_EQ(PX(1, 3, c), PX(8, 4, c)); // left and right alike
        CHECK(PX(1, 4, c) > 180 && PX(1, 4, c) < 200);
        CHECK_EQ(PX(5, 4, c), 200);
    }
#undef PX
    free(px4);
}

PROP(images_prop_shrink_fits_and_keeps_a_plain_color, 200) {
    int w = (int)prop_range_u32(p, 1, 300), h = (int)prop_range_u32(p, 1, 300);
    int side = (int)prop_range_u32(p, 1, 128);
    u8 color[4] = {(u8)prop_u32(p, 255), (u8)prop_u32(p, 255), (u8)prop_u32(p, 255), 0};
    color[3] = (u8)MAX(MAX(color[0], color[1]), MAX(color[2], (u8)prop_u32(p, 255)));
    u8 *rgba = malloc((usize)w * (usize)h * 4);
    ASSERT(rgba);
    for (int i = 0; i < w * h; i++) memcpy(rgba + i * 4, color, 4);
    int nw = w, nh = h;
    rgba = image_shrink(rgba, &nw, &nh, side);
    prop_note(p, "%dx%d to %d: %dx%d", w, h, side, nw, nh);
    PROP_CHECK(nw >= 1 && nh >= 1);
    PROP_CHECK(nw <= MAX(side, 1) || (w <= side && h <= side));
    PROP_CHECK(nw <= w && nh <= h);
    if (w <= side && h <= side)
        PROP_CHECK(nw == w && nh == h);
    else
        PROP_CHECK_EQ(MAX(nw, nh), side); // as large as allowed
    for (int i = 0; i < nw * nh; i++) PROP_CHECK(memcmp(rgba + i * 4, color, 4) == 0);
    free(rgba);
}

PROP(images_prop_any_address_is_judged_without_harm, 500) {
    app_begin();
    Str url = prop_bytes(p, 300), loc = prop_bytes(p, 300);
    if (prop_bool(p)) url = str_concat(prop_arena(p), S("https://"), url);
    (void)image_url_allowed(url);
    Str to = image_redirect(prop_arena(p), url, loc);
    PROP_CHECK(!to.len || str_starts_with(to, S("http")));
    (void)avatar_url(g.frame, url, loc, 96);
}

TEST(images_asset_id_is_found_in_either_address) {
    CHECK_STR(image_asset_id(S("https://github.com/user-attachments/assets/"
                               "7387a75a-4193-4150-a2d1-1c29c493db1f")),
              S("7387a75a-4193-4150-a2d1-1c29c493db1f"));
    CHECK_STR(image_asset_id(S("https://private-user-images.githubusercontent.com/961448/"
                               "740967821-7387A75A-4193-4150-a2d1-1c29c493db1f.png?jwt=e")),
              S("7387A75A-4193-4150-a2d1-1c29c493db1f"));
    // Not in the query, not part of a longer run, not short of a digit.
    CHECK_EQ(image_asset_id(S("https://a.com/x?id=7387a75a-4193-4150-a2d1-1c29c493db1f")).len, 0);
    CHECK_EQ(image_asset_id(S("https://a.com/07387a75a-4193-4150-a2d1-1c29c493db1f")).len, 0);
    CHECK_EQ(image_asset_id(S("https://a.com/7387a75a-4193-4150-a2d1-1c29c493db1f0")).len, 0);
    CHECK_EQ(image_asset_id(S("https://a.com/7387a75a-4193-4150-a2d1-1c29c493db1")).len, 0);
    CHECK_EQ(image_asset_id(S("https://a.com/7387a75a-4193-4150-a2d1x1c29c493db1f")).len, 0);
    CHECK_EQ(image_asset_id(S("https://a.com/x.png")).len, 0);
}

TEST(gh_signed_images_are_read_from_the_rendered_html) {
    app_begin();
    Str answer =
        S("{\"data\":{\"repository\":{\"issueOrPullRequest\":{\"bodyHTML\":\"<p><a href=\\\""
          "https://private-user-images.githubusercontent.com/1/2-7387a75a-4193-4150-a2d1-"
          "1c29c493db1f.png?jwt=abc&amp;v=1\\\"><img src=\\\"https://private-user-images."
          "githubusercontent.com/1/2-7387a75a-4193-4150-a2d1-1c29c493db1f.png?jwt=abc&amp;v=1\\\""
          "></a> <a href=\\\"https://example.com/page?jwt=x\\\">no id</a> <img src=\\\"https://"
          "camo.example.com/2656b876-e7fa-4bdc-92f4-ec94b848f8e5\\\"></p>\",\"comments\":{\"nodes"
          "\":[{\"bodyHTML\":\"<img src='https://p.example.com/2656b876-e7fa-4bdc-92f4-"
          "ec94b848f8e5.png?jwt=z'>\"}]}}}}}");
    Str urls = gh_signed_images(g.frame, answer);
    // The address of another host, with an id and a signature, is not one GitHub signed.
    CHECK_STR(urls, S("[\"https://private-user-images.githubusercontent.com/1/2-7387a75a-4193-"
                      "4150-a2d1-1c29c493db1f.png?jwt=abc&v=1\"]"));
    CHECK_STR(gh_signed_images(g.frame, S("not json")), S("[]"));
    CHECK_STR(gh_signed_images(g.frame, S("{\"errors\":[{\"message\":\"x\"}]}")), S("[]"));
}

// The item in the system's menu bar: the count of the inbox, a row for each of its first
// items in the inbox's order, and nothing at all when the setting is off.
// The icon of the menu bar is the logo's strokes and nothing around them.
TEST(logo_glyph_is_the_strokes_alone) {
    enum { N = 36 };
    u8 px[N * N * 4];
    logo_glyph(N, px);
#define ALPHA(x, y) px[((y) * N + (x)) * 4 + 3]
    CHECK(ALPHA(28, 18) > 200); // the stem
    CHECK(ALPHA(4, 8) > 100);   // where the upper branch starts
    CHECK(ALPHA(4, 27) > 100);  // and the lower one
    CHECK_EQ(ALPHA(0, 0), 0);   // no tile behind them
    CHECK_EQ(ALPHA(N - 1, N - 1), 0);
    CHECK_EQ(ALPHA(4, 18), 0); // nor anything between the branches
    for (int i = 0; i < N * N; i++) CHECK_EQ(px[i * 4] + px[i * 4 + 1] + px[i * 4 + 2], 0);
#undef ALPHA
}

TEST(menus_status_rows_say_what_the_inbox_holds) {
    app_begin();
    Settings was = g.settings;
    bool connected = g.connected;
    settings_load(); // the groups an item is counted in
    // Only the items of this test are in the inbox while it runs.
    usize before = g.items.len;
    bool *in_inbox = arena_alloc_n(g.frame, bool, before + 1);
    for (usize i = 0; i < before; i++) {
        in_inbox[i] = g.items.items[i]->in_inbox;
        g.items.items[i]->in_inbox = false;
    }
    for (u32 i = 0; i < MAX_GROUPS; i++) g.settings.groups[i].count = true;
    g.settings.menu_bar_icon = true;
    g.connected = true;

    StatusRow rows[STATUS_ROWS_MAX];
    const char *title;
    u32 n = menus_status_rows(rows, STATUS_ROWS_MAX, &title);
    CHECK_STR(CS(title), S(""));
    CHECK_EQ(n, 6);
    CHECK_STR(CS(rows[0].action), S("status-open"));
    CHECK(rows[0].front);
    CHECK_STR(CS(rows[1].action), S("status-refresh"));
    CHECK(!rows[1].front);
    CHECK(rows[2].label == NULL);
    CHECK_STR(CS(rows[3].label), S("The inbox is empty"));
    CHECK(rows[3].action == NULL);
    CHECK_STR(CS(rows[5].action), S("quit"));

    Item *items[10];
    for (u32 i = 0; i < 10; i++) {
        items[i] = item_get("menubar", "tray", 100 + i, IT_PULL);
        items[i]->in_inbox = true;
        items[i]->later = false;
        items[i]->notif_time = 1000 + i; // the last is the newest, and comes first
        snprintf(items[i]->title, sizeof items[i]->title, "Change %u", i);
    }
    items[9]->later = true; // put away: neither counted nor listed
    // Longer than a row: cut at a character, never inside one.
    snprintf(items[8]->title, sizeof items[8]->title, "%s",
             "0123456789012345678901234567890123456789012345678901234567\xc3\xa8\xc3\xa8z");
    n = menus_status_rows(rows, STATUS_ROWS_MAX, &title);
    CHECK_STR(CS(title), S("9"));
    CHECK_EQ(n, 3 + 8 + 1 + 2);
    CHECK_STR(CS(rows[3].label),
              S("0123456789012345678901234567890123456789012345678901234567\xc3\xa8\xe2\x80\xa6"
                " \xe2\x80\x94 tray #108"));
    CHECK_STR(CS(rows[3].action), S("status-item menubar/tray#108"));
    CHECK(rows[3].front);
    CHECK_STR(CS(rows[4].label), S("Change 7 \xe2\x80\x94 tray #107"));
    CHECK_STR(CS(rows[10].action), S("status-item menubar/tray#101"));
    CHECK_STR(CS(rows[11].label), S("and 1 more"));
    CHECK(rows[11].action == NULL);
    CHECK(rows[12].label == NULL);
    CHECK_STR(CS(rows[13].action), S("quit"));

    // Not connected: the window and Quit, and no count.
    g.connected = false;
    n = menus_status_rows(rows, STATUS_ROWS_MAX, &title);
    CHECK_EQ(n, 3);
    CHECK_STR(CS(title), S(""));
    g.connected = true;
    g.settings.menu_bar_icon = false;
    CHECK_EQ(menus_status_rows(rows, STATUS_ROWS_MAX, &title), 0);

    for (u32 i = 0; i < 10; i++) items[i]->in_inbox = false;
    for (usize i = 0; i < before; i++) g.items.items[i]->in_inbox = in_inbox[i];
    g.settings = was;
    g.connected = connected;
}

static StateRef state_ref(const char *owner, const char *repo, u32 number) {
    StateRef r = {.number = number};
    snprintf(r.owner, sizeof r.owner, "%s", owner);
    snprintf(r.repo, sizeof r.repo, "%s", repo);
    return r;
}

// The states of the inbox's items are asked in one request, each under a name of its own, and
// a name that could not be GitHub's never reaches the text of the query.
TEST(gh_states_are_asked_in_one_request) {
    app_begin();
    StateRef refs[] = {state_ref("acme", "widgets", 7), state_ref("a\"){x}", "widgets", 1),
                       state_ref("my-org", "dot.name_x", 12), state_ref("acme", "", 3),
                       state_ref("acme", "widgets", 0)};
    Str body = gh_states_request(g.frame, refs, ARRAY_LEN(refs));
    JsonValue *v = json_parse(g.frame, body, NULL);
    Str query = json_str(json_get(v, "query"), S(""));
    CHECK_STR(query,
              S("query{i0:repository(owner:\"acme\",name:\"widgets\"){item:issueOrPullRequest("
                "number:7){...on PullRequest{pull:state isDraft}...on Issue{issue:state}}}"
                "i2:repository(owner:\"my-org\",name:\"dot.name_x\"){item:issueOrPullRequest("
                "number:12){...on PullRequest{pull:state isDraft}...on Issue{issue:state}}}}"));
    CHECK_STR(
        json_str(json_get(json_parse(g.frame, gh_states_request(g.frame, refs, 0), NULL), "query"),
                 S("")),
        S("query{}"));
}

TEST(gh_states_are_read_for_each_item_told_of) {
    app_begin();
    StateRef refs[6];
    for (u32 i = 0; i < ARRAY_LEN(refs); i++) refs[i] = state_ref("acme", "widgets", i + 1);
    Str answer = S("{\"data\":{\"i0\":{\"item\":{\"pull\":\"MERGED\",\"isDraft\":false}},"
                   "\"i1\":{\"item\":{\"pull\":\"OPEN\",\"isDraft\":true}},"
                   "\"i2\":{\"item\":{\"issue\":\"CLOSED\"}},"
                   "\"i3\":{\"item\":null},"
                   "\"i4\":{\"item\":{\"pull\":\"OPEN\",\"isDraft\":false}},"
                   "\"i5\":{\"item\":{\"pull\":\"SOMETHING\"}}},"
                   "\"errors\":[{\"message\":\"Could not resolve\"}]}");
    gh_states_parse(g.frame, answer, refs, ARRAY_LEN(refs));
    CHECK(refs[0].known && refs[0].state == ST_MERGED);
    CHECK(refs[1].known && refs[1].state == ST_DRAFT);
    CHECK(refs[2].known && refs[2].state == ST_CLOSED);
    CHECK(!refs[3].known);
    CHECK(refs[4].known && refs[4].state == ST_OPEN);
    CHECK(!refs[5].known);
    // Only the items asked for are written.
    StateRef one = state_ref("acme", "widgets", 1);
    gh_states_parse(g.frame, answer, &one, 0);
    CHECK(!one.known);
}

PROP(gh_prop_any_answer_gives_states_without_harm, 300) {
    app_begin();
    static const char *const k_keys[] = {"data", "i0",    "i1",      "i2",    "item",
                                         "pull", "issue", "isDraft", "errors"};
    Str answer = prop_bool(p) ? prop_bytes(p, 300) : gen_hostile(p, k_keys, ARRAY_LEN(k_keys));
    StateRef refs[3];
    for (u32 i = 0; i < ARRAY_LEN(refs); i++) refs[i] = state_ref("acme", "widgets", i + 1);
    gh_states_parse(prop_arena(p), answer, refs, ARRAY_LEN(refs));
    for (u32 i = 0; i < ARRAY_LEN(refs); i++) {
        PROP_CHECK(refs[i].state <= ST_CLOSED);
        PROP_CHECK(refs[i].known || refs[i].state == ST_OPEN);
        PROP_CHECK(refs[i].number == i + 1);
    }
}

TEST(gh_checks_are_read_from_the_pages_of_a_commit) {
    app_begin();
    Str pages =
        S("[{\"check_runs\":["
          "{\"id\":1,\"name\":\"build\",\"status\":\"completed\",\"conclusion\":\"success\","
          "\"started_at\":\"2026-01-31T12:00:00Z\",\"completed_at\":\"2026-01-31T12:01:05Z\","
          "\"html_url\":\"https://example.com/1\",\"app\":{\"slug\":\"github-actions\"}},"
          "{\"id\":2,\"name\":\"lint\",\"status\":\"in_progress\",\"conclusion\":null,"
          "\"started_at\":\"2026-01-31T12:00:00Z\",\"app\":{\"slug\":\"linter\"}},"
          "{\"id\":3,\"status\":\"completed\",\"conclusion\":\"success\"},"
          "{\"name\":\"no id\",\"status\":\"queued\",\"app\":{\"slug\":\"github-actions\"}}]},"
          "{\"check_runs\":[{\"id\":5,\"name\":\"test\",\"status\":\"completed\","
          "\"conclusion\":\"failure\",\"app\":{\"slug\":\"github-actions\"}},"
          "{\"id\":6,\"name\":\"docs\",\"status\":\"completed\",\"conclusion\":\"skipped\"}]},"
          "{\"check_runs\":7}, 8]");
    CheckSet *set = gh_parse_checks(pages, S("abc123"));
    CHECK(set != NULL);
    CHECK_STR(set->head, S("abc123"));
    // Those without a name or an id are left out.
    CHECK_EQ(set->count, 4);
    const Check *c = set->checks;
    CHECK_STR(c[0].name, S("build"));
    CHECK_STR(c[0].url, S("https://example.com/1"));
    CHECK(c[0].id == 1 && c[0].state == CK_PASSED && c[0].has_log);
    CHECK_EQ(c[0].completed - c[0].started, 65);
    CHECK(c[1].id == 2 && c[1].state == CK_PENDING && !c[1].has_log);
    CHECK(c[1].started && !c[1].completed);
    CHECK(c[2].id == 5 && c[2].state == CK_FAILED && c[2].has_log);
    CHECK(c[3].id == 6 && c[3].state == CK_SKIPPED && !c[3].has_log);
    check_set_free(set);

    set = gh_parse_checks(S("[]"), S("abc123"));
    CHECK(set != NULL && set->count == 0);
    check_set_free(set);
    CHECK(gh_parse_checks(S("{\"check_runs\":[]}"), S("abc123")) == NULL);
    CHECK(gh_parse_checks(S("not json"), S("abc123")) == NULL);
}

PROP(gh_prop_any_answer_gives_checks_without_harm, 300) {
    app_begin();
    static const char *const k_keys[] = {"check_runs", "id",         "name",         "status",
                                         "conclusion", "started_at", "completed_at", "html_url",
                                         "app",        "slug"};
    Str pages = prop_bool(p) ? prop_bytes(p, 300) : gen_hostile(p, k_keys, ARRAY_LEN(k_keys));
    CheckSet *set = gh_parse_checks(pages, S("abc123"));
    if (!set) return;
    for (u32 i = 0; i < set->count; i++) {
        PROP_CHECK(set->checks[i].name.len > 0);
        PROP_CHECK(set->checks[i].state <= CK_SKIPPED);
        PROP_CHECK(set->checks[i].id != 0);
    }
    check_set_free(set);
}

static Check a_check(u8 state) {
    return (Check){.name = S("build"), .id = 1, .state = state};
}

TEST(checks_are_asked_again_soon_while_one_runs) {
    app_begin();
    Check running[] = {a_check(CK_PENDING), a_check(CK_PASSED)};
    Check ended[] = {a_check(CK_PASSED), a_check(CK_FAILED), a_check(CK_SKIPPED)};
    ItemData d = {.head_sha = S("abc123"), .state = ST_OPEN, .fetched = 1000};
    Item it = {.kind = IT_PULL, .d = &d};
    // Without checks, or with all of them ended: now and then, for one that starts later.
    CHECK(!item_checks_pending(&it));
    CHECK_EQ(item_checks_due(&it), 1060);
    d.checks = ended, d.check_count = ARRAY_LEN(ended);
    CHECK_EQ(item_checks_due(&it), 1060);
    d.checks = running, d.check_count = ARRAY_LEN(running);
    CHECK(item_checks_pending(&it));
    CHECK_EQ(item_checks_due(&it), 1010);
    // From when they were last asked for, by themselves or with the item.
    it.checks_asked = 1500;
    CHECK_EQ(item_checks_due(&it), 1510);
    it.checks_asked = 500;
    CHECK_EQ(item_checks_due(&it), 1010);
    // The checks asked for by themselves are the last word.
    CheckSet set = {.head = S("abc123"), .checks = ended, .count = ARRAY_LEN(ended)};
    it.checks = &set;
    u32 n;
    CHECK(item_checks(&it, &n) == ended && n == ARRAY_LEN(ended));
    CHECK(!item_checks_pending(&it));
    CHECK_EQ(item_checks_due(&it), 1060);
    it.checks = NULL;
    CHECK(item_checks(&it, &n) == running && n == ARRAY_LEN(running));
    // Nothing to ask: a pull request that is merged or closed, an issue, no head, no data.
    d.state = ST_MERGED;
    CHECK_EQ(item_checks_due(&it), 0);
    d.state = ST_CLOSED;
    CHECK_EQ(item_checks_due(&it), 0);
    d.state = ST_DRAFT;
    CHECK_EQ(item_checks_due(&it), 1010);
    it.kind = IT_ISSUE;
    CHECK_EQ(item_checks_due(&it), 0);
    it.kind = IT_PULL;
    d.head_sha = S("");
    CHECK_EQ(item_checks_due(&it), 0);
    it.d = NULL;
    CHECK_EQ(item_checks_due(&it), 0);
    CHECK(item_checks(&it, &n) == NULL && n == 0);
}

PROP(gh_prop_any_answer_gives_signed_images_without_harm, 300) {
    app_begin();
    Str answer = prop_bytes(p, 400);
    if (prop_bool(p))
        answer =
            str_fmt(prop_arena(p), "{\"a\":[\"%.*s\"]}",
                    STR_ARG(prop_from(p, S("https://jwt=&amp;<>'\"-0123456789abcdef/?. "), 200)));
    Str urls = gh_signed_images(prop_arena(p), answer);
    JsonValue *v = json_parse(prop_arena(p), urls, NULL);
    PROP_CHECK(v && v->type == JSON_ARRAY && v->item_count <= 200);
    for (u32 i = 0; v && i < v->item_count; i++) {
        PROP_CHECK(v->items[i]->type == JSON_STRING);
        PROP_CHECK(str_find(v->items[i]->string, S("jwt=")) != STR_NPOS);
        PROP_CHECK(image_asset_id(v->items[i]->string).len == 36);
    }
}

// --- the history the launcher searches ---------------------------------------------------------

static HistoryHit hit_of(const char *title, const char *author, const char *branch, u32 number) {
    HistoryHit h = {.number = number, .kind = IT_PULL};
    snprintf(h.owner, sizeof h.owner, "acme");
    snprintf(h.repo, sizeof h.repo, "widgets");
    snprintf(h.title, sizeof h.title, "%s", title);
    snprintf(h.author, sizeof h.author, "%s", author);
    snprintf(h.branch, sizeof h.branch, "%s", branch);
    snprintf(h.labels, sizeof h.labels, "enhancement");
    return h;
}

TEST(history_match_takes_every_word_from_anywhere) {
    HistoryHit h = hit_of("Own the widget's name and add scaling", "grace", "feature/scale", 7);
    i32 s, t;
    CHECK(history_match(&h, S("scaling"), &s));
    CHECK(history_match(&h, S("SCALING widget"), &s));
    CHECK(history_match(&h, S("grace"), &s));
    CHECK(history_match(&h, S("@grace scal"), &s));
    CHECK(history_match(&h, S("feature/scale"), &s));
    CHECK(history_match(&h, S("enhancement"), &s));
    CHECK(history_match(&h, S("acme/widgets"), &s));
    CHECK(history_match(&h, S("#7"), &s));
    CHECK(history_match(&h, S("7"), &s));
    // Every word has to be found: one that is nowhere leaves the item out.
    CHECK(!history_match(&h, S("scaling linus"), &s));
    CHECK(!history_match(&h, S("#8"), &s));
    CHECK(!history_match(&h, S("@race"), &s));
    CHECK(!history_match(&h, S(""), &s));
    CHECK(!history_match(&h, S("   "), &s));
    // The start of a word of the title counts more than its middle, the number most.
    CHECK(history_match(&h, S("scal"), &s) && history_match(&h, S("caling"), &t) && s > t);
    CHECK(history_match(&h, S("#7"), &s) && history_match(&h, S("grace"), &t) && s > t);
    // Letters of the title in order, as the launcher matches the rest.
    CHECK(history_match(&h, S("wdgtnm"), &s));
    CHECK(s < 1000);
}

PROP(history_prop_any_word_of_the_title_finds_it, 300) {
    char title[120];
    Str t = prop_utf8(p, 100);
    copy_str(title, sizeof title, t);
    HistoryHit h = hit_of(title, "ada", "main", prop_u32(p, 99999) + 1);
    Str q = prop_utf8(p, 30);
    i32 s;
    history_match(&h, q, &s); // anything is read without harm
    // A piece of the title without spaces is found.
    Str all = CS(h.title);
    if (all.len) {
        usize a = prop_u32(p, (u32)all.len - 1), b = a + 1 + prop_u32(p, (u32)(all.len - a - 1));
        Str piece = str_sub(all, a, b);
        bool plain = utf8_valid_prefix(piece) == piece.len;
        // A word: no blank in it, nor a # or an @ that would make it a number or an author.
        for (usize i = 0; i < piece.len; i++)
            plain &= (u8)piece.ptr[i] > ' ' && piece.ptr[i] != '#' && piece.ptr[i] != '@';
        if (plain) PROP_CHECK(history_match(&h, piece, &s));
    }
}

static void history_wait(void) {
    u64 start = os_now_ns();
    while (history_searching() && os_now_ns() - start < 10000000000ull) {
        pool_run_main(g.pool);
        usleep(1000);
    }
}

TEST(history_reads_the_items_kept_in_the_cache) {
    app_begin();
    if (!g.pool) g.pool = pool_new(1);
    snprintf(g.login, sizeof g.login, "tester");
    os_make_dir(store_path("cache"));
    os_write_file(store_path("cache/acme_widgets_7.json"),
                  S("{\"issue\":{\"number\":7,\"title\":\"Add scaling to the widget\",\"state\":"
                    "\"closed\",\"user\":{\"login\":\"grace\"},\"html_url\":"
                    "\"https://github.com/acme/widgets/pull/7\",\"updated_at\":"
                    "\"2026-11-02T10:00:00Z\"},\"pull\":{\"merged\":true,\"head\":{\"ref\":"
                    "\"feature/scale\"},\"base\":{\"ref\":\"main\"}},\"reviews\":[[{\"id\":1,"
                    "\"user\":{\"login\":\"Tester\"},\"state\":\"APPROVED\",\"submitted_at\":"
                    "\"2026-11-01T10:00:00Z\",\"body\":\"ok\"}]]}"));
    os_write_file(store_path("cache/my_org_tools_3.json"),
                  S("{\"issue\":{\"number\":3,\"title\":\"Crash on start\",\"state\":\"open\","
                    "\"user\":{\"login\":\"linus\"},\"html_url\":"
                    "\"https://ghe.example.com/my_org/tools/issues/3\"}}"));
    os_write_file(store_path("cache/broken.json"), S("{\"issue\": [1"));
    history_clear();
    history_start();
    history_wait();
    HistoryHit hits[8];
    u32 n = history_search(S("scaling"), hits, 8);
    CHECK_EQ(n, 1);
    if (n) {
        CHECK_STR(CS(hits[0].owner), S("acme"));
        CHECK_EQ(hits[0].number, 7);
        CHECK_EQ(hits[0].state, ST_MERGED);
        CHECK(hits[0].reviewed); // the person's review, whatever the case of the login
        CHECK(!hits[0].remote);
    }
    // The cache's name could be read two ways; the item's link says which.
    n = history_search(S("crash"), hits, 8);
    CHECK_EQ(n, 1);
    if (n) {
        CHECK_STR(CS(hits[0].owner), S("my_org"));
        CHECK_STR(CS(hits[0].repo), S("tools"));
        CHECK_EQ(hits[0].kind, IT_ISSUE);
        CHECK(!hits[0].reviewed);
    }
    CHECK_EQ(history_search(S("feature/scale"), hits, 8), 1);
    CHECK_EQ(history_search(S("nothing like it"), hits, 8), 0);
    CHECK(history_find("acme", "widgets", 7) != NULL);
    history_clear();
    g.login[0] = 0;
}

TEST(gh_parse_ref_reads_links_of_any_github) {
    char owner[64], repo[104];
    u32 number;
    bool is_issue, typed;
    CHECK(gh_parse_ref(S("https://github.com/acme/widgets/pull/7/files#diff-1"), owner,
                       sizeof owner, repo, sizeof repo, &number, &is_issue, &typed));
    CHECK_STR(CS(owner), S("acme"));
    CHECK_EQ(number, 7);
    CHECK(gh_parse_ref(S("https://www.github.com/acme/widgets/issues/3?x=1"), owner, sizeof owner,
                       repo, sizeof repo, &number, &is_issue, &typed));
    CHECK_EQ(number, 3);
    CHECK(is_issue);
    // An installation of one's own: for a pull request or an issue only.
    CHECK(gh_parse_ref(S("https://ghe.example.com/my-org/tools/pull/12"), owner, sizeof owner, repo,
                       sizeof repo, &number, &is_issue, &typed));
    CHECK_STR(CS(owner), S("my-org"));
    CHECK_STR(CS(repo), S("tools"));
    CHECK_EQ(number, 12);
    CHECK(!gh_parse_ref(S("https://example.com/a/b"), owner, sizeof owner, repo, sizeof repo,
                        &number, &is_issue, &typed));
    CHECK(!gh_parse_ref(S("https://example.com"), owner, sizeof owner, repo, sizeof repo, &number,
                        &is_issue, &typed));
    CHECK(!gh_parse_ref(S("https://example.com/a/b/pull/x"), owner, sizeof owner, repo, sizeof repo,
                        &number, &is_issue, &typed));
}

// The repository of github.com a remote names, in the forms git accepts; another host is not.
TEST(gh_remote_repo_reads_the_addresses_git_takes) {
    static const struct {
        const char *url, *owner, *repo;
    } k_cases[] = {
        {"git@github.com:acme/widgets.git", "acme", "widgets"},
        {"https://github.com/acme/widgets", "acme", "widgets"},
        {"https://github.com/acme/widgets.git/", "acme", "widgets"},
        {"  https://user@github.com/acme/w.x\n", "acme", "w.x"},
        {"ssh://git@github.com/acme/widgets.git", "acme", "widgets"},
        {"ssh://git@github.com:22/acme/widgets.git", "acme", "widgets"},
        {"https://www.GitHub.com/Acme/Widgets", "Acme", "Widgets"},
        {"git://github.com/acme/widgets", "acme", "widgets"},
        {"https://gitlab.com/acme/widgets", NULL, NULL},
        {"https://github.com.evil.com/acme/widgets", NULL, NULL},
        {"github.com/acme/widgets", NULL, NULL},
        {"https://github.com/acme", NULL, NULL},
        {"https://github.com/acme/widgets/pull/7", NULL, NULL},
        {"ssh://git@github.com:x/acme/widgets", NULL, NULL},
        {"/srv/git/widgets.git", NULL, NULL},
        {"", NULL, NULL},
    };
    for (u32 i = 0; i < ARRAY_LEN(k_cases); i++) {
        char owner[64] = "", repo[104] = "";
        bool ok = gh_remote_repo(CS(k_cases[i].url), owner, sizeof owner, repo, sizeof repo);
        CHECK_EQ(ok, k_cases[i].owner != NULL);
        if (ok && k_cases[i].owner) {
            CHECK_STR(CS(owner), CS(k_cases[i].owner));
            CHECK_STR(CS(repo), CS(k_cases[i].repo));
        }
    }
}

// Any text is read without harm; what is read is an owner and a repository, without a slash.
PROP(gh_prop_any_remote_is_read_without_harm, 400) {
    Str url = prop_chance(p, 50)
                  ? prop_bytes(p, 80)
                  : str_fmt(prop_arena(p), "%.*s%.*s",
                            STR_ARG(prop_from(p, S("https://ssh://git@github.com:/"), 30)),
                            STR_ARG(prop_from(p, S("ab./-_:@git"), 30)));
    prop_note(p, "url: %.*s", STR_ARG(url));
    char owner[64], repo[104];
    if (gh_remote_repo(url, owner, sizeof owner, repo, sizeof repo)) {
        PROP_CHECK(owner[0] && repo[0]);
        PROP_CHECK(!strchr(owner, '/') && !strchr(repo, '/'));
    }
}

// The HTML of a comment as the Markdown reader knows it: emphasis, the picture of the theme,
// and nothing of the layout of a <details>.
TEST(md_prepare_reads_the_html_of_comments) {
    app_begin();
    CHECK_STR(md_prepare(g.frame, S("<summary><strong>Walkthrough</strong></summary>"), true),
              S("<summary>**Walkthrough**</summary>"));
    CHECK_STR(md_prepare(g.frame, S("a <B>b</B> <em>c</em>"), false), S("a **b** *c*"));
    // Not in code.
    CHECK_STR(md_prepare(g.frame, S("`<b>x</b>`"), false), S("`<b>x</b>`"));
    CHECK_STR(md_prepare(g.frame, S("```\n<b>\n<dd>\n```"), false), S("```\n<b>\n<dd>\n```"));
    Str pic =
        S("<picture><source media=\"(prefers-color-scheme: dark)\" srcset=\"https://x/d.svg\">"
          "<img src=\"https://x/l.svg\" width=\"300\" alt=\"Score\"></picture> after");
    CHECK_STR(md_prepare(g.frame, pic, true),
              S("<img src=\"https://x/d.svg\" width=\"300\" alt=\"Score\"> after"));
    CHECK_STR(md_prepare(g.frame, pic, false),
              S("<img src=\"https://x/l.svg\" width=\"300\" alt=\"Score\"> after"));
    // A picture without a dark source, or never closed.
    CHECK_STR(md_prepare(g.frame, S("<picture><img src=\"a\"></picture>"), true),
              S("<img src=\"a\">"));
    CHECK_STR(md_prepare(g.frame, S("<picture><img src=\"a\">"), true),
              S("<picture><img src=\"a\">"));
    CHECK_STR(md_prepare(g.frame, S("<dl>\n<dd>\n<br>\n\ntext\n<br>\n</dd>\n</dl>"), false),
              S("\ntext\n<br>\n"));
}

TEST(md_details_finds_the_summary_and_what_it_holds) {
    app_begin();
    Str before, summary, body, after;
    CHECK(!md_details(S("no details here"), &before, &summary, &body, &after));
    CHECK(!md_details(S("```\n<details>\n```"), &before, &summary, &body, &after));
    Str text = S("Intro\n<details>\n<summary>**Walk**</summary>\nInside\n<details>\n"
                 "<summary>Deep</summary>\nx\n</details>\nStill inside\n</details>\nAfter");
    CHECK(md_details(text, &before, &summary, &body, &after));
    CHECK_STR(str_trim(before), S("Intro"));
    CHECK_STR(summary, S("**Walk**"));
    CHECK(str_find(body, S("Still inside")) != STR_NPOS);
    CHECK(str_find(body, S("<summary>Deep</summary>")) != STR_NPOS);
    CHECK_STR(str_trim(after), S("After"));
    // Without a summary, or never closed: it holds the rest.
    CHECK(md_details(S("<details>\nAll of it"), &before, &summary, &body, &after));
    CHECK_STR(summary, S("Details"));
    CHECK_STR(str_trim(body), S("All of it"));
    CHECK_EQ(after.len, 0);
    // Many, one after another: each is found in what follows the one before, to the last.
    ByteBuf many = {0};
    for (u32 i = 0; i < 12; i++) {
        const char *one = fmt("<details>\n<summary>Part %u</summary>\nbody %u\n</details>\n", i, i);
        array_append(&many, (const u8 *)one, strlen(one));
    }
    Str rest = {(char *)many.items, many.len};
    for (u32 i = 0; i < 12; i++) {
        CHECK(md_details(rest, &before, &summary, &body, &after));
        CHECK_STR(summary, CS(fmt("Part %u", i)));
        CHECK_STR(str_trim(body), CS(fmt("body %u", i)));
        CHECK(after.len < rest.len);
        rest = after;
    }
    CHECK(!md_details(rest, &before, &summary, &body, &after));
    array_free(&many);
}

PROP(md_prop_any_comment_is_prepared_and_split_without_harm, 400) {
    app_begin();
    static const char *const parts[] = {"<details>",
                                        "</details>",
                                        "<summary>",
                                        "</summary>",
                                        "<picture>",
                                        "</picture>",
                                        "<source media=dark srcset=",
                                        "<img src=",
                                        "<strong>",
                                        "</b>",
                                        "```",
                                        "`",
                                        "<dd>",
                                        "\n",
                                        "text ",
                                        ">",
                                        "<",
                                        "\""};
    ByteBuf b = {0};
    u32 n = prop_u32(p, 40);
    for (u32 i = 0; i < n; i++) {
        const char *part = parts[prop_u32(p, ARRAY_LEN(parts) - 1)];
        array_append(&b, (const u8 *)part, strlen(part));
    }
    Str text = str_dup(g.frame, (Str){(const char *)b.items, b.len});
    array_free(&b);
    Str prepared = md_prepare(g.frame, text, prop_bool(p));
    // A <picture> becomes one <img>, whose source may be the longer dark one: never past twice.
    PROP_CHECK(prepared.len <= 2 * text.len + 64);
    Str rest = prepared;
    for (int depth = 0; depth < 50; depth++) {
        Str before, summary, body, after;
        if (!md_details(rest, &before, &summary, &body, &after)) break;
        PROP_CHECK(before.ptr >= rest.ptr && before.ptr + before.len <= rest.ptr + rest.len);
        PROP_CHECK(body.ptr >= rest.ptr && body.ptr + body.len <= rest.ptr + rest.len);
        PROP_CHECK(after.len < rest.len);
        rest = after;
    }
}

// One pass of a view that only scrolls: what main.c does with an event before the views, then
// the view's ui_scroll and ui_scrollbar. The window is 1000 by 1000, one point a pixel.
static bool scroll_pass(Event ev, RectF r, f32 content, f32 *scroll, bool sideways) {
    g.scale = 1;
    g.w = g.h = 1000;
    g.painting = false;
    g.clip_count = 0;
    g.ev = ev;
    g.ev_used = false;
    if (ev.kind == EV_MOUSE_MOVE || ev.kind == EV_MOUSE_DOWN || ev.kind == EV_MOUSE_UP)
        g.mx = ev.x, g.my = ev.y;
    bool on_scrollbar = ui_scroll_begin();
    if (sideways) {
        ui_scroll_x(r, content, scroll);
        ui_scrollbar_x(r, content, *scroll);
    } else {
        ui_scroll(r, content, scroll);
        ui_scrollbar(r, content, *scroll);
    }
    return on_scrollbar;
}

static Event wheel_at(f32 x, f32 y, f32 dx, f32 dy) {
    return (Event){.kind = EV_SCROLL, .x = x, .y = y, .scroll_x = dx, .scroll_y = dy};
}

static Event mouse_at(EventKind kind, f32 x, f32 y) {
    return (Event){.kind = kind, .x = x, .y = y, .button = 1};
}

// Nothing of a test before is left: no thumb under the pointer, none dragged.
static void scroll_begin_test(void) {
    app_begin();
    f32 none = 0;
    scroll_pass(mouse_at(EV_MOUSE_UP, -100, -100), (RectF){0, 0, 10, 10}, 0, &none, false);
}

TEST(ui_scroll_the_wheel_moves_the_offset_within_the_content) {
    scroll_begin_test();
    RectF r = {100, 100, 400, 200};
    f32 scroll = 0;
    // A negative distance goes down, as the scripts write it.
    scroll_pass(wheel_at(200, 200, 0, -50), r, 1000, &scroll, false);
    CHECK_EQ((int)scroll, 50);
    CHECK(g.ev_used);
    scroll_pass(wheel_at(200, 200, 0, -5000), r, 1000, &scroll, false);
    CHECK_EQ((int)scroll, 800);
    scroll_pass(wheel_at(200, 200, 0, 5000), r, 1000, &scroll, false);
    CHECK_EQ((int)scroll, 0);
    // Outside the rectangle the wheel is someone else's.
    scroll_pass(wheel_at(50, 200, 0, -50), r, 1000, &scroll, false);
    CHECK_EQ((int)scroll, 0);
    CHECK(!g.ev_used);
    // Content that fits does not move, and an offset left from taller content comes back.
    scroll = 300;
    scroll_pass(wheel_at(200, 200, 0, -50), r, 150, &scroll, false);
    CHECK_EQ((int)scroll, 0);
}

TEST(ui_scroll_x_hears_the_wheel_only_when_it_is_turned_more_sideways) {
    scroll_begin_test();
    RectF r = {100, 100, 400, 200};
    f32 scroll = 0;
    scroll_pass(wheel_at(200, 200, -30, -10), r, 1000, &scroll, true);
    CHECK_EQ((int)scroll, 30);
    CHECK(g.ev_used);
    // Scrolling down with a little drift is left to the list.
    scroll_pass(wheel_at(200, 200, -10, -30), r, 1000, &scroll, true);
    CHECK_EQ((int)scroll, 30);
    CHECK(!g.ev_used);
    scroll_pass(wheel_at(200, 200, -10, -10), r, 1000, &scroll, true);
    CHECK_EQ((int)scroll, 30);
    scroll_pass(wheel_at(200, 200, -5000, 0), r, 1000, &scroll, true);
    CHECK_EQ((int)scroll, 600);
    scroll_pass(wheel_at(200, 200, 5000, 0), r, 1000, &scroll, true);
    CHECK_EQ((int)scroll, 0);
}

TEST(ui_scroll_the_thumb_is_dragged) {
    scroll_begin_test();
    // 200 of 1000 show: the thumb is 40 long and travels 160, for 800 of offset.
    RectF r = {100, 100, 400, 200};
    f32 scroll = 0;
    // The pointer over the thumb, and moving on it, drags nothing until the button is down.
    CHECK(!scroll_pass(mouse_at(EV_MOUSE_MOVE, 495, 110), r, 1000, &scroll, false));
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 495, 130), r, 1000, &scroll, false);
    CHECK_EQ((int)scroll, 0);
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 300, 190), r, 1000, &scroll, false);
    CHECK_EQ((int)scroll, 0);
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 495, 110), r, 1000, &scroll, false);
    // The press is the scrollbar's: main.c is told, and no row under it hears it.
    CHECK(scroll_pass(mouse_at(EV_MOUSE_DOWN, 495, 110), r, 1000, &scroll, false));
    CHECK(g.ev_used);
    CHECK_EQ((int)scroll, 0);
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 495, 150), r, 1000, &scroll, false);
    CHECK_EQ((int)scroll, 200);
    // The pointer may leave the bar, and go past its ends.
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 300, 190), r, 1000, &scroll, false);
    CHECK_EQ((int)scroll, 400);
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 300, 900), r, 1000, &scroll, false);
    CHECK_EQ((int)scroll, 800);
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 300, -900), r, 1000, &scroll, false);
    CHECK_EQ((int)scroll, 0);
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 300, 190), r, 1000, &scroll, false);
    scroll_pass(mouse_at(EV_MOUSE_UP, 300, 190), r, 1000, &scroll, false);
    // Released: the pointer moves alone.
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 300, 110), r, 1000, &scroll, false);
    CHECK_EQ((int)scroll, 400);
}

TEST(ui_scroll_x_the_thumb_is_dragged_along_the_bottom) {
    scroll_begin_test();
    // 400 of 1000 show: the thumb is 160 long and travels 240, for 600 of offset.
    RectF r = {100, 100, 400, 200};
    f32 scroll = 0;
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 110, 295), r, 1000, &scroll, true);
    scroll_pass(mouse_at(EV_MOUSE_DOWN, 110, 295), r, 1000, &scroll, true);
    CHECK(g.ev_used);
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 230, 200), r, 1000, &scroll, true);
    CHECK_EQ((int)scroll, 300);
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 900, 200), r, 1000, &scroll, true);
    CHECK_EQ((int)scroll, 600);
    scroll_pass(mouse_at(EV_MOUSE_UP, 900, 200), r, 1000, &scroll, true);
}

TEST(ui_scroll_a_press_off_the_thumb_is_not_the_scrollbars) {
    scroll_begin_test();
    RectF r = {100, 100, 400, 200};
    f32 scroll = 0;
    // On the track under the thumb, on a row, and where content that fits has no bar.
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 495, 250), r, 1000, &scroll, false);
    scroll_pass(mouse_at(EV_MOUSE_DOWN, 495, 250), r, 1000, &scroll, false);
    CHECK(!g.ev_used);
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 495, 280), r, 1000, &scroll, false);
    CHECK_EQ((int)scroll, 0);
    scroll_pass(mouse_at(EV_MOUSE_UP, 495, 280), r, 1000, &scroll, false);
    // The pointer was on the thumb, and left it before the press.
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 495, 110), r, 1000, &scroll, false);
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 300, 110), r, 1000, &scroll, false);
    CHECK(!scroll_pass(mouse_at(EV_MOUSE_DOWN, 300, 110), r, 1000, &scroll, false));
    CHECK(!g.ev_used);
    scroll_pass(mouse_at(EV_MOUSE_UP, 300, 110), r, 1000, &scroll, false);
    scroll_pass(mouse_at(EV_MOUSE_MOVE, 495, 110), r, 150, &scroll, false);
    scroll_pass(mouse_at(EV_MOUSE_DOWN, 495, 110), r, 150, &scroll, false);
    CHECK(!g.ev_used);
    scroll_pass(mouse_at(EV_MOUSE_UP, 495, 110), r, 150, &scroll, false);
}

// Whether a press at a point takes the scrollbar of content scrolled that far.
static bool scroll_grabs(RectF r, f32 content, f32 scroll, bool sideways, f32 x, f32 y) {
    scroll_pass(mouse_at(EV_MOUSE_MOVE, x, y), r, content, &scroll, sideways);
    bool grabbed = scroll_pass(mouse_at(EV_MOUSE_DOWN, x, y), r, content, &scroll, sideways);
    scroll_pass(mouse_at(EV_MOUSE_UP, x, y), r, content, &scroll, sideways);
    return grabbed;
}

TEST(ui_scroll_the_thumb_is_where_the_offset_says) {
    scroll_begin_test();
    RectF r = {100, 100, 400, 200};
    // Scrolled halfway, the thumb of 40 is in the middle of the right edge: from 180 to 220,
    // and taken from the edge to 12 points inside.
    CHECK(!scroll_grabs(r, 1000, 400, false, 495, 179.5f));
    CHECK(scroll_grabs(r, 1000, 400, false, 495, 180.5f));
    CHECK(scroll_grabs(r, 1000, 400, false, 495, 219.5f));
    CHECK(!scroll_grabs(r, 1000, 400, false, 495, 220.5f));
    CHECK(!scroll_grabs(r, 1000, 400, false, 487.5f, 200));
    CHECK(scroll_grabs(r, 1000, 400, false, 488.5f, 200));
    CHECK(scroll_grabs(r, 1000, 400, false, 499.5f, 200));
    CHECK(!scroll_grabs(r, 1000, 400, false, 500.5f, 200));
    // At the end it touches the bottom.
    CHECK(scroll_grabs(r, 1000, 800, false, 495, 299.5f));
    CHECK(!scroll_grabs(r, 1000, 800, false, 495, 259.5f));
    // Along the bottom: 160 long, from 220 to 380 when scrolled halfway.
    CHECK(!scroll_grabs(r, 1000, 300, true, 219.5f, 295));
    CHECK(scroll_grabs(r, 1000, 300, true, 220.5f, 295));
    CHECK(scroll_grabs(r, 1000, 300, true, 379.5f, 295));
    CHECK(!scroll_grabs(r, 1000, 300, true, 380.5f, 295));
    CHECK(!scroll_grabs(r, 1000, 300, true, 300, 287.5f));
    CHECK(scroll_grabs(r, 1000, 300, true, 300, 288.5f));
    CHECK(scroll_grabs(r, 1000, 300, true, 300, 299.5f));
    CHECK(!scroll_grabs(r, 1000, 300, true, 300, 300.5f));
    // However long the content, the thumb is never shorter than 24.
    CHECK(scroll_grabs(r, 100000, 0, false, 495, 123.5f));
    CHECK(!scroll_grabs(r, 100000, 0, false, 495, 124.5f));
    // Content a point taller than its place has no bar; two points, it has.
    CHECK(!scroll_grabs(r, 201, 0, false, 495, 110));
    CHECK(scroll_grabs(r, 202, 0, false, 495, 110));
}

TEST(ui_scroll_only_the_scrollbar_pressed_is_dragged) {
    scroll_begin_test();
    // A tree and a list side by side, each with its bar, as in a diff.
    RectF tree = {0, 100, 200, 200}, list = {200, 100, 400, 200};
    f32 tree_scroll = 0, list_scroll = 0;
    Event steps[] = {mouse_at(EV_MOUSE_MOVE, 595, 110), mouse_at(EV_MOUSE_DOWN, 595, 110),
                     mouse_at(EV_MOUSE_MOVE, 595, 150)};
    for (usize i = 0; i < ARRAY_LEN(steps); i++) {
        g.scale = 1, g.w = g.h = 1000, g.painting = false, g.clip_count = 0;
        g.ev = steps[i], g.ev_used = false, g.mx = steps[i].x, g.my = steps[i].y;
        ui_scroll_begin();
        ui_scroll(tree, 1000, &tree_scroll);
        ui_scrollbar(tree, 1000, tree_scroll);
        ui_scroll(list, 1000, &list_scroll);
        ui_scrollbar(list, 1000, list_scroll);
    }
    CHECK_EQ((int)tree_scroll, 0);
    CHECK_EQ((int)list_scroll, 200);
    scroll_pass(mouse_at(EV_MOUSE_UP, 595, 150), list, 1000, &list_scroll, false);
}

PROP(ui_scroll_prop_any_events_keep_the_offset_within_the_content, 300) {
    scroll_begin_test();
    RectF r = {(f32)prop_u32(p, 300), (f32)prop_u32(p, 300), (f32)prop_range_u32(p, 1, 600),
               (f32)prop_range_u32(p, 1, 600)};
    bool sideways = prop_bool(p);
    f32 room = sideways ? r.w : r.h;
    f32 scroll = (f32)prop_i64(p, -5000, 5000);
    u32 count = 0;
    while (prop_more(p, &count, 12, 60)) {
        // The content changes under the pointer too: a filter, a file folded.
        f32 content = (f32)prop_u32(p, 5000);
        f32 x = (f32)prop_i64(p, -100, 1100), y = (f32)prop_i64(p, -100, 1100);
        Event ev;
        switch (prop_pick(p, 4)) {
        case 0:
            ev = mouse_at(EV_MOUSE_MOVE, x, y);
            break;
        case 1:
            ev = mouse_at(EV_MOUSE_DOWN, x, y);
            break;
        case 2:
            ev = mouse_at(EV_MOUSE_UP, x, y);
            break;
        default:
            ev = wheel_at(x, y, (f32)prop_i64(p, -3000, 3000), (f32)prop_i64(p, -3000, 3000));
            break;
        }
        scroll_pass(ev, r, content, &scroll, sideways);
        PROP_CHECK(scroll >= 0 && scroll <= MAX(0, content - room));
    }
    scroll_pass(mouse_at(EV_MOUSE_UP, -100, -100), r, 0, &scroll, sideways);
}

TEST(image_is_svg_knows_an_svg_by_its_start) {
    CHECK(image_is_svg(S("<svg width=\"16\" height=\"16\"></svg>")));
    CHECK(image_is_svg(S("\n  <?xml version=\"1.0\"?>\n<svg></svg>")));
    CHECK(!image_is_svg(S("\x89PNG\r\n")));
    CHECK(!image_is_svg(S("<?xml version=\"1.0\"?><html></html>")));
    CHECK(!image_is_svg(S("")));
}

// --- what comes from outside names files and becomes arguments of git --------------------------

TEST(gh_names_are_only_what_github_allows) {
    CHECK(gh_name_ok(S("acme")));
    CHECK(gh_name_ok(S("my-org_2")));
    CHECK(gh_name_ok(S(".github")));
    CHECK(gh_name_ok(S("widgets.js")));
    CHECK(!gh_name_ok(S("")));
    CHECK(!gh_name_ok(S(".")));
    CHECK(!gh_name_ok(S("..")));
    CHECK(!gh_name_ok(S("a/b")));
    CHECK(!gh_name_ok(S("../x")));
    CHECK(!gh_name_ok(S("a b")));
    CHECK(!gh_name_ok(S("a\"b")));
    CHECK(
        !gh_name_ok(S("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa")));
}

TEST(gh_commit_ids_are_only_hexadecimal) {
    CHECK(gh_sha_ok(S("abc1234")));
    CHECK(gh_sha_ok(S("4b825dc642cb6eb9a060e54bf8d69288fbee4904")));
    CHECK(gh_sha_ok(S("ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef0123456789")));
    CHECK(!gh_sha_ok(S("")));
    CHECK(!gh_sha_ok(S("abc123")));
    CHECK(!gh_sha_ok(S("--output=/tmp/x")));
    CHECK(!gh_sha_ok(S("-abc1234")));
    CHECK(!gh_sha_ok(S("abc1234 ")));
    CHECK(!gh_sha_ok(S("HEAD~1^{/x}")));
    CHECK(!gh_sha_ok(S("abcdef0123456789abcdef0123456789abcdef0123456789abcdef01234567890")));
}

// What GitHub, or whoever answers in its place, gives as a commit reaches git's command line:
// an option written there is dropped when the answer is read.
TEST(gh_parse_item_drops_commit_ids_that_are_not_ids) {
    app_begin();
    ItemKind kind = IT_PULL;
    Str doc =
        S("{\"issue\":{\"number\":1,\"title\":\"T\"},"
          "\"pull\":{\"head\":{\"ref\":\"f\",\"sha\":\"--output=/tmp/rev-written\"},"
          "\"base\":{\"ref\":\"main\",\"sha\":\"4b825dc642cb6eb9a060e54bf8d69288fbee4904\"}},"
          "\"timeline\":[[{\"event\":\"committed\",\"sha\":\"--upload-pack=x\","
          "\"message\":\"m\",\"author\":{\"name\":\"a\",\"date\":\"2024-01-01T00:00:00Z\"}}]],"
          "\"commits\":[[{\"sha\":\"-x\",\"commit\":{\"message\":\"m\"}},"
          "{\"sha\":\"1234567890abcdef\",\"commit\":{\"message\":\"n\"}}]]}");
    ItemData *d = gh_parse_item(doc, &kind, 0, "tester");
    CHECK(d != NULL);
    if (!d) return;
    CHECK_EQ(d->head_sha.len, 0);
    CHECK_STR(d->base_sha, S("4b825dc642cb6eb9a060e54bf8d69288fbee4904"));
    CHECK_EQ(d->commit_count, 2);
    if (d->commit_count == 2) {
        CHECK_EQ(d->commits[0].sha.len, 0);
        CHECK_STR(d->commits[1].sha, S("1234567890abcdef"));
    }
    for (u32 i = 0; i < d->entry_count; i++)
        if (d->entries[i].kind == EN_COMMIT) CHECK_EQ(d->entries[i].sha.len, 0);
    item_data_free(d);
}

// inbox.json is read as any file from outside: a name that is not a repository's makes no
// item, whose cache, drafts and clone would be paths made of it.
TEST(inbox_load_refuses_names_that_are_not_names) {
    app_begin();
    Str text = S("{\"items\":["
                 "{\"owner\":\"..\",\"repo\":\"x\",\"number\":7,\"in_inbox\":true},"
                 "{\"owner\":\"acme\",\"repo\":\"../../etc\",\"number\":7,\"in_inbox\":true},"
                 "{\"owner\":\"a/b\",\"repo\":\"x\",\"number\":7,\"in_inbox\":true},"
                 "{\"owner\":\"hostile-inbox\",\"repo\":\"good\",\"number\":7,\"in_inbox\":true,"
                 "\"done_sha\":\"--output=/tmp/x\"},"
                 "{\"owner\":\"hostile-inbox\",\"repo\":\"kept\",\"number\":8,\"in_inbox\":true,"
                 "\"done_sha\":\"abc1234\"}]}");
    CHECK(os_write_file(store_path("inbox.json"), text));
    usize before = g.items.len;
    inbox_load();
    CHECK_EQ(g.items.len, before + 2);
    Item *good = item_find("hostile-inbox", "good", 7);
    CHECK(good != NULL);
    if (good) CHECK_EQ(good->done_sha[0], 0);
    Item *kept = item_find("hostile-inbox", "kept", 8);
    CHECK(kept != NULL);
    if (kept) CHECK_STR(CS(kept->done_sha), S("abc1234"));
    CHECK(item_find("..", "x", 7) == NULL);
    CHECK(item_find("acme", "../../etc", 7) == NULL);
    // Out of the inbox again: the other tests count what is in it.
    if (good) good->in_inbox = false;
    if (kept) kept->in_inbox = false;
    os_remove_file(store_path("inbox.json"));
}

TEST(outbox_load_refuses_names_that_are_not_names) {
    app_begin();
    outbox_empty();
    Str text =
        S("{\"next_id\":9,\"entries\":["
          "{\"id\":1,\"kind\":0,\"owner\":\"..\",\"repo\":\"x\",\"number\":1,\"body\":\"a\"},"
          "{\"id\":2,\"kind\":0,\"owner\":\"acme\",\"repo\":\"a/b\",\"number\":1,\"body\":\"b\"},"
          "{\"id\":3,\"kind\":0,\"owner\":\"acme\",\"repo\":\"widgets\",\"number\":1,"
          "\"body\":\"kept\"}]}");
    CHECK(os_write_file(store_path("outbox.json"), text));
    outbox_load();
    CHECK_EQ(g.outbox.len, 1);
    if (g.outbox.len == 1) CHECK_STR(CS(g.outbox.items[0]->body), S("kept"));
    outbox_empty();
}

// A signed address is taken from the API's own host too: an installation of one's own, and
// the stand-in of the tests.
TEST(gh_signed_images_are_of_the_service_only) {
    app_begin();
    char saved[sizeof g.api_base];
    memcpy(saved, g.api_base, sizeof saved);
    snprintf(g.api_base, sizeof g.api_base, "http://127.0.0.1:8765");
#define ID "7387a75a-4193-4150-a2d1-1c29c493db1f"
    Str answer =
        S("{\"data\":{\"bodyHTML\":\""
          "<img src='http://127.0.0.1:8765/p/1-" ID ".png?jwt=a'>"
          "<img src='http://127.0.0.1:87650/p/2-" ID ".png?jwt=b'>"
          "<img src='https://evil.example/3-" ID ".png?jwt=c'>"
          "<img src='https://githubusercontent.com.evil.example/4-" ID ".png?jwt=d'>"
          "<img src='https://x.githubusercontent.com@evil.example/5-" ID ".png?jwt=e'>"
          "<img src='https://evil.example#.githubusercontent.com/6-" ID ".png?jwt=f'>"
          "<img src='http://private-user-images.githubusercontent.com/7-" ID ".png?jwt=g'>"
          "<img src='https://private-user-images.githubusercontent.com/8-" ID ".png?jwt=h'>"
          "\"}}");
    CHECK_STR(gh_signed_images(g.frame, answer),
              S("[\"http://127.0.0.1:8765/p/1-" ID ".png?jwt=a\","
                "\"https://private-user-images.githubusercontent.com/8-" ID ".png?jwt=h\"]"));
#undef ID
    memcpy(g.api_base, saved, sizeof saved);
}

// --- Done, Retry and the token ------------------------------------------------------------------

// Done that could not be queued leaves the item in the inbox: its notification is still on
// GitHub, and the row is what Done is pressed on again.
TEST(item_done_keeps_the_item_when_it_cannot_be_queued) {
    app_begin();
    outbox_empty();
    // Not connected: queued, and nothing is sent.
    bool connected = g.connected;
    g.connected = false;
    Item it = item_of("acme", "widgets", IT_PULL);
    it.in_inbox = true;
    it.unread = true;
    snprintf(it.thread_id, sizeof it.thread_id, "101");
    folders_unwritable(true);
    g.toast[0] = 0;
    bool done = item_done(&it);
    folders_unwritable(false);
    CHECK(!done);
    CHECK(it.in_inbox);
    CHECK(it.unread);
    CHECK_EQ(it.done_at, 0);
    CHECK_EQ(g.outbox.len, 0);
    CHECK(strstr(g.toast, "not queued") != NULL);
    g.toast[0] = 0;
    // Queued: out of the inbox, and a fetch on its way is asked again, counted from now.
    it.loading = true;
    CHECK(item_done(&it));
    CHECK(!it.in_inbox);
    CHECK(it.done_at > 0);
    CHECK(it.refetch);
    CHECK_EQ(g.outbox.len, 1);
    if (g.outbox.len == 1) {
        CHECK_EQ(g.outbox.items[0]->kind, OUT_DONE);
        CHECK_STR(CS(g.outbox.items[0]->thread_id), S("101"));
    }
    outbox_empty();
    // Without a notification there is nothing to queue, and nothing that can fail.
    Item own = item_of("acme", "widgets", IT_PULL);
    own.in_inbox = true;
    folders_unwritable(true);
    done = item_done(&own);
    folders_unwritable(false);
    CHECK(done);
    CHECK(!own.in_inbox);
    CHECK_EQ(g.outbox.len, 0);
    g.toast[0] = 0;
    g.connected = connected;
}

// Retry is the person asking: the entry is tried as many times as the first time, not failed
// again at the first hiccup.
TEST(outbox_retry_starts_counting_again) {
    app_begin();
    outbox_empty();
    Item it = item_of("acme", "widgets", IT_PULL);
    out_wait(OUT_EDIT_TITLE, &it, "A title", 0, 0);
    OutEntry *e = g.outbox.items[0];
    e->tries = 8;
    e->failed = true;
    e->retry_at_ns = 5;
    snprintf(e->error, sizeof e->error, "502: Bad Gateway");
    // Not connected: asked again, and nothing is sent.
    bool connected = g.connected;
    g.connected = false;
    outbox_retry(e);
    g.connected = connected;
    CHECK(!e->failed);
    CHECK_EQ(e->tries, 0);
    CHECK_EQ(e->retry_at_ns, 0);
    CHECK_EQ(e->error[0], 0);
    outbox_empty();
}

// A token saved before does not outlive a connection through the command line.
TEST(token_forget_removes_the_file_and_keeps_the_token) {
    app_begin();
    const char *path = store_path("token");
    snprintf(g.token, sizeof g.token, "ghp_testtoken");
    CHECK(token_save());
    CHECK(os_file_info(path).exists);
    CHECK(token_forget());
    CHECK(!os_file_info(path).exists);
    CHECK_STR(CS(g.token), S("ghp_testtoken"));
    CHECK(token_forget());
    g.token[0] = 0;
}

// The token reaches the git that fetches and no other program: not Rev's own environment,
// which an editor, an agent or an MCP server started by Rev inherits.
TEST(repo_git_auth_gives_the_token_to_that_git_alone) {
    app_begin();
    const char *args[] = {"config", "--get", "http.https://github.com/.extraheader", NULL};
    Str out = S(""), err = S("");
    CHECK(repo_git_auth(g.frame, "ghp_testtoken", "/tmp", &out, &err, args));
    // base64 of "x-access-token:ghp_testtoken"
    CHECK_STR(str_trim(out), S("Authorization: Basic eC1hY2Nlc3MtdG9rZW46Z2hwX3Rlc3R0b2tlbg=="));
    CHECK(getenv("GIT_CONFIG_COUNT") == NULL);
    CHECK(getenv("GIT_CONFIG_VALUE_0") == NULL);
    // Another git started by Rev does not have it, nor one that fetches when nobody is connected.
    out = S("");
    repo_git(g.frame, "/tmp", &out, &err, args);
    CHECK(str_find(out, S("eC1hY2Nlc3M")) == STR_NPOS);
    out = S("");
    repo_git_auth(g.frame, "", "/tmp", &out, &err, args);
    CHECK(str_find(out, S("eC1hY2Nlc3M")) == STR_NPOS);
}
