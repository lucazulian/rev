// agentpanel: a conversation with an agent beside a pull request or a local review. The agent
// is the model of "ai" in settings.json (Rev's own agent, which only reads) or an external
// program that speaks the Agent Client Protocol. It is told what is being reviewed, answers
// questions about it, explains the lines it is shown, and proposes comments: each proposal is
// accepted (it becomes a draft of the review, or a local comment), discussed until its text
// is right, or dismissed. Nothing an agent writes reaches GitHub by itself.
#include "app/app.h"

#include "ai/acp.h"
#include "ai/agent.h"
#include "ai/install.h"
#include "platform/os.h"

#include <math.h>
#include <stdarg.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PROPOSALS 256
#define MAX_DIFF KB(200)          // of the diff quoted to the agent
#define MAX_PART KB(16)           // of a description, or of the discussion
#define TINT_NS 4000000000ull     // how long the place of a followed agent stays tinted
#define PAUSE_MS (30 * 60 * 1000) // a silence this long is a break in the conversation

typedef struct Mark {
    u32 id;
    u8 state;
    char *body; // the person's text in place of the agent's, or NULL
    u32 rev;    // the revision of the agent's text it replaces
} Mark;

typedef struct AgentPanel {
    u64 id;
    i32 chosen; // -1: the model of "ai"; else an entry of g.agents
    AiConfig config;
    AiAgent *ai;
    AcpAgent *acp;
    ToolEnv env;
    char root[1024], rev[64];
    Transcript history; // what was said before, until an agent takes it over
    bool primed;        // the agent was told what is being reviewed
    bool warmed;        // an external agent was started, or tried, before any message
    bool warming;       // and it is getting ready with nothing to answer yet
    // 0: not started, 1: under way, 2: done, 3: finding the agent's program, 4: done, and the
    // message waits for the MCP servers to be ready
    u8 prep;
    u32 prep_request;     // the Prep job awaited: one started before it is not this one's
    Installer *installer; // of Claude Agent
    char progress[256];
    char **program;               // its command once found, ending with NULL
    char *context;                // what is being reviewed, as text
    char *wait_text, *wait_shown; // a message that waits for the context
    TextEdit input;
    char about[200]; // what the next message is about: lines, or "proposal #N"
    char *about_text;
    u32 about_proposal;
    Array(Mark) marks;
    u32 editing;   // the proposal whose text is in a field of its card, or 0
    TextEdit edit; // that text
    f32 scroll, content_h, input_h;
    bool stick, menu_open, was_busy;
    bool resizing, grip_shown; // the left edge is being dragged; the pointer shows it can be
    i32 pick;                  // a list of the agent's is open: 0 its models, 1 + i option i
    f32 pick_x, pick_y, pick_scroll;
    f32 menu_x, menu_y; // where the list of agents hangs from
    // Following: Changes and Files go where the agent reads, until the person acts in the page.
    bool following;
    // The servers of "mcp" in settings.json, for Rev Agent: started with it, in its folder.
    McpServer *mcp[16];
    u32 mcp_count;
    u32 mcp_told; // a bit for each server whose failure was said
    u64 seen;
    char file[1100]; // where the conversation is kept
} AgentPanel;

static u64 g_next_panel = 1;

// --- what an agent is told ---------------------------------------------------------------------

// How proposed comments should read, the same for both briefs.
#define BRIEF_STYLE                                                                                \
    "Write comments the way an experienced colleague would in a code review: technically "         \
    "precise, but in plain, natural sentences. No headings, and no lists inside a comment unless " \
    "they help. Avoid stock phrases such as \"Consider...\" or \"It might be worth...\". Say "     \
    "what is wrong and why, as you would say it to the author.\n\n"

const char *agent_brief(bool local) {
    return local ? "The person is reviewing the changes of a local repository in Rev and reads "
                   "your answers beside the diff. Be brief. Name code as path:line.\n\n" BRIEF_STYLE
                   "To propose a comment the person could leave on the code, write it as a block "
                   "of its own:\n\n<rev-comment path=\"src/file.c\" line=\"12\">\nThe comment, in "
                   "Markdown, as the person would write it.\n</rev-comment>\n\n"
                   "line is a line number of the file after the change and must be a line the "
                   "diff shows. For a removed line add side=\"left\" and give its old number. For "
                   "several lines add start=\"10\" (the first) and keep line as the last. Each "
                   "block becomes a numbered proposal that the person accepts, dismisses or "
                   "discusses. When the person asks to change proposal N, answer with the whole "
                   "comment again in a block with id=\"N\". Do not change files and do not run "
                   "anything: you only read."
                 : "The person is reviewing a pull request in Rev and reads your answers beside "
                   "the diff. Be brief. Name code as path:line.\n\n" BRIEF_STYLE
                   "To propose a comment the person could leave on the pull request, write it as "
                   "a block of its own:\n\n<rev-comment path=\"src/file.c\" line=\"12\">\nThe "
                   "comment, in Markdown, as the person would post it.\n</rev-comment>\n\n"
                   "line is a line number of the file after the change and must be a line the "
                   "diff shows. For a removed line add side=\"left\" and give its old number. For "
                   "several lines add start=\"10\" (the first) and keep line as the last. To "
                   "propose the overall text of the review, write "
                   "<rev-summary>...</rev-summary>. Each block becomes a numbered proposal that "
                   "the person accepts, dismisses or discusses. When the person asks to change "
                   "proposal N, answer with the whole comment again in a block with id=\"N\". "
                   "Nothing is posted until the person accepts it and submits the review. Do not "
                   "change files, do not run anything and do not write to GitHub: you only read.";
}

static void add(ByteBuf *out, Str s, usize max) {
    bool cut = s.len > max;
    if (cut) {
        s.len = max;
        while (s.len && ((u8)s.ptr[s.len - 1] & 0xc0) == 0x80) s.len--;
        if (s.len) s.len--;
    }
    array_append(out, (const u8 *)s.ptr, s.len);
    if (cut) array_append(out, (const u8 *)"\n(cut here)", 11);
}

static void addf(ByteBuf *out, const char *format, ...) REV_PRINTF(2, 3);
static void addf(ByteBuf *out, const char *format, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(buf, sizeof buf, format, ap);
    va_end(ap);
    if (n > 0) array_append(out, (const u8 *)buf, MIN((usize)n, sizeof buf - 1));
}

// The diff, whole or cut at the end of a line.
static void add_diff(ByteBuf *out, Str diff) {
    if (!diff.len) {
        addf(out, "\n## The diff\n\nNot available: Rev has no copy of the repository yet. Say so "
                  "if you are asked about the code.\n");
        return;
    }
    bool cut = diff.len > MAX_DIFF;
    if (cut) {
        diff.len = MAX_DIFF;
        while (diff.len && diff.ptr[diff.len - 1] != '\n') diff.len--;
    }
    addf(out, "\n## The diff\n\n");
    array_append(out, (const u8 *)diff.ptr, diff.len);
    if (cut)
        addf(out, "\n(The diff is longer than this: read the files it leaves out with "
                  "read_file.)\n");
}

Str agent_context(Arena *arena, const Item *it, Str diff) {
    ByteBuf out = {0};
    const ItemData *d = it->d;
    addf(&out, "# %s %s/%s#%u\n\n", it->kind == IT_ISSUE ? "Issue" : "Pull request", it->owner,
         it->repo, it->number);
    if (!d) {
        addf(&out, "Title: %s\n", it->title);
    } else {
        addf(&out, "Title: %.*s\nAuthor: %.*s\n", (int)MIN(d->title.len, 400), d->title.ptr,
             (int)MIN(d->author.len, 100), d->author.ptr);
        if (it->kind != IT_ISSUE)
            addf(&out, "Branch: %.*s into %.*s\nChanges: %u files, +%u -%u\n",
                 (int)MIN(d->head_ref.len, 200), d->head_ref.ptr, (int)MIN(d->base_ref.len, 200),
                 d->base_ref.ptr, d->changed_files, d->additions, d->deletions);
        addf(&out, "\n## Description\n\n");
        add(&out, d->body.len ? d->body : S("(none)"), MAX_PART);
        addf(&out, "\n\n## Discussion\n\n");
        usize before = out.len;
        for (u32 i = 0; i < d->entry_count && out.len - before < MAX_PART; i++) {
            const Entry *e = &d->entries[i];
            if ((e->kind != EN_COMMENT && e->kind != EN_REVIEW) || !e->body.len) continue;
            addf(&out, "%.*s%s:\n", (int)MIN(e->author.len, 100), e->author.ptr,
                 e->kind == EN_REVIEW ? " (review)" : "");
            add(&out, e->body, KB(4));
            addf(&out, "\n\n");
        }
        for (u32 i = 0; i < d->thread_count && out.len - before < MAX_PART; i++) {
            const Thread *t = &d->threads[i];
            addf(&out, "Thread on %.*s:%u%s:\n", (int)MIN(t->path.len, 300), t->path.ptr, t->line,
                 t->resolved ? " (resolved)" : "");
            for (u32 k = 0; k < t->count; k++) {
                addf(&out, "  %.*s: ", (int)MIN(t->comments[k].author.len, 100),
                     t->comments[k].author.ptr);
                add(&out, t->comments[k].body, KB(2));
                addf(&out, "\n");
            }
            addf(&out, "\n");
        }
        if (out.len == before) addf(&out, "(none)\n");
    }
    if (it->kind != IT_ISSUE) add_diff(&out, diff);
    Str text = str_dup(arena, (Str){(char *)out.items, out.len});
    array_free(&out);
    return text;
}

// --- proposals ---------------------------------------------------------------------------------

// The value of an attribute in the opening tag: name="value", or name=value.
static Str attribute(Str tag, const char *name) {
    Str want = str_from_cstr(name);
    for (usize i = 0; i + want.len < tag.len; i++) {
        bool starts = i == 0 || tag.ptr[i - 1] == ' ' || tag.ptr[i - 1] == '\n';
        if (!starts || !str_starts_with(str_sub(tag, i, tag.len), want) ||
            tag.ptr[i + want.len] != '=')
            continue;
        Str rest = str_sub(tag, i + want.len + 1, tag.len);
        if (rest.len && (rest.ptr[0] == '"' || rest.ptr[0] == '\'')) {
            usize end = MIN(str_find_char(str_sub(rest, 1, rest.len), rest.ptr[0]), rest.len - 1);
            return str_sub(rest, 1, 1 + end);
        }
        usize end = 0;
        while (end < rest.len && rest.ptr[end] != ' ' && rest.ptr[end] != '\n') end++;
        return str_sub(rest, 0, end);
    }
    return S("");
}

static u32 number(Str s) {
    u32 n = 0;
    if (s.len > 9) return 0; // no file has that many lines
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return 0;
        n = n * 10 + (u32)(s.ptr[i] - '0');
    }
    return n;
}

static usize find(Str s, Str what, usize from) {
    for (usize i = from; i + what.len <= s.len; i++)
        if (memcmp(s.ptr + i, what.ptr, what.len) == 0) return i;
    return STR_NPOS;
}

Str agent_scan(Arena *arena, Str said, AgentProposal *list, u32 *count, u32 cap) {
    ByteBuf out = {0};
    usize at = 0;
    while (at < said.len) {
        usize c = find(said, S("<rev-comment"), at), s = find(said, S("<rev-summary"), at);
        usize open = MIN(c, s);
        if (open == STR_NPOS) break;
        bool summary = s < c;
        array_append(&out, (const u8 *)said.ptr + at, open - at);
        usize gt = MIN(str_find_char(str_sub(said, open, said.len), '>'), said.len - open) + open;
        Str close_tag = summary ? S("</rev-summary>") : S("</rev-comment>");
        usize close = gt < said.len ? find(said, close_tag, gt) : STR_NPOS;
        if (close == STR_NPOS) {
            // Still being written, or never closed: not shown as text, and not a proposal.
            at = said.len;
            break;
        }
        Str tag = str_sub(said, open + 12, gt);
        Str body = str_trim(str_sub(said, gt + 1, close));
        at = close + close_tag.len;
        u32 id = number(attribute(tag, "id"));
        AgentProposal *p = NULL;
        if (id && id <= *count) {
            p = &list[id - 1];
            p->revisions++;
        } else if (*count < cap && body.len) {
            p = &list[(*count)++];
            *p = (AgentProposal){.id = *count, .summary = summary};
            if (!summary) {
                p->path = str_dup(arena, str_trim(attribute(tag, "path")));
                p->line = number(attribute(tag, "line"));
                p->start = number(attribute(tag, "start"));
                p->left = str_eq(attribute(tag, "side"), S("left"));
                if (p->start >= p->line) p->start = 0;
            }
        }
        if (!p) continue;
        if (body.len) p->body = str_dup(arena, body);
        // A rewritten proposal is shown where it was first made.
        if (!p->revisions) {
            Str mark = str_fmt(arena, "\n\x1f%u\x1f\n", p->id);
            array_append(&out, (const u8 *)mark.ptr, mark.len);
        }
    }
    array_append(&out, (const u8 *)said.ptr + at, said.len - at);
    Str text = str_dup(arena, (Str){(char *)out.items, out.len});
    array_free(&out);
    return text;
}

// --- the agent ---------------------------------------------------------------------------------

static Transcript *transcript(AgentPanel *ap) {
    return ap->ai ? ai_agent_transcript(ap->ai) : ap->acp ? acp_transcript(ap->acp) : &ap->history;
}

static bool busy(const AgentPanel *ap) {
    if (ap->prep == 1 || ap->prep == 3) return !ap->warming;
    if (ap->prep == 4) return true;
    if (ap->ai) return ai_agent_busy(ap->ai);
    if (ap->acp)
        return acp_state(ap->acp) == ACP_WORKING ||
               (acp_state(ap->acp) == ACP_STARTING && !ap->warming);
    return false;
}

static const char *agent_name(const AgentPanel *ap) {
    if (ap->chosen >= 0 && (usize)ap->chosen < g.agents.len) return g.agents.items[ap->chosen].name;
    return "Rev Agent";
}

// Rev Agent's MCP servers, once its folder is there; an external agent starts its own.
static void mcp_begin(AgentPanel *ap) {
    if (ap->chosen >= 0 || ap->mcp_count) return;
    for (usize i = 0; i < g.mcp.len && ap->mcp_count < ARRAY_LEN(ap->mcp); i++) {
        const McpDef *d = &g.mcp.items[i];
        McpServer *s = mcp_start(d->name, d->argv, d->env, ap->root, NULL, app_wake, g.window);
        mcp_allow(s, d->tools);
        ap->mcp[ap->mcp_count++] = s;
    }
}

static bool mcp_starting(const AgentPanel *ap) {
    for (u32 i = 0; i < ap->mcp_count; i++)
        if (mcp_state(ap->mcp[i]) == MCP_STARTING) return true;
    return false;
}

// The servers of "mcp" as the "mcpServers" of an external agent's session.
static Str mcp_servers_json(Arena *arena) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_array(&w);
    for (usize i = 0; i < g.mcp.len; i++) {
        const McpDef *d = &g.mcp.items[i];
        json_begin_object(&w);
        json_key(&w, "name");
        json_write_str(&w, CS(d->name));
        json_key(&w, "command");
        json_write_str(&w, CS(d->argv[0]));
        json_key(&w, "args");
        json_begin_array(&w);
        for (char **a = d->argv + 1; *a; a++) json_write_str(&w, CS(*a));
        json_end_array(&w);
        json_key(&w, "env");
        json_begin_array(&w);
        for (char **e = d->env; e && *e; e++) {
            const char *eq = strchr(*e, '=');
            if (!eq) continue;
            json_begin_object(&w);
            json_key(&w, "name");
            json_write_str(&w, (Str){*e, (usize)(eq - *e)});
            json_key(&w, "value");
            json_write_str(&w, CS(eq + 1));
            json_end_object(&w);
        }
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

static void stop_agents(AgentPanel *ap) {
    if (ap->ai) ai_agent_free(ap->ai);
    if (ap->acp) acp_stop(ap->acp);
    for (u32 i = 0; i < ap->mcp_count; i++) mcp_stop(ap->mcp[i]);
    ap->mcp_count = ap->mcp_told = 0;
    install_free(ap->installer);
    ap->installer = NULL;
    for (char **w = ap->program; w && *w; w++) free(*w);
    free(ap->program);
    ap->program = NULL;
    if (ap->prep == 3) ap->prep = 0;
    ap->ai = NULL, ap->acp = NULL;
    ap->primed = false;
    ap->warmed = ap->warming = false;
}

static void clear_thread(AgentPanel *ap) {
    stop_agents(ap);
    transcript_clear(&ap->history);
    for (usize i = 0; i < ap->marks.len; i++) free(ap->marks.items[i].body);
    ap->marks.len = 0;
    ap->editing = 0;
    free(ap->wait_text), free(ap->wait_shown);
    ap->wait_text = ap->wait_shown = NULL;
    ap->scroll = 0;
    ap->stick = true;
}

void agent_free(AgentPanel *ap) {
    if (!ap) return;
    clear_thread(ap);
    array_free(&ap->history.notes);
    array_free(&ap->marks);
    ai_config_free(&ap->config);
    te_free(&ap->input);
    te_free(&ap->edit);
    free(ap->context), free(ap->about_text);
    free(ap);
}

static Page *page_of(u64 panel) {
    for (usize t = 0; t < g.tabs.len; t++)
        for (usize k = 0; k < g.tabs.items[t].hist.len; k++) {
            Page *p = g.tabs.items[t].hist.items[k];
            if (p->agent && p->agent->id == panel) return p;
        }
    return NULL;
}

// --- kept on disk ------------------------------------------------------------------------------

static void panel_save(AgentPanel *ap) {
    const Transcript *t = transcript(ap);
    if (!t->notes.len) {
        os_remove_file(ap->file);
        return;
    }
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 1);
    json_begin_object(&w);
    json_key(&w, "agent");
    json_write_str(&w, CS(agent_name(ap)));
    json_key(&w, "notes");
    json_begin_array(&w);
    for (usize i = 0; i < t->notes.len; i++) {
        const Note *n = &t->notes.items[i];
        json_begin_object(&w);
        json_key(&w, "kind");
        json_write_int(&w, n->kind);
        json_key(&w, "text");
        json_write_str(&w, (Str){(char *)n->text.items, n->text.len});
        if (n->at) {
            json_key(&w, "at");
            json_write_int(&w, n->at);
        }
        if (n->until && n->until != n->at) {
            json_key(&w, "until");
            json_write_int(&w, n->until);
        }
        // A changed setting keeps what it was, so that it can still be taken back.
        if (note_is_change(n)) {
            json_key(&w, "id");
            json_write_str(&w, CS(n->id));
            json_key(&w, "before");
            json_write_str(&w, (Str){(char *)n->detail.items, n->detail.len});
        }
        json_end_object(&w);
    }
    json_end_array(&w);
    json_key(&w, "marks");
    json_begin_array(&w);
    for (usize i = 0; i < ap->marks.len; i++) {
        json_begin_object(&w);
        json_key(&w, "id");
        json_write_int(&w, ap->marks.items[i].id);
        json_key(&w, "state");
        json_write_int(&w, ap->marks.items[i].state);
        if (ap->marks.items[i].body) {
            json_key(&w, "body");
            json_write_str(&w, CS(ap->marks.items[i].body));
            json_key(&w, "rev");
            json_write_int(&w, ap->marks.items[i].rev);
        }
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    os_make_dir(store_path("agent"));
    store_write(ap->file, (Str){(char *)out.items, out.len});
    array_free(&out);
}

static void panel_load(AgentPanel *ap) {
    Arena *a = arena_new(KB(64));
    Str text, error;
    const JsonValue *v = os_read_file(a, ap->file, &text) ? json_parse(a, text, &error) : NULL;
    if (v && v->type == JSON_OBJECT) {
        Str name = json_str(json_get(v, "agent"), S(""));
        for (usize i = 0; i < g.agents.len; i++)
            if (str_eq(name, CS(g.agents.items[i].name))) ap->chosen = (i32)i;
        const JsonValue *notes = json_get(v, "notes");
        for (u32 i = 0; notes && notes->type == JSON_ARRAY && i < notes->item_count; i++) {
            i64 kind = json_int(json_get(notes->items[i], "kind"), -1);
            Str said = json_str(json_get(notes->items[i], "text"), S(""));
            if (kind < NOTE_USER || kind > NOTE_INFO) continue;
            // What was at work then is not any more.
            Note *n = transcript_add(&ap->history, (NoteKind)kind, said);
            // When it was said, if the file says: a time that cannot be one is unknown.
            n->at = MAX(json_int(json_get(notes->items[i], "at"), 0), 0);
            n->until = MAX(json_int(json_get(notes->items[i], "until"), 0), n->at);
            Str id = json_str(json_get(notes->items[i], "id"), S(""));
            Str before = json_str(json_get(notes->items[i], "before"), S(""));
            if (kind == NOTE_INFO && str_starts_with(id, S("change:")) && id.len < sizeof n->id) {
                copy_str(n->id, sizeof n->id, id);
                array_append(&n->detail, (const u8 *)before.ptr, MIN(before.len, 200));
            }
        }
        const JsonValue *marks = json_get(v, "marks");
        for (u32 i = 0; marks && marks->type == JSON_ARRAY && i < marks->item_count; i++) {
            const JsonValue *mv = marks->items[i];
            Mark m = {.id = (u32)json_int(json_get(mv, "id"), 0),
                      .state = (u8)json_int(json_get(mv, "state"), 0)};
            if (!m.id || m.state > AP_DISMISSED) continue;
            Str body = json_str(json_get(mv, "body"), S(""));
            if (body.len) {
                body.len = MIN(body.len, KB(64));
                m.body = strdup(str_cstr(a, body));
                ASSERT(m.body);
                m.rev = (u32)MAX(json_int(json_get(mv, "rev"), 0), 0);
            }
            array_push(&ap->marks, m);
        }
    }
    arena_free(a);
}

static AgentPanel *panel_of(Page *p) {
    if (p->agent) return p->agent;
    AgentPanel *ap = calloc(1, sizeof *ap);
    ASSERT(ap);
    ap->id = g_next_panel++;
    // What Rev says it is to an agent or a server it starts.
    rpc_set_client_version(REV_VERSION);
    ap->pick = -1;
    ap->stick = true;
    // The model of the settings when it can be asked; else the first agent.
    ap->chosen = ai_config_usable(&g.ai) || !g.agents.len ? -1 : 0;
    if (p->kind == PG_LOCAL)
        snprintf(
            ap->file, sizeof ap->file, "%s",
            store_path(fmt("agent/local-%016llx.json", (unsigned long long)hash_cstr(p->path))));
    else
        snprintf(ap->file, sizeof ap->file, "%s",
                 store_path(fmt("agent/%s--%s--%u.json", p->owner, p->repo, p->number)));
    panel_load(ap);
    p->agent = ap;
    return ap;
}

// --- starting, and what is being reviewed ------------------------------------------------------

typedef struct Prep {
    u64 panel;
    u32 request; // AgentPanel.prep_request when it was started
    bool local, cloned, worktree;
    char dir[1024];  // the repository: Rev's copy, or the person's worktree
    char work[1024]; // a folder with the pull request's files, for an external agent
    char base[160], head[160];
    char title[1300];
    Arena *arena;
    Str diff;
    char error[300];
} Prep;

static void deliver(Page *p, AgentPanel *ap, Arena *arena, Str text, Str shown);
static bool agent_start(Page *p, AgentPanel *ap);

static void prep_done(void *arg) {
    Prep *j = arg;
    Page *p = page_of(j->panel);
    AgentPanel *ap = p ? p->agent : NULL;
    // A job started for another agent, or before New, is not what is waited for now.
    if (ap && ap->prep == 1 && j->request == ap->prep_request) {
        Str context;
        if (j->local) {
            ByteBuf out = {0};
            addf(&out, "# %s\n", j->title);
            add_diff(&out, j->diff);
            context = str_dup(j->arena, (Str){(char *)out.items, out.len});
            array_free(&out);
        } else {
            Item *it = item_find(p->owner, p->repo, p->number);
            context = it ? agent_context(j->arena, it, j->diff) : S("");
        }
        free(ap->context);
        ap->context = strdup(str_cstr(j->arena, context));
        ASSERT(ap->context);
        if (j->error[0] && !ap->wait_text) {
            // Started for its choices only: the first message tries again, and says why not.
            ap->prep = 0;
            ap->warming = false;
        } else if (j->error[0]) {
            // The message goes back to the field: nothing was sent.
            ap->prep = 0;
            transcript_add(transcript(ap), NOTE_ERROR, CS(j->error));
            if (ap->wait_shown) te_set(&ap->input, CS(ap->wait_shown));
        } else {
            ap->prep = 2;
            if (ap->wait_text) mcp_begin(ap);
            if (ap->wait_text && mcp_starting(ap)) {
                // The message goes once the servers have said their tools (agent_poll_all).
                ap->prep = 4;
                arena_free(j->arena);
                free(j);
                g.dirty = true;
                return;
            }
            if (ap->wait_text)
                deliver(p, ap, j->arena, CS(ap->wait_text),
                        ap->wait_shown ? CS(ap->wait_shown) : S(""));
            else if (ap->chosen >= 0)
                // Nothing to say yet: the agent is started for the choices it offers.
                agent_start(p, ap);
        }
        free(ap->wait_text), free(ap->wait_shown);
        ap->wait_text = ap->wait_shown = NULL;
    }
    arena_free(j->arena);
    free(j);
    g.dirty = true;
}

static void prep_run(void *arg) {
    Prep *j = arg;
    Str out, err;
    if (j->local) {
        // What the review shows: the worktree against where the branch left the base. For
        // HEAD, the base it left is HEAD itself.
        DiffSpec spec = {.merge_base = true};
        snprintf(spec.dir, sizeof spec.dir, "%s", j->dir);
        snprintf(spec.old_rev, sizeof spec.old_rev, "%s", j->base);
        const char *rev = diff_old_rev(j->arena, &spec, &err);
        if (rev && repo_git(j->arena, j->dir, &out, &err,
                            (const char *[]){"diff", "--no-color", "--end-of-options", rev, NULL}))
            j->diff = out;
    } else if (j->cloned && j->head[0]) {
        const char *range = str_cstr(j->arena, str_fmt(j->arena, "%s...%s", j->base, j->head));
        if (repo_git(j->arena, j->dir, &out, &err,
                     (const char *[]){"diff", "--no-color", "--end-of-options", range, NULL}))
            j->diff = out;
        if (j->worktree) {
            const char *git = str_cstr(j->arena, str_fmt(j->arena, "%s/.git", j->work));
            // The checkout of some systems' git takes no --end-of-options after --detach:
            // a head that begins with a dash, which names no commit, is not given to it.
            bool ok = j->head[0] == '-' ? false
                      : os_file_info(git).exists
                          ? repo_git(j->arena, j->work, &out, &err,
                                     (const char *[]){"checkout", "-q", "--detach", j->head, NULL})
                          : repo_git(j->arena, j->dir, &out, &err,
                                     (const char *[]){"worktree", "add", "-f", "--detach",
                                                      "--end-of-options", j->work, j->head, NULL});
            if (!ok)
                snprintf(j->error, sizeof j->error,
                         "The files of the pull request could not be prepared for the agent. "
                         "Open Changes once, so that Rev fetches them, then ask again.");
        }
    } else if (j->worktree) {
        snprintf(j->error, sizeof j->error,
                 "Rev has no copy of the repository yet. Open Changes once, so that Rev fetches "
                 "it, then ask again.");
    }
    pool_post_main(g.pool, prep_done, j);
}

// Finds out what is being reviewed, in the background: the diff, and for an external agent a
// folder with the pull request's files.
static void prep_begin(Page *p, AgentPanel *ap) {
    Prep *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->panel = ap->id;
    j->request = ++ap->prep_request;
    j->arena = arena_new(KB(64));
    j->local = p->kind == PG_LOCAL;
    bool external = ap->chosen >= 0;
    ap->rev[0] = 0;
    if (j->local) {
        snprintf(j->dir, sizeof j->dir, "%s", p->path);
        snprintf(j->base, sizeof j->base, "%s", p->base[0] ? p->base : "HEAD");
        snprintf(j->title, sizeof j->title, "Local review of %s\n\nBranch: %s\nCompared with: %s",
                 p->path, p->branch[0] ? p->branch : "(none)", j->base);
        snprintf(ap->root, sizeof ap->root, "%s", p->path);
    } else {
        Item *it = item_find(p->owner, p->repo, p->number);
        repo_clone_dir(p->owner, p->repo, j->dir, sizeof j->dir);
        j->cloned = repo_is_cloned(p->owner, p->repo);
        bool pull = it && it->kind == IT_PULL && it->d;
        if (pull) {
            copy_str(j->base, sizeof j->base, it->d->base_sha);
            copy_str(j->head, sizeof j->head, it->d->head_sha);
        }
        if (!external) {
            // Rev's own agent reads the files of the head commit in Rev's copy.
            snprintf(ap->root, sizeof ap->root, "%s", j->dir);
            snprintf(ap->rev, sizeof ap->rev, "%s", j->head[0] ? j->head : "HEAD");
        } else if (pull) {
            j->worktree = true;
            snprintf(j->work, sizeof j->work, "%s",
                     store_path(fmt("agent/work/%s/%s/%u", p->owner, p->repo, p->number)));
            snprintf(ap->root, sizeof ap->root, "%s", j->work);
        } else {
            // An issue: there are no files to lend.
            os_make_dir(store_path("agent"));
            snprintf(ap->root, sizeof ap->root, "%s", store_path("agent"));
        }
    }
    ap->prep = 1;
    pool_submit_named(g.pool, "Agent", prep_run, j);
}

static void keep_history(AgentPanel *ap) {
    Transcript *t = transcript(ap);
    if (t == &ap->history) return;
    transcript_clear(&ap->history);
    for (usize i = 0; i < t->notes.len; i++) {
        const Note *from = &t->notes.items[i];
        Note *n = transcript_add(&ap->history, from->kind,
                                 (Str){(char *)from->text.items, from->text.len});
        n->at = from->at, n->until = from->until;
        if (note_is_change(from)) {
            memcpy(n->id, from->id, sizeof n->id);
            array_append(&n->detail, from->detail.items, from->detail.len);
        }
    }
}

// --- following the agent -----------------------------------------------------------------------

// Brings the place forward in the page, when the person looks at it: Changes at the line
// when the diff has the file, else Files for a local review. An issue has no files.
static void follow_to(Page *p, const char *path, u32 line) {
    if (page_cur() != p) return;
    bool local = p->kind == PG_LOCAL;
    Item *it = local ? NULL : item_find(p->owner, p->repo, p->number);
    if (it && it->kind == IT_ISSUE) return;
    Str s = CS(path);
    p->range_old[0] = p->range_new[0] = 0;
    if (local && p->dv && p->dv->diff && !dv_has_file(p->dv, s)) {
        p->section = LS_FILES;
        copy_str(p->goto_path, sizeof p->goto_path, s);
        p->goto_line = line;
        return;
    }
    p->section = local ? LS_REVIEW : SEC_CHANGES;
    if (p->dv) {
        copy_str(p->dv->pending_path, sizeof p->dv->pending_path, s);
        p->dv->pending_line = line;
    } else {
        copy_str(p->goto_path, sizeof p->goto_path, s);
        p->goto_line = line;
    }
}

// The agent is at a file (ToolEnv.visit), on the main thread: it polls the agent. Followed,
// the page goes there and the lines are marked.
static void visit(void *user, const char *path, u32 line, u32 lines, ToolVisit how) {
    AgentPanel *ap = user;
    Page *p = page_of(ap->id);
    if (!p || !ap->following || !p->agent_open) return;
    copy_str(p->agent_path, sizeof p->agent_path, CS(path));
    p->agent_how = (u8)how;
    if (how == TOOL_VISIT_READ) {
        p->agent_first = MAX(line, 1);
        p->agent_last = lines ? p->agent_first + lines - 1 : UINT32_MAX;
    } else {
        p->agent_first = p->agent_last = line;
    }
    p->agent_ns = os_now_ns();
    follow_to(p, path, line);
    g.dirty = true;
}

bool agent_mark(Page *p, Str path, u32 line, f32 *tint, const char **badge) {
    *tint = 0;
    *badge = "";
    if (!p->agent_ns || !p->agent_path[0] || !str_eq(path, CS(p->agent_path))) return false;
    u64 since = g.now_ns > p->agent_ns ? g.now_ns - p->agent_ns : 0;
    f32 fade = since >= TINT_NS ? 0 : 1.0f - (f32)((f64)since / (f64)TINT_NS);
    // The last place of an agent at work stays lit, more faintly, until it goes elsewhere.
    bool here = p->agent && p->agent->following && busy(p->agent);
    f32 t = here ? MAX(fade, 0.35f) : fade;
    if (t <= 0) return false;
    if (fade > 0) g.dirty = true; // the tint fades a little at each frame
    if (line && (!p->agent_first || line < p->agent_first || line > p->agent_last)) return false;
    *tint = t;
    if (line && line == p->agent_first)
        *badge = p->agent_how == TOOL_VISIT_READ ? "AGENT \xc2\xb7 reading"
                 : p->agent_how == TOOL_VISIT_AT ? "AGENT \xc2\xb7 here"
                                                 : "AGENT \xc2\xb7 writing";
    return true;
}

void agent_badge(const char *badge, f32 x, f32 y, f32 lh, f32 right) {
    Str s = CS(badge);
    f32 sh = fm(F_SMALL).line_height, h = MIN(lh, sh + px(4)), w = text_w(F_SMALL, s) + px(14);
    // After the end of the line, or against the right edge when the line reaches it.
    RectF b = {roundf(MIN(x + px(16), right - w)), roundf(y + (lh - h) * 0.5f), w, h};
    // Opaque under its light fill, so that the text of a long line does not show through.
    draw_box(b, T.bg, h * 0.5f, 0, T.bg);
    draw_box(b, color_alpha(T.purple, 0.14f), h * 0.5f, px(1), color_alpha(T.purple, 0.6f));
    draw_text(F_SMALL, s, b.x + px(7), b.y + roundf((h - sh) * 0.5f), T.purple);
}

// Following on or off, marked in the conversation like the agent's other settings, with
// Undo beside the mark while nothing was said after it.
static void follow_set(AgentPanel *ap, bool on) {
    if (ap->following == on) return;
    ap->following = on;
    transcript_change(transcript(ap), "follow", on ? S("off") : S("on"), on ? S("on") : S("off"),
                      on ? S("Follow on") : S("Follow off"));
    ui_toast(on ? "Following the agent until you act in the page"
                : "No longer following the agent");
    panel_save(ap);
    g.dirty = true;
}

static int toggle_on(const AcpOption *o);

// Another value for one of the agent's own options, marked in the conversation.
static void set_option(AgentPanel *ap, u32 which, u32 k) {
    u32 count = 0;
    const AcpOption *opts = ap->acp ? acp_options(ap->acp, &count) : NULL;
    if (!opts || which >= count || k >= opts[which].choices.count) return;
    const AcpOption *o = &opts[which];
    i32 was = o->choices.current;
    if (!acp_set_option(ap->acp, o->id, o->choices.items[k].value)) {
        ui_toast("%s cannot change that now", agent_name(ap));
        return;
    }
    if (was < 0 || (u32)was >= o->choices.count) return;
    int on = toggle_on(o);
    const char *text = on >= 0 ? fmt("%s %s", o->name, (int)k == on ? "on" : "off")
                               : fmt("%s: %s", o->name, o->choices.items[k].name);
    transcript_change(transcript(ap), fmt("opt:%s", o->id), CS(o->choices.items[was].value),
                      CS(o->choices.items[k].value), CS(text));
}

// Another model of the agent in use: the agent keeps the conversation.
static void set_model(AgentPanel *ap, u32 k) {
    const AcpModels *m = ap->acp ? acp_models(ap->acp) : NULL;
    if (!m || k >= m->count || (i32)k == m->current) return;
    i32 was = m->current;
    if (!acp_set_model(ap->acp, m->items[k].value)) {
        ui_toast("%s cannot change its model now", agent_name(ap));
        return;
    }
    if (was < 0 || (u32)was >= m->count) return;
    transcript_change(transcript(ap), "model", CS(m->items[was].value), CS(m->items[k].value),
                      CS(fmt("Switched to %s", m->items[k].name)));
}

// Takes back the last change of the agent's settings, while nothing was said after it: the
// setting goes back to what it was and the mark leaves the conversation.
static void undo_change(AgentPanel *ap) {
    Str what_str, before_str;
    if (!transcript_last_change(transcript(ap), &what_str, &before_str)) return;
    // Copies: the note goes away with the change.
    char what[80], before[200];
    snprintf(what, sizeof what, "%.*s", STR_ARG(what_str));
    snprintf(before, sizeof before, "%.*s", STR_ARG(before_str));
    if (!strcmp(what, "follow")) {
        follow_set(ap, !strcmp(before, "on"));
    } else if (!strcmp(what, "model")) {
        const AcpModels *m = ap->acp ? acp_models(ap->acp) : NULL;
        for (u32 k = 0; m && k < m->count; k++)
            if (!strcmp(m->items[k].value, before)) set_model(ap, k);
    } else if (!strncmp(what, "opt:", 4)) {
        u32 count = 0;
        const AcpOption *opts = ap->acp ? acp_options(ap->acp, &count) : NULL;
        for (u32 i = 0; opts && i < count; i++) {
            if (strcmp(opts[i].id, what + 4) != 0) continue;
            for (u32 k = 0; k < opts[i].choices.count; k++)
                if (!strcmp(opts[i].choices.items[k].value, before)) set_option(ap, i, k);
        }
    }
    // Still there: the agent no longer offers what it had.
    Str still;
    if (transcript_last_change(transcript(ap), &still, &before_str) && str_eq(still, CS(what)))
        ui_toast("%s cannot go back to that now", agent_name(ap));
}

static bool agent_start(Page *p, AgentPanel *ap) {
    if (ap->ai || ap->acp) return true;
    if (ap->chosen >= 0 && (usize)ap->chosen >= g.agents.len) ap->chosen = -1;
    ap->env = (ToolEnv){.root = ap->root,
                        .rev = ap->rev[0] ? ap->rev : NULL,
                        .pool = g.pool,
                        .brief = agent_brief(p->kind == PG_LOCAL),
                        .visit = visit,
                        .user = ap,
                        .mode = TOOL_MODE_PLAN};
    MessageQueue none = {0};
    if (ap->chosen < 0) {
        ai_config_free(&ap->config);
        ap->config = g.ai;
        ap->config.api_key = g.ai.api_key ? strdup(g.ai.api_key) : NULL;
        if (!ai_config_usable(&ap->config)) return false;
        ap->ai = ai_agent_new(&ap->config, &ap->env, app_wake, g.window);
        mcp_begin(ap);
        ai_agent_set_mcp(ap->ai, ap->mcp, ap->mcp_count);
        AiConversation empty = {0};
        if (ap->history.notes.len) ai_agent_restore(ap->ai, &empty, &ap->history, &none);
    } else {
        AgentDef *d = &g.agents.items[ap->chosen];
        ap->acp = acp_start(d->name, d->builtin && ap->program ? ap->program : d->argv, d->env,
                            &ap->env, NULL, app_wake, g.window);
        if (g.mcp.len) acp_set_mcp(ap->acp, mcp_servers_json(g.frame));
        if (ap->history.notes.len) acp_restore(ap->acp, "", &ap->history, &none);
    }
    return true;
}

// Sends a message. The first one of a conversation carries what is being reviewed, which the
// person does not see again.
static void deliver(Page *p, AgentPanel *ap, Arena *arena, Str text, Str shown) {
    Str earlier = S("");
    if (!ap->primed && ap->history.notes.len) {
        earlier = transcript_markdown(&ap->history, arena);
        // The end of it matters most.
        if (earlier.len > KB(48)) earlier = str_sub(earlier, earlier.len - KB(48), earlier.len);
    }
    if (!agent_start(p, ap)) {
        transcript_add(&ap->history, NOTE_ERROR,
                       S("No model can be asked: set \"ai\" in settings.json, or choose "
                         "another agent."));
        te_set(&ap->input, shown.len ? shown : text);
        return;
    }
    ByteBuf m = {0};
    if (!ap->primed) {
        if (ap->acp) addf(&m, "%s\n\n", agent_brief(p->kind == PG_LOCAL));
        if (ap->context) array_append(&m, (const u8 *)ap->context, strlen(ap->context));
        if (earlier.len) {
            addf(&m, "\n\n# Earlier in this conversation\n\n");
            array_append(&m, (const u8 *)earlier.ptr, earlier.len);
        }
        addf(&m, "\n\n---\n\n");
    }
    array_append(&m, (const u8 *)text.ptr, text.len);
    Str all = {(char *)m.items, m.len};
    if (!shown.len) shown = text;
    bool sent = ap->ai ? ai_agent_send(ap->ai, all, shown) : acp_prompt(ap->acp, all, shown);
    array_free(&m);
    if (!sent) {
        ui_toast("The message could not be sent");
        te_set(&ap->input, shown);
        return;
    }
    ap->primed = true;
    ap->stick = true;
    ap->was_busy = true;
    g.dirty = true;
}

static bool agent_say(Page *p, AgentPanel *ap, Str text, Str shown) {
    text = str_trim(text);
    if (!text.len) return false;
    if (ap->primed) {
        deliver(p, ap, g.frame, text, shown);
        return true;
    }
    if ((ap->prep == 1 || ap->prep == 3 || ap->prep == 4) && ap->wait_text) {
        ui_toast("The agent is still getting ready");
        return false;
    }
    free(ap->wait_text), free(ap->wait_shown);
    ap->wait_text = strdup(str_cstr(g.frame, text));
    ap->wait_shown = strdup(str_cstr(g.frame, shown.len ? shown : text));
    ASSERT(ap->wait_text && ap->wait_shown);
    ap->stick = true;
    ap->warming = false;
    // Getting ready already, for its choices: the message goes when that is done.
    if (ap->prep == 1) return true;
    if (ap->prep == 3) {
        // The search without leave to download is given up for the one of a message.
        install_free(ap->installer);
        ap->installer = NULL;
        ap->prep = 0;
    }
    if (ap->chosen >= 0 && (usize)ap->chosen < g.agents.len && g.agents.items[ap->chosen].builtin &&
        !ap->program) {
        // Claude Agent first has to be found, or downloaded: on a thread of its own.
        ap->installer = install_start("claude-agent-acp", g.data_dir, NULL,
                                      g.settings.download_agents, app_wake, g.window);
        ap->prep = 3;
        return true;
    }
    prep_begin(p, ap);
    return true;
}

// An external agent says which models and options it offers only once it runs: it is
// started when its panel shows, before any message, so that they can be chosen first.
static void agent_warm(Page *p, AgentPanel *ap) {
    if (ap->warmed || ap->chosen < 0 || (usize)ap->chosen >= g.agents.len) return;
    if (ap->acp || ap->prep) return;
    ap->warmed = ap->warming = true;
    if (g.agents.items[ap->chosen].builtin && !ap->program) {
        // Only a copy that is already here: nothing is downloaded before a message asks.
        ap->installer =
            install_start("claude-agent-acp", g.data_dir, NULL, false, app_wake, g.window);
        ap->prep = 3;
        return;
    }
    prep_begin(p, ap);
}

static void choose(AgentPanel *ap, i32 which) {
    if (which == ap->chosen) return;
    keep_history(ap);
    stop_agents(ap);
    ap->chosen = which;
    ap->prep = 0;
    panel_save(ap);
}

// Claude Agent being found: once it is, what is being reviewed is read, and the message goes.
static void install_step(Page *p, AgentPanel *ap) {
    char progress[sizeof ap->progress];
    InstallState state = install_poll(ap->installer, progress, sizeof progress);
    if (strcmp(progress, ap->progress) != 0) {
        memcpy(ap->progress, progress, sizeof progress);
        g.dirty = true;
    }
    if (state == INSTALL_WORKING) return;
    if (state == INSTALL_READY) {
        char *const *command = install_command(ap->installer);
        u32 n = 0;
        while (command[n]) n++;
        ap->program = calloc(n + 1, sizeof *ap->program);
        ASSERT(ap->program);
        for (u32 i = 0; i < n; i++) {
            ap->program[i] = strdup(command[i]);
            ASSERT(ap->program[i]);
        }
        prep_begin(p, ap);
    } else if (ap->warming) {
        // Not here yet: the first message looks again, and may download it.
        ap->prep = 0;
        ap->warming = false;
        ap->progress[0] = 0;
        install_free(ap->installer);
        ap->installer = NULL;
    } else {
        ap->prep = 0;
        transcript_add(transcript(ap), NOTE_ERROR,
                       sfmt("Claude Agent is not here: %s. Install claude-agent-acp so that it "
                            "is in the PATH%s.",
                            progress,
                            g.settings.download_agents ? ""
                                                       : ", or let Rev download it: Settings > "
                                                         "General > Download Claude Agent"));
        if (ap->wait_shown) te_set(&ap->input, CS(ap->wait_shown));
        free(ap->wait_text), free(ap->wait_shown);
        ap->wait_text = ap->wait_shown = NULL;
        install_free(ap->installer);
        ap->installer = NULL;
    }
    g.dirty = true;
}

void agent_shutdown(void) {
    for (usize t = 0; t < g.tabs.len; t++)
        for (usize k = 0; k < g.tabs.items[t].hist.len; k++) {
            AgentPanel *ap = g.tabs.items[t].hist.items[k]->agent;
            if (!ap) continue;
            keep_history(ap);
            stop_agents(ap);
        }
}

void agent_poll_all(void) {
    for (usize t = 0; t < g.tabs.len; t++)
        for (usize k = 0; k < g.tabs.items[t].hist.len; k++) {
            AgentPanel *ap = g.tabs.items[t].hist.items[k]->agent;
            if (!ap) continue;
            if (ap->prep == 3) install_step(g.tabs.items[t].hist.items[k], ap);
            if (ap->ai)
                ai_agent_poll(ap->ai); // and its MCP servers
            else
                for (u32 i = 0; i < ap->mcp_count; i++) mcp_poll(ap->mcp[i]);
            if (ap->acp) acp_poll(ap->acp);
            for (u32 i = 0; i < ap->mcp_count; i++) {
                if (mcp_state(ap->mcp[i]) != MCP_FAILED || (ap->mcp_told >> i & 1)) continue;
                ap->mcp_told |= 1u << i;
                transcript_add(transcript(ap), NOTE_ERROR,
                               sfmt("The MCP server \"%s\" is not running: %s. Its tools are not "
                                    "offered.",
                                    mcp_name(ap->mcp[i]), mcp_error(ap->mcp[i])));
                g.dirty = true;
            }
            if (ap->prep == 4 && !mcp_starting(ap)) {
                Page *page = g.tabs.items[t].hist.items[k];
                ap->prep = 2;
                if (ap->wait_text)
                    deliver(page, ap, g.frame, CS(ap->wait_text),
                            ap->wait_shown ? CS(ap->wait_shown) : S(""));
                free(ap->wait_text), free(ap->wait_shown);
                ap->wait_text = ap->wait_shown = NULL;
                g.dirty = true;
            }
            u64 revision = transcript(ap)->revision;
            if (revision != ap->seen) {
                ap->seen = revision;
                g.dirty = true;
            }
            bool now = busy(ap);
            if (ap->was_busy && !now) {
                panel_save(ap);
                g.dirty = true;
            }
            ap->was_busy = now;
        }
}

// --- proposals of the page ---------------------------------------------------------------------

static Mark *mark_find(AgentPanel *ap, u32 id) {
    for (usize i = 0; i < ap->marks.len; i++)
        if (ap->marks.items[i].id == id) return &ap->marks.items[i];
    return NULL;
}

static u8 mark_of(AgentPanel *ap, u32 id) {
    Mark *m = mark_find(ap, id);
    return m ? m->state : AP_OPEN;
}

static void mark_set(AgentPanel *ap, u32 id, u8 state) {
    for (usize i = 0; i < ap->marks.len; i++)
        if (ap->marks.items[i].id == id) {
            ap->marks.items[i].state = state;
            panel_save(ap);
            return;
        }
    Mark m = {.id = id, .state = state};
    array_push(&ap->marks, m);
    panel_save(ap);
}

// Every proposal of the conversation, and what each note shows once they are taken out of it
// (texts, one per note; may be NULL).
static u32 collect(AgentPanel *ap, AgentProposal **out, Str **texts) {
    Transcript *t = transcript(ap);
    AgentProposal *list =
        arena_push_zero(g.frame, MAX_PROPOSALS * sizeof *list, _Alignof(AgentProposal));
    Str *shown = arena_push_zero(g.frame, (t->notes.len + 1) * sizeof *shown, _Alignof(Str));
    u32 count = 0;
    for (usize i = 0; i < t->notes.len; i++) {
        const Note *n = &t->notes.items[i];
        Str said = {(char *)n->text.items, n->text.len};
        shown[i] = n->kind == NOTE_ASSISTANT
                       ? agent_scan(g.frame, said, list, &count, MAX_PROPOSALS)
                       : said;
    }
    for (u32 i = 0; i < count; i++) {
        const Mark *m = mark_find(ap, list[i].id);
        if (!m) continue;
        list[i].state = m->state;
        // The person's text holds until the agent writes the proposal again.
        if (m->body && m->rev == list[i].revisions) {
            list[i].body = CS(m->body);
            list[i].edited = true;
        }
    }
    *out = list;
    if (texts) *texts = shown;
    return count;
}

u32 agent_proposals(Page *p, AgentProposal **out) {
    *out = NULL;
    return p && p->agent ? collect(p->agent, out, NULL) : 0;
}

// What a message shown as "On proposal N: text" is about, and its text; 0 for any other.
static u32 about_of(Str shown, Str *text) {
    Str prefix = S("On proposal ");
    if (!str_starts_with(shown, prefix)) return 0;
    usize i = prefix.len;
    u32 id = 0;
    while (i < shown.len && shown.ptr[i] >= '0' && shown.ptr[i] <= '9' && id < 100000)
        id = id * 10 + (u32)(shown.ptr[i++] - '0');
    if (!id || i >= shown.len || shown.ptr[i] != ':') return 0;
    *text = str_trim(str_sub(shown, i + 1, shown.len));
    return id;
}

// An answer without the places of its proposals: what the agent said in words.
static Str words_of(Str shown) {
    char *out = arena_push(g.frame, shown.len + 1, 1);
    usize n = 0;
    for (usize i = 0; i < shown.len; i++) {
        if (shown.ptr[i] == '\x1f') {
            usize end = i + 1;
            while (end < shown.len && shown.ptr[end] != '\x1f') end++;
            i = end;
            continue;
        }
        out[n++] = shown.ptr[i];
    }
    return str_trim((Str){out, n});
}

// The discussions of the proposals, in the order things were said: what the person answered
// to one, and what the agent said back, until the person's next message. They show with the
// proposal, in the diff and in its card, not in the flow of the panel: about[i] is the
// proposal the i-th note belongs to, or 0. `texts` and `count` are collect's.
static u32 said_of(AgentPanel *ap, const Str *texts, u32 count, u32 *about, AgentSaid **out) {
    Transcript *t = transcript(ap);
    AgentSaid *list =
        arena_push_zero(g.frame, (t->notes.len + 2) * sizeof *list, _Alignof(AgentSaid));
    u32 n = 0, cur = 0;
    for (usize i = 0; i < t->notes.len; i++) {
        const Note *note = &t->notes.items[i];
        Str text = S("");
        if (note->kind == NOTE_USER) {
            cur = about_of(texts[i], &text);
            if (cur > count) cur = 0;
            if (cur) list[n++] = (AgentSaid){cur, false, text};
        } else if (note->kind == NOTE_ASSISTANT && cur) {
            text = words_of(texts[i]);
            if (text.len) list[n++] = (AgentSaid){cur, true, text};
        }
        // An error is always said in the panel.
        if (about) about[i] = note->kind == NOTE_ERROR ? 0 : cur;
    }
    Str waiting = S("");
    u32 pending = ap->wait_shown ? about_of(CS(ap->wait_shown), &waiting) : 0;
    if (pending && pending <= count) list[n++] = (AgentSaid){pending, false, waiting};
    // The answer is on its way.
    if (n && !list[n - 1].agent && busy(ap))
        list[n] = (AgentSaid){list[n - 1].id, true, S("\xe2\x80\xa6")}, n++;
    *out = list;
    return n;
}

u32 agent_said(Page *p, AgentSaid **out) {
    *out = NULL;
    AgentPanel *ap = p ? p->agent : NULL;
    if (!ap) return 0;
    AgentProposal *list;
    Str *texts;
    u32 count = collect(ap, &list, &texts);
    return said_of(ap, texts, count, NULL, out);
}

static const AgentProposal *proposal(Page *p, u32 id) {
    AgentProposal *list;
    u32 count = agent_proposals(p, &list);
    return id && id <= count ? &list[id - 1] : NULL;
}

static const char *where(const AgentProposal *pr) {
    if (pr->summary) return "the summary of the review";
    if (!pr->line) return fmt("%.*s", (int)MIN(pr->path.len, 300), pr->path.ptr);
    if (pr->start)
        return fmt("%.*s:%u-%u", (int)MIN(pr->path.len, 300), pr->path.ptr, pr->start, pr->line);
    return fmt("%.*s:%u", (int)MIN(pr->path.len, 300), pr->path.ptr, pr->line);
}

void agent_accept(Page *p, u32 id) {
    const AgentProposal *pr = proposal(p, id);
    if (!pr || !pr->body.len) return;
    AgentPanel *ap = p->agent;
    const char *body = str_cstr(g.frame, pr->body);
    if (pr->summary) {
        if (p->kind == PG_LOCAL) {
            clipboard_set(pr->body);
            ui_toast("The summary was copied");
        } else {
            // What the person already wrote for the review stays: the summary goes after it.
            Str written = str_trim(te_str(&g.review_body));
            te_set(&g.review_body, written.len ? str_fmt(g.frame, "%.*s\n\n%.*s", STR_ARG(written),
                                                         STR_ARG(pr->body))
                                               : pr->body);
            ui_toast(written.len ? "The summary was added to the text of your review"
                                 : "The summary is the text of your review: submit it from Review");
        }
        mark_set(ap, id, AP_ACCEPTED);
        return;
    }
    Str quote = S("");
    Item *item = p->kind == PG_LOCAL ? NULL : item_find(p->owner, p->repo, p->number);
    bool issue = item && item->kind == IT_ISSUE;
    bool known = p->dv && dv_lines(p->dv, pr->path, pr->line, pr->start, pr->left, &quote);
    if (!pr->path.len || !pr->line || issue || (p->dv && !known)) {
        // Not a line the diff shows: it cannot be a comment on a line.
        clipboard_set(pr->body);
        ui_toast(issue      ? "An issue has no lines to comment on: the text was copied instead"
                 : pr->line ? "The diff does not show that line: the comment was copied instead"
                            : "A comment on a whole file cannot be a draft: it was copied instead");
        mark_set(ap, id, AP_ACCEPTED);
        return;
    }
    const char *path = str_cstr(g.frame, pr->path);
    if (p->kind == PG_LOCAL) {
        // Not saved: the proposal stays, to be accepted again.
        if (!local_threads_begin(&p->threads, p->path)) return;
        LocalThread *th = local_thread_add(&p->threads, path, pr->line, pr->start, pr->left, "",
                                           str_cstr(g.frame, quote));
        local_thread_reply(&p->threads, th, "you", body);
        if (!local_threads_commit(&p->threads)) return;
        ui_toast("Added to the comments of this review");
    } else {
        if (!item) return;
        draft_add(item, path, pr->line, pr->start, pr->left, body, str_cstr(g.frame, quote));
        ui_toast("Added to your review as a draft");
    }
    mark_set(ap, id, AP_ACCEPTED);
}

void agent_dismiss(Page *p, u32 id) {
    if (p && p->agent && proposal(p, id)) mark_set(p->agent, id, AP_DISMISSED);
}

void agent_edit(Page *p, u32 id, Str body) {
    const AgentProposal *pr = proposal(p, id);
    body = str_trim(body);
    if (!pr || !body.len) return;
    AgentPanel *ap = p->agent;
    u32 rev = pr->revisions;
    char *copy = strdup(str_cstr(g.frame, body));
    ASSERT(copy);
    Mark *m = mark_find(ap, id);
    if (!m) {
        array_push(&ap->marks, ((Mark){.id = id, .state = AP_OPEN}));
        m = &ap->marks.items[ap->marks.len - 1];
    }
    free(m->body);
    m->body = copy, m->rev = rev;
    panel_save(ap);
}

void agent_discuss(Page *p, u32 id, Str text) {
    const AgentProposal *pr = proposal(p, id);
    text = str_trim(text);
    if (!pr || !text.len) return;
    AgentPanel *ap = p->agent;
    Str message = sfmt("About proposal %u, on %s, which now reads:\n\n%.*s\n\nThe person says: "
                       "%.*s\n\nAnswer in a few sentences: they show under the comment. If the "
                       "comment should change, write the whole of it again in a block with "
                       "id=\"%u\".",
                       id, where(pr), STR_ARG(pr->body), STR_ARG(text), id);
    Str shown = sfmt("On proposal %u: %.*s", id, STR_ARG(text));
    if (!agent_say(p, ap, message, shown)) return;
    if (mark_of(ap, id) == AP_DISMISSED) mark_set(ap, id, AP_OPEN);
    panel_save(ap);
}

// --- the panel ---------------------------------------------------------------------------------

static u64 input_id(const AgentPanel *ap) {
    return ui_id("agent-input", ap->id);
}

static u64 edit_id(const AgentPanel *ap) {
    return ui_id("agent-edit", ap->id);
}

// The proposal's text in a field of its card, in the panel.
static void agent_edit_begin(Page *p, u32 id) {
    const AgentProposal *pr = proposal(p, id);
    if (!pr) return;
    AgentPanel *ap = p->agent;
    ap->editing = id;
    te_set(&ap->edit, pr->body);
    ui_focus(edit_id(ap));
}

void agent_toggle(Page *p) {
    p->agent_open = !p->agent_open;
    if (p->agent_open)
        ui_focus(input_id(panel_of(p)));
    else
        ui_focus(0);
    // Closed: its edge is not being dragged, and no list of its is open.
    AgentPanel *ap = p->agent;
    if (!p->agent_open && ap) {
        ap->grip_shown = ap->resizing = false;
        ap->pick = -1;
    }
}

static void ask_review(Page *p, AgentPanel *ap) {
    agent_say(p, ap,
              S("Review these changes. Write each comment you would leave as a "
                "rev-comment block on the line it is about, and only those that "
                "matter: bugs, risks, what is unclear. Then say in a sentence or two "
                "what you think of the whole."),
              p->kind == PG_LOCAL ? S("Review these changes") : S("Review this pull request"));
}

void agent_review(Page *p) {
    AgentPanel *ap = panel_of(p);
    if (!p->agent_open) agent_toggle(p);
    if (busy(ap)) {
        ui_toast("The agent is working: ask for the review when it is done");
        return;
    }
    ask_review(p, ap);
}

void agent_ask(Page *p, const char *label, Str text, const char *question) {
    AgentPanel *ap = panel_of(p);
    p->agent_open = true;
    if (text.len > KB(64)) text.len = KB(64);
    if (question) {
        Str message =
            sfmt("%s\n\nThis is about %s:\n\n```\n%.*s\n```", question, label, STR_ARG(text));
        // What the conversation shows: the request in a few words, not the lines sent with it.
        Str q = CS(question);
        Str shown = str_starts_with(q, S("Explain what"))   ? sfmt("Explain %s", label)
                    : str_starts_with(q, S("Review these")) ? sfmt("Review %s", label)
                                                            : sfmt("%s: %s", label, question);
        agent_say(p, ap, message, shown);
        return;
    }
    snprintf(ap->about, sizeof ap->about, "%s", label);
    free(ap->about_text);
    ap->about_text = strdup(str_cstr(g.frame, text));
    ASSERT(ap->about_text);
    ap->about_proposal = 0;
    ui_focus(input_id(ap));
}

RectF agent_split(Page *p, RectF r, RectF *panel) {
    *panel = (RectF){0};
    if (!p->agent_open) return r;
    f32 w = g.settings.agent_width > 0 ? px(g.settings.agent_width)
                                       : CLAMP(r.w * 0.34f, px(340), px(520));
    w = MAX(w, px(280));
    if (w > r.w - px(300)) w = MAX(r.w - px(300), px(200));
    *panel = (RectF){r.x + r.w - w, r.y, w, r.h};
    AgentPanel *ap = panel_of(p);
    // Following ends as soon as the person acts in the page: a click or the wheel outside the
    // panel, a key that does not go to its field. Heard before the page hears it.
    if (ap->following && !g.painting && !g.ev_used) {
        bool outside = !rect_contains(*panel, g.ev.x, g.ev.y);
        bool pointer = (g.ev.kind == EV_MOUSE_DOWN || g.ev.kind == EV_SCROLL) && outside;
        bool key = (g.ev.kind == EV_KEY_DOWN || g.ev.kind == EV_TEXT) && g.focus != input_id(ap);
        if (pointer || key) follow_set(ap, false);
    }
    // The edge between the page and the panel is dragged to make the panel wider or narrower.
    // It is taken a little on either side, and before the page on its left hears the event.
    RectF grip = {panel->x - px(4), panel->y, px(8), panel->h};
    bool on_grip = ap->resizing || (ui_hover(grip) && !ap->menu_open && ap->pick < 0);
    ap->grip_shown = on_grip;
    if (on_grip) g.cursor_shape = MOUSE_RESIZE_COLUMNS;
    if (!g.painting && ap->resizing) {
        if (g.ev.kind == EV_MOUSE_MOVE)
            g.settings.agent_width = CLAMP((r.x + r.w - g.mx) / g.scale, 280.0f, 2000.0f);
        if (g.ev.kind == EV_MOUSE_UP) {
            ap->resizing = false;
            settings_save();
        }
        ui_use();
    } else if (on_grip && ui_click(grip)) {
        ap->resizing = true;
    }
    r.w -= w;
    return r;
}

enum {
    ACT_NONE,
    ACT_ACCEPT,
    ACT_DISCUSS,
    ACT_DISMISS,
    ACT_RESTORE,
    ACT_COPY,
    ACT_OPEN,
    ACT_UNDO,
    ACT_EDIT,
    ACT_SAVE,
    ACT_CANCEL
};

// --- when things were said ---------------------------------------------------------------------

static bool flat_button(RectF box, const char *label, Color color, bool dropdown);
static f32 flat_width(const char *label, bool dropdown);

static void local_time(i64 ms, struct tm *out) {
    time_t s = (time_t)(ms / 1000);
    if (!localtime_r(&s, out)) *out = (struct tm){.tm_mday = 1, .tm_year = 70};
}

// A local day, as a number that grows by one each day.
static i64 local_day(i64 ms) {
    struct tm tm;
    local_time(ms, &tm);
    return (i64)(tm.tm_year + 1900) * 400 + tm.tm_yday;
}

// "14:32", or "14:32:05".
static const char *clock_text(i64 ms, bool seconds) {
    struct tm tm;
    local_time(ms, &tm);
    return seconds ? fmt("%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec)
                   : fmt("%02d:%02d", tm.tm_hour, tm.tm_min);
}

// "Wednesday 16 December 2026, 14:32:05": what a mark says under the pointer.
static const char *full_time(i64 ms) {
    struct tm tm, epoch = {.tm_year = -1900};
    char day[64];
    local_time(ms, &tm);
    // Against a today that is no day, when_day names the day in full, with its year.
    when_day(&tm, &epoch, day, sizeof day);
    return fmt("%s, %s", day, clock_text(ms, true));
}

static const char *length_text(i64 ms) {
    char out[32];
    when_length(ms, out, sizeof out);
    return fmt("%s", out);
}

// A line of the conversation between two rules: a day, a pause, a changed setting. With
// `undo`, Undo stands after the text, and is pressed when this returns true.
static bool rule_line(const char *text, const char *tip, bool undo, f32 x, f32 y, f32 w) {
    f32 line = fm(F_SMALL).line_height, air = px(10), cy = roundf(y + line * 0.5f);
    f32 tw = text_w(F_SMALL, CS(text));
    f32 uw = undo ? flat_width("Undo", false) : 0;
    f32 all = tw + (undo ? px(6) + uw : 0);
    f32 tx = roundf(x + MAX((w - all) * 0.5f, 0));
    if (tx - air > x) draw_rect((RectF){x, cy, tx - air - x, MAX(1, px(1))}, T.border);
    if (x + w > tx + all + air)
        draw_rect((RectF){tx + all + air, cy, x + w - tx - all - air, MAX(1, px(1))}, T.border);
    draw_text(F_SMALL, CS(text), tx, y, T.dim);
    if (tip) ui_tip((RectF){tx, y, tw, line}, tip);
    if (!undo) return false;
    RectF b = {tx + tw + px(6), y - px(2), uw, line + px(4)};
    return flat_button(b, "Undo", T.accent, false);
}

// Whether nothing but marks of changed settings follow note `i` until the person's next
// message: the turn before it is over.
static bool turn_over(const Transcript *t, usize i) {
    for (; i < t->notes.len && t->notes.items[i].kind != NOTE_USER; i++)
        if (!note_is_change(&t->notes.items[i])) return false;
    return true;
}

// The end of the turn begun by the person's message at note `user`: "14:33 · 41 s" at the
// right, and under the pointer the whole date. Returns its height, 0 when it has no time.
static f32 turn_line(const Transcript *t, usize user, f32 x, f32 y, f32 w) {
    i64 start, end;
    if (!transcript_turn(t, user, &start, &end)) return 0;
    const char *text = fmt("%s \xc2\xb7 %s", clock_text(end, false), length_text(end - start));
    f32 line = fm(F_SMALL).line_height, tw = text_w(F_SMALL, CS(text));
    RectF at = {x + w - tw, y, tw, line};
    draw_text(F_SMALL, CS(text), at.x, y, T.faint);
    ui_tip(at, fmt("%s \xc2\xb7 %s", full_time(end), length_text(end - start)));
    return line + px(8);
}

static void open_at(Page *p, const AgentProposal *pr) {
    if (pr->summary || !pr->path.len) return;
    p->section = p->kind == PG_LOCAL ? LS_REVIEW : SEC_CHANGES;
    p->range_old[0] = p->range_new[0] = 0;
    if (p->dv) {
        copy_str(p->dv->pending_path, sizeof p->dv->pending_path, pr->path);
        p->dv->pending_line = pr->line;
    } else {
        copy_str(p->goto_path, sizeof p->goto_path, pr->path);
        p->goto_line = pr->line;
    }
}

static f32 tag(f32 x, f32 y, const char *text, Color c) {
    return draw_text(F_SMALL, CS(text), x, y + px(1), c) + px(8);
}

// A proposal among the agent's words. Returns its height.
static f32 card(AgentPanel *ap, const AgentProposal *pr, const AgentSaid *said, u32 said_count,
                f32 x, f32 y, f32 w, int *act, u32 *act_id) {
    bool editing = ap->editing == pr->id && pr->state == AP_OPEN;
    f32 pad = px(10), ix = x + pad, iw = w - 2 * pad, cy = y + px(8);
    Color edge = pr->state == AP_ACCEPTED    ? color_alpha(T.green, 0.7f)
                 : pr->state == AP_DISMISSED ? T.border
                                             : color_alpha(T.purple, 0.8f);
    f32 lx =
        draw_text_bold(F_SMALL, CS(fmt("Proposal %u", pr->id)), ix, cy + px(1), T.purple) + px(8);
    if (pr->state == AP_ACCEPTED) lx = tag(lx, cy, "Accepted", T.green);
    if (pr->state == AP_DISMISSED) lx = tag(lx, cy, "Dismissed", T.faint);
    if (pr->revisions) lx = tag(lx, cy, "Rewritten", T.dim);
    if (pr->edited) lx = tag(lx, cy, "Edited", T.dim);
    cy += fm(F_SMALL).line_height + px(4);
    Str place = text_fit(F_MONO, CS(where(pr)), iw);
    RectF pr_rect = {ix, cy, text_w(F_MONO, place), fm(F_MONO).line_height};
    bool link = !pr->summary && pr->path.len;
    draw_text(F_MONO, place, ix, cy, link && ui_hover(pr_rect) ? T.accent : T.dim);
    if (link && ui_click(pr_rect)) *act = ACT_OPEN, *act_id = pr->id;
    cy += fm(F_MONO).line_height + px(6);
    if (editing) {
        // The proposal's text in a field: Cmd Enter saves it, Escape leaves it as it was.
        u64 id = edit_id(ap);
        f32 h = 0;
        if (te_area(&ap->edit, id, ix, cy, iw, 3, "The comment\xe2\x80\xa6", &h, false))
            *act = ACT_SAVE, *act_id = pr->id;
        if (g.focus == id && ui_key_any_focus(KEY_ESCAPE, 0)) *act = ACT_CANCEL, *act_id = pr->id;
        cy += h + px(8);
        f32 bx = ix;
        if (ui_button(&bx, cy, "Save", KEY_ENTER, MOD_CMD, BTN_PRIMARY))
            *act = ACT_SAVE, *act_id = pr->id;
        if (ui_button(&bx, cy, "Cancel", 0, 0, BTN_GHOST)) *act = ACT_CANCEL, *act_id = pr->id;
        cy += ui_button_h() + px(8);
        draw_box((RectF){x, y, w, cy - y}, (Color){0}, px(8), px(1), T.accent);
        return cy - y + px(8);
    }
    if (pr->state != AP_DISMISSED) {
        cy += md_draw_links_only(pr->body, ix, cy, iw);
        // What was said about it since: the person's answers, and the agent's.
        for (u32 i = 0; i < said_count; i++) {
            if (said[i].id != pr->id) continue;
            cy += px(6);
            cy += text_wrap(
                F_SMALL, sfmt("%s: %.*s", said[i].agent ? "Agent" : "You", STR_ARG(said[i].text)),
                ix, cy, iw, said[i].agent ? T.text : T.dim);
        }
        cy += px(8);
    }
    f32 bx = ix;
    if (pr->state == AP_OPEN) {
        const char *yes = pr->summary ? "Use as summary" : "Accept";
        if (ui_button(&bx, cy, yes, 0, 0, BTN_PRIMARY)) *act = ACT_ACCEPT, *act_id = pr->id;
        if (ui_button(&bx, cy, "Edit", 0, 0, BTN_GHOST)) *act = ACT_EDIT, *act_id = pr->id;
        if (ui_button(&bx, cy, "Discuss", 0, 0, BTN_GHOST)) *act = ACT_DISCUSS, *act_id = pr->id;
        if (ui_button(&bx, cy, "Dismiss", 0, 0, BTN_GHOST)) *act = ACT_DISMISS, *act_id = pr->id;
    } else if (pr->state == AP_DISMISSED) {
        if (ui_button(&bx, cy, "Restore", 0, 0, BTN_GHOST)) *act = ACT_RESTORE, *act_id = pr->id;
    }
    if (pr->state != AP_DISMISSED && ui_button(&bx, cy, "Copy", 0, 0, BTN_GHOST))
        *act = ACT_COPY, *act_id = pr->id;
    cy += ui_button_h() + px(8);
    draw_box((RectF){x, y, w, cy - y}, (Color){0}, px(8), px(1), edge);
    return cy - y + px(8);
}

// What the agent said, with its proposals where it made them.
// An answer of the agent: its words, and the card of each proposal where it was made. With
// `cards_only`, the words are left out: they are shown with the proposal they discuss.
static f32 answer(AgentPanel *ap, Str text, const AgentProposal *list, u32 count,
                  const AgentSaid *said, u32 said_count, bool cards_only, f32 x, f32 y, f32 w,
                  int *act, u32 *act_id) {
    f32 cy = y;
    usize at = 0;
    while (at <= text.len) {
        usize mark = at;
        while (mark < text.len && text.ptr[mark] != '\x1f') mark++;
        Str part = str_trim(str_sub(text, at, mark));
        if (part.len && !cards_only) cy += md_draw_links_only(part, x, cy, w) + px(6);
        if (mark >= text.len) break;
        usize end = mark + 1;
        u32 id = 0;
        while (end < text.len && text.ptr[end] >= '0' && text.ptr[end] <= '9' && id < 100000)
            id = id * 10 + (u32)(text.ptr[end++] - '0');
        if (end < text.len && text.ptr[end] == '\x1f') end++;
        if (id && id <= count)
            cy += card(ap, &list[id - 1], said, said_count, x, cy, w, act, act_id);
        at = end;
    }
    return cy - y;
}

static f32 menu_h(void) {
    return (f32)(g.agents.len + 1) * px(30) + px(8);
}

// The list of agents, above the name of the one in use.
static void menu(AgentPanel *ap, RectF panel) {
    f32 w = MIN(px(300), panel.w - px(24));
    RectF r = {CLAMP(ap->menu_x, panel.x + px(12), panel.x + panel.w - px(12) - w),
               ap->menu_y - menu_h() - px(4), w, menu_h()};
    if (!g.painting) {
        if (ui_key_any_focus(KEY_ESCAPE, 0)) ap->menu_open = false;
        if (g.ev.kind != EV_MOUSE_DOWN || g.ev_used) return;
        for (i32 i = -1; i < (i32)g.agents.len; i++) {
            RectF row = {r.x, r.y + px(4) + (f32)(i + 1) * px(30), r.w, px(30)};
            if (ui_click(row)) choose(ap, i);
        }
        ap->menu_open = false;
        ui_use();
        return;
    }
    draw_box(r, T.raised, px(8), px(1), T.border);
    for (i32 i = -1; i < (i32)g.agents.len; i++) {
        RectF row = {r.x, r.y + px(4) + (f32)(i + 1) * px(30), r.w, px(30)};
        if (ui_hover(row)) draw_rect((RectF){row.x + px(4), row.y, row.w - px(8), row.h}, T.hover);
        const char *name = i < 0 ? "Rev Agent" : g.agents.items[i].name;
        f32 tx = draw_text(F_UI, CS(name), row.x + px(12), row.y + px(6),
                           i == ap->chosen ? T.accent : T.text);
        if (i < 0)
            draw_text(F_SMALL, text_fit(F_SMALL, CS(g.ai.model), row.x + row.w - tx - px(20)),
                      tx + px(8), row.y + px(8), T.faint);
    }
}

static const char *count_text(u64 n) {
    if (n < 1000) return fmt("%llu", (unsigned long long)n);
    if (n < 1000000) return fmt("%.*fk", n < 10000 ? 1 : 0, (f64)n / 1e3);
    return fmt("%.1fM", (f64)n / 1e6);
}

// The tokens of the conversation, the speed of the answers, how full the model's window is
// and what it cost, as far as the agent says.
static const char *usage_line(AgentPanel *ap) {
    AiUsage u = {0};
    if (ap->ai)
        ai_agent_stats(ap->ai, &u);
    else if (ap->acp)
        acp_stats(ap->acp, &u);
    const char *out = "";
#define PUT(...) out = fmt("%s%s%s", out, out[0] ? " \xc2\xb7 " : "", fmt(__VA_ARGS__))
    if (u.input || u.cache_read || u.cache_write) {
        const char *all = count_text(u.input + u.cache_read + u.cache_write);
        if (u.cache_read)
            PUT("in %s (%s cached)", all, count_text(u.cache_read));
        else
            PUT("in %s", all);
    }
    if (u.output) PUT("out %s%s", u.output_estimated ? "~" : "", count_text(u.output));
    if (u.rate > 0) PUT("%s%.0f tok/s", u.estimated ? "~" : "", u.rate);
    if (u.context && u.window) PUT("ctx %s/%s", count_text(u.context), count_text(u.window));
    if (u.cost > 0)
        PUT("%s%.2f", !strcmp(u.currency, "USD") || !u.currency[0] ? "$" : u.currency, u.cost);
#undef PUT
    return out;
}

// --- the agent's own choices: its models, and whatever else it offers -----------------------

// An option with the two answers "on" and "off" is a switch: which of the two is "on", or -1.
static int toggle_on(const AcpOption *o) {
    if (o->choices.count != 2) return -1;
    const char *a0 = o->choices.items[0].name, *a1 = o->choices.items[1].name;
    if (!strcasecmp(a0, "on") && !strcasecmp(a1, "off")) return 0;
    if (!strcasecmp(a0, "off") && !strcasecmp(a1, "on")) return 1;
    return -1;
}

static const AcpModels *pick_list(AgentPanel *ap, const AcpOption **option) {
    *option = NULL;
    if (!ap->acp || ap->pick < 0) return NULL;
    if (ap->pick == 0) return acp_models(ap->acp);
    u32 count = 0;
    const AcpOption *opts = acp_options(ap->acp, &count);
    if (!opts || (u32)ap->pick - 1 >= count) return NULL;
    *option = &opts[ap->pick - 1];
    return &opts[ap->pick - 1].choices;
}

// The list that is open, above the control that opened it: handled before the rest of the
// panel, drawn after it.
static void pick_menu(AgentPanel *ap, RectF panel) {
    const AcpOption *option;
    const AcpModels *m = pick_list(ap, &option);
    if (!m || !m->count) {
        ap->pick = -1;
        return;
    }
    f32 row = px(28), content = (f32)m->count * row + px(8);
    f32 h = MIN(content, panel.h * 0.6f), w = MIN(px(340), panel.w - px(24));
    RectF r = {CLAMP(ap->pick_x, panel.x + px(12), panel.x + panel.w - px(12) - w),
               ap->pick_y - h - px(4), w, h};
    if (!g.painting) {
        if (ui_key_any_focus(KEY_ESCAPE, 0)) {
            ap->pick = -1;
            return;
        }
        ui_scroll(r, content, &ap->pick_scroll);
        if (g.ev.kind != EV_MOUSE_DOWN || g.ev_used) return;
        for (u32 i = 0; i < m->count; i++) {
            RectF item = {r.x, r.y + px(4) + (f32)i * row - ap->pick_scroll, r.w, row};
            if (item.y < r.y - 1 || item.y + item.h > r.y + r.h + 1 || !ui_click(item)) continue;
            if (option)
                set_option(ap, (u32)ap->pick - 1, i);
            else
                set_model(ap, i);
            break;
        }
        ap->pick = -1;
        ui_use();
        return;
    }
    draw_box(r, T.raised, px(8), px(1), T.border);
    clip_push(r);
    for (u32 i = 0; i < m->count; i++) {
        RectF item = {r.x, r.y + px(4) + (f32)i * row - ap->pick_scroll, r.w, row};
        if (item.y + item.h < r.y || item.y > r.y + r.h) continue;
        if (ui_hover(item))
            draw_rect((RectF){item.x + px(4), item.y, item.w - px(8), item.h}, T.hover);
        f32 tx =
            draw_text(F_UI, text_fit(F_UI, CS(m->items[i].name), r.w - px(24)), item.x + px(12),
                      item.y + px(5), (i32)i == m->current ? T.accent : T.text);
        f32 room = item.x + item.w - px(12) - tx - px(8);
        if (room > px(40))
            draw_text(F_SMALL, text_fit(F_SMALL, CS(m->items[i].description), room), tx + px(8),
                      item.y + px(7), T.faint);
    }
    clip_pop();
}

// The row of controls inside the frame of the field, under the text. None has a frame of its
// own. At the left: which agent, Review PR and Explain (framed, with an icon: the two requests
// that start a turn), Follow, the agent's switches and other
// choices. At the right: its mode and the model. They go onto more rows when they do not fit.
// Send and Stop are one round button in the field itself.
enum { BAR_CHOOSER, BAR_REVIEW, BAR_EXPLAIN, BAR_FOLLOW, BAR_OPTION, BAR_MODEL };

typedef struct BarItem {
    u8 what;
    u32 option; // of BAR_OPTION: its index among the agent's
    const char *label;
    Color color;
    bool dropdown, right;
    Icon icon; // a switch shown as an icon, lit when it is on; IC_NONE for a label
    bool lit;
    bool framed; // a request: a frame, its icon and its label
    f32 x, w;
    u32 row;
} BarItem;

// The switches that show as an icon instead of their name: Rev's own Follow, and the options
// of agents whose id or name holds one of these words. The others keep their name.
static const struct {
    const char *word;
    Icon icon;
} k_toggle_icons[] = {
    {"follow", IC_FOLLOW},    // a sight: the page keeps the agent in view
    {"fast", IC_BOLT},        // a bolt: quicker answers
    {"ultracode", IC_AGENTS}, // one agent over several: work handed out to many
};

static bool holds_word(const char *text, const char *word) {
    usize n = strlen(word);
    for (; *text; text++)
        if (!strncasecmp(text, word, n)) return true;
    return false;
}

static Icon toggle_icon(const char *id, const char *name) {
    for (usize i = 0; i < ARRAY_LEN(k_toggle_icons); i++)
        if (holds_word(id, k_toggle_icons[i].word) || holds_word(name, k_toggle_icons[i].word))
            return k_toggle_icons[i].icon;
    return IC_NONE;
}

#define BAR_MAX (ACP_MAX_OPTIONS + 6)

static f32 bar_row_h(void) {
    return fm(F_UI).line_height + px(8);
}

// What a chevron at the right of a control takes: the chevron and the space before it.
static f32 dropdown_room(void) {
    return px(5) + 2 * px(3);
}

static f32 flat_width(const char *label, bool dropdown) {
    return ceilf(text_w(F_UI, CS(label))) + 2 * px(8) + (dropdown ? dropdown_room() : 0);
}

static u32 bar_items(AgentPanel *ap, bool working, bool issue, bool local, BarItem *out) {
    u32 n = 0, count = 0;
    const AcpOption *opts = ap->acp ? acp_options(ap->acp, &count) : NULL;
    const AcpModels *models = ap->acp ? acp_models(ap->acp) : NULL;
    count = opts ? MIN(count, ACP_MAX_OPTIONS) : 0;
    out[n++] =
        (BarItem){.what = BAR_CHOOSER,
                  .label = ap->prep == 3 ? fmt("%s \xc2\xb7 %s", agent_name(ap), ap->progress)
                                         : agent_name(ap),
                  .color = T.text,
                  .dropdown = true};
    if (!working && !issue)
        out[n++] = (BarItem){.what = BAR_REVIEW,
                             .label = local ? "Review changes" : "Review PR",
                             .color = T.accent,
                             .icon = IC_AGENT,
                             .framed = true};
    if (!working)
        out[n++] = (BarItem){.what = BAR_EXPLAIN,
                             .label = "Explain",
                             .color = T.accent,
                             .icon = IC_COMMENT,
                             .framed = true};
    // The agent's choices: first those that stay at the left, then its modes at the right.
    for (int side = 0; side < 2; side++) {
        for (u32 i = 0; i < count; i++) {
            const AcpOption *o = &opts[i];
            bool mode = !strcmp(o->category, "mode");
            if (mode != (side == 1)) continue;
            int on = toggle_on(o);
            const char *now = o->choices.current >= 0 && (u32)o->choices.current < o->choices.count
                                  ? o->choices.items[o->choices.current].name
                                  : "?";
            // A switch shows its name alone, or its icon, lit when it is on.
            bool lit = on >= 0 && o->choices.current == on;
            Icon icon = on >= 0 && !mode ? toggle_icon(o->id, o->name) : IC_NONE;
            out[n++] = (BarItem){.what = BAR_OPTION,
                                 .option = i,
                                 .label = mode      ? now
                                          : icon    ? fmt("%s: %s", o->name, lit ? "on" : "off")
                                          : on >= 0 ? o->name
                                                    : fmt("%s: %s", o->name, now),
                                 .color = lit ? T.accent : T.dim,
                                 .dropdown = mode,
                                 .right = mode,
                                 .icon = icon,
                                 .lit = lit};
        }
        // Follow, after the agent's own switches: lit while the page follows the agent.
        if (side == 0 && !issue)
            out[n++] =
                (BarItem){.what = BAR_FOLLOW,
                          .label = ap->following ? "Follow the agent: on" : "Follow the agent: off",
                          .icon = IC_FOLLOW,
                          .lit = ap->following};
    }
    // The model: the agent's, which can be changed here, or the one of the settings.
    if (models && models->current >= 0 && (u32)models->current < models->count)
        out[n++] = (BarItem){.what = BAR_MODEL,
                             .label = models->items[models->current].name,
                             .color = T.text,
                             .dropdown = true,
                             .right = true};
    else if (ap->chosen < 0 && g.ai.model[0])
        out[n++] = (BarItem){.what = BAR_MODEL, .label = g.ai.model, .color = T.dim, .right = true};
    return n;
}

// Places the items: each row as full as it can be, the right ones pushed to the end of their
// row. Returns how many rows.
static u32 bar_layout(BarItem *items, u32 n, f32 avail) {
    u32 rows = 1;
    f32 lx = 0, sep = px(2);
    for (u32 i = 0; i < n; i++) {
        BarItem *b = &items[i];
        b->w = b->icon && !b->framed
                   ? roundf(fm(F_UI).line_height * 1.25f) + px(8)
                   : MIN(flat_width(b->label, b->dropdown) + (b->framed ? px(18) : 0), avail);
        if (lx > 0 && lx + b->w > avail) rows++, lx = 0;
        b->x = lx;
        b->row = rows - 1;
        lx += b->w + sep;
    }
    for (u32 row = 0; row < rows; row++) {
        f32 end = 0;
        for (u32 i = 0; i < n; i++)
            if (items[i].row == row) end = MAX(end, items[i].x + items[i].w);
        for (u32 i = 0; i < n; i++)
            if (items[i].row == row && items[i].right) items[i].x += avail - end;
    }
    return rows;
}

// A switch as an icon: lit when it is on, and its name and state under the pointer.
static bool icon_button(RectF box, Icon icon, bool lit, const char *tip) {
    bool hot = ui_hover(box);
    if (lit)
        draw_box(box, color_alpha(T.accent, 0.16f), px(4), 0, T.accent);
    else if (hot)
        draw_box(box, T.hover, px(4), 0, T.hover);
    f32 size = roundf(MIN(box.w, box.h) * 0.6f);
    draw_icon(icon, roundf(box.x + (box.w - size) * 0.5f), roundf(box.y + (box.h - size) * 0.5f),
              size,
              lit   ? T.accent
              : hot ? T.text
                    : T.dim);
    ui_tip(box, tip);
    return ui_click(box);
}

// Send while the agent is idle, Stop while it works: one round button at the end of the
// field's first line. Send is dim until there is something to send.
static bool round_button(RectF b, bool stop, bool ready) {
    bool hot = ui_hover(b) && (stop || ready);
    Color c = stop ? T.red : ready ? T.accent : T.dim;
    draw_box(b,
             color_alpha(c, hot             ? 0.38f
                            : stop || ready ? 0.2f
                                            : 0.08f),
             b.w * 0.5f, px(1),
             color_alpha(c, hot             ? 1.0f
                            : stop || ready ? 0.7f
                                            : 0.35f));
    if (stop) {
        // A small square with soft corners.
        f32 sq = roundf(b.w * 0.36f);
        RectF square = {roundf(b.x + (b.w - sq) * 0.5f), roundf(b.y + (b.h - sq) * 0.5f), sq, sq};
        draw_box(square, c, px(2), 0, c);
    } else {
        // An arrow pointing up: a stem under a head two strokes wide.
        f32 thick = MAX(1, roundf(px(1.5f))), d = roundf(b.w * 0.2f);
        f32 cx = roundf(b.x + b.w * 0.5f), top = roundf(b.y + b.h * 0.5f - d - thick * 0.5f);
        draw_rect((RectF){cx - thick * 0.5f, top, thick, 2 * d + thick}, c);
        for (int i = -4; i <= 4; i++) {
            f32 o = d * (f32)i / 4.0f;
            draw_rect((RectF){roundf(cx + o - thick * 0.5f), roundf(top + fabsf(o)), thick, thick},
                      c);
        }
    }
    ui_tip(b, stop ? "Stop the agent" : "Send (\xe2\x86\xb5)");
    return ui_click(b) && (stop || ready);
}

// A request: framed in its color, its icon before its label; filled under the pointer.
static bool framed_button(RectF box, Icon icon, const char *label, Color color) {
    bool hot = ui_hover(box);
    draw_box(box, color_alpha(color, hot ? 0.26f : 0.14f), px(4), MAX(1, px(1)),
             color_alpha(color, hot ? 0.9f : 0.6f));
    f32 size = roundf(fm(F_UI).line_height * 0.8f);
    draw_icon(icon, box.x + px(8), box.y + roundf((box.h - size) * 0.5f), size, color);
    f32 tx = box.x + px(8) + px(18);
    draw_text(F_UI, text_fit(F_UI, CS(label), box.x + box.w - px(8) - tx), tx,
              box.y + roundf((box.h - fm(F_UI).line_height) * 0.5f), color);
    return ui_click(box);
}

// A control without a frame: lit under the pointer, with a chevron when it opens a list.
static bool flat_button(RectF box, const char *label, Color color, bool dropdown) {
    if (ui_hover(box)) draw_box(box, T.hover, px(4), 0, T.hover);
    // The text in the middle of the room left of the chevron, as the interface's buttons.
    f32 room = box.w - (dropdown ? dropdown_room() : 0);
    Str fit = text_fit(F_UI, CS(label), room - 2 * px(8));
    f32 x = MAX(roundf(box.x + (room - text_w(F_UI, fit)) * 0.5f), box.x + px(2));
    draw_text(F_UI, fit, x, box.y + roundf((box.h - fm(F_UI).line_height) * 0.5f), color);
    if (dropdown) {
        f32 size = px(10);
        draw_icon(IC_CHEV_DOWN, roundf(box.x + box.w - px(8) - size * 0.8f),
                  box.y + roundf((box.h - size) * 0.5f), size, T.dim);
    }
    return ui_click(box);
}

void agent_view(Page *p, RectF r) {
    AgentPanel *ap = panel_of(p);
    bool local = p->kind == PG_LOCAL;
    Item *it = local ? NULL : item_find(p->owner, p->repo, p->number);
    bool issue = it && it->kind == IT_ISSUE;
    f32 pad = px(12);
    draw_rect(r, T.panel);
    draw_rect((RectF){r.x, r.y, px(1), r.h}, T.border);

    // The edge is lit while the pointer can drag it (agent_split hears the drag).
    if (ap->grip_shown) draw_rect((RectF){r.x, r.y, px(2), r.h}, T.accent);
    if (!g.painting && ap->resizing) return;
    if (ap->pick >= 0) {
        pick_menu(ap, r);
        if (!g.painting && (g.ev_used || ap->pick < 0)) return;
    }

    // The header: which agent, a new conversation, closing.
    f32 head_h = px(40);
    const char *name = agent_name(ap);
    if (ap->menu_open) {
        menu(ap, r);
        if (!g.painting && g.ev_used) return;
    }
    draw_icon(IC_AGENT, r.x + pad + px(4), r.y + px(12), px(16), T.purple);
    draw_text_bold(F_UI, text_fit_bold(F_UI, CS(name), r.w - 2 * pad - px(110)), r.x + pad + px(26),
                   r.y + px(11), T.text);
    RectF close_r = {r.x + r.w - pad - px(24), r.y + px(8), px(24), px(24)};
    if (ui_hover(close_r)) draw_box(close_r, T.hover, px(6), 0, T.hover);
    draw_icon(IC_X, close_r.x + px(4), close_r.y + px(4), px(16), T.dim);
    ui_tip(close_r, "Close the agent");
    if (ui_click(close_r)) {
        p->agent_open = false;
        ui_focus(0);
        return;
    }
    if (!g.painting) agent_warm(p, ap);
    Transcript *t = transcript(ap);
    if (t->notes.len) {
        f32 bx = close_r.x - px(8) - ui_button_w("New", 0, 0);
        if (ui_button(&bx, r.y + px(6), "New", 0, 0, BTN_GHOST)) {
            clear_thread(ap);
            ap->prep = 0;
            os_remove_file(ap->file);
            return;
        }
    }
    draw_rect((RectF){r.x, r.y + head_h, r.w, px(1)}, T.border);

    // The bottom: a question of the agent, what the message is about, the figures of the
    // conversation, then one frame with the field and, under the text, its row of controls.
    bool working = busy(ap);
    const AcpQuestion *q = ap->acp ? acp_question(ap->acp) : NULL;
    if (q && !q->request) q = NULL;
    f32 line = fm(F_SMALL).line_height;
    f32 area_h = ap->about_text || ap->about_proposal ? line + px(8) : 0;
    f32 question_h = q ? line + px(8) + ui_button_h() + px(8) : 0;
    const char *usage = usage_line(ap);
    f32 usage_h = usage[0] ? line + px(6) : 0;
    // The field is laid out from below, with the height it had in the pass before.
    f32 field_h = ap->input_h > 0 ? ap->input_h : px(64);
    BarItem items[BAR_MAX];
    u32 item_count = bar_items(ap, working, issue, local, items);
    // Without the status bar the state of the sync floats over the corner: the row stops
    // short of it.
    f32 bar_w = r.w - 2 * pad - px(8) - (status_bar_h() > 0 ? 0 : px(36));
    f32 bar_h = (f32)bar_layout(items, item_count, bar_w) * bar_row_h() + px(4);
    f32 bottom_h = question_h + area_h + usage_h + field_h + bar_h + px(12);
    f32 by = r.y + r.h - bottom_h;
    draw_rect((RectF){r.x, by - px(8), r.w, px(1)}, T.border);
    f32 cy = by;
    if (q) {
        draw_text(F_SMALL, text_fit(F_SMALL, CS(q->title), r.w - 2 * pad), r.x + pad, cy, T.yellow);
        cy += line + px(8);
        f32 bx = r.x + pad;
        for (u32 i = 0; i < q->count; i++)
            if (ui_button(&bx, cy, q->options[i].name, 0, 0, BTN_PLAIN)) {
                acp_answer(ap->acp, q->options[i].id);
                return;
            }
        cy += ui_button_h() + px(8);
    }
    if (area_h > 0) {
        const char *about = ap->about_proposal ? fmt("About proposal %u", ap->about_proposal)
                                               : fmt("About %s", ap->about);
        RectF x_r = {r.x + r.w - pad - px(18), cy - px(2), px(18), px(18)};
        draw_text(F_SMALL, text_fit(F_SMALL, CS(about), r.w - 2 * pad - px(24)), r.x + pad, cy,
                  T.purple);
        draw_icon(IC_X, x_r.x + px(2), x_r.y + px(2), px(14), ui_hover(x_r) ? T.text : T.dim);
        if (ui_click(x_r)) {
            ap->about[0] = 0, ap->about_proposal = 0;
            free(ap->about_text);
            ap->about_text = NULL;
            return;
        }
        cy += area_h;
    }
    if (usage_h > 0) {
        Str fit = text_fit(F_SMALL, CS(usage), r.w - 2 * pad);
        draw_text(F_SMALL, fit, r.x + r.w - pad - text_w(F_SMALL, fit), cy, T.dim);
        cy += usage_h;
    }
    RectF frame = {r.x + pad, cy, r.w - 2 * pad, field_h + bar_h};
    f32 ah = 0;
    // The round button stands at the end of the field's first line; the text makes room for it.
    f32 ulh = fm(F_UI).line_height, side = roundf(ulh + px(4));
    RectF round_r = {frame.x + frame.w - side - px(6), cy + px(8) + roundf((ulh - side) * 0.5f),
                     side, side};
    f32 text_w_field = frame.w - side - px(10);
    bool ready = str_trim(te_str(&ap->input)).len > 0;
    // Heard before the field, drawn after the cover that hides the field's right edge.
    bool round_hit = !g.painting && round_button(round_r, working, ready);
    if (!g.painting && round_hit && working) {
        if (ap->ai) ai_agent_stop(ap->ai);
        if (ap->acp) acp_cancel(ap->acp);
        return;
    }
    // Enter sends; with Shift it is a new line.
    bool enter = g.focus == input_id(ap) && g.ev.kind == EV_KEY_DOWN && !g.ev_used &&
                 g.ev.key == KEY_ENTER && !(g.ev.mods & (MOD_SHIFT | MOD_ALT));
    if (enter) g.ev_used = true;
    bool send = te_area(&ap->input, input_id(ap), frame.x, cy, text_w_field, 2,
                        ap->about_proposal ? "What should change in it\xe2\x80\xa6"
                                           : "Message the agent \xe2\x80\x94 Enter sends",
                        &ah, false) ||
                enter || (round_hit && !working);
    if (!g.painting) ap->input_h = ah;
    // The field's own frame gives way to the one around the field, the button and the row.
    draw_rect((RectF){frame.x + text_w_field - px(7), cy + px(1), frame.w - text_w_field + px(6),
                      field_h - px(1)},
              T.input);
    draw_rect((RectF){frame.x + px(1), cy + field_h - px(7), frame.w - px(2), bar_h + px(6)},
              T.input);
    if (g.painting) round_button(round_r, working, ready);
    draw_box(frame, color_alpha(T.input, 0), px(6), px(1),
             g.focus == input_id(ap) ? T.accent : T.border);
    f32 bar_y = cy + field_h;
    for (u32 i = 0; i < item_count; i++) {
        const BarItem *b = &items[i];
        RectF box = {frame.x + px(4) + b->x, bar_y + (f32)b->row * bar_row_h(), b->w,
                     bar_row_h() - px(2)};
        bool inert = b->what == BAR_MODEL && !b->dropdown;
        if (inert) {
            draw_text(F_UI, text_fit(F_UI, CS(b->label), box.w - 2 * px(8)), box.x + px(8),
                      box.y + roundf((box.h - fm(F_UI).line_height) * 0.5f), b->color);
            continue;
        }
        if (b->framed) {
            if (!framed_button(box, b->icon, b->label, b->color)) continue;
        } else if (b->icon) {
            box.w = box.h;
            if (!icon_button(box, b->icon, b->lit, b->label)) continue;
        } else if (!flat_button(box, b->label, b->color, b->dropdown)) {
            continue;
        }
        switch (b->what) {
        case BAR_CHOOSER:
            ap->menu_open = true;
            ap->menu_x = box.x, ap->menu_y = box.y;
            return;
        case BAR_REVIEW:
            ask_review(p, ap);
            return;
        case BAR_EXPLAIN:
            agent_say(p, ap,
                      issue ? S("Summarise this issue and its discussion: what is asked, what "
                                "was said, what is still open.")
                            : S("Explain what these changes do and why, file by file, briefly."),
                      issue ? S("Summarise this issue") : S("Explain the changes"));
            return;
        case BAR_FOLLOW:
            follow_set(ap, !ap->following);
            return;
        case BAR_MODEL:
            ap->pick = 0;
            ap->pick_x = box.x, ap->pick_y = box.y, ap->pick_scroll = 0;
            return;
        case BAR_OPTION: {
            u32 count = 0;
            const AcpOption *opts = acp_options(ap->acp, &count);
            if (!opts || b->option >= count) return;
            const AcpOption *o = &opts[b->option];
            int on = toggle_on(o);
            if (on >= 0) {
                set_option(ap, b->option, o->choices.current == on ? 1 - (u32)on : (u32)on);
            } else {
                ap->pick = (i32)b->option + 1;
                ap->pick_x = box.x, ap->pick_y = box.y, ap->pick_scroll = 0;
            }
            return;
        }
        }
    }
    if (send) {
        Str said = str_trim(te_str(&ap->input));
        if (said.len) {
            Str copy = str_dup(g.frame, said);
            bool sent;
            if (ap->about_proposal) {
                u32 id = ap->about_proposal;
                agent_discuss(p, id, copy);
                sent = true;
            } else if (ap->about_text) {
                Str message = sfmt("%.*s\n\nThis is about %s:\n\n```\n%s\n```", STR_ARG(copy),
                                   ap->about, ap->about_text);
                sent = agent_say(p, ap, message, sfmt("%.*s (%s)", STR_ARG(copy), ap->about));
            } else {
                sent = agent_say(p, ap, copy, S(""));
            }
            if (sent) {
                te_set(&ap->input, S(""));
                ap->about[0] = 0, ap->about_proposal = 0;
                free(ap->about_text);
                ap->about_text = NULL;
            }
        }
        return;
    }

    // The conversation.
    RectF body = {r.x + px(1), r.y + head_h + px(1), r.w - px(1),
                  by - px(8) - r.y - head_h - px(1)};
    f32 max_scroll = MAX(ap->content_h - body.h, 0);
    if (ap->stick) ap->scroll = max_scroll;
    ui_scroll(body, ap->content_h, &ap->scroll);
    if (!g.painting && g.ev.kind == EV_SCROLL) ap->stick = ap->scroll >= max_scroll - px(2);
    clip_push(body);
    f32 x = body.x + pad, w = body.w - 2 * pad;
    f32 y0 = body.y + px(10) - ap->scroll, y = y0;
    AgentProposal *list;
    Str *texts;
    u32 count = collect(ap, &list, &texts);
    u32 *about = arena_push_zero(g.frame, (t->notes.len + 1) * sizeof *about, _Alignof(u32));
    AgentSaid *said_list;
    u32 said_count = said_of(ap, texts, count, about, &said_list);
    int act = ACT_NONE;
    u32 act_id = 0;
    bool unset = ap->chosen < 0 && !ai_config_usable(&g.ai);
    if (!t->notes.len && !ap->wait_shown) {
        y += px(20);
        draw_icon(IC_AGENT, x, y, px(22), T.purple);
        y += px(30);
        if (unset) {
            y += text_wrap(F_UI,
                           S("Rev's own agent needs a model. Set \"ai\" in settings.json: for "
                             "Anthropic, the key is read from the variable ANTHROPIC_API_KEY; "
                             "for a local server such as Ollama, set \"provider\" to "
                             "\"openai\" with its \"base_url\" and \"model\". Or choose an "
                             "external agent above."),
                           x, y, w, T.dim);
            y += px(10);
            f32 sx = x;
            if (ui_button(&sx, y, "Open Settings", 0, 0, BTN_PLAIN)) {
                clip_pop();
                config_open(CFG_SETTINGS);
                return;
            }
            y += ui_button_h();
        } else {
            y += text_wrap(F_UI,
                           issue   ? S("Ask about this issue and its discussion.")
                           : local ? S("Ask about these changes, have them explained, or ask "
                                       "for a review: each comment the agent proposes can be "
                                       "accepted, discussed until it reads right, or "
                                       "dismissed. The agent only reads.")
                                   : S("Ask about this pull request, have its changes "
                                       "explained, or ask for a review: each comment the agent "
                                       "proposes can be accepted as a draft of your review, "
                                       "discussed until it reads right, or dismissed. Nothing "
                                       "is posted until you submit the review."),
                           x, y, w, T.dim);
        }
    }
    i64 last_time = 0;
    usize last_user = SIZE_MAX;
    bool turn_shown = false;
    for (usize i = 0; i < t->notes.len; i++) {
        const Note *n = &t->notes.items[i];
        Str said = texts[i];
        // The turn before a message of the person's ends under its last note; the day stands
        // above the first note of each, and a long silence is a break of its own.
        // A turn that is over ends before the marks of changed settings that follow it.
        bool ends = n->kind == NOTE_USER || (note_is_change(n) && turn_over(t, i));
        if (ends && !about[i] && last_user != SIZE_MAX && !turn_shown) {
            y += turn_line(t, last_user, x, y, w);
            turn_shown = true;
        }
        if (n->at > 0 && !about[i]) {
            char when[96] = "";
            if (!last_time || local_day(last_time) != local_day(n->at)) {
                struct tm day, now;
                local_time(n->at, &day);
                local_time(os_wall_ms(), &now);
                when_day(&day, &now, when, sizeof when);
            } else if (n->at - last_time >= PAUSE_MS) {
                when_length(n->at - last_time, when, sizeof when);
                snprintf(when + strlen(when), sizeof when - strlen(when), " later");
            }
            if (when[0]) {
                y += px(4);
                rule_line(when, full_time(n->at), false, x, y, w);
                y += line + px(10);
            }
        }
        last_time = MAX(last_time, MAX(n->at, n->until));
        if (n->kind == NOTE_USER && !about[i]) last_user = i, turn_shown = false;
        if (note_is_change(n) && !about[i]) {
            // A changed setting, between two rules; Undo while nothing was said after it.
            bool undo = i + 1 == t->notes.len;
            y += px(2);
            Str shown = str_sub(said, 0, MIN(said.len, 200));
            if (rule_line(fmt("%.*s", STR_ARG(shown)), n->at ? full_time(n->at) : NULL, undo, x, y,
                          w))
                act = ACT_UNDO;
            y += line + px(10);
            continue;
        }
        if (about[i]) {
            // Part of the discussion of a proposal: shown with it. Only the proposals such
            // an answer makes anew have their cards here.
            if (n->kind == NOTE_ASSISTANT)
                y += answer(ap, said, list, count, said_list, said_count, true, x, y, w, &act,
                            &act_id);
            continue;
        }
        switch (n->kind) {
        case NOTE_USER: {
            f32 bw = w - px(40), tw = bw - px(20);
            measure_begin();
            f32 h = text_wrap(F_UI, said, 0, 0, tw, T.text);
            measure_end();
            y += px(6);
            draw_box((RectF){x + w - bw, y, bw, h + px(14)}, T.raised, px(8), 0, T.raised);
            text_wrap(F_UI, said, x + w - bw + px(10), y + px(7), tw, T.text);
            y += h + px(14) + px(10);
            break;
        }
        case NOTE_ASSISTANT:
            y += answer(ap, said, list, count, said_list, said_count, false, x, y, w, &act,
                        &act_id) +
                 px(4);
            break;
        case NOTE_THOUGHT:
            if (said.len > 400) said.len = 400;
            y += text_wrap(F_SMALL, said, x, y, w, T.faint) + px(6);
            break;
        case NOTE_TOOL: {
            Color c = n->status == NOTE_FAILED    ? T.red
                      : n->status == NOTE_RUNNING ? T.yellow
                                                  : T.faint;
            usize nl = str_find_char(said, '\n');
            if (nl < said.len) said.len = nl;
            draw_text(F_SMALL, text_fit(F_SMALL, said, w - px(14)), x + px(14), y, c);
            // Under the pointer: when the call began, and how long it took once it ended.
            if (n->at > 0)
                ui_tip((RectF){x, y, w, line}, n->status != NOTE_RUNNING && n->until > n->at
                                                   ? fmt("%s \xc2\xb7 %s", clock_text(n->at, true),
                                                         length_text(n->until - n->at))
                                                   : clock_text(n->at, true));
            draw_box((RectF){x + px(2), y + px(6), px(5), px(5)}, c, px(3), 0, c);
            y += line + px(4);
            break;
        }
        case NOTE_ERROR:
            y += text_wrap(F_UI, said, x, y, w, T.red) + px(8);
            break;
        case NOTE_INFO:
            y += text_wrap(F_SMALL, said, x, y, w, T.dim) + px(8);
            break;
        }
    }
    if (!working && last_user != SIZE_MAX && !turn_shown) y += turn_line(t, last_user, x, y, w);
    Str waiting;
    if (ap->wait_shown && !about_of(CS(ap->wait_shown), &waiting)) {
        // Sent, and waiting for the changes to be read.
        f32 bw = w - px(40), tw = bw - px(20);
        measure_begin();
        f32 h = text_wrap(F_UI, CS(ap->wait_shown), 0, 0, tw, T.text);
        measure_end();
        y += px(6);
        draw_box((RectF){x + w - bw, y, bw, h + px(14)}, T.raised, px(8), 0, T.raised);
        text_wrap(F_UI, CS(ap->wait_shown), x + w - bw + px(10), y + px(7), tw, T.text);
        y += h + px(14) + px(10);
    }
    if (ap->acp && acp_state(ap->acp) == ACP_FAILED) {
        y += text_wrap(F_UI, CS(fmt("%s could not be started: %s", name, acp_error(ap->acp))), x, y,
                       w, T.red);
        y += px(6);
        y += text_wrap(F_SMALL,
                       S("An external agent is a program on this machine. Claude Agent is "
                         "claude-agent-acp, which must be installed and on the PATH; others "
                         "are the entries of \"agents\" in settings.json."),
                       x, y, w, T.dim) +
             px(8);
    } else if (working) {
        const char *doing = ap->prep == 3   ? fmt("Claude Agent: %s", ap->progress)
                            : ap->prep == 1 ? "Reading the changes"
                            : ap->prep == 4 ? "Starting the MCP servers"
                            : ap->acp && acp_state(ap->acp) == ACP_STARTING ? "Starting the agent"
                                                                            : "Working";
        draw_text(F_SMALL, CS(fmt("%s\xe2\x80\xa6", doing)), x, y, T.dim);
        y += line + px(8);
    }
    clip_pop();
    // Also when painting: what came since the last event is laid out from the next frame on.
    f32 content_h = y - y0 + px(16);
    if (g.painting && content_h != ap->content_h) g.dirty = true;
    ap->content_h = content_h;
    ui_scrollbar(body, ap->content_h, ap->scroll);

    if (act == ACT_UNDO) {
        undo_change(ap);
        return;
    }
    const AgentProposal *pr = act_id && act_id <= count ? &list[act_id - 1] : NULL;
    if (pr) switch (act) {
        case ACT_ACCEPT:
            agent_accept(p, pr->id);
            break;
        case ACT_DISMISS:
            mark_set(ap, pr->id, AP_DISMISSED);
            break;
        case ACT_RESTORE:
            mark_set(ap, pr->id, AP_OPEN);
            break;
        case ACT_COPY:
            clipboard_set(pr->body);
            ui_toast("Copied");
            break;
        case ACT_EDIT:
            agent_edit_begin(p, pr->id);
            break;
        case ACT_SAVE:
            if (!str_trim(te_str(&ap->edit)).len) {
                ui_toast("A comment needs some text");
                break;
            }
            agent_edit(p, pr->id, te_str(&ap->edit));
            ap->editing = 0;
            ui_focus(0);
            break;
        case ACT_CANCEL:
            ap->editing = 0;
            ui_focus(0);
            break;
        case ACT_DISCUSS:
            ap->about_proposal = pr->id;
            ap->about[0] = 0;
            free(ap->about_text);
            ap->about_text = NULL;
            ui_focus(input_id(ap));
            break;
        case ACT_OPEN:
            open_at(p, pr);
            break;
        }
    if (ap->menu_open && g.painting) menu(ap, r);
    if (ap->pick >= 0 && g.painting) pick_menu(ap, r);
}
