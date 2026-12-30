// sync: everything that talks to GitHub or to a remote, off the main thread: who the token
// belongs to, the notifications, the items, the clones, and the outbox of what the person did.
#include "app/app.h"

#include "platform/os.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>

static void run_job(const char *name, JobFn fn, void *arg) {
    g.jobs++;
    pool_submit_named(g.pool, name, fn, arg);
}

static void job_end(void) {
    if (g.jobs) g.jobs--;
    g.dirty = true;
}

// --- connecting
// -----------------------------------------------------------------------------------

typedef struct ConnectJob {
    char token[HOST_MAX_TOKEN + 1];
    char login[64];
    char error[300];
    bool ok, from_cli;
} ConnectJob;

static void connect_run(void *arg) {
    ConnectJob *j = arg;
    Arena *a = arena_new(KB(64));
    Str error = S("");
    if (!j->token[0]) {
        HostTokenSource src = {.use_cli = true};
        Str token;
        if (hosting_token(a, &src, &token, &error)) {
            copy_str(j->token, sizeof j->token, token);
            j->from_cli = true;
        }
    }
    if (j->token[0]) {
        HostClient c = {.api_base = str_from_cstr(g.api_base),
                        .token = str_from_cstr(j->token),
                        .owner = S("x"), // asked of no repository: the names only have to be names
                        .repo = S("x"),
                        .timeout_ms = 20000};
        Str login;
        if (hosting_fetch_user(a, &c, &login, &error)) {
            copy_str(j->login, sizeof j->login, login);
            j->ok = true;
        }
    } else if (!error.len) {
        error = S("no token: sign in with the GitHub CLI or paste a personal access token");
    }
    if (!j->ok) copy_str(j->error, sizeof j->error, error);
    arena_free(a);
}

static void connect_done(void *arg) {
    ConnectJob *j = arg;
    g.connecting = false;
    if (j->ok) {
        snprintf(g.token, sizeof g.token, "%s", j->token);
        snprintf(g.login, sizeof g.login, "%s", j->login);
        g.connected = true;
        g.connect_error[0] = 0;
        // The token the command line gives is asked of it again at each start: one saved
        // before, which no longer works, would be tried first and fail every time.
        if (j->from_cli)
            token_forget();
        else if (!getenv("REV_TOKEN"))
            token_save();
        g.next_poll_ns = 0;
        // The person is known now: which of the items seen they reviewed.
        history_start();
    } else {
        snprintf(g.connect_error, sizeof g.connect_error, "%s", j->error);
    }
    free(j);
    job_end();
}

static void connect_job(void *arg) {
    connect_run(arg);
    pool_post_main(g.pool, connect_done, arg);
}

void sync_connect(void) {
    if (g.connecting) return;
    ConnectJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    const char *env = getenv("REV_TOKEN");
    if (env && *env)
        snprintf(j->token, sizeof j->token, "%s", env);
    else
        snprintf(j->token, sizeof j->token, "%s", g.token);
    g.connecting = true;
    run_job("Connect", connect_job, j);
}

// --- one item
// -----------------------------------------------------------------------------------------

static void cache_path(const char *owner, const char *repo, u32 number, char *out, usize cap) {
    snprintf(out, cap, "%s/cache/%s_%s_%u.json", g.data_dir, owner, repo, number);
}

typedef struct ItemJob {
    Item *it;
    char owner[64], repo[104], login[64];
    char token[HOST_MAX_TOKEN + 1];
    u32 number;
    ItemKind kind;
    i64 done_at;
    ItemData *d;
    char error[200];
} ItemJob;

static void maybe_prefetch(Item *it);

static void item_apply(Item *it, ItemData *d, ItemKind kind) {
    if (!d) return;
    item_data_free(it->d);
    it->d = d;
    // What was fetched whole is the last word, checks included.
    check_set_free(it->checks);
    it->checks = NULL;
    it->checks_error[0] = 0;
    it->kind = kind;
    it->generation++;
    copy_str(it->title, sizeof it->title, d->title);
    d->fetched = (i64)time(NULL);
    images_learn(d->signed_images, d->signed_image_count);
    history_note(it);
}

static void item_job_done(void *arg) {
    ItemJob *j = arg;
    Item *it = j->it;
    it->loading = false;
    if (it->refetch) {
        // GitHub took a change after this fetch left: what it brings may not have it.
        it->refetch = false;
        if (j->d) item_apply(it, j->d, j->kind);
        free(j);
        job_end();
        sync_item(it);
        return;
    }
    if (j->d) {
        item_apply(it, j->d, j->kind);
        it->error[0] = 0;
        // Tell the person, once per notification, when the group asks for it.
        if (it->in_inbox && !it->notified) {
            it->notified = true;
            const Group *gr = &g.settings.groups[item_group(it)];
            if (g.settings.notifications && gr->notify && !window_has_focus(g.window))
                window_notify(g.window, fmt("%s/%s #%u", it->owner, it->repo, it->number),
                              it->title);
        }
        maybe_prefetch(it);
    } else {
        snprintf(it->error, sizeof it->error, "%s", j->error);
    }
    free(j);
    job_end();
}

static void item_job_run(void *arg) {
    ItemJob *j = arg;
    Arena *a = arena_new(MB(1));
    Str doc, error = S("");
    ItemKind kind = j->kind;
    if (gh_fetch_item(a, j->token, j->owner, j->repo, j->number, &kind, &doc, &error)) {
        char path[1200];
        cache_path(j->owner, j->repo, j->number, path, sizeof path);
        os_write_file(path, doc);
        j->d = gh_parse_item(doc, &kind, j->done_at, j->login);
        j->kind = kind;
        if (!j->d) snprintf(j->error, sizeof j->error, "the answer could not be read");
    } else {
        copy_str(j->error, sizeof j->error, error);
    }
    arena_free(a);
    pool_post_main(g.pool, item_job_done, j);
}

void sync_item(Item *it) {
    if (it->loading || !g.connected) return;
    ItemJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->it = it;
    snprintf(j->owner, sizeof j->owner, "%s", it->owner);
    snprintf(j->repo, sizeof j->repo, "%s", it->repo);
    snprintf(j->login, sizeof j->login, "%s", g.login);
    snprintf(j->token, sizeof j->token, "%s", g.token);
    j->number = it->number;
    j->kind = it->kind;
    j->done_at = it->done_at;
    it->loading = true;
    run_job("Item", item_job_run, j);
}

// The item as the cache has it, read against its done_at of now; NULL when it is not there.
static ItemData *item_read_cache(const Item *it, ItemKind *kind) {
    char path[1200];
    cache_path(it->owner, it->repo, it->number, path, sizeof path);
    Arena *a = arena_new(MB(1));
    Str doc;
    ItemData *d = NULL;
    if (os_read_file(a, path, &doc)) {
        *kind = it->kind;
        d = gh_parse_item(doc, kind, it->done_at, g.login);
        if (d) d->fetched = os_file_info(path).mtime_ns / 1000000000ll;
    }
    arena_free(a);
    return d;
}

void sync_item_cached(Item *it) {
    ItemKind kind;
    ItemData *d = item_read_cache(it, &kind);
    if (!d) return;
    i64 fetched = d->fetched;
    item_apply(it, d, kind);
    d->fetched = fetched;
}

// The same data counted again from another done_at: nothing was fetched, so the generation
// stays, and with it what is shown over the data until a fetch (g.applied, g.reacted), and
// the checks stay too.
static void item_recount(Item *it) {
    ItemKind kind;
    ItemData *d = item_read_cache(it, &kind);
    if (!d) return;
    item_data_free(it->d);
    it->d = d;
}

// --- the checks of a pull request on screen
// -----------------------------------------------------------

typedef struct ChecksJob {
    Item *it;
    char owner[64], repo[104], head[72];
    char token[HOST_MAX_TOKEN + 1];
    CheckSet *set;
    char error[160];
} ChecksJob;

static void checks_job_done(void *arg) {
    ChecksJob *j = arg;
    Item *it = j->it;
    it->checks_loading = false;
    copy_str(it->checks_error, sizeof it->checks_error, CS(j->error));
    // The head may have moved, with a fetch of the whole item, while these were asked for.
    if (j->set && it->d && str_eq(it->d->head_sha, j->set->head)) {
        bool were_pending = item_checks_pending(it);
        check_set_free(it->checks);
        it->checks = j->set;
        // Whether it can be merged is in the item, and the checks that ended may have changed
        // it: a fetch on its way may have left before they did.
        if (were_pending && !item_checks_pending(it)) {
            if (it->loading)
                it->refetch = true;
            else
                sync_item(it);
        }
    } else {
        check_set_free(j->set);
    }
    free(j);
    job_end();
}

static void checks_job_run(void *arg) {
    ChecksJob *j = arg;
    Arena *a = arena_new(KB(256));
    ByteBuf pages = {0};
    Str error = S("");
    Str url = str_fmt(a, "/repos/%s/%s/commits/%s/check-runs", j->owner, j->repo, j->head);
    if (!gh_pages(a, j->token, url, 3, &pages, &error)) {
        copy_str(j->error, sizeof j->error, error);
    } else {
        j->set = gh_parse_checks((Str){(char *)pages.items, pages.len}, CS(j->head));
        if (!j->set) snprintf(j->error, sizeof j->error, "the answer could not be read");
    }
    array_free(&pages);
    arena_free(a);
    pool_post_main(g.pool, checks_job_done, j);
}

void sync_checks(Item *it) {
    if (it->checks_loading || !g.connected || !it->d || !it->d->head_sha.len) return;
    ChecksJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->it = it;
    snprintf(j->owner, sizeof j->owner, "%s", it->owner);
    snprintf(j->repo, sizeof j->repo, "%s", it->repo);
    copy_str(j->head, sizeof j->head, it->d->head_sha);
    snprintf(j->token, sizeof j->token, "%s", g.token);
    it->checks_loading = true;
    it->checks_asked = (i64)time(NULL);
    run_job("Checks", checks_job_run, j);
}

// Only the pull request of the current tab: the others are fetched when they are shown.
static void checks_tick(void) {
    const Page *p = page_cur();
    if (!p || p->kind != PG_ITEM) return;
    Item *it = item_find(p->owner, p->repo, p->number);
    if (!it || it->loading || it->checks_loading) return;
    i64 due = item_checks_due(it);
    if (due && (i64)time(NULL) >= due) sync_checks(it);
}

// --- clones: one git network operation at a time
// ---------------------------------------------------------

typedef struct RepoTask {
    char owner[64], repo[104];
    u32 number; // a pull request whose commits are wanted; 0: the branches
    char base_ref[200];
    // Of the account connected when the task starts: none after Disconnect.
    char token[HOST_MAX_TOKEN + 1];
    bool ok;
    char error[240];
} RepoTask;

typedef struct RepoState {
    char owner[64], repo[104];
    char error[240];
    i64 fetched;
} RepoState;

static Array(RepoTask *) g_tasks;
static bool g_task_running;
static char g_running_owner[64], g_running_repo[104];
static Array(RepoState) g_repos;

static RepoState *repo_state(const char *owner, const char *repo) {
    for (usize i = 0; i < g_repos.len; i++)
        if (strcasecmp(g_repos.items[i].owner, owner) == 0 &&
            strcasecmp(g_repos.items[i].repo, repo) == 0)
            return &g_repos.items[i];
    RepoState s = {0};
    snprintf(s.owner, sizeof s.owner, "%s", owner);
    snprintf(s.repo, sizeof s.repo, "%s", repo);
    array_push(&g_repos, s);
    return &array_last(&g_repos);
}

static void remote_url(const char *owner, const char *repo, char *out, usize cap) {
    const char *base = getenv("REV_CLONE_BASE"); // tests: a folder of bare repositories
    if (base && *base)
        snprintf(out, cap, "%s/%s/%s.git", base, owner, repo);
    else
        snprintf(out, cap, "https://github.com/%s/%s.git", owner, repo);
}

bool sync_fetch_pull_refs(Arena *arena, const char *token, const char *owner, const char *repo,
                          u32 number, const char *base_ref, Str *error) {
    char dir[1024];
    repo_clone_dir(owner, repo, dir, sizeof dir);
    Str out, err;
    const char *args[10];
    u32 n = 0;
    args[n++] = "fetch";
    args[n++] = "--quiet";
    args[n++] = "--no-tags";
    args[n++] = "origin";
    if (number) {
        args[n++] = str_fmt(arena, "+refs/pull/%u/head:refs/rev/pull/%u", number, number).ptr;
        if (base_ref && *base_ref)
            args[n++] = str_fmt(arena, "+refs/heads/%s:refs/heads/%s", base_ref, base_ref).ptr;
    } else {
        args[n++] = "+refs/heads/*:refs/heads/*";
    }
    args[n] = NULL;
    if (!repo_git_auth(arena, token, dir, &out, &err, args)) {
        *error = err.len ? err : S("git fetch failed");
        return false;
    }
    return true;
}

static void task_start_next(void);

static void task_done(void *arg) {
    RepoTask *t = arg;
    RepoState *s = repo_state(t->owner, t->repo);
    snprintf(s->error, sizeof s->error, "%s", t->ok ? "" : t->error);
    if (t->ok) s->fetched = (i64)time(NULL);
    g.repo_generation++;
    free(t);
    g_task_running = false;
    job_end();
    task_start_next();
}

static void task_run(void *arg) {
    RepoTask *t = arg;
    Arena *a = arena_new(KB(256));
    char dir[1024], url[600];
    repo_clone_dir(t->owner, t->repo, dir, sizeof dir);
    remote_url(t->owner, t->repo, url, sizeof url);
    Str out, err = S("");
    t->ok = true;
    if (!repo_is_cloned(t->owner, t->repo)) {
        char parent[1024];
        snprintf(parent, sizeof parent, "%s", dir);
        char *slash = strrchr(parent, '/');
        if (slash) *slash = 0;
        mkdir(parent, 0700);
        const char *args[] = {"clone", "--bare", "--quiet", url, dir, NULL};
        if (!repo_git_auth(a, t->token, parent, &out, &err, args)) {
            t->ok = false;
            copy_str(t->error, sizeof t->error, err.len ? err : S("git clone failed"));
        }
    }
    if (t->ok) {
        Str error = S("");
        if (!sync_fetch_pull_refs(a, t->token, t->owner, t->repo, t->number, t->base_ref, &error)) {
            t->ok = false;
            copy_str(t->error, sizeof t->error, error);
        }
    }
    arena_free(a);
    pool_post_main(g.pool, task_done, t);
}

static void task_start_next(void) {
    if (g_task_running || !g_tasks.len) return;
    RepoTask *t = g_tasks.items[0];
    array_remove(&g_tasks, 0);
    g_task_running = true;
    snprintf(t->token, sizeof t->token, "%s", g.connected ? g.token : "");
    snprintf(g_running_owner, sizeof g_running_owner, "%s", t->owner);
    snprintf(g_running_repo, sizeof g_running_repo, "%s", t->repo);
    run_job("Git", task_run, t);
}

static void task_add(const char *owner, const char *repo, u32 number, const char *base_ref) {
    for (usize i = 0; i < g_tasks.len; i++) {
        RepoTask *t = g_tasks.items[i];
        if (t->number == number && strcasecmp(t->owner, owner) == 0 &&
            strcasecmp(t->repo, repo) == 0)
            return;
    }
    RepoTask *t = calloc(1, sizeof *t);
    ASSERT(t);
    snprintf(t->owner, sizeof t->owner, "%s", owner);
    snprintf(t->repo, sizeof t->repo, "%s", repo);
    snprintf(t->base_ref, sizeof t->base_ref, "%s", base_ref ? base_ref : "");
    t->number = number;
    array_push(&g_tasks, t);
    task_start_next();
}

void sync_ensure_clone(const char *owner, const char *repo, bool force) {
    RepoState *s = repo_state(owner, repo);
    bool cloned = repo_is_cloned(owner, repo);
    // The branches again every few minutes, when asked.
    if (cloned && !force && (i64)time(NULL) - s->fetched < 300) return;
    task_add(owner, repo, 0, NULL);
}

void sync_fetch_pull(const char *owner, const char *repo, u32 number, const char *base_ref) {
    task_add(owner, repo, number, base_ref);
}

bool sync_cloning(const char *owner, const char *repo) {
    if (g_task_running && strcasecmp(g_running_owner, owner) == 0 &&
        strcasecmp(g_running_repo, repo) == 0)
        return true;
    for (usize i = 0; i < g_tasks.len; i++)
        if (strcasecmp(g_tasks.items[i]->owner, owner) == 0 &&
            strcasecmp(g_tasks.items[i]->repo, repo) == 0)
            return true;
    return false;
}

const char *sync_clone_error(const char *owner, const char *repo) {
    return repo_state(owner, repo)->error;
}

bool sync_large_ok(const char *owner, const char *repo) {
    char full[170];
    snprintf(full, sizeof full, "%s/%s", owner, repo);
    for (u32 i = 0; i < g.settings.large_ok_count; i++)
        if (strcasecmp(g.settings.large_ok[i], full) == 0) return true;
    return false;
}

void sync_allow_large(const char *owner, const char *repo) {
    Settings *s = &g.settings;
    if (sync_large_ok(owner, repo) || s->large_ok_count == ARRAY_LEN(s->large_ok)) return;
    snprintf(s->large_ok[s->large_ok_count++], sizeof s->large_ok[0], "%s/%s", owner, repo);
    settings_save();
}

// Pull requests are fetched ahead of time, so that their diff opens at once. Repositories
// over 100 MB wait for the person to agree, once.
static void maybe_prefetch(Item *it) {
    if (it->kind != IT_PULL || !it->d) return;
    bool small = it->d->repo_size_kb <= 100 * 1024;
    if (!small && !repo_is_cloned(it->owner, it->repo) && !sync_large_ok(it->owner, it->repo))
        return;
    sync_fetch_pull(it->owner, it->repo, it->number, str_cstr(g.frame, it->d->base_ref));
}

// --- notifications
// ---------------------------------------------------------------------------------------

typedef struct Notif {
    char owner[64], repo[104], thread_id[32], reason[32], title[300];
    u32 number;
    ItemKind kind;
    i64 updated, last_read;
    bool own;
} Notif;

typedef struct PollJob {
    Array(Notif) notifs;
    // The items of the inbox, to be asked how they are now: GitHub sends no notification for
    // much of what closes or merges one (a review asked of a team, the person's own).
    StateRef states[STATE_REFS_MAX];
    u32 state_count;
    char login[64];
    char token[HOST_MAX_TOKEN + 1];
    bool own_pulls, own_issues;
    bool ok;
    char error[300];
} PollJob;

static u32 trailing_number(Str url) {
    usize i = url.len;
    while (i > 0 && url.ptr[i - 1] >= '0' && url.ptr[i - 1] <= '9') i--;
    u32 n = 0;
    for (usize k = i; k < url.len && k < i + 9; k++) n = n * 10 + (u32)(url.ptr[k] - '0');
    return n;
}

static bool split_full_name(Str full, char *owner, usize ocap, char *repo, usize rcap) {
    usize slash = str_find_char(full, '/');
    if (slash == STR_NPOS) return false;
    Str o = str_sub(full, 0, slash), r = str_sub(full, slash + 1, full.len);
    // What GitHub names them, and nothing a path could be made of: they name files here.
    if (!gh_name_ok(o) || !gh_name_ok(r) || o.len >= ocap || r.len >= rcap) return false;
    copy_str(owner, ocap, o);
    copy_str(repo, rcap, r);
    return true;
}

static void poll_own(PollJob *j, Arena *a, const char *what, ItemKind kind) {
    Str body, error;
    Str url = str_fmt(a, "/search/issues?q=is:open+is:%s+author:%s+archived:false&per_page=50",
                      what, j->login);
    if (!gh_call_as(a, j->token, "GET", url, S(""), &body, NULL, &error)) return;
    JsonValue *v = json_parse(a, body, NULL);
    JsonValue *items = json_get(v, "items");
    for (u32 i = 0; items && i < items->item_count; i++) {
        JsonValue *iv = items->items[i];
        Notif n = {.kind = kind, .own = true};
        Str repo_url = json_str(json_get(iv, "repository_url"), S(""));
        usize at = str_find(repo_url, S("/repos/"));
        if (at == STR_NPOS) continue;
        if (!split_full_name(str_sub(repo_url, at + 7, repo_url.len), n.owner, sizeof n.owner,
                             n.repo, sizeof n.repo))
            continue;
        n.number = (u32)json_int(json_get(iv, "number"), 0);
        copy_str(n.title, sizeof n.title, json_str(json_get(iv, "title"), S("")));
        hosting_time_parse(json_str(json_get(iv, "updated_at"), S("")), &n.updated);
        if (n.number) array_push(&j->notifs, n);
    }
}

static void poll_run(void *arg) {
    PollJob *j = arg;
    Arena *a = arena_new(MB(1));
    ByteBuf pages = {0};
    Str error = S("");
    if (gh_pages(a, j->token, S("/notifications?all=false"), 4, &pages, &error)) {
        j->ok = true;
        JsonValue *v = json_parse(a, (Str){(char *)pages.items, pages.len}, NULL);
        for (u32 p = 0; v && p < v->item_count; p++) {
            JsonValue *page = v->items[p];
            for (u32 i = 0; page->type == JSON_ARRAY && i < page->item_count; i++) {
                JsonValue *nv = page->items[i];
                Str type = json_str(json_path(nv, "subject.type"), S(""));
                Notif n = {0};
                if (str_eq(type, S("PullRequest")))
                    n.kind = IT_PULL;
                else if (str_eq(type, S("Issue")))
                    n.kind = IT_ISSUE;
                else
                    continue;
                if (!split_full_name(json_str(json_path(nv, "repository.full_name"), S("")),
                                     n.owner, sizeof n.owner, n.repo, sizeof n.repo))
                    continue;
                n.number = trailing_number(json_str(json_path(nv, "subject.url"), S("")));
                if (!n.number) continue;
                copy_str(n.thread_id, sizeof n.thread_id, json_str(json_get(nv, "id"), S("")));
                copy_str(n.reason, sizeof n.reason, json_str(json_get(nv, "reason"), S("")));
                copy_str(n.title, sizeof n.title, json_str(json_path(nv, "subject.title"), S("")));
                hosting_time_parse(json_str(json_get(nv, "updated_at"), S("")), &n.updated);
                hosting_time_parse(json_str(json_get(nv, "last_read_at"), S("")), &n.last_read);
                array_push(&j->notifs, n);
            }
        }
        if (j->own_pulls) poll_own(j, a, "pr", IT_PULL);
        if (j->own_issues) poll_own(j, a, "issue", IT_ISSUE);
        // Without an answer the states stay unknown, and are asked again at the next poll.
        Str body;
        if (j->state_count &&
            gh_call_as(a, j->token, "POST", S("/graphql"),
                       gh_states_request(a, j->states, j->state_count), &body, NULL, &error))
            gh_states_parse(a, body, j->states, j->state_count);
    } else {
        copy_str(j->error, sizeof j->error, error);
    }
    array_free(&pages);
    arena_free(a);
}

static void applied_purge(void);

static void poll_done(void *arg) {
    PollJob *j = arg;
    g.syncing = false;
    applied_purge();
    g.last_sync = (i64)time(NULL);
    if (j->ok) {
        g.last_sync_ok = g.last_sync;
        g.sync_error[0] = 0;
        bool changed = false;
        for (usize i = 0; i < j->notifs.len; i++) {
            const Notif *n = &j->notifs.items[i];
            Item *it = item_get(n->owner, n->repo, n->number, n->kind);
            if (n->own) {
                // The person's own: in the inbox when it moved since it was marked Done.
                bool fresh = !it->done_at && !it->in_inbox && !it->thread_id[0];
                bool moved = it->done_at && n->updated > it->done_at && !it->in_inbox;
                if (!fresh && !moved) continue;
                it->own = true;
                it->in_inbox = true;
                if (!it->title[0]) snprintf(it->title, sizeof it->title, "%s", n->title);
                if (fresh) it->done_at = n->updated; // nothing in it is new yet
                changed = true;
                sync_item(it);
                continue;
            }
            if (n->updated <= it->notif_time && it->thread_id[0]) {
                // Its fetch failed: what is shown is older than the notification.
                if (it->error[0]) sync_item(it);
                continue;
            }
            snprintf(it->thread_id, sizeof it->thread_id, "%s", n->thread_id);
            snprintf(it->reason, sizeof it->reason, "%s", n->reason);
            if (!it->d) snprintf(it->title, sizeof it->title, "%s", n->title);
            if (!it->done_at && n->last_read) it->done_at = n->last_read;
            it->notif_time = n->updated;
            it->unread = true;
            it->in_inbox = true;
            it->later = false;
            it->notified = false;
            changed = true;
            sync_item(it);
        }
        if (changed) inbox_save();
        for (u32 i = 0; i < j->state_count; i++) {
            const StateRef *s = &j->states[i];
            Item *it = s->known ? item_find(s->owner, s->repo, s->number) : NULL;
            if (it && it->d && it->d->state != s->state) sync_item(it);
        }
    } else {
        snprintf(g.sync_error, sizeof g.sync_error, "%s", j->error);
    }
    array_free(&j->notifs);
    free(j);
    job_end();
}

static void poll_job(void *arg) {
    poll_run(arg);
    pool_post_main(g.pool, poll_done, arg);
}

static void poll_start(void) {
    if (g.syncing || !g.connected) return;
    PollJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    snprintf(j->login, sizeof j->login, "%s", g.login);
    snprintf(j->token, sizeof j->token, "%s", g.token);
    j->own_pulls = g.settings.own_pulls;
    j->own_issues = g.settings.own_issues;
    // What is merged stays merged; what is not yet read is fetched whole anyway.
    for (usize i = 0; i < g.items.len && j->state_count < STATE_REFS_MAX; i++) {
        const Item *it = g.items.items[i];
        if (!it->in_inbox || !it->d || it->d->state == ST_MERGED) continue;
        StateRef *s = &j->states[j->state_count++];
        snprintf(s->owner, sizeof s->owner, "%s", it->owner);
        snprintf(s->repo, sizeof s->repo, "%s", it->repo);
        s->number = it->number;
    }
    g.syncing = true;
    run_job("Notifications", poll_job, j);
}

void sync_now(void) {
    g.next_poll_ns = 0;
    Page *p = page_cur();
    if (p && p->kind == PG_ITEM) {
        Item *it = item_find(p->owner, p->repo, p->number);
        if (it) sync_item(it);
    }
    if (p && p->kind == PG_REPO) sync_ensure_clone(p->owner, p->repo, true);
    sync_tick();
}

// --- the outbox
// ---------------------------------------------------------------------------------------------

OutEntry *outbox_add(OutKind kind, const Item *it) {
    OutEntry *e = calloc(1, sizeof *e);
    ASSERT(e);
    e->id = g.out_next_id++;
    e->kind = kind;
    snprintf(e->owner, sizeof e->owner, "%s", it->owner);
    snprintf(e->repo, sizeof e->repo, "%s", it->repo);
    e->number = it->number;
    snprintf(e->login, sizeof e->login, "%s", g.login);
    e->created = (i64)time(NULL);
    e->body = strdup("");
    e->node_id = strdup("");
    e->commit = strdup("");
    e->title = strdup("");
    return e;
}

static void out_free(OutEntry *e);

bool outbox_push(OutEntry *e) {
    array_push(&g.outbox, e);
    g.dirty = true;
    if (!outbox_save()) {
        // Sent now and forgotten at the next start is worse than not sent: the caller still
        // has what the person wrote, and an entry left here would send it a second time.
        int why = errno;
        g.outbox.len--;
        ui_toast("%s not queued: the outbox could not be saved (%s). What you wrote is kept.",
                 e->kind == OUT_REVIEW ? "The review was" : "This was", strerror(why));
        out_free(e);
        return false;
    }
    sync_tick();
    return true;
}

// Whether a change stays shown over the item's data after GitHub took it, until it is fetched.
static bool out_shows_over_data(OutKind kind) {
    switch (kind) {
    case OUT_EDIT_COMMENT:
    case OUT_DELETE_COMMENT:
    case OUT_EDIT_TITLE:
    case OUT_EDIT_BODY:
    case OUT_LABEL:
    case OUT_UNLABEL:
    case OUT_ASSIGN:
    case OUT_UNASSIGN:
    case OUT_AUTO_MERGE:
    case OUT_NO_AUTO_MERGE:
        return true;
    default:
        return false;
    }
}

static void out_free(OutEntry *e) {
    free(e->body);
    free(e->node_id);
    free(e->commit);
    free(e->title);
    for (u32 i = 0; i < e->draft_count; i++) {
        free(e->drafts[i].path);
        free(e->drafts[i].body);
    }
    free(e->drafts);
    free(e);
}

// Whether a change GitHub took is no longer shown over the item's data: the data now has it,
// or it is too old to matter.
static bool applied_over(const OutEntry *e, u64 now) {
    const Item *of = item_find(e->owner, e->repo, e->number);
    return now >= e->until_ns || !of || of->generation >= e->until_generation;
}

// Frees the applied changes that are over. Called between passes, from the completions of the
// jobs: a view walking them with out_next_shown may hold one of them.
static void applied_purge(void) {
    u64 now = os_now_ns();
    for (usize k = 0; k < g.applied.len;) {
        OutEntry *e = g.applied.items[k];
        if (!applied_over(e, now)) {
            k++;
            continue;
        }
        array_remove(&g.applied, k);
        out_free(e);
    }
}

const OutEntry *out_next_shown(const Item *it, usize *i) {
    u64 now = os_now_ns();
    for (;;) {
        const OutEntry *e;
        // GitHub took the applied ones first: they come before what still waits.
        bool applied = *i < g.applied.len;
        if (applied)
            e = g.applied.items[*i];
        else if (*i < g.applied.len + g.outbox.len)
            e = g.outbox.items[*i - g.applied.len];
        else
            return NULL;
        (*i)++;
        if (applied && applied_over(e, now)) continue;
        if (e->number == it->number && strcasecmp(e->owner, it->owner) == 0 &&
            strcasecmp(e->repo, it->repo) == 0)
            return e;
    }
}

static void out_remove(OutEntry *e) {
    for (usize i = 0; i < g.outbox.len; i++)
        if (g.outbox.items[i] == e) {
            array_remove(&g.outbox, i);
            break;
        }
    out_free(e);
    outbox_save();
}

void outbox_retry(OutEntry *e) {
    e->failed = false;
    e->tries = 0; // the person asks: it is tried as many times as the first time
    e->retry_at_ns = 0;
    e->error[0] = 0;
    outbox_save();
    sync_tick();
}

void outbox_discard(OutEntry *e) {
    if (e->sending) return;
    out_remove(e);
}

bool out_is_mine(const OutEntry *e) {
    return !e->login[0] || strcasecmp(e->login, g.login) == 0;
}

const OutEntry *out_held_by(const OutEntry *e) {
    if (!e->number) return NULL; // a pull request to create: it is no item yet
    for (usize i = 0; i < g.outbox.len && g.outbox.items[i] != e; i++) {
        const OutEntry *o = g.outbox.items[i];
        if (out_is_mine(o) && o->number == e->number && strcasecmp(o->owner, e->owner) == 0 &&
            strcasecmp(o->repo, e->repo) == 0)
            return o;
    }
    return NULL;
}

// Whether sending it twice makes two of something. The others set a state, or are refused
// the second time.
static bool out_creates(OutKind kind) {
    return kind == OUT_COMMENT || kind == OUT_REPLY || kind == OUT_REVIEW ||
           kind == OUT_CREATE_PULL;
}

// Whether a request without an answer never reached the service, from what the network layer
// says of it (net/http.c, and curl for https): the host was not found or did not take the
// connection.
static bool never_left(Str error) {
    static const char *const k_before[] = {"cannot find ", "cannot connect to ", "cannot run curl",
                                           "curl: (6)", "curl: (7)"};
    for (usize i = 0; i < ARRAY_LEN(k_before); i++)
        if (str_starts_with(error, str_from_cstr(k_before[i]))) return true;
    return false;
}

// GitHub answers its rate limits with 403 as well as 429, and says so in the message.
static bool names_rate_limit(Str error) {
    for (usize i = 0; i + 10 <= error.len; i++)
        if (strncasecmp(error.ptr + i, "rate limit", 10) == 0) return true;
    return false;
}

bool out_tries_again(OutKind kind, int status, Str error) {
    if (status == 429) return true; // a rate limit: nothing was done
    if (status == 403 && names_rate_limit(error)) return true;
    if (status != 0 && status < 500) return false;
    if (status == 0 && never_left(error)) return true;
    // No answer, or a server error: whether it was done is not known.
    return !out_creates(kind);
}

typedef struct OutJob {
    OutEntry *e; // not touched by the main thread while sending
    // Of the account it is sent as: disconnecting meanwhile does not change who sends it.
    char token[HOST_MAX_TOKEN + 1];
    bool ok, temporary;
    char error[240];
    u32 created; // create pull: the number GitHub gave it
} OutJob;

static Str json_body1(Arena *a, const char *key, const char *value) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, key);
    json_write_str(&w, str_from_cstr(value));
    json_end_object(&w);
    Str s = str_dup(a, (Str){(char *)out.items, out.len});
    array_free(&out);
    return s;
}

// addReaction or removeReaction, with the values as variables: they come from the outbox file.
static Str react_body(Arena *a, const OutEntry *e) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "query");
    json_write_str(&w, e->kind == OUT_REACT
                           ? S("mutation($s:ID!,$c:ReactionContent!){addReaction(input:{"
                               "subjectId:$s,content:$c}){reaction{content}}}")
                           : S("mutation($s:ID!,$c:ReactionContent!){removeReaction(input:{"
                               "subjectId:$s,content:$c}){reaction{content}}}"));
    json_key(&w, "variables");
    json_begin_object(&w);
    json_key(&w, "s");
    json_write_str(&w, str_from_cstr(e->node_id));
    json_key(&w, "c");
    json_write_str(&w, str_from_cstr(e->body));
    json_end_object(&w);
    json_end_object(&w);
    Str s = str_dup(a, (Str){(char *)out.items, out.len});
    array_free(&out);
    return s;
}

// {"key": [value]}: a label or an assignee, as the lists of GitHub's endpoints take it.
static Str json_body_list(Arena *a, const char *key, const char *value) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, key);
    json_begin_array(&w);
    json_write_str(&w, str_from_cstr(value));
    json_end_array(&w);
    json_end_object(&w);
    Str s = str_dup(a, (Str){(char *)out.items, out.len});
    array_free(&out);
    return s;
}

// A label's name as one segment of a path: it may hold spaces, slashes and any other character.
static Str path_segment(Arena *a, const char *s) {
    ByteBuf out = {0};
    for (const u8 *c = (const u8 *)s; *c; c++) {
        if (isalnum(*c) || *c == '-' || *c == '_' || *c == '.' || *c == '~') {
            array_push(&out, *c);
        } else {
            char hex[4];
            snprintf(hex, sizeof hex, "%%%02X", *c);
            array_append(&out, (const u8 *)hex, 3);
        }
    }
    Str r = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return r;
}

// A mutation of GraphQL on a pull request, with its values as variables: they come from the
// outbox file. method: GitHub's name of it, or NULL to leave it out.
static Str pull_mutation(Arena *a, const char *query, const char *pull, const char *method) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "query");
    json_write_str(&w, str_from_cstr(query));
    json_key(&w, "variables");
    json_begin_object(&w);
    json_key(&w, "p");
    json_write_str(&w, str_from_cstr(pull));
    if (method) {
        json_key(&w, "m");
        json_write_str(&w, str_from_cstr(method));
    }
    json_end_object(&w);
    json_end_object(&w);
    Str s = str_dup(a, (Str){(char *)out.items, out.len});
    array_free(&out);
    return s;
}

static Str create_pull_body(Arena *a, const OutEntry *e) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "title");
    json_write_str(&w, str_from_cstr(e->title));
    json_key(&w, "head");
    json_write_str(&w, str_from_cstr(e->head));
    json_key(&w, "base");
    json_write_str(&w, str_from_cstr(e->base));
    json_key(&w, "body");
    json_write_str(&w, str_from_cstr(e->body));
    json_key(&w, "draft");
    json_write_bool(&w, e->event != 0);
    json_end_object(&w);
    Str s = str_dup(a, (Str){(char *)out.items, out.len});
    array_free(&out);
    return s;
}

// GitHub's name of a merge method in GraphQL, from the one REST takes; NULL for another.
static const char *graphql_method(const char *m) {
    return !strcmp(m, "squash")   ? "SQUASH"
           : !strcmp(m, "merge")  ? "MERGE"
           : !strcmp(m, "rebase") ? "REBASE"
                                  : NULL;
}

// GraphQL answers 200 with "errors" when it refuses: that is a refusal, not worth trying again.
static bool graphql_ok(Str body, int *status, Str *error, const char *refused) {
    if (str_find(body, S("\"errors\"")) == STR_NPOS) return true;
    *status = 422;
    *error = str_from_cstr(refused);
    return false;
}

static void out_run(void *arg) {
    OutJob *j = arg;
    OutEntry *e = j->e;
    Arena *a = arena_new(KB(256));
    Str base = str_fmt(a, "/repos/%s/%s", e->owner, e->repo);
    Str body = S(""), error = S("");
    int status = 0;
    bool ok = false;
    HostClient c = gh_client(a, j->token, e->owner, e->repo);
    switch (e->kind) {
    case OUT_COMMENT:
        ok = gh_call_as(a, j->token, "POST",
                        str_fmt(a, "%.*s/issues/%u/comments", STR_ARG(base), e->number),
                        json_body1(a, "body", e->body), &body, &status, &error);
        break;
    case OUT_REPLY:
        ok = gh_call_as(a, j->token, "POST",
                        str_fmt(a, "%.*s/pulls/%u/comments/%llu/replies", STR_ARG(base), e->number,
                                (unsigned long long)e->target),
                        json_body1(a, "body", e->body), &body, &status, &error);
        break;
    case OUT_REVIEW: {
        HostDraftComment *drafts = arena_alloc_n(a, HostDraftComment, e->draft_count + 1);
        for (u32 i = 0; i < e->draft_count; i++)
            drafts[i] =
                (HostDraftComment){.path = str_from_cstr(e->drafts[i].path),
                                   .body = str_from_cstr(e->drafts[i].body),
                                   .line = e->drafts[i].line,
                                   .start_line = e->drafts[i].start_line,
                                   .side = e->drafts[i].left ? HOST_SIDE_LEFT : HOST_SIDE_RIGHT};
        HostReview review = {.commit_id = str_from_cstr(e->commit),
                             .body = str_from_cstr(e->body),
                             .event = (HostReviewEvent)e->event,
                             .comments = drafts,
                             .comment_count = e->draft_count};
        HostRequest req;
        HostResponse res = {0};
        if (!hosting_req_review(a, &c, e->number, &review, &req, &error)) {
            status = 422; // nothing the service would take: not worth trying again
        } else if (hosting_send(a, &c, &req, &res, &error)) {
            status = res.status;
            ok = status >= 200 && status <= 299;
            if (!ok) error = hosting_error_message(a, status, res.body, c.token);
        }
        break;
    }
    case OUT_MERGE:
        ok = gh_call_as(a, j->token, "PUT",
                        str_fmt(a, "%.*s/pulls/%u/merge", STR_ARG(base), e->number),
                        json_body1(a, "merge_method", e->body), &body, &status, &error);
        break;
    case OUT_CLOSE:
    case OUT_REOPEN:
        ok =
            gh_call_as(a, j->token, "PATCH", str_fmt(a, "%.*s/issues/%u", STR_ARG(base), e->number),
                       json_body1(a, "state", e->kind == OUT_CLOSE ? "closed" : "open"), &body,
                       &status, &error);
        break;
    case OUT_RESOLVE:
    case OUT_UNRESOLVE: {
        HostRequest req;
        HostResponse res = {0};
        if (!hosting_req_thread_resolve(a, &c, str_from_cstr(e->node_id), e->kind == OUT_RESOLVE,
                                        &req)) {
            status = 422;
            error = S("the thread cannot be resolved");
        } else if (hosting_send(a, &c, &req, &res, &error)) {
            status = res.status;
            ok = status == 200 && hosting_parse_done(a, res.body, &error);
            if (!ok && !error.len) error = hosting_error_message(a, status, res.body, c.token);
        }
        break;
    }
    case OUT_DONE:
        // The id comes from the outbox file and goes into the address.
        if (!e->thread_id[0] || strspn(e->thread_id, "0123456789") != strlen(e->thread_id)) {
            status = 422;
            error = S("not a notification of GitHub");
            break;
        }
        ok =
            gh_call_as(a, j->token, "DELETE", str_fmt(a, "/notifications/threads/%s", e->thread_id),
                       S(""), &body, &status, &error);
        if (status == 404) ok = true; // already gone
        break;
    case OUT_READY: {
        if (!e->node_id[0]) {
            status = 422;
            error = S("not a pull request GitHub can mark as ready");
            break;
        }
        Str req = pull_mutation(a,
                                "mutation($p:ID!){markPullRequestReadyForReview(input:{"
                                "pullRequestId:$p}){clientMutationId}}",
                                e->node_id, NULL);
        ok = gh_call_as(a, j->token, "POST", S("/graphql"), req, &body, &status, &error) &&
             graphql_ok(body, &status, &error, "GitHub refused to mark the pull request as ready");
        break;
    }
    case OUT_REACT:
    case OUT_UNREACT: {
        i32 k = react_from_name(str_from_cstr(e->body));
        if (k < 0 || strcmp(e->body, react_name((u32)k)) != 0 || !e->node_id[0]) {
            status = 422;
            error = S("not a reaction GitHub takes");
            break;
        }
        ok = gh_call_as(a, j->token, "POST", S("/graphql"), react_body(a, e), &body, &status,
                        &error);
        if (ok && str_find(body, S("\"errors\"")) != STR_NPOS) {
            ok = false;
            status = 422;
            error = S("GitHub refused the reaction");
        }
        break;
    }
    case OUT_EDIT_COMMENT:
    case OUT_DELETE_COMMENT: {
        bool del = e->kind == OUT_DELETE_COMMENT;
        if (e->event == CM_REVIEW && !del) {
            // A review's summary is changed through its review; a review cannot be deleted.
            ok = gh_call_as(a, j->token, "PUT",
                            str_fmt(a, "%.*s/pulls/%u/reviews/%llu", STR_ARG(base), e->number,
                                    (unsigned long long)e->target),
                            json_body1(a, "body", e->body), &body, &status, &error);
            break;
        }
        if (e->event != CM_ISSUE && e->event != CM_LINE) {
            status = 422;
            error = S("this comment cannot be deleted");
            break;
        }
        Str url = str_fmt(a, "%.*s/%s/comments/%llu", STR_ARG(base),
                          e->event == CM_ISSUE ? "issues" : "pulls", (unsigned long long)e->target);
        ok = gh_call_as(a, j->token, del ? "DELETE" : "PATCH", url,
                        del ? S("") : json_body1(a, "body", e->body), &body, &status, &error);
        if (del && status == 404) ok = true; // already gone
        break;
    }
    case OUT_EDIT_TITLE:
    case OUT_EDIT_BODY:
        ok =
            gh_call_as(a, j->token, "PATCH", str_fmt(a, "%.*s/issues/%u", STR_ARG(base), e->number),
                       json_body1(a, e->kind == OUT_EDIT_TITLE ? "title" : "body", e->body), &body,
                       &status, &error);
        break;
    case OUT_LABEL:
        ok = gh_call_as(a, j->token, "POST",
                        str_fmt(a, "%.*s/issues/%u/labels", STR_ARG(base), e->number),
                        json_body_list(a, "labels", e->body), &body, &status, &error);
        break;
    case OUT_UNLABEL:
        ok = gh_call_as(a, j->token, "DELETE",
                        str_fmt(a, "%.*s/issues/%u/labels/%.*s", STR_ARG(base), e->number,
                                STR_ARG(path_segment(a, e->body))),
                        S(""), &body, &status, &error);
        if (status == 404) ok = true; // it was not there
        break;
    case OUT_ASSIGN:
    case OUT_UNASSIGN:
        ok = gh_call_as(a, j->token, e->kind == OUT_ASSIGN ? "POST" : "DELETE",
                        str_fmt(a, "%.*s/issues/%u/assignees", STR_ARG(base), e->number),
                        json_body_list(a, "assignees", e->body), &body, &status, &error);
        break;
    case OUT_AUTO_MERGE:
    case OUT_NO_AUTO_MERGE: {
        bool on = e->kind == OUT_AUTO_MERGE;
        const char *method = graphql_method(e->body);
        if (!e->node_id[0] || (on && !method)) {
            status = 422;
            error = S("not a pull request GitHub can merge by itself");
            break;
        }
        Str req = on ? pull_mutation(a,
                                     "mutation($p:ID!,$m:PullRequestMergeMethod!){"
                                     "enablePullRequestAutoMerge(input:{pullRequestId:$p,"
                                     "mergeMethod:$m}){clientMutationId}}",
                                     e->node_id, method)
                     : pull_mutation(a,
                                     "mutation($p:ID!){disablePullRequestAutoMerge(input:{"
                                     "pullRequestId:$p}){clientMutationId}}",
                                     e->node_id, NULL);
        ok = gh_call_as(a, j->token, "POST", S("/graphql"), req, &body, &status, &error) &&
             graphql_ok(body, &status, &error,
                        on ? "GitHub refused to turn auto-merge on: the repository may not "
                             "allow it, or the pull request can already be merged"
                           : "GitHub refused to turn auto-merge off");
        break;
    }
    case OUT_UPDATE_BRANCH:
        ok = gh_call_as(a, j->token, "PUT",
                        str_fmt(a, "%.*s/pulls/%u/update-branch", STR_ARG(base), e->number),
                        e->commit[0] ? json_body1(a, "expected_head_sha", e->commit) : S("{}"),
                        &body, &status, &error);
        break;
    case OUT_CREATE_PULL:
        ok = gh_call_as(a, j->token, "POST", str_fmt(a, "%.*s/pulls", STR_ARG(base)),
                        create_pull_body(a, e), &body, &status, &error);
        if (ok) {
            i64 n = json_int(json_get(json_parse(a, body, NULL), "number"), 0);
            j->created = n > 0 && n <= UINT32_MAX ? (u32)n : 0;
        }
        break;
    }
    j->ok = ok;
    if (!ok) {
        if (!error.len) error = S("failed");
        j->temporary = out_tries_again(e->kind, status, error);
        // Without an answer that says so, GitHub may have made what was asked: the person looks.
        bool unknown = !j->temporary && (status == 0 || status >= 500);
        snprintf(j->error, sizeof j->error,
                 unknown ? "GitHub may have taken it (%.*s): check there before retrying" : "%.*s",
                 STR_ARG(error));
    }
    arena_free(a);
}

static void out_done(void *arg) {
    OutJob *j = arg;
    OutEntry *e = j->e;
    e->sending = false;
    g.out_busy = false;
    applied_purge();
    if (j->ok) {
        Item *it = e->number ? item_find(e->owner, e->repo, e->number) : NULL;
        bool refresh = e->kind != OUT_DONE;
        if (e->kind == OUT_CREATE_PULL && j->created) {
            Item *made = item_get(e->owner, e->repo, j->created, IT_PULL);
            made->own = true;
            item_add_to_inbox(made);
            sync_item(made);
            ui_toast("Pull request #%u was created: it is in the inbox", j->created);
        }
        if (it && (e->kind == OUT_REACT || e->kind == OUT_UNREACT)) {
            // A fetch already on its way may have left before GitHub took it: the one after.
            Reacted r = {.number = e->number,
                         .kind = (u8)MAX(react_from_name(str_from_cstr(e->body)), 0),
                         .on = e->kind == OUT_REACT,
                         .until_generation = it->generation + (it->loading ? 2 : 1),
                         .until_ns = os_now_ns() + 300ull * 1000000000ull};
            snprintf(r.owner, sizeof r.owner, "%s", e->owner);
            snprintf(r.repo, sizeof r.repo, "%s", e->repo);
            snprintf(r.subject, sizeof r.subject, "%s", e->node_id);
            array_push(&g.reacted, r);
        }
        if (it && out_shows_over_data(e->kind)) {
            // Shown over the data until a fetch that left after GitHub took it.
            for (usize i = 0; i < g.outbox.len; i++)
                if (g.outbox.items[i] == e) {
                    array_remove(&g.outbox, i);
                    break;
                }
            e->until_generation = it->generation + (it->loading ? 2 : 1);
            e->until_ns = os_now_ns() + 300ull * 1000000000ull;
            array_push(&g.applied, e);
            outbox_save();
        } else {
            out_remove(e);
        }
        if (it && refresh) {
            if (it->loading) it->refetch = true;
            sync_item(it);
        }
    } else {
        snprintf(e->error, sizeof e->error, "%s", j->error);
        e->tries++;
        if (j->temporary && e->tries < 8) {
            u64 wait = 2ull << MIN(e->tries, 5);
            e->retry_at_ns = os_now_ns() + wait * 1000000000ull;
        } else {
            e->failed = true;
        }
        outbox_save();
    }
    free(j);
    job_end();
    sync_tick();
}

static void out_job(void *arg) {
    out_run(arg);
    pool_post_main(g.pool, out_done, arg);
}

static void outbox_tick(void) {
    if (g.out_busy || !g.connected) return;
    u64 now = os_now_ns();
    for (usize i = 0; i < g.outbox.len; i++) {
        OutEntry *e = g.outbox.items[i];
        if (e->failed || e->sending || e->retry_at_ns > now) continue;
        if (!out_is_mine(e) || out_held_by(e)) continue;
        OutJob *j = calloc(1, sizeof *j);
        ASSERT(j);
        j->e = e;
        snprintf(j->token, sizeof j->token, "%s", g.token);
        e->sending = true;
        g.out_busy = true;
        run_job("Outbox", out_job, j);
        return;
    }
}

void sync_shutdown(void) {
    g.connected = false; // nothing more is asked of GitHub
    // pool_free waits for the jobs but drops what they hand back: an entry GitHub took would
    // stay in the outbox and be sent again at the next start. One exchange has a time limit.
    while (g.out_busy) {
        pool_run_main(g.pool);
        if (g.out_busy) os_sleep_ms(5);
    }
}

void sync_tick(void) {
    if (!g.connected) return;
    u64 now = os_now_ns();
    if (now >= g.next_poll_ns) {
        g.next_poll_ns = now + 60ull * 1000000000ull;
        poll_start();
    }
    checks_tick();
    outbox_tick();
}

// --- what the person does to an inbox item
// --------------------------------------------------------------------

bool item_done(Item *it) {
    if (it->thread_id[0]) {
        OutEntry *e = outbox_add(OUT_DONE, it);
        snprintf(e->thread_id, sizeof e->thread_id, "%s", it->thread_id);
        // Not queued: the item stays, or its notification would stay on GitHub with no row
        // left here to press Done on. outbox_push said why.
        if (!outbox_push(e)) return false;
    }
    it->in_inbox = false;
    it->later = false;
    it->unread = false;
    it->done_at = (i64)time(NULL);
    if (it->d) copy_str(it->done_sha, sizeof it->done_sha, it->d->head_sha);
    // What is new is counted from now on: a fetch on its way counts from the time before.
    if (it->loading) it->refetch = true;
    if (it->d) item_recount(it);
    inbox_save();
    return true;
}

void item_later(Item *it) {
    it->later = !it->later;
    it->later_at = (i64)time(NULL);
    inbox_save();
}

void item_add_to_inbox(Item *it) {
    it->in_inbox = true;
    it->later = false;
    inbox_save();
}

u32 inbox_count(void) {
    u32 n = 0;
    for (usize i = 0; i < g.items.len; i++) {
        const Item *it = g.items.items[i];
        if (it->in_inbox && !it->later && g.settings.groups[item_group(it)].count) n++;
    }
    return n;
}
