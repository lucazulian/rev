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
    char made[] = "/tmp/rev-ai-test-XXXXXX";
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
    char data[] = "/tmp/rev-install-test-XXXXXX";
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
