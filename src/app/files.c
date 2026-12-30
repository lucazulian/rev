// files: what is read beside the diffs: the files of a repository at a revision (with blame),
// its commits, a search of all its files, the page of a GitHub repository, and the page of a
// local one, where the review happens with comments an agent can answer.
#include "app/app.h"

#include "base/fuzzy.h"
#include "platform/os.h"
#include "workspace/git.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

// --- jobs: git or a request run off the main thread, their answer taken when it is there
// ------------

typedef struct Job {
    u64 id;
    Arena *arena;
    char dir[1024];
    const char **args; // git; NULL: a GET of url
    Str url;
    char token[HOST_MAX_TOKEN + 1]; // of the account connected when the url was asked for
    Str out, err;
    bool ok;
} Job;

static Array(Job *) g_done;
static u64 g_job_next = 1;

static void job_done(void *arg) {
    Job *j = arg;
    if (g.jobs) g.jobs--;
    // Answers nobody took are not kept for ever.
    if (g_done.len > 24) {
        arena_free(g_done.items[0]->arena);
        array_remove(&g_done, 0);
    }
    array_push(&g_done, j);
    g.dirty = true;
}

static void job_run(void *arg) {
    Job *j = arg;
    if (j->args)
        j->ok = repo_git(j->arena, j->dir, &j->out, &j->err, j->args);
    else
        j->ok = gh_call_as(j->arena, j->token, "GET", j->url, S(""), &j->out, NULL, &j->err);
    pool_post_main(g.pool, job_done, j);
}

static Job *job_new(void) {
    Arena *a = arena_new(KB(256));
    Job *j = arena_push_zero(a, sizeof *j, _Alignof(Job));
    j->arena = a;
    j->id = g_job_next++;
    return j;
}

static u64 job_git(const char *dir, const char *const *args) {
    Job *j = job_new();
    snprintf(j->dir, sizeof j->dir, "%s", dir);
    u32 n = 0;
    while (args[n]) n++;
    j->args = arena_alloc_n(j->arena, const char *, n + 1);
    for (u32 i = 0; i < n; i++) j->args[i] = str_cstr(j->arena, CS(args[i]));
    j->args[n] = NULL;
    g.jobs++;
    pool_submit_named(g.pool, "Git", job_run, j);
    return j->id;
}

static u64 job_get(const char *url) {
    Job *j = job_new();
    j->url = str_dup(j->arena, CS(url));
    snprintf(j->token, sizeof j->token, "%s", g.token);
    g.jobs++;
    pool_submit_named(g.pool, "Request", job_run, j);
    return j->id;
}

// The answer of a job, once: the caller frees its arena.
static Job *job_take(u64 id) {
    for (usize i = 0; i < g_done.len; i++)
        if (g_done.items[i]->id == id) {
            Job *j = g_done.items[i];
            array_remove(&g_done, i);
            return j;
        }
    return NULL;
}

// --- small things
// ---------------------------------------------------------------------------------------

static Str *split_lines(Arena *a, Str text, u32 *count) {
    u32 n = 0;
    for (usize i = 0; i < text.len; i++)
        if (text.ptr[i] == '\n') n++;
    Str *lines = arena_alloc_n(a, Str, n + 2);
    u32 k = 0;
    usize start = 0;
    for (usize i = 0; i <= text.len; i++) {
        if (i < text.len && text.ptr[i] != '\n') continue;
        if (i == text.len && start == i) break;
        Str l = str_sub(text, start, i);
        if (l.len && l.ptr[l.len - 1] == '\r') l.len--;
        lines[k++] = l;
        start = i + 1;
    }
    *count = k;
    return lines;
}

Str *files_split_names(Arena *a, Str text, u32 *count) {
    u32 n = 0;
    for (usize i = 0; i < text.len; i++)
        if (text.ptr[i] == 0) n++;
    Str *names = arena_alloc_n(a, Str, n + 2);
    u32 k = 0;
    while (text.len) {
        usize z = MIN(str_find_char(text, '\0'), text.len);
        if (z) names[k++] = str_sub(text, 0, z);
        text = str_sub(text, MIN(z + 1, text.len), text.len);
    }
    *count = k;
    return names;
}

// A revision comes from outside: one that begins with a dash would be read by git as an
// option where "--end-of-options" cannot be given.
static bool rev_is_option(const char *rev) {
    return rev[0] == '-';
}

static void list_keys(u32 *cursor, u32 n, f32 *scroll, f32 row, f32 view_h) {
    bool moved = false;
    if (*cursor >= n) *cursor = n ? n - 1 : 0;
    if (ui_key('j', 0) || ui_key(KEY_DOWN, 0))
        *cursor = MIN(*cursor + 1, n ? n - 1 : 0), moved = true;
    if (ui_key('k', 0) || ui_key(KEY_UP, 0)) *cursor = *cursor ? *cursor - 1 : 0, moved = true;
    if (ui_key('d', MOD_CTRL)) *scroll += view_h / 2;
    if (ui_key('u', MOD_CTRL)) *scroll -= view_h / 2;
    if (moved) {
        f32 cy = (f32)*cursor * row;
        if (cy < *scroll) *scroll = cy;
        if (cy + row > *scroll + view_h - px(16)) *scroll = cy + row - view_h + px(16);
    }
}

// A page showing a file, or the history of one, of the repository the current page is of.
static Page *page_like(const Page *p, u8 local_section, u8 repo_section, const char *rev) {
    Page *np;
    if (p->kind == PG_LOCAL) {
        np = page_new(PG_LOCAL);
        memcpy(np->path, p->path, sizeof np->path);
        memcpy(np->base, p->base, sizeof np->base);
        np->section = local_section;
    } else {
        np = page_new(PG_REPO);
        memcpy(np->owner, p->owner, sizeof np->owner);
        memcpy(np->repo, p->repo, sizeof np->repo);
        np->section = repo_section;
        if (rev && strcmp(rev, "HEAD") != 0)
            snprintf(np->range_new, sizeof np->range_new, "%s", rev);
    }
    return np;
}

// --- files
// ------------------------------------------------------------------------------------------------------

static bool folder_open(FilesView *fv, Str dir) {
    u64 h = str_hash(dir);
    for (usize i = 0; i < fv->open.len; i++)
        if (fv->open.items[i] == h) return true;
    return false;
}

static void folder_set(FilesView *fv, Str dir, bool open) {
    u64 h = str_hash(dir);
    for (usize i = 0; i < fv->open.len; i++)
        if (fv->open.items[i] == h) {
            if (!open) array_remove(&fv->open, i);
            fv->tree_dirty = true;
            return;
        }
    if (open) array_push(&fv->open, h);
    fv->tree_dirty = true;
}

static void tree_build(FilesView *fv) {
    array_clear(&fv->tree);
    Str prev = S("");
    for (u32 i = 0; i < fv->path_count; i++) {
        Str path = fv->paths[i];
        usize common = 0;
        for (usize k = 0; k < path.len && k < prev.len && path.ptr[k] == prev.ptr[k]; k++)
            if (path.ptr[k] == '/') common = k + 1;
        u32 depth = 0;
        bool shown = true;
        for (usize k = 0; k < path.len && shown; k++) {
            if (path.ptr[k] != '/') continue;
            Str dir = str_sub(path, 0, k);
            bool open = folder_open(fv, dir);
            if (k >= common) {
                TreeEntry e = {.path = dir, .depth = depth, .dir = true, .open = open};
                array_push(&fv->tree, e);
            }
            if (!open) shown = false;
            depth++;
        }
        if (shown) {
            TreeEntry e = {.path = path, .depth = depth};
            array_push(&fv->tree, e);
        }
        prev = path;
    }
    fv->tree_dirty = false;
}

static int path_cmp(const void *a, const void *b) {
    return str_cmp(*(const Str *)a, *(const Str *)b);
}

static void files_load(FilesView *fv, const char *dir, const char *rev, bool worktree) {
    if (fv->arena) arena_free(fv->arena);
    fv->arena = arena_new(KB(256));
    snprintf(fv->dir, sizeof fv->dir, "%s", dir);
    snprintf(fv->rev, sizeof fv->rev, "%s", rev);
    fv->worktree = worktree;
    Str out = S(""), err;
    if (worktree) {
        const char *args[] = {"ls-files", "-co", "--exclude-standard", "-z", NULL};
        repo_git(fv->arena, dir, &out, &err, args);
    } else {
        const char *args[] = {"ls-tree", "-r", "--name-only", "-z", "--end-of-options", rev, NULL};
        repo_git(fv->arena, dir, &out, &err, args);
    }
    // Ended by a NUL each, so that a name is the bytes git has, whatever they are.
    fv->paths = files_split_names(fv->arena, out, &fv->path_count);
    // Untracked files are listed apart: the tree wants one order.
    qsort(fv->paths, fv->path_count, sizeof *fv->paths, path_cmp);
    fv->loaded = true;
    fv->tree_dirty = true;
}

static void file_open(FilesView *fv, Str path, u32 line) {
    if (fv->file_arena) arena_free(fv->file_arena);
    fv->file_arena = arena_new(KB(256));
    copy_str(fv->path, sizeof fv->path, path);
    fv->text = S("");
    fv->binary = false;
    fv->blame = NULL;
    fv->blame_count = 0;
    fv->blame_loading = false;
    fv->blame_job = 0;
    // Its size is asked before it is read: a file too large to show is not brought to memory.
    bool ok, large;
    if (fv->worktree) {
        const char *full = fmt("%s/%s", fv->dir, fv->path);
        FileInfo info = os_file_info(full);
        large = info.size > FILE_SHOWN_MAX;
        ok = info.exists && !info.is_dir && !large && os_read_file(fv->file_arena, full, &fv->text);
    } else {
        Str size = S(""), err;
        const char *object = fmt("%s:%s", fv->rev, fv->path);
        const char *sized[] = {"cat-file", "-s", "--end-of-options", object, NULL};
        const char *args[] = {"show", "--end-of-options", object, NULL};
        ok = repo_git(fv->file_arena, fv->dir, &size, &err, sized);
        large = ok && strtoull(str_cstr(fv->file_arena, str_trim(size)), NULL, 10) > FILE_SHOWN_MAX;
        ok = ok && !large && repo_git(fv->file_arena, fv->dir, &fv->text, &err, args);
    }
    if (!ok) fv->text = S("");
    if (large || memchr(fv->text.ptr, 0, MIN(fv->text.len, 8000))) {
        fv->binary = true;
        fv->lines = NULL;
        fv->line_count = 0;
    } else {
        fv->lines = split_lines(fv->file_arena, fv->text, &fv->line_count);
    }
    fv->scroll = 0;
    fv->line_cursor = line ? line - 1 : 0;
    fv->goto_line = line;
    fv->tree_focus = false;
    // Its folders are open in the tree.
    for (usize k = 0; k < path.len; k++)
        if (path.ptr[k] == '/' && !folder_open(fv, str_sub(path, 0, k)))
            folder_set(fv, str_sub(path, 0, k), true);
}

static void blame_start(FilesView *fv) {
    if (!fv->worktree && rev_is_option(fv->rev)) {
        ui_toast("No blame for this file");
        return;
    }
    if (fv->worktree) {
        const char *args[] = {"blame", "--porcelain", "--", fv->path, NULL};
        fv->blame_job = job_git(fv->dir, args);
    } else {
        const char *args[] = {"blame", "--porcelain", fv->rev, "--", fv->path, NULL};
        fv->blame_job = job_git(fv->dir, args);
    }
    fv->blame_loading = true;
}

void files_view(Page *p, RectF r, const char *dir, const char *rev, bool worktree) {
    if (!p->fv) {
        p->fv = calloc(1, sizeof *p->fv);
        ASSERT(p->fv);
        p->fv->tree_focus = true;
    }
    FilesView *fv = p->fv;
    if (!fv->loaded || strcmp(fv->dir, dir) != 0 || strcmp(fv->rev, rev) != 0) {
        files_load(fv, dir, rev, worktree);
        if (fv->path[0]) file_open(fv, str_dup(g.frame, CS(fv->path)), 0);
    }
    if (p->goto_path[0]) {
        file_open(fv, str_dup(g.frame, CS(p->goto_path)), p->goto_line);
        p->goto_path[0] = 0;
    }
    if (fv->blame_job) {
        Job *j = job_take(fv->blame_job);
        if (j) {
            fv->blame_job = 0;
            fv->blame_loading = false;
            if (j->ok && fv->file_arena)
                fv->blame_count = git_parse_blame(j->out, fv->file_arena, &fv->blame);
            else
                ui_toast("No blame for this file");
            arena_free(j->arena);
        }
    }
    if (fv->tree_dirty) tree_build(fv);

    f32 tree_w = MIN(px(290), r.w * 0.35f);
    RectF tr = {r.x, r.y, tree_w, r.h};
    RectF view = {r.x + tree_w, r.y, r.w - tree_w, r.h};
    if (ui_key('w', 0) && fv->path[0]) fv->tree_focus = !fv->tree_focus;

    // The tree.
    draw_rect((RectF){tr.x + tr.w - 1, tr.y, MAX(1, px(1)), tr.h}, T.border);
    clip_push(tr);
    f32 row = px(26);
    u32 n = (u32)fv->tree.len;
    if (fv->tree_focus) list_keys(&fv->cursor, n, &fv->tree_scroll, row, tr.h);
    bool enter = fv->tree_focus && ui_key(KEY_ENTER, 0);
    f32 content = row * (f32)n + px(30);
    ui_scroll(tr, content, &fv->tree_scroll);
    if (!n) draw_text(F_UI, S("No files."), tr.x + px(16), tr.y + px(14), T.dim);
    u32 first = (u32)MAX(0, fv->tree_scroll / row);
    for (u32 i = first; i < n; i++) {
        f32 y = tr.y + px(8) + (f32)i * row - fv->tree_scroll;
        if (y > tr.y + tr.h) break;
        TreeEntry e = fv->tree.items[i];
        RectF rr = {tr.x + px(4), y, tr.w - px(9), row - px(2)};
        bool cur = fv->tree_focus && i == fv->cursor;
        bool shown = !e.dir && str_eq(e.path, CS(fv->path));
        if (cur)
            draw_box(rr, T.sel, px(6), px(1), T.accent);
        else if (shown)
            draw_box(rr, T.sel, px(6), 0, T.sel);
        else if (ui_hover(rr))
            draw_box(rr, T.hover, px(6), 0, T.hover);
        f32 ix = tr.x + px(10) + (f32)e.depth * px(14);
        usize slash = e.path.len;
        while (slash > 0 && e.path.ptr[slash - 1] != '/') slash--;
        if (e.dir) {
            draw_icon(e.open ? IC_CHEV_DOWN : IC_CHEV_RIGHT, ix, y + px(6), px(12), T.faint);
            draw_icon(IC_FOLDER, ix + px(14), y + px(5), px(14), T.dim);
        } else {
            draw_icon(IC_FILE, ix + px(14), y + px(5), px(14), T.faint);
        }
        draw_text(F_UI,
                  text_fit(F_UI, str_sub(e.path, slash, e.path.len), rr.x + rr.w - ix - px(40)),
                  ix + px(34), y + px(4), T.text);
        if (ui_click(rr) || (cur && enter)) {
            fv->cursor = i;
            if (e.dir) {
                folder_set(fv, e.path, !e.open);
            } else if ((g.ev.mods & MOD_CMD) && g.ev.kind == EV_MOUSE_DOWN) {
                Page *np = page_like(p, LS_FILES, RS_FILES, fv->rev);
                copy_str(np->goto_path, sizeof np->goto_path, e.path);
                nav_to(np, true);
            } else {
                file_open(fv, str_dup(g.frame, e.path), 0);
            }
            clip_pop();
            return;
        }
    }
    ui_scrollbar(tr, content, fv->tree_scroll);
    clip_pop();

    // The file.
    if (!fv->path[0]) {
        Str msg = S("Choose a file. Cmd Shift F searches all of them.");
        draw_text(F_UI, msg, view.x + (view.w - text_w(F_UI, msg)) / 2, view.y + view.h * 0.35f,
                  T.dim);
        return;
    }
    f32 head = px(42);
    draw_icon(IC_FILE, view.x + px(16), view.y + px(13), px(16), T.dim);
    f32 bx = view.x + view.w - px(16);
    const char *blame_lbl = fv->blame_loading ? "Blaming\xe2\x80\xa6"
                            : fv->blame       ? "Hide blame"
                                              : "Blame";
    bx -= ui_button_w(blame_lbl, 'b', 0) + ui_button_w("History", 'h', 0) + px(8);
    f32 t = bx;
    bool blame_hit = ui_button(&t, view.y + px(8), blame_lbl, 'b', 0, BTN_GHOST);
    bool hist_hit = ui_button(&t, view.y + px(8), "History", 'h', 0, BTN_GHOST);
    if (worktree) {
        bx -= ui_button_w("Open in editor", 0, 0) + px(8);
        t = bx;
        if (ui_button(&t, view.y + px(8), "Open in editor", 0, 0, BTN_GHOST))
            open_in_editor(fmt("%s/%s", fv->dir, fv->path), fv->line_cursor + 1);
    }
    draw_text(F_MONO, text_fit(F_MONO, CS(fv->path), bx - view.x - px(60)), view.x + px(40),
              view.y + px(11), T.text);
    draw_rect((RectF){view.x, view.y + head, view.w, MAX(1, px(1))}, T.border);
    if (blame_hit && !fv->blame_loading) {
        if (fv->blame) {
            fv->blame = NULL;
            fv->blame_count = 0;
        } else {
            blame_start(fv);
        }
    }
    if (hist_hit) {
        Page *np = page_like(p, LS_COMMITS, RS_COMMITS, fv->rev);
        snprintf(np->history_path, sizeof np->history_path, "%s", fv->path);
        nav_to(np, nav_new_tab_click());
        return;
    }
    RectF body = {view.x, view.y + head + 1, view.w, view.h - head - 1};
    if (fv->binary) {
        draw_text(F_UI, S("Binary file, or too large to show."), body.x + px(24), body.y + px(20),
                  T.dim);
        return;
    }
    if (!fv->line_count) {
        draw_text(F_UI, S("Empty file."), body.x + px(24), body.y + px(20), T.dim);
        return;
    }
    f32 lh = fm(F_MONO).line_height;
    if (!fv->tree_focus) list_keys(&fv->line_cursor, fv->line_count, &fv->scroll, lh, body.h);
    f32 total = lh * (f32)fv->line_count + px(60);
    if (fv->goto_line) {
        fv->scroll = MAX(0, (f32)(fv->goto_line - 1) * lh - body.h / 3);
        fv->goto_line = 0;
    }
    ui_scroll(body, total, &fv->scroll);
    clip_push(body);
    f32 num_w = text_w(F_MONO, S("000000"));
    f32 blame_w = fv->blame ? text_w(F_MONO, S("0")) * (GIT_BLAME_COLUMNS + 2) : 0;
    f32 code_x = body.x + px(12) + blame_w + num_w + px(16);
    u32 top = (u32)MAX(0, fv->scroll / lh);
    for (u32 i = top; i < fv->line_count; i++) {
        f32 y = body.y + px(6) + (f32)i * lh - fv->scroll;
        if (y > body.y + body.h) break;
        RectF lr = {body.x, y, body.w, lh};
        if (i == fv->line_cursor && !fv->tree_focus) {
            draw_rect(lr, color_alpha(T.accent, 0.10f));
            draw_rect((RectF){lr.x, lr.y, px(3), lh}, T.accent);
        }
        if (fv->blame && i < fv->blame_count) {
            const GitBlameLine *b = &fv->blame[i];
            bool same = i > top && str_eq(fv->blame[i - 1].commit, b->commit);
            if (!same && g.painting) {
                char label[GIT_BLAME_BYTES];
                git_blame_label(b, g.now, label, sizeof label);
                draw_text(F_MONO, CS(label), body.x + px(12), y, T.faint);
            }
            RectF br = {body.x, y, blame_w + px(12), lh};
            if (ui_hover(br))
                ui_tip(br, fmt("%.*s  %.*s", (int)MIN(b->commit.len, 8), b->commit.ptr,
                               STR_ARG(b->summary)));
        }
        // Where the followed agent reads: a tint that fades, and a bar in the gutter.
        f32 tint = 0;
        const char *badge = "";
        bool marked = agent_mark(p, CS(fv->path), i + 1, &tint, &badge);
        if (marked) {
            draw_rect(lr, color_alpha(T.purple, 0.22f * tint));
            draw_rect((RectF){lr.x + px(4), lr.y, px(3), lh},
                      color_alpha(T.purple, 0.4f + 0.6f * tint));
        }
        const char *no = fmt("%u", i + 1);
        draw_text(F_MONO, CS(no), code_x - px(16) - text_w(F_MONO, CS(no)), y, T.faint);
        code_draw(CS(fv->path), fv->lines[i], NULL, 0, T.bg, code_x, y);
        if (marked && badge[0])
            agent_badge(badge, code_x + text_w(F_MONO, fv->lines[i]), y, lh,
                        body.x + body.w - px(12));
        if (ui_click(lr)) {
            fv->line_cursor = i;
            fv->tree_focus = false;
            if ((g.ev.mods & MOD_CMD) && (g.ev.mods & MOD_SHIFT) && worktree)
                open_in_editor(fmt("%s/%s", fv->dir, fv->path), i + 1);
        }
    }
    ui_scrollbar(body, total, fv->scroll);
    clip_pop();
}

// --- commits
// ------------------------------------------------------------------------------------------------

void commits_view(Page *p, RectF r, const char *dir, const char *range, bool pull) {
    (void)pull;
    if (!p->cv) {
        p->cv = calloc(1, sizeof *p->cv);
        ASSERT(p->cv);
    }
    CommitsView *cv = p->cv;
    if (!cv->loaded || strcmp(cv->rev, range) != 0 || strcmp(cv->dir, dir) != 0 ||
        strcmp(cv->path, p->history_path) != 0) {
        if (cv->arena) arena_free(cv->arena);
        cv->arena = arena_new(KB(256));
        snprintf(cv->rev, sizeof cv->rev, "%s", range);
        snprintf(cv->dir, sizeof cv->dir, "%s", dir);
        snprintf(cv->path, sizeof cv->path, "%s", p->history_path);
        Str out = S(""), err;
        const char *args[] = {
            "log", "--format=" GIT_LOG_FORMAT,    "-n", "300", "--end-of-options", range,
            "--",  cv->path[0] ? cv->path : NULL, NULL};
        repo_git(cv->arena, dir, &out, &err, args);
        cv->count = git_parse_log(out, cv->arena, &cv->commits);
        cv->loaded = true;
    }
    f32 top = r.y;
    if (cv->path[0]) {
        draw_text(F_UI, S("History of"), r.x + px(20), top + px(10), T.dim);
        draw_text(F_MONO, CS(cv->path), r.x + px(20) + text_w(F_UI, S("History of ")) + px(4),
                  top + px(10), T.text);
        top += px(38);
    }
    RectF body = {r.x, top, r.w, r.y + r.h - top};
    clip_push(body);
    f32 row = px(40);
    u32 n = cv->count;
    list_keys(&cv->cursor, n, &cv->scroll, row, body.h);
    int open = -1;
    bool new_tab = false;
    if (n && (ui_key(KEY_ENTER, 0) || ui_key(KEY_ENTER, MOD_CMD))) {
        open = (int)cv->cursor;
        new_tab = g.ev.mods & MOD_CMD;
    }
    f32 x = body.x + px(20), w = MIN(body.w - px(40), px(980));
    f32 content = row * (f32)n + px(40);
    ui_scroll(body, content, &cv->scroll);
    if (!n) draw_text(F_UI, S("No commits."), x, body.y + px(14), T.dim);
    u32 first = (u32)MAX(0, cv->scroll / row);
    for (u32 i = first; i < n; i++) {
        f32 y = body.y + px(12) + (f32)i * row - cv->scroll;
        if (y > body.y + body.h) break;
        const GitCommit *c = &cv->commits[i];
        RectF rr = {x, y, w, row - px(4)};
        if (i == cv->cursor)
            draw_box(rr, T.sel, px(8), px(1), T.accent);
        else if (ui_hover(rr))
            draw_box(rr, T.hover, px(8), 0, T.hover);
        draw_icon(IC_COMMIT, rr.x + px(14), rr.y + px(10), px(16), T.dim);
        draw_text(F_MONO, str_sub(c->hash, 0, MIN(c->hash.len, 7)), rr.x + px(40), rr.y + px(9),
                  T.accent);
        const char *meta = fmt("%.*s \xc2\xb7 %s", STR_ARG(c->author), time_ago(c->time));
        f32 mw = text_w(F_SMALL, CS(meta));
        draw_text(F_UI, text_fit(F_UI, c->subject, rr.w - mw - px(140)), rr.x + px(110),
                  rr.y + px(9), T.text);
        draw_text(F_SMALL, CS(meta), rr.x + rr.w - mw - px(12), rr.y + px(11), T.dim);
        if (ui_click(rr)) {
            open = (int)i;
            new_tab = nav_new_tab_click();
            cv->cursor = i;
        }
    }
    ui_scrollbar(body, content, cv->scroll);
    clip_pop();
    if (open >= 0) {
        const GitCommit *c = &cv->commits[open];
        Page *np = page_like(p, LS_REVIEW, RS_COMMITS, NULL);
        if (c->parent_count)
            copy_str(np->range_old, sizeof np->range_old, c->parents[0]);
        else
            snprintf(np->range_old, sizeof np->range_old, EMPTY_TREE);
        copy_str(np->range_new, sizeof np->range_new, c->hash);
        snprintf(np->range_title, sizeof np->range_title, "%.7s %.*s", c->hash.ptr,
                 (int)MIN(c->subject.len, 150), c->subject.ptr);
        nav_to(np, new_tab);
    }
}

// --- search of all files
// ---------------------------------------------------------------------------------------

struct SearchState {
    char dir[1024], rev[160];
    bool worktree;
    Arena *arena;
    SearchHit *hits;
    u32 count;
    bool more, searched;
    u64 job;
    u32 cursor;
    f32 scroll;
    char query[200];
};

void search_open(const char *dir, const char *rev, bool worktree) {
    char cdir[1024], crev[160] = "HEAD";
    if (!dir) {
        // Of what the current page shows.
        Page *p = page_cur();
        if (!p) return;
        if (p->kind == PG_LOCAL) {
            // Of the working tree, from the page of one commit too: a local page shows the
            // files as they are on disk, and a result opens there.
            snprintf(cdir, sizeof cdir, "%s", p->path);
            worktree = true;
        } else if (p->kind == PG_REPO || p->kind == PG_ITEM) {
            if (!repo_is_cloned(p->owner, p->repo)) {
                ui_toast("The repository is not fetched yet");
                return;
            }
            repo_clone_dir(p->owner, p->repo, cdir, sizeof cdir);
            if (p->kind == PG_REPO && p->range_new[0]) {
                snprintf(crev, sizeof crev, "%s", p->range_new);
            } else if (p->kind == PG_ITEM) {
                Item *it = item_find(p->owner, p->repo, p->number);
                if (it && it->d && it->d->head_sha.len)
                    copy_str(crev, sizeof crev, it->d->head_sha);
            }
        } else {
            return;
        }
        dir = cdir, rev = crev;
    }
    if (!g.search_state) {
        g.search_state = calloc(1, sizeof *g.search_state);
        ASSERT(g.search_state);
    }
    struct SearchState *s = g.search_state;
    if (strcmp(s->dir, dir) != 0 || strcmp(s->rev, rev) != 0) {
        s->count = 0;
        s->searched = false;
    }
    snprintf(s->dir, sizeof s->dir, "%s", dir);
    snprintf(s->rev, sizeof s->rev, "%s", rev);
    s->worktree = worktree;
    g.overlay = OV_SEARCH;
    g.search.cur = g.search.buf.len;
    g.search.anchor = 0;
    ui_focus(ui_id("search", 0));
}

static void search_run(struct SearchState *s, Str q) {
    copy_str(s->query, sizeof s->query, q);
    // The git of some systems does not take --end-of-options in grep: a revision that begins
    // with a dash, which names no commit, is not given to it at all.
    if (!s->worktree && s->rev[0] == '-') {
        s->count = 0;
        s->more = false;
        s->searched = true;
        return;
    }
    if (s->worktree) {
        const char *args[] = {"grep",          "-n",          "-I", "-F",     "-i", "--null",
                              SEARCH_PER_FILE, "--untracked", "-e", s->query, NULL};
        s->job = job_git(s->dir, args);
    } else {
        const char *args[] = {"grep",          "-n",   "-I", "-F", "-i", "--null", "-e", s->query,
                              SEARCH_PER_FILE, s->rev, NULL};
        s->job = job_git(s->dir, args);
    }
}

u32 search_parse(Arena *a, Str out, usize skip, SearchHit **hits, bool *more) {
    *hits = arena_alloc_n(a, SearchHit, SEARCH_HITS_MAX + 1);
    *more = false;
    u32 n = 0;
    // "name NUL line NUL text" and a line feed: a name holds any byte but the NUL.
    while (out.len) {
        usize z1 = str_find_char(out, '\0');
        if (z1 == STR_NPOS) break;
        Str rest = str_sub(out, z1 + 1, out.len);
        usize z2 = str_find_char(rest, '\0');
        if (z2 == STR_NPOS) break;
        Str path = str_sub(out, 0, z1), number = str_sub(rest, 0, z2);
        rest = str_sub(rest, z2 + 1, rest.len);
        usize end = MIN(str_find_char(rest, '\n'), rest.len);
        Str text = str_trim(str_sub(rest, 0, end));
        out = str_sub(rest, MIN(end + 1, rest.len), rest.len);
        u32 line = 0;
        bool digits = number.len > 0 && number.len < 10;
        for (usize k = 0; digits && k < number.len; k++) {
            digits = number.ptr[k] >= '0' && number.ptr[k] <= '9';
            line = line * 10 + (u32)(number.ptr[k] - '0');
        }
        if (!digits || path.len <= skip) continue;
        if (n == SEARCH_HITS_MAX) {
            *more = true;
            break;
        }
        if (text.len > 240) text.len = 240;
        (*hits)[n++] = (SearchHit){str_sub(path, skip, path.len), text, line};
    }
    return n;
}

static void search_answer(struct SearchState *s, Job *j) {
    if (s->arena) arena_free(s->arena);
    s->arena = j->arena;
    // At a revision each name comes after "revision:".
    usize skip = s->worktree ? 0 : strlen(s->rev) + 1;
    s->count = search_parse(s->arena, j->out, skip, &s->hits, &s->more);
    s->searched = true;
    s->cursor = 0;
    s->scroll = 0;
}

void search_overlay(void) {
    struct SearchState *s = g.search_state;
    Page *p = page_cur();
    if (!s || !p) {
        g.overlay = OV_NONE;
        return;
    }
    if (s->job) {
        Job *j = job_take(s->job);
        if (j) {
            s->job = 0;
            search_answer(s, j);
        }
    }
    f32 w = MIN((f32)g.w - px(80), px(860)), row = px(46), field_h = px(38);
    u32 rows = MIN(s->count, 10);
    f32 h = field_h + px(24) + (s->searched || s->job ? MAX(row, row * (f32)rows) + px(30) : 0);
    RectF r = {((f32)g.w - w) / 2, px(90), w, h};
    draw_rect((RectF){0, 0, (f32)g.w, (f32)g.h}, color_alpha(T.shadow, 0.35f));
    draw_box(r, T.raised, px(10), px(1), T.border);
    if (ui_key_any_focus(KEY_ESCAPE, 0) ||
        (g.ev.kind == EV_MOUSE_DOWN && !rect_contains(r, g.ev.x, g.ev.y))) {
        ui_use();
        g.overlay = OV_NONE;
        g.focus = 0;
        return;
    }
    u64 id = ui_id("search", 0);
    if (g.focus != id) ui_focus(id);
    if (s->count) {
        if (ui_key_any_focus(KEY_DOWN, 0)) s->cursor = (s->cursor + 1) % s->count;
        if (ui_key_any_focus(KEY_UP, 0)) s->cursor = (s->cursor + s->count - 1) % s->count;
        f32 cy = (f32)s->cursor * row;
        if (cy < s->scroll) s->scroll = cy;
        if (cy + row > s->scroll + row * (f32)rows) s->scroll = cy + row - row * (f32)rows;
    }
    bool enter = te_field(&g.search, id, (RectF){r.x + px(10), r.y + px(10), w - px(20), field_h},
                          "Search all files, then Enter", false);
    Str q = str_trim(te_str(&g.search));
    bool fresh = s->searched && str_eq(q, CS(s->query));
    int open = -1;
    bool new_tab = false;
    if (enter && q.len) {
        if (fresh && s->count) {
            open = (int)s->cursor;
            new_tab = g.ev.mods & MOD_CMD;
        } else if (!s->job) {
            search_run(s, q);
        }
    }
    RectF list = {r.x, r.y + field_h + px(20), w, row * (f32)MAX(1, rows)};
    if (s->job) {
        draw_text(F_UI, S("Searching\xe2\x80\xa6"), list.x + px(18), list.y + px(10), T.dim);
    } else if (s->searched && !s->count) {
        draw_text(F_UI, CS(fmt("Nothing found for \"%s\".", s->query)), list.x + px(18),
                  list.y + px(10), T.dim);
    } else if (s->searched) {
        clip_push(list);
        ui_scroll(list, row * (f32)s->count, &s->scroll);
        for (u32 i = (u32)MAX(0, s->scroll / row); i < s->count; i++) {
            f32 y = list.y + (f32)i * row - s->scroll;
            if (y > list.y + list.h) break;
            const SearchHit *hit = &s->hits[i];
            RectF rr = {list.x + px(6), y, w - px(12), row - px(2)};
            if (ui_hover(rr) && g.ev.kind == EV_MOUSE_MOVE) s->cursor = i;
            if (i == s->cursor) draw_box(rr, T.sel, px(6), 0, T.sel);
            const char *where = fmt("%.*s:%u", STR_ARG(hit->path), hit->line);
            draw_text(F_SMALL, text_fit(F_SMALL, CS(where), rr.w - px(24)), rr.x + px(12),
                      rr.y + px(4), T.dim);
            code_draw(hit->path, str_sub(hit->text, 0, MIN(hit->text.len, 110)), NULL, 0, T.bg,
                      rr.x + px(12), rr.y + px(21));
            if (ui_click(rr)) {
                open = (int)i;
                new_tab = nav_new_tab_click();
            }
        }
        ui_scrollbar(list, row * (f32)s->count, s->scroll);
        clip_pop();
        const char *note = fmt("%u%s result%s \xc2\xb7 Enter opens, Cmd Enter in a new tab",
                               s->count, s->more ? "+" : "", s->count == 1 ? "" : "s");
        draw_text(F_SMALL, CS(note), r.x + px(18), r.y + h - px(24), T.faint);
    }
    if (open >= 0) {
        const SearchHit *hit = &s->hits[open];
        Page *np;
        if (p->kind == PG_LOCAL) {
            np = page_like(p, LS_FILES, RS_FILES, NULL);
        } else {
            np = page_new(PG_REPO);
            memcpy(np->owner, p->owner, sizeof np->owner);
            memcpy(np->repo, p->repo, sizeof np->repo);
            np->section = RS_FILES;
            if (strcmp(s->rev, "HEAD") != 0)
                snprintf(np->range_new, sizeof np->range_new, "%s", s->rev);
        }
        copy_str(np->goto_path, sizeof np->goto_path, hit->path);
        np->goto_line = hit->line;
        g.overlay = OV_NONE;
        g.focus = 0;
        nav_to(np, new_tab);
    }
}

// --- a repository on GitHub
// ------------------------------------------------------------------------------------

struct ListRow {
    u32 number;
    Str title, author;
    i64 updated;
    bool draft;
    u32 comments;
};

static void list_load(Page *p, u8 section) {
    ListView *lv = p->lv;
    lv->section = section;
    lv->loading = true;
    lv->loaded = false;
    lv->error[0] = 0;
    lv->count = 0;
    lv->job = job_get(fmt("/repos/%s/%s/%s?state=open&per_page=100&sort=updated&direction=desc",
                          p->owner, p->repo, section == RS_PULLS ? "pulls" : "issues"));
}

static void list_answer(ListView *lv, Job *j) {
    lv->loading = false;
    lv->loaded = true;
    if (lv->arena) arena_free(lv->arena);
    lv->arena = j->arena;
    if (!j->ok) {
        copy_str(lv->error, sizeof lv->error, j->err.len ? j->err : S("no answer"));
        return;
    }
    Str err;
    JsonValue *v = json_parse(lv->arena, j->out, &err);
    u32 n = v ? v->item_count : 0;
    lv->rows = arena_alloc_n(lv->arena, struct ListRow, n + 1);
    for (u32 i = 0; i < n; i++) {
        JsonValue *e = v->items[i];
        // The list of issues holds the pull requests too.
        if (lv->section == RS_ISSUES && json_get(e, "pull_request")) continue;
        i64 t = 0;
        hosting_time_parse(json_str(json_get(e, "updated_at"), S("")), &t);
        lv->rows[lv->count++] =
            (struct ListRow){.number = (u32)json_int(json_get(e, "number"), 0),
                             .title = json_str(json_get(e, "title"), S("")),
                             .author = json_str(json_path(e, "user.login"), S("")),
                             .updated = t,
                             .draft = json_bool(json_get(e, "draft"), false),
                             .comments = (u32)json_int(json_get(e, "comments"), 0)};
    }
}

static void list_view(Page *p, RectF r, u8 section) {
    if (!p->lv) {
        p->lv = calloc(1, sizeof *p->lv);
        ASSERT(p->lv);
    }
    ListView *lv = p->lv;
    if ((!lv->loaded && !lv->loading) || lv->section != section) list_load(p, section);
    if (lv->job) {
        Job *j = job_take(lv->job);
        if (j) {
            lv->job = 0;
            list_answer(lv, j);
        }
    }
    bool pulls = section == RS_PULLS;
    f32 x = r.x + px(20), w = MIN(r.w - px(40), px(980));
    if (lv->loading) {
        draw_text(F_UI, S("Fetching\xe2\x80\xa6"), x, r.y + px(14), T.dim);
        return;
    }
    if (lv->error[0]) {
        text_wrap(F_UI, CS(fmt("The list could not be fetched: %s", lv->error)), x, r.y + px(14), w,
                  T.red);
        f32 bx = x;
        if (ui_button(&bx, r.y + px(64), "Try again", 0, 0, BTN_PLAIN)) list_load(p, section);
        return;
    }
    clip_push(r);
    f32 row = px(40);
    u32 n = lv->count;
    list_keys(&lv->cursor, n, &lv->scroll, row, r.h);
    int open = -1;
    bool new_tab = false;
    if (n && (ui_key(KEY_ENTER, 0) || ui_key(KEY_ENTER, MOD_CMD))) {
        open = (int)lv->cursor;
        new_tab = g.ev.mods & MOD_CMD;
    }
    f32 content = row * (f32)n + px(40);
    ui_scroll(r, content, &lv->scroll);
    if (!n)
        draw_text(F_UI, pulls ? S("No open pull requests.") : S("No open issues."), x, r.y + px(14),
                  T.dim);
    for (u32 i = (u32)MAX(0, lv->scroll / row); i < n; i++) {
        f32 y = r.y + px(12) + (f32)i * row - lv->scroll;
        if (y > r.y + r.h) break;
        const struct ListRow *e = &lv->rows[i];
        RectF rr = {x, y, w, row - px(4)};
        if (i == lv->cursor)
            draw_box(rr, T.sel, px(8), px(1), T.accent);
        else if (ui_hover(rr))
            draw_box(rr, T.hover, px(8), 0, T.hover);
        draw_icon(pulls ? (e->draft ? IC_DRAFT : IC_PULL) : IC_ISSUE, rr.x + px(12), rr.y + px(10),
                  px(16), e->draft ? T.dim : T.green);
        const char *meta = fmt("#%u \xc2\xb7 %.*s \xc2\xb7 %s", e->number, STR_ARG(e->author),
                               time_ago(e->updated));
        f32 mw = text_w(F_SMALL, CS(meta));
        draw_text(F_UI, text_fit(F_UI, e->title, rr.w - mw - px(70)), rr.x + px(38), rr.y + px(9),
                  T.text);
        draw_text(F_SMALL, CS(meta), rr.x + rr.w - mw - px(12), rr.y + px(11), T.dim);
        if (ui_click(rr)) {
            open = (int)i;
            new_tab = nav_new_tab_click();
            lv->cursor = i;
        }
    }
    ui_scrollbar(r, content, lv->scroll);
    clip_pop();
    if (open >= 0)
        nav_item(p->owner, p->repo, lv->rows[open].number, pulls ? IT_PULL : IT_ISSUE,
                 SEC_DISCUSSION, new_tab);
}

static void readme_load(Page *p, const char *dir, const char *rev, bool worktree) {
    static const char *names[] = {"README.md",  "readme.md",  "Readme.md",     "README",
                                  "README.txt", "README.rst", "docs/README.md"};
    if (p->readme_arena) arena_free(p->readme_arena);
    p->readme_arena = arena_new(KB(64));
    p->readme = S("");
    p->readme_loaded = true;
    for (u32 i = 0; i < ARRAY_LEN(names); i++) {
        Str out, err;
        bool ok;
        if (worktree) {
            ok = os_read_file(p->readme_arena, fmt("%s/%s", dir, names[i]), &out);
        } else {
            const char *args[] = {"show", "--end-of-options", fmt("%s:%s", rev, names[i]), NULL};
            ok = repo_git(p->readme_arena, dir, &out, &err, args);
        }
        if (ok && out.len) {
            p->readme = out.len > KB(200) ? str_sub(out, 0, KB(200)) : out;
            return;
        }
    }
}

// The diff of one commit, in a page of its own.
static void range_view(Page *p, RectF r, const char *dir, const char *key) {
    DiffSpec spec = {0};
    snprintf(spec.dir, sizeof spec.dir, "%s", dir);
    snprintf(spec.old_rev, sizeof spec.old_rev, "%s", p->range_old);
    snprintf(spec.new_rev, sizeof spec.new_rev, "%s", p->range_new);
    if (!p->dv) {
        p->dv = dv_new();
        p->dv->filter = FILTER_ALL;
        dv_set_spec(p->dv, &spec, key);
    }
    dv_view(p->dv, r, NULL, p);
}

void repo_view(Page *p, RectF r) {
    static const char *names[] = {"Home", "Files", "Commits", "Pull requests", "Issues"};
    bool commit = p->range_old[0] != 0;
    int clicked;
    f32 y = page_crumbs(r, fmt("%s/%s", p->owner, p->repo), names[MIN(p->section, 4)],
                        commit ? p->range_title : NULL, &clicked);
    if (clicked == 0) {
        nav_repo(p->owner, p->repo, RS_HOME, nav_new_tab_click());
        return;
    }
    if (clicked == 1) {
        g.overlay = OV_GOTO;
        g.goto_new_tab = false;
    }
    {
        f32 bx = r.x + r.w - px(16) - ui_button_w("Open on GitHub", 0, 0);
        if (ui_button(&bx, r.y + px(8), "Open on GitHub", 0, 0, BTN_GHOST))
            open_url(fmt("https://github.com/%s/%s", p->owner, p->repo));
    }
    f32 tx = r.x + px(14);
    if (!commit) {
        for (u8 i = 0; i < 5; i++)
            if (ui_tab(&tx, y, names[i], p->section == i, 0, 0, -1)) p->section = i;
        y += px(36);
    }
    draw_rect((RectF){r.x, y, r.w, MAX(1, px(1))}, T.border);
    RectF body = {r.x, y + 1, r.w, r.y + r.h - y - 1};
    bool needs_clone = commit || p->section <= RS_COMMITS;
    char dir[1024];
    repo_clone_dir(p->owner, p->repo, dir, sizeof dir);
    if (needs_clone && !repo_is_cloned(p->owner, p->repo)) {
        const char *err = sync_clone_error(p->owner, p->repo);
        f32 x = body.x + px(24), by = body.y + px(24);
        if (sync_cloning(p->owner, p->repo)) {
            draw_text(F_UI, CS(fmt("Fetching %s/%s\xe2\x80\xa6", p->owner, p->repo)), x, by, T.dim);
        } else if (err[0]) {
            text_wrap(F_UI, CS(fmt("The repository could not be fetched: %s", err)), x, by,
                      body.w - px(48), T.red);
            f32 bx = x;
            if (ui_button(&bx, by + px(50), "Try again", 0, 0, BTN_PLAIN))
                sync_ensure_clone(p->owner, p->repo, true);
        } else if (!p->fetch_tried) {
            p->fetch_tried = true;
            sync_ensure_clone(p->owner, p->repo, true);
        } else {
            f32 bx = x;
            draw_text(F_UI, S("Rev keeps a copy of a repository to show its files."), x, by, T.dim);
            if (ui_button(&bx, by + px(32), "Fetch the repository", 0, 0, BTN_PRIMARY))
                sync_ensure_clone(p->owner, p->repo, true);
        }
        return;
    }
    const char *rev = p->range_new[0] && !commit ? p->range_new : "HEAD";
    if (commit) {
        range_view(p, body, dir, fmt("%s/%s@%s", p->owner, p->repo, p->range_new));
        return;
    }
    clip_push(body);
    switch (p->section) {
    case RS_HOME: {
        if (!p->readme_loaded) readme_load(p, dir, rev, false);
        f32 w = MIN(body.w - px(48), px(860));
        f32 x = body.x + px(24);
        ui_scroll(body, p->scroll2, &p->scroll);
        f32 cy = body.y + px(20) - p->scroll;
        cy += draw_text_bold(F_BIG, CS(fmt("%s/%s", p->owner, p->repo)), x, cy, T.text) * 0;
        cy += fm(F_BIG).line_height + px(14);
        if (p->readme.len)
            cy += md_draw(p->readme, x, cy, w);
        else
            draw_text(F_UI, S("This repository has no README."), x, cy, T.dim);
        p->scroll2 = cy + p->scroll - body.y + px(60);
        ui_scrollbar(body, p->scroll2, p->scroll);
        if (ui_key('d', MOD_CTRL)) p->scroll += body.h / 2;
        if (ui_key('u', MOD_CTRL)) p->scroll -= body.h / 2;
        if (ui_key('j', 0)) p->scroll += px(60);
        if (ui_key('k', 0)) p->scroll -= px(60);
        break;
    }
    case RS_FILES:
        files_view(p, body, dir, rev, false);
        break;
    case RS_COMMITS:
        commits_view(p, body, dir, rev, false);
        break;
    default:
        list_view(p, body, p->section);
        break;
    }
    clip_pop();
}

// --- a local repository
// ------------------------------------------------------------------------------------------

static Str git_line(const char *dir, const char *const *args) {
    Str out = S(""), err;
    if (!repo_git(g.frame, dir, &out, &err, args)) return S("");
    return str_trim(out);
}

// --- a pull request for the branch
// ------------------------------------------------------------------------------

// Fills the dialog from the worktree: where its remote is, whether the branch is on GitHub, and
// a title and a description as GitHub would propose them.
static void new_pull_open(Page *p) {
    NewPull *np = &g.new_pull;
    np->owner[0] = np->repo[0] = np->problem[0] = 0;
    np->unpushed = 0;
    np->draft = false;
    snprintf(np->head, sizeof np->head, "%s", p->branch);
    const char *u[] = {"remote", "get-url", "origin", NULL};
    Str url = git_line(p->path, u);
    if (!gh_remote_repo(url, np->owner, sizeof np->owner, np->repo, sizeof np->repo)) {
        snprintf(np->problem, sizeof np->problem, "%s",
                 url.len ? "The remote origin is not a repository of github.com."
                         : "This repository has no remote named origin.");
    } else {
        const char *ref = fmt("refs/remotes/origin/%s", p->branch);
        const char *v[] = {"rev-parse", "--verify", "-q", "--end-of-options", ref, NULL};
        if (!git_line(p->path, v).len) {
            snprintf(np->problem, sizeof np->problem,
                     "The branch %s is not on GitHub yet. Push it first: git push -u origin %s",
                     p->branch, p->branch);
        } else {
            const char *c[] = {"rev-list", "--count", "--end-of-options", fmt("%s..HEAD", ref),
                               NULL};
            np->unpushed = (u32)strtoul(str_cstr(g.frame, git_line(p->path, c)), NULL, 10);
        }
    }
    // The base: what the review compares with, as a branch of GitHub.
    Str base = CS(p->base);
    if (str_starts_with(base, S("origin/"))) base = str_sub(base, 7, base.len);
    if (str_eq(base, S("HEAD")) || !base.len) base = S("main");
    te_set(&np->base, base);
    // One commit gives its message; several, the branch's name.
    const char *n[] = {"rev-list", "--count", "--end-of-options", fmt("%s..HEAD", p->base), NULL};
    u32 commits = (u32)strtoul(str_cstr(g.frame, git_line(p->path, n)), NULL, 10);
    Str title = S(""), body = S("");
    if (commits == 1) {
        const char *t[] = {"log", "-1", "--format=%s", NULL};
        const char *b[] = {"log", "-1", "--format=%b", NULL};
        title = git_line(p->path, t);
        body = git_line(p->path, b);
    } else {
        char *name = (char *)str_cstr(g.frame, CS(p->branch));
        for (char *c2 = name; *c2; c2++)
            if (*c2 == '-' || *c2 == '_') *c2 = ' ';
        if (*name) *name = (char)toupper((u8)*name);
        title = CS(name);
    }
    te_set(&np->title, title);
    te_set(&np->body, body);
    g.overlay = OV_NEW_PULL;
    ui_focus(ui_id("new-pull", 0));
}

void new_pull_dialog(void) {
    NewPull *np = &g.new_pull;
    f32 w = MIN(px(640), (f32)g.w - px(40));
    f32 h = MAX(np->dialog_h, px(200));
    RectF r = {((f32)g.w - w) / 2, MAX(px(60), ((f32)g.h - h) / 2 - px(40)), w, h};
    draw_rect((RectF){0, 0, (f32)g.w, (f32)g.h}, T.shadow);
    draw_box(r, T.raised, px(10), px(1), T.border);
    u64 ids[3] = {ui_id("new-pull", 0), ui_id("new-pull", 1), ui_id("new-pull", 2)};
    bool typing = g.focus == ids[0] || g.focus == ids[1] || g.focus == ids[2];
    if ((!typing && ui_key_any_focus(KEY_ESCAPE, 0)) ||
        (g.ev.kind == EV_MOUSE_DOWN && !rect_contains(r, g.ev.x, g.ev.y))) {
        ui_use();
        g.overlay = OV_NONE;
        g.focus = 0;
        g.dirty = true;
        return;
    }
    f32 x = r.x + px(20), y = r.y + px(16), iw = w - px(40);
    draw_text_bold(F_BIG, S("Create pull request"), x, y, T.text);
    y += px(36);
    f32 lx = draw_text(F_UI, CS(fmt("%s/%s", np->owner[0] ? np->owner : "?", np->repo)), x,
                       y + px(6), T.dim);
    lx = draw_text(F_MONO, CS(np->head), lx + px(10), y + px(5), T.accent);
    lx = draw_text(F_UI, S("into"), lx + px(8), y + px(6), T.dim) + px(8);
    // Enter in a field of one line creates, as Cmd Enter does in the description.
    bool create = te_field(&np->base, ids[1],
                           (RectF){lx, y, MAX(px(120), x + iw - lx), ui_button_h()}, "main", false);
    y += ui_button_h() + px(14);
    if (np->problem[0]) {
        y += text_wrap(F_UI, CS(np->problem), x, y, iw, T.red) + px(14);
    } else {
        if (te_field(&np->title, ids[0], (RectF){x, y, iw, ui_button_h()}, "Title", false))
            create = true;
        y += ui_button_h() + px(10);
        f32 ah;
        if (te_area(&np->body, ids[2], x, y, iw, 6,
                    "Description. Markdown; Cmd P previews, Cmd Enter creates.", &ah, false))
            create = true;
        y += ah + px(10);
        if (ui_checkbox(x, y + px(2), np->draft ? 1 : 0)) np->draft = !np->draft;
        RectF dr = {x + px(22), y, text_w(F_UI, S("Create as a draft")), px(20)};
        draw_text(F_UI, S("Create as a draft"), dr.x, y, T.text);
        if (ui_click(dr)) np->draft = !np->draft;
        y += px(28);
        if (np->unpushed)
            y += text_wrap(
                     F_SMALL,
                     CS(fmt("%u commit%s of this branch %s not on GitHub yet: the pull "
                            "request will not have %s until you push.",
                            np->unpushed, np->unpushed == 1 ? "" : "s",
                            np->unpushed == 1 ? "is" : "are", np->unpushed == 1 ? "it" : "them")),
                     x, y, iw, T.yellow) +
                 px(8);
    }
    f32 bx = x;
    Str title = str_trim(te_str(&np->title)), base = str_trim(te_str(&np->base));
    bool ready = !np->problem[0] && title.len && base.len;
    if (!np->problem[0] && ui_button(&bx, y, "Create pull request", KEY_ENTER, MOD_CMD,
                                     ready ? BTN_PRIMARY : BTN_PLAIN))
        create = true;
    if (ui_button(&bx, y, np->problem[0] ? "Close" : "Cancel", 0, 0, BTN_GHOST)) {
        g.overlay = OV_NONE;
        g.focus = 0;
        return;
    }
    if (!np->problem[0] && !ready)
        draw_text(F_SMALL, S("A title and a base are needed."), bx + px(4), y + px(6), T.faint);
    y += ui_button_h() + px(16);
    np->dialog_h = y - r.y;
    if (create && ready) {
        Item where = {0};
        snprintf(where.owner, sizeof where.owner, "%s", np->owner);
        snprintf(where.repo, sizeof where.repo, "%s", np->repo);
        OutEntry *e = outbox_add(OUT_CREATE_PULL, &where);
        free(e->title);
        e->title = strdup(str_cstr(g.frame, title));
        free(e->body);
        e->body = strdup(str_cstr(g.frame, str_trim(te_str(&np->body))));
        snprintf(e->head, sizeof e->head, "%s", np->head);
        copy_str(e->base, sizeof e->base, base);
        e->event = np->draft;
        if (!outbox_push(e)) return;
        g.overlay = OV_NONE;
        g.focus = 0;
        ui_toast("Creating the pull request in the background");
    }
}

static void local_refresh(Page *p) {
    const char *b[] = {"rev-parse", "--abbrev-ref", "HEAD", NULL};
    Str branch = git_line(p->path, b);
    if (!branch.len) {
        // Before the first commit HEAD is no revision yet, and still names its branch.
        const char *unborn[] = {"symbolic-ref", "--short", "-q", "HEAD", NULL};
        branch = git_line(p->path, unborn);
    }
    copy_str(p->branch, sizeof p->branch, branch.len ? branch : S("HEAD"));
    if (p->base[0]) return;
    // What the branch is compared with, until the person says: the main branch when this is
    // another one, else only what is not committed.
    const char *o[] = {"symbolic-ref", "--short", "-q", "refs/remotes/origin/HEAD", NULL};
    Str main_branch = git_line(p->path, o);
    static const char *guesses[] = {"main", "master", "develop"};
    for (u32 i = 0; !main_branch.len && i < ARRAY_LEN(guesses); i++) {
        const char *v[] = {"rev-parse", "--verify", "-q", "--end-of-options", guesses[i], NULL};
        if (git_line(p->path, v).len) main_branch = CS(guesses[i]);
    }
    Str short_main = main_branch;
    if (str_starts_with(short_main, S("origin/")))
        short_main = str_sub(short_main, 7, short_main.len);
    if (main_branch.len && !str_eq(short_main, CS(p->branch)))
        copy_str(p->base, sizeof p->base, main_branch);
    else
        snprintf(p->base, sizeof p->base, "HEAD");
}

static const char *agent_prompt(void) {
    return "Run `rev agent` for instructions (if you haven't), then listen for my comments in "
           "the background.";
}

static const char *thread_text(const LocalThread *t) {
    ByteBuf out = {0};
    const char *head = t->line ? fmt("%s:%u\n", t->path, t->line) : fmt("%s\n", t->path);
    array_append(&out, (const u8 *)head, strlen(head));
    if (t->quote[0]) {
        const char *q = fmt("> %s\n", t->quote);
        array_append(&out, (const u8 *)q, strlen(q));
    }
    for (usize i = 0; i < t->comments.len; i++) {
        const char *c = fmt("%s: %s\n", t->comments.items[i].author, t->comments.items[i].body);
        array_append(&out, (const u8 *)c, strlen(c));
    }
    array_push(&out, 0);
    const char *s = str_cstr(g.frame, CS((char *)out.items));
    array_free(&out);
    return s;
}

static u32 open_threads(const LocalThreads *lt) {
    u32 n = 0;
    for (usize i = 0; i < lt->threads.len; i++)
        if (!lt->threads.items[i].resolved) n++;
    return n;
}

// The two changes the Discussion makes to a thread. After either, the threads were read again
// from their file: a LocalThread from before is gone. False when the change was not saved.
static bool local_resolve(Page *p, u64 id, bool resolved) {
    LocalThreads *lt = &p->threads;
    if (!local_threads_begin(lt, p->path)) return false;
    LocalThread *t = local_thread_find(lt, id);
    if (t) {
        t->resolved = resolved;
        t->resolved_at = g.now;
    }
    return local_threads_commit(lt);
}

static bool local_reply(Page *p, u64 id, const char *body) {
    LocalThreads *lt = &p->threads;
    if (!local_threads_begin(lt, p->path)) return false;
    LocalThread *t = local_thread_find(lt, id);
    if (t) {
        local_thread_reply(lt, t, "you", body);
        t->resolved = false;
    }
    return local_threads_commit(lt);
}

static void local_discussion(Page *p, RectF r) {
    LocalThreads *lt = &p->threads;
    u32 open_n = open_threads(lt), done_n = (u32)lt->threads.len - open_n;
    f32 x = r.x + px(24), w = MIN(r.w - px(48), px(860));
    f32 tx = x - px(10), ty = r.y + px(10);
    if (ui_tab(&tx, ty, "Open", p->disc_filter == 0, 0, 0, (int)open_n))
        p->disc_filter = 0, p->scroll = 0;
    if (ui_tab(&tx, ty, "Resolved", p->disc_filter == 1, 0, 0, (int)done_n))
        p->disc_filter = 1, p->scroll = 0;
    RectF body = {r.x, r.y + px(48), r.w, r.h - px(48)};
    clip_push(body);
    ui_scroll(body, p->scroll2, &p->scroll);
    if (ui_key('d', MOD_CTRL)) p->scroll += body.h / 2;
    if (ui_key('u', MOD_CTRL)) p->scroll -= body.h / 2;
    if (ui_key('j', 0)) p->scroll += px(80);
    if (ui_key('k', 0)) p->scroll -= px(80);
    f32 y = body.y + px(8) - p->scroll;
    u32 shown = 0;
    u64 reply_id = ui_id("local-reply", (u64)(usize)p);
    for (usize i = 0; i < lt->threads.len; i++) {
        LocalThread *t = &lt->threads.items[i];
        if (t->resolved != (p->disc_filter == 1)) continue;
        shown++;
        TComment *cs = arena_alloc_n(g.frame, TComment, t->comments.len + 1);
        for (usize k = 0; k < t->comments.len; k++)
            cs[k] = (TComment){.author = CS(t->comments.items[k].author),
                               .body = CS(t->comments.items[k].body),
                               .time = t->comments.items[k].time,
                               .is_new = false,
                               .sending = false,
                               .github = false};
        ThreadView tv = {.id = t->id,
                         .path = CS(t->path),
                         .line = t->line,
                         .resolved = t->resolved,
                         .show_path = true,
                         .can_resolve = true,
                         .local = true,
                         .comments = cs,
                         .count = (u32)t->comments.len};
        int action;
        if (t->commit[0])
            draw_text(F_SMALL, CS(fmt("on commit %.7s", t->commit)), x + px(4), y, T.faint),
                y += px(18);
        y += thread_draw(&tv, x, y, w, &action) + px(4);
        if (!t->resolved) {
            f32 bx = x + px(4);
            RectF br = {bx, y, text_w(F_SMALL, S("Copy and resolve")) + px(16), px(24)};
            bool hov = ui_hover(br);
            draw_box(br, hov ? T.hover : T.bg, px(6), px(1), T.border);
            draw_text(F_SMALL, S("Copy and resolve"), br.x + px(8), br.y + px(4),
                      hov ? T.text : T.dim);
            if (ui_click(br)) {
                clipboard_set(CS(thread_text(t)));
                if (local_resolve(p, t->id, true)) ui_toast("Copied and resolved");
                break;
            }
            y += px(30);
        }
        if (action == TA_REPLY) {
            p->reply_thread = t->id;
            te_set(&p->reply, S(""));
            ui_focus(reply_id);
        } else if (action == TA_RESOLVE) {
            local_resolve(p, t->id, !t->resolved);
            break;
        } else if (action == TA_OPEN) {
            Page *np = page_like(p, LS_REVIEW, 0, NULL);
            if (t->commit[0]) {
                snprintf(np->range_old, sizeof np->range_old, "%s^", t->commit);
                snprintf(np->range_new, sizeof np->range_new, "%s", t->commit);
                snprintf(np->range_title, sizeof np->range_title, "%.7s", t->commit);
            }
            snprintf(np->goto_path, sizeof np->goto_path, "%s", t->path);
            np->goto_line = t->line;
            nav_to(np, nav_new_tab_click());
            clip_pop();
            return;
        }
        if (p->reply_thread == t->id) {
            f32 ah;
            bool send = te_area(&p->reply, reply_id, x + px(16), y, w - px(16), 3,
                                "Reply\xe2\x80\xa6", &ah, false);
            y += ah + px(6);
            f32 bx = x + px(16);
            if (ui_button(&bx, y, "Reply", KEY_ENTER, MOD_CMD, BTN_PRIMARY) || send) {
                Str body_text = str_trim(te_str(&p->reply));
                // A reply that could not be saved stays in its field.
                if (!body_text.len || local_reply(p, t->id, str_cstr(g.frame, body_text))) {
                    p->reply_thread = 0;
                    g.focus = 0;
                }
                break;
            }
            if (ui_button(&bx, y, "Cancel", KEY_ESCAPE, 0, BTN_GHOST) ||
                (g.focus != reply_id && ui_key_any_focus(KEY_ESCAPE, 0))) {
                p->reply_thread = 0;
                g.focus = 0;
            }
            y += ui_button_h() + px(10);
        }
        y += px(12);
    }
    if (!shown) {
        Str msg = p->disc_filter ? S("Nothing resolved yet.")
                                 : S("No comments. Shift C on a line of the Review starts one.");
        draw_text(F_UI, msg, x, y + px(10), T.dim);
    }
    p->scroll2 = y + p->scroll - body.y + px(60);
    ui_scrollbar(body, p->scroll2, p->scroll);
    clip_pop();
}

void local_view(Page *p, RectF r) {
    static const char *names[] = {"Review", "Files", "Commits", "Discussion"};
    bool commit = p->range_new[0] != 0;
    LocalThreads *lt = &p->threads;

    // What changes outside: the branch, the comments, the agent.
    if (g.now - p->local_poll >= 2) {
        p->local_poll = g.now;
        local_refresh(p);
        if (p->dv && !commit && !p->dv->loading && !p->dv->composing && !p->dv->editing &&
            g.now - p->dv->loaded_at >= 2)
            dv_reload(p->dv);
    }
    if (local_threads_load(lt, p->path)) g.dirty = true;
    bool listening = local_agent_listening(p->path);
    if (listening != p->was_listening) {
        p->was_listening = listening;
        g.dirty = true;
    }
    if (lt->review_requested && !p->request_seen) {
        p->request_seen = true;
        if (g.settings.notifications && !window_has_focus(g.window))
            window_notify(g.window, "Review requested",
                          lt->request_note[0] ? lt->request_note
                                              : "An agent asks for your review.");
    }
    if (!lt->review_requested) p->request_seen = false;

    const char *name = strrchr(p->path, '/');
    name = name && name[1] ? name + 1 : p->path;
    int clicked;
    f32 y =
        page_crumbs(r, name, names[MIN(p->section, 3)], commit ? p->range_title : NULL, &clicked);
    if (clicked == 0) {
        if (commit || nav_new_tab_click()) {
            nav_to(page_like(p, LS_REVIEW, 0, NULL), nav_new_tab_click());
            return;
        }
        p->section = LS_REVIEW;
    }
    if (clicked == 1) {
        g.overlay = OV_GOTO;
        g.goto_new_tab = false;
    }

    // The agent, on the right.
    {
        f32 bx = r.x + r.w - px(16);
        f32 by = r.y + px(8);
        bx -= ui_button_w("Agent", 'a', MOD_SHIFT);
        f32 at = bx;
        if (ui_button(&at, by, "Agent", 'a', MOD_SHIFT, p->agent_open ? BTN_ACTIVE : BTN_GHOST)) {
            agent_toggle(p);
            return;
        }
        bx -= px(8);
        if (listening) {
            bx -= ui_button_w("Disconnect", 0, 0);
            f32 t = bx;
            if (ui_button(&t, by, "Disconnect", 0, 0, BTN_GHOST)) {
                local_agent_disconnect(p->path);
                ui_toast("The agent was told to stop listening");
            }
            Str lbl = S("Agent listening");
            bx -= text_w(F_UI, lbl) + px(14);
            draw_text(F_UI, lbl, bx, by + px(6), T.green);
            bx -= px(16);
            draw_box((RectF){bx + px(2), by + px(11), px(8), px(8)}, T.green, px(4), 0, T.green);
        } else {
            bx -= ui_button_w("Connect agent", 0, 0);
            f32 t = bx;
            RectF tip = {bx, by, ui_button_w("Connect agent", 0, 0), ui_button_h()};
            ui_tip(tip, "Copies a prompt: paste it to a coding agent running in this folder");
            if (ui_button(&t, by, "Connect agent", 0, 0, BTN_PLAIN)) {
                clipboard_set(CS(agent_prompt()));
                ui_toast("Prompt copied: paste it to your agent");
            }
            draw_icon(IC_AGENT, bx - px(22), by + px(6), px(16), T.dim);
        }
    }

    // The branch, and what it is compared with.
    f32 x = r.x + px(20);
    if (!commit) {
        draw_icon(IC_BRANCH, x, y + px(5), px(15), T.dim);
        f32 cx = draw_text(F_UI, CS(p->branch[0] ? p->branch : "(no branch)"), x + px(22),
                           y + px(4), T.text);
        cx = draw_text(F_UI, S("since"), cx + px(8), y + px(4), T.dim) + px(6);
        const char *base = strcmp(p->base, "HEAD") == 0 ? "last commit" : p->base;
        if (ui_button(&cx, y, base, 0, 0, BTN_PLAIN)) {
            g.overlay = OV_BASE;
            te_set(&g.launcher, S(""));
            g.launcher_cursor = 0;
        }
        // A branch reviewed against another can become a pull request.
        if (p->branch[0] && strcmp(p->branch, "HEAD") != 0 && strcmp(p->base, "HEAD") != 0) {
            cx += px(8);
            bool waiting = false;
            for (usize i = 0; i < g.outbox.len && !waiting; i++)
                waiting = g.outbox.items[i]->kind == OUT_CREATE_PULL &&
                          !strcmp(g.outbox.items[i]->head, p->branch);
            if (waiting)
                draw_text(F_SMALL, S("Creating the pull request\xe2\x80\xa6"), cx, y + px(6),
                          T.yellow);
            else if (ui_button(&cx, y, "Create pull request", 'p', MOD_SHIFT, BTN_GHOST))
                new_pull_open(p);
        }
        y += ui_button_h() + px(8);
    }
    if (lt->review_requested) {
        RectF br = {r.x + px(16), y, r.w - px(32), px(36)};
        draw_box(br, color_alpha(T.accent, 0.14f), px(8), px(1), T.accent);
        draw_icon(IC_AGENT, br.x + px(12), br.y + px(10), px(16), T.accent);
        f32 bx = br.x + br.w - ui_button_w("Dismiss", 0, 0) - px(6);
        const char *msg = lt->request_note[0]
                              ? fmt("The agent asks for your review: %s", lt->request_note)
                              : "The agent asks for your review.";
        draw_text(F_UI, text_fit(F_UI, CS(msg), bx - br.x - px(50)), br.x + px(36), br.y + px(8),
                  T.text);
        if (ui_button(&bx, br.y + px(4), "Dismiss", 0, 0, BTN_GHOST)) {
            if (local_threads_begin(lt, p->path)) {
                lt->review_requested = false;
                lt->request_note[0] = 0;
                local_threads_commit(lt);
            }
        }
        y += px(44);
    }
    if (!commit) {
        f32 tx = r.x + px(14);
        u32 total = 0, left = p->dv ? dv_unreviewed(p->dv, &total) : 0;
        for (u8 i = 0; i < 4; i++) {
            int count = i == LS_REVIEW && p->dv && p->dv->diff ? (int)left
                        : i == LS_DISCUSSION                   ? (int)open_threads(lt)
                                                               : -1;
            if (ui_tab(&tx, y, names[i], p->section == i, 0, 0, count)) p->section = i;
        }
        y += px(36);
    }
    draw_rect((RectF){r.x, y, r.w, MAX(1, px(1))}, T.border);
    RectF body = {r.x, y + 1, r.w, r.y + r.h - y - 1};

    if (commit) {
        if (p->goto_path[0] && p->dv) {
            snprintf(p->dv->pending_path, sizeof p->dv->pending_path, "%s", p->goto_path);
            p->dv->pending_line = p->goto_line;
            p->goto_path[0] = 0;
        }
        range_view(p, body, p->path, fmt("local:%s@%s", p->path, p->range_new));
        return;
    }
    clip_push(body);
    switch (p->section) {
    case LS_REVIEW: {
        DiffSpec spec = {0};
        snprintf(spec.dir, sizeof spec.dir, "%s", p->path);
        snprintf(spec.old_rev, sizeof spec.old_rev, "%s", p->base[0] ? p->base : "HEAD");
        spec.merge_base = strcmp(spec.old_rev, "HEAD") != 0;
        // The progress belongs to the worktree and its branch.
        const char *key = fmt("local:%s:%s", p->path, p->branch);
        if (!p->dv) {
            p->dv = dv_new();
            dv_set_spec(p->dv, &spec, key);
        } else if (strcmp(p->dv->spec.old_rev, spec.old_rev) != 0) {
            spec.full = p->dv->spec.full;
            dv_set_spec(p->dv, &spec, key);
        } else {
            // Another branch was checked out: its own marks, not those of the one before.
            dv_set_store(p->dv, key);
        }
        if (p->goto_path[0]) {
            snprintf(p->dv->pending_path, sizeof p->dv->pending_path, "%s", p->goto_path);
            p->dv->pending_line = p->goto_line;
            p->dv->filter = FILTER_ALL;
            p->goto_path[0] = 0;
        }
        if (p->dv->error[0] && !p->dv->diff) {
            text_wrap(F_UI, CS(fmt("The changes could not be read: %s", p->dv->error)),
                      body.x + px(24), body.y + px(24), body.w - px(48), T.red);
            break;
        }
        dv_view(p->dv, body, NULL, p);
        break;
    }
    case LS_FILES:
        files_view(p, body, p->path, "", true);
        break;
    case LS_COMMITS:
        commits_view(p, body, p->path, "HEAD", false);
        break;
    default:
        local_discussion(p, body);
        break;
    }
    clip_pop();
}
