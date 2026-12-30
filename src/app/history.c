// history: the pull requests and issues Rev has seen, for the launcher to find them again by
// title, author, branch, label, repository or number. Those of the inbox, those marked Done,
// and every one whose answer is kept in cache/ of the data folder: opened once, or reviewed
// long ago. What Rev never saw is asked of GitHub's search, among the items the person
// reviewed or is involved in, once the typing pauses.
#include "app/app.h"

#include "base/fuzzy.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define REMOTE_PAUSE_NS 400000000ull // of typing, before GitHub is asked
#define REMOTE_MAX 20                // items kept of one search of GitHub

static Array(HistoryHit) g_known; // what Rev has seen, one entry per item
static bool g_scanning;
static char g_scan_login[64]; // whose reviews the last reading of cache/ looked for

// GitHub's search: the query it answered last, its items, and the one under way.
static struct {
    char typed[200]; // the text the launcher had at the last pass
    u64 typed_ns;    // when it last changed
    char asked[200]; // the query of the search under way or answered
    bool busy;
    HistoryHit items[REMOTE_MAX];
    u32 count;
} g_remote;

static HistoryHit *known_find(const char *owner, const char *repo, u32 number) {
    for (usize i = 0; i < g_known.len; i++) {
        HistoryHit *h = &g_known.items[i];
        if (h->number == number && !strcasecmp(h->owner, owner) && !strcasecmp(h->repo, repo))
            return h;
    }
    return NULL;
}

static bool login_is(Str a, const char *login) {
    return a.len == strlen(login) && strncasecmp(a.ptr, login, a.len) == 0;
}

// Whether the person submitted a review of it: a review of theirs in the discussion, or an
// answer among the reviewers.
static bool reviewed_by(const ItemData *d, const char *login) {
    if (!login[0]) return false;
    for (u32 i = 0; i < d->entry_count; i++)
        if (d->entries[i].kind == EN_REVIEW && login_is(d->entries[i].author, login)) return true;
    for (u32 i = 0; i < d->reviewer_count; i++)
        if (d->reviewers[i].state != RV_PENDING && login_is(d->reviewers[i].login, login))
            return true;
    return false;
}

static void fill(HistoryHit *h, const ItemData *d, const char *login) {
    copy_str(h->title, sizeof h->title, d->title);
    copy_str(h->author, sizeof h->author, d->author);
    copy_str(h->branch, sizeof h->branch, d->head_ref);
    copy_str(h->base, sizeof h->base, d->base_ref);
    h->labels[0] = 0;
    for (u32 i = 0; i < d->label_count; i++) {
        usize at = strlen(h->labels);
        snprintf(h->labels + at, sizeof h->labels - at, "%s%.*s", at ? " " : "",
                 STR_ARG(d->labels[i]));
    }
    h->state = d->state;
    h->updated = d->updated;
    if (reviewed_by(d, login)) h->reviewed = true;
}

void history_note(const Item *it) {
    HistoryHit *h = known_find(it->owner, it->repo, it->number);
    if (!h) {
        array_push(&g_known, ((HistoryHit){.number = it->number}));
        h = &array_last(&g_known);
        copy_str(h->owner, sizeof h->owner, CS(it->owner));
        copy_str(h->repo, sizeof h->repo, CS(it->repo));
    }
    h->kind = it->kind;
    h->remote = false;
    if (it->d)
        fill(h, it->d, g.login);
    else if (it->title[0] && !h->title[0])
        snprintf(h->title, sizeof h->title, "%s", it->title);
}

// --- cache/, read in the background ------------------------------------------------------------

typedef struct ScanJob {
    char dir[1100], login[64];
    Array(HistoryHit) found;
} ScanJob;

static void scan_run(void *arg) {
    ScanJob *j = arg;
    DIR *dir = opendir(j->dir);
    struct dirent *e;
    while (dir && (e = readdir(dir))) {
        Str name = CS(e->d_name);
        if (!str_ends_with(name, S(".json"))) continue;
        Arena *a = arena_new(KB(256));
        Str doc;
        ItemKind kind = IT_PULL;
        const char *path = str_cstr(a, str_fmt(a, "%s/%s", j->dir, e->d_name));
        ItemData *d = os_read_file(a, path, &doc) ? gh_parse_item(doc, &kind, 0, j->login) : NULL;
        HistoryHit h = {.kind = kind};
        bool is_issue, typed;
        // Where it is comes from its own link: a name of the cache may be read two ways.
        if (d &&
            gh_parse_ref(d->url, h.owner, sizeof h.owner, h.repo, sizeof h.repo, &h.number,
                         &is_issue, &typed) &&
            h.number) {
            fill(&h, d, j->login);
            array_push(&j->found, h);
        }
        if (d) item_data_free(d);
        arena_free(a);
    }
    if (dir) closedir(dir);
    pool_post_main(g.pool, history_scan_done, j);
}

void history_scan_done(void *arg) {
    ScanJob *j = arg;
    for (usize i = 0; i < j->found.len; i++) {
        const HistoryHit *f = &j->found.items[i];
        HistoryHit *h = known_find(f->owner, f->repo, f->number);
        if (!h) {
            array_push(&g_known, *f);
        } else if (!h->updated) {
            // Known by its title only, from the inbox: the cache says more.
            bool reviewed = h->reviewed;
            *h = *f;
            h->reviewed |= reviewed;
        } else {
            h->reviewed |= f->reviewed;
        }
    }
    array_free(&j->found);
    free(j);
    g_scanning = false;
    g.dirty = true;
    // Connected meanwhile: the reviews of the person can be told now.
    if (strcmp(g_scan_login, g.login) != 0) history_start();
}

void history_start(void) {
    for (usize i = 0; i < g.items.len; i++) history_note(g.items.items[i]);
    if (g_scanning) return;
    g_scanning = true;
    snprintf(g_scan_login, sizeof g_scan_login, "%s", g.login);
    ScanJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    snprintf(j->dir, sizeof j->dir, "%s/cache", g.data_dir);
    snprintf(j->login, sizeof j->login, "%s", g.login);
    pool_submit_named(g.pool, "History", scan_run, j);
}

// --- matching ----------------------------------------------------------------------------------

// Where `needle` is in `hay`, whatever the case of the letters; -1 when it is not.
static i32 find_nocase(const char *hay, Str needle) {
    usize n = strlen(hay);
    if (!needle.len || needle.len > n) return -1;
    for (usize i = 0; i + needle.len <= n; i++) {
        usize k = 0;
        while (k < needle.len &&
               tolower((unsigned char)hay[i + k]) == tolower((unsigned char)needle.ptr[k]))
            k++;
        if (k == needle.len) return (i32)i;
    }
    return -1;
}

// How well one word of the query names the item; 0 when it does not.
static i32 word_score(const HistoryHit *h, Str word) {
    if (word.len && (word.ptr[0] == '#' || word.ptr[0] == '@')) {
        bool number = word.ptr[0] == '#';
        word = str_sub(word, 1, word.len);
        if (!word.len) return 1;
        if (number) {
            u32 n = 0;
            for (usize i = 0; i < word.len && i < 9; i++) {
                if (word.ptr[i] < '0' || word.ptr[i] > '9') return 0;
                n = n * 10 + (u32)(word.ptr[i] - '0');
            }
            return n == h->number ? 60 : 0;
        }
        return find_nocase(h->author, word) == 0 ? 40 : 0;
    }
    i32 best = 0;
    bool digits = true;
    u32 n = 0;
    for (usize i = 0; i < word.len; i++) {
        digits &= word.ptr[i] >= '0' && word.ptr[i] <= '9';
        if (digits && i < 9) n = n * 10 + (u32)(word.ptr[i] - '0');
    }
    if (digits && word.len && n == h->number) best = 60;
    i32 at = find_nocase(h->title, word);
    if (at >= 0) {
        bool word_start = at == 0 || !isalnum((unsigned char)h->title[at - 1]);
        best = MAX(best, word_start ? 30 : 20);
    }
    char full[200];
    snprintf(full, sizeof full, "%s/%s#%u", h->owner, h->repo, h->number);
    if (find_nocase(full, word) >= 0) best = MAX(best, 15);
    if (find_nocase(h->author, word) >= 0) best = MAX(best, 15);
    if (find_nocase(h->branch, word) >= 0) best = MAX(best, 15);
    if (find_nocase(h->base, word) >= 0) best = MAX(best, 8);
    if (find_nocase(h->labels, word) >= 0) best = MAX(best, 12);
    return best;
}

bool history_match(const HistoryHit *h, Str query, i32 *score) {
    query = str_trim(query);
    *score = 0;
    if (!query.len) return false;
    // Every word has to name the item somewhere.
    i32 sum = 0;
    bool all = true;
    usize at = 0;
    while (at < query.len) {
        while (at < query.len && query.ptr[at] == ' ') at++;
        usize end = at;
        while (end < query.len && query.ptr[end] != ' ') end++;
        if (end > at) {
            i32 s = word_score(h, str_sub(query, at, end));
            if (!s) all = false;
            sum += s;
        }
        at = end;
    }
    if (all && sum > 0) {
        *score = 1000 + sum;
        return true;
    }
    // Else letters of the title in order, as the rest of the launcher matches.
    i32 fuzzy = 0;
    if (query.len >= 3 && fuzzy_match(query, CS(h->title), &fuzzy, NULL)) {
        *score = MIN(fuzzy, 999);
        return true;
    }
    return false;
}

// --- GitHub's search ---------------------------------------------------------------------------

typedef struct RemoteJob {
    char query[200], login[64];
    char token[HOST_MAX_TOKEN + 1];
    HistoryHit items[REMOTE_MAX];
    u32 count;
} RemoteJob;

static Str url_encode(Arena *a, Str s) {
    ByteBuf out = {0};
    for (usize i = 0; i < s.len; i++) {
        u8 c = (u8)s.ptr[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            array_push(&out, c);
        } else if (c == ' ') {
            array_push(&out, '+');
        } else {
            char hex[4];
            snprintf(hex, sizeof hex, "%%%02X", c);
            array_append(&out, (const u8 *)hex, 3);
        }
    }
    Str r = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return r;
}

static void remote_ask(RemoteJob *j, Arena *a, const char *who, bool reviewed) {
    Str body, error;
    Str url = str_fmt(a, "/search/issues?q=%.*s+%s:%s&sort=updated&per_page=%u",
                      STR_ARG(url_encode(a, CS(j->query))), who, j->login, REMOTE_MAX);
    if (!gh_call_as(a, j->token, "GET", url, S(""), &body, NULL, &error)) return;
    JsonValue *items = json_get(json_parse(a, body, NULL), "items");
    for (u32 i = 0; items && items->type == JSON_ARRAY && i < items->item_count; i++) {
        const JsonValue *iv = items->items[i];
        HistoryHit h = {.remote = true, .reviewed = reviewed};
        bool is_issue, typed;
        Str link = json_str(json_get(iv, "html_url"), S(""));
        if (!gh_parse_ref(link, h.owner, sizeof h.owner, h.repo, sizeof h.repo, &h.number,
                          &is_issue, &typed) ||
            !h.number)
            continue;
        h.kind = json_get(iv, "pull_request") ? IT_PULL : IT_ISSUE;
        copy_str(h.title, sizeof h.title, json_str(json_get(iv, "title"), S("")));
        copy_str(h.author, sizeof h.author, json_str(json_path(iv, "user.login"), S("")));
        bool closed = str_eq(json_str(json_get(iv, "state"), S("")), S("closed"));
        const JsonValue *merged = json_path(iv, "pull_request.merged_at");
        h.state = merged && merged->type == JSON_STRING     ? ST_MERGED
                  : closed                                  ? ST_CLOSED
                  : json_bool(json_get(iv, "draft"), false) ? ST_DRAFT
                                                            : ST_OPEN;
        hosting_time_parse(json_str(json_get(iv, "updated_at"), S("")), &h.updated);
        bool seen = false;
        for (u32 k = 0; k < j->count && !seen; k++)
            if (j->items[k].number == h.number && !strcmp(j->items[k].owner, h.owner) &&
                !strcmp(j->items[k].repo, h.repo))
                seen = true, j->items[k].reviewed |= reviewed;
        if (!seen && j->count < REMOTE_MAX) j->items[j->count++] = h;
    }
}

static void remote_run(void *arg) {
    RemoteJob *j = arg;
    Arena *a = arena_new(KB(256));
    // Those the person reviewed first; then those they wrote, were asked about, commented on.
    remote_ask(j, a, "reviewed-by", true);
    remote_ask(j, a, "involves", false);
    arena_free(a);
    pool_post_main(g.pool, history_remote_done, j);
}

void history_remote_done(void *arg) {
    RemoteJob *j = arg;
    g_remote.busy = false;
    if (!strcmp(j->query, g_remote.asked)) {
        memcpy(g_remote.items, j->items, sizeof j->items);
        g_remote.count = j->count;
    }
    free(j);
    g.dirty = true;
}

// Whether the text is worth asking GitHub about: words, not an address or a path.
static bool askable(Str q) {
    if (q.len < 3 || q.len >= sizeof g_remote.asked) return false;
    if (q.ptr[0] == '/' || q.ptr[0] == '~' || q.ptr[0] == '.') return false;
    char owner[64], repo[104];
    u32 number;
    bool is_issue, typed;
    return !gh_parse_ref(q, owner, sizeof owner, repo, sizeof repo, &number, &is_issue, &typed);
}

bool history_searching(void) {
    return g_remote.busy || g_scanning;
}

u32 history_search(Str query, HistoryHit *out, u32 cap) {
    query = str_trim(query);
    // GitHub is asked once the typing pauses, and once for each text.
    char typed[sizeof g_remote.typed];
    copy_str(typed, sizeof typed, query);
    if (strcmp(typed, g_remote.typed) != 0) {
        memcpy(g_remote.typed, typed, sizeof typed);
        g_remote.typed_ns = g.now_ns;
    }
    bool pause = g.now_ns - g_remote.typed_ns >= REMOTE_PAUSE_NS;
    if (askable(query) && pause && !g_remote.busy && strcmp(typed, g_remote.asked) != 0 &&
        g.connected && g.token[0] && g.login[0]) {
        RemoteJob *j = calloc(1, sizeof *j);
        ASSERT(j);
        memcpy(j->query, typed, sizeof j->query);
        snprintf(j->login, sizeof j->login, "%s", g.login);
        snprintf(j->token, sizeof j->token, "%s", g.token);
        memcpy(g_remote.asked, typed, sizeof g_remote.asked);
        g_remote.count = 0;
        g_remote.busy = true;
        pool_submit_named(g.pool, "Search GitHub", remote_run, j);
    }
    // Come back once the pause is over.
    if (askable(query) && !pause && strcmp(typed, g_remote.asked) != 0) g.dirty = true;

    // What Rev knows, best first, then the newest; then what GitHub found that it does not.
    u32 n = 0;
    i32 *scores = arena_alloc_n(g.frame, i32, cap + 1);
    for (usize i = 0; i < g_known.len; i++) {
        i32 s;
        if (!history_match(&g_known.items[i], query, &s)) continue;
        u32 k = n < cap ? n++ : cap;
        if (k == cap) {
            // Full: the new one takes the place of the last when it is better.
            if (s < scores[cap - 1] ||
                (s == scores[cap - 1] && g_known.items[i].updated <= out[cap - 1].updated))
                continue;
            k = cap - 1;
        }
        out[k] = g_known.items[i];
        scores[k] = s;
        while (k > 0 && (scores[k] > scores[k - 1] ||
                         (scores[k] == scores[k - 1] && out[k].updated > out[k - 1].updated))) {
            HistoryHit t = out[k];
            out[k] = out[k - 1], out[k - 1] = t;
            i32 ts = scores[k];
            scores[k] = scores[k - 1], scores[k - 1] = ts;
            k--;
        }
    }
    if (strcmp(typed, g_remote.asked) != 0) return n;
    for (u32 i = 0; i < g_remote.count && n < cap; i++) {
        const HistoryHit *r = &g_remote.items[i];
        bool dup = false;
        for (u32 k = 0; k < n && !dup; k++)
            dup = out[k].number == r->number && !strcasecmp(out[k].owner, r->owner) &&
                  !strcasecmp(out[k].repo, r->repo);
        if (!dup) out[n++] = *r;
    }
    return n;
}

const HistoryHit *history_find(const char *owner, const char *repo, u32 number) {
    return known_find(owner, repo, number);
}

void history_clear(void) {
    array_free(&g_known);
    memset(&g_remote, 0, sizeof g_remote);
    g_scanning = false;
    g_scan_login[0] = 0;
}
