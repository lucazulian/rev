// diffview: a diff read change by change: the files on the left, their hunks on the right,
// comments under the lines they are about, and what was reviewed kept between runs. The same
// view shows a pull request, one commit, and the changes of a local repository.
#include "app/app.h"

#include "platform/os.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { ROW_FILE, ROW_NOTE, ROW_HUNK, ROW_LINE, ROW_THREAD, ROW_COMPOSE };

struct DiffRow {
    u8 kind;
    u32 file, hunk, line;
    i32 thread; // index into the pass's threads
    f32 y, h;
};

typedef struct VThread {
    u64 id;
    u8 src; // 0: the service's, 1: a draft, 2: local, 3: proposed by the agent
    Str path, quote, hunk;
    u32 line, start;
    bool left, resolved;
    TComment *comments;
    u32 count;
    const Thread *gh;
    Draft *draft;
    LocalThread *local;
    // where it goes
    bool placed, detached, code_changed, stale;
    u32 file, hunk_i, line_i;
} VThread;

// --- loading
// ----------------------------------------------------------------------------------------

static Array(DiffView *) g_live; // views a job may still answer to

DiffView *dv_new(void) {
    DiffView *dv = calloc(1, sizeof *dv);
    ASSERT(dv);
    review_store_init(&dv->store);
    array_push(&g_live, dv);
    dv->use_hover = true;
    return dv;
}

void dv_free(DiffView *dv) {
    for (usize i = 0; i < g_live.len; i++)
        if (g_live.items[i] == dv) {
            array_remove(&g_live, i);
            break;
        }
    diff_free(dv->diff);
    review_store_free(&dv->store);
    array_free(&dv->rows);
    array_free(&dv->collapsed);
    te_free(&dv->compose);
    te_free(&dv->edit);
    free(dv);
}

static bool dv_alive(DiffView *dv) {
    for (usize i = 0; i < g_live.len; i++)
        if (g_live.items[i] == dv) return true;
    return false;
}

typedef struct LoadJob {
    DiffView *dv;
    u64 request;
    DiffSpec spec;
    Diff *diff;
} LoadJob;

// What is shown changed: the code is back at its left edge, and its width is learned again as
// the lines are painted.
static void code_scroll_reset(DiffView *dv) {
    dv->scroll_x = 0;
    dv->code_w = 0;
}

static bool diff_same(const Diff *a, const Diff *b) {
    if (!a || !b || a->file_count != b->file_count || a->added != b->added ||
        a->removed != b->removed || a->error.len || b->error.len)
        return false;
    for (u32 i = 0; i < a->file_count; i++) {
        const DFile *fa = &a->files[i], *fb = &b->files[i];
        if (!str_eq(fa->path, fb->path) || fa->hunk_count != fb->hunk_count ||
            fa->status != fb->status || memcmp(fa->key, fb->key, 33) != 0)
            return false;
        for (u32 h = 0; h < fa->hunk_count; h++)
            if (memcmp(fa->hunks[h].key, fb->hunks[h].key, 33) != 0 ||
                fa->hunks[h].new_start != fb->hunks[h].new_start ||
                fa->hunks[h].line_count != fb->hunks[h].line_count)
                return false;
        // A key does not say how the lines end, and a patch made of them must.
        for (u32 h = 0; h < fa->hunk_count; h++)
            for (u32 l = 0; l < fa->hunks[h].line_count; l++)
                if (fa->hunks[h].lines[l].cr != fb->hunks[h].lines[l].cr ||
                    fa->hunks[h].lines[l].no_eol != fb->hunks[h].lines[l].no_eol)
                    return false;
    }
    return a->untracked_left_out == b->untracked_left_out;
}

// A comment being written on a line names its file by index: when the diff is replaced the
// index follows the path. A file that is gone gets an index no file has, and the rows built
// next find no line for the comment (see build_rows).
static void compose_follow(DiffView *dv, const Diff *next) {
    if (!dv->composing || dv->compose_reply || dv->compose_edit || !dv->diff) return;
    Str path =
        dv->compose_file < dv->diff->file_count ? dv->diff->files[dv->compose_file].path : S("");
    dv->compose_file = UINT32_MAX;
    for (u32 f = 0; f < next->file_count && path.len; f++)
        if (str_eq(next->files[f].path, path)) {
            dv->compose_file = f;
            break;
        }
}

static void load_done(void *arg) {
    LoadJob *j = arg;
    if (g.jobs) g.jobs--;
    DiffView *dv = j->dv;
    if (!dv_alive(dv) || dv->request != j->request) {
        diff_free(j->diff);
        free(j);
        return;
    }
    dv->loading = false;
    dv->loaded_at = (i64)time(NULL);
    if (j->diff->error.len) {
        copy_str(dv->error, sizeof dv->error, j->diff->error);
        diff_free(j->diff);
    } else if (diff_same(dv->diff, j->diff)) {
        dv->error[0] = 0;
        diff_free(j->diff);
    } else {
        dv->error[0] = 0;
        compose_follow(dv, j->diff);
        diff_free(dv->diff);
        dv->diff = j->diff;
        code_scroll_reset(dv);
        g.dirty = true;
    }
    free(j);
}

static void load_run(void *arg) {
    LoadJob *j = arg;
    j->diff = diff_load(&j->spec);
    pool_post_main(g.pool, load_done, j);
}

void dv_reload(DiffView *dv) {
    LoadJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->dv = dv;
    j->request = ++dv->request;
    j->spec = dv->spec;
    dv->loading = true;
    dv->seen_generation = g.repo_generation;
    g.jobs++;
    pool_submit_named(g.pool, "Diff", load_run, j);
}

void dv_set_store(DiffView *dv, const char *store_key) {
    char path[1024];
    snprintf(path, sizeof path, "%s/review/%016llx.json", g.data_dir,
             (unsigned long long)hash_cstr(store_key));
    if (strcmp(path, dv->store_path) != 0) {
        snprintf(dv->store_path, sizeof dv->store_path, "%s", path);
        Arena *a = arena_new(KB(64));
        Str text;
        review_store_free(&dv->store);
        review_store_init(&dv->store);
        if (os_read_file(a, path, &text)) review_store_load(&dv->store, text);
        arena_free(a);
        g.dirty = true;
    }
}

void dv_set_spec(DiffView *dv, const DiffSpec *spec, const char *store_key) {
    dv->spec = *spec;
    dv_set_store(dv, store_key);
    dv_reload(dv);
}

static void store_save(DiffView *dv) {
    ByteBuf out = {0};
    review_store_write(&dv->store, &out);
    store_write(dv->store_path, (Str){(char *)out.items, out.len});
    array_free(&out);
}

// --- what is reviewed
// -------------------------------------------------------------------------------------

// The marks changed. With a filter on, that changes what is shown.
static void marks_save(DiffView *dv) {
    store_save(dv);
    if (dv->filter != FILTER_ALL) code_scroll_reset(dv);
}

static bool hunk_reviewed(DiffView *dv, const DHunk *h) {
    return review_is_reviewed(&dv->store, h->key);
}

// 0: nothing reviewed, 1: all of it, 2: part of it.
static int file_reviewed(DiffView *dv, const DFile *f) {
    if (!f->hunk_count) return review_is_reviewed(&dv->store, f->key);
    u32 n = 0;
    for (u32 i = 0; i < f->hunk_count; i++)
        if (hunk_reviewed(dv, &f->hunks[i])) n++;
    return n == 0 ? 0 : n == f->hunk_count ? 1 : 2;
}

static void file_set_reviewed(DiffView *dv, const DFile *f, bool on) {
    if (!f->hunk_count) review_set_reviewed(&dv->store, f->key, on);
    for (u32 i = 0; i < f->hunk_count; i++) review_set_reviewed(&dv->store, f->hunks[i].key, on);
    review_mark_path(&dv->store, f->path, on);
    marks_save(dv);
}

u32 dv_unreviewed(DiffView *dv, u32 *total) {
    u32 n = 0, all = 0;
    if (dv->diff)
        for (u32 i = 0; i < dv->diff->file_count; i++) {
            const DFile *f = &dv->diff->files[i];
            if (!f->hunk_count) {
                all++;
                if (!file_reviewed(dv, f)) n++;
            }
            for (u32 h = 0; h < f->hunk_count; h++) {
                all++;
                if (!hunk_reviewed(dv, &f->hunks[h])) n++;
            }
        }
    if (total) *total = all;
    return n;
}

static bool hunk_passes(DiffView *dv, const DHunk *h) {
    if (dv->filter == FILTER_ALL) return true;
    return hunk_reviewed(dv, h) == (dv->filter == FILTER_REVIEWED);
}

static bool file_passes(DiffView *dv, const DFile *f) {
    if (dv->filter == FILTER_ALL) return true;
    if (!f->hunk_count) return (file_reviewed(dv, f) == 1) == (dv->filter == FILTER_REVIEWED);
    for (u32 i = 0; i < f->hunk_count; i++)
        if (hunk_passes(dv, &f->hunks[i])) return true;
    return false;
}

static bool is_collapsed(DiffView *dv, const DFile *f) {
    u32 h = (u32)str_hash(f->path);
    for (usize i = 0; i < dv->collapsed.len; i++)
        if (dv->collapsed.items[i] == h) return true;
    return false;
}

static void toggle_collapsed(DiffView *dv, const DFile *f) {
    u32 h = (u32)str_hash(f->path);
    for (usize i = 0; i < dv->collapsed.len; i++)
        if (dv->collapsed.items[i] == h) {
            array_remove(&dv->collapsed, i);
            code_scroll_reset(dv);
            return;
        }
    array_push(&dv->collapsed, h);
    code_scroll_reset(dv);
}

static bool line_on_side(const DLine *l, u32 line, bool left) {
    return left ? (l->kind != '+' && l->old_no == line) : (l->kind != '-' && l->new_no == line);
}

static bool find_line(const DFile *f, u32 line, bool left, u32 *hunk, u32 *idx) {
    if (!line) return false;
    for (u32 h = 0; h < f->hunk_count; h++)
        for (u32 i = 0; i < f->hunks[h].line_count; i++)
            if (line_on_side(&f->hunks[h].lines[i], line, left)) {
                *hunk = h, *idx = i;
                return true;
            }
    return false;
}

static bool find_quote(const DFile *f, Str quote, bool left, u32 *hunk, u32 *idx) {
    quote = str_trim(quote);
    // The last line of what was commented.
    usize nl = quote.len;
    while (nl > 0 && quote.ptr[nl - 1] != '\n') nl--;
    quote = str_trim(str_sub(quote, nl, quote.len));
    if (quote.len < 3) return false;
    for (u32 h = 0; h < f->hunk_count; h++)
        for (u32 i = 0; i < f->hunks[h].line_count; i++) {
            const DLine *l = &f->hunks[h].lines[i];
            if ((left ? l->kind == '+' : l->kind == '-')) continue;
            if (str_eq(str_trim(l->text), quote)) {
                *hunk = h, *idx = i;
                return true;
            }
        }
    return false;
}

bool diff_has_line(const Diff *d, Str path, u32 line, bool left) {
    for (u32 i = 0; i < d->file_count; i++) {
        if (!str_eq(d->files[i].path, path)) continue;
        u32 h, k;
        return find_line(&d->files[i], line, left, &h, &k);
    }
    return false;
}

bool dv_has_line(DiffView *dv, Str path, u32 line, bool left) {
    return !dv->diff || diff_has_line(dv->diff, path, line, left);
}

bool dv_has_file(DiffView *dv, Str path) {
    for (u32 i = 0; dv->diff && i < dv->diff->file_count; i++)
        if (str_eq(dv->diff->files[i].path, path)) return true;
    return false;
}

bool dv_lines(DiffView *dv, Str path, u32 line, u32 start, bool left, Str *quote) {
    *quote = S("");
    if (!dv->diff || !line) return false;
    for (u32 i = 0; i < dv->diff->file_count; i++) {
        const DFile *f = &dv->diff->files[i];
        if (!str_eq(f->path, path)) continue;
        u32 h, k;
        if (!find_line(f, line, left, &h, &k)) return false;
        ByteBuf out = {0};
        u32 from = start && start < line ? start : line;
        for (h = 0; h < f->hunk_count; h++)
            for (k = 0; k < f->hunks[h].line_count; k++) {
                const DLine *l = &f->hunks[h].lines[k];
                u32 no = left ? l->old_no : l->new_no;
                if ((left ? l->kind == '+' : l->kind == '-') || no < from || no > line) continue;
                if (out.len) array_push(&out, '\n');
                array_append(&out, (const u8 *)l->text.ptr, l->text.len);
            }
        *quote = str_dup(g.frame, (Str){(char *)out.items, out.len});
        array_free(&out);
        return true;
    }
    return false;
}

// What the agent is shown of some rows: each line with its sign and its number.
static Str rows_text(DiffView *dv, u32 a, u32 b) {
    ByteBuf out = {0};
    for (u32 i = a; i <= b && i < dv->rows.len; i++) {
        const struct DiffRow *row = &dv->rows.items[i];
        if (row->kind != ROW_LINE) continue;
        const DLine *l = &dv->diff->files[row->file].hunks[row->hunk].lines[row->line];
        Str s = sfmt("%c %u: %.*s\n", l->kind == '+' || l->kind == '-' ? l->kind : ' ',
                     l->kind == '-' ? l->old_no : l->new_no, STR_ARG(l->text));
        array_append(&out, (const u8 *)s.ptr, s.len);
    }
    Str text = str_dup(g.frame, (Str){(char *)out.items, out.len});
    array_free(&out);
    return text;
}

// Every changed line of a file, hunk after hunk.
static Str file_text(const DFile *f) {
    ByteBuf out = {0};
    for (u32 h = 0; h < f->hunk_count; h++) {
        if (h) array_append(&out, (const u8 *)"...\n", 4);
        for (u32 k = 0; k < f->hunks[h].line_count; k++) {
            const DLine *l = &f->hunks[h].lines[k];
            Str s = sfmt("%c %u: %.*s\n", l->kind == '+' || l->kind == '-' ? l->kind : ' ',
                         l->kind == '-' ? l->old_no : l->new_no, STR_ARG(l->text));
            array_append(&out, (const u8 *)s.ptr, s.len);
        }
    }
    Str text = str_dup(g.frame, (Str){(char *)out.items, out.len});
    array_free(&out);
    return text;
}

#define EXPLAIN "Explain what this does, and why it changed."
#define REVIEW_LINES                                                                               \
    "Review these changes, only the lines given below. Write each comment you would leave as a "   \
    "rev-comment block on the line it is about, and only those that matter: bugs, risks, what "    \
    "is unclear."

// --- the threads of this pass
// --------------------------------------------------------------------------------

typedef struct Pass {
    DiffView *dv;
    Item *item;
    Page *page;
    bool local, range;
    VThread *threads;
    u32 thread_count;
    f32 code_x, num_w, w, x;
} Pass;

static void collect_threads(Pass *ps) {
    DiffView *dv = ps->dv;
    Diff *d = dv->diff;
    u32 cap = 0;
    Item *it = ps->item;
    Drafts *drafts = it ? drafts_of(it) : NULL;
    if (it && it->d) cap += it->d->thread_count;
    if (drafts) cap += (u32)drafts->len;
    if (ps->local) cap += (u32)ps->page->threads.threads.len;
    AgentProposal *proposals = NULL;
    u32 proposal_count = ps->page && !ps->range ? agent_proposals(ps->page, &proposals) : 0;
    cap += proposal_count;
    ps->threads = arena_alloc_n(g.frame, VThread, cap + 1);
    u32 n = 0;
    if (it && it->d)
        for (u32 i = 0; i < it->d->thread_count; i++) {
            const Thread *t = &it->d->threads[i];
            VThread v = {.id = t->id,
                         .src = 0,
                         .path = t->path,
                         .quote = t->quote,
                         .hunk = t->hunk,
                         .line = t->line,
                         .start = t->start_line,
                         .left = t->left,
                         .resolved = t->resolved,
                         .gh = t};
            u32 extra = 0;
            for (usize k = 0; k < g.outbox.len; k++)
                if (g.outbox.items[k]->kind == OUT_REPLY && g.outbox.items[k]->target == t->id)
                    extra++;
            v.comments = arena_alloc_n(g.frame, TComment, t->count + extra + 1);
            for (u32 k = 0; k < t->count; k++)
                v.comments[v.count++] = (TComment){.author = t->comments[k].author,
                                                   .body = t->comments[k].body,
                                                   .time = t->comments[k].time,
                                                   .is_new = t->comments[k].is_new,
                                                   .sending = false,
                                                   .github = true,
                                                   .subject = t->comments[k].subject,
                                                   .react = &t->comments[k].react,
                                                   .id = t->comments[k].id};
            for (usize k = 0; k < g.outbox.len; k++) {
                const OutEntry *e = g.outbox.items[k];
                if (e->kind == OUT_REPLY && e->target == t->id)
                    v.comments[v.count++] =
                        (TComment){.author = CS(e->login[0] ? e->login : g.login),
                                   .body = CS(e->body),
                                   .time = e->created,
                                   .is_new = false,
                                   .sending = true,
                                   .github = true};
            }
            ps->threads[n++] = v;
        }
    for (usize i = 0; drafts && i < drafts->len; i++) {
        Draft *dr = &drafts->items[i];
        VThread v = {.id = dr->id,
                     .src = 1,
                     .path = CS(dr->path),
                     .quote = CS(dr->quote),
                     .line = dr->line,
                     .start = dr->start_line,
                     .left = dr->left,
                     .draft = dr};
        v.comments = arena_alloc_n(g.frame, TComment, 1);
        v.comments[v.count++] = (TComment){.author = CS(g.login),
                                           .body = CS(dr->body),
                                           .time = 0,
                                           .is_new = false,
                                           .sending = false,
                                           .github = true};
        ps->threads[n++] = v;
    }
    if (ps->local) {
        LocalThreads *lt = &ps->page->threads;
        for (usize i = 0; i < lt->threads.len; i++) {
            LocalThread *t = &lt->threads.items[i];
            if (t->resolved) continue; // those are in Discussion > Resolved
            // A comment on a commit stays with the commit.
            if (strcmp(t->commit, ps->range ? ps->page->range_new : "") != 0) continue;
            VThread v = {.id = t->id,
                         .src = 2,
                         .path = CS(t->path),
                         .quote = CS(t->quote),
                         .line = t->line,
                         .start = t->start_line,
                         .left = t->left,
                         .local = t};
            v.comments = arena_alloc_n(g.frame, TComment, t->comments.len + 1);
            for (usize k = 0; k < t->comments.len; k++)
                v.comments[v.count++] = (TComment){.author = CS(t->comments.items[k].author),
                                                   .body = CS(t->comments.items[k].body),
                                                   .time = t->comments.items[k].time,
                                                   .is_new = false,
                                                   .sending = false,
                                                   .github = false};
            ps->threads[n++] = v;
        }
    }
    // What the agent proposes and the person has neither accepted nor dismissed, each with
    // what the two said about it since.
    AgentSaid *said = NULL;
    u32 said_count = proposal_count ? agent_said(ps->page, &said) : 0;
    for (u32 i = 0; i < proposal_count; i++) {
        const AgentProposal *pr = &proposals[i];
        if (pr->state != AP_OPEN || pr->summary || !pr->line || !pr->path.len) continue;
        VThread v = {.id = AGENT_THREAD_ID + pr->id,
                     .src = 3,
                     .path = pr->path,
                     .line = pr->line,
                     .start = pr->start,
                     .left = pr->left};
        v.comments = arena_alloc_n(g.frame, TComment, said_count + 1);
        Str by = pr->edited ? S("Agent, edited by you") : S("Agent");
        v.comments[v.count++] = (TComment){.author = by,
                                           .body = pr->body,
                                           .time = 0,
                                           .is_new = false,
                                           .sending = false,
                                           .github = false};
        for (u32 k = 0; k < said_count; k++)
            if (said[k].id == pr->id)
                v.comments[v.count++] = (TComment){.author = said[k].agent ? S("Agent") : S("you"),
                                                   .body = said[k].text,
                                                   .time = 0,
                                                   .is_new = false,
                                                   .sending = false,
                                                   .github = false};
        ps->threads[n++] = v;
    }
    ps->thread_count = n;
    // Where each goes: under its line, else where its text went, else at the end of its file.
    for (u32 i = 0; i < n; i++) {
        VThread *v = &ps->threads[i];
        for (u32 f = 0; f < d->file_count; f++) {
            const DFile *file = &d->files[f];
            if (!str_eq(file->path, v->path)) continue;
            v->file = f;
            u32 h = 0, k = 0;
            bool exact = find_line(file, v->line, v->left, &h, &k);
            if (exact && v->src == 2 && v->quote.len) {
                // A local diff moves under the comments: the text decides.
                Str q = v->quote;
                usize nl = q.len;
                while (nl > 0 && q.ptr[nl - 1] != '\n') nl--;
                if (!str_eq(str_trim(str_sub(q, nl, q.len)),
                            str_trim(file->hunks[h].lines[k].text))) {
                    u32 h2, k2;
                    if (find_quote(file, v->quote, v->left, &h2, &k2))
                        h = h2, k = k2;
                    else
                        v->code_changed = true;
                }
            }
            if (exact) {
                v->placed = true;
                v->hunk_i = h, v->line_i = k;
            } else if (v->src == 3) {
                // A proposal on a line the diff does not show stays in the panel.
            } else if (v->src == 1) {
                v->stale = v->detached = true;
            } else if (find_quote(file, v->quote, v->left, &h, &k)) {
                v->placed = true;
                v->hunk_i = h, v->line_i = k;
                v->code_changed = v->src == 0;
            } else {
                v->detached = true;
            }
            // In the diff of one commit only what is exactly there shows.
            if (ps->range && v->src == 0 && !exact) v->placed = v->detached = false;
            break;
        }
    }
}

static ThreadView thread_view(Pass *ps, const VThread *v, bool target) {
    return (ThreadView){.id = v->id,
                        .path = v->path,
                        .line = v->line,
                        .resolved = v->resolved,
                        .draft = v->src == 1,
                        .detached = v->detached,
                        .code_changed = v->code_changed,
                        .stale = v->stale,
                        .show_snippet =
                            (v->detached || ps->dv->show_original == v->id) && (v->hunk.len > 0),
                        .target = target,
                        .can_resolve = v->src != 1 && v->src != 3,
                        .local = v->src == 2,
                        .proposal = v->src == 3,
                        .hunk = v->hunk,
                        .comments = v->comments,
                        .count = v->count,
                        .item = v->src == 0 ? ps->item : NULL};
}

// --- rows
// ---------------------------------------------------------------------------------------------------------

static void push_row(DiffView *dv, u8 kind, u32 file, u32 hunk, u32 line, i32 thread, f32 h,
                     f32 *y) {
    struct DiffRow r = {
        .kind = kind, .file = file, .hunk = hunk, .line = line, .thread = thread, .y = *y, .h = h};
    array_push(&dv->rows, r);
    *y += h;
}

static void push_thread(Pass *ps, u32 f, i32 ti, f32 *y) {
    DiffView *dv = ps->dv;
    const VThread *v = &ps->threads[ti];
    ThreadView tv = thread_view(ps, v, false);
    int action;
    measure_begin();
    f32 h = thread_draw(&tv, 0, -1e5f, ps->w - px(76), &action);
    measure_end();
    push_row(dv, ROW_THREAD, f, 0, 0, ti, h + px(4), y);
    if (dv->composing && dv->compose_reply == v->id && v->src != 1)
        push_row(dv, ROW_COMPOSE, f, 0, 0, ti, dv->compose_h, y);
    if (dv->composing && dv->compose_edit == v->id && (v->src == 1 || v->src == 3))
        push_row(dv, ROW_COMPOSE, f, 0, 0, ti, dv->compose_h, y);
}

// The comment being written has no row: its line or its thread is not in what is shown any
// more (the author pushed, a thread was deleted, its file was folded). The field would keep
// the keys with nothing to see, so it is closed; what was typed waits for the next comment.
static void compose_orphan(DiffView *dv) {
    dv->composing = false;
    dv->compose_reply = dv->compose_edit = 0;
    dv->compose_suggest = false;
    dv->compose.preview = false;
    dv->compose_kept = te_str(&dv->compose).len > 0;
    if (g.focus == ui_id("dv-compose", (u64)(usize)dv)) g.focus = 0;
    if (dv->compose_kept)
        ui_toast("The line of your comment is no longer shown. Its text is kept: it comes back "
                 "in the next comment you open here.");
}

static void build_rows(Pass *ps) {
    DiffView *dv = ps->dv;
    Diff *d = dv->diff;
    array_clear(&dv->rows);
    f32 y = 0;
    f32 lh = fm(F_MONO).line_height;
    bool new_compose = dv->composing && !dv->compose_reply && !dv->compose_edit;
    for (u32 f = 0; f < d->file_count; f++) {
        const DFile *file = &d->files[f];
        if (!file_passes(dv, file)) continue;
        push_row(dv, ROW_FILE, f, 0, 0, -1, px(38), &y);
        if (is_collapsed(dv, file)) {
            y += px(8);
            continue;
        }
        if (!file->hunk_count) push_row(dv, ROW_NOTE, f, 0, 0, -1, px(34), &y);
        for (u32 h = 0; h < file->hunk_count; h++) {
            const DHunk *hunk = &file->hunks[h];
            if (!hunk_passes(dv, hunk)) continue;
            push_row(dv, ROW_HUNK, f, h, 0, -1, px(28), &y);
            for (u32 l = 0; l < hunk->line_count; l++) {
                push_row(dv, ROW_LINE, f, h, l, -1, lh, &y);
                for (u32 t = 0; t < ps->thread_count; t++) {
                    const VThread *v = &ps->threads[t];
                    if (v->placed && v->file == f && v->hunk_i == h && v->line_i == l)
                        push_thread(ps, f, (i32)t, &y);
                }
                if (new_compose && dv->compose_file == f &&
                    line_on_side(&hunk->lines[l], dv->compose_line, dv->compose_left))
                    push_row(dv, ROW_COMPOSE, f, h, l, -1, dv->compose_h, &y);
            }
        }
        for (u32 t = 0; t < ps->thread_count; t++) {
            const VThread *v = &ps->threads[t];
            if (v->detached && v->file == f && str_eq(v->path, file->path))
                push_thread(ps, f, (i32)t, &y);
        }
        y += px(14);
    }
    dv->content_h = y + px(80);
    if (dv->composing) {
        bool has_row = false;
        for (usize i = 0; i < dv->rows.len && !has_row; i++)
            has_row = dv->rows.items[i].kind == ROW_COMPOSE;
        if (!has_row) compose_orphan(dv);
    }
}

static i32 row_at(DiffView *dv, f32 content_y) {
    for (usize i = 0; i < dv->rows.len; i++) {
        const struct DiffRow *r = &dv->rows.items[i];
        if (content_y >= r->y && content_y < r->y + r->h) return (i32)i;
    }
    return -1;
}

static bool row_stops(const struct DiffRow *r) {
    return r->kind == ROW_FILE || r->kind == ROW_LINE || r->kind == ROW_THREAD;
}

static void cursor_into_view(DiffView *dv, f32 view_h) {
    if (dv->cursor >= dv->rows.len) return;
    const struct DiffRow *r = &dv->rows.items[dv->cursor];
    f32 margin = px(60);
    if (r->y < dv->scroll + margin) dv->scroll = r->y - margin;
    if (r->y + r->h > dv->scroll + view_h - margin) dv->scroll = r->y + r->h - view_h + margin;
}

// --- actions
// ---------------------------------------------------------------------------------------------------------

static void compose_close(DiffView *dv) {
    dv->composing = false;
    dv->compose_reply = dv->compose_edit = 0;
    dv->compose_suggest = false;
    dv->compose_kept = false;
    te_set(&dv->compose, S(""));
    dv->compose.preview = false;
    g.focus = 0;
}

// Before a comment is opened: the field is emptied, unless it holds the text of a comment
// whose line went away.
static void compose_begin(DiffView *dv) {
    if (dv->compose_kept)
        dv->compose_kept = false;
    else
        compose_close(dv);
}

static void compose_open_line(DiffView *dv, u32 file, const DLine *l, u32 start_no) {
    compose_begin(dv);
    dv->composing = true;
    dv->compose_file = file;
    dv->compose_left = l->kind == '-';
    dv->compose_line = dv->compose_left ? l->old_no : l->new_no;
    dv->compose_start = start_no && start_no < dv->compose_line ? start_no : 0;
    dv->compose_h = px(150);
    ui_focus(ui_id("dv-compose", (u64)(usize)dv));
}

static void compose_open_reply(DiffView *dv, u64 thread) {
    compose_begin(dv);
    dv->composing = true;
    dv->compose_reply = thread;
    dv->compose_h = px(130);
    ui_focus(ui_id("dv-compose", (u64)(usize)dv));
}

// The lines a new comment is about, as text: what a thread is found again by.
static const char *compose_quote(DiffView *dv, const DFile *f) {
    ByteBuf out = {0};
    u32 from = dv->compose_start ? dv->compose_start : dv->compose_line;
    for (u32 h = 0; h < f->hunk_count; h++)
        for (u32 i = 0; i < f->hunks[h].line_count; i++) {
            const DLine *l = &f->hunks[h].lines[i];
            u32 no = dv->compose_left ? l->old_no : l->new_no;
            if ((dv->compose_left ? l->kind == '+' : l->kind == '-') || no < from ||
                no > dv->compose_line)
                continue;
            if (out.len) array_push(&out, '\n');
            array_append(&out, (const u8 *)l->text.ptr, l->text.len);
        }
    array_push(&out, 0);
    const char *s = str_cstr(g.frame, CS((char *)out.items));
    array_free(&out);
    return s;
}

static void compose_submit(Pass *ps) {
    DiffView *dv = ps->dv;
    Str body = str_trim(te_str(&dv->compose));
    if (!body.len) return;
    const char *text = str_cstr(g.frame, body);
    // What could not be saved or queued stays in the composer.
    bool kept = true;
    if (dv->compose_edit > AGENT_THREAD_ID) {
        // The person's own text for the agent's proposal.
        agent_edit(ps->page, (u32)(dv->compose_edit - AGENT_THREAD_ID), body);
    } else if (dv->compose_edit) {
        Drafts *drafts = drafts_of(ps->item);
        for (usize i = 0; i < drafts->len; i++) {
            Draft *dr = &drafts->items[i];
            if (dr->id != dv->compose_edit) continue;
            char *before = dr->body;
            dr->body = strdup(text);
            kept = drafts_save(ps->item);
            if (kept) {
                free(before);
            } else {
                free(dr->body);
                dr->body = before;
                ui_toast("Not saved: the drafts could not be written (%s). What you wrote is "
                         "kept here.",
                         strerror(errno));
            }
            break;
        }
    } else if (dv->compose_reply > AGENT_THREAD_ID) {
        // An answer to a proposal goes to the agent, which may write it again.
        agent_discuss(ps->page, (u32)(dv->compose_reply - AGENT_THREAD_ID), body);
    } else if (dv->compose_reply) {
        if (ps->local) {
            LocalThreads *lt = &ps->page->threads;
            kept = local_threads_begin(lt, ps->page->path);
            if (kept) {
                LocalThread *th = local_thread_find(lt, dv->compose_reply);
                if (th) {
                    local_thread_reply(lt, th, "you", text);
                    th->resolved = false;
                }
                kept = local_threads_commit(lt);
            }
        } else if (ps->item) {
            kept = item_send_reply(ps->item, dv->compose_reply, body);
        }
    } else {
        const DFile *f = &dv->diff->files[dv->compose_file];
        const char *path = str_cstr(g.frame, f->path);
        const char *quote = compose_quote(dv, f);
        if (ps->local) {
            LocalThreads *lt = &ps->page->threads;
            kept = local_threads_begin(lt, ps->page->path);
            if (kept) {
                LocalThread *th =
                    local_thread_add(lt, path, dv->compose_line, dv->compose_start,
                                     dv->compose_left, ps->range ? ps->page->range_new : "", quote);
                local_thread_reply(lt, th, "you", text);
                kept = local_threads_commit(lt);
            }
        } else if (ps->item) {
            // A review comment: a draft until the review is submitted.
            kept = draft_add(ps->item, path, dv->compose_line, dv->compose_start, dv->compose_left,
                             text, quote) != NULL;
            if (!kept)
                ui_toast("Not saved: the drafts could not be written (%s). What you wrote is "
                         "kept here.",
                         strerror(errno));
        }
    }
    if (kept) compose_close(dv);
}

// Takes a change back out of the worktree: the files in the folder become what the diff shows
// as the old side. The index is never written, so what was staged stays staged. Nothing is
// written either when the folder no longer holds what the diff shows: it is read again first,
// and a diff that differs is shown instead.
static void revert_hunk(Pass *ps, const DFile *f, const DHunk *h) {
    DiffView *dv = ps->dv;
    Diff *now = diff_load(&dv->spec);
    if (now->error.len || !diff_same(dv->diff, now)) {
        if (now->error.len) {
            copy_str(dv->error, sizeof dv->error, now->error);
            diff_free(now);
        } else {
            // A load on its way holds an older reading than this one.
            dv->request++;
            dv->loading = false;
            dv->error[0] = 0;
            compose_follow(dv, now);
            diff_free(dv->diff);
            dv->diff = now;
            code_scroll_reset(dv);
        }
        ui_toast("Not reverted: the files changed since this diff was read");
        return;
    }
    Arena *a = arena_new(KB(256));
    Str out, err = S("");
    bool ok;
    const char *path = str_cstr(a, f->path);
    const char *full = str_fmt(a, "%s/%s", dv->spec.dir, path).ptr;
    const char *done = "Reverted";
    if (f->status == 'A' && f->hunk_count == 1) {
        // Reverting all of a new file is removing it from the folder.
        ok = os_remove_file(full);
        if (!ok) err = S("the file could not be removed");
    } else if (f->status == 'D') {
        // A deletion that is staged leaves the file out of the index: once restored it is in
        // the folder, and git still shows it deleted.
        const char *source = str_fmt(a, "--source=%s", now->old_rev).ptr;
        const char *args[] = {"restore", source, "--worktree", "--", path, NULL};
        const char *known[] = {"ls-files", "--error-unmatch", "--", path, NULL};
        if (os_file_info(full).exists) {
            ok = false;
            err = S("the file is in the folder again");
        } else {
            ok = repo_git(a, dv->spec.dir, &out, &err, args);
            Str ignored;
            if (ok && !repo_git(a, dv->spec.dir, &out, &ignored, known))
                done = "Restored in the folder; its deletion is still staged";
        }
    } else {
        char tmp[] = "/tmp/rev-patch-XXXXXX";
        int fd = mkstemp(tmp);
        if (fd >= 0) close(fd);
        Str patch = diff_hunk_patch(a, f, h);
        ok = fd >= 0 && os_write_file(tmp, patch);
        if (ok) {
            const char *args[] = {"apply", "-R", "--whitespace=nowarn", tmp, NULL};
            ok = repo_git(a, dv->spec.dir, &out, &err, args);
        }
        os_remove_file(tmp);
    }
    if (ok)
        ui_toast("%s", done);
    else
        ui_toast("Could not revert: %.*s", (int)MIN(err.len, 160), err.ptr);
    arena_free(a);
    diff_free(now);
    dv_reload(dv);
}

// Reads the file being edited into the field, and remembers what was read.
static bool edit_read(DiffView *dv) {
    Arena *a = arena_new(KB(64));
    Str text;
    bool ok = os_read_file(a, dv->edit_path, &text) && text.len < KB(512) &&
              !memchr(text.ptr, 0, text.len);
    if (ok) {
        te_set(&dv->edit, text);
        dv->edit.cur = dv->edit.anchor = 0;
        dv->edit_hash = str_hash(text);
        dv->edit_len = text.len;
        dv->edit_conflict = false;
        ui_focus(ui_id("dv-edit", (u64)(usize)dv));
    }
    arena_free(a);
    return ok;
}

// Whether the file on disk is still the one that was read: an agent, an editor or git may have
// written it while it was open here.
static bool edit_disk_unchanged(DiffView *dv) {
    Arena *a = arena_new(KB(64));
    Str text;
    bool same = os_read_file(a, dv->edit_path, &text) && text.len == dv->edit_len &&
                str_hash(text) == dv->edit_hash;
    arena_free(a);
    return same;
}

static void edit_open(DiffView *dv, const DFile *f) {
    snprintf(dv->edit_path, sizeof dv->edit_path, "%s/%.*s", dv->spec.dir, STR_ARG(f->path));
    // A link is not followed: its target may be outside the repository, and Save would put a
    // file where the link was.
    struct stat st;
    bool regular = lstat(dv->edit_path, &st) == 0 && S_ISREG(st.st_mode);
    if (regular && edit_read(dv)) {
        dv->editing = true;
        dv->edit_scroll = 0;
    } else
        ui_toast("This file cannot be edited here");
}

static void edit_close(DiffView *dv) {
    dv->editing = dv->edit_conflict = false;
    g.focus = 0;
}

static void edit_write(DiffView *dv) {
    if (!os_write_file(dv->edit_path, te_str(&dv->edit))) {
        ui_toast("Could not write the file");
        return;
    }
    ui_toast("Saved");
    edit_close(dv);
    dv_reload(dv);
}

static void open_file_at(Pass *ps, const DFile *f, u32 line, bool new_tab) {
    Page *p = ps->page;
    if (ps->local) {
        Page *np = page_new(PG_LOCAL);
        memcpy(np->path, p->path, sizeof np->path);
        np->section = LS_FILES;
        copy_str(np->goto_path, sizeof np->goto_path, f->path);
        np->goto_line = line;
        nav_to(np, new_tab);
    } else if (ps->item) {
        Page *np = page_new(PG_REPO);
        memcpy(np->owner, ps->item->owner, sizeof np->owner);
        memcpy(np->repo, ps->item->repo, sizeof np->repo);
        np->section = RS_FILES;
        snprintf(np->range_new, sizeof np->range_new, "%s", ps->dv->spec.new_rev);
        copy_str(np->goto_path, sizeof np->goto_path, f->path);
        np->goto_line = line;
        nav_to(np, new_tab);
    }
}

// --- drawing
// ----------------------------------------------------------------------------------------------------------

Color syn_color(u8 s) {
    switch (s) {
    case SYN_KEYWORD:
        return T.syn_keyword;
    case SYN_STRING:
        return T.syn_string;
    case SYN_COMMENT:
        return T.syn_comment;
    case SYN_NUMBER:
        return T.syn_number;
    case SYN_TYPE:
        return T.syn_type;
    case SYN_FUNC:
        return T.syn_func;
    default:
        return T.text;
    }
}

// A line is shown up to this many bytes. Every line in sight is colored and measured whole at
// each pass, so the cut bounds what a page of minified code costs: about 3 ms more a frame
// for forty lines this long, measured on the optimised build.
#define CODE_MAX_BYTES 10000

f32 code_draw(Str path, Str text, const DiffSpan *spans, u32 span_count, Color mark, f32 x, f32 y) {
    if (!g.painting) return x;
    if (text.len > CODE_MAX_BYTES) {
        // Never in the middle of a character.
        usize cut = CODE_MAX_BYTES;
        while (cut > 0 && ((u8)text.ptr[cut] & 0xc0) == 0x80) cut--;
        text = str_sub(text, 0, cut);
    }
    u8 *syn = arena_push(g.frame, text.len + 1, 1);
    syntax_line(path, text, syn);
    // Tabs become four blanks; the styles follow.
    usize cap = text.len * 4 + 1;
    char *buf = arena_push(g.frame, cap, 1);
    u8 *style = arena_push(g.frame, cap, 1);
    u8 *marked = arena_push_zero(g.frame, cap, 1);
    usize n = 0;
    for (usize i = 0; i < text.len; i++) {
        bool m = false;
        for (u32 s = 0; s < span_count; s++)
            if (i >= spans[s].start && i < spans[s].end) m = true;
        u32 reps = text.ptr[i] == '\t' ? 4 : 1;
        for (u32 k = 0; k < reps; k++) {
            buf[n] = text.ptr[i] == '\t' ? ' ' : text.ptr[i];
            style[n] = syn[i];
            marked[n] = m;
            n++;
        }
    }
    f32 lh = fm(F_MONO).line_height;
    usize i = 0;
    while (i < n) {
        usize e = i + 1;
        while (e < n && (style[e] == style[i] && marked[e] == marked[i])) e++;
        // Never cut a character in two.
        while (e < n && ((u8)buf[e] & 0xc0) == 0x80) e++;
        Str run = {buf + i, e - i};
        f32 w = text_w(F_MONO, run);
        // A long line is mostly out of sight: only what shows is drawn.
        if (clip_visible_x(x, w)) {
            if (marked[i]) draw_box((RectF){x, y + px(1), w, lh - px(2)}, mark, px(2), 0, mark);
            draw_text(F_MONO, run, x, y, syn_color(style[i]));
        }
        x += w;
        i = e;
    }
    return x;
}

static void file_header(Pass *ps, u32 f, f32 x, f32 y, f32 w, bool target) {
    DiffView *dv = ps->dv;
    const DFile *file = &dv->diff->files[f];
    RectF r = {x, y, w, px(34)};
    draw_box(r, T.panel, px(8), px(1), target ? T.accent : T.border);
    bool folded = is_collapsed(dv, file);
    draw_icon(folded ? IC_CHEV_RIGHT : IC_CHEV_DOWN, r.x + px(10), r.y + px(10), px(14), T.dim);
    Color pc = file->status == 'A' ? T.green : file->status == 'D' ? T.red : T.text;
    // The Reviewed box, on the right.
    int state = file_reviewed(dv, file);
    f32 rx = r.x + r.w - px(104);
    RectF box = {rx - px(6), r.y + px(4), px(104), px(26)};
    bool box_hover = ui_hover(box);
    if (box_hover) draw_box(box, T.hover, px(6), 0, T.hover);
    bool toggle = ui_checkbox(rx, r.y + px(9), state);
    draw_text(F_SMALL, S("Reviewed"), rx + px(22), r.y + px(10), state == 1 ? T.text : T.dim);
    if (target) ui_hint(rx - ui_hint_w('r', MOD_SHIFT) - px(8), r.y + px(8), 'r', MOD_SHIFT);
    if (!toggle && ui_click(box)) toggle = true;
    const char *counts = fmt("+%u", file->added);
    f32 cx = rx - px(110);
    f32 ax = draw_text(F_SMALL, CS(counts), cx, r.y + px(10), T.green);
    draw_text(F_SMALL, CS(fmt("\xe2\x88\x92%u", file->removed)), ax + px(6), r.y + px(10), T.red);
    const char *name = file->from.len && !str_eq(file->from, file->path)
                           ? fmt("%.*s \xe2\x86\x92 %.*s", STR_ARG(file->from), STR_ARG(file->path))
                           : str_cstr(g.frame, file->path);
    f32 tx = r.x + px(32);
    draw_text(F_MONO, text_fit(F_MONO, CS(name), cx - tx - px(16)), tx, r.y + px(7), pc);
    if (toggle) {
        file_set_reviewed(dv, file, state != 1);
        return;
    }
    if (ui_click(r)) toggle_collapsed(dv, file);
}

static void line_draw(Pass *ps, const struct DiffRow *row, f32 y, bool target, bool selected) {
    DiffView *dv = ps->dv;
    DFile *file = &dv->diff->files[row->file];
    DHunk *hunk = &file->hunks[row->hunk];
    DLine *l = &hunk->lines[row->line];
    if (!g.painting) return;
    if (!l->words_done && l->kind != ' ') diff_hunk_words(dv->diff, hunk);
    f32 lh = row->h;
    RectF r = {ps->x, y, ps->w, lh};
    if (l->kind == '+') draw_rect(r, T.add_bg);
    if (l->kind == '-') draw_rect(r, T.del_bg);
    if (selected) draw_rect(r, color_alpha(T.accent, 0.22f));
    if (target) {
        draw_rect((RectF){r.x, r.y, px(3), lh}, T.accent);
        draw_rect(r, color_alpha(T.accent, 0.08f));
    }
    // Where the followed agent reads: a tint that fades, and a bar in the gutter.
    f32 tint = 0;
    const char *badge = "";
    bool marked =
        l->new_no && ps->page && agent_mark(ps->page, file->path, l->new_no, &tint, &badge);
    if (marked) {
        draw_rect(r, color_alpha(T.purple, 0.22f * tint));
        draw_rect((RectF){r.x - px(6), r.y, px(3), lh}, color_alpha(T.purple, 0.4f + 0.6f * tint));
    }
    f32 nx = ps->x + px(8);
    if (l->old_no) {
        const char *no = fmt("%u", l->old_no);
        draw_text(F_MONO, CS(no), nx + ps->num_w - text_w(F_MONO, CS(no)), y, T.faint);
    }
    if (l->new_no) {
        const char *no = fmt("%u", l->new_no);
        draw_text(F_MONO, CS(no), nx + 2 * ps->num_w + px(8) - text_w(F_MONO, CS(no)), y, T.faint);
    }
    char sign[2] = {l->kind == ' ' ? 0 : l->kind, 0};
    if (sign[0])
        draw_text(F_MONO, CS(sign), ps->code_x - px(14), y, l->kind == '+' ? T.green : T.red);
    // The code stays inside the card, to the right of the numbers, however far it is moved.
    f32 code_x = ps->code_x - dv->scroll_x;
    clip_push((RectF){ps->code_x, y, r.x + r.w - ps->code_x, lh});
    f32 end = code_draw(file->path, l->text, l->spans, l->span_count,
                        l->kind == '+' ? T.add_word : T.del_word, code_x, y);
    // Said where it is, or a change of the last line break alone would show two equal lines.
    if (l->no_eol)
        end = draw_text(F_SMALL, S("No line break at the end"), end + px(12), y, T.faint);
    if (marked && badge[0]) agent_badge(badge, end, y, lh, r.x + r.w - px(6));
    clip_pop();
    // How far the code can be moved is what was drawn, so the two cannot disagree.
    dv->code_w = MAX(dv->code_w, end - code_x);
}

static f32 tree_view(Pass *ps, RectF r) {
    DiffView *dv = ps->dv;
    Diff *d = dv->diff;
    draw_rect((RectF){r.x + r.w - 1, r.y, MAX(1, px(1)), r.h}, T.border);
    clip_push(r);
    f32 row = px(26);
    // The files that pass the filter, with their folders above them.
    u32 visible = 0;
    f32 y = r.y + px(8) - dv->tree_scroll;
    f32 top = y;
    Str prev = S("");
    i32 jump = -1;
    if (dv->tree_focus) {
        u32 count = 0;
        for (u32 f = 0; f < d->file_count; f++)
            if (file_passes(dv, &d->files[f])) count++;
        if (dv->tree_cursor >= count) dv->tree_cursor = count ? count - 1 : 0;
        if (ui_key('j', 0) || ui_key(KEY_DOWN, 0))
            dv->tree_cursor = MIN(dv->tree_cursor + 1, count ? count - 1 : 0);
        if (ui_key('k', 0) || ui_key(KEY_UP, 0))
            dv->tree_cursor = dv->tree_cursor ? dv->tree_cursor - 1 : 0;
    }
    bool enter = dv->tree_focus && ui_key(KEY_ENTER, 0);
    for (u32 f = 0; f < d->file_count; f++) {
        const DFile *file = &d->files[f];
        if (!file_passes(dv, file)) continue;
        Str path = file->path;
        // Folders that differ from the previous file's.
        usize common = 0, last_slash = 0;
        for (usize i = 0; i < path.len && i < prev.len && path.ptr[i] == prev.ptr[i]; i++)
            if (path.ptr[i] == '/') common = i + 1;
        u32 depth = 0;
        for (usize i = 0; i < common; i++)
            if (path.ptr[i] == '/') depth++;
        for (usize i = common; i < path.len; i++) {
            if (path.ptr[i] != '/') continue;
            usize start = i;
            while (start > 0 && path.ptr[start - 1] != '/') start--;
            if (clip_visible(y, row)) {
                draw_icon(IC_FOLDER, r.x + px(10) + (f32)depth * px(14), y + px(5), px(14),
                          T.faint);
                draw_text(
                    F_UI,
                    text_fit(F_UI, str_sub(path, start, i), r.w - px(40) - (f32)depth * px(14)),
                    r.x + px(30) + (f32)depth * px(14), y + px(4), T.dim);
            }
            y += row;
            depth++;
            last_slash = i + 1;
        }
        if (!last_slash)
            for (usize i = 0; i < path.len; i++)
                if (path.ptr[i] == '/') last_slash = i + 1;
        RectF rr = {r.x + px(4), y, r.w - px(9), row - px(2)};
        bool cur = dv->tree_focus && visible == dv->tree_cursor;
        if (clip_visible(y, row)) {
            if (cur)
                draw_box(rr, T.sel, px(6), px(1), T.accent);
            else if (ui_hover(rr))
                draw_box(rr, T.hover, px(6), 0, T.hover);
            f32 ix = r.x + px(10) + (f32)depth * px(14);
            Color sc = file->status == 'A' ? T.green : file->status == 'D' ? T.red : T.yellow;
            char st[2] = {file->status == 'R' ? 'R' : file->status, 0};
            draw_text_bold(F_SMALL, CS(st), ix + px(2), y + px(5), sc);
            int state = file_reviewed(dv, file);
            f32 right = rr.x + rr.w - px(8);
            if (state == 1) {
                right -= px(14);
                draw_icon(IC_CHECK, right, y + px(6), px(13), T.green);
            } else if (state == 2) {
                right -= px(14);
                draw_box((RectF){right + px(3), y + px(10), px(7), px(7)}, T.yellow, px(3.5f), 0,
                         T.yellow);
            }
            draw_text(F_UI,
                      text_fit(F_UI, str_sub(path, last_slash, path.len), right - ix - px(24)),
                      ix + px(20), y + px(4), state == 1 ? T.dim : T.text);
        }
        if (ui_click(rr) || (cur && enter)) {
            jump = (i32)f;
            dv->tree_cursor = visible;
        }
        if (cur && g.painting) {
            f32 cy = y - top;
            if (cy < dv->tree_scroll) dv->tree_scroll = cy;
            if (cy + row > dv->tree_scroll + r.h - px(16))
                dv->tree_scroll = cy + row - r.h + px(16);
        }
        y += row;
        visible++;
        prev = path;
    }
    f32 content = y - top + px(30);
    ui_scroll(r, content, &dv->tree_scroll);
    ui_scrollbar(r, content, dv->tree_scroll);
    clip_pop();
    if (jump >= 0) {
        for (usize i = 0; i < dv->rows.len; i++)
            if (dv->rows.items[i].kind == ROW_FILE && dv->rows.items[i].file == (u32)jump) {
                dv->scroll = dv->rows.items[i].y;
                dv->scroll_x = 0;
                dv->cursor = (u32)i;
                dv->use_hover = false;
            }
        if (enter) dv->tree_focus = false;
    }
    return content;
}

static void edit_view(Pass *ps, RectF r) {
    DiffView *dv = ps->dv;
    u64 id = ui_id("dv-edit", (u64)(usize)dv);
    f32 head = px(44);
    draw_rect((RectF){r.x, r.y, r.w, head}, T.panel);
    draw_icon(IC_PENCIL, r.x + px(16), r.y + px(13), px(16), T.dim);
    const char *rel = dv->edit_path + strlen(dv->spec.dir) + 1;
    f32 bx = r.x + r.w - ui_button_w("Discard", KEY_ESCAPE, 0) - ui_button_w("Save", 's', MOD_CMD) -
             px(30);
    draw_text(F_MONO, text_fit(F_MONO, CS(rel), bx - r.x - px(60)), r.x + px(42), r.y + px(11),
              T.text);
    if (dv->edit_conflict) {
        // The file is not what was opened: nothing is written until the person says which of
        // the two texts stays. The field gives up the keys, so that the buttons hear theirs.
        RectF nr = {r.x, r.y + head, r.w, px(44)};
        head += nr.h;
        draw_rect(nr, color_alpha(T.red, 0.14f));
        f32 nx = nr.x + nr.w - px(8) - ui_button_w("Reload from disk", 'r', 0) -
                 ui_button_w("Overwrite", 'o', 0) - ui_button_w("Cancel", KEY_ESCAPE, 0) - px(24);
        Str msg = S("This file changed on disk after it was opened here. Not saved.");
        draw_text(F_UI, text_fit(F_UI, msg, nx - nr.x - px(32)), nr.x + px(16), nr.y + px(12),
                  T.text);
        bool reload = ui_button(&nx, nr.y + px(7), "Reload from disk", 'r', 0, BTN_PLAIN);
        bool overwrite = ui_button(&nx, nr.y + px(7), "Overwrite", 'o', 0, BTN_DANGER);
        bool cancel = ui_button(&nx, nr.y + px(7), "Cancel", KEY_ESCAPE, 0, BTN_GHOST);
        if (reload) {
            if (!edit_read(dv)) ui_toast("The file can no longer be read here");
            return;
        }
        if (overwrite) {
            edit_write(dv);
            return;
        }
        if (cancel) {
            dv->edit_conflict = false;
            ui_focus(id);
            return;
        }
    } else {
        bool save = ui_button(&bx, r.y + px(9), "Save", 's', MOD_CMD, BTN_PRIMARY);
        bool discard = ui_button(&bx, r.y + px(9), "Discard", 0, 0, BTN_PLAIN);
        if (g.focus != id && ui_key_any_focus(KEY_ESCAPE, 0)) discard = true;
        if (save) {
            if (edit_disk_unchanged(dv)) {
                edit_write(dv);
            } else {
                dv->edit_conflict = true;
                g.focus = 0;
            }
            return;
        }
        if (discard) {
            edit_close(dv);
            return;
        }
    }
    RectF body = {r.x, r.y + head, r.w, r.h - head};
    clip_push(body);
    f32 h;
    ui_scroll(body, dv->edit_h, &dv->edit_scroll);
    te_area(&dv->edit, id, body.x + px(12), body.y + px(10) - dv->edit_scroll, body.w - px(24), 10,
            NULL, &h, true);
    dv->edit_h = h + px(60);
    ui_scrollbar(body, dv->edit_h, dv->edit_scroll);
    clip_pop();
}

static void filter_set(DiffView *dv, u8 filter) {
    dv->filter = filter;
    dv->scroll = 0;
    code_scroll_reset(dv);
}

void dv_view(DiffView *dv, RectF r, Item *item, Page *page) {
    Pass ps = {.dv = dv, .item = item, .page = page};
    ps.local = page && page->kind == PG_LOCAL;
    ps.range = page && page->range_new[0] != 0;
    bool worktree = !dv->spec.new_rev[0];
    Diff *d = dv->diff;
    if (!d) {
        draw_text(F_UI, dv->error[0] ? CS(dv->error) : S("Reading the changes\xe2\x80\xa6"),
                  r.x + px(24), r.y + px(24), dv->error[0] ? T.red : T.dim);
        return;
    }
    if (dv->editing) {
        edit_view(&ps, r);
        return;
    }
    // A reload that failed leaves the diff read before it. It is said, and nothing is written
    // on the word of a diff that may no longer be true.
    bool stale = dv->error[0] != 0;
    if (stale) {
        RectF nr = {r.x, r.y, r.w, px(34)};
        Str why = CS(dv->error);
        why = str_trim(str_sub(why, 0, MIN(why.len, str_find_char(why, '\n'))));
        const char *msg = fmt("These changes could not be read again and may be out of date: "
                              "%.*s",
                              STR_ARG(why));
        draw_rect(nr, color_alpha(T.red, 0.14f));
        draw_text(F_UI, text_fit(F_UI, CS(msg), nr.w - px(32)), nr.x + px(16), nr.y + px(8), T.red);
        r.y += nr.h;
        r.h -= nr.h;
    }

    // The bar: what is shown, and how far the review is.
    f32 bar_h = px(42);
    RectF bar = {r.x, r.y, r.w, bar_h};
    u32 total, left_n = dv_unreviewed(dv, &total);
    f32 tx = bar.x + px(14), ty = bar.y + px(7);
    if (ui_tab(&tx, ty, "Unreviewed", dv->filter == FILTER_UNREVIEWED, '1', 0, (int)left_n))
        filter_set(dv, FILTER_UNREVIEWED);
    if (ui_tab(&tx, ty, "Reviewed", dv->filter == FILTER_REVIEWED, '2', 0, (int)(total - left_n)))
        filter_set(dv, FILTER_REVIEWED);
    if (ui_tab(&tx, ty, "All", dv->filter == FILTER_ALL, '3', 0, (int)total))
        filter_set(dv, FILTER_ALL);
    {
        f32 rx = bar.x + bar.w - px(16);
        const char *lbl = dv->spec.full ? "Hide unchanged lines" : "Show unchanged lines";
        rx -= ui_button_w(lbl, 'e', 0);
        f32 t = rx;
        if (ui_button(&t, bar.y + px(8), lbl, 'e', 0, BTN_GHOST)) {
            dv->spec.full = !dv->spec.full;
            dv_reload(dv);
        }
        const char *stat = fmt("%u file%s", d->file_count, d->file_count == 1 ? "" : "s");
        f32 sw = text_w(F_SMALL, CS(stat)) + text_w(F_SMALL, CS(fmt("+%u", d->added))) +
                 text_w(F_SMALL, CS(fmt("\xe2\x88\x92%u", d->removed))) + px(30);
        rx -= sw;
        if (rx > tx + px(20)) {
            f32 sx = draw_text(F_SMALL, CS(stat), rx, bar.y + px(14), T.dim);
            sx = draw_text(F_SMALL, CS(fmt("+%u", d->added)), sx + px(8), bar.y + px(14), T.green);
            draw_text(F_SMALL, CS(fmt("\xe2\x88\x92%u", d->removed)), sx + px(6), bar.y + px(14),
                      T.red);
        }
        if (dv->loading && rx - px(90) > tx)
            draw_text(F_SMALL, S("Updating\xe2\x80\xa6"), rx - px(80), bar.y + px(14), T.faint);
    }
    draw_rect((RectF){r.x, r.y + bar_h, r.w, MAX(1, px(1))}, T.border);
    RectF body = {r.x, r.y + bar_h + 1, r.w, r.h - bar_h - 1};

    bool tree = body.w > px(820);
    f32 tree_w = tree ? px(270) : 0;
    RectF tr = {body.x, body.y, tree_w, body.h};
    RectF view = {body.x + tree_w, body.y, body.w - tree_w, body.h};
    ps.x = view.x + px(16);
    ps.w = view.w - px(32);
    ps.num_w = text_w(F_MONO, S("00000"));
    ps.code_x = ps.x + px(8) + 2 * ps.num_w + px(30);

    collect_threads(&ps);
    build_rows(&ps);
    if (dv->cursor >= dv->rows.len) dv->cursor = dv->rows.len ? (u32)dv->rows.len - 1 : 0;

    // A place asked for from elsewhere: a thread of the discussion.
    if (dv->pending_path[0] && !dv->loading) {
        // The line when the diff shows it, else the file's header.
        i32 header = -1;
        bool found = false;
        for (usize i = 0; i < dv->rows.len; i++) {
            const struct DiffRow *row = &dv->rows.items[i];
            const DFile *file = &d->files[row->file];
            if (!str_eq(file->path, CS(dv->pending_path))) continue;
            bool hit = row->kind == ROW_FILE && !dv->pending_line;
            if (row->kind == ROW_LINE) {
                const DLine *l = &file->hunks[row->hunk].lines[row->line];
                hit = dv->pending_line && (l->new_no == dv->pending_line ||
                                           (l->kind == '-' && l->old_no == dv->pending_line));
            }
            if (row->kind == ROW_FILE && header < 0) header = (i32)i;
            if (hit) {
                dv->cursor = (u32)i;
                dv->scroll = MAX(0, row->y - px(120));
                found = true;
                break;
            }
        }
        if (!found && header >= 0) {
            dv->cursor = (u32)header;
            dv->scroll = dv->rows.items[header].y;
        }
        dv->use_hover = false;
        dv->pending_path[0] = 0;
    }

    if (g.ev.kind == EV_MOUSE_MOVE) dv->use_hover = true;
    if (tree && ui_key('w', 0)) dv->tree_focus = !dv->tree_focus;
    if (!tree) dv->tree_focus = false;
    if (tree) tree_view(&ps, tr);

    // The target of the contextual keys: under the pointer, else at the cursor.
    i32 hover = -1;
    if (rect_contains(view, g.mx, g.my)) hover = row_at(dv, g.my - view.y + dv->scroll);
    i32 target = dv->use_hover && hover >= 0 ? hover : (dv->rows.len ? (i32)dv->cursor : -1);
    if (dv->tree_focus && !(dv->use_hover && hover >= 0)) target = -1;
    const struct DiffRow *trow = target >= 0 ? &dv->rows.items[target] : NULL;

    u64 compose_id = ui_id("dv-compose", (u64)(usize)dv);
    if (dv->composing && g.focus != compose_id && ui_key_any_focus(KEY_ESCAPE, 0))
        compose_close(dv);
    if (dv->reposition && ui_key_any_focus(KEY_ESCAPE, 0)) dv->reposition = 0;

    // Moving.
    if (!dv->tree_focus && dv->rows.len) {
        int step = 0;
        if (ui_key('j', 0) || ui_key(KEY_DOWN, 0)) step = 1;
        if (ui_key('k', 0) || ui_key(KEY_UP, 0)) step = -1;
        if (step) {
            i32 c = (i32)dv->cursor + step;
            while (c >= 0 && c < (i32)dv->rows.len && !row_stops(&dv->rows.items[c])) c += step;
            if (c >= 0 && c < (i32)dv->rows.len) dv->cursor = (u32)c;
            dv->use_hover = false;
            cursor_into_view(dv, view.h);
        }
        f32 jump_to = -1;
        if (ui_key('k', MOD_CTRL)) jump_to = dv->scroll + px(70);
        if (ui_key('m', MOD_CTRL)) jump_to = dv->scroll + view.h / 2;
        if (ui_key('j', MOD_CTRL)) jump_to = dv->scroll + view.h - px(70);
        if (ui_key('d', MOD_CTRL)) {
            dv->scroll += view.h / 2;
            jump_to = dv->rows.items[dv->cursor].y + view.h / 2;
        }
        if (ui_key('u', MOD_CTRL)) {
            dv->scroll -= view.h / 2;
            jump_to = MAX(0, dv->rows.items[dv->cursor].y - view.h / 2);
        }
        if (jump_to >= 0) {
            i32 at = row_at(dv, MIN(jump_to, dv->content_h - px(90)));
            while (at >= 0 && at < (i32)dv->rows.len && !row_stops(&dv->rows.items[at])) at++;
            if (at >= 0 && at < (i32)dv->rows.len) dv->cursor = (u32)at;
            dv->use_hover = false;
        }
        bool next = ui_key('n', 0), prev = !next && ui_key('p', 0);
        if (next || prev) {
            i32 c = (i32)dv->cursor + (next ? 1 : -1);
            while (c >= 0 && c < (i32)dv->rows.len && dv->rows.items[c].kind != ROW_THREAD)
                c += next ? 1 : -1;
            if (c >= 0 && c < (i32)dv->rows.len) {
                dv->cursor = (u32)c;
                dv->use_hover = false;
                cursor_into_view(dv, view.h);
            } else {
                ui_toast("No more comments that way");
            }
        }
    }

    // Acting on the target.
    if (trow) {
        const DFile *file = &d->files[trow->file];
        if (ui_key('r', MOD_SHIFT)) {
            bool on = file_reviewed(dv, file) != 1;
            file_set_reviewed(dv, file, on);
            // On to the next file still to review.
            if (on && !dv->use_hover)
                for (usize i = dv->cursor + 1; i < dv->rows.len; i++)
                    if (dv->rows.items[i].kind == ROW_FILE &&
                        dv->rows.items[i].file != trow->file) {
                        dv->cursor = (u32)i;
                        break;
                    }
            return;
        }
        if (trow->kind == ROW_FILE && !dv->use_hover && ui_key(KEY_ENTER, 0))
            toggle_collapsed(dv, file);
        // The agent is asked about the file, or the hunk, under the target.
        if (page && (trow->kind == ROW_FILE || trow->kind == ROW_HUNK)) {
            bool explain = ui_key('x', MOD_SHIFT), ask = !explain && ui_key('q', MOD_SHIFT);
            if (explain || ask) {
                const char *label = str_cstr(g.frame, file->path);
                Str text = file_text(file);
                if (trow->kind == ROW_HUNK) {
                    u32 last = (u32)target;
                    while (last + 1 < dv->rows.len && dv->rows.items[last + 1].kind != ROW_HUNK &&
                           dv->rows.items[last + 1].kind != ROW_FILE)
                        last++;
                    text = rows_text(dv, (u32)target, last);
                    const DHunk *hk = &file->hunks[trow->hunk];
                    if (hk->line_count)
                        label =
                            fmt("%s:%u", label,
                                hk->lines[0].new_no ? hk->lines[0].new_no : hk->lines[0].old_no);
                }
                agent_ask(page, label, text, explain ? EXPLAIN : NULL);
                return;
            }
        }
        if (trow->kind == ROW_LINE) {
            const DLine *l = &file->hunks[trow->hunk].lines[trow->line];
            if (g.ev.kind == EV_KEY_DOWN && !g.ev_used && !g.focus && g.ev.key == 'c' &&
                g.ev.mods == MOD_SHIFT && !g.ev.repeat) {
                // Held: lines are selected with the pointer until it is released.
                dv->selecting = true;
                dv->select_for = 0;
                dv->select_row = (u32)target;
                ui_use();
            }
            // The same with Shift X and Shift Q: the lines go to the agent.
            if (page && g.ev.kind == EV_KEY_DOWN && !g.ev_used && !g.focus &&
                (g.ev.key == 'x' || g.ev.key == 'q') && g.ev.mods == MOD_SHIFT && !g.ev.repeat) {
                dv->selecting = true;
                dv->select_for = g.ev.key == 'x' ? 1 : 2;
                dv->select_row = (u32)target;
                ui_use();
            }
            if (ui_key('e', MOD_SHIFT)) {
                if (ps.local && worktree) {
                    if (stale)
                        ui_toast("Not opened: the changes could not be read again");
                    else
                        edit_open(dv, file);
                    return;
                } else if (item && l->kind != '-') {
                    compose_open_line(dv, trow->file, l, 0);
                    te_set(&dv->compose, sfmt("```suggestion\n%.*s\n```", STR_ARG(l->text)));
                    dv->compose_suggest = true;
                    dv->compose_h = px(190);
                }
            }
        }
        if (trow->kind == ROW_THREAD && trow->thread >= 0) {
            const VThread *v = &ps.threads[trow->thread];
            if (!dv->use_hover && v->src != 1) {
                // With the pointer elsewhere the thread's own buttons do not hear the keys.
                if (ui_key('c', MOD_SHIFT)) compose_open_reply(dv, v->id);
            }
        }
    }
    // The selection ends where it is released: the key that was held, or the button.
    u32 held = dv->select_for == 1 ? 'x' : dv->select_for == 2 ? 'q' : 'c';
    bool released = dv->select_drag ? g.ev.kind == EV_MOUSE_UP && g.ev.button == 1
                                    : g.ev.kind == EV_KEY_UP &&
                                          (g.ev.key == held || g.ev.key_char == held - 32);
    if (dv->selecting && released) {
        bool drag = dv->select_drag;
        dv->selecting = dv->select_drag = false;
        u32 a = dv->select_row, b = dv->use_hover && hover >= 0 ? (u32)hover : dv->select_row;
        if (a < dv->rows.len && b < dv->rows.len) {
            const struct DiffRow *ra = &dv->rows.items[a], *rb = &dv->rows.items[b];
            // The button released off the lines of the file comments on the line it was
            // pressed on.
            if (drag && (rb->kind != ROW_LINE || rb->file != ra->file)) b = a, rb = ra;
            if (a > b) {
                u32 t = a;
                a = b, b = t;
                ra = &dv->rows.items[a], rb = &dv->rows.items[b];
            }
            if (ra->kind == ROW_LINE && rb->kind == ROW_LINE && ra->file == rb->file) {
                const DFile *file = &d->files[rb->file];
                const DLine *la = &file->hunks[ra->hunk].lines[ra->line];
                const DLine *lb = &file->hunks[rb->hunk].lines[rb->line];
                u32 start = lb->kind == '-' ? la->old_no : la->new_no;
                if (!drag && dv->select_for && page) {
                    u32 first = la->kind == '-' ? la->old_no : la->new_no;
                    u32 last = lb->kind == '-' ? lb->old_no : lb->new_no;
                    const char *label = a == b
                                            ? fmt("%.*s:%u", STR_ARG(file->path), last)
                                            : fmt("%.*s:%u-%u", STR_ARG(file->path), first, last);
                    agent_ask(page, label, rows_text(dv, a, b),
                              dv->select_for == 1 ? EXPLAIN : NULL);
                    dv->select_for = 0;
                    return;
                }
                // GitHub takes a comment on several lines only when they are of one hunk.
                if (item && !ps.local && ra->hunk != rb->hunk)
                    ui_toast("A comment stays inside one hunk: select lines of the same hunk");
                else
                    compose_open_line(dv, rb->file, lb, a == b ? 0 : start);
            }
        }
    }

    // As wide as the widest line, with room after its end.
    RectF code = {ps.code_x, view.y, ps.x + ps.w - ps.code_x, view.h};
    f32 content_w = dv->code_w + px(24);
    if (!dv->tree_focus) {
        if (ui_key('h', 0) || ui_key(KEY_LEFT, 0)) dv->scroll_x -= px(120);
        if (ui_key('l', 0) || ui_key(KEY_RIGHT, 0)) dv->scroll_x += px(120);
    }
    ui_scroll_x(code, content_w, &dv->scroll_x);
    ui_scroll(view, dv->content_h, &dv->scroll);
    clip_push(view);
    // Files left out were not read by anyone: with them, the review is never said to be done.
    Str left_out = S("");
    if (d->untracked_left_out)
        left_out = CS(fmt("%u more untracked file%s not shown", d->untracked_left_out,
                          d->untracked_left_out == 1 ? " is" : "s are"));
    if (!dv->rows.len) {
        f32 cy = view.y + view.h * 0.3f;
        bool all = dv->filter == FILTER_UNREVIEWED && total > 0;
        bool done = all && !left_out.len;
        Str msg = done                            ? S("All changes reviewed")
                  : all                           ? left_out
                  : dv->filter == FILTER_REVIEWED ? S("Nothing reviewed yet")
                                                  : S("No changes");
        if (done) draw_icon(IC_CHECK, view.x + view.w / 2 - px(16), cy, px(32), T.green);
        draw_text_bold(F_BIG, msg, view.x + (view.w - text_w(F_BIG, msg)) / 2, cy + px(44), T.text);
        if (dv->filter == FILTER_REVIEWED) {
            Str sub = S("Shift R marks the file under the pointer as reviewed.");
            draw_text(F_UI, sub, view.x + (view.w - text_w(F_UI, sub)) / 2, cy + px(74), T.dim);
        }
    }
    // The header of the file the top of the view is in stays in sight.
    i32 sticky = -1;
    f32 sticky_y = view.y;
    for (usize i = 0; i < dv->rows.len; i++) {
        const struct DiffRow *row = &dv->rows.items[i];
        if (row->kind != ROW_FILE) continue;
        f32 ry = view.y + row->y - dv->scroll;
        if (ry <= view.y) {
            sticky = (i32)i;
            sticky_y = view.y;
        } else {
            if (sticky >= 0 && ry < view.y + px(38)) sticky_y = ry - px(38);
            break;
        }
    }
    bool sticky_target = sticky >= 0 && trow && trow->file == dv->rows.items[sticky].file;
    if (!g.painting && sticky >= 0) {
        draw_rect((RectF){view.x, sticky_y, view.w, px(36)}, T.bg);
        file_header(&ps, dv->rows.items[sticky].file, ps.x, sticky_y + px(2), ps.w, sticky_target);
    }

    u32 sel_a = UINT32_MAX, sel_b = 0;
    if (dv->selecting) {
        sel_a = dv->select_row;
        sel_b = dv->use_hover && hover >= 0 ? (u32)hover : dv->select_row;
        if (sel_a > sel_b) {
            u32 t = sel_a;
            sel_a = sel_b, sel_b = t;
        }
    }
    for (usize i = 0; i < dv->rows.len; i++) {
        struct DiffRow *row = &dv->rows.items[i];
        f32 y = view.y + row->y - dv->scroll;
        if (y + row->h < view.y) continue;
        if (y > view.y + view.h) break;
        DFile *file = &d->files[row->file];
        bool is_target = (i32)i == target;
        switch (row->kind) {
        case ROW_FILE:
            if ((i32)i != sticky || y > view.y)
                file_header(&ps, row->file, ps.x, y + px(2), ps.w,
                            trow && trow->file == row->file && (is_target || !dv->use_hover));
            break;
        case ROW_NOTE: {
            const char *note = file->binary ? "Binary file: not shown."
                               : file->status == 'R'
                                   ? "Renamed without changes."
                                   : "No lines changed (its mode, or it is empty).";
            draw_text(F_UI, CS(note), ps.x + px(32), y + px(8), T.dim);
            break;
        }
        case ROW_HUNK: {
            DHunk *hunk = &file->hunks[row->hunk];
            RectF hr = {ps.x, y, ps.w, row->h};
            draw_rect(hr, T.hunk_bg);
            const char *head = fmt("@@ -%u,%u +%u,%u @@ %.*s", hunk->old_start, hunk->old_count,
                                   hunk->new_start, hunk->new_count, STR_ARG(hunk->section));
            bool rev = hunk_reviewed(dv, hunk);
            f32 rx = hr.x + hr.w - px(150);
            RectF box = {rx - px(6), hr.y + px(2), px(152), hr.h - px(4)};
            if (ui_hover(box)) draw_box(box, T.hover, px(5), 0, T.hover);
            bool toggle = ui_checkbox(rx, hr.y + px(6), rev);
            draw_text(F_SMALL, rev ? S("Reviewed") : S("Mark as reviewed"), rx + px(22),
                      hr.y + px(6), rev ? T.text : T.dim);
            if (!toggle && ui_click(box)) toggle = true;
            if (ps.local && worktree && !stale) {
                u64 key = str_hash(CS(hunk->key)) ^ (u64)row->file;
                bool armed = dv->revert_arm == key && g.now_ns - dv->revert_arm_ns < 4000000000ull;
                const char *lbl = armed ? "Click again to revert" : "Revert";
                f32 bx = rx - ui_button_w(lbl, 0, 0) - px(14);
                clip_push((RectF){hr.x, hr.y, hr.w, hr.h});
                f32 t = bx;
                bool hit = false;
                {
                    // A small button, fitted to the row.
                    RectF br = {t, hr.y + px(2), ui_button_w(lbl, 0, 0), hr.h - px(4)};
                    bool hov = ui_hover(br);
                    if (hov || armed) draw_box(br, armed ? T.del_bg : T.hover, px(5), 0, T.hover);
                    draw_text(F_SMALL, CS(lbl), br.x + px(10), br.y + px(4),
                              armed ? T.red
                              : hov ? T.text
                                    : T.dim);
                    hit = ui_click(br);
                }
                clip_pop();
                if (hit) {
                    if (armed) {
                        dv->revert_arm = 0;
                        revert_hunk(&ps, file, hunk);
                        clip_pop();
                        return;
                    }
                    dv->revert_arm = key;
                    dv->revert_arm_ns = g.now_ns;
                }
                rx = bx;
            }
            draw_text(F_MONO, text_fit(F_MONO, CS(head), rx - hr.x - px(24)), hr.x + px(10),
                      hr.y + px(4), T.dim);
            if (toggle) {
                review_set_reviewed(&dv->store, hunk->key, !rev);
                marks_save(dv);
                clip_pop();
                return;
            }
            break;
        }
        case ROW_LINE: {
            DLine *l = &file->hunks[row->hunk].lines[row->line];
            bool selected = i >= sel_a && i <= sel_b;
            if (dv->composing && !dv->compose_reply && !dv->compose_edit &&
                dv->compose_file == row->file) {
                u32 no = dv->compose_left ? l->old_no : l->new_no;
                u32 from = dv->compose_start ? dv->compose_start : dv->compose_line;
                if (no && no >= from && no <= dv->compose_line &&
                    (dv->compose_left ? l->kind != '+' : l->kind != '-'))
                    selected = true;
            }
            line_draw(&ps, row, y, is_target, selected);
            RectF lr = {ps.x, y, ps.w, row->h};
            // The + in the gutter starts a comment.
            if (is_target && dv->use_hover && !dv->selecting) {
                RectF plus = {ps.x - px(2), y, px(18), row->h};
                draw_box(plus, T.accent, px(4), 0, T.accent);
                draw_icon(IC_PLUS, plus.x + px(2), plus.y + (row->h - px(14)) / 2, px(14),
                          T.on_accent);
                ui_hint(plus.x + px(22), y, 'c', MOD_SHIFT);
                // Pressed: the comment is on this line, or on the lines down to where the
                // button is released.
                if (ui_click(plus)) {
                    dv->select_for = 0;
                    dv->selecting = dv->select_drag = true;
                    dv->select_row = (u32)i;
                    break;
                }
            }
            if (ui_click(lr)) {
                dv->cursor = (u32)i;
                dv->tree_focus = false;
                if (dv->reposition && item) {
                    Drafts *drafts = drafts_of(item);
                    bool moved = true;
                    for (usize k = 0; k < drafts->len; k++) {
                        Draft *dr = &drafts->items[k];
                        if (dr->id != dv->reposition) continue;
                        Draft before = *dr;
                        dr->path = strdup(str_cstr(g.frame, file->path));
                        dr->left = l->kind == '-';
                        dr->line = dr->left ? l->old_no : l->new_no;
                        dr->start_line = 0;
                        dr->quote = strdup(str_cstr(g.frame, l->text));
                        moved = drafts_save(item);
                        if (moved) {
                            free(before.path);
                            free(before.quote);
                        } else {
                            free(dr->path);
                            free(dr->quote);
                            *dr = before;
                        }
                        break;
                    }
                    dv->reposition = 0;
                    if (moved)
                        ui_toast("Comment moved");
                    else
                        ui_toast("Not moved: the drafts could not be saved (%s)", strerror(errno));
                } else if ((g.ev.mods & MOD_CMD) && (g.ev.mods & MOD_SHIFT) && ps.local) {
                    open_in_editor(fmt("%s/%.*s", dv->spec.dir, STR_ARG(file->path)),
                                   l->new_no ? l->new_no : l->old_no);
                } else if (g.ev.mods & MOD_CMD) {
                    open_file_at(&ps, file, l->new_no ? l->new_no : l->old_no, true);
                    clip_pop();
                    return;
                }
            }
            break;
        }
        case ROW_THREAD: {
            const VThread *v = &ps.threads[row->thread];
            ThreadView tv = thread_view(&ps, v, is_target && !dv->use_hover);
            int action;
            thread_draw(&tv, ps.x + px(60), y, ps.w - px(76), &action);
            if (v->src == 3 && action != TA_NONE) {
                u32 proposal = (u32)(v->id - AGENT_THREAD_ID);
                if (action == TA_DISCUSS || action == TA_REPLY) {
                    compose_open_reply(dv, v->id);
                    break;
                }
                if (action == TA_EDIT) {
                    compose_close(dv);
                    dv->composing = true;
                    dv->compose_edit = v->id;
                    dv->compose_h = px(150);
                    te_set(&dv->compose, v->count ? v->comments[0].body : S(""));
                    ui_focus(compose_id);
                    break;
                }
                if (action == TA_ACCEPT) agent_accept(page, proposal);
                if (action == TA_DISMISS) agent_dismiss(page, proposal);
                clip_pop();
                return;
            }
            if (action == TA_REPLY) {
                compose_open_reply(dv, v->id);
            } else if (action == TA_RESOLVE) {
                if (v->src == 0 && item) {
                    item_send_resolve(item, v->gh);
                } else if (v->src == 2) {
                    bool resolved = !v->local->resolved;
                    if (local_threads_begin(&page->threads, page->path)) {
                        LocalThread *th = local_thread_find(&page->threads, v->id);
                        if (th) {
                            th->resolved = resolved;
                            th->resolved_at = g.now;
                        }
                        if (local_threads_commit(&page->threads)) ui_toast("Resolved");
                    }
                    // The threads were read again: the rows built from them are gone.
                    clip_pop();
                    return;
                }
            } else if (action == TA_DELETE && item) {
                if (!draft_remove(item, v->id))
                    ui_toast("Deleted here, but the drafts could not be saved (%s): it may come "
                             "back at the next start",
                             strerror(errno));
                clip_pop();
                return;
            } else if (action == TA_EDIT) {
                compose_close(dv);
                dv->composing = true;
                dv->compose_edit = v->id;
                dv->compose_h = px(150);
                te_set(&dv->compose, CS(v->draft->body));
                ui_focus(compose_id);
            } else if (action == TA_REPOSITION) {
                dv->reposition = v->id;
                ui_toast("Click the line this comment belongs to");
            } else if (action == TA_ORIGINAL) {
                dv->show_original = dv->show_original == v->id ? 0 : v->id;
            }
            break;
        }
        case ROW_COMPOSE: {
            f32 cx = ps.x + px(60), cw = ps.w - px(76);
            f32 cy = y + px(4);
            f32 ah;
            // What is written to the agent about its proposal goes with Enter, as in its
            // panel, and has no button; with Shift it is a new line.
            bool to_agent = dv->compose_reply > AGENT_THREAD_ID;
            bool enter = to_agent && g.focus == compose_id && g.ev.kind == EV_KEY_DOWN &&
                         !g.ev_used && g.ev.key == KEY_ENTER &&
                         !(g.ev.mods & (MOD_SHIFT | MOD_ALT));
            if (enter) g.ev_used = true;
            bool send =
                te_area(&dv->compose, compose_id, cx, cy, cw, 3,
                        to_agent            ? "What should change in it\xe2\x80\xa6 Enter sends."
                        : dv->compose_reply ? "Reply\xe2\x80\xa6"
                                            : "Comment on this line. Markdown; Cmd P previews.",
                        &ah, false) ||
                enter;
            cy += ah + px(6);
            f32 bx = cx;
            const char *lbl = dv->compose_edit > AGENT_THREAD_ID ? "Save"
                              : dv->compose_edit                 ? "Save draft"
                              : dv->compose_reply                ? "Reply"
                              : ps.local                         ? "Comment"
                              : dv->compose_suggest              ? "Suggest"
                                                                 : "Add review comment";
            if ((!to_agent && ui_button(&bx, cy, lbl, KEY_ENTER, MOD_CMD, BTN_PRIMARY)) || send) {
                compose_submit(&ps);
                clip_pop();
                return;
            }
            if (ui_button(&bx, cy, "Cancel", KEY_ESCAPE, 0, BTN_GHOST)) {
                compose_close(dv);
                clip_pop();
                return;
            }
            // The lines of a new comment can go to the agent instead: explained, reviewed, or
            // asked about with what the field holds.
            if (ps.page && !dv->compose_reply && !dv->compose_edit && !dv->compose_suggest) {
                Str typed = str_trim(te_str(&dv->compose));
                bool ask = ui_button(&bx, cy, typed.len ? "Ask agent" : "Explain", 0, 0, BTN_GHOST);
                bool review = !ask && ui_button(&bx, cy, "Review", 0, 0, BTN_GHOST);
                if (ask || review) {
                    const DFile *cf = &d->files[dv->compose_file];
                    const char *label = dv->compose_start
                                            ? fmt("%.*s:%u-%u", STR_ARG(cf->path),
                                                  dv->compose_start, dv->compose_line)
                                            : fmt("%.*s:%u", STR_ARG(cf->path), dv->compose_line);
                    const char *question = review      ? REVIEW_LINES
                                           : typed.len ? str_cstr(g.frame, typed)
                                                       : EXPLAIN;
                    agent_ask(ps.page, label, CS(compose_quote(dv, cf)), question);
                    compose_close(dv);
                    clip_pop();
                    return;
                }
            }
            if (!ps.local && !dv->compose_reply && !dv->compose_edit)
                draw_text(F_SMALL, S("Kept as a draft until you submit the review."), bx + px(6),
                          cy + px(6), T.faint);
            f32 used = cy + ui_button_h() + px(10) - y;
            if (fabsf(used - dv->compose_h) > 0.5f) {
                dv->compose_h = used;
                g.dirty = true;
            }
            break;
        }
        }
    }
    if (dv->rows.len && left_out.len)
        draw_text(F_UI, left_out, ps.x + px(10), view.y + dv->content_h - px(72) - dv->scroll,
                  T.dim);
    if (g.painting && sticky >= 0) {
        draw_rect((RectF){view.x, sticky_y, view.w, px(37)}, T.bg);
        file_header(&ps, dv->rows.items[sticky].file, ps.x, sticky_y + px(2), ps.w, sticky_target);
    }
    if (dv->reposition) {
        Str msg = S("Click the line the comment belongs to \xc2\xb7 Esc cancels");
        f32 mw = text_w(F_UI, msg) + px(24);
        RectF mr = {view.x + (view.w - mw) / 2, view.y + px(46), mw, px(30)};
        draw_box(mr, T.yellow, px(8), 0, T.yellow);
        draw_text(F_UI, msg, mr.x + px(12), mr.y + px(6), T.on_yellow);
    }
    ui_scrollbar(view, dv->content_h, dv->scroll);
    ui_scrollbar_x(code, content_w, dv->scroll_x);
    clip_pop();
}
