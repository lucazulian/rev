// ai/tools: the tools of Rev's own agent (see tools.h). Each call runs git, or reads a file.
#include "ai/tools.h"

#include "base/utf8.h"
#include "platform/os.h"
#include "platform/process.h"

#include <limits.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const AiTool k_tools[] = {
    {S("list_files"),
     S("Lists the files of the repository being reviewed, as paths relative to its top. Call "
       "it to find out what exists before reading."),
     S("{\"type\":\"object\",\"properties\":{\"folder\":{\"type\":\"string\",\"description\":"
       "\"Only files below this folder, for example src/app. Leave out for the whole "
       "repository.\"}},\"additionalProperties\":false}")},
    {S("read_file"),
     S("Returns the text of a file of the repository as it is after the changes being "
       "reviewed, each line with its number in front. For a long file, read a range of lines."),
     S("{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\",\"description\":"
       "\"Path relative to the top of the repository.\"},\"first_line\":{\"type\":\"integer\","
       "\"description\":\"First line to return, counting from 1.\"},\"line_count\":{\"type\":"
       "\"integer\",\"description\":\"How many lines to return.\"}},\"required\":[\"path\"],"
       "\"additionalProperties\":false}")},
    {S("search"),
     S("Searches the text of every file of the repository and returns the matching lines as "
       "path:line:text. Call it to find where a name is defined or used."),
     S("{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\",\"description\":"
       "\"Text to look for, or an extended regular expression when regex is true.\"},"
       "\"regex\":{\"type\":\"boolean\"},\"case_sensitive\":{\"type\":\"boolean\"},\"folder\":"
       "{\"type\":\"string\",\"description\":\"Only files below this folder.\"}},\"required\":"
       "[\"query\"],\"additionalProperties\":false}")},
};

const char *tool_mode_name(ToolMode m) {
    static const char *const names[] = {"ask", "auto", "plan"};
    return m < TOOL_MODE_COUNT ? names[m] : "plan";
}

bool tool_mode_parse(Str name, ToolMode *out) {
    for (u32 m = 0; m < TOOL_MODE_COUNT; m++)
        if (str_eq(name, str_from_cstr(tool_mode_name((ToolMode)m)))) {
            *out = (ToolMode)m;
            return true;
        }
    return false;
}

u32 tools_offered(const ToolEnv *env, AiTool *out, u32 cap) {
    (void)env;
    u32 n = 0;
    for (usize i = 0; i < ARRAY_LEN(k_tools) && n < cap; i++) out[n++] = k_tools[i];
    return n;
}

bool tool_needs_approval(const ToolEnv *env, Str name) {
    return str_eq(name, S("run_command")) && (env->mode == TOOL_MODE_ASK || env->unconfined);
}

const AiTool *tools_builtin(u32 *count) {
    *count = (u32)ARRAY_LEN(k_tools);
    return k_tools;
}

bool tools_is_builtin(Str name) {
    for (usize i = 0; i < ARRAY_LEN(k_tools); i++)
        if (str_eq(name, k_tools[i].name)) return true;
    return false;
}

static bool is_dot_git(Str part) {
    return part.len == 4 && part.ptr[0] == '.' && (part.ptr[1] | 0x20) == 'g' &&
           (part.ptr[2] | 0x20) == 'i' && (part.ptr[3] | 0x20) == 't';
}

static bool inside(const char *path, const char *root) {
    usize n = strlen(root);
    return !strncmp(path, root, n) && (path[n] == 0 || path[n] == '/');
}

// Whether a path below the folder goes through the repository's own files.
static bool through_dot_git(Str below) {
    while (below.len) {
        usize slash = MIN(str_find_char(below, '/'), below.len);
        if (is_dot_git(str_sub(below, 0, slash))) return true;
        below = str_sub(below, MIN(slash + 1, below.len), below.len);
    }
    return false;
}

char *tool_resolve(const char *root, Str path, Arena *arena, const char **error) {
    char real_root[PATH_MAX], real[PATH_MAX];
    *error = NULL;
    if (!path.len || path.len > 2000 || memchr(path.ptr, 0, path.len)) {
        *error = "not a usable path";
        return NULL;
    }
    if (!realpath(root, real_root)) {
        *error = "the project folder cannot be read";
        return NULL;
    }
    // An absolute path is fine when it names something in the project.
    Str r = str_from_cstr(root), rr = str_from_cstr(real_root);
    if (path.ptr[0] == '/') {
        Str base = str_starts_with(path, rr) ? rr : r;
        if (!str_starts_with(path, base) || (path.len > base.len && path.ptr[base.len] != '/')) {
            *error = "this path is outside the project";
            return NULL;
        }
        path = str_sub(path, base.len, path.len);
    }
    ByteBuf out = {0};
    array_append(&out, (const u8 *)real_root, rr.len);
    while (path.len) {
        usize slash = MIN(str_find_char(path, '/'), path.len);
        Str part = str_sub(path, 0, slash);
        path = str_sub(path, slash + 1, path.len);
        if (!part.len || str_eq(part, S("."))) continue;
        if (str_eq(part, S(".."))) {
            *error = "a path cannot go up with ..";
        } else if (is_dot_git(part)) {
            *error = "the repository's own files are not available";
        }
        if (*error) {
            array_free(&out);
            return NULL;
        }
        array_push(&out, '/');
        array_append(&out, (const u8 *)part.ptr, part.len);
    }
    char *abs = str_cstr(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    // A link may lead anywhere: where the path really ends up is what counts.
    // For a file that does not exist yet, the folders that do are checked.
    char *probe = str_cstr(arena, str_from_cstr(abs));
    for (;;) {
        if (realpath(probe, real)) {
            if (!inside(real, real_root)) {
                *error = "this path leaves the project through a link";
                return NULL;
            }
            // A link inside the folder may still lead to .git, which no name was allowed to.
            if (through_dot_git(str_from_cstr(real + strlen(real_root)))) {
                *error = "the repository's own files are not available";
                return NULL;
            }
            return abs;
        }
        char *slash = strrchr(probe, '/');
        if (!slash || slash == probe) break;
        *slash = 0;
    }
    *error = "this path cannot be checked";
    return NULL;
}

const char *tool_replace(Arena *arena, Str text, Str old, Str new_text, bool all, Str *out) {
    if (!old.len) return "old_text is empty: to write a whole file use write_file";
    usize count = 0;
    for (usize at = 0; at + old.len <= text.len;) {
        usize hit = str_find(str_sub(text, at, text.len), old);
        if (hit == STR_NPOS) break;
        count++;
        at += hit + old.len;
    }
    if (!count)
        return "old_text was not found: it has to match the file exactly, spaces and line "
               "breaks included. Read the file again.";
    if (count > 1 && !all)
        return "old_text occurs more than once: include more of the lines around it, or set "
               "replace_all";
    ByteBuf b = {0};
    for (usize at = 0;;) {
        usize hit =
            at + old.len <= text.len ? str_find(str_sub(text, at, text.len), old) : STR_NPOS;
        if (hit == STR_NPOS) {
            array_append(&b, (const u8 *)text.ptr + at, text.len - at);
            break;
        }
        array_append(&b, (const u8 *)text.ptr + at, hit);
        array_append(&b, (const u8 *)new_text.ptr, new_text.len);
        at += hit + old.len;
    }
    *out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return NULL;
}

// --- calls --------------------------------------------------------------------------------


bool tool_path_ok(Str path) {
    if (!path.len || path.len > 4000 || path.ptr[0] == '/' || path.ptr[0] == '-') return false;
    for (usize i = 0; i < path.len; i++) {
        u8 c = (u8)path.ptr[i];
        // A colon would name another revision; a control character has no place in a path.
        if (c < ' ' || c == 127 || c == ':') return false;
    }
    Str rest = path;
    while (rest.len) {
        usize slash = MIN(str_find_char(rest, '/'), rest.len);
        Str part = str_sub(rest, 0, slash);
        if (str_eq(part, S("..")) || is_dot_git(part)) return false;
        rest = str_sub(rest, MIN(slash + 1, rest.len), rest.len);
    }
    return true;
}

const char *tool_file_text(const ToolEnv *env, const char *abs, Arena *arena, Str *out,
                           bool *exists) {
    *exists = true;
    if (env->open_text && env->open_text(env->user, abs, arena, out)) return NULL;
    struct stat st;
    if (stat(abs, &st) != 0) {
        *exists = false;
        *out = S("");
        return NULL;
    }
    if (!S_ISREG(st.st_mode)) return "that is not a file";
    if ((u64)st.st_size > MB(8)) return "the file is too large to read";
    if (!os_read_file(arena, abs, out)) return "the file could not be read";
    if (utf8_valid_prefix(*out) != out->len) return "the file is not text";
    return NULL;
}

// One call. What it needs of the environment is copied: the job may outlive the caller's.
struct ToolRun {
    Arena *arena;
    char *root, *rev;
    Str name;
    const JsonValue *input;
    ByteBuf result;
    bool is_error;
    // One state for the job and the caller: whoever finds the other was first frees the run.
    atomic_int state; // RunState
};

typedef enum RunState { RUN_WORKING, RUN_DONE, RUN_DROPPED } RunState;

// git's answer to one call: what a tool keeps of it is far smaller.
#define TOOL_GIT_MAX_OUTPUT MB(16)
#define TOOL_GIT_SECONDS 60

typedef struct ToolGit {
    int code; // git's exit code; -1 when it was stopped or could not be started
    Str out;
} ToolGit;

// git for one call, as workspace/git runs it, but stopped when it writes more than a tool
// could use, takes too long, or nobody waits for the call any more: a search of a large
// repository would otherwise hold a thread of the pool, and memory, for as long as it likes.
static ToolGit tool_git(ToolRun *run, const char *const *args) {
    u32 n = 0;
    while (args[n]) n++;
    const char **argv = arena_alloc_n(run->arena, const char *, n + 6);
    argv[0] = "git";
    argv[1] = "-c";
    argv[2] = "core.fsmonitor=false";
    argv[3] = "--no-optional-locks";
    argv[4] = "--literal-pathspecs";
    memcpy(argv + 5, args, n * sizeof *args);
    ToolGit r = {.code = -1};
    Process *p = process_start((char *const *)argv, run->root, NULL, NULL, NULL);
    if (!p) return r;
    channel_set_limit(process_channel(p), TOOL_GIT_MAX_OUTPUT);
    ByteBuf out = {0};
    u64 deadline = os_now_ns() + TOOL_GIT_SECONDS * 1000000000ull;
    bool stopped = false;
    while (channel_receive(process_channel(p), &out)) {
        stopped = out.len > TOOL_GIT_MAX_OUTPUT || os_now_ns() > deadline ||
                  atomic_load(&run->state) == RUN_DROPPED;
        if (stopped) break;
        os_sleep_ms(1);
    }
    int code = process_stop(p, stopped ? 0 : 10000);
    if (!stopped) {
        r.code = code;
        r.out = str_dup(run->arena, (Str){(char *)out.items, out.len});
    }
    array_free(&out);
    return r;
}

static void say(ToolRun *run, const char *fmt, ...) {
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n > 0) array_append(&run->result, (const u8 *)buf, MIN((usize)n, sizeof buf - 1));
}

static void fail_with(ToolRun *run, const char *why) {
    run->result.len = 0;
    say(run, "%s", why);
    run->is_error = true;
}

// At most `max` lines of text, each cut where the result would grow past its limit.
static u32 add_lines(ToolRun *run, Str text, u32 max, Str strip) {
    u32 n = 0;
    while (text.len && n < max && run->result.len < TOOL_MAX_RESULT) {
        usize nl = MIN(str_find_char(text, '\n'), text.len);
        Str line = str_sub(text, 0, nl);
        text = str_sub(text, MIN(nl + 1, text.len), text.len);
        if (strip.len && str_starts_with(line, strip)) line = str_sub(line, strip.len, line.len);
        line.len = MIN(line.len, 2000);
        line.len = utf8_valid_prefix(line);
        array_append(&run->result, (const u8 *)line.ptr, line.len);
        array_push(&run->result, '\n');
        n++;
    }
    return text.len ? n + 1 : n;
}

static void list_files(ToolRun *run) {
    Str folder = json_str(json_get(run->input, "folder"), S(""));
    if (folder.len && !tool_path_ok(folder)) {
        fail_with(run, "folder has to be a path inside the repository");
        return;
    }
    const char *args[10];
    u32 n = 0;
    if (run->rev) {
        // After --end-of-options ls-tree takes "--" for a path: the folder follows the commit.
        args[n++] = "ls-tree", args[n++] = "-r", args[n++] = "--name-only";
        args[n++] = "--end-of-options", args[n++] = run->rev;
    } else {
        args[n++] = "ls-files", args[n++] = "--";
    }
    if (folder.len) args[n++] = str_cstr(run->arena, folder);
    args[n] = NULL;
    ToolGit r = tool_git(run, args);
    if (r.code != 0) {
        fail_with(run, "the files could not be listed");
        return;
    }
    u32 lines = add_lines(run, r.out, TOOL_MAX_LISTED, S(""));
    if (!lines) say(run, "No files there.");
    if (lines > TOOL_MAX_LISTED) say(run, "(more files: name a folder)\n");
}

static void read_file(ToolRun *run) {
    const JsonValue *path = json_get(run->input, "path");
    if (!path || path->type != JSON_STRING) {
        fail_with(run, "path has to be a string");
        return;
    }
    Str text = S("");
    if (run->rev) {
        if (!tool_path_ok(path->string)) {
            fail_with(run, "path has to be a path inside the repository");
            return;
        }
        const char *spec =
            str_cstr(run->arena, str_fmt(run->arena, "%s:%.*s", run->rev, STR_ARG(path->string)));
        ToolGit r = tool_git(run, (const char *[]){"show", "--end-of-options", spec, NULL});
        if (r.code != 0) {
            fail_with(run, "there is no such file in what is being reviewed");
            return;
        }
        text = r.out;
        if (utf8_valid_prefix(text) != text.len) {
            fail_with(run, "the file is not text");
            return;
        }
    } else {
        const char *why = NULL;
        char *abs = tool_resolve(run->root, path->string, run->arena, &why);
        ToolEnv env = {.root = run->root};
        bool exists = false;
        if (abs) why = tool_file_text(&env, abs, run->arena, &text, &exists);
        if (!why && !exists) why = "there is no such file";
        if (why) {
            fail_with(run, why);
            return;
        }
    }
    i64 first = json_int(json_get(run->input, "first_line"), 1);
    i64 count = json_int(json_get(run->input, "line_count"), 0);
    // Kept where their sum is still a number: a model may name any.
    first = CLAMP(first, 1, (i64)UINT32_MAX);
    count = CLAMP(count, 0, (i64)UINT32_MAX);
    i64 no = 1;
    bool cut = false;
    while (text.len) {
        usize nl = MIN(str_find_char(text, '\n'), text.len);
        Str line = str_sub(text, 0, nl);
        text = str_sub(text, MIN(nl + 1, text.len), text.len);
        if (no >= first && (!count || no < first + count)) {
            if (run->result.len + line.len > TOOL_MAX_RESULT) {
                cut = true;
                break;
            }
            say(run, "%lld\t", (long long)no);
            array_append(&run->result, (const u8 *)line.ptr, line.len);
            array_push(&run->result, '\n');
        }
        no++;
    }
    if (cut) say(run, "(cut here: read the rest with first_line %lld)\n", (long long)no);
    if (!run->result.len) say(run, "(no lines there: the file has %lld)\n", (long long)no - 1);
}

static void search(ToolRun *run) {
    const JsonValue *query = json_get(run->input, "query");
    Str folder = json_str(json_get(run->input, "folder"), S(""));
    if (!query || query->type != JSON_STRING || !query->string.len) {
        fail_with(run, "query has to be a string that is not empty");
        return;
    }
    if (folder.len && !tool_path_ok(folder)) {
        fail_with(run, "folder has to be a path inside the repository");
        return;
    }
    const char *args[16];
    u32 n = 0;
    args[n++] = "grep", args[n++] = "-n", args[n++] = "-I";
    args[n++] = json_bool(json_get(run->input, "regex"), false) ? "-E" : "-F";
    if (!json_bool(json_get(run->input, "case_sensitive"), true)) args[n++] = "-i";
    args[n++] = "-e", args[n++] = str_cstr(run->arena, query->string);
    // The git of some systems does not take --end-of-options in grep: a revision that begins
    // with a dash, which names no commit, is not given to it at all.
    if (run->rev && run->rev[0] == '-') {
        fail_with(run, "there is no such commit to search");
        return;
    }
    if (run->rev) args[n++] = run->rev;
    args[n++] = "--";
    if (folder.len) args[n++] = str_cstr(run->arena, folder);
    args[n] = NULL;
    ToolGit r = tool_git(run, args);
    // git grep leaves with 1 when nothing matches.
    if (r.code != 0 && r.code != 1) {
        fail_with(run, "the search could not be run: check the expression");
        return;
    }
    Str strip = run->rev ? str_fmt(run->arena, "%s:", run->rev) : S("");
    u32 lines = add_lines(run, r.out, TOOL_MAX_HITS, strip);
    if (!lines) say(run, "No matches.");
    if (lines > TOOL_MAX_HITS) say(run, "(more matches: narrow the search)\n");
}

static void tool_job(void *arg) {
    ToolRun *run = arg;
    if (!run->input || run->input->type != JSON_OBJECT)
        fail_with(run, "the input has to be a JSON object");
    else if (str_eq(run->name, S("list_files")))
        list_files(run);
    else if (str_eq(run->name, S("read_file")))
        read_file(run);
    else if (str_eq(run->name, S("search")))
        search(run);
    else
        fail_with(run, "there is no such tool: this agent only reads");
    // Nobody waits for it any more: the job is the last to hold it.
    int working = RUN_WORKING;
    if (!atomic_compare_exchange_strong(&run->state, &working, RUN_DONE)) {
        array_free(&run->result);
        arena_free(run->arena);
    }
}

char *tool_relative(const char *root, Str path, Arena *arena) {
    char real_root[PATH_MAX];
    const char *why;
    char *abs = tool_resolve(root, path, arena, &why);
    if (!abs || !realpath(root, real_root)) return NULL;
    Str a = str_from_cstr(abs), r = str_from_cstr(real_root);
    if (!str_starts_with(a, r) || a.len <= r.len + 1 || a.ptr[r.len] != '/') return NULL;
    return abs + r.len + 1;
}

// Tells whoever follows the agent which file it is about to read, from the caller's thread:
// the job that reads runs on the pool, and the callback is not for it.
static void visit_read(const ToolEnv *env, const JsonValue *input) {
    const JsonValue *path = json_get(input, "path");
    if (!env->visit || !path || path->type != JSON_STRING) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *rel = tool_relative(env->root ? env->root : ".", path->string, scratch.arena);
    i64 first = json_int(json_get(input, "first_line"), 1);
    i64 count = json_int(json_get(input, "line_count"), 0);
    if (rel)
        env->visit(env->user, rel, (u32)CLAMP(first, 1, (i64)UINT32_MAX),
                   (u32)CLAMP(count, 0, (i64)UINT32_MAX), TOOL_VISIT_READ);
    scratch_end(scratch);
}

ToolRun *tool_start(const ToolEnv *env, Str name, const JsonValue *input) {
    Arena *arena = arena_new(KB(64));
    ToolRun *run = arena_alloc(arena, ToolRun);
    *run = (ToolRun){.arena = arena};
    run->root = str_cstr(arena, str_from_cstr(env->root ? env->root : "."));
    run->rev = env->rev && env->rev[0] ? str_cstr(arena, str_from_cstr(env->rev)) : NULL;
    run->name = str_dup(arena, name);
    // The input is the caller's: the job reads a copy.
    if (input) {
        ByteBuf text = {0};
        JsonWriter w = json_writer(&text);
        json_write_value(&w, input);
        Str error;
        run->input = json_parse(arena, str_dup(arena, (Str){(char *)text.items, text.len}), &error);
        array_free(&text);
    }
    if (run->input && run->input->type == JSON_OBJECT && str_eq(name, S("read_file")))
        visit_read(env, run->input);
    if (env->pool)
        pool_submit(env->pool, tool_job, run);
    else
        tool_job(run);
    return run;
}

bool tool_poll(ToolRun *run, Str *result, bool *is_error) {
    if (atomic_load(&run->state) != RUN_DONE) return false;
    *result = (Str){(const char *)run->result.items, run->result.len};
    *is_error = run->is_error;
    return true;
}

void tool_free(ToolRun *run) {
    if (!run) return;
    int working = RUN_WORKING;
    // Still working: the job frees it when it ends.
    if (atomic_compare_exchange_strong(&run->state, &working, RUN_DROPPED)) return;
    array_free(&run->result);
    arena_free(run->arena);
}

Str tool_summary(Arena *arena, Str name, const JsonValue *input) {
    static const char *const keys[] = {"path", "query", "folder", "command"};
    Str what = S("");
    for (usize i = 0; i < ARRAY_LEN(keys) && !what.len; i++)
        what = json_str(json_get(input, keys[i]), S(""));
    usize nl = MIN(str_find_char(what, '\n'), what.len);
    what = str_sub(what, 0, MIN(nl, 200));
    what.len = utf8_valid_prefix(what);
    return str_fmt(arena, "%.*s%s%.*s", (int)MIN(name.len, 100), name.ptr, what.len ? " " : "",
                   STR_ARG(what));
}
