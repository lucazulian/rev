// The agent's layer (src/ai): what Rev's own agent can read of a repository, a conversation
// with a scripted model (tests/fake_model.c), and one with a scripted external agent
// (tests/fake_acp.c).
#include "ai/acp.h"
#include "ai/agent.h"
#include "ai/install.h"
#include "ai/tools.h"
#include "platform/os.h"
#include "platform/process.h"
#include "prop.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static Str text_of(const ByteBuf *b) {
    return (Str){(const char *)b->items, b->len};
}

static void sh(const char *format, const char *dir) {
    char command[2048];
    snprintf(command, sizeof command, format, dir);
    CHECK_EQ(system(command), 0);
}

// A repository with one commit (a.txt, sub/b.txt) and, in the worktree only, a changed a.txt
// and a new file.
static const char *world(void) {
    static char dir[4096]; // what realpath may write
    if (dir[0]) return dir;
    char made[TEST_TEMP_PATH_MAX];
    test_temp_path(made, "rev-ai-test-XXXXXX");
    CHECK(mkdtemp(made) != NULL);
    CHECK(realpath(made, dir) != NULL);
    sh("cd '%s' && git init -q -b main && git config user.name Ada && "
       "git config user.email ada@example.com && git config commit.gpgsign false && "
       "mkdir sub && printf 'line one\\nline two\\nline three\\n' > a.txt && "
       "printf 'alpha\\nbeta\\n' > sub/b.txt && git add . && git commit -q -m first && "
       "printf 'line one\\nline 2\\nline three\\n' > a.txt && printf 'new\\n' > c.txt && "
       "git add -N c.txt",
       dir);
    return dir;
}

// One call of a tool, run to its end.
static Str call(const ToolEnv *env, const char *name, const char *input, bool *is_error) {
    static Arena *arena;
    if (!arena) arena = arena_new(KB(64));
    Str error;
    const JsonValue *v = json_parse(arena, str_from_cstr(input), &error);
    ToolRun *run = tool_start(env, str_from_cstr(name), v);
    Str result = S("");
    bool failed = false;
    u64 start = os_now_ns();
    while (!tool_poll(run, &result, &failed) && os_now_ns() - start < 20000000000ull)
        os_sleep_ms(1);
    Str copy = str_dup(arena, result);
    tool_free(run);
    if (is_error) *is_error = failed;
    return copy;
}

TEST(ai_tools_read_the_worktree) {
    ToolEnv env = {.root = world(), .mode = TOOL_MODE_PLAN};
    bool failed;
    Str got = call(&env, "list_files", "{}", &failed);
    CHECK(!failed);
    CHECK(str_find(got, S("a.txt")) != STR_NPOS && str_find(got, S("sub/b.txt")) != STR_NPOS);
    got = call(&env, "list_files", "{\"folder\": \"sub\"}", &failed);
    CHECK(str_find(got, S("sub/b.txt")) != STR_NPOS && str_find(got, S("a.txt")) == STR_NPOS);
    // The file as it is on disk, each line with its number.
    got = call(&env, "read_file", "{\"path\": \"a.txt\"}", &failed);
    CHECK(!failed);
    CHECK(str_find(got, S("line 2")) != STR_NPOS && str_find(got, S("line two")) == STR_NPOS);
    CHECK(str_find(got, S("2")) < str_find(got, S("line 2")));
    got = call(&env, "read_file", "{\"path\": \"a.txt\", \"first_line\": 3, \"line_count\": 1}",
               &failed);
    CHECK(str_find(got, S("line three")) != STR_NPOS && str_find(got, S("line one")) == STR_NPOS);
    got = call(&env, "search", "{\"query\": \"beta\"}", &failed);
    CHECK(!failed && str_find(got, S("sub/b.txt:2:")) != STR_NPOS);
    got = call(&env, "search", "{\"query\": \"no such text anywhere\"}", &failed);
    CHECK_STR(got, S("No matches."));
    got = call(&env, "search", "{\"query\": \"^al.ha$\", \"regex\": true}", &failed);
    CHECK(str_find(got, S("sub/b.txt:1:")) != STR_NPOS);
}

TEST(ai_tools_read_a_commit) {
    ToolEnv env = {.root = world(), .rev = "HEAD", .mode = TOOL_MODE_PLAN};
    bool failed;
    // What the worktree changed since is not there.
    Str got = call(&env, "read_file", "{\"path\": \"a.txt\"}", &failed);
    CHECK(!failed);
    CHECK(str_find(got, S("line two")) != STR_NPOS && str_find(got, S("line 2")) == STR_NPOS);
    got = call(&env, "list_files", "{}", &failed);
    CHECK(str_find(got, S("sub/b.txt")) != STR_NPOS && str_find(got, S("c.txt")) == STR_NPOS);
    got = call(&env, "search", "{\"query\": \"alpha\"}", &failed);
    CHECK(!failed && str_find(got, S("sub/b.txt:1:")) != STR_NPOS);
    CHECK(str_find(got, S("HEAD:")) == STR_NPOS);
    got = call(&env, "read_file", "{\"path\": \"c.txt\"}", &failed);
    CHECK(failed);
}

TEST(ai_tools_refuse_what_is_outside) {
    static const char *const bad[] = {"../a.txt",   "sub/../../x", "/etc/passwd", ".git/config",
                                      "sub/.git/x", "-flag",       "HEAD:a.txt",  "",
                                      "a\nb"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++) CHECK(!tool_path_ok(str_from_cstr(bad[i])));
    CHECK(tool_path_ok(S("a.txt")) && tool_path_ok(S("sub/b.txt")) && tool_path_ok(S("a..b/c")));
    for (int commit = 0; commit < 2; commit++) {
        ToolEnv env = {.root = world(), .rev = commit ? "HEAD" : NULL, .mode = TOOL_MODE_PLAN};
        bool failed;
        call(&env, "read_file", "{\"path\": \"../outside.txt\"}", &failed);
        CHECK(failed);
        call(&env, "read_file", "{\"path\": \"/etc/passwd\"}", &failed);
        CHECK(failed);
        call(&env, "read_file", "{\"path\": \".git/config\"}", &failed);
        CHECK(failed);
        call(&env, "read_file", "{}", &failed);
        CHECK(failed);
        call(&env, "list_files", "{\"folder\": \"../..\"}", &failed);
        CHECK(failed);
        call(&env, "search", "{\"query\": \"x\", \"folder\": \"--help\"}", &failed);
        CHECK(failed);
        call(&env, "write_file", "{\"path\": \"a.txt\", \"content\": \"x\"}", &failed);
        CHECK(failed);
    }
    // Nothing a model can be offered changes a file.
    u32 count;
    const AiTool *tools = tools_builtin(&count);
    CHECK_EQ(count, 3);
    for (u32 i = 0; i < count; i++)
        CHECK(str_eq(tools[i].name, S("list_files")) || str_eq(tools[i].name, S("read_file")) ||
              str_eq(tools[i].name, S("search")));
}

PROP(ai_prop_a_path_that_is_accepted_stays_inside, 400) {
    static const char *const parts[] = {"..", ".git", ".GIT", "a",   "sub", "-x", ":",
                                        "/",  "//",   ".",    "b.c", " ",   "\n"};
    ByteBuf path = {0};
    u32 n = prop_u32(p, 6);
    for (u32 i = 0; i < n; i++) {
        Str part =
            prop_chance(p, 20) ? prop_bytes(p, 4) : prop_one_of(p, parts, (u32)ARRAY_LEN(parts));
        array_append(&path, (const u8 *)part.ptr, part.len);
        if (prop_bool(p)) array_push(&path, '/');
    }
    Str s = text_of(&path);
    prop_note(p, "path \"%.*s\"", STR_ARG(s));
    if (tool_path_ok(s)) {
        PROP_CHECK(s.ptr[0] != '/' && s.ptr[0] != '-');
        PROP_CHECK(str_find_char(s, ':') >= s.len);
        Str rest = s;
        while (rest.len) {
            usize slash = MIN(str_find_char(rest, '/'), rest.len);
            Str part = str_sub(rest, 0, slash);
            PROP_CHECK(!str_eq(part, S("..")));
            PROP_CHECK(!(part.len == 4 && part.ptr[0] == '.' && (part.ptr[1] | 32) == 'g' &&
                         (part.ptr[2] | 32) == 'i' && (part.ptr[3] | 32) == 't'));
            rest = str_sub(rest, MIN(slash + 1, rest.len), rest.len);
        }
    }
    array_free(&path);
}

// --- a scripted model ------------------------------------------------------------------------

typedef struct Fake {
    Process *process;
    char base[64];
} Fake;

static Fake fake_start(void) {
    Fake f = {0};
    char *argv[] = {REV_FAKE_MODEL, NULL};
    f.process = process_start(argv, NULL, NULL, NULL, NULL);
    CHECK(f.process != NULL);
    ByteBuf out = {0};
    for (int i = 0;
         f.process && i < 10000 && !memchr(out.items ? out.items : (u8 *)"", '\n', out.len); i++) {
        channel_receive(process_channel(f.process), &out);
        os_sleep_ms(1);
    }
    array_push(&out, 0);
    int port = out.len > 5 ? atoi((const char *)out.items + 5) : 0;
    CHECK(port > 0);
    snprintf(f.base, sizeof f.base, "http://127.0.0.1:%d", port);
    array_free(&out);
    return f;
}

static Str last_note(Transcript *t, NoteKind kind) {
    for (usize i = t->notes.len; i-- > 0;)
        if (t->notes.items[i].kind == kind) return text_of(&t->notes.items[i].text);
    return S("(none)");
}

static void run_agent(AiAgent *a, ThreadPool *pool, const char *say, const char *shown) {
    CHECK(ai_agent_send(a, str_from_cstr(say), str_from_cstr(shown)));
    u64 start = os_now_ns();
    while (ai_agent_busy(a) && os_now_ns() - start < 30000000000ull) {
        ai_agent_poll(a);
        pool_run_main(pool);
        os_sleep_ms(1);
    }
    CHECK(!ai_agent_busy(a));
}

TEST(ai_agent_talks_to_a_model_and_proposes_comments) {
    Fake f = fake_start();
    ThreadPool *pool = pool_new(2);
    ToolEnv env = {.root = world(), .pool = pool, .brief = "brief", .mode = TOOL_MODE_PLAN};
    AiConfig config = {0};
    ai_config_default(&config);
    snprintf(config.base_url, sizeof config.base_url, "%s", f.base);
    config.api_key = strdup("test-key");
    AiAgent *a = ai_agent_new(&config, &env, NULL, NULL);
    run_agent(a, pool, "say hello", "");
    Transcript *t = ai_agent_transcript(a);
    CHECK_STR(last_note(t, NOTE_ASSISTANT), S("Hello, w\xC3\xB6rld \xE2\x9C\x93"));
    CHECK_STR(last_note(t, NOTE_USER), S("say hello"));
    // What the person sees of a message is not all of it: the diff stays out of sight.
    run_agent(a, pool,
              "diff --git a/a.txt b/a.txt\n--- a/a.txt\n+++ b/a.txt\n@@ -1,3 +1,3 @@\n line one\n"
              "\n\n---\n\nReview these changes.",
              "Review");
    CHECK_STR(last_note(t, NOTE_USER), S("Review"));
    Str said = last_note(t, NOTE_ASSISTANT);
    CHECK(str_find(said, S("<rev-comment path=\"a.txt\" line=\"1\">")) != STR_NPOS);
    CHECK(str_find(said, S("<rev-summary>")) != STR_NPOS);
    AiUsage usage;
    ai_agent_stats(a, &usage);
    CHECK(usage.input > 0 && usage.output > 0);
    ai_agent_free(a);
    ai_config_free(&config);
    pool_free(pool);
    process_stop(f.process, 500);
}

TEST(ai_agent_reads_a_file_for_a_local_model) {
    Fake f = fake_start();
    ThreadPool *pool = pool_new(2);
    ToolEnv env = {.root = world(), .pool = pool, .mode = TOOL_MODE_PLAN};
    const char *json = "{\"provider\": \"ollama\", \"model\": \"local-model\"}";
    Arena *arena = arena_new(KB(16));
    Str error;
    AiConfig config = {0};
    ai_config_load(&config, json_parse(arena, str_from_cstr(json), &error));
    CHECK_EQ(config.provider, AI_OPENAI);
    CHECK_STR(str_from_cstr(config.base_url), S("http://localhost:11434/v1"));
    // A local server needs no key.
    CHECK(ai_config_usable(&config));
    snprintf(config.base_url, sizeof config.base_url, "%s/v1", f.base);
    AiAgent *a = ai_agent_new(&config, &env, NULL, NULL);
    run_agent(a, pool, "use tool", "");
    Transcript *t = ai_agent_transcript(a);
    // The model asked for a.txt, was given its numbered lines, and said how they start.
    CHECK(str_starts_with(last_note(t, NOTE_ASSISTANT), S("the file starts with: ")));
    CHECK(str_find(last_note(t, NOTE_TOOL), S("a.txt")) != STR_NPOS);
    ai_agent_free(a);
    ai_config_free(&config);
    arena_free(arena);
    pool_free(pool);
    process_stop(f.process, 500);
}

// A server's tools are offered under "<server>__<tool>", and only those allowed: the other is
// neither offered to the model nor called, even when asked for by name.
TEST(ai_agent_offers_only_the_allowed_tools_of_an_mcp_server) {
    Fake f = fake_start();
    ThreadPool *pool = pool_new(2);
    ToolEnv env = {.root = world(), .pool = pool, .mode = TOOL_MODE_PLAN};
    AiConfig config = {0};
    ai_config_default(&config);
    snprintf(config.base_url, sizeof config.base_url, "%s", f.base);
    config.api_key = strdup("test-key");
    char mark[TEST_TEMP_PATH_MAX], mark_env[160];
    test_temp_path(mark, "rev-mcp-mark");
    os_remove_file(mark);
    snprintf(mark_env, sizeof mark_env, "FAKE_MCP_MARK=%s", mark);
    char *argv[] = {REV_FAKE_MCP, NULL};
    char *vars[] = {"FAKE_MCP_WORD=pong", mark_env, NULL};
    char *first[] = {"delete_everything", NULL}, *allow[] = {"nothing", "echo", NULL};
    McpServer *server = mcp_start("fake", argv, vars, world(), NULL, NULL, NULL);
    // A second list takes the place of the first.
    mcp_allow(server, first);
    mcp_allow(server, allow);
    // An empty list keeps none; without a list, every tool is kept.
    McpServer *none = mcp_start("none", argv, vars, world(), NULL, NULL, NULL);
    mcp_allow(none, NULL);
    McpServer *all = mcp_start("all", argv, vars, world(), NULL, NULL, NULL);
    u64 start = os_now_ns();
    while ((mcp_state(server) == MCP_STARTING || mcp_state(none) == MCP_STARTING ||
            mcp_state(all) == MCP_STARTING) &&
           os_now_ns() - start < 10000000000ull) {
        mcp_poll(server);
        mcp_poll(none);
        mcp_poll(all);
        os_sleep_ms(1);
    }
    CHECK_EQ(mcp_state(none), MCP_READY);
    CHECK_EQ(mcp_tool_count(none), 0);
    CHECK_EQ(mcp_tool_count(all), 2);
    mcp_stop(none);
    mcp_stop(all);
    CHECK_EQ(mcp_state(server), MCP_READY);
    CHECK_EQ(mcp_tool_count(server), 1);
    if (mcp_tool_count(server)) CHECK_STR(str_from_cstr(mcp_tool(server, 0)->name), S("echo"));
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool is_error = false;
    u64 call = mcp_call(server, S("delete_everything"), S("{}"));
    CHECK(mcp_result(server, call, scratch.arena, &text, &is_error));
    CHECK(is_error);
    CHECK_STR(text, S("the tool is not among those allowed"));
    scratch_end(scratch);

    AiAgent *a = ai_agent_new(&config, &env, NULL, NULL);
    ai_agent_set_mcp(a, &server, 1);
    run_agent(a, pool, "which tools", "");
    Transcript *t = ai_agent_transcript(a);
    Str tools = last_note(t, NOTE_ASSISTANT);
    CHECK(str_find(tools, S("fake__echo")) != STR_NPOS);
    CHECK(str_find(tools, S("delete_everything")) == STR_NPOS);
    // The value of its environment reached the server.
    run_agent(a, pool, "use mcp", "");
    CHECK_STR(last_note(t, NOTE_ASSISTANT), S("mcp said: ping pong"));
    CHECK(!os_file_info(mark).exists);
    ai_agent_free(a);
    mcp_stop(server);
    ai_config_free(&config);
    pool_free(pool);
    process_stop(f.process, 500);
}

TEST(ai_config_never_writes_the_key) {
    setenv("REV_TEST_SECRET_KEY", "sk-not-for-a-file", 1);
    Arena *arena = arena_new(KB(16));
    Str error;
    AiConfig config = {0};
    ai_config_load(&config, json_parse(arena,
                                       S("{\"api_key_env\": \"REV_TEST_SECRET_KEY\", \"api_key\": "
                                         "\"written-in-the-file\", \"max_tokens\": 1000}"),
                                       &error));
    CHECK(config.api_key && strcmp(config.api_key, "sk-not-for-a-file") == 0);
    CHECK_EQ(config.max_tokens, 1000);
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    ai_config_write(&w, &config);
    json_end_object(&w);
    Str text = text_of(&out);
    CHECK(str_find(text, S("sk-not-for-a-file")) == STR_NPOS);
    CHECK(str_find(text, S("written-in-the-file")) == STR_NPOS);
    CHECK(str_find(text, S("REV_TEST_SECRET_KEY")) != STR_NPOS);
    // Without a key a hosted model cannot be asked.
    unsetenv("REV_TEST_SECRET_KEY");
    ai_config_load(&config, NULL);
    if (!getenv("ANTHROPIC_API_KEY")) CHECK(!ai_config_usable(&config));
    array_free(&out);
    ai_config_free(&config);
    arena_free(arena);
}

// --- a scripted external agent ---------------------------------------------------------------

static void acp_run(AcpAgent *a, AcpState until) {
    u64 start = os_now_ns();
    while (os_now_ns() - start < 20000000000ull) {
        acp_poll(a);
        if (acp_state(a) == until || acp_state(a) == ACP_FAILED) break;
        if (acp_question(a)->request) break;
        os_sleep_ms(1);
    }
}

TEST(ai_external_agent_answers) {
    ToolEnv env = {.root = world(), .mode = TOOL_MODE_PLAN};
    char *argv[] = {REV_FAKE_ACP, NULL};
    AcpAgent *a = acp_start("fake", argv, NULL, &env, NULL, NULL, NULL);
    acp_run(a, ACP_READY);
    CHECK_EQ(acp_state(a), ACP_READY);
    CHECK(acp_prompt(a, S("context\n\n---\n\nhello"), S("hello")));
    acp_run(a, ACP_WORKING);
    acp_run(a, ACP_READY);
    Transcript *t = acp_transcript(a);
    CHECK_STR(last_note(t, NOTE_USER), S("hello"));
    CHECK(last_note(t, NOTE_ASSISTANT).len > 0);
    acp_stop(a);
}

// The MCP servers of the settings are given to the agent when the session opens; what is not
// a list is not given.
TEST(ai_external_agent_is_given_the_mcp_servers) {
    ToolEnv env = {.root = world(), .mode = TOOL_MODE_PLAN};
    char *argv[] = {REV_FAKE_ACP, NULL};
    AcpAgent *a = acp_start("fake", argv, NULL, &env, NULL, NULL, NULL);
    acp_set_mcp(a, S("[{\"name\":\"linear\",\"command\":\"linear-mcp\",\"args\":[],"
                     "\"env\":[{\"name\":\"KEY\",\"value\":\"v\"}]}]"));
    acp_run(a, ACP_READY);
    CHECK(acp_prompt(a, S("mcp servers"), S("")));
    acp_run(a, ACP_WORKING);
    acp_run(a, ACP_READY);
    CHECK_STR(last_note(acp_transcript(a), NOTE_ASSISTANT), S("servers: linear=linear-mcp KEY=v"));
    acp_stop(a);
    a = acp_start("fake", argv, NULL, &env, NULL, NULL, NULL);
    acp_set_mcp(a, S("{\"not\": \"a list\"}"));
    acp_run(a, ACP_READY);
    CHECK_EQ(acp_state(a), ACP_READY);
    CHECK(acp_prompt(a, S("mcp servers"), S("")));
    acp_run(a, ACP_WORKING);
    acp_run(a, ACP_READY);
    CHECK_STR(last_note(acp_transcript(a), NOTE_ASSISTANT), S("servers: "));
    acp_stop(a);
}

TEST(ai_external_agent_cannot_write_a_file) {
    ToolEnv env = {.root = world(), .mode = TOOL_MODE_PLAN};
    char *argv[] = {REV_FAKE_ACP, NULL};
    AcpAgent *a = acp_start("fake", argv, NULL, &env, NULL, NULL, NULL);
    acp_run(a, ACP_READY);
    // "edit" reads a.txt through Rev, asks, then writes it back changed.
    CHECK(acp_prompt(a, S("edit"), S("")));
    for (int i = 0; i < 6; i++) {
        acp_run(a, ACP_READY);
        const AcpQuestion *q = acp_question(a);
        if (!q->request) break;
        acp_answer(a, q->count ? q->options[0].id : NULL);
    }
    // The agent says what became of its writes: Rev refused them.
    CHECK(str_starts_with(last_note(acp_transcript(a), NOTE_ASSISTANT), S("wrote: no")));
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    CHECK(os_read_file(scratch.arena,
                       str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/a.txt", world())),
                       &text));
    CHECK_STR(text, S("line one\nline 2\nline three\n"));
    scratch_end(scratch);
    acp_stop(a);
}

TEST(ai_external_agent_that_is_not_there_fails) {
    ToolEnv env = {.root = world(), .mode = TOOL_MODE_PLAN};
    char *argv[] = {"/nonexistent/rev-no-such-agent", NULL};
    AcpAgent *a = acp_start("missing", argv, NULL, &env, NULL, NULL, NULL);
    acp_run(a, ACP_READY);
    CHECK_EQ(acp_state(a), ACP_FAILED);
    CHECK(acp_error(a)[0] != 0);
    CHECK(!acp_prompt(a, S("hello"), S("")));
    acp_stop(a);
}

// --- finding Claude Agent --------------------------------------------------------------------

TEST(install_picks_a_settled_release) {
    Arena *a = arena_new(0);
#define D "\"digest\":\"sha256:e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855\""
#define U "\"browser_download_url\":\"https://x/y\""
    Str json =
        S("[{\"tag_name\":\"v5\",\"draft\":false,\"prerelease\":false,\"published_at\":"
          "\"2026-12-07T00:00:00Z\",\"assets\":[{\"name\":\"s-mac.zip\"," D "," U "}]},"
          "{\"tag_name\":\"v4\",\"draft\":false,\"prerelease\":true,\"published_at\":"
          "\"2026-12-01T00:00:00Z\",\"assets\":[{\"name\":\"s-mac.zip\"," D "," U "}]},"
          "{\"tag_name\":\"v3\",\"draft\":false,\"prerelease\":false,\"published_at\":"
          "\"2026-11-01T00:00:00Z\",\"assets\":[{\"name\":\"s-mac.zip\"," U "}]},"
          "{\"tag_name\":\"../v2\",\"draft\":false,\"prerelease\":false,\"published_at\":"
          "\"2026-10-02T00:00:00Z\",\"assets\":[{\"name\":\"s-mac.zip\"," D "," U "}]},"
          "{\"tag_name\":\"v1\",\"draft\":false,\"prerelease\":false,\"published_at\":"
          "\"2026-10-01T00:00:00Z\",\"assets\":[{\"name\":\"s-mac-28.zip\"," D "," U
          "},{\"name\":\"s-mac-27.zip\"," D "," U "},{\"name\":\"s-linux.zip\"," D "," U "}]}]");
    // Too recent, a preview, without a digest, and with a name that climbs out
    // of its folder: the last one is left.
    ReleaseAsset r;
    const JsonValue *v = json_parse(a, json, NULL);
    CHECK(v && install_pick_release(v, S("2026-12-05T00:00:00Z"), a, "s-mac", ".zip", &r));
    CHECK_STR(r.version, S("v1"));
    CHECK_STR(r.name, S("s-mac-28.zip"));
    CHECK(install_pick_release(v, S("2026-12-08T00:00:00Z"), a, "s-mac", ".zip", &r));
    CHECK_STR(r.version, S("v5"));
    CHECK(!install_pick_release(v, S("2026-12-08T00:00:00Z"), a, "s-windows", ".zip", &r));
    CHECK(!install_pick_release(NULL, S("2026-12-08T00:00:00Z"), a, "s", ".zip", &r));
    // Programs published as they are, one per system and architecture.
    json = S("[{\"tag_name\":\"v0.2.4\",\"draft\":false,\"prerelease\":false,\"published_at\":"
             "\"2026-11-17T00:00:00Z\",\"assets\":[{\"name\":\"agent_checksums.txt\"," D "," U
             "},{\"name\":\"agent_darwin_amd64\"," D "," U "},{\"name\":\"agent_darwin_arm64\"," D
             "," U "},{\"name\":\"agent_linux_arm64\"," D "," U "}]}]");
    v = json_parse(a, json, NULL);
    CHECK(install_pick_release(v, S("2026-12-08T00:00:00Z"), a, "agent_darwin_arm64", "", &r));
    CHECK_STR(r.name, S("agent_darwin_arm64"));
    CHECK(install_pick_release(v, S("2026-12-08T00:00:00Z"), a, "agent_darwin_amd64", "", &r));
    CHECK_STR(r.name, S("agent_darwin_amd64"));
    CHECK(!install_pick_release(v, S("2026-12-08T00:00:00Z"), a, "agent_linux_amd64", "", &r));
#undef D
#undef U
    arena_free(a);
}

static InstallState install_run(Installer *in, char *progress, usize cap) {
    InstallState state;
    u64 start = os_now_ns();
    while ((state = install_poll(in, progress, cap)) == INSTALL_WORKING &&
           os_now_ns() - start < 20000000000ull)
        os_sleep_ms(1);
    return state;
}

// Without leave to download, only what is already there is used: nothing is fetched.
TEST(install_uses_a_copy_downloaded_before_and_fetches_nothing_unasked) {
    CHECK(install_knows("claude-agent-acp") && !install_knows("something-else"));
    char data[TEST_TEMP_PATH_MAX];
    test_temp_path(data, "rev-install-test-XXXXXX");
    CHECK(mkdtemp(data) != NULL);
    setenv("REV_IGNORE_INSTALLED_PROGRAMS", "1", 1); // whatever this machine has in its PATH
    char progress[256];
    Installer *in = install_start("claude-agent-acp", data, NULL, false, NULL, NULL);
    CHECK_EQ(install_run(in, progress, sizeof progress), INSTALL_FAILED);
    CHECK_STR(str_from_cstr(progress), S("not installed"));
    install_free(in);
    // A version's folder holds the command to run, written last.
    sh("d='%s/programs/claude-agent-acp/v1' && mkdir -p \"$d\" && "
       "printf '[\"/bin/echo\"]' > \"$d/rev.json\"",
       data);
    in = install_start("claude-agent-acp", data, NULL, false, NULL, NULL);
    CHECK_EQ(install_run(in, progress, sizeof progress), INSTALL_READY);
    char *const *command = install_command(in);
    CHECK(command && command[0] && strcmp(command[0], "/bin/echo") == 0 && !command[1]);
    install_free(in);
    // A folder whose program is gone is not used.
    sh("printf '[\"/nonexistent/rev-gone\"]' > '%s/programs/claude-agent-acp/v1/rev.json'", data);
    in = install_start("claude-agent-acp", data, NULL, false, NULL, NULL);
    CHECK_EQ(install_run(in, progress, sizeof progress), INSTALL_FAILED);
    install_free(in);
    unsetenv("REV_IGNORE_INSTALLED_PROGRAMS");
}

// --- when things were said, and where the agent is ---------------------------------------------

TEST(ai_transcript_notes_say_when) {
    Transcript t = {0};
    i64 before = os_wall_ms();
    Note *n = transcript_add(&t, NOTE_USER, S("go"));
    i64 after = os_wall_ms();
    CHECK(n->at >= before && n->at <= after);
    CHECK_EQ(n->until, n->at);
    transcript_add(&t, NOTE_ASSISTANT, S("on"));
    t.notes.items[1].at = t.notes.items[1].until = 1000;
    transcript_append(&t, NOTE_ASSISTANT, S(" it"));
    CHECK_EQ(t.notes.items[1].at, 1000);
    CHECK(t.notes.items[1].until >= before);
    // A clock that went back leaves a note that ends before it began: not so.
    Note late = {.at = os_wall_ms() + 3600000};
    note_touch(&late);
    CHECK_EQ(late.until, late.at);
    transcript_clear(&t);
}

TEST(ai_transcript_turn_from_the_message_to_its_last_note) {
    Transcript t = {0};
    transcript_add(&t, NOTE_USER, S("first"));
    transcript_add(&t, NOTE_TOOL, S("read_file a.c"));
    transcript_add(&t, NOTE_ASSISTANT, S("done"));
    transcript_change(&t, "follow", S("off"), S("on"), S("Follow on"));
    transcript_add(&t, NOTE_USER, S("second"));
    transcript_add(&t, NOTE_ASSISTANT, S("ok"));
    static const i64 at[] = {1000, 2000, 5000, 90000, 100000, 0};
    static const i64 until[] = {1000, 9000, 6000, 90000, 100000, 0};
    for (usize i = 0; i < t.notes.len; i++) {
        t.notes.items[i].at = at[i];
        t.notes.items[i].until = until[i];
    }
    i64 start = -1, end = -1;
    // The call ended last; the mark of the change is no part of the turn.
    CHECK(transcript_turn(&t, 0, &start, &end));
    CHECK_EQ(start, 1000);
    CHECK_EQ(end, 9000);
    // An answer that says nothing of when: no turn to tell of.
    CHECK(!transcript_turn(&t, 4, &start, &end));
    CHECK(!transcript_turn(&t, 1, &start, &end)); // not a message of the person's
    CHECK(!transcript_turn(&t, 9, &start, &end));
    t.notes.items[0].at = 0;
    CHECK(!transcript_turn(&t, 0, &start, &end));
    transcript_clear(&t);
}

TEST(ai_transcript_told_again_keeps_the_times_kept) {
    Transcript kept = {0}, told = {0};
    transcript_add(&kept, NOTE_USER, S("hello"))->at = 1000;
    transcript_add(&kept, NOTE_ASSISTANT, S("hi"))->at = 2000;
    kept.notes.items[1].until = 2500;
    transcript_add(&kept, NOTE_ASSISTANT, S("more"))->at = 3000;
    transcript_add(&told, NOTE_USER, S("hello"));
    transcript_add(&told, NOTE_ASSISTANT, S("hi"));
    transcript_add(&told, NOTE_ASSISTANT, S("other"));
    transcript_add(&told, NOTE_ASSISTANT, S("past the end"));
    u64 revision = told.revision;
    transcript_take_times(&told, &kept);
    CHECK(told.revision > revision);
    CHECK_EQ(told.notes.items[0].at, 1000);
    CHECK_EQ(told.notes.items[1].at, 2000);
    CHECK_EQ(told.notes.items[1].until, 2500);
    CHECK_EQ(told.notes.items[2].at, 0);
    CHECK_EQ(told.notes.items[2].until, 0);
    CHECK_EQ(told.notes.items[3].at, 0);
    transcript_clear(&kept);
    transcript_clear(&told);
}

static Str ai_day(i32 year, i32 mon, i32 mday, i32 wday, i32 ty, i32 tm_, i32 td) {
    static char out[64];
    struct tm day = {.tm_year = year - 1900, .tm_mon = mon - 1, .tm_mday = mday, .tm_wday = wday};
    struct tm today = {.tm_year = ty - 1900, .tm_mon = tm_ - 1, .tm_mday = td};
    when_day(&day, &today, out, sizeof out);
    return str_from_cstr(out);
}

TEST(ai_when_day_names) {
    CHECK_STR(ai_day(2026, 12, 16, 3, 2026, 12, 16), S("Today"));
    CHECK_STR(ai_day(2026, 12, 15, 2, 2026, 12, 16), S("Yesterday"));
    CHECK_STR(ai_day(2026, 12, 14, 1, 2026, 12, 16), S("Monday 14 December"));
    // Across the end of a month and of a year.
    CHECK_STR(ai_day(2026, 2, 28, 6, 2026, 3, 1), S("Yesterday"));
    CHECK_STR(ai_day(2024, 2, 28, 3, 2024, 3, 1), S("Wednesday 28 February"));
    CHECK_STR(ai_day(2026, 12, 31, 4, 2027, 1, 1), S("Yesterday"));
    CHECK_STR(ai_day(2025, 12, 30, 2, 2027, 1, 1), S("Tuesday 30 December 2025"));
    CHECK_STR(ai_day(2026, 1, 1, 4, 2026, 12, 16), S("Thursday 1 January"));
    // A day after today, from a clock put back, is named as any other.
    CHECK_STR(ai_day(2026, 12, 17, 4, 2026, 12, 16), S("Thursday 17 December"));
}

static Str ai_length(i64 ms) {
    static char out[32];
    when_length(ms, out, sizeof out);
    return str_from_cstr(out);
}

TEST(ai_when_length_names) {
    CHECK_STR(ai_length(-5), S("0.0 s"));
    CHECK_STR(ai_length(420), S("0.4 s"));
    CHECK_STR(ai_length(9999), S("9.9 s"));
    CHECK_STR(ai_length(10000), S("10 s"));
    CHECK_STR(ai_length(59999), S("59 s"));
    CHECK_STR(ai_length(60000), S("1 min"));
    CHECK_STR(ai_length(3599999), S("59 min"));
    CHECK_STR(ai_length(3600000), S("1 h"));
    CHECK_STR(ai_length(3600000 + 5 * 60000), S("1 h 5 min"));
    CHECK_STR(ai_length(86399999), S("23 h 59 min"));
    CHECK_STR(ai_length(86400000), S("1 day"));
    CHECK_STR(ai_length(3 * 86400000ll + 5), S("3 days"));
}

PROP(ai_transcript_prop_turn_ends_at_its_latest_note, 300) {
    Transcript t = {0};
    u32 n = 0;
    while (prop_more(p, &n, 1, 12)) {
        NoteKind kind = (NoteKind)prop_u32(p, NOTE_INFO);
        Note *note = transcript_add(&t, kind, S("x"));
        if (kind == NOTE_INFO && prop_bool(p)) snprintf(note->id, sizeof note->id, "change:mode");
        note->at = prop_bool(p) ? 0 : (i64)prop_u32(p, 100000);
        note->until = note->at + (i64)prop_u32(p, 5000);
        prop_note(p, "%s at %lld until %lld", note_is_change(note) ? "change" : "note",
                  (long long)note->at, (long long)note->until);
    }
    for (usize u = 0; u < t.notes.len; u++) {
        i64 start = 0, end = 0, want = 0;
        bool user = t.notes.items[u].kind == NOTE_USER;
        for (usize i = u + 1; user && i < t.notes.len; i++) {
            const Note *x = &t.notes.items[i];
            if (x->kind == NOTE_USER) break;
            if (!note_is_change(x) && x->until > want) want = x->until;
            if (!note_is_change(x) && x->at > want) want = x->at;
        }
        bool turn = transcript_turn(&t, u, &start, &end);
        PROP_CHECK_EQ(turn, user && t.notes.items[u].at > 0 && want > 0);
        if (turn) {
            PROP_CHECK_EQ(start, t.notes.items[u].at);
            PROP_CHECK_EQ(end, want);
        }
    }
    transcript_clear(&t);
}

// The place a tool call's locations name, from their JSON.
static bool location_of(const char *json, Str *path, u32 *line) {
    static Arena *arena;
    if (!arena) arena = arena_new(KB(16));
    const JsonValue *v = json_parse(arena, str_from_cstr(json), NULL);
    return acp_tool_location(v, path, line);
}

TEST(acp_tool_location_is_the_last_one_that_names_a_file) {
    Str path;
    u32 line;
    CHECK(location_of("[{\"path\":\"/p/a.c\",\"line\":3},{\"path\":\"/p/b.c\",\"line\":12}]", &path,
                      &line));
    CHECK_STR(path, S("/p/b.c"));
    CHECK_EQ(line, 12);
    // One without a path, or with one that is no text, is passed over.
    CHECK(
        location_of("[{\"path\":\"/p/a.c\",\"line\":3},{\"line\":9},{\"path\":7},{\"path\":\"\"}]",
                    &path, &line));
    CHECK_STR(path, S("/p/a.c"));
    CHECK_EQ(line, 3);
    CHECK(location_of("[{\"path\":\"/p/a.c\"}]", &path, &line));
    CHECK_EQ(line, 0);
}

TEST(acp_tool_location_takes_only_a_line_number_for_a_line) {
    Str path;
    u32 line;
    CHECK(location_of("[{\"path\":\"a\",\"line\":1}]", &path, &line));
    CHECK_EQ(line, 1);
    CHECK(location_of("[{\"path\":\"a\",\"line\":4294967295}]", &path, &line));
    CHECK_EQ(line, UINT32_MAX);
    static const char *const none[] = {
        "[{\"path\":\"a\",\"line\":0}]",          "[{\"path\":\"a\",\"line\":-4}]",
        "[{\"path\":\"a\",\"line\":4294967296}]", "[{\"path\":\"a\",\"line\":\"12\"}]",
        "[{\"path\":\"a\",\"line\":null}]",
    };
    for (usize i = 0; i < ARRAY_LEN(none); i++) {
        CHECK(location_of(none[i], &path, &line));
        CHECK_EQ(line, 0);
    }
}

TEST(acp_tool_location_of_what_is_no_list_of_places_is_none) {
    Str path;
    u32 line;
    static const char *const none[] = {
        "[]", "{}", "null", "\"/p/a.c\"", "{\"path\":\"/p/a.c\"}", "[\"/p/a.c\"]", "[[]]", "[7]",
    };
    for (usize i = 0; i < ARRAY_LEN(none); i++) CHECK(!location_of(none[i], &path, &line));
    CHECK(!acp_tool_location(NULL, &path, &line));
}

TEST(acp_tool_visit_by_kind) {
    CHECK_EQ(acp_tool_visit(S("read")), TOOL_VISIT_READ);
    CHECK_EQ(acp_tool_visit(S("edit")), TOOL_VISIT_WRITE);
    CHECK_EQ(acp_tool_visit(S("delete")), TOOL_VISIT_WRITE);
    CHECK_EQ(acp_tool_visit(S("move")), TOOL_VISIT_WRITE);
    static const char *const at[] = {"search", "execute", "think", "fetch", "other", "", "Read"};
    for (usize i = 0; i < ARRAY_LEN(at); i++)
        CHECK_EQ(acp_tool_visit(str_from_cstr(at[i])), TOOL_VISIT_AT);
}

// The path of the last diff of a tool call's content, or "" when it shows none.
static Str diff_path_of(const char *json, Arena *arena) {
    const JsonValue *v = json_parse(arena, str_from_cstr(json), NULL);
    Str p = S("");
    return acp_tool_diff_path(v, &p) ? p : S("");
}

TEST(acp_tool_diff_path_is_the_last_diff_with_a_path) {
    Arena *a = arena_new(KB(16));
    CHECK_STR(diff_path_of("[{\"type\":\"diff\",\"path\":\"/p/a.c\",\"newText\":\"x\"}]", a),
              S("/p/a.c"));
    CHECK_STR(diff_path_of("[{\"type\":\"diff\",\"path\":\"/p/a.c\"},{\"type\":\"content\"},"
                           "{\"type\":\"diff\",\"path\":\"/p/b.c\"},{\"type\":\"diff\"}]",
                           a),
              S("/p/b.c"));
    static const char *const none[] = {
        "[]",
        "null",
        "{\"type\":\"diff\",\"path\":\"/p/a.c\"}",
        "[{\"type\":\"content\",\"path\":\"/p/a.c\"}]",
        "[{\"type\":\"diff\",\"path\":\"\"}]",
        "[{\"type\":\"diff\",\"path\":7}]",
        "[{\"path\":\"/p/a.c\"}]",
    };
    for (usize i = 0; i < ARRAY_LEN(none); i++) CHECK_STR(diff_path_of(none[i], a), S(""));
    arena_free(a);
}

PROP(acp_prop_tool_location_is_the_last_that_names_a_file, 200) {
    Arena *arena = arena_new(KB(16));
    ByteBuf json = {0};
    JsonWriter w = json_writer(&json);
    json_begin_array(&w);
    Str want_path = S("");
    u32 want_line = 0, count = 0;
    bool any = false;
    while (prop_more(p, &count, 3, 6)) {
        u32 kind = prop_pick(p, 5);
        if (kind == 0) {
            json_write_str(&w, S("not a place"));
            continue;
        }
        json_begin_object(&w);
        Str path = kind == 1 ? S("") : str_fmt(arena, "/p/f%u.c", prop_u32(p, 9));
        if (kind != 2) {
            json_key(&w, "path");
            json_write_str(&w, path);
        }
        i64 line = prop_i64(p, -3, 5000000000ll);
        bool with_line = prop_bool(p);
        if (with_line) {
            json_key(&w, "line");
            json_write_raw(&w, str_fmt(arena, "%lld", (long long)line));
        }
        json_end_object(&w);
        if (kind != 2 && path.len) {
            any = true;
            want_path = path;
            want_line = with_line && line > 0 && line <= (i64)UINT32_MAX ? (u32)line : 0;
        }
    }
    json_end_array(&w);
    Str text = str_dup(arena, (Str){(const char *)json.items, json.len});
    array_free(&json);
    prop_note(p, "locations: %.*s", STR_ARG(text));
    const JsonValue *v = json_parse(arena, text, NULL);
    PROP_CHECK(v != NULL);
    Str path = S("");
    u32 line = 0;
    bool found = acp_tool_location(v, &path, &line);
    PROP_CHECK_EQ(found, any);
    if (found && any) {
        PROP_CHECK_STR(path, want_path);
        PROP_CHECK_EQ(line, want_line);
    }
    arena_free(arena);
}

static const char *fmt_input(const char *format, const char *dir) {
    static char out[4200];
    snprintf(out, sizeof out, format, dir);
    return out;
}

// What the visit callback of a ToolEnv heard.
typedef struct Visits {
    char path[256];
    u32 line, lines, count;
    ToolVisit how;
} Visits;

static void heard(void *user, const char *path, u32 line, u32 lines, ToolVisit how) {
    Visits *v = user;
    snprintf(v->path, sizeof v->path, "%s", path);
    v->line = line, v->lines = lines, v->how = how;
    v->count++;
}

TEST(ai_tools_say_which_file_the_agent_reads) {
    Visits v = {0};
    ToolEnv env = {.root = world(), .mode = TOOL_MODE_PLAN, .visit = heard, .user = &v};
    bool failed;
    call(&env, "read_file", "{\"path\":\"sub/b.txt\",\"first_line\":2,\"line_count\":1}", &failed);
    CHECK(!failed);
    CHECK_EQ(v.count, 1);
    CHECK_STR(str_from_cstr(v.path), S("sub/b.txt"));
    CHECK_EQ(v.line, 2);
    CHECK_EQ(v.lines, 1);
    CHECK_EQ(v.how, TOOL_VISIT_READ);
    // An absolute path inside the folder is told relative to it; no line is the first.
    call(&env, "read_file", fmt_input("{\"path\":\"%s/a.txt\"}", world()), &failed);
    CHECK_EQ(v.count, 2);
    CHECK_STR(str_from_cstr(v.path), S("a.txt"));
    CHECK_EQ(v.line, 1);
    CHECK_EQ(v.lines, 0);
    // Nothing outside the folder, nor what is not a read, is told.
    call(&env, "read_file", "{\"path\":\"../x.txt\"}", &failed);
    call(&env, "read_file", "{\"path\":\"/etc/hosts\"}", &failed);
    call(&env, "search", "{\"query\":\"line\"}", &failed);
    call(&env, "list_files", "{}", &failed);
    CHECK_EQ(v.count, 2);
}

TEST(ai_tool_relative_is_inside_the_folder_or_nothing) {
    Arena *a = arena_new(KB(16));
    const char *root = world();
    CHECK_STR(str_from_cstr(tool_relative(root, S("sub/b.txt"), a)), S("sub/b.txt"));
    CHECK_STR(str_from_cstr(tool_relative(root, S("./sub//b.txt"), a)), S("sub/b.txt"));
    CHECK_STR(str_from_cstr(tool_relative(root, str_fmt(a, "%s/a.txt", root), a)), S("a.txt"));
    CHECK(tool_relative(root, S(""), a) == NULL);
    CHECK(tool_relative(root, S("."), a) == NULL);
    CHECK(tool_relative(root, S("../a.txt"), a) == NULL);
    CHECK(tool_relative(root, S("/etc/hosts"), a) == NULL);
    CHECK(tool_relative(root, S(".git/config"), a) == NULL);
    arena_free(a);
}

// A link is followed to where it leads: out of the folder, or into the repository's own
// files, it is refused like the path written out; elsewhere in the folder it is read.
TEST(tool_resolve_follows_links_to_what_they_reach) {
    char made[TEST_TEMP_PATH_MAX];
    test_temp_path(made, "rev-ai-links-XXXXXX");
    CHECK(mkdtemp(made) != NULL);
    char root[4096]; // what realpath may write
    CHECK(realpath(made, root) != NULL);
    sh("cd '%s' && mkdir -p .git sub && printf 'secret\\n' > .git/config && "
       "printf 'plain\\n' > sub/b.txt && ln -s .git/config notes && ln -s .git inner && "
       "ln -s /etc outside && ln -s sub/b.txt near",
       root);
    Arena *a = arena_new(KB(64));
    const char *error = NULL;
    CHECK(tool_resolve(root, S("sub/b.txt"), a, &error) != NULL);
    CHECK(tool_resolve(root, S("near"), a, &error) != NULL);
    error = NULL;
    CHECK(tool_resolve(root, S("notes"), a, &error) == NULL);
    CHECK(error != NULL);
    error = NULL;
    CHECK(tool_resolve(root, S("inner/config"), a, &error) == NULL);
    CHECK(error != NULL);
    error = NULL;
    CHECK(tool_resolve(root, S("outside/hosts"), a, &error) == NULL);
    CHECK(error != NULL);
    CHECK(tool_resolve(root, S(".git/config"), a, &error) == NULL);
    CHECK(tool_resolve(root, S("../x"), a, &error) == NULL);
    arena_free(a);
}

// A revision that begins with a dash names no commit: git is not given it, whose grep would
// read it as an option.
TEST(ai_tools_search_refuses_a_revision_that_is_an_option) {
    char written[TEST_TEMP_PATH_MAX];
    test_temp_path(written, "rev-ai-written");
    char rev[TEST_TEMP_PATH_MAX + 16];
    snprintf(rev, sizeof rev, "--output=%s", written);
    ToolEnv env = {.root = world(), .rev = rev, .mode = TOOL_MODE_PLAN};
    bool failed = false;
    call(&env, "search", "{\"query\": \"alpha\"}", &failed);
    CHECK(failed);
    CHECK(!os_file_info(written).exists);
}
