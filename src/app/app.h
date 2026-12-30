// app: Rev, a desktop application for working through GitHub pull requests and issues:
// a local-first inbox, discussions, diffs reviewed change by change, and the review of a
// local repository with comments an agent can answer.
//
// One global, `g`, holds the application. The interface is immediate-mode: every event runs
// the whole interface once with drawing off, then one more pass draws.
#ifndef REV_APP_H
#define REV_APP_H

#include "ai/provider.h"
#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/geom.h"
#include "base/json.h"
#include "base/keys.h"
#include "base/pool.h"
#include "base/str.h"
#include "gfx/font.h"
#include "gfx/gfx.h"
#include "net/hosting.h"
#include "platform/os.h"
#include "platform/window.h"
#include "telemetry/cpu.h"
#include "telemetry/memory.h"
#include "telemetry/telemetry.h"
#include "text/diff.h"
#include "workspace/review.h"

#define REV_VERSION "0.7.5"
#define REV_NAME "Rev"

#ifdef __APPLE__
#define MOD_CMD MOD_SUPER
#else
#define MOD_CMD MOD_CTRL
#endif

// --- theme -----------------------------------------------------------------------------

typedef struct Theme {
    Color bg, panel, raised, border, text, dim, faint, accent, on_accent, sel, hover;
    Color green, red, purple, yellow, blue, orange;
    Color on_yellow; // text on what is filled with yellow: a key's hint, a banner
    Color knob;      // the round part of a switch
    Color add_bg, del_bg, add_word, del_word, hunk_bg, input, code_bg, shadow;
    Color syn_keyword, syn_string, syn_comment, syn_number, syn_type, syn_func;
} Theme;
extern Theme T;

enum { F_UI, F_SMALL, F_MONO, F_BIG, F_COUNT };

// --- icons (ui.c) ------------------------------------------------------------------------

typedef enum Icon {
    IC_NONE,
    IC_PULL,
    IC_MERGED,
    IC_PULL_CLOSED,
    IC_DRAFT,
    IC_ISSUE,
    IC_ISSUE_CLOSED,
    IC_COMMENT,
    IC_CHECK,
    IC_X,
    IC_DOT,
    IC_CLOUD,
    IC_INBOX,
    IC_CLOCK,
    IC_CHEV_RIGHT,
    IC_CHEV_DOWN,
    IC_PLUS,
    IC_SEARCH,
    IC_FILE,
    IC_FOLDER,
    IC_BACK,
    IC_FORWARD,
    IC_MENTION,
    IC_EYE,
    IC_COMMIT,
    IC_BRANCH,
    IC_SETTINGS,
    IC_REPO,
    IC_DOTS,
    IC_DIFF,
    IC_WARN,
    IC_AGENT,
    IC_REFRESH,
    IC_PENCIL,
    IC_FOLLOW, // a sight: the view keeps the agent in sight
    IC_AGENTS, // one agent over several
    IC_BOLT,   // quicker answers
    IC_COPY,
    IC_SEND,    // an arrow pointing up
    IC_STOP,    // a square
    IC_TEAM,    // two people: a team asked to review
    IC_SMILE,   // a face: add a reaction
    IC_MOON,    // a crescent: put a row of the inbox away for later
    IC_ARCHIVE, // a box with its lid: mark a row of the inbox Done
    IC_COUNT
} Icon;

// --- text fields (ui.c) --------------------------------------------------------------------

typedef struct TextEdit {
    ByteBuf buf;
    usize cur, anchor;
    f32 scroll;
    bool preview; // multi-line: shows the Markdown instead
} TextEdit;

// --- the model -------------------------------------------------------------------------------

typedef enum ItemKind { IT_PULL, IT_ISSUE } ItemKind;
typedef enum ItemState { ST_OPEN, ST_DRAFT, ST_MERGED, ST_CLOSED } ItemState;

typedef enum EntryKind {
    EN_BODY,    // the description
    EN_COMMENT, // a general comment
    EN_REVIEW,  // a submitted review; its threads follow it
    EN_EVENT,   // one line: "merged", "requested a review from"...
    EN_COMMIT,
} EntryKind;

enum { RV_COMMENTED, RV_APPROVED, RV_CHANGES, RV_DISMISSED, RV_PENDING };

// The reactions GitHub takes, in the order of its menu.
enum {
    RE_THUMBS_UP,
    RE_THUMBS_DOWN,
    RE_LAUGH,
    RE_HOORAY,
    RE_CONFUSED,
    RE_HEART,
    RE_ROCKET,
    RE_EYES,
    RE_COUNT
};

typedef struct Reactions {
    u32 count[RE_COUNT];
    u8 mine;     // a bit for each the person gave; not known when only REST answered
    bool locked; // GitHub takes no reaction here: a locked conversation
} Reactions;

typedef struct Entry {
    EntryKind kind;
    u64 id;
    Str author, body, text; // text: an event's sentence, a commit's subject
    Str sha;
    i64 time;
    u8 review_state;
    bool is_new;  // since the item was last marked Done, and not by the person
    bool sending; // still in the outbox
    Str subject;  // the node a reaction is given to; empty: none can be
    Reactions react;
} Entry;

typedef struct ThreadComment {
    u64 id;
    Str author, body;
    i64 time;
    bool is_new, sending;
    Str subject; // the node a reaction is given to
    Reactions react;
} ThreadComment;

typedef struct Thread {
    u64 id; // of its first comment; local threads: their own
    u64 review_id;
    Str node_id;
    Str path;
    u32 line, start_line; // 0: outdated on the service
    u32 orig_line;
    bool left;
    bool resolved, outdated;
    bool draft;     // waits for the review to be submitted
    bool on_commit; // local: made on a commit, stays with it
    Str commit;
    Str hunk;  // the lines it was made on, as a diff
    Str quote; // the commented line's own text
    ThreadComment *comments;
    u32 count;
    i64 resolved_at;
} Thread;

enum { CK_PENDING, CK_PASSED, CK_FAILED, CK_SKIPPED };
typedef struct Check {
    Str name, url;
    u64 id;                 // also the job's, when has_log
    i64 started, completed; // seconds since 1970; 0: not yet
    u8 state;
    bool has_log; // a job of GitHub Actions: its log can be asked for once it has ended
} Check;

// The checks of one commit, asked for by themselves while its pull request is on screen. Lives
// in its own arena and is replaced whole.
typedef struct CheckSet {
    Arena *arena;
    Str head; // the commit they are of
    Check *checks;
    u32 count;
} CheckSet;

typedef struct Reviewer {
    Str login;
    u8 state; // RV_*, RV_PENDING: asked and not answered
} Reviewer;

typedef struct CommitInfo {
    Str sha, subject, author;
    i64 time;
} CommitInfo;

// What was fetched about a pull request or an issue. Lives in its own arena and is replaced
// whole when fetched again.
typedef struct ItemData {
    Arena *arena;
    Str title, author, body, url, node_id;
    Str head_ref, base_ref, head_sha, base_sha, head_repo;
    ItemState state;
    i64 created, updated;
    u32 additions, deletions, changed_files, comment_count;
    Str mergeable_state; // clean, blocked, dirty, unstable, behind, draft, unknown
    i8 mergeable;        // -1 unknown
    bool allow_squash, allow_merge, allow_rebase, can_push;
    bool private_repo;
    u32 repo_size_kb;
    Str default_branch;
    Str *labels;
    u32 label_count;
    Str *assignees;
    u32 assignee_count;
    // What can be chosen, read only when the person may change them: the repository's labels and
    // who can be assigned.
    Str *repo_labels;
    u32 repo_label_count;
    Str *assignable;
    u32 assignable_count;
    bool can_triage;       // may label and assign
    bool allow_auto_merge; // the repository lets pull requests merge by themselves
    Str auto_merge;        // the method auto-merge will use ("squash"); empty: it is off
    Entry *entries;
    u32 entry_count;
    Thread *threads;
    u32 thread_count;
    Check *checks;
    u32 check_count;
    Reviewer *reviewers;
    u32 reviewer_count;
    CommitInfo *commits;
    u32 commit_count;
    bool mentions_me, review_requested, team_ping; // across all activity
    // The person's own last word on a pull request: RV_* + 1, 0 when they have not reviewed it;
    // when, and how many commits came after it.
    u8 my_review;
    i64 my_review_at;
    u32 commits_since_review;
    bool new_mention, new_review_request, new_team_ping; // since last Done
    u32 new_count;                                       // new entries and comments
    bool new_commits;
    i64 fetched;
    Str *signed_images; // where the pictures of a private repository can be read, for a while
    u32 signed_image_count;
} ItemData;

typedef struct Item {
    char owner[64], repo[104];
    u32 number;
    ItemKind kind;
    char title[300]; // from the notification, until the data is there
    ItemData *d;
    bool loading;
    char error[200];
    u64 generation; // changes when d does
    // The checks asked for after d was fetched (sync_checks); NULL: those of d are the last.
    CheckSet *checks;
    bool checks_loading;
    i64 checks_asked;       // when they were last asked for by themselves
    char checks_error[160]; // why the last asking failed; empty when it did not
    // the inbox
    bool in_inbox, later, unread;
    char thread_id[32]; // the notification's
    char reason[32];
    i64 notif_time; // the notification's updated_at
    i64 done_at;    // when it was last marked Done: what came after is new
    i64 later_at;
    char done_sha[64]; // the head then: New changes compares with it
    bool own;          // added because it is the person's
    bool notified;     // a system notification was shown for notif_time
    bool cache_tried;  // the copy on disk was looked for
    bool refetch;      // fetch again once the fetch on its way ends: GitHub took a change since
} Item;

// --- settings (store.c) --------------------------------------------------------------------

enum { PING_MENTION = 1, PING_REVIEW = 2, PING_TEAM = 4 };

typedef struct Rule {
    char repos[256];   // "owner/repo, owner/*": any one matches; empty: any
    char authors[160]; // logins
    u8 type;           // 0 any, 1 pull requests, 2 issues
    u8 item_ping;      // PING_*: any one, across all activity
    u8 new_ping;       // PING_*: any one, since last Done
} Rule;

#define MAX_GROUPS 12
#define MAX_RULES 8
typedef struct Group {
    char name[64];
    bool notify, count;
    Rule rules[MAX_RULES];
    u32 rule_count;
} Group;

enum { THEME_SYSTEM, THEME_DARK, THEME_LIGHT };

typedef struct Settings {
    Group groups[MAX_GROUPS]; // the last is the fallback: no rules
    u32 group_count;
    bool own_pulls, own_issues;
    bool notifications;
    bool download_agents; // Claude Agent may be downloaded when it is not in the PATH
    bool status_bar;      // the bar at the bottom, with the meters
    bool menu_bar_icon;   // the item in the system's menu bar (macOS)
    struct {
        bool metrics;     // latencies, counts and gauges, in memory for the session
        bool diagnostics; // the event log, and crash and hang reports in the data folder
        u32 hang_ms;      // the main thread busy this long is a hang; 0: no hang reports
        bool status_bar;  // its button beside the CPU meter, while either is on
    } telemetry;
    char editor[200]; // "code -g {file}:{line}"
    u8 theme;         // THEME_*
    bool preview;     // the inbox's preview pane
    f32 agent_width;  // of the agent's panel, in points; 0: a third of the page
    char recent[12][300];
    u32 recent_count;
    char large_ok[64][170]; // repositories over 100 MB the person agreed to clone
    u32 large_ok_count;
} Settings;

// An external agent, a program that speaks the Agent Client Protocol: an entry of "agents" in
// settings.json, or Claude Agent, which is always there.
typedef struct AgentDef {
    char name[64];
    char **argv, **env; // each ends with NULL
    // Claude Agent as Rev knows it: found in the PATH, among the programs downloaded before,
    // or downloaded (ai/install.h). Its argv is only the program's name.
    bool builtin;
} AgentDef;

// An MCP server of "mcp" in settings.json: a program the agent's panel starts beside Rev Agent,
// and names to an external agent. Rev Agent is offered only the tools of `tools`.
typedef struct McpDef {
    char name[64];
    char **argv, **env, **tools; // each ends with NULL
} McpDef;

// --- the outbox (sync.c) ---------------------------------------------------------------------

typedef enum OutKind {
    OUT_COMMENT,
    OUT_REPLY,
    OUT_REVIEW,
    OUT_MERGE,
    OUT_CLOSE,
    OUT_REOPEN,
    OUT_RESOLVE,
    OUT_UNRESOLVE,
    OUT_DONE,
    OUT_READY,
    OUT_REACT,   // node_id: the comment's, body: the reaction, as GitHub names it
    OUT_UNREACT, // the same, taken back
    // New kinds go last: the outbox file stores them by number.
    OUT_EDIT_COMMENT,   // target: the comment; event: a CM_*; body: its new text
    OUT_DELETE_COMMENT, // target, event: CM_ISSUE or CM_LINE
    OUT_EDIT_TITLE,     // body: the new title
    OUT_EDIT_BODY,      // body: the new description
    OUT_LABEL,          // body: the label's name
    OUT_UNLABEL,        // the same, taken off
    OUT_ASSIGN,         // body: the login
    OUT_UNASSIGN,       // the same, taken off
    OUT_AUTO_MERGE,     // node_id: the pull request's; body: the method, "squash"
    OUT_NO_AUTO_MERGE,  // node_id
    OUT_UPDATE_BRANCH,  // commit: the head it was asked for on
    OUT_CREATE_PULL,    // title, body, head, base; event: 1 for a draft. No number until made
} OutKind;

// Which of GitHub's comments: they are changed at different addresses.
enum { CM_ISSUE, CM_LINE, CM_REVIEW };

typedef struct OutDraft {
    char *path, *body;
    u32 line, start_line;
    bool left;
} OutDraft;

typedef struct OutEntry {
    u64 id;
    OutKind kind;
    char owner[64], repo[104];
    u32 number;
    char login[64]; // whose it is: only sent as them. Empty, from an older file: anyone's
    char *body;     // comment, reply, review summary; merge: the method
    u64 target;     // reply: the comment answered
    char *node_id;  // resolve: the thread's; ready: the pull request's
    char *commit;   // review: the head
    u8 event;       // review: HostReviewEvent
    OutDraft *drafts;
    u32 draft_count;
    char thread_id[32];        // done: the notification's
    char *title;               // create pull: the title
    char head[256], base[256]; // create pull: the branches
    bool sending, failed;
    char error[240];
    u32 tries;
    u64 retry_at_ns;
    i64 created;
    // Taken by GitHub, and still shown over the item's data until it is fetched again from this
    // generation on, or until then (g.applied). Not saved.
    u64 until_generation, until_ns;
} OutEntry;

// A reaction GitHub took, shown until the item's data has it.
typedef struct Reacted {
    char owner[64], repo[104];
    u32 number;
    char subject[128];
    u8 kind;
    bool on;
    u64 until_generation; // the item's data from this generation on was fetched after it
    u64 until_ns;
} Reacted;

// --- diffs (repo.c) ----------------------------------------------------------------------------

typedef struct DLine {
    char kind;          // ' ' '+' '-'
    u32 old_no, new_no; // from 1; 0 on the side it is not on
    Str text;
    DiffSpan *spans; // the words changed, when it was paired
    u32 span_count;
    bool words_done;
    bool cr;     // a carriage return ended it, which the text leaves out
    bool no_eol; // the last line of its file, which does not end with a line break
} DLine;

typedef struct DHunk {
    u32 old_start, old_count, new_start, new_count;
    Str section; // what git prints after the second @@
    DLine *lines;
    u32 line_count;
    char key[33];
} DHunk;

typedef struct DFile {
    Str path, from;
    char status; // A M D R
    bool binary;
    u32 added, removed;
    DHunk *hunks;
    u32 hunk_count;
    char key[33]; // of a file without hunks: what changed, by git's blob ids and modes
} DFile;

typedef struct Diff {
    Arena *arena;
    DFile *files;
    u32 file_count;
    u32 added, removed;
    u32 untracked_left_out; // files git does not track, past DIFF_UNTRACKED_MAX
    Str error;
    // The commit the old side was read from: the merge base when the spec asked for one.
    const char *old_rev;
} Diff;

// What is compared: two revisions of a repository, or a revision and the working tree.
typedef struct DiffSpec {
    char dir[1024];    // the repository: a clone of Rev's, or the person's worktree
    char old_rev[160]; // a commit; with merge_base, where it and the new side parted
    char new_rev[160]; // "" for the working tree
    bool merge_base;
    bool full; // with the unchanged lines
} DiffSpec;

// The untracked files a worktree's diff lists as added; the rest are counted.
#define DIFF_UNTRACKED_MAX 500
// The tree without a file: what a first commit, or a worktree before it, is compared with.
#define EMPTY_TREE "4b825dc642cb6eb9a060e54bf8d69288fbee4904"

// Blocks: runs git. The result is in an arena of its own (diff_free).
Diff *diff_load(const DiffSpec *spec);
// The revision the old side of a diff really is: where the two sides parted with merge_base,
// the empty tree for a worktree without a commit. NULL, and a sentence in error, when old_rev
// is not a revision. Runs git.
const char *diff_old_rev(Arena *arena, const DiffSpec *spec, Str *error);
// What `git diff` printed, read into files, hunks and lines. Never fails: what it cannot read
// is left out.
Diff *diff_parse(Str text);
void diff_free(Diff *d);
// The words changed in the paired lines of a hunk; cached in the diff's arena.
void diff_hunk_words(Diff *d, DHunk *h);
// A hunk as a patch git apply reads.
Str diff_hunk_patch(Arena *arena, const DFile *f, const DHunk *h);

typedef struct TreeEntry {
    Str path;
    u32 depth;
    bool dir, open;
} TreeEntry;

// Runs git; out and err in the arena.
bool repo_git(Arena *arena, const char *dir, Str *out, Str *err, const char *const *args);
// The same for clone and fetch: the token for the remote (empty: none) is in the environment
// of that git alone.
bool repo_git_auth(Arena *arena, const char *token, const char *dir, Str *out, Str *err,
                   const char *const *args);
// <data>/repos/owner/repo.git
void repo_clone_dir(const char *owner, const char *repo, char *out, usize cap);
bool repo_is_cloned(const char *owner, const char *repo);
// The top of the worktree a path is in; false when it is not in a repository.
bool repo_top(const char *path, char *out, usize cap);
// Colors of one line of code, by a small lexer: out[i] is a SYN_* for byte i.
void syntax_line(Str path, Str line, u8 *out);
Color syn_color(u8 s);
enum { SYN_NONE, SYN_KEYWORD, SYN_STRING, SYN_COMMENT, SYN_NUMBER, SYN_TYPE, SYN_FUNC };

// --- local threads (store.c): the comments of a local review, shared with `rev agent` ---------

typedef struct LocalComment {
    u64 id;
    char *author; // "you" or "agent"
    char *body;
    i64 time;
    bool delivered; // an agent was given it
} LocalComment;

typedef struct LocalThread {
    u64 id;
    char *path;
    u32 line, start_line;
    bool left, resolved;
    char *commit; // made on a commit: stays with it; else ""
    char *quote;  // the lines then
    i64 resolved_at;
    Array(LocalComment) comments;
} LocalThread;

typedef struct LocalThreads {
    Array(LocalThread) threads;
    u64 next_id;
    i64 mtime_ns;
    char path[1024];
    bool review_requested;
    char request_note[400];
    int lock; // held between local_threads_begin and local_threads_commit
} LocalThreads;

void local_threads_path(const char *top, char *out, usize cap);
// Reads the file when it changed since the last look; true when it was read.
bool local_threads_load(LocalThreads *t, const char *top);
// Rev and `rev agent` both write the file, so a change to it is made between these two: begin
// takes the lock the two programs share and reads the file as it now is, the caller changes
// `t` (threads found again by id: what it pointed to before is gone), and commit writes it
// and lets the lock go. False when the lock could not be taken, and then nothing is to be
// changed or committed; or when the file could not be written, and then `t` is read again
// from the file at the next load. The person is told with a toast; errno says why.
bool local_threads_begin(LocalThreads *t, const char *top);
bool local_threads_commit(LocalThreads *t);
void local_threads_free(LocalThreads *t);
LocalThread *local_thread_find(LocalThreads *t, u64 id);
LocalThread *local_thread_add(LocalThreads *t, const char *path, u32 line, u32 start, bool left,
                              const char *commit, const char *quote);
void local_thread_reply(LocalThreads *t, LocalThread *th, const char *author, const char *body);
// Whether an agent is listening in this worktree (its heartbeat is fresh).
bool local_agent_listening(const char *top);
void local_agent_disconnect(const char *top);

// --- pages and tabs ------------------------------------------------------------------------------

typedef enum PageKind { PG_INBOX, PG_ITEM, PG_REPO, PG_LOCAL, PG_SETTINGS, PG_CONFIG } PageKind;

enum { SEC_DISCUSSION, SEC_CHANGES, SEC_COMMITS, SEC_CHECKS }; // an item
enum { RS_HOME, RS_FILES, RS_COMMITS, RS_PULLS, RS_ISSUES };   // a repository
enum { LS_REVIEW, LS_FILES, LS_COMMITS, LS_DISCUSSION };       // a local repository
enum { SET_GENERAL, SET_INBOX, SET_NOTIFICATIONS, SET_STORAGE, SET_ABOUT };
// What a PG_CONFIG page shows: the person's two files, and the defaults, which are not files.
enum { CFG_SETTINGS, CFG_KEYMAP, CFG_DEFAULT_SETTINGS, CFG_DEFAULT_KEYMAP };
enum { FILTER_UNREVIEWED, FILTER_REVIEWED, FILTER_ALL };

typedef struct DiffRow DiffRow;

// A diff being read: the Changes of a pull request, of a commit, of a local repository.
typedef struct DiffView {
    DiffSpec spec;
    Diff *diff;
    bool loading;
    u64 request; // the last load asked for; older answers are dropped
    char error[300];
    u8 filter;
    ReviewStore store;
    char store_path[1024];
    Array(DiffRow) rows;
    f32 scroll, tree_scroll, content_h;
    f32 scroll_x; // the code moved sideways, under the line numbers that stay
    f32 code_w;   // the widest line painted since what is shown last changed
    u32 cursor;   // a row
    bool tree_focus;
    u32 tree_cursor;
    Array(u32) collapsed; // files folded, by hash of the path
    // a comment being written
    bool composing;
    u32 compose_file, compose_line, compose_start;
    bool compose_left;
    u64 compose_reply; // a thread being answered instead
    u64 compose_edit;  // a draft being changed
    bool compose_suggest;
    bool compose_kept; // its line or thread went away: the text waits for the next comment
    TextEdit compose;
    // Lines being selected with the pointer, from select_row to the row under it: while
    // Shift C is held, or while the button pressed on a line's + is (select_drag).
    bool selecting, select_drag;
    u8 select_for; // what the held key asks of the lines: 0 a comment, 1 explain, 2 ask
    u32 select_row;
    u64 reposition;    // a stale draft waiting for its new line
    u64 show_original; // a thread whose original lines are shown
    // a file being edited (local)
    bool editing;
    char edit_path[1024];
    TextEdit edit;
    u64 edit_hash; // of the file as it was read: Save writes over nothing else
    usize edit_len;
    bool edit_conflict; // Save found another content on disk, and waits for the person
    f32 edit_scroll, edit_h;
    u64 seen_generation;
    i64 loaded_at;
    f32 compose_h;
    u64 revert_arm; // a hunk whose Revert was clicked once
    u64 revert_arm_ns;
    bool use_hover; // the pointer moved last: it names the target, not the cursor
    char pending_path[512];
    u32 pending_line;
} DiffView;

typedef struct FilesView {
    char rev[160];
    Arena *arena;
    Str *paths; // sorted
    u32 path_count;
    bool loaded, loading;
    Array(TreeEntry) tree;
    Array(u64) open; // folders open, by hash
    u32 cursor;
    f32 tree_scroll;
    bool tree_focus;
    // the file shown
    char path[1024];
    Arena *file_arena;
    Str text;
    Str *lines;
    u32 line_count;
    bool file_loading, binary;
    f32 scroll;
    u32 line_cursor;
    bool blame_on, blame_loading;
    struct GitBlameLine *blame;
    u32 blame_count;
    u32 goto_line;
    u64 request;
    bool tree_dirty;
    u64 blame_job;
    char dir[1024];
    bool worktree;
} FilesView;

typedef struct CommitsView {
    Arena *arena;
    struct GitCommit *commits;
    u32 count;
    bool loaded, loading;
    f32 scroll;
    u32 cursor;
    char rev[160];
    char path[512];
    char dir[1024];
} CommitsView;

typedef struct ListView { // a repository's pull requests or issues
    Arena *arena;
    struct ListRow *rows;
    u32 count;
    bool loaded, loading;
    char error[200];
    f32 scroll;
    u32 cursor;
    u64 job;
    u8 section;
} ListView;

typedef struct Page {
    PageKind kind;
    char owner[64], repo[104];
    u32 number;
    u8 section;
    char path[1024]; // PG_LOCAL: the top of the worktree
    // a diff other than the item's whole change
    char range_old[160], range_new[160]; // a commit, or New changes
    char range_title[200];
    f32 scroll, scroll2;
    u32 cursor;
    bool pane_focus;
    DiffView *dv;
    FilesView *fv;
    CommitsView *cv;
    ListView *lv;
    TextEdit comment; // the reply box of a discussion
    u64 reply_thread;
    TextEdit reply;
    // Checks: the one chosen (0: the first), and where the list and its log are scrolled to
    u64 check;
    f32 check_scroll, log_scroll, log_scroll_x;
    char goto_path[512]; // a file and line the Changes are to open at
    u32 goto_line;
    char history_path[512]; // Commits: the file whose history they are; empty: all of them
    bool fetch_tried;
    u8 disc_filter; // local Discussion: 0 open, 1 resolved
    // local
    char base[160]; // what the worktree is compared with
    LocalThreads threads;
    char branch[200];
    i64 local_poll;
    Arena *readme_arena;
    Str readme;
    bool readme_loaded;
    bool was_listening;
    bool request_seen;
    // The agent's panel (agentpanel.c): kept while the page is.
    struct AgentPanel *agent;
    bool agent_open;
    // Where the agent last was in a file while the person follows it: tinted in the diff and
    // in Files for a while (agent_mark).
    char agent_path[512];
    u32 agent_first, agent_last; // lines, from 1; 0 and 0: the file, no line in particular
    u8 agent_how;                // a ToolVisit (ai/tools.h): it read, wrote, or works there
    u64 agent_ns;                // when; 0: nowhere
    // PG_CONFIG: the text is in `comment`
    bool config_loaded;
    f32 config_h;
} Page;

typedef struct Tab {
    Array(Page *) hist;
    u32 pos;
} Tab;

typedef struct ClosedTab {
    Page page; // a copy without its views
} ClosedTab;

// --- the application
// -------------------------------------------------------------------------------

typedef enum Overlay {
    OV_NONE,
    OV_LAUNCHER,
    OV_GOTO,
    OV_ITEM_MENU,
    OV_REVIEW,
    OV_SYNC,
    OV_SEARCH,
    OV_MERGE_MENU,
    OV_BASE,
    OV_AGENT_MENU,
    OV_ABOUT,
    OV_REACT,
    OV_LABELS,
    OV_ASSIGNEES,
    OV_NEW_PULL,
} Overlay;

enum { ED_NONE, ED_TITLE, ED_BODY, ED_COMMENT, ED_DELETE }; // App.edit.what

// --- the status bar: what Rev uses, and what it measures about itself (statusbar.c) ---------

#define FRAME_BUDGET_MS 8.0f
#define METER_SAMPLES 120

typedef struct FrameMeter {
    f32 work_ms[METER_SAMPLES]; // time spent producing each frame
    u32 head, count;
    f32 shown_work_ms, shown_fps; // refreshed a few times per second
    u32 frames_since_refresh;
    f64 interval_sum_ms;
    // Since the last usage sample: how many frames, their total and longest time.
    u32 period_frames;
    f32 period_work_ms, period_max_ms;
} FrameMeter;

// What the application itself uses, sampled twice a second: the status bar shows the last
// half minute, the performance panel all of it.
#define USAGE_SAMPLES 60
#define USAGE_HISTORY 240
#define USAGE_PERIOD_S 0.5
// The shares of the processor are taken over this many samples (two seconds), so they read
// steadily.
#define USAGE_PARTS_SPAN 4
typedef struct UsageMeter {
    f32 cpu[USAGE_HISTORY];    // percent of one core; above 100 with several threads busy
    f32 memory[USAGE_HISTORY]; // megabytes
    f32 fps[USAGE_HISTORY];    // frames drawn per second: few when nothing moves
    f32 frame_ms[USAGE_HISTORY], frame_max_ms[USAGE_HISTORY]; // mean and longest frame
    u32 head, count;                                          // ring over USAGE_HISTORY
    u64 last_ns, last_cpu_ns;
    // Who used the processor, while the performance panel is open: a sample of each part's
    // time every period, the shares over the last USAGE_PARTS_SPAN of them.
    u64 draw_cpu_ns; // the main thread's time spent drawing frames
    CpuSample parts[USAGE_PARTS_SPAN + 1];
    u32 parts_head, parts_count;
    CpuShare shares[CPU_PARTS_MAX];
    u32 share_count;
    f32 rev_percent, processes_percent; // over the same span
    // What holds the memory, sampled with the parts.
    u64 last_memory;           // bytes: Rev's footprint at the last sample
    OsChildUsage children[24]; // the programs it started, at the last sample of the parts
    u32 child_count;
    MemoryPart memory_parts[MEMORY_PARTS_MAX + 1];
    u32 memory_count;
    u64 memory_programs; // bytes the programs it started hold
} UsageMeter;

// The two panels above the status bar, and what the application measures for them.
typedef struct StatusView {
    bool perf_open, tel_open;
    RectF perf_rect, tel_rect; // of the last pass
    RectF pills[3];            // the frame meter, the usage meter, the telemetry button
    u8 page;                   // of the telemetry panel
    u8 sel_group;              // the series shown in the chart, by name: the list is re-sorted
    char sel_name[TEL_NAME_MAX];
    f32 scroll; // of the page's list
    // Refreshed at most twice a second, for the status bar: warnings and errors logged since
    // the panel was last open, and the 95th percentile of input to frame.
    u64 seen_uptime, problem_uptime;
    u32 unseen;
    f64 input_p95;
    u64 checked_generation, checked_ns, usage_ns;
    u64 input_ns;              // the first input not yet answered by a frame, from tel_now
    bool configured;           // the settings below were applied once
    bool metrics, diagnostics; // as last applied
    u32 hang_ms;               // as last applied
    TelReport previous[4];     // sessions that did not end cleanly, found at start
    u32 previous_count;
    u64 last_frame_ns; // when the last frame began
} StatusView;

// What the dialog that opens a pull request for a local review's branch holds.
typedef struct NewPull {
    char owner[64], repo[104], head[200];
    char problem[300]; // why it cannot be made now; empty: it can
    u32 unpushed;      // commits not on GitHub yet
    TextEdit title, body, base;
    bool draft;
    f32 dialog_h; // of the last pass: the box is drawn before what it holds
} NewPull;

typedef struct App {
    FrameMeter meter;
    UsageMeter usage;
    StatusView status;
    Window *window;
    Renderer *r;
    FontSet *fonts[F_COUNT];
    ThreadPool *pool;
    Arena *frame; // cleared every pass
    f32 scale;
    int w, h;
    bool dirty, quit, hidden;
    u64 now_ns;
    i64 now; // seconds since 1970

    // one pass
    Event ev;
    bool painting;
    f32 mx, my;
    bool mouse_down;
    bool hints;        // "/" was pressed: shortcuts are shown beside their actions
    bool ev_used;      // the event was taken by something
    u64 focus;         // the text field the keys go to; 0: none
    u64 focus_next;    // asked for during this pass
    bool any_field;    // a focused field was laid out this pass
    u64 hot;           // what the pointer pressed
    bool focus_req;    // the focus changes at the end of this pass
    bool swallow_text; // the text of a key that was a shortcut is not typed
    u64 te_drag;       // the field a selection is dragged in
    // A scrollbar is dragged by its thumb. Whether the pointer is on one is known from the
    // pass before, so that a press on it is taken before the rows under it hear it; the one
    // dragged is known by the address of its offset, which is only ever compared.
    bool scroll_hot;        // the pointer was on a thumb in the last pass
    bool scroll_press;      // the button went down on it: the scrollbar there takes the drag
    const f32 *scroll_drag; // the offset being dragged
    f32 scroll_grab;        // from the start of the thumb to where it was pressed
    f32 clip_stack[16][4];
    u32 clip_count;
    char tooltip[300];
    f32 tip_x, tip_y;
    char toast[300];
    u64 toast_until_ns;
    MouseCursor cursor_shape;

    // GitHub
    char token[HOST_MAX_TOKEN + 1];
    char login[64];
    char api_base[200];
    bool connected, connecting;
    char connect_error[300];
    TextEdit token_field;

    // the model
    Array(Item *) items;
    Settings settings;
    // The agent: the model of "ai" in settings.json, and the external agents of "agents".
    AiConfig ai;
    Array(AgentDef) agents;
    char *agents_json; // "agents" as the person wrote it, to write it back
    Array(McpDef) mcp;
    char *mcp_json; // "mcp" as the person wrote it
    Array(OutEntry *) outbox;
    // Reactions GitHub took and the item's data may not show yet: until it is fetched again
    // after them, or for a few minutes.
    Array(Reacted) reacted;
    // Changes GitHub took that the item's data may not show yet: shown over it, like the outbox.
    Array(OutEntry *) applied;
    u64 out_next_id;
    bool out_busy;
    char data_dir[900];
    char config_dir[900]; // settings.json and keymap.json

    // sync
    bool syncing;
    i64 last_sync, last_sync_ok;
    char sync_error[300];
    u64 next_poll_ns;
    u32 jobs;            // background jobs running, of any kind
    u64 repo_generation; // changes when a clone or a fetch ends

    // tabs
    Array(Tab) tabs;
    u32 tab;
    Array(ClosedTab) closed;
    Overlay overlay;
    // overlays' state
    TextEdit launcher;
    u32 launcher_cursor;
    bool goto_new_tab;
    f32 menu_x, menu_y;
    Item *menu_item;
    char react_subject[128]; // the reactions' menu: the node it is for, what the person gave
    u8 react_mine;
    u8 review_event;
    TextEdit review_body;
    TextEdit search;
    struct SearchState *search_state;
    TextEdit inbox_filter; // the repositories the inbox is narrowed to
    bool inbox_filter_open;
    u32 inbox_cursor;
    bool inbox_pane_focus;
    f32 inbox_scroll, preview_scroll, preview_h;
    u64 preview_thread;
    TextEdit preview_thread_reply;
    TextEdit preview_reply;
    u8 merge_method;
    // What is being edited in place: a title, a description or a comment, or a comment whose
    // deletion waits to be confirmed. One at a time.
    struct {
        u8 what;         // ED_*
        u8 comment_kind; // CM_*
        u64 id;          // the comment's
        char owner[64], repo[104];
        u32 number;
        TextEdit text;
    } edit;
    TextEdit pick_filter; // of the labels' and the assignees' lists
    f32 pick_scroll;
    NewPull new_pull; // the dialog that opens a pull request for a local review's branch
    u8 about_button;  // the About panel: 0 OK, 1 Copy
    u32 settings_section;
    TextEdit fields[8]; // of the settings page
    u64 fields_for;
    // scripting, for tests
    const char *script;
    u32 timer;
} App;

extern App g;

// --- ui.c
// ------------------------------------------------------------------------------------------

void theme_set(bool dark);
bool theme_dark(void);
f32 px(f32 points); // points to framebuffer pixels
FontMetrics fm(int font);
f32 text_w(int font, Str s);
Str text_fit(int font, Str s, f32 room);
Str text_fit_bold(int font, Str s, f32 room);
Str text_fit_style(int font, Str s, f32 room, u32 style); // FONT_REGULAR, FONT_BOLD
f32 draw_text(int font, Str s, f32 x, f32 y, Color c);    // y: top of the line box
f32 draw_text_bold(int font, Str s, f32 x, f32 y, Color c);
f32 draw_text_style(int font, Str s, f32 x, f32 y, Color c, u32 style);
void draw_rect(RectF r, Color c);
void draw_box(RectF r, Color fill, f32 radius, f32 border, Color border_color);
void draw_icon(Icon icon, f32 x, f32 y, f32 size, Color c);
// The application's logo: as pixels (for the window's icon), and drawn.
void logo_render(int size, u8 *rgba, bool premultiplied);
// With the margin and the shadow an application icon has.
void logo_icon(int size, u8 *rgba);
// Its strokes alone, black with straight alpha: the icon of the system's menu bar.
void logo_glyph(int size, u8 *rgba);
void draw_logo(f32 x, f32 y, f32 size);
void clip_push(RectF r);
void clip_pop(void);
bool clip_visible(f32 y, f32 h);   // whether a band of the current clip shows
bool clip_visible_x(f32 x, f32 w); // the same for a column

u64 ui_id(const char *name, u64 salt);
bool ui_hover(RectF r);
bool ui_click(RectF r); // a left press inside
bool ui_click_button(RectF r, u32 button);
bool ui_key(u32 key, u32 mods); // the event is this key, and no text field has the keys
bool ui_key_any_focus(u32 key, u32 mods);
void ui_use(void);
void ui_focus(u64 id);
void ui_toast(const char *fmt, ...) REV_PRINTF(1, 2);
void ui_tip(RectF r, const char *text);
// A scroll offset moved by the wheel over r, or by dragging the thumb of its scrollbar, and
// kept within the content. The bar is along the right edge of r; the _x pair is for content
// wider than r, with the bar along the bottom, and hears the wheel only when it is turned
// more sideways than up or down, so that a trackpad scrolling down does not drift.
void ui_scroll(RectF r, f32 content_h, f32 *scroll);
void ui_scrollbar(RectF r, f32 content_h, f32 scroll);
// Called at the start of a pass, once the event is known and before any view: true when the
// event is a press on the thumb of a scrollbar, which then takes it.
bool ui_scroll_begin(void);
void ui_scroll_x(RectF r, f32 content_w, f32 *scroll);
void ui_scrollbar_x(RectF r, f32 content_w, f32 scroll);
// A key as it is written beside an action ("\xe2\x8c\x98T"), the person's own when keymap.json
// gave the action one; "" when it has none. In the frame's arena.
const char *ui_key_text(u32 key, u32 mods);
// A key badge, shown while hints are on.
f32 ui_hint(f32 x, f32 y, u32 key, u32 mods);
f32 ui_hint_w(u32 key, u32 mods);
// A button: its width fits the label. Triggered by a click or by its key.
bool ui_button(f32 *x, f32 y, const char *label, u32 key, u32 mods, int style);
// BTN_ACTIVE: a button that is on, as the one of a panel that is open.
enum { BTN_PLAIN, BTN_PRIMARY, BTN_DANGER, BTN_GHOST, BTN_GREEN, BTN_ACTIVE };
f32 ui_button_w(const char *label, u32 key, u32 mods);
f32 ui_button_h(void);
// A tab of a row of them ("Discussion  Changes  Commits").
bool ui_tab(f32 *x, f32 y, const char *label, bool active, u32 key, u32 mods, int count);
bool ui_switch(f32 x, f32 y, bool *on);
bool ui_checkbox(f32 x, f32 y, int state); // 0 off, 1 on, 2 partial; true when clicked

void te_set(TextEdit *t, Str s);
Str te_str(const TextEdit *t);
void te_free(TextEdit *t);
// A field of one line. True when Enter was pressed in it.
bool te_field(TextEdit *t, u64 id, RectF r, const char *placeholder, bool secret);
// A field of several lines, as tall as its text (at least min_lines). True on Cmd Enter.
// *h is its height.
bool te_area(TextEdit *t, u64 id, f32 x, f32 y, f32 w, int min_lines, const char *placeholder,
             f32 *h, bool mono);
// A line of a field of code that has something to say: a warning, or an error.
typedef struct CodeMark {
    u32 line; // from 1
    bool error;
} CodeMark;
// A field of code as wide as w: numbers of the lines, the bytes colored by styles (SYN_*, one
// for each byte of the text; NULL for none), the marked lines. cursor_y gets the top of the
// line the cursor is on.
void te_code(TextEdit *t, u64 id, f32 x, f32 y, f32 w, bool readonly, const u8 *styles,
             const CodeMark *marks, u32 mark_count, f32 *h_out, f32 *cursor_y);

// Markdown, wrapped to w. Returns its height; draws when painting. Links can be clicked.
f32 md_draw(Str text, f32 x, f32 y, f32 w);
// The same for text an agent wrote: an image in it is shown as its link and never fetched,
// since asking for an address is a way to send what the agent read to whoever chose it.
f32 md_draw_links_only(Str text, f32 x, f32 y, f32 w);
// The HTML that GitHub's comments carry, made into what the Markdown reader knows: <strong>
// and <em> as emphasis, a <picture> as its image for the theme (its dark source when `dark`),
// and the lines of <dl> and <dd> that only lay a <details> out left out. In the arena.
Str md_prepare(Arena *arena, Str text, bool dark);
// The first <details> of the text, outside code: what comes before it, its <summary>, what it
// holds and what follows its </details>. False when there is none.
bool md_details(Str text, Str *before, Str *summary, Str *body, Str *after);
void md_cache_clear(void);
// Between the two, nothing is drawn and nothing is clicked: for measuring.
void measure_begin(void);
void measure_end(void);
// One paragraph of plain text, wrapped.
f32 text_wrap(int font, Str s, f32 x, f32 y, f32 w, Color c);
const char *time_ago(i64 t);
const char *fmt(const char *format, ...) REV_PRINTF(1, 2); // in the frame's arena
Str sfmt(const char *format, ...) REV_PRINTF(1, 2);
u64 hash_cstr(const char *s);
void copy_str(char *out, usize cap, Str s);
#define CS(s) str_from_cstr(s)

// --- store.c
// ---------------------------------------------------------------------------------------

void store_init(void);
const char *store_path(const char *name);  // <data>/name, in the frame's arena
const char *config_path(const char *name); // <configuration folder>/name, likewise
// Writes a file Rev keeps, whole or not at all. False when it could not (see errno): the
// person is told with a toast, once for a file until a write of it works again. Every save
// below returns what this did.
bool store_write(const char *path, Str data);
// What settings.json would say with every key at its default.
void settings_default_text(ByteBuf *out);
// Writes settings.json as the settings now are, even when nothing changed.
bool settings_write_file(void);
void settings_load(void);
bool settings_save(void);
void settings_add_recent(const char *what);
void inbox_load(void);
bool inbox_save(void);
void outbox_load(void);
bool outbox_save(void);
bool token_load(void);
bool token_save(void);   // the file is the person's alone, mode 0600
bool token_forget(void); // removes the file, whatever g.token holds
Item *item_find(const char *owner, const char *repo, u32 number);
Item *item_get(const char *owner, const char *repo, u32 number, ItemKind kind);
// The group an item belongs to: the first whose rules match, else the last.
u32 item_group(const Item *it);
bool item_is_new_ping(const Item *it);
// What the inbox's row says of the person's review of a pull request.
typedef enum ReviewMark {
    RM_NONE,
    RM_ASKED,    // they are among the reviewers asked, by name (or the notification says so)
    RM_TEAM,     // a team is asked, and they are not named and have not reviewed it
    RM_REVIEWED, // they reviewed it, and are not asked again: see ItemData.my_review
} ReviewMark;
ReviewMark item_review_mark(const Item *it);
// Draft comments of a review not yet submitted, kept per item.
typedef struct Draft {
    u64 id;
    char *path, *body, *quote;
    u32 line, start_line;
    bool left;
} Draft;
typedef Array(Draft) Drafts;
Drafts *drafts_of(const Item *it);
bool drafts_save(const Item *it);
Draft *draft_add(const Item *it, const char *path, u32 line, u32 start, bool left, const char *body,
                 const char *quote);
// The draft is gone from memory either way; false when its file could not follow.
bool draft_remove(const Item *it, u64 id);
bool drafts_clear(const Item *it);

// --- gh.c
// ------------------------------------------------------------------------------------------
// The signed addresses of pictures in GitHub's answer with the rendered HTML of an item, as a
// JSON array of strings, at most 200, each once.
// Only those of the service: under githubusercontent.com, or of the API's own host.
Str gh_signed_images(Arena *arena, Str answer);
// An owner's or a repository's name as GitHub allows it: letters, digits, "-", "_" and ".".
bool gh_name_ok(Str s);
// A commit id: 7 to 64 hexadecimal digits.
bool gh_sha_ok(Str s);

// These run in jobs, and the main thread changes g.token when the person connects or
// disconnects: each takes the token its job copied when it was started.
HostClient gh_client(Arena *arena, const char *token, const char *owner, const char *repo);
// One exchange, sent as the account of the token; the answer's body in the arena. False with
// *error for no answer; a status outside 2xx is false too, with the service's message.
bool gh_call_as(Arena *arena, const char *token, const char *method, Str url, Str body, Str *out,
                int *status, Str *error);
// Every page of a list, as a JSON array of the pages: "[<page>,<page>]".
bool gh_pages(Arena *arena, const char *token, Str url, u32 max_pages, ByteBuf *out, Str *error);
// Everything about an item in one document, as cached on disk.
bool gh_fetch_item(Arena *arena, const char *token, const char *owner, const char *repo, u32 number,
                   ItemKind *kind, Str *doc, Str *error);
// Reads such a document. NULL when it is not one.
ItemData *gh_parse_item(Str doc, ItemKind *kind, i64 done_at, const char *login);
// An item whose state is asked of GitHub with others, in one request.
typedef struct StateRef {
    char owner[64], repo[104];
    u32 number;
    ItemState state; // as GitHub says it now, when known
    bool known;
} StateRef;
#define STATE_REFS_MAX 100
// The body of the GraphQL request that asks the states of these items, at most STATE_REFS_MAX.
// One whose owner or repository is not a name GitHub gives is left out of it.
Str gh_states_request(Arena *arena, const StateRef *refs, u32 count);
// Reads the answer into the same items: state and known, for each one GitHub told of.
void gh_states_parse(Arena *arena, Str answer, StateRef *refs, u32 count);
// A reaction by GitHub's names: "THUMBS_UP" in GraphQL, "+1" in REST. -1 for another.
i32 react_from_name(Str name);
const char *react_name(u32 kind);  // "THUMBS_UP"
const char *react_emoji(u32 kind); // as UTF-8
const char *react_words(u32 kind); // "thumbs up"
void item_data_free(ItemData *d);
// Reads the pages of a commit's checks, as gh_pages gives them. NULL when they are not that.
CheckSet *gh_parse_checks(Str pages, Str head);
void check_set_free(CheckSet *set);
// "https://github.com/o/r/pull/12", "o/r#12", "o/r": what the launcher is given.
bool gh_parse_ref(Str text, char *owner, usize ocap, char *repo, usize rcap, u32 *number,
                  bool *is_issue, bool *typed);
// The repository of GitHub a git remote's address names: "git@github.com:o/r.git",
// "https://github.com/o/r", "ssh://git@github.com/o/r.git". False for another host.
bool gh_remote_repo(Str url, char *owner, usize ocap, char *repo, usize rcap);

// --- sync.c
// ----------------------------------------------------------------------------------------

void sync_connect(void);         // finds the token and asks who it is
void sync_tick(void);            // called on the timer: polls, sends the outbox
void sync_now(void);             // Refresh
void sync_item(Item *it);        // fetches an item again, in the background
void sync_item_cached(Item *it); // reads it from the disk, when it is there
// Asks only the checks of a pull request's head again, in the background.
void sync_checks(Item *it);
void sync_ensure_clone(const char *owner, const char *repo, bool force);
bool sync_cloning(const char *owner, const char *repo);
void sync_fetch_pull(const char *owner, const char *repo, u32 number, const char *base_ref);
bool sync_large_ok(const char *owner, const char *repo);
void sync_allow_large(const char *owner, const char *repo);
const char *sync_clone_error(const char *owner, const char *repo);
// Fetches a pull request's commits into the clone. Blocks; for jobs.
bool sync_fetch_pull_refs(Arena *arena, const char *token, const char *owner, const char *repo,
                          u32 number, const char *base_ref, Str *error);
OutEntry *outbox_add(OutKind kind, const Item *it);
// Queues an entry whose fields are set. False when the outbox could not be saved: the entry is
// then freed, not queued, and the person told, so that the caller keeps what it would send.
bool outbox_push(OutEntry *e);
void outbox_retry(OutEntry *e);
void outbox_discard(OutEntry *e);
// Whether the account connected is the one that made it.
bool out_is_mine(const OutEntry *e);
// The entry made before it for the same pull request or issue that still waits, or NULL: an
// item's entries are sent in the order they were made.
const OutEntry *out_held_by(const OutEntry *e);
// Whether a sending that failed is tried again by itself. status: GitHub's, 0 without an answer.
bool out_tries_again(OutKind kind, int status, Str error);
// At quit: waits for the entry being sent and records what became of it.
void sync_shutdown(void);
// Out of the inbox, and its notification marked as done on GitHub through the outbox. False,
// with the item left as it was, when that could not be queued (a toast said why).
bool item_done(Item *it);
void item_later(Item *it);
void item_add_to_inbox(Item *it);
u32 inbox_count(void);
// The first items of the inbox in its order, without those put away for later, into out (at
// most cap). Returns how many there are in all: what inbox_count says.
u32 inbox_first(const Item **out, u32 cap);
// One reason a row of the inbox gives for being there: a label on its second line.
typedef struct RowChip {
    Icon icon;
    Color color;
    const char *name;   // a literal, or in g.frame
    const char *tip;    // the same
    bool dot;           // commits came after the person's review
    bool opens_changes; // a click opens "New changes"
} RowChip;
enum { ROW_CHIPS_MAX = 5 };
u32 inbox_chips(const Item *it, RowChip out[ROW_CHIPS_MAX]);

// --- views
// ---------------------------------------------------------------------------------------------

void inbox_view(RectF r);
void inbox_filter_open(void); // shows the filter of the inbox and gives it the keys
void item_view(Page *p, RectF r);
void repo_view(Page *p, RectF r);
void local_view(Page *p, RectF r);
void settings_view(Page *p, RectF r);
void connect_view(RectF r);

// The discussion of an item, used by the page and by the inbox's preview (p NULL).
void discussion_view(Item *it, RectF r, f32 *scroll, f32 *content_h, TextEdit *comment, Page *p,
                     bool keys);
void item_icon(const Item *it, Icon *icon, Color *color);

// checks.c
// The checks to show for an item: the last ones asked for.
const Check *item_checks(const Item *it, u32 *count);
bool item_checks_pending(const Item *it);
// When the checks of a pull request on screen are to be asked for again, in seconds since
// 1970: soon while one runs, now and then otherwise. 0: never, there is nothing to ask.
i64 item_checks_due(const Item *it);
void checks_section(Page *p, Item *it, RectF r);
// Shows the Checks of an item with one of them chosen: in the page given, or in a new tab.
void checks_open(Item *it, Page *p, u64 check);

// A thread of comments as it is drawn, wherever it comes from.
typedef struct TComment {
    Str author, body;
    i64 time;
    bool is_new, sending;
    bool github; // the author is a login of GitHub: shown with their avatar
    Str subject; // with item of the ThreadView: its reactions are shown and can be given
    const Reactions *react;
    u64 id; // of GitHub, with item: the person's own can be edited and deleted
} TComment;
typedef struct ThreadView {
    u64 id;
    Str path;
    u32 line;
    bool resolved, draft, detached, code_changed, stale;
    bool show_path;    // the discussion: where it is
    bool show_snippet; // the lines it was made on
    bool target;       // the cursor is on it
    bool can_resolve, local;
    bool proposal; // a comment the agent proposes: accepted, discussed or dismissed
    Str hunk;
    TComment *comments;
    u32 count;
    Item *item; // of GitHub: the comments' reactions
} ThreadView;
enum {
    TA_NONE,
    TA_REPLY,
    TA_RESOLVE,
    TA_EDIT,
    TA_DELETE,
    TA_REPOSITION,
    TA_OPEN,
    TA_ORIGINAL,
    TA_ACCEPT,
    TA_DISCUSS,
    TA_DISMISS,
};
f32 thread_draw(const ThreadView *tv, f32 x, f32 y, f32 w, int *action);
void item_send_resolve(Item *it, const Thread *t);
bool item_send_reply(Item *it, u64 thread, Str body); // false: see outbox_push
// Reactions as they are to be shown: those of the item's data, then those GitHub took since and
// those still in the outbox.
Reactions react_effective(const Item *it, Str subject, const Reactions *base);
// Gives the person's reaction to a comment, or takes it back, through the outbox.
void react_set(Item *it, Str subject, u32 kind, bool on);
// The row under a comment: its reactions, each a button, and the one that adds another.
f32 react_row(Item *it, Str subject, const Reactions *base, f32 x, f32 y, f32 w);
void react_menu(void);
// What the person changed and GitHub may not show yet, laid over the item's data: what waits in
// the outbox, then what GitHub took since the data was fetched (g.applied).
Str item_title_shown(const Item *it);
Str item_body_shown(const Item *it);
// A comment as it is to be shown: false when it was deleted. *tag says it is being saved or
// failed to be; NULL otherwise.
bool comment_shown(const Item *it, u8 kind, u64 id, Str *body, const char **tag);
Str *item_labels_shown(const Item *it, u32 *count); // in the frame's arena
Str *item_assignees_shown(const Item *it, u32 *count);
Str item_auto_merge_shown(const Item *it); // the method; empty when it is off
// Gives a label or an assignee, or takes it off, through the outbox. A change the other way that
// has not left yet is cancelled instead.
void item_toggle(Item *it, OutKind on_kind, OutKind off_kind, Str value, bool on);
// Entries of the outbox and of g.applied that are about an item, in the order they were made;
// *i starts at 0. Those GitHub took are dropped once the item was fetched again after them.
const OutEntry *out_next_shown(const Item *it, usize *i);
void labels_menu(void);
void assignees_menu(void);
f32 page_crumbs(RectF r, const char *root, const char *section, const char *leaf, int *clicked);
void merge_menu(void);
void review_dialog(void);
// Where a draft of a review stands against the pull request's diff; d is NULL until the diff
// was read. Only a draft on a line the diff shows can be sent.
typedef enum DraftCheck { DRAFT_VALID, DRAFT_DETACHED, DRAFT_UNCHECKED } DraftCheck;
DraftCheck draft_check(const Diff *d, const Draft *dr);
void item_menu(void);

// diffview.c
DiffView *dv_new(void);
void dv_free(DiffView *dv);
void dv_set_spec(DiffView *dv, const DiffSpec *spec, const char *store_key);
// Whose marks of what was reviewed the view reads and writes; nothing is read again when the
// key is the one it has.
void dv_set_store(DiffView *dv, const char *store_key);
void dv_reload(DiffView *dv);
// item: the pull request the diff is of, or NULL; lt: a local review's threads, or NULL.
void dv_view(DiffView *dv, RectF r, Item *item, Page *page);
u32 dv_unreviewed(DiffView *dv, u32 *total);
bool dv_has_line(DiffView *dv, Str path, u32 line, bool left);
// Whether a diff shows that line of that side of a file.
bool diff_has_line(const Diff *d, Str path, u32 line, bool left);
// Whether the loaded diff has a file at `path`.
bool dv_has_file(DiffView *dv, Str path);

// One line of code, colored by its language; the spans are words changed (diffview.c). Returns
// where the line ends.
f32 code_draw(Str path, Str text, const DiffSpan *spans, u32 span_count, Color mark, f32 x, f32 y);

// files.c
void files_view(Page *p, RectF r, const char *dir, const char *rev, bool worktree);
void commits_view(Page *p, RectF r, const char *dir, const char *range, bool pull);
void search_overlay(void);
void search_open(const char *dir, const char *rev, bool worktree);
// A file larger than this is not read to be shown.
#define FILE_SHOWN_MAX MB(8)
// What a search keeps: lines of one file (asked of git), and results in all.
#define SEARCH_PER_FILE "--max-count=100"
#define SEARCH_HITS_MAX 500
typedef struct SearchHit {
    Str path, text;
    u32 line;
} SearchHit;
// The names git lists with -z, each ended by a NUL: any byte a name can hold is kept.
Str *files_split_names(Arena *arena, Str text, u32 *count);
// What `git grep -n --null` printed, read into at most SEARCH_HITS_MAX results (more: there
// were others). `skip` bytes begin each name: "revision:" when a revision was searched. A
// record that cannot be read is left out.
u32 search_parse(Arena *arena, Str out, usize skip, SearchHit **hits, bool *more);
// The dialog that opens a pull request for a local review's branch.
void new_pull_dialog(void);

// tabs and navigation (main.c)
Page *page_cur(void);
Page *page_new(PageKind kind);
void page_free(Page *p);
void nav_to(Page *p, bool new_tab); // takes the page
void nav_item(const char *owner, const char *repo, u32 number, ItemKind kind, u8 section,
              bool new_tab);
void nav_repo(const char *owner, const char *repo, u8 section, bool new_tab);
void nav_local(const char *path, u8 section, bool new_tab);
void nav_settings(u32 section);
void nav_back(void);
void nav_forward(void);
void tab_close(u32 i);
bool nav_new_tab_click(void); // Cmd held with the click or Enter
void open_url(const char *url);
void open_in_editor(const char *file, u32 line);

// overlays (launcher.c)
void launcher_overlay(void);
void goto_overlay(void);
void sync_overlay(void);
void sync_indicator(RectF r);
void base_overlay(void);
void about_overlay(void);
void about_open(void);
// "0.5.1+release.35.e821b4de6afc": the version, the kind of build, the commit's number and name.
void about_version(char *out, usize cap);

// main.c
int rev_main(int argc, char **argv); // the whole program; main (entry.c) only calls it

// agentpanel.c: a conversation with an agent beside a pull request or a local review, the
// comments it proposes, and the lines it is asked to explain.
enum { AP_OPEN, AP_ACCEPTED, AP_DISMISSED };
typedef struct AgentProposal {
    u32 id;          // from 1, in the order they were proposed
    Str path;        // "" for the summary of the review
    u32 line, start; // line 0: about the file as a whole
    bool left, summary;
    Str body;      // as the agent last wrote it
    u32 revisions; // how many times it rewrote it
    u8 state;      // AP_*
    bool edited;   // body is the person's version of the agent's last text
} AgentProposal;
// Reads the proposals out of what an agent said: <rev-comment path=".." line="N"> blocks and
// <rev-summary>. A block with id="N" rewrites proposal N. Adds to list (at most cap), and
// returns the text with each block replaced by "\x1f<id>\x1f" on a line of its own; a block
// that is not closed yet is left out. Everything is in the arena.
Str agent_scan(Arena *arena, Str said, AgentProposal *list, u32 *count, u32 cap);
// What the agent is told first: how to answer, and how to propose comments.
const char *agent_brief(bool local);
// The pull request as text for the agent: title, description, discussion, threads and the
// diff (cut at a line when long). In the arena.
Str agent_context(Arena *arena, const Item *it, Str diff);

// The page's panel beside r: returns what is left for the page, and the panel's place.
RectF agent_split(Page *p, RectF r, RectF *panel);
void agent_view(Page *p, RectF r);
void agent_toggle(Page *p);
// At Quit: ends every agent, MCP server and search for Claude Agent still going, so that none
// is left working, or downloading, for a Rev that is gone.
void agent_shutdown(void);
void agent_review(Page *p); // opens the panel and asks for a review of the changes
void agent_free(struct AgentPanel *ap);
void agent_poll_all(void); // main thread: lets every agent at work go on
// Asks about a part of the changes: `label` names it ("src/a.c:10-12"), `text` is its lines.
// With a question it is sent at once; without, it waits in the field for the person's.
void agent_ask(Page *p, const char *label, Str text, const char *question);
// The proposals of the page's agent, in the frame's arena.
u32 agent_proposals(Page *p, AgentProposal **out);
#define AGENT_THREAD_ID 0xa9e0000000000000ull // + a proposal's id: its thread in the diff
void agent_accept(Page *p, u32 id);
void agent_dismiss(Page *p, u32 id);
void agent_discuss(Page *p, u32 id, Str text);
// The person's own text for proposal `id`, in place of the agent's, until the agent writes the
// proposal again.
void agent_edit(Page *p, u32 id, Str body);
// What the person answered to a proposal, in order, in the frame's arena.
// What was said about the proposals since they were made, in order: the person's answers
// and the agent's. In the frame's arena.
typedef struct AgentSaid {
    u32 id; // of the proposal
    bool agent;
    Str text;
} AgentSaid;
u32 agent_said(Page *p, AgentSaid **out);
// Where the page's followed agent was in `path`: whether line `line` (from 1) is marked, how
// strongly it is still tinted (0 to 1), and for the first marked line the badge it carries
// ("AGENT · reading"), else "". A line 0 asks for the file: whether the agent is there.
bool agent_mark(Page *p, Str path, u32 line, f32 *tint, const char **badge);
// The badge of agent_mark, at the end of a line of text drawn up to `x`.
void agent_badge(const char *badge, f32 x, f32 y, f32 lh, f32 right);
void app_wake(void *user); // main.c: wakes the event loop from any thread

// --- history.c: the pull requests and issues Rev has seen, for the launcher to find --------------

typedef struct HistoryHit {
    char owner[64], repo[104];
    u32 number;
    ItemKind kind;
    ItemState state;
    char title[300], author[64], branch[160], base[160], labels[200];
    i64 updated;   // on GitHub, seconds since 1970; 0 when not known
    bool reviewed; // the person submitted a review of it, or marked it Done
    bool remote;   // found by GitHub's search, never opened in Rev
} HistoryHit;

// After inbox_load: what the inbox knows, then cache/ of the data folder, read in the background.
void history_start(void);
void history_scan_done(void *arg);   // main thread: what the reading of cache/ found
void history_remote_done(void *arg); // main thread: what GitHub's search found
// An item's data arrived, or it was marked Done: the history learns it.
void history_note(const Item *it);
// Whether every word of the query names the item (its title, number, repository, author,
// branches or labels; "#12" its number, "@ada" its author), or the query's letters are in its
// title in order; and how well, higher being better.
bool history_match(const HistoryHit *h, Str query, i32 *score);
// The items that match, best first, at most cap: those Rev has seen, then those GitHub's
// search found among the items the person reviewed or is involved in. GitHub is asked once
// the typing has paused for a moment, once per text.
u32 history_search(Str query, HistoryHit *out, u32 cap);
bool history_searching(void); // cache/ is still being read, or GitHub is being asked
const HistoryHit *history_find(const char *owner, const char *repo, u32 number);
void history_clear(void); // for the tests

// diffview.c: the lines a comment would be on, as text; false when the diff shows no such line.
bool dv_lines(DiffView *dv, Str path, u32 line, u32 start, bool left, Str *quote);

// keymap.c
// "cmd-shift-p" as a key and its modifiers. False when it names no key.
bool keymap_parse_keys(Str s, u32 *key, u32 *mods);
const char *keymap_keys_name(u32 key, u32 mods); // the reverse, in the frame's arena
void keymap_load(void);                          // reads keymap.json; toasts what it cannot read
// Turns a key the person bound into the default key of its action. False: the key does nothing.
bool keymap_translate(Event *ev);
// The key to show for what a default key does: where the keyboard now is, and in the menu bar.
// Both zero when the person unbound it.
void keymap_shown(u32 *key, u32 *mods);
void keymap_shown_anywhere(u32 *key, u32 *mods);
void keymap_default_text(ByteBuf *out);
void keymap_template_text(ByteBuf *out); // what a new keymap.json holds

// config.c
void config_open(u32 which); // CFG_*: in a tab, creating the file when there is none
void config_view(Page *p, RectF r);
// What is wrong with the text of settings.json (which 0) or keymap.json (1): where it stops
// being JSON, and the keys Rev does not know. Allocated in arena.
typedef struct ConfigNote {
    u32 line; // from 1
    bool error;
    Str text;
} ConfigNote;
u32 config_check(Arena *arena, u32 which, Str text, ConfigNote **out);
// The colors of JSON with comments: out[i] is a SYN_* for byte i of text.
void config_colors(Str text, u8 *out);
void config_reload(void); // reads settings.json and keymap.json again and applies them
void config_poll(void);   // the same when one of the two changed on disk
void apply_theme(void);   // main.c

// menus.c
void menus_install(void);
void menus_action(const char *action); // an item of the menu bar was chosen
// The item in the system's menu bar: the count beside its icon into title, its rows into rows
// (at most cap, their texts in the frame's arena). Returns how many rows; 0 when it is off.
#define STATUS_ROWS_MAX 16
u32 menus_status_rows(StatusRow *rows, u32 cap, const char **title);
void menus_status_update(void);  // shows it as it is now; called on the timer
void app_key(u32 key, u32 mods); // main.c: presses a key as the keyboard would

// cli.c
// What the command line asks of the application.
#define CLI_SIZE_MIN 200
#define CLI_SIZE_MAX 16384
typedef struct CliArgs {
    const char *command; // "review" or "open"; NULL when only the application is asked for
    const char *path;    // its folder as written, "." when none was
    char local[1024];    // that folder resolved, by cli_main
    const char *script;  // --script
    int width, height;   // --size, in points; 0 when not given
} CliArgs;
// Reads what follows `rev`; false, with why, for what it does not know.
bool cli_parse(int argc, char **argv, CliArgs *args, char *error, usize cap);
int cli_main(int argc, char **argv, bool *run_app, CliArgs *args);
void ipc_poll(void);
void ipc_listen(void);
void ipc_close(void);
bool cli_install(char *where, usize cap, char *error, usize ecap);

// images.c: pictures from the network, for Markdown and avatars.
typedef struct Image {
    u32 texture;
    int width, height;      // of the file, which is how large it is shown
    int pixels_w, pixels_h; // of the texture, smaller when the file is large
} Image;
// The picture at url when it has arrived; NULL while it loads (it is asked for then) or when it
// cannot be had. Only https, and http to this machine.
const Image *image_find(Str url);
void image_draw(const Image *im, RectF r);
bool image_is_svg(Str data); // drawn by the system at twice its size
// A person's avatar, round, size points wide; a circle with their initial until it arrives.
// Returns size.
f32 avatar_draw(Str login, f32 x, f32 y, f32 size);
void images_shutdown(void); // stops the downloads, before the pool is freed
// Signed addresses of attached pictures (ItemData.signed_images): an address of an attachment
// on GitHub's web host with the same id is read from there from now on.
void images_learn(const Str *urls, u32 count);
// The id of an attached picture in an address ("7387a75a-4193-4150-a2d1-1c29c493db1f"), in the
// path before any query; "" when there is none.
Str image_asset_id(Str url);
// What needs no window, for the tests.
bool image_url_allowed(Str url);
Str image_redirect(Arena *arena, Str from, Str location);          // "" when it cannot be followed
Str avatar_url(Arena *arena, Str api_base, Str login, u32 pixels); // "" for no login
u8 *image_shrink(u8 *rgba, int *w, int *h, int max_side);
void image_round(u8 *rgba, int w, int h);

// statusbar.c: the bar at the bottom with the meters, the performance and telemetry panels.
f32 status_bar_h(void); // 0 when the bar is hidden
void status_bar(RectF r);
// The panel that is open: hears its events before the page, and is drawn over it.
void status_panels(void);
void status_toggle(bool telemetry); // opens or closes the performance or the telemetry panel
bool status_covers(f32 x, f32 y);
void status_input(void);                          // an event of the person arrived
void status_frame(u64 start_ns, u64 draw_cpu_ns); // a frame was drawn
void status_tick(void);
void status_shutdown(void);

#endif
