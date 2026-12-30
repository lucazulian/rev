// gh: what Rev asks GitHub, and how the answers become an ItemData. Everything about an item
// is fetched into one JSON document, the answers as they came, which is also what is cached
// on disk: reading the cache and reading a fresh answer are the same code.
#include "app/app.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

// g.api_base is set once, before any job starts.
HostClient gh_client(Arena *arena, const char *token, const char *owner, const char *repo) {
    return (HostClient){.api_base = str_dup(arena, str_from_cstr(g.api_base)),
                        .token = str_dup(arena, str_from_cstr(token)),
                        .owner = str_dup(arena, str_from_cstr(owner)),
                        .repo = str_dup(arena, str_from_cstr(repo)),
                        .timeout_ms = 30000};
}

bool gh_call_as(Arena *arena, const char *token, const char *method, Str url, Str body, Str *out,
                int *status, Str *error) {
    HostClient c = gh_client(arena, token, "", "");
    if (url.len && url.ptr[0] == '/') url = str_concat(arena, c.api_base, url);
    HostRequest req = {.method = method, .url = url, .body = body};
    HostResponse res;
    Str err = S("");
    if (status) *status = 0;
    if (out) *out = S("");
    u64 began = tel_now();
    bool sent = hosting_send(arena, &c, &req, &res, &err);
    tel_record_since(TEL_GITHUB, "request", began);
    if (!sent) {
        tel_count(TEL_GITHUB, "requests without an answer", 1);
        if (error) *error = err.len ? err : S("no answer");
        return false;
    }
    if (status) *status = res.status;
    if (out) *out = res.body;
    if (res.status < 200 || res.status > 299) {
        tel_count(TEL_GITHUB, "requests refused", 1);
        if (error) *error = hosting_error_message(arena, res.status, res.body, c.token);
        return false;
    }
    return true;
}

// --- the states of several items, in one request
// ----------------------------------------------------------------

// An owner or a repository as GitHub names them. The names go into addresses, into the text
// of a query and into the paths of the cache, the drafts and the clones: nothing else is let
// in, from GitHub's answers or from Rev's own files.
bool gh_name_ok(Str s) {
    if (!s.len || s.len > 100 || str_eq(s, S(".")) || str_eq(s, S(".."))) return false;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (!isalnum((u8)c) && c != '-' && c != '_' && c != '.') return false;
    }
    return true;
}

// A commit as git names it, whole or shortened. It becomes an argument of git: anything else,
// "--output=file" for one, would be read as an option.
bool gh_sha_ok(Str s) {
    if (s.len < 7 || s.len > 64) return false;
    for (usize i = 0; i < s.len; i++)
        if (!isxdigit((u8)s.ptr[i])) return false;
    return true;
}

Str gh_states_request(Arena *arena, const StateRef *refs, u32 count) {
    // A pull request and an issue name their states with different types, which GraphQL does
    // not let under one name: hence "pull" and "issue".
    Str query = S("query{");
    for (u32 i = 0; i < count && i < STATE_REFS_MAX; i++) {
        const StateRef *r = &refs[i];
        if (!r->number || !gh_name_ok(CS(r->owner)) || !gh_name_ok(CS(r->repo))) continue;
        query = str_concat(
            arena, query,
            str_fmt(arena,
                    "i%u:repository(owner:\"%s\",name:\"%s\"){item:issueOrPullRequest(number:%u)"
                    "{...on PullRequest{pull:state isDraft}...on Issue{issue:state}}}",
                    i, r->owner, r->repo, r->number));
    }
    query = str_concat(arena, query, S("}"));
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "query");
    json_write_str(&w, query);
    json_end_object(&w);
    Str body = str_dup(arena, (Str){(char *)out.items, out.len});
    array_free(&out);
    return body;
}

void gh_states_parse(Arena *arena, Str answer, StateRef *refs, u32 count) {
    JsonValue *data = json_get(json_parse(arena, answer, NULL), "data");
    for (u32 i = 0; i < count && i < STATE_REFS_MAX; i++) {
        // An item GitHub does not show to this account comes back as null.
        JsonValue *item = json_get(json_get(data, str_fmt(arena, "i%u", i).ptr), "item");
        Str pull = json_str(json_get(item, "pull"), S(""));
        Str issue = json_str(json_get(item, "issue"), S(""));
        Str state = pull.len ? pull : issue;
        if (str_eq(state, S("MERGED")))
            refs[i].state = ST_MERGED;
        else if (str_eq(state, S("CLOSED")))
            refs[i].state = ST_CLOSED;
        else if (str_eq(state, S("OPEN")))
            refs[i].state = json_bool(json_get(item, "isDraft"), false) ? ST_DRAFT : ST_OPEN;
        else
            continue;
        refs[i].known = true;
    }
}

bool gh_pages(Arena *arena, const char *token, Str url, u32 max_pages, ByteBuf *out, Str *error) {
    array_push(out, '[');
    for (u32 page = 1; page <= max_pages; page++) {
        Str u = str_fmt(arena, "%.*s%cper_page=100&page=%u", STR_ARG(url),
                        str_find_char(url, '?') == STR_NPOS ? '?' : '&', page);
        Str body;
        if (!gh_call_as(arena, token, "GET", u, S(""), &body, NULL, error)) return false;
        if (page > 1) array_push(out, ',');
        array_append(out, (const u8 *)body.ptr, body.len);
        // A page with fewer items than asked for is the last.
        ArenaMark m = arena_mark(arena);
        JsonValue *v = json_parse(arena, body, NULL);
        u32 n = 0;
        if (v && v->type == JSON_ARRAY) n = v->item_count;
        if (v && v->type == JSON_OBJECT) {
            JsonValue *runs = json_get(v, "check_runs");
            if (runs) n = runs->item_count;
        }
        arena_reset_to(m);
        if (n < 100) break;
    }
    array_push(out, ']');
    return true;
}

// --- the pictures of a private repository ----------------------------------------------------
//
// Markdown names a picture attached to a private repository by an address of the web host
// (github.com/user-attachments/assets/<id>) that only a signed-in browser may read. The HTML
// GitHub renders of the same text names it at another address, signed: a "jwt" in the query is
// the permission, for a few minutes. These are found in that HTML, and only these are kept.

#define MAX_SIGNED 200
#define SIGNED_QUERY                                                                               \
    "query($o:String!,$r:String!,$n:Int!){repository(owner:$o,name:$r){issueOrPullRequest("        \
    "number:$n){... on Issue{bodyHTML comments(last:100){nodes{bodyHTML}}}"                        \
    "... on PullRequest{bodyHTML comments(last:100){nodes{bodyHTML}}"                              \
    "reviews(last:50){nodes{bodyHTML comments(first:50){nodes{bodyHTML}}}}}}}}"

typedef struct Signed {
    JsonWriter *w;
    Arena *arena;
    Str seen[MAX_SIGNED];
    u32 count;
} Signed;

// Whether a signed address is one of the service's: under githubusercontent.com, or of the
// API's own host (an installation of one's own, the stand-in of the tests). An address of
// another host, written in a comment with the id of someone's attachment, would otherwise be
// downloaded in place of the picture.
static bool signed_host_ok(Str url) {
    Str api = str_from_cstr(g.api_base);
    if (api.len && url.len > api.len && str_starts_with(url, api) && url.ptr[api.len] == '/')
        return true;
    if (!str_starts_with(url, S("https://"))) return false;
    Str host = str_sub(url, 8, url.len);
    usize end = 0;
    while (end < host.len && !strchr("/?#\\", host.ptr[end])) end++;
    host = str_sub(host, 0, end);
    // No user, no port: neither is in an address GitHub signs.
    if (str_find_char(host, '@') != STR_NPOS || str_find_char(host, ':') != STR_NPOS) return false;
    return str_eq(host, S("githubusercontent.com")) ||
           str_ends_with(host, S(".githubusercontent.com"));
}

static void signed_scan(Signed *sg, Str s) {
    for (usize i = 0; i < s.len && sg->count < MAX_SIGNED; i++) {
        Str rest = str_sub(s, i, s.len);
        if (!str_starts_with(rest, S("https://")) && !str_starts_with(rest, S("http://"))) continue;
        usize e = i;
        while (e < s.len && e - i < 4096 && (u8)s.ptr[e] > ' ' && !strchr("\"'<>", s.ptr[e])) e++;
        Str url = str_sub(s, i, e);
        i = e;
        if (str_find(url, S("jwt=")) == STR_NPOS || !image_asset_id(url).len) continue;
        if (!signed_host_ok(url)) continue;
        // In HTML an ampersand of the query is written "&amp;".
        ByteBuf clean = {0};
        for (usize k = 0; k < url.len; k++) {
            array_push(&clean, (u8)url.ptr[k]);
            if (url.ptr[k] == '&' && str_starts_with(str_sub(url, k, url.len), S("&amp;"))) k += 4;
        }
        url = str_dup(sg->arena, (Str){(const char *)clean.items, clean.len});
        array_free(&clean);
        bool dup = false;
        for (u32 k = 0; k < sg->count && !dup; k++) dup = str_eq(sg->seen[k], url);
        if (dup) continue;
        sg->seen[sg->count++] = url;
        json_write_str(sg->w, url);
    }
}

static void signed_walk(Signed *sg, const JsonValue *v, u32 depth) {
    if (!v || depth > 64) return;
    if (v->type == JSON_STRING) signed_scan(sg, v->string);
    for (u32 i = 0; v->type == JSON_ARRAY && i < v->item_count; i++)
        signed_walk(sg, v->items[i], depth + 1);
    for (u32 i = 0; v->type == JSON_OBJECT && i < v->member_count; i++)
        signed_walk(sg, v->members[i].value, depth + 1);
}

Str gh_signed_images(Arena *arena, Str answer) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_array(&w);
    Signed *sg = arena_alloc(arena, Signed);
    sg->w = &w;
    sg->arena = arena;
    signed_walk(sg, json_parse(arena, answer, NULL), 0);
    json_end_array(&w);
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

// --- reactions -----------------------------------------------------------------------------------
//
// Asked of GraphQL, which alone says which the person gave and names the node a reaction is given
// to. The nodes are found again by the node_id of REST's answers.

#define REACT_QUERY                                                                                \
    "query($o:String!,$r:String!,$n:Int!){repository(owner:$o,name:$r){issueOrPullRequest("        \
    "number:$n){...on Issue{...R comments(last:100){nodes{...R}}}"                                 \
    "...on PullRequest{...R comments(last:100){nodes{...R}}"                                       \
    "reviews(last:100){nodes{...R comments(first:100){nodes{...R}}}}}}}}"                          \
    "fragment R on Reactable{id viewerCanReact "                                                   \
    "reactionGroups{content viewerHasReacted reactors{totalCount}}}"

static const struct {
    const char *name, *rest, *emoji, *words;
} k_reactions[RE_COUNT] = {
    [RE_THUMBS_UP] = {"THUMBS_UP", "+1", "\xf0\x9f\x91\x8d", "thumbs up"},
    [RE_THUMBS_DOWN] = {"THUMBS_DOWN", "-1", "\xf0\x9f\x91\x8e", "thumbs down"},
    [RE_LAUGH] = {"LAUGH", "laugh", "\xf0\x9f\x98\x84", "laugh"},
    [RE_HOORAY] = {"HOORAY", "hooray", "\xf0\x9f\x8e\x89", "hooray"},
    [RE_CONFUSED] = {"CONFUSED", "confused", "\xf0\x9f\x98\x95", "confused"},
    [RE_HEART] = {"HEART", "heart", "\xe2\x9d\xa4\xef\xb8\x8f", "heart"},
    [RE_ROCKET] = {"ROCKET", "rocket", "\xf0\x9f\x9a\x80", "rocket"},
    [RE_EYES] = {"EYES", "eyes", "\xf0\x9f\x91\x80", "eyes"},
};

i32 react_from_name(Str name) {
    for (u32 i = 0; i < RE_COUNT; i++)
        if (str_eq(name, str_from_cstr(k_reactions[i].name)) ||
            str_eq(name, str_from_cstr(k_reactions[i].rest)))
            return (i32)i;
    return -1;
}

const char *react_name(u32 kind) {
    return kind < RE_COUNT ? k_reactions[kind].name : "";
}

const char *react_emoji(u32 kind) {
    return kind < RE_COUNT ? k_reactions[kind].emoji : "";
}

const char *react_words(u32 kind) {
    return kind < RE_COUNT ? k_reactions[kind].words : "";
}

static Str item_request(Arena *arena, const char *query, const char *owner, const char *repo,
                        u32 number) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "query");
    json_write_str(&w, str_from_cstr(query));
    json_key(&w, "variables");
    json_begin_object(&w);
    json_key(&w, "o");
    json_write_str(&w, str_from_cstr(owner));
    json_key(&w, "r");
    json_write_str(&w, str_from_cstr(repo));
    json_key(&w, "n");
    json_write_int(&w, number);
    json_end_object(&w);
    json_end_object(&w);
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

static void doc_key(ByteBuf *doc, const char *key, bool first) {
    if (!first) array_push(doc, ',');
    array_push(doc, '"');
    array_append(doc, (const u8 *)key, strlen(key));
    array_push(doc, '"');
    array_push(doc, ':');
}

// Whether the person may label and assign in a repository, by its answer.
static bool repo_can_triage(const JsonValue *repo) {
    static const char *const k_roles[] = {"triage", "push", "maintain", "admin"};
    for (u32 i = 0; i < ARRAY_LEN(k_roles); i++)
        if (json_bool(json_get(json_get(repo, "permissions"), k_roles[i]), false)) return true;
    return false;
}

bool gh_fetch_item(Arena *arena, const char *token, const char *owner, const char *repo, u32 number,
                   ItemKind *kind, Str *doc_out, Str *error) {
    ByteBuf doc = {0};
    bool ok = false;
    Str base = str_fmt(arena, "/repos/%s/%s", owner, repo);
    Str body;
    array_push(&doc, '{');
    doc_key(&doc, "issue", true);
    if (!gh_call_as(arena, token, "GET", str_fmt(arena, "%.*s/issues/%u", STR_ARG(base), number),
                    S(""), &body, NULL, error))
        goto done;
    array_append(&doc, (const u8 *)body.ptr, body.len);
    {
        JsonValue *iv = json_parse(arena, body, NULL);
        *kind = json_get(iv, "pull_request") ? IT_PULL : IT_ISSUE;
    }
    doc_key(&doc, "repo", false);
    if (!gh_call_as(arena, token, "GET", base, S(""), &body, NULL, error)) goto done;
    array_append(&doc, (const u8 *)body.ptr, body.len);
    JsonValue *rv = json_parse(arena, body, NULL);
    bool private_repo = json_bool(json_get(rv, "private"), false);
    bool can_triage = repo_can_triage(rv);
    doc_key(&doc, "timeline", false);
    if (!gh_pages(arena, token, str_fmt(arena, "%.*s/issues/%u/timeline", STR_ARG(base), number),
                  10, &doc, error))
        goto done;
    if (*kind == IT_PULL) {
        doc_key(&doc, "pull", false);
        if (!gh_call_as(arena, token, "GET", str_fmt(arena, "%.*s/pulls/%u", STR_ARG(base), number),
                        S(""), &body, NULL, error))
            goto done;
        array_append(&doc, (const u8 *)body.ptr, body.len);
        JsonValue *pv = json_parse(arena, body, NULL);
        Str head = json_str(json_path(pv, "head.sha"), S(""));
        if (!gh_sha_ok(head)) head = S(""); // it goes into an address
        doc_key(&doc, "review_comments", false);
        if (!gh_pages(arena, token, str_fmt(arena, "%.*s/pulls/%u/comments", STR_ARG(base), number),
                      20, &doc, error))
            goto done;
        doc_key(&doc, "reviews", false);
        if (!gh_pages(arena, token, str_fmt(arena, "%.*s/pulls/%u/reviews", STR_ARG(base), number),
                      5, &doc, error))
            goto done;
        doc_key(&doc, "commits", false);
        if (!gh_pages(arena, token, str_fmt(arena, "%.*s/pulls/%u/commits", STR_ARG(base), number),
                      3, &doc, error))
            goto done;
        // The rest is worth having but not worth failing for.
        doc_key(&doc, "checks", false);
        usize mark = doc.len;
        Str ignored;
        if (!head.len ||
            !gh_pages(arena, token,
                      str_fmt(arena, "%.*s/commits/%.*s/check-runs", STR_ARG(base), STR_ARG(head)),
                      3, &doc, &ignored)) {
            doc.len = mark;
            array_append(&doc, (const u8 *)"[]", 2);
        }
        doc_key(&doc, "thread_states", false);
        array_push(&doc, '[');
        HostClient c = gh_client(arena, token, owner, repo);
        Str cursor = S("");
        for (u32 page = 0; page < 20 && c.token.len; page++) {
            HostRequest req;
            HostResponse res;
            if (!hosting_req_thread_states(arena, &c, number, cursor, &req)) break;
            if (!hosting_send(arena, &c, &req, &res, &ignored) || res.status != 200) break;
            HostThreadState *states;
            u32 count;
            Str next;
            if (!hosting_parse_thread_states(arena, res.body, &states, &count, &next, &ignored))
                break;
            if (page) array_push(&doc, ',');
            array_append(&doc, (const u8 *)res.body.ptr, res.body.len);
            if (!next.len) break;
            cursor = next;
        }
        array_push(&doc, ']');
    }
    // What can be chosen, for those who may label and assign: not worth failing for.
    static const struct {
        const char *key, *path;
        u32 pages;
    } k_choices[] = {{"repo_labels", "labels", 3}, {"assignable", "assignees", 2}};
    for (u32 i = 0; i < ARRAY_LEN(k_choices); i++) {
        doc_key(&doc, k_choices[i].key, false);
        usize mark = doc.len;
        Str ignored;
        if (!can_triage ||
            !gh_pages(arena, token, str_fmt(arena, "%.*s/%s", STR_ARG(base), k_choices[i].path),
                      k_choices[i].pages, &doc, &ignored)) {
            doc.len = mark;
            array_append(&doc, (const u8 *)"[]", 2);
        }
    }
    // Only a private repository's pictures need signing; not worth failing for.
    doc_key(&doc, "images", false);
    Str answer, unused;
    if (private_repo && token[0] &&
        gh_call_as(arena, token, "POST", S("/graphql"),
                   item_request(arena, SIGNED_QUERY, owner, repo, number), &answer, NULL,
                   &unused)) {
        Str urls = gh_signed_images(arena, answer);
        array_append(&doc, (const u8 *)urls.ptr, urls.len);
    } else {
        array_append(&doc, (const u8 *)"[]", 2);
    }
    // Without them the counts of REST's answers are shown; not worth failing for either.
    doc_key(&doc, "reactions", false);
    if (token[0] &&
        gh_call_as(arena, token, "POST", S("/graphql"),
                   item_request(arena, REACT_QUERY, owner, repo, number), &answer, NULL, &unused) &&
        json_get(json_parse(arena, answer, NULL), "data")) {
        array_append(&doc, (const u8 *)answer.ptr, answer.len);
    } else {
        array_append(&doc, (const u8 *)"null", 4);
    }
    array_push(&doc, '}');
    *doc_out = str_dup(arena, (Str){(char *)doc.items, doc.len});
    ok = true;
done:
    array_free(&doc);
    return ok;
}

// --- reading the document
// ----------------------------------------------------------------------------

static Str js(const JsonValue *v, const char *path) {
    return json_str(json_path(v, path), S(""));
}

// A commit id, or nothing when it is not one.
static Str jsha(const JsonValue *v, const char *path) {
    Str s = js(v, path);
    return gh_sha_ok(s) ? s : S("");
}

static i64 jtime(const JsonValue *v, const char *path) {
    i64 t = 0;
    hosting_time_parse(js(v, path), &t);
    return t;
}

static Str first_line(Str s) {
    usize n = str_find_char(s, '\n');
    return str_trim(n == STR_NPOS ? s : str_sub(s, 0, n));
}

static bool login_eq(Str a, const char *b) {
    return a.len == strlen(b) && strncasecmp(a.ptr, b, a.len) == 0;
}

static bool mentions(Str body, const char *login) {
    usize n = strlen(login);
    if (!n) return false;
    for (usize i = 0; i + 1 + n <= body.len; i++) {
        if (body.ptr[i] != '@') continue;
        if (strncasecmp(body.ptr + i + 1, login, n) != 0) continue;
        usize e = i + 1 + n;
        if (e < body.len && (isalnum((u8)body.ptr[e]) || body.ptr[e] == '-')) continue;
        return true;
    }
    return false;
}

typedef struct Build {
    ItemData *d;
    Arena *a;
    i64 done_at;
    const char *login;
    Array(Entry) entries;
} Build;

// The counts of REST's answers: who gave them is not said, so none is the person's.
static Reactions rest_reactions(const JsonValue *v) {
    Reactions r = {0};
    const JsonValue *rv = json_get(v, "reactions");
    for (u32 i = 0; rv && rv->type == JSON_OBJECT && i < rv->member_count; i++) {
        i32 k = react_from_name(rv->members[i].key);
        i64 n = json_int(rv->members[i].value, 0);
        if (k >= 0 && n > 0) r.count[k] = (u32)MIN(n, 1000000000);
    }
    return r;
}

static void graphql_reactions(const JsonValue *node, Reactions *r) {
    *r = (Reactions){.locked = !json_bool(json_get(node, "viewerCanReact"), true)};
    const JsonValue *groups = json_get(node, "reactionGroups");
    for (u32 i = 0; groups && groups->type == JSON_ARRAY && i < groups->item_count; i++) {
        const JsonValue *gv = groups->items[i];
        i32 k = react_from_name(js(gv, "content"));
        if (k < 0) continue;
        i64 n = json_int(json_path(gv, "reactors.totalCount"), 0);
        r->count[k] = (u32)CLAMP(n, 0, 1000000000);
        if (json_bool(json_get(gv, "viewerHasReacted"), false)) {
            r->mine |= (u8)(1u << k);
            if (!r->count[k]) r->count[k] = 1;
        }
    }
}

// The reactions of a comment found by its node.
static void reactions_of_node(ItemData *d, const JsonValue *node) {
    Str id = js(node, "id");
    if (!id.len) return;
    for (u32 i = 0; i < d->entry_count; i++)
        if (str_eq(d->entries[i].subject, id)) {
            graphql_reactions(node, &d->entries[i].react);
            return;
        }
    for (u32 t = 0; t < d->thread_count; t++)
        for (u32 c = 0; c < d->threads[t].count; c++)
            if (str_eq(d->threads[t].comments[c].subject, id)) {
                graphql_reactions(node, &d->threads[t].comments[c].react);
                return;
            }
}

static void reactions_of_list(ItemData *d, const JsonValue *list, bool reviews) {
    const JsonValue *nodes = json_get(list, "nodes");
    for (u32 i = 0; nodes && nodes->type == JSON_ARRAY && i < nodes->item_count; i++) {
        reactions_of_node(d, nodes->items[i]);
        if (reviews) reactions_of_list(d, json_get(nodes->items[i], "comments"), false);
    }
}

static void read_reactions(ItemData *d, const JsonValue *answer) {
    const JsonValue *item = json_path(answer, "data.repository.issueOrPullRequest");
    if (!item || item->type != JSON_OBJECT) return;
    // The description is the item itself, whatever node REST named.
    Str id = js(item, "id");
    if (d->entry_count && d->entries[0].kind == EN_BODY && id.len) {
        d->entries[0].subject = id;
        graphql_reactions(item, &d->entries[0].react);
    }
    reactions_of_list(d, json_get(item, "comments"), false);
    reactions_of_list(d, json_get(item, "reviews"), true);
}

// The non-empty names under `key` of a list's objects, each once, at most 500.
typedef Array(Str) StrList;

static void names_add(StrList *out, const JsonValue *list, const char *key) {
    for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count; i++) {
        Str name = js(list->items[i], key);
        bool seen = !name.len || out->len >= 500;
        for (usize k = 0; k < out->len && !seen; k++) seen = str_eq(out->items[k], name);
        if (!seen) array_push(out, name);
    }
}

static Str *names_copy(Arena *a, StrList *names, u32 *count) {
    *count = (u32)names->len;
    Str *out = arena_alloc_n(a, Str, *count + 1);
    if (names->len) memcpy(out, names->items, names->len * sizeof(Str));
    array_free(names);
    return out;
}

static Str *names_of(Arena *a, const JsonValue *list, const char *key, u32 *count) {
    StrList names = {0};
    names_add(&names, list, key);
    return names_copy(a, &names, count);
}

static Str *names_of_pages(Arena *a, const JsonValue *pages, const char *key, u32 *count) {
    StrList names = {0};
    for (u32 p = 0; pages && pages->type == JSON_ARRAY && p < pages->item_count; p++)
        names_add(&names, pages->items[p], key);
    return names_copy(a, &names, count);
}

static bool is_new(const Build *b, i64 time, Str author) {
    return time > b->done_at && !login_eq(author, b->login);
}

static void add_event(Build *b, const JsonValue *ev, const char *sentence) {
    Entry e = {.kind = EN_EVENT,
               .author = js(ev, "actor.login"),
               .text = str_dup(b->a, str_from_cstr(sentence)),
               .time = jtime(ev, "created_at")};
    e.is_new = is_new(b, e.time, e.author);
    array_push(&b->entries, e);
}

static void timeline_event(Build *b, const JsonValue *ev) {
    Str kind = js(ev, "event");
    Arena *a = b->a;
    ItemData *d = b->d;
#define IS(name) str_eq(kind, S(name))
    if (IS("commented")) {
        Entry e = {.kind = EN_COMMENT,
                   .id = (u64)json_int(json_get(ev, "id"), 0),
                   .author = js(ev, "user.login"),
                   .body = js(ev, "body"),
                   .time = jtime(ev, "created_at"),
                   .subject = js(ev, "node_id"),
                   .react = rest_reactions(ev)};
        e.is_new = is_new(b, e.time, e.author);
        if (mentions(e.body, b->login)) {
            d->mentions_me = true;
            if (e.is_new) d->new_mention = true;
        }
        array_push(&b->entries, e);
    } else if (IS("reviewed")) {
        Str state = js(ev, "state");
        if (str_eq(state, S("pending"))) return;
        Entry e = {.kind = EN_REVIEW,
                   .id = (u64)json_int(json_get(ev, "id"), 0),
                   .author = js(ev, "user.login"),
                   .body = js(ev, "body"),
                   .time = jtime(ev, "submitted_at"),
                   .subject = js(ev, "node_id"),
                   .react = rest_reactions(ev)};
        e.review_state = str_eq(state, S("approved"))            ? RV_APPROVED
                         : str_eq(state, S("changes_requested")) ? RV_CHANGES
                         : str_eq(state, S("dismissed"))         ? RV_DISMISSED
                                                                 : RV_COMMENTED;
        e.is_new = is_new(b, e.time, e.author);
        if (mentions(e.body, b->login)) {
            d->mentions_me = true;
            if (e.is_new) d->new_mention = true;
        }
        array_push(&b->entries, e);
    } else if (IS("committed")) {
        Entry e = {.kind = EN_COMMIT,
                   .author = js(ev, "author.name"),
                   .text = first_line(js(ev, "message")),
                   .sha = jsha(ev, "sha"),
                   .time = jtime(ev, "author.date")};
        i64 committed = jtime(ev, "committer.date");
        if (committed) e.time = committed;
        e.is_new = e.time > b->done_at;
        if (e.is_new && b->done_at) d->new_commits = true;
        array_push(&b->entries, e);
    } else if (IS("closed")) {
        add_event(b, ev, "closed this");
    } else if (IS("reopened")) {
        add_event(b, ev, "reopened this");
    } else if (IS("merged")) {
        Str sha = js(ev, "commit_id");
        add_event(b, ev, str_fmt(a, "merged commit %.*s", (int)MIN(sha.len, 7), sha.ptr).ptr);
    } else if (IS("review_requested") || IS("review_request_removed")) {
        Str who = js(ev, "requested_reviewer.login");
        bool team = false;
        if (!who.len) {
            who = js(ev, "requested_team.name");
            team = who.len > 0;
        }
        bool asked = IS("review_requested");
        add_event(b, ev,
                  str_fmt(a,
                          asked ? "requested a review from %.*s"
                                : "removed the request for "
                                  "review from %.*s",
                          STR_ARG(who))
                      .ptr);
        if (asked && array_last(&b->entries).is_new) {
            if (login_eq(who, b->login)) d->new_review_request = true;
            if (team) d->new_team_ping = true;
        }
        if (asked && team) d->team_ping = true;
    } else if (IS("labeled") || IS("unlabeled")) {
        add_event(b, ev,
                  str_fmt(a, IS("labeled") ? "added the %.*s label" : "removed the %.*s label",
                          STR_ARG(js(ev, "label.name")))
                      .ptr);
    } else if (IS("assigned") || IS("unassigned")) {
        add_event(b, ev,
                  str_fmt(a, IS("assigned") ? "assigned %.*s" : "unassigned %.*s",
                          STR_ARG(js(ev, "assignee.login")))
                      .ptr);
    } else if (IS("renamed")) {
        add_event(b, ev,
                  str_fmt(a, "changed the title from \"%.*s\" to \"%.*s\"",
                          STR_ARG(js(ev, "rename.from")), STR_ARG(js(ev, "rename.to")))
                      .ptr);
    } else if (IS("head_ref_force_pushed")) {
        add_event(b, ev, "force-pushed the branch");
    } else if (IS("head_ref_deleted")) {
        add_event(b, ev, "deleted the branch");
    } else if (IS("head_ref_restored")) {
        add_event(b, ev, "restored the branch");
    } else if (IS("ready_for_review")) {
        add_event(b, ev, "marked this as ready for review");
    } else if (IS("convert_to_draft")) {
        add_event(b, ev, "marked this as a draft");
    } else if (IS("review_dismissed")) {
        add_event(b, ev, "dismissed a review");
    } else if (IS("base_ref_changed")) {
        add_event(b, ev, "changed the base branch");
    } else if (IS("auto_merge_enabled")) {
        add_event(b, ev, "enabled auto-merge");
    } else if (IS("auto_merge_disabled")) {
        add_event(b, ev, "disabled auto-merge");
    } else if (IS("added_to_merge_queue")) {
        add_event(b, ev, "added this to the merge queue");
    } else if (IS("milestoned") || IS("demilestoned")) {
        add_event(b, ev,
                  str_fmt(a,
                          IS("milestoned") ? "added this to the %.*s milestone"
                                           : "removed this from the %.*s milestone",
                          STR_ARG(js(ev, "milestone.title")))
                      .ptr);
    } else if (IS("cross-referenced")) {
        Str title = js(ev, "source.issue.title");
        i64 n = json_int(json_path(ev, "source.issue.number"), 0);
        if (title.len) {
            Entry e = {.kind = EN_EVENT,
                       .author = js(ev, "actor.login"),
                       .text =
                           str_fmt(a, "mentioned this in %.*s #%lld", STR_ARG(title), (long long)n),
                       .time = jtime(ev, "created_at")};
            e.is_new = is_new(b, e.time, e.author);
            array_push(&b->entries, e);
        }
    } else if (IS("locked")) {
        add_event(b, ev, "locked the conversation");
    } else if (IS("pinned")) {
        add_event(b, ev, "pinned this");
    } else if (IS("transferred")) {
        add_event(b, ev, "transferred this");
    }
#undef IS
}

static int thread_time_cmp(const void *x, const void *y) {
    const Thread *a = x, *b = y;
    i64 ta = a->count ? a->comments[0].time : 0, tb = b->count ? b->comments[0].time : 0;
    return ta < tb ? -1 : ta > tb;
}

static void build_threads(Build *b, const JsonValue *pages, const JsonValue *state_pages) {
    ItemData *d = b->d;
    Arena *a = b->a;
    u32 total = 0;
    for (u32 p = 0; pages && p < pages->item_count; p++)
        if (pages->items[p]->type == JSON_ARRAY) total += pages->items[p]->item_count;
    if (!total) return;
    Thread *threads = arena_alloc_n(a, Thread, total);
    u64 *owner_ids = arena_alloc_n(a, u64, total); // every comment's id
    u32 *owner_thread = arena_alloc_n(a, u32, total);
    u32 *counts = arena_alloc_n(a, u32, total);
    u32 thread_count = 0, seen = 0;
    // First the threads and how many comments each has, then the comments.
    for (int pass = 0; pass < 2; pass++) {
        seen = 0;
        if (pass == 1)
            for (u32 i = 0; i < thread_count; i++) {
                threads[i].comments = arena_alloc_n(a, ThreadComment, counts[i]);
                threads[i].count = 0;
            }
        for (u32 p = 0; p < pages->item_count; p++) {
            const JsonValue *page = pages->items[p];
            for (u32 i = 0; page->type == JSON_ARRAY && i < page->item_count; i++) {
                const JsonValue *cv = page->items[i];
                u64 id = (u64)json_int(json_get(cv, "id"), 0);
                u64 reply = (u64)json_int(json_get(cv, "in_reply_to_id"), 0);
                u32 ti = UINT32_MAX;
                if (pass == 0) {
                    for (u32 k = 0; reply && k < seen; k++)
                        if (owner_ids[k] == reply) ti = owner_thread[k];
                    if (ti == UINT32_MAX) {
                        ti = thread_count++;
                        Thread *t = &threads[ti];
                        t->id = id;
                        t->review_id = (u64)json_int(json_get(cv, "pull_request_review_id"), 0);
                        t->path = js(cv, "path");
                        t->line = (u32)json_int(json_get(cv, "line"), 0);
                        t->start_line = (u32)json_int(json_get(cv, "start_line"), 0);
                        t->orig_line = (u32)json_int(json_get(cv, "original_line"), 0);
                        t->left = str_eq(js(cv, "side"), S("LEFT"));
                        t->outdated = t->line == 0;
                        t->commit = jsha(cv, "original_commit_id");
                        t->hunk = js(cv, "diff_hunk");
                        // The commented line is the last of the hunk.
                        Str h = t->hunk;
                        usize nl = h.len;
                        while (nl > 0 && h.ptr[nl - 1] != '\n') nl--;
                        Str last = str_sub(h, nl, h.len);
                        t->quote = last.len ? str_sub(last, 1, last.len) : last;
                    }
                    owner_ids[seen] = id;
                    owner_thread[seen] = ti;
                    counts[ti]++;
                } else {
                    ti = owner_thread[seen];
                    ThreadComment *c = &threads[ti].comments[threads[ti].count++];
                    c->id = id;
                    c->author = js(cv, "user.login");
                    c->body = js(cv, "body");
                    c->time = jtime(cv, "created_at");
                    c->subject = js(cv, "node_id");
                    c->react = rest_reactions(cv);
                    c->is_new = is_new(b, c->time, c->author);
                    if (c->is_new) d->new_count++;
                    if (mentions(c->body, b->login)) {
                        d->mentions_me = true;
                        if (c->is_new) d->new_mention = true;
                    }
                }
                seen++;
            }
        }
    }
    for (u32 p = 0; state_pages && p < state_pages->item_count; p++) {
        ByteBuf raw = {0};
        JsonWriter w = json_writer(&raw);
        json_write_value(&w, state_pages->items[p]);
        HostThreadState *states;
        u32 count;
        Str next, err;
        if (hosting_parse_thread_states(a, (Str){(char *)raw.items, raw.len}, &states, &count,
                                        &next, &err))
            for (u32 i = 0; i < count; i++)
                for (u32 k = 0; k < thread_count; k++)
                    if (threads[k].id == states[i].first_comment) {
                        threads[k].node_id = states[i].node_id;
                        threads[k].resolved = states[i].resolved;
                    }
        array_free(&raw);
    }
    qsort(threads, thread_count, sizeof *threads, thread_time_cmp);
    d->threads = threads;
    d->thread_count = thread_count;
}

// The checks in the pages of a commit's check runs. One without a name or an id, by which it is
// chosen, is left out.
static void checks_read(Arena *a, const JsonValue *pages, Check **out, u32 *count) {
    Array(Check) cks = {0};
    for (u32 p = 0; pages && pages->type == JSON_ARRAY && p < pages->item_count; p++) {
        const JsonValue *runs = json_get(pages->items[p], "check_runs");
        for (u32 i = 0; runs && runs->type == JSON_ARRAY && i < runs->item_count; i++) {
            const JsonValue *cv = runs->items[i];
            Check c = {.name = js(cv, "name"),
                       .url = js(cv, "html_url"),
                       .id = (u64)MAX(json_int(json_get(cv, "id"), 0), 0),
                       .started = jtime(cv, "started_at"),
                       .completed = jtime(cv, "completed_at")};
            if (!c.name.len || !c.id) continue;
            c.has_log = str_eq(js(cv, "app.slug"), S("github-actions"));
            switch (hosting_check_state(js(cv, "status"), js(cv, "conclusion"))) {
            case HOST_CHECK_PASSED:
                c.state = CK_PASSED;
                break;
            case HOST_CHECK_FAILED:
                c.state = CK_FAILED;
                break;
            case HOST_CHECK_SKIPPED:
                c.state = CK_SKIPPED;
                break;
            default:
                c.state = CK_PENDING;
            }
            array_push(&cks, c);
        }
    }
    *count = (u32)cks.len;
    *out = arena_alloc_n(a, Check, *count + 1);
    if (cks.len) memcpy(*out, cks.items, cks.len * sizeof(Check));
    array_free(&cks);
}

CheckSet *gh_parse_checks(Str pages, Str head) {
    Arena *a = arena_new(KB(64));
    const JsonValue *v = json_parse(a, pages, NULL);
    if (!v || v->type != JSON_ARRAY) {
        arena_free(a);
        return NULL;
    }
    CheckSet *set = arena_alloc(a, CheckSet);
    set->arena = a;
    set->head = str_dup(a, head);
    checks_read(a, v, &set->checks, &set->count);
    return set;
}

void check_set_free(CheckSet *set) {
    if (set) arena_free(set->arena);
}

ItemData *gh_parse_item(Str doc, ItemKind *kind, i64 done_at, const char *login) {
    Arena *a = arena_new(KB(256));
    JsonValue *v = json_parse(a, doc, NULL);
    const JsonValue *issue = json_get(v, "issue");
    if (!issue || issue->type != JSON_OBJECT || !json_get(issue, "number")) {
        arena_free(a);
        return NULL;
    }
    const JsonValue *pull = json_get(v, "pull");
    const JsonValue *repo = json_get(v, "repo");
    if (pull && pull->type != JSON_OBJECT) pull = NULL;
    *kind = pull ? IT_PULL : IT_ISSUE;
    ItemData *d = arena_alloc(a, ItemData);
    d->arena = a;
    Build b = {.d = d, .a = a, .done_at = done_at, .login = login};

    d->title = js(issue, "title");
    d->author = js(issue, "user.login");
    d->body = js(issue, "body");
    d->url = js(issue, "html_url");
    d->node_id = js(pull ? pull : issue, "node_id");
    d->created = jtime(issue, "created_at");
    d->updated = jtime(issue, "updated_at");
    d->comment_count = (u32)json_int(json_get(issue, "comments"), 0);
    d->state = str_eq(js(issue, "state"), S("closed")) ? ST_CLOSED : ST_OPEN;
    d->labels = names_of(a, json_get(issue, "labels"), "name", &d->label_count);
    d->assignees = names_of(a, json_get(issue, "assignees"), "login", &d->assignee_count);
    d->mergeable = -1;
    if (pull) {
        d->head_ref = js(pull, "head.ref");
        d->head_sha = jsha(pull, "head.sha");
        d->base_ref = js(pull, "base.ref");
        d->base_sha = jsha(pull, "base.sha");
        d->head_repo = js(pull, "head.repo.full_name");
        d->additions = (u32)json_int(json_get(pull, "additions"), 0);
        d->deletions = (u32)json_int(json_get(pull, "deletions"), 0);
        d->changed_files = (u32)json_int(json_get(pull, "changed_files"), 0);
        d->mergeable_state = js(pull, "mergeable_state");
        const JsonValue *m = json_get(pull, "mergeable");
        if (m && m->type == JSON_BOOL) d->mergeable = m->boolean;
        const JsonValue *am = json_get(pull, "auto_merge");
        if (am && am->type == JSON_OBJECT) {
            d->auto_merge = js(am, "merge_method");
            if (!d->auto_merge.len) d->auto_merge = S("merge");
        }
        if (json_bool(json_get(pull, "merged"), false))
            d->state = ST_MERGED;
        else if (d->state == ST_OPEN && json_bool(json_get(pull, "draft"), false))
            d->state = ST_DRAFT;
    }
    d->allow_squash = json_bool(json_get(repo, "allow_squash_merge"), true);
    d->allow_merge = json_bool(json_get(repo, "allow_merge_commit"), true);
    d->allow_rebase = json_bool(json_get(repo, "allow_rebase_merge"), true);
    d->can_push = json_bool(json_path(repo, "permissions.push"), false);
    d->private_repo = json_bool(json_get(repo, "private"), false);
    d->repo_size_kb = (u32)json_int(json_get(repo, "size"), 0);
    d->default_branch = js(repo, "default_branch");
    d->allow_auto_merge = json_bool(json_get(repo, "allow_auto_merge"), false);
    d->can_triage = repo_can_triage(repo);
    // A document cached by an older version has neither: nothing to choose from.
    d->repo_labels = names_of_pages(a, json_get(v, "repo_labels"), "name", &d->repo_label_count);
    d->assignable = names_of_pages(a, json_get(v, "assignable"), "login", &d->assignable_count);

    // The description, then what happened, in order.
    Entry body = {.kind = EN_BODY,
                  .author = d->author,
                  .body = d->body,
                  .time = d->created,
                  .subject = d->node_id,
                  .react = rest_reactions(issue)};
    body.is_new = is_new(&b, body.time, body.author) && done_at > 0;
    if (mentions(d->body, login)) d->mentions_me = true;
    array_push(&b.entries, body);
    const JsonValue *timeline = json_get(v, "timeline");
    for (u32 p = 0; timeline && p < timeline->item_count; p++) {
        const JsonValue *page = timeline->items[p];
        for (u32 i = 0; page->type == JSON_ARRAY && i < page->item_count; i++)
            timeline_event(&b, page->items[i]);
    }
    d->entry_count = (u32)b.entries.len;
    d->entries = arena_alloc_n(a, Entry, d->entry_count + 1);
    if (d->entry_count) memcpy(d->entries, b.entries.items, d->entry_count * sizeof(Entry));
    array_free(&b.entries);
    for (u32 i = 0; i < d->entry_count; i++)
        if (d->entries[i].is_new && d->entries[i].kind != EN_COMMIT) d->new_count++;

    build_threads(&b, json_get(v, "review_comments"), json_get(v, "thread_states"));
    // A document cached by an older version, or whose request failed, has none.
    read_reactions(d, json_get(v, "reactions"));

    // Reviewers: the last word of each, then those still asked.
    Array(Reviewer) reviewers = {0};
    const JsonValue *reviews = json_get(v, "reviews");
    for (u32 p = 0; reviews && p < reviews->item_count; p++) {
        const JsonValue *page = reviews->items[p];
        for (u32 i = 0; page->type == JSON_ARRAY && i < page->item_count; i++) {
            const JsonValue *rv = page->items[i];
            Str who = js(rv, "user.login"), state = js(rv, "state");
            u8 st = str_eq(state, S("APPROVED"))            ? RV_APPROVED
                    : str_eq(state, S("CHANGES_REQUESTED")) ? RV_CHANGES
                    : str_eq(state, S("DISMISSED"))         ? RV_DISMISSED
                                                            : RV_COMMENTED;
            if (str_eq(state, S("PENDING")) || !who.len) continue;
            if (login_eq(who, login)) {
                // A comment after an approval leaves the approval the last word.
                if (st != RV_COMMENTED || !d->my_review || d->my_review == RV_COMMENTED + 1)
                    d->my_review = st + 1;
                d->my_review_at = MAX(d->my_review_at, jtime(rv, "submitted_at"));
            }
            Reviewer *found = NULL;
            for (usize k = 0; k < reviewers.len; k++)
                if (str_eq(reviewers.items[k].login, who)) found = &reviewers.items[k];
            if (!found) {
                array_push(&reviewers, ((Reviewer){who, st}));
            } else if (st != RV_COMMENTED || found->state == RV_COMMENTED) {
                found->state = st;
            }
        }
    }
    // A document cached before the reviews were fetched: the timeline has them too.
    for (u32 i = 0; i < d->entry_count && !reviews; i++) {
        const Entry *e = &d->entries[i];
        if (e->kind != EN_REVIEW || !login_eq(e->author, login)) continue;
        if (e->review_state != RV_COMMENTED || !d->my_review || d->my_review == RV_COMMENTED + 1)
            d->my_review = e->review_state + 1;
        d->my_review_at = MAX(d->my_review_at, e->time);
    }
    for (u32 i = 0; i < d->entry_count && d->my_review_at; i++)
        if (d->entries[i].kind == EN_COMMIT && d->entries[i].time > d->my_review_at)
            d->commits_since_review++;
    const JsonValue *asked = json_get(pull, "requested_reviewers");
    for (u32 i = 0; asked && i < asked->item_count; i++) {
        Str who = js(asked->items[i], "login");
        if (login_eq(who, login)) d->review_requested = true;
        Reviewer *found = NULL;
        for (usize k = 0; k < reviewers.len; k++)
            if (str_eq(reviewers.items[k].login, who)) found = &reviewers.items[k];
        if (found)
            found->state = RV_PENDING;
        else
            array_push(&reviewers, ((Reviewer){who, RV_PENDING}));
    }
    const JsonValue *teams = json_get(pull, "requested_teams");
    if (teams && teams->item_count) d->team_ping = true;
    d->reviewer_count = (u32)reviewers.len;
    d->reviewers = arena_alloc_n(a, Reviewer, d->reviewer_count + 1);
    if (reviewers.len) memcpy(d->reviewers, reviewers.items, reviewers.len * sizeof(Reviewer));
    array_free(&reviewers);

    checks_read(a, json_get(v, "checks"), &d->checks, &d->check_count);

    const JsonValue *commits = json_get(v, "commits");
    Array(CommitInfo) cms = {0};
    for (u32 p = 0; commits && p < commits->item_count; p++) {
        const JsonValue *page = commits->items[p];
        for (u32 i = 0; page->type == JSON_ARRAY && i < page->item_count; i++) {
            const JsonValue *cv = page->items[i];
            CommitInfo c = {.sha = jsha(cv, "sha"),
                            .subject = first_line(js(cv, "commit.message")),
                            .author = js(cv, "commit.author.name"),
                            .time = jtime(cv, "commit.author.date")};
            array_push(&cms, c);
        }
    }
    d->commit_count = (u32)cms.len;
    d->commits = arena_alloc_n(a, CommitInfo, d->commit_count + 1);
    if (cms.len) memcpy(d->commits, cms.items, cms.len * sizeof(CommitInfo));
    array_free(&cms);

    // Signed addresses of pictures; a document cached by an older version has none.
    const JsonValue *images = json_get(v, "images");
    u32 n_images = images && images->type == JSON_ARRAY ? MIN(images->item_count, MAX_SIGNED) : 0;
    d->signed_images = arena_alloc_n(a, Str, n_images + 1);
    for (u32 i = 0; i < n_images; i++)
        if (images->items[i]->type == JSON_STRING)
            d->signed_images[d->signed_image_count++] = images->items[i]->string;
    return d;
}

void item_data_free(ItemData *d) {
    if (d) arena_free(d->arena);
}

bool gh_parse_ref(Str text, char *owner, usize ocap, char *repo, usize rcap, u32 *number,
                  bool *is_issue, bool *typed) {
    text = str_trim(text);
    *number = 0;
    *is_issue = false;
    *typed = false;
    static const char *const prefixes[] = {
        "https://github.com/",    "http://github.com/", "https://www.github.com/",
        "http://www.github.com/", "github.com/",        "www.github.com/"};
    bool url = false, other_host = false;
    for (u32 i = 0; i < ARRAY_LEN(prefixes); i++)
        if (str_starts_with(text, str_from_cstr(prefixes[i]))) {
            text = str_sub(text, strlen(prefixes[i]), text.len);
            url = true;
            break;
        }
    // The link of an installation of GitHub of one's own: only for a pull request or an
    // issue, since any address names a host and two parts of a path.
    if (!url && (str_starts_with(text, S("https://")) || str_starts_with(text, S("http://")))) {
        text = str_sub(text, str_find_char(text, ':') + 3, text.len);
        usize host_end = str_find_char(text, '/');
        if (host_end == STR_NPOS) return false;
        text = str_sub(text, host_end + 1, text.len);
        url = other_host = true;
    }
    usize q = str_find_char(text, '?');
    if (q != STR_NPOS) text = str_sub(text, 0, q);
    usize hash = str_find_char(text, '#');
    Str num = S("");
    if (hash != STR_NPOS) {
        num = str_sub(text, hash + 1, text.len);
        text = str_sub(text, 0, hash);
        if (url) num = S(""); // an anchor of the page
    }
    usize slash = str_find_char(text, '/');
    if (slash == STR_NPOS) return false;
    Str o = str_sub(text, 0, slash), rest = str_sub(text, slash + 1, text.len);
    Str r = rest, tail = S("");
    usize s2 = str_find_char(rest, '/');
    if (s2 != STR_NPOS) {
        r = str_sub(rest, 0, s2);
        tail = str_sub(rest, s2 + 1, rest.len);
    }
    if (str_ends_with(r, S(".git"))) r = str_sub(r, 0, r.len - 4);
    if (!gh_name_ok(o) || !gh_name_ok(r)) return false;
    if (tail.len) {
        if (!url) return false;
        if (str_starts_with(tail, S("pull/"))) {
            num = str_sub(tail, 5, tail.len);
            *typed = true;
        } else if (str_starts_with(tail, S("issues/"))) {
            num = str_sub(tail, 7, tail.len);
            *is_issue = true;
            *typed = true;
        }
    }
    for (usize i = 0; i < num.len && num.ptr[i] >= '0' && num.ptr[i] <= '9' && i < 9; i++)
        *number = *number * 10 + (u32)(num.ptr[i] - '0');
    if (other_host && !*number) return false;
    copy_str(owner, ocap, o);
    copy_str(repo, rcap, r);
    return true;
}

bool gh_remote_repo(Str url, char *owner, usize ocap, char *repo, usize rcap) {
    url = str_trim(url);
    static const char *const schemes[] = {"https://", "http://", "ssh://", "git://"};
    bool scheme = false;
    for (u32 i = 0; i < ARRAY_LEN(schemes); i++)
        if (str_starts_with(url, str_from_cstr(schemes[i]))) {
            url = str_sub(url, strlen(schemes[i]), url.len);
            scheme = true;
            break;
        }
    // Who signs in, before the host: "git@".
    usize at = str_find_char(url, '@'), slash = str_find_char(url, '/');
    if (at != STR_NPOS && (slash == STR_NPOS || at < slash)) url = str_sub(url, at + 1, url.len);
    usize end = 0;
    while (end < url.len && url.ptr[end] != '/' && url.ptr[end] != ':') end++;
    Str host = str_sub(url, 0, end);
    if (!(host.len == 10 && strncasecmp(host.ptr, "github.com", 10) == 0) &&
        !(host.len == 14 && strncasecmp(host.ptr, "www.github.com", 14) == 0))
        return false;
    if (end >= url.len) return false;
    Str path = str_sub(url, end + 1, url.len);
    if (url.ptr[end] == ':') {
        // scp's form takes the path after the colon; with a scheme it is a port, then the path.
        if (scheme) {
            usize s = str_find_char(path, '/');
            if (s == STR_NPOS) return false;
            for (usize i = 0; i < s; i++)
                if (path.ptr[i] < '0' || path.ptr[i] > '9') return false;
            path = str_sub(path, s + 1, path.len);
        }
    } else if (!scheme) {
        return false; // "github.com/o/r" is a folder of that name, not an address
    }
    if (str_ends_with(path, S("/"))) path = str_sub(path, 0, path.len - 1);
    if (str_ends_with(path, S(".git"))) path = str_sub(path, 0, path.len - 4);
    usize s = str_find_char(path, '/');
    if (s == STR_NPOS) return false;
    Str o = str_sub(path, 0, s), r = str_sub(path, s + 1, path.len);
    if (!gh_name_ok(o) || !gh_name_ok(r)) return false;
    copy_str(owner, ocap, o);
    copy_str(repo, rcap, r);
    return true;
}
