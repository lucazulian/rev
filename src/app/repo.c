// repo: git for Rev: running it, the clones Rev keeps, diffs read into files, hunks and
// lines, and a small lexer for coloring code.
#include "app/app.h"

#include "base/base64.h"
#include "platform/os.h"
#include "workspace/git.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

static bool git_measured(Arena *arena, const char *dir, Str *out, Str *err, const char *const *args,
                         const char *const *env) {
    u32 n = 0;
    while (args[n]) n++;
    const char **argv = arena_alloc_n(arena, const char *, n + 3);
    argv[0] = "-c";
    argv[1] = "core.quotepath=false";
    memcpy(argv + 2, args, n * sizeof *args);
    // Measured by the command's first word (diff, fetch...), never by a path.
    char name[TEL_NAME_MAX] = "git";
    bool word = n > 0 && args[0][0] && strlen(args[0]) < 24;
    for (const char *c = n ? args[0] : ""; word && *c; c++) word = *c == '-' || islower((u8)*c);
    if (word) snprintf(name, sizeof name, "git %s", args[0]);
    u64 began = tel_now();
    GitResult r = git_run_env(arena, dir, argv, env);
    tel_record_since(TEL_GIT, name, began);
    if (r.code != 0) tel_count(TEL_GIT, "commands that failed", 1);
    if (out) *out = r.out;
    if (err) *err = r.err;
    return r.code == 0;
}

bool repo_git(Arena *arena, const char *dir, Str *out, Str *err, const char *const *args) {
    return git_measured(arena, dir, out, err, args, NULL);
}

// The token reaches git through the environment of this one git, never the command line, and
// never Rev's own environment: an editor, an agent or an MCP server started by Rev would
// inherit it.
bool repo_git_auth(Arena *arena, const char *token, const char *dir, Str *out, Str *err,
                   const char *const *args) {
    const char *env[5];
    u32 n = 0;
    env[n++] = "GIT_TERMINAL_PROMPT=0";
    if (token && *token) {
        Str b64 = base64_encode(arena, str_fmt(arena, "x-access-token:%s", token));
        env[n++] = "GIT_CONFIG_COUNT=1";
        env[n++] = "GIT_CONFIG_KEY_0=http.https://github.com/.extraheader";
        env[n++] = str_fmt(arena, "GIT_CONFIG_VALUE_0=Authorization: Basic %.*s", STR_ARG(b64)).ptr;
    }
    env[n] = NULL;
    return git_measured(arena, dir, out, err, args, env);
}

void repo_clone_dir(const char *owner, const char *repo, char *out, usize cap) {
    snprintf(out, cap, "%s/repos/%s/%s.git", g.data_dir, owner, repo);
    for (char *c = out + strlen(g.data_dir); *c; c++) *c = (char)tolower((u8)*c);
}

bool repo_is_cloned(const char *owner, const char *repo) {
    char dir[1024], head[1100];
    repo_clone_dir(owner, repo, dir, sizeof dir);
    snprintf(head, sizeof head, "%s/HEAD", dir);
    return os_file_info(head).exists;
}

bool repo_top(const char *path, char *out, usize cap) {
    Arena *a = arena_new(KB(16));
    Str o, e;
    const char *args[] = {"rev-parse", "--show-toplevel", NULL};
    bool ok = os_file_info(path).is_dir && repo_git(a, path, &o, &e, args);
    if (ok) {
        o = str_trim(o);
        ok = o.len > 0 && o.len < cap;
        if (ok) copy_str(out, cap, o);
    }
    arena_free(a);
    return ok;
}

// --- reading a diff
// -------------------------------------------------------------------------------

static Str next_line(Str *s) {
    usize n = str_find_char(*s, '\n');
    Str line;
    if (n == STR_NPOS) {
        line = *s;
        *s = S("");
    } else {
        line = str_sub(*s, 0, n);
        *s = str_sub(*s, n + 1, s->len);
    }
    return line;
}

// The text keeps no carriage return: the line remembers that it had one.
static bool strip_cr(Str *line) {
    bool cr = line->len && line->ptr[line->len - 1] == '\r';
    if (cr) line->len--;
    return cr;
}

static u32 parse_u32(Str s, usize *i) {
    u32 n = 0;
    while (*i < s.len && s.ptr[*i] >= '0' && s.ptr[*i] <= '9' && n < 100000000)
        n = n * 10 + (u32)(s.ptr[(*i)++] - '0');
    return n;
}

typedef struct Parse {
    Arena *a;
    Array(DFile) files;
    Array(DHunk) hunks;
    Array(DLine) lines;
    bool in_file, in_hunk;
    DFile file;
    DHunk hunk;
    u32 old_no, new_no;
    ByteBuf change; // of the file being read: its blob ids, modes and old name
} Parse;

// A name git printed in double quotes, with the escapes of C: s begins at the quote, and *end
// is past the closing one. False when the quote is not closed, or an escape is not one git
// writes.
static bool unquote_name(Arena *a, Str s, Str *name, usize *end) {
    static const char k_escaped[] = "abfnrtv\"\\", k_bytes[] = "\a\b\f\n\r\t\v\"\\";
    char *out = arena_alloc_n(a, char, s.len + 1);
    usize n = 0, i = 1;
    while (i < s.len && s.ptr[i] != '"') {
        char c = s.ptr[i++];
        if (c == '\\') {
            if (i >= s.len) return false;
            c = s.ptr[i++];
            const char *known = c ? strchr(k_escaped, c) : NULL;
            if (known) {
                c = k_bytes[known - k_escaped];
            } else {
                // Three octal digits, of a byte that is not the end of a string.
                if (c < '0' || c > '3' || i + 2 > s.len) return false;
                u32 byte = (u32)(c - '0');
                for (u32 k = 0; k < 2; k++, i++) {
                    if (s.ptr[i] < '0' || s.ptr[i] > '7') return false;
                    byte = byte * 8 + (u32)(s.ptr[i] - '0');
                }
                if (!byte) return false;
                c = (char)byte;
            }
        }
        out[n++] = c;
    }
    if (i >= s.len) return false;
    *name = (Str){out, n};
    *end = i + 1;
    return true;
}

// The name a header line ends with: quoted, or as it is. A name with a blank is followed by
// a tab, and no name that is not quoted holds one.
static Str line_name(Arena *a, Str s) {
    Str name;
    usize end;
    if (s.len && s.ptr[0] == '"') return unquote_name(a, s, &name, &end) ? name : S("");
    usize tab = str_find_char(s, '\t');
    return str_dup(a, tab == STR_NPOS ? s : str_sub(s, 0, tab));
}

// A name without the "a/" or "b/" before it; empty when it has another beginning.
static Str without_prefix(Str name, char side) {
    if (name.len < 3 || name.ptr[0] != side || name.ptr[1] != '/') return S("");
    return str_sub(name, 2, name.len);
}

// The name of "diff --git a/X b/X". Blanks do not tell where the first name ends, so it is
// found as git does: the two are the same. When they differ, as in a rename, the lines that
// follow say them.
static Str git_line_name(Arena *a, Str rest) {
    if (rest.len && rest.ptr[0] == '"') {
        Str old_name;
        usize end;
        if (!unquote_name(a, rest, &old_name, &end)) return S("");
        Str new_name = line_name(a, str_sub(rest, MIN(end + 1, rest.len), rest.len));
        Str name = without_prefix(new_name, 'b');
        return str_eq(without_prefix(old_name, 'a'), name) ? name : S("");
    }
    usize half = rest.len / 2;
    if (rest.len % 2 == 0 || rest.ptr[half] != ' ') return S("");
    Str name = without_prefix(str_sub(rest, half + 1, rest.len), 'b');
    return str_eq(without_prefix(str_sub(rest, 0, half), 'a'), name) ? str_dup(a, name) : S("");
}

static void end_hunk(Parse *p) {
    if (!p->in_hunk) return;
    DHunk h = p->hunk;
    h.line_count = (u32)p->lines.len;
    h.lines = arena_alloc_n(p->a, DLine, h.line_count + 1);
    if (h.line_count) memcpy(h.lines, p->lines.items, h.line_count * sizeof(DLine));
    ByteBuf olds = {0}, news = {0};
    for (u32 i = 0; i < h.line_count; i++) {
        const DLine *l = &h.lines[i];
        ByteBuf *to = l->kind == '-' ? &olds : l->kind == '+' ? &news : NULL;
        if (!to) continue;
        array_append(to, (const u8 *)l->text.ptr, l->text.len);
        array_push(to, '\n');
    }
    review_hunk_key(p->file.path, (Str){(char *)olds.items, olds.len},
                    (Str){(char *)news.items, news.len}, h.key);
    array_free(&olds);
    array_free(&news);
    array_push(&p->hunks, h);
    array_clear(&p->lines);
    p->in_hunk = false;
}

typedef struct KeyAt {
    const char *key;
    u32 at;
} KeyAt;

static int key_at_cmp(const void *x, const void *y) {
    const KeyAt *a = x, *b = y;
    int c = memcmp(a->key, b->key, 32);
    return c ? c : (a->at > b->at) - (a->at < b->at);
}

// Two hunks of a file that change the same lines in the same way would share a key, and so a
// mark. From the second on, the key also says which of them it is. The first keeps the key of
// its content alone, which is the one the marks made before this hold.
static void key_repeated_hunks(Arena *a, DFile *f) {
    if (f->hunk_count < 2) return;
    KeyAt *order = arena_alloc_n(a, KeyAt, f->hunk_count);
    for (u32 i = 0; i < f->hunk_count; i++) order[i] = (KeyAt){f->hunks[i].key, i};
    qsort(order, f->hunk_count, sizeof *order, key_at_cmp);
    char first[33];
    u32 nth = 0;
    for (u32 i = 0; i < f->hunk_count; i++) {
        char *key = f->hunks[order[i].at].key;
        nth = i && memcmp(key, first, 33) == 0 ? nth + 1 : 0;
        if (!nth)
            memcpy(first, key, 33);
        else
            review_hunk_key(f->path, CS(first), str_fmt(a, "repeated %u", nth), key);
    }
}

static void end_file(Parse *p) {
    end_hunk(p);
    if (!p->in_file) return;
    DFile f = p->file;
    f.hunk_count = (u32)p->hunks.len;
    f.hunks = arena_alloc_n(p->a, DHunk, f.hunk_count + 1);
    if (f.hunk_count) memcpy(f.hunks, p->hunks.items, f.hunk_count * sizeof(DHunk));
    for (u32 i = 0; i < f.hunk_count; i++)
        for (u32 k = 0; k < f.hunks[i].line_count; k++) {
            if (f.hunks[i].lines[k].kind == '+') f.added++;
            if (f.hunks[i].lines[k].kind == '-') f.removed++;
        }
    if (!f.status) f.status = 'M';
    key_repeated_hunks(p->a, &f);
    // Without lines, what tells one change of the file from the next is what git said of it.
    if (!f.hunk_count)
        review_hunk_key(f.path, (Str){(char *)p->change.items, p->change.len},
                        f.binary ? S("binary") : S("no lines"), f.key);
    if (f.path.len) array_push(&p->files, f);
    array_clear(&p->hunks);
    array_clear(&p->change);
    p->in_file = false;
}

static void note_change(Parse *p, Str line) {
    array_append(&p->change, (const u8 *)line.ptr, line.len);
    array_push(&p->change, '\n');
}

static void parse_diff(Parse *p, Str text) {
    while (text.len) {
        Str line = next_line(&text);
        bool cr = strip_cr(&line);
        if (str_starts_with(line, S("diff --git "))) {
            end_file(p);
            p->in_file = true;
            p->file = (DFile){.path = git_line_name(p->a, str_sub(line, 11, line.len))};
            continue;
        }
        if (!p->in_file) continue;
        if (p->in_hunk && line.len &&
            (line.ptr[0] == ' ' || line.ptr[0] == '+' || line.ptr[0] == '-')) {
            DLine l = {
                .kind = line.ptr[0], .text = str_dup(p->a, str_sub(line, 1, line.len)), .cr = cr};
            if (l.kind != '+') l.old_no = p->old_no++;
            if (l.kind != '-') l.new_no = p->new_no++;
            array_push(&p->lines, l);
            continue;
        }
        if (p->in_hunk && !line.len && text.len) {
            // An empty context line whose blank was trimmed.
            DLine l = {.kind = ' ', .text = S(""), .old_no = p->old_no++, .new_no = p->new_no++};
            array_push(&p->lines, l);
            continue;
        }
        if (line.len && line.ptr[0] == '\\') {
            // "\ No newline at end of file", of the line before it.
            if (p->in_hunk && p->lines.len) p->lines.items[p->lines.len - 1].no_eol = true;
            continue;
        }
        if (str_starts_with(line, S("@@ "))) {
            end_hunk(p);
            usize i = 4;
            DHunk h = {0};
            h.old_start = parse_u32(line, &i);
            h.old_count = 1;
            if (i < line.len && line.ptr[i] == ',') {
                i++;
                h.old_count = parse_u32(line, &i);
            }
            while (i < line.len && line.ptr[i] != '+') i++;
            i++;
            h.new_start = parse_u32(line, &i);
            h.new_count = 1;
            if (i < line.len && line.ptr[i] == ',') {
                i++;
                h.new_count = parse_u32(line, &i);
            }
            usize at = str_find(str_sub(line, i, line.len), S("@@"));
            if (at != STR_NPOS)
                h.section = str_dup(p->a, str_trim(str_sub(line, i + at + 2, line.len)));
            p->hunk = h;
            p->old_no = h.old_start;
            p->new_no = h.new_start;
            p->in_hunk = true;
            continue;
        }
        end_hunk(p);
        if (str_starts_with(line, S("new file mode"))) {
            p->file.status = 'A';
            note_change(p, line);
        } else if (str_starts_with(line, S("deleted file mode"))) {
            p->file.status = 'D';
            note_change(p, line);
        } else if (str_starts_with(line, S("index ")) || str_starts_with(line, S("old mode ")) ||
                   str_starts_with(line, S("new mode "))) {
            note_change(p, line);
        } else if (str_starts_with(line, S("rename from ")) ||
                   str_starts_with(line, S("copy from "))) {
            bool rename = line.ptr[0] == 'r';
            p->file.from = line_name(p->a, str_sub(line, rename ? 12 : 10, line.len));
            if (rename) p->file.status = 'R';
            note_change(p, line);
        } else if (str_starts_with(line, S("rename to "))) {
            p->file.path = line_name(p->a, str_sub(line, 10, line.len));
        } else if (str_starts_with(line, S("copy to "))) {
            p->file.path = line_name(p->a, str_sub(line, 8, line.len));
        } else if (str_starts_with(line, S("Binary files ")) ||
                   str_starts_with(line, S("GIT binary patch"))) {
            p->file.binary = true;
        } else if (str_starts_with(line, S("+++ "))) {
            // Of a deleted file it is /dev/null, which is no name: the first line gave it.
            Str name = without_prefix(line_name(p->a, str_sub(line, 4, line.len)), 'b');
            if (name.len) p->file.path = name;
        }
    }
    end_file(p);
}

// A file git does not track, as a file added whole.
static void add_untracked(Parse *p, const char *dir, Str path) {
    Str text;
    const char *full = str_fmt(p->a, "%s/%.*s", dir, STR_ARG(path)).ptr;
    // A link is what it says, as git keeps it: where it leads is not read.
    bool link = os_read_link(p->a, full, &text);
    FileInfo info = link ? (FileInfo){.exists = true} : os_file_info(full);
    if (!info.exists || info.is_dir) return;
    DFile f = {.path = str_dup(p->a, path), .status = 'A'};
    bool binary = info.size > MB(1);
    if (!binary && !link) {
        if (!os_read_file(p->a, full, &text)) return;
        binary = memchr(text.ptr, 0, text.len) != NULL;
    }
    p->in_file = true;
    p->file = f;
    if (binary) {
        // Not read, or not text: its size and the time it was written stand for its content.
        p->file.binary = true;
        note_change(p, str_fmt(p->a, "untracked %llu %lld", (unsigned long long)info.size,
                               (long long)info.mtime_ns));
        end_file(p);
        return;
    }
    p->in_hunk = text.len > 0;
    p->hunk = (DHunk){.old_start = 0, .old_count = 0, .new_start = 1};
    bool no_eol = text.len && text.ptr[text.len - 1] != '\n';
    u32 no = 1;
    while (text.len) {
        Str line = next_line(&text);
        DLine l = {.kind = '+', .new_no = no++, .cr = strip_cr(&line)};
        l.text = line;
        array_push(&p->lines, l);
    }
    if (no_eol) p->lines.items[p->lines.len - 1].no_eol = true;
    p->hunk.new_count = no - 1;
    end_file(p);
}

static int file_cmp(const void *x, const void *y) {
    return str_cmp(((const DFile *)x)->path, ((const DFile *)y)->path);
}

// The files, hunks and lines read so far become the diff.
static void parse_finish(Parse *p, Diff *d) {
    d->file_count = (u32)p->files.len;
    d->files = arena_alloc_n(p->a, DFile, d->file_count + 1);
    if (d->file_count) memcpy(d->files, p->files.items, d->file_count * sizeof(DFile));
    for (u32 i = 0; i < d->file_count; i++) {
        d->added += d->files[i].added;
        d->removed += d->files[i].removed;
    }
    array_free(&p->files);
    array_free(&p->hunks);
    array_free(&p->lines);
    array_free(&p->change);
}

Diff *diff_parse(Str text) {
    Arena *a = arena_new(MB(1));
    Diff *d = arena_alloc(a, Diff);
    d->arena = a;
    Parse p = {.a = a};
    parse_diff(&p, text);
    parse_finish(&p, d);
    return d;
}

const char *diff_old_rev(Arena *a, const DiffSpec *spec, Str *error) {
    Str out, err;
    bool worktree = !spec->new_rev[0];
    const char *old_rev = spec->old_rev[0] ? spec->old_rev : "HEAD";
    const char *args[] = {"rev-parse",
                          "--verify",
                          "--quiet",
                          "--end-of-options",
                          str_fmt(a, "%s^{commit}", old_rev).ptr,
                          NULL};
    if (!repo_git(a, spec->dir, &out, &err, args)) {
        // A repository without a commit compares with the empty tree.
        if (worktree && strcmp(old_rev, "HEAD") == 0) return EMPTY_TREE;
        *error = str_fmt(a, "%s is not a revision of this repository", old_rev);
        return NULL;
    }
    if (spec->merge_base) {
        const char *base[] = {"merge-base", "--end-of-options", old_rev,
                              worktree ? "HEAD" : spec->new_rev, NULL};
        if (repo_git(a, spec->dir, &out, &err, base) && str_trim(out).len)
            old_rev = str_cstr(a, str_trim(out));
    }
    return old_rev;
}

Diff *diff_load(const DiffSpec *spec) {
    Arena *a = arena_new(MB(1));
    Diff *d = arena_alloc(a, Diff);
    d->arena = a;
    Str out, err;
    bool worktree = !spec->new_rev[0];
    const char *old_rev = diff_old_rev(a, spec, &d->error);
    if (!old_rev) return d;
    d->old_rev = old_rev;
    // The names are read by their "a/" and "b/", and a file without lines is told from its
    // next change by its whole blob ids, whatever the person's git is set to print: no
    // program of theirs converts a file, and a submodule is a change of its commit.
    const char *args[20];
    u32 n = 0;
    args[n++] = "diff";
    args[n++] = "--no-color";
    args[n++] = "--no-ext-diff";
    args[n++] = "--no-textconv";
    args[n++] = "--submodule=short";
    args[n++] = "--src-prefix=a/";
    args[n++] = "--dst-prefix=b/";
    args[n++] = "--full-index";
    args[n++] = "-M";
    args[n++] = spec->full ? "-U1000000" : "-U3";
    // A revision is given from outside: what begins with a dash is not read as an option.
    args[n++] = "--end-of-options";
    args[n++] = old_rev;
    if (!worktree) args[n++] = spec->new_rev;
    args[n++] = "--";
    args[n] = NULL;
    if (!repo_git(a, spec->dir, &out, &err, args)) {
        d->error = err.len ? err : S("git diff failed");
        return d;
    }
    Parse p = {.a = a};
    parse_diff(&p, out);
    if (worktree) {
        const char *ls[] = {"ls-files", "--others", "--exclude-standard", "-z", NULL};
        if (repo_git(a, spec->dir, &out, &err, ls)) {
            u32 added = 0;
            while (out.len) {
                usize z = str_find_char(out, '\0');
                if (z == STR_NPOS) z = out.len;
                Str path = str_sub(out, 0, z);
                out = str_sub(out, MIN(z + 1, out.len), out.len);
                if (!path.len) continue;
                if (added < DIFF_UNTRACKED_MAX)
                    add_untracked(&p, spec->dir, path), added++;
                else
                    d->untracked_left_out++;
            }
            qsort(p.files.items, p.files.len, sizeof(DFile), file_cmp);
        }
    }
    parse_finish(&p, d);
    return d;
}

void diff_free(Diff *d) {
    if (d) arena_free(d->arena);
}

void diff_hunk_words(Diff *d, DHunk *h) {
    u32 i = 0;
    while (i < h->line_count) {
        if (h->lines[i].kind != '-') {
            i++;
            continue;
        }
        u32 a = i;
        while (i < h->line_count && h->lines[i].kind == '-') i++;
        u32 b = i;
        while (i < h->line_count && h->lines[i].kind == '+') i++;
        u32 minus = b - a, plus = i - b;
        if (minus != plus) continue;
        for (u32 k = 0; k < minus; k++) {
            DLine *o = &h->lines[a + k], *nw = &h->lines[b + k];
            if (o->words_done) continue;
            o->words_done = nw->words_done = true;
            DiffSpans os = {0}, ns = {0};
            if (diff_words(o->text, nw->text, &os, &ns)) {
                o->span_count = (u32)os.len;
                o->spans = arena_alloc_n(d->arena, DiffSpan, os.len + 1);
                if (os.len) memcpy(o->spans, os.items, os.len * sizeof(DiffSpan));
                nw->span_count = (u32)ns.len;
                nw->spans = arena_alloc_n(d->arena, DiffSpan, ns.len + 1);
                if (ns.len) memcpy(nw->spans, ns.items, ns.len * sizeof(DiffSpan));
            }
            array_free(&os);
            array_free(&ns);
        }
    }
    for (u32 k = 0; k < h->line_count; k++) h->lines[k].words_done = true;
}

static void put(ByteBuf *out, Str s) {
    array_append(out, (const u8 *)s.ptr, s.len);
}

// One of the two lines that name the file of a patch, as git writes them: the name in quotes
// when it holds a quote, a backslash or a control character, and a tab after it when it holds
// a blank.
static void patch_name(Arena *arena, ByteBuf *out, const char *sign, const char *side, Str name) {
    bool quoted = false, blank = false;
    for (usize i = 0; i < name.len; i++) {
        u8 c = (u8)name.ptr[i];
        quoted |= c < 0x20 || c == 0x7f || c == '"' || c == '\\';
        blank |= c == ' ';
    }
    put(out, CS(sign));
    if (quoted) array_push(out, '"');
    put(out, CS(side));
    for (usize i = 0; i < name.len; i++) {
        u8 c = (u8)name.ptr[i];
        if (c == '"' || c == '\\')
            put(out, str_fmt(arena, "\\%c", c));
        else if (c < 0x20 || c == 0x7f)
            put(out, str_fmt(arena, "\\%03o", c));
        else
            array_push(out, c);
    }
    if (quoted) array_push(out, '"');
    if (blank) array_push(out, '\t');
    array_push(out, '\n');
}

Str diff_hunk_patch(Arena *arena, const DFile *f, const DHunk *h) {
    ByteBuf out = {0};
    patch_name(arena, &out, "--- ", "a/", f->from.len ? f->from : f->path);
    patch_name(arena, &out, "+++ ", "b/", f->path);
    put(&out, str_fmt(arena, "@@ -%u,%u +%u,%u @@\n", h->old_start, h->old_count, h->new_start,
                      h->new_count));
    for (u32 i = 0; i < h->line_count; i++) {
        const DLine *l = &h->lines[i];
        array_push(&out, (u8)l->kind);
        put(&out, l->text);
        if (l->cr) array_push(&out, '\r');
        array_push(&out, '\n');
        if (l->no_eol) put(&out, S("\\ No newline at end of file\n"));
    }
    Str s = str_dup(arena, (Str){(char *)out.items, out.len});
    array_free(&out);
    return s;
}

// --- colors of code
// ----------------------------------------------------------------------------------

static const char *const k_keywords[] = {
    "abstract",  "alias",      "and",       "as",        "assert",  "async",    "await",
    "begin",     "bool",       "break",     "case",      "catch",   "char",     "class",
    "const",     "continue",   "def",       "default",   "defer",   "defimpl",  "defmacro",
    "defmodule", "defp",       "defstruct", "del",       "do",      "double",   "elif",
    "else",      "elsif",      "end",       "enum",      "except",  "export",   "extends",
    "extern",    "false",      "final",     "finally",   "float",   "fn",       "for",
    "from",      "func",       "function",  "global",    "go",      "goto",     "if",
    "impl",      "implements", "import",    "in",        "include", "inline",   "int",
    "interface", "is",         "lambda",    "let",       "long",    "loop",     "match",
    "mod",       "module",     "mut",       "namespace", "new",     "nil",      "none",
    "not",       "null",       "or",        "override",  "package", "pass",     "private",
    "protected", "pub",        "public",    "raise",     "require", "rescue",   "return",
    "self",      "short",      "signed",    "sizeof",    "static",  "struct",   "super",
    "switch",    "then",       "this",      "throw",     "trait",   "true",     "try",
    "type",      "typedef",    "typeof",    "undefined", "union",   "unless",   "unsigned",
    "use",       "using",      "var",       "virtual",   "void",    "volatile", "when",
    "where",     "while",      "with",      "yield",
};

static bool is_keyword(const char *s, usize n) {
    if (n < 2 || n > 10) return false;
    char low[12];
    for (usize i = 0; i < n; i++) low[i] = s[i];
    low[n] = 0;
    usize lo = 0, hi = ARRAY_LEN(k_keywords);
    while (lo < hi) {
        usize mid = (lo + hi) / 2;
        int c = strcmp(low, k_keywords[mid]);
        if (c == 0) return true;
        if (c < 0)
            hi = mid;
        else
            lo = mid + 1;
    }
    return false;
}

static bool ext_in(Str ext, const char *list) {
    usize n = strlen(list);
    for (usize i = 0; i < n;) {
        usize e = i;
        while (e < n && list[e] != ' ') e++;
        if (ext.len == e - i && strncasecmp(ext.ptr, list + i, ext.len) == 0) return true;
        i = e + 1;
    }
    return false;
}

void syntax_line(Str path, Str line, u8 *out) {
    memset(out, SYN_NONE, line.len);
    usize dot = STR_NPOS, slash = 0;
    for (usize i = 0; i < path.len; i++) {
        if (path.ptr[i] == '.') dot = i;
        if (path.ptr[i] == '/') slash = i + 1, dot = STR_NPOS;
    }
    Str ext = dot == STR_NPOS ? str_sub(path, slash, path.len) : str_sub(path, dot + 1, path.len);
    if (ext_in(ext, "md markdown txt rst lock svg csv")) return;
    const char *comment = "//";
    bool block = true, backtick = true;
    if (ext_in(ext, "py rb sh bash zsh fish yml yaml toml ex exs pl r nix Makefile mk Dockerfile "
                    "conf ini cfg env gitignore cmake txt tf jl nim")) {
        comment = "#";
        block = false;
    } else if (ext_in(ext, "sql lua hs elm ada")) {
        comment = "--";
        block = false;
    } else if (ext_in(ext, "clj cljs el lisp scm rkt")) {
        comment = ";";
        block = false;
    } else if (ext_in(ext, "erl hrl tex")) {
        comment = "%";
        block = false;
    } else if (ext_in(ext, "html xml vue")) {
        comment = "<!--";
        block = false;
    } else if (ext_in(ext, "json")) {
        comment = "\x01";
        block = false;
    }
    usize clen = strlen(comment);
    usize i = 0;
    while (i < line.len) {
        char c = line.ptr[i];
        if (line.len - i >= clen && memcmp(line.ptr + i, comment, clen) == 0) {
            memset(out + i, SYN_COMMENT, line.len - i);
            return;
        }
        if (block && c == '/' && i + 1 < line.len && line.ptr[i + 1] == '*') {
            usize e = i + 2;
            while (e + 1 < line.len && !(line.ptr[e] == '*' && line.ptr[e + 1] == '/')) e++;
            e = MIN(e + 2, line.len);
            memset(out + i, SYN_COMMENT, e - i);
            i = e;
            continue;
        }
        if (block && c == '*' && str_trim(str_sub(line, 0, i)).len == 0) {
            // The middle of a block comment, as most are written.
            memset(out + i, SYN_COMMENT, line.len - i);
            return;
        }
        if (c == '"' || c == '\'' || (backtick && c == '`')) {
            usize e = i + 1;
            while (e < line.len && line.ptr[e] != c) e += line.ptr[e] == '\\' ? 2 : 1;
            bool closed = e < line.len;
            e = MIN(e + 1, line.len);
            // An apostrophe in prose or a lifetime is not a string.
            if (c == '\'' && (e - i > 40 || !closed)) {
                i++;
                continue;
            }
            memset(out + i, SYN_STRING, e - i);
            i = e;
            continue;
        }
        if (isdigit((u8)c) &&
            (i == 0 || !(isalnum((u8)line.ptr[i - 1]) || line.ptr[i - 1] == '_'))) {
            usize e = i;
            while (e < line.len &&
                   (isalnum((u8)line.ptr[e]) || line.ptr[e] == '.' || line.ptr[e] == '_'))
                e++;
            memset(out + i, SYN_NUMBER, e - i);
            i = e;
            continue;
        }
        if (isalpha((u8)c) || c == '_') {
            usize e = i;
            while (e < line.len && (isalnum((u8)line.ptr[e]) || line.ptr[e] == '_')) e++;
            u8 style = SYN_NONE;
            if (is_keyword(line.ptr + i, e - i))
                style = SYN_KEYWORD;
            else if (e < line.len && line.ptr[e] == '(')
                style = SYN_FUNC;
            else if (isupper((u8)c) && e - i > 1)
                style = SYN_TYPE;
            if (style) memset(out + i, style, e - i);
            i = e;
            continue;
        }
        i++;
    }
}
