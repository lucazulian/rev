// repo: git for Rev: running it, the clones Rev keeps, diffs read into files, hunks and
// lines, and a small lexer for coloring code.
#include "app/app.h"

#include "platform/os.h"
#include "workspace/git.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

#define EMPTY_TREE "4b825dc642cb6eb9a060e54bf8d69288fbee4904"

bool repo_git(Arena *arena, const char *dir, Str *out, Str *err, const char *const *args) {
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
    GitResult r = git_run(arena, dir, argv);
    tel_record_since(TEL_GIT, name, began);
    if (r.code != 0) tel_count(TEL_GIT, "commands that failed", 1);
    if (out) *out = r.out;
    if (err) *err = r.err;
    return r.code == 0;
}

// The token reaches git through the environment (set once, in sync.c), never the command line.
bool repo_git_auth(Arena *arena, const char *dir, Str *out, Str *err, const char *const *args) {
    return repo_git(arena, dir, out, err, args);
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
    if (line.len && line.ptr[line.len - 1] == '\r') line.len--;
    return line;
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
} Parse;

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
    if (f.path.len) array_push(&p->files, f);
    array_clear(&p->hunks);
    p->in_file = false;
}

static void parse_diff(Parse *p, Str text) {
    while (text.len) {
        Str line = next_line(&text);
        if (str_starts_with(line, S("diff --git "))) {
            end_file(p);
            p->in_file = true;
            p->file = (DFile){0};
            // "a/X b/Y": right when the two names are the same, and replaced below otherwise.
            Str rest = str_sub(line, 11, line.len);
            usize mid = str_find(rest, S(" b/"));
            if (mid != STR_NPOS) p->file.path = str_dup(p->a, str_sub(rest, mid + 3, rest.len));
            continue;
        }
        if (!p->in_file) continue;
        if (p->in_hunk && line.len &&
            (line.ptr[0] == ' ' || line.ptr[0] == '+' || line.ptr[0] == '-')) {
            DLine l = {.kind = line.ptr[0], .text = str_dup(p->a, str_sub(line, 1, line.len))};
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
        if (line.len && line.ptr[0] == '\\') continue; // "\ No newline at end of file"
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
        } else if (str_starts_with(line, S("deleted file mode"))) {
            p->file.status = 'D';
        } else if (str_starts_with(line, S("rename from "))) {
            p->file.from = str_dup(p->a, str_sub(line, 12, line.len));
            p->file.status = 'R';
        } else if (str_starts_with(line, S("rename to "))) {
            p->file.path = str_dup(p->a, str_sub(line, 10, line.len));
        } else if (str_starts_with(line, S("Binary files ")) ||
                   str_starts_with(line, S("GIT binary patch"))) {
            p->file.binary = true;
        } else if (str_starts_with(line, S("+++ b/"))) {
            p->file.path = str_dup(p->a, str_sub(line, 6, line.len));
        } else if (str_starts_with(line, S("--- a/")) && p->file.status == 'D') {
            p->file.path = str_dup(p->a, str_sub(line, 6, line.len));
        }
    }
    end_file(p);
}

// A file git does not track, as a file added whole.
static void add_untracked(Parse *p, const char *dir, Str path) {
    Str text;
    const char *full = str_fmt(p->a, "%s/%.*s", dir, STR_ARG(path)).ptr;
    FileInfo info = os_file_info(full);
    if (!info.exists || info.is_dir) return;
    DFile f = {.path = str_dup(p->a, path), .status = 'A'};
    bool binary = info.size > MB(1);
    if (!binary) {
        if (!os_read_file(p->a, full, &text)) return;
        binary = memchr(text.ptr, 0, text.len) != NULL;
    }
    if (binary) {
        f.binary = true;
        array_push(&p->files, f);
        return;
    }
    p->in_file = true;
    p->file = f;
    p->in_hunk = true;
    p->hunk = (DHunk){.old_start = 0, .old_count = 0, .new_start = 1};
    u32 no = 1;
    while (text.len) {
        Str line = next_line(&text);
        DLine l = {.kind = '+', .text = line, .new_no = no++};
        array_push(&p->lines, l);
    }
    p->hunk.new_count = no - 1;
    if (no == 1) p->in_hunk = false;
    end_file(p);
}

static int file_cmp(const void *x, const void *y) {
    return str_cmp(((const DFile *)x)->path, ((const DFile *)y)->path);
}

Diff *diff_load(const DiffSpec *spec) {
    Arena *a = arena_new(MB(1));
    Diff *d = arena_alloc(a, Diff);
    d->arena = a;
    Str out, err;
    bool worktree = !spec->new_rev[0];
    const char *old_rev = spec->old_rev[0] ? spec->old_rev : "HEAD";
    // A repository without a commit compares with the empty tree.
    {
        const char *args[] = {"rev-parse", "--verify", "--quiet",
                              str_fmt(a, "%s^{commit}", old_rev).ptr, NULL};
        if (!repo_git(a, spec->dir, &out, &err, args)) {
            if (worktree && strcmp(old_rev, "HEAD") == 0) {
                old_rev = EMPTY_TREE;
            } else {
                d->error = str_fmt(a, "%s is not a revision of this repository", old_rev);
                return d;
            }
        }
    }
    if (spec->merge_base && strcmp(old_rev, EMPTY_TREE) != 0) {
        const char *args[] = {"merge-base", old_rev, worktree ? "HEAD" : spec->new_rev, NULL};
        if (repo_git(a, spec->dir, &out, &err, args) && str_trim(out).len)
            old_rev = str_cstr(a, str_trim(out));
    }
    const char *args[12];
    u32 n = 0;
    args[n++] = "diff";
    args[n++] = "--no-color";
    args[n++] = "--no-ext-diff";
    args[n++] = "-M";
    args[n++] = spec->full ? "-U1000000" : "-U3";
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
            while (out.len && added < 500) {
                usize z = str_find_char(out, '\0');
                if (z == STR_NPOS) z = out.len;
                Str path = str_sub(out, 0, z);
                out = str_sub(out, MIN(z + 1, out.len), out.len);
                if (path.len) add_untracked(&p, spec->dir, path), added++;
            }
            qsort(p.files.items, p.files.len, sizeof(DFile), file_cmp);
        }
    }
    d->file_count = (u32)p.files.len;
    d->files = arena_alloc_n(a, DFile, d->file_count + 1);
    if (d->file_count) memcpy(d->files, p.files.items, d->file_count * sizeof(DFile));
    for (u32 i = 0; i < d->file_count; i++) {
        d->added += d->files[i].added;
        d->removed += d->files[i].removed;
    }
    array_free(&p.files);
    array_free(&p.hunks);
    array_free(&p.lines);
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

Str diff_hunk_patch(Arena *arena, const DFile *f, const DHunk *h) {
    ByteBuf out = {0};
    Str head = str_fmt(arena, "--- a/%.*s\n+++ b/%.*s\n@@ -%u,%u +%u,%u @@\n",
                       STR_ARG(f->from.len ? f->from : f->path), STR_ARG(f->path), h->old_start,
                       h->old_count, h->new_start, h->new_count);
    array_append(&out, (const u8 *)head.ptr, head.len);
    for (u32 i = 0; i < h->line_count; i++) {
        array_push(&out, (u8)h->lines[i].kind);
        array_append(&out, (const u8 *)h->lines[i].text.ptr, h->lines[i].text.len);
        array_push(&out, '\n');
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
            e = MIN(e + 1, line.len);
            // An apostrophe in prose or a lifetime is not a string.
            if (c == '\'' && (e - i > 40 || e >= line.len + 1)) {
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
