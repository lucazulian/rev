// ai/tools: what Rev's own agent can do in a repository: list its files, read one, search
// them all. Headless.
//
// The agent of a review only reads. The files are those of a commit in a repository Rev
// keeps (a pull request's head), or those of a worktree (a local review). Every path a model
// names is confined to them. Nothing here writes a file or runs a command of the model's.
#ifndef REV_AI_TOOLS_H
#define REV_AI_TOOLS_H

#include "ai/provider.h"
#include "base/pool.h"

#define TOOL_MAX_RESULT KB(256)  // text handed back by one call
#define TOOL_MAX_WRITE MB(8)     // text an external agent writes in one call
#define TOOL_MAX_HITS 200        // lines of a search
#define TOOL_MAX_LISTED 2000     // names of a listing
#define TOOL_COMMAND_TIMEOUT 600 // seconds a command an external agent runs may take

// What an agent may do beyond reading. Rev's own agent has no tool that changes anything;
// the mode says what an external agent's commands may do.
typedef enum ToolMode {
    TOOL_MODE_ASK,  // commands run after the person says yes to each
    TOOL_MODE_AUTO, // commands run without asking, in the sandbox
    TOOL_MODE_PLAN, // nothing is changed or run (the default of a review)
    TOOL_MODE_COUNT,
} ToolMode;

const char *tool_mode_name(ToolMode m); // "ask", "auto", "plan"
bool tool_mode_parse(Str name, ToolMode *out);

// What an agent does at a file it is at (ToolEnv.visit).
typedef enum ToolVisit {
    TOOL_VISIT_AT,    // it says it works there
    TOOL_VISIT_READ,  // it reads it
    TOOL_VISIT_WRITE, // it is about to change it, or changes it
    TOOL_VISIT_WROTE, // it has changed it
} ToolVisit;

typedef struct ToolEnv {
    const char *root; // the folder the files are in, absolute: a worktree
    // When set, the files are read from this commit of the repository in `root` (which may
    // be bare) instead of from the folder.
    const char *rev;
    ThreadPool *pool; // where git runs; NULL: in the caller's thread
    void *user;
    // The text of a file as the person has it. False, or NULL: read it from disk.
    bool (*open_text)(void *user, const char *abs, Arena *arena, Str *out);
    // An external agent writes a file. Returns NULL, or why it cannot be done. NULL: it
    // cannot.
    const char *(*propose)(void *user, const char *abs, Str text);
    // What the person is reviewing and how to answer, quoted in the system prompt of Rev's
    // own agent. May be NULL.
    const char *brief;
    // The agent is at a file: it reads it, writes it, or says it works there (`how`). `path`
    // is relative to `root`; `line` counts from 1, 0 is no line in particular; `lines` is how
    // many it reads from there, 0 to the end or not known. Called on the thread that polls the
    // agent, for whoever follows it and shows where it is. May be NULL.
    void (*visit)(void *user, const char *path, u32 line, u32 lines, ToolVisit how);
    // Commands of an external agent.
    u8 mode;         // ToolMode
    bool commands;   // the person allowed commands in this folder
    bool unconfined; // there is no sandbox here: commands are not confined
    bool network;    // confined commands may still reach the network
    u32 timeout_ms;  // a command's time at most; 0: TOOL_COMMAND_TIMEOUT
    bool rules;      // the repository's rules file (ai/rules.h) goes into the system prompt
} ToolEnv;

// Every tool, as they are described to a model.
const AiTool *tools_builtin(u32 *count);
bool tools_is_builtin(Str name);
// The tools this environment offers now. Returns how many were written to out.
u32 tools_offered(const ToolEnv *env, AiTool *out, u32 cap);
// Whether a call needs the person's yes first: a command in ask mode, or with no sandbox.
bool tool_needs_approval(const ToolEnv *env, Str name);

// The absolute path a model's path stands for (in arena), or NULL and why:
// outside the folder, through a link that leaves it, or inside .git.
char *tool_resolve(const char *root, Str path, Arena *arena, const char **error);
// Replaces old with new in text. NULL on success, else why not.
const char *tool_replace(Arena *arena, Str text, Str old, Str new_text, bool all, Str *out);
// The text of a file of the folder: the person's, or the disk's. NULL, or why it is not given.
const char *tool_file_text(const ToolEnv *env, const char *abs, Arena *arena, Str *out,
                           bool *exists);
// The path of a file of the folder relative to `root`, from what a model or an agent names
// (relative, or absolute inside the folder), in arena. NULL when it is not one of the folder.
char *tool_relative(const char *root, Str path, Arena *arena);
// Whether a path a model names can be handed to git as a path of a commit: relative, with
// no part that is ".." or ".git", and nothing git would read as an option or a revision.
bool tool_path_ok(Str path);

// One call. It runs git on the pool: poll until it is over.
typedef struct ToolRun ToolRun;
ToolRun *tool_start(const ToolEnv *env, Str name, const JsonValue *input);
// True once finished: *result is valid until tool_free.
bool tool_poll(ToolRun *run, Str *result, bool *is_error);
void tool_free(ToolRun *run);
// A line for a person: "read_file src/a.c".
Str tool_summary(Arena *arena, Str name, const JsonValue *input);

#endif
