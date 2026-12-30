// nftw needs this on Linux.
#if !defined(__APPLE__) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#include "ai/install.h"

#include "base/array.h"
#include "base/sha256.h"
#include "platform/os.h"
#include "platform/process.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define UPDATE_EVERY_S (7 * 24 * 3600)
#define RETRY_AFTER_S 3600 // a check for a newer version that failed is not made again sooner
#define MIN_AGE_S (3 * 24 * 3600) // nothing published more recently is used
#define KEEP_VERSIONS 2           // another Rev may still be running the older one

#ifdef __APPLE__
#define OS_NODE "darwin"
#else
#define OS_NODE "linux"
#endif
#if defined(__aarch64__) || defined(__arm64__)
#define ARCH_NODE "arm64"
#else
#define ARCH_NODE "x64"
#endif

// Claude Agent, the ACP adapter of Claude Code: one archive per system, named
// exactly, so that the musl builds are never taken for the usual ones.
#ifdef __APPLE__
#define CLAUDE_ACP_ASSET "claude-agent-acp-darwin-" ARCH_NODE ".zip"
#else
#define CLAUDE_ACP_ASSET "claude-agent-acp-linux-" ARCH_NODE ".tar.gz"
#endif

typedef struct Recipe {
    const char *name;    // what Rev calls it, and the folder it is kept in
    const char *program; // looked up in PATH
    const char *args;    // words
    // Words that make it print its version and leave: a program that cannot
    // is not used. NULL for those that have no such thing.
    const char *check;
    // GitHub: repository and asset name. prefix NULL: nothing published for this platform.
    // suffix NULL: the asset is named `prefix` exactly.
    const char *repo, *prefix, *suffix;
    const char *entry; // the program inside the download, "{version}" replaced
} Recipe;

static const Recipe k_recipes[] = {
    {.name = "claude-agent-acp",
     .program = "claude-agent-acp",
     .args = "",
     .repo = "agentclientprotocol/claude-agent-acp",
     .prefix = CLAUDE_ACP_ASSET,
     .suffix = NULL, // that name and no other
     .entry = "claude-agent-acp"},
};

typedef Array(char *) Args;

struct Installer {
    const Recipe *recipe;
    char *data_dir, *log_dir; // NULL for none
    bool allow_download;
    void (*wake)(void *);
    void *user;
    pthread_t thread;
    atomic_bool cancel;
    pthread_mutex_t mutex; // guards what follows
    InstallState state;
    char progress[256];
    Args command; // set before the state becomes ready, then left alone
};

static const Recipe *find_recipe(const char *name) {
    for (usize i = 0; i < ARRAY_LEN(k_recipes); i++)
        if (!strcmp(k_recipes[i].name, name)) return &k_recipes[i];
    return NULL;
}

bool install_knows(const char *server) {
    return find_recipe(server) != NULL;
}

static void report(Installer *in, InstallState state, const char *fmt, ...) REV_PRINTF(3, 4);
static void report(Installer *in, InstallState state, const char *fmt, ...) {
    pthread_mutex_lock(&in->mutex);
    // Once a command is ready, an update in the background reports nothing.
    bool changed = in->state == INSTALL_WORKING;
    if (changed) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(in->progress, sizeof in->progress, fmt, ap);
        va_end(ap);
        in->state = state;
    }
    pthread_mutex_unlock(&in->mutex);
    if (changed && in->wake) in->wake(in->user);
}

// --- running programs -----------------------------------------------------------

// Runs a program to its end and collects what it prints. False when it fails,
// takes longer than timeout_s, or the installer is cancelled. `watch` is a
// file being written: its size against `total` is the progress shown.
static bool run(Installer *in, Arena *arena, char *const argv[], const char *cwd, u32 timeout_s,
                const char *watch, u64 total, Str *out) {
    char *log =
        in->log_dir
            ? str_cstr(arena, str_fmt(arena, "%s/install-%s.log", in->log_dir, in->recipe->name))
            : NULL;
    Process *p = process_start(argv, cwd, log, NULL, NULL);
    if (!p) return false;
    ByteBuf text = {0};
    u64 deadline = os_now_ns() + timeout_s * 1000000000ull;
    bool ended = false;
    int shown = -1;
    while (!ended && !atomic_load(&in->cancel) && os_now_ns() < deadline) {
        ended = !channel_receive(process_channel(p), &text);
        if (text.len > MB(64)) break;
        if (watch && total) {
            int percent = (int)MIN(os_file_info(watch).size * 100 / total, 100);
            if (percent != shown) report(in, INSTALL_WORKING, "downloading %d%%", percent);
            shown = percent;
        }
        if (!ended) os_sleep_ms(watch ? 100 : 10);
    }
    int code = process_stop(p, ended ? 2000 : 0);
    if (out) *out = str_dup(arena, (Str){(const char *)text.items, text.len});
    array_free(&text);
    return ended && code == 0;
}

static char **split(Arena *arena, const char *first, const char *second, const char *words) {
    char **argv = arena_alloc_n(arena, char *, strlen(words) + 4);
    u32 n = 0;
    argv[n++] = (char *)first;
    if (second) argv[n++] = (char *)second;
    Str rest = str_from_cstr(words);
    while (rest.len) {
        usize space = MIN(str_find_char(rest, ' '), rest.len);
        argv[n++] = str_cstr(arena, str_sub(rest, 0, space));
        rest = str_sub(rest, space + 1, rest.len);
    }
    return argv;
}

// --- files ------------------------------------------------------------------------

static int remove_entry(const char *path, const struct stat *st, int type, struct FTW *ftw) {
    UNUSED(st), UNUSED(type), UNUSED(ftw);
    return remove(path);
}

// Only ever called with folders this module made, below <data_dir>/programs.
static void remove_tree(const Installer *in, const char *path) {
    ASSERT(in->data_dir && str_starts_with(str_from_cstr(path), str_from_cstr(in->data_dir)) &&
           strstr(path, "/programs/") && !strstr(path, "/../"));
    nftw(path, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
}

static void make_dirs(const char *path) {
    char buf[4096];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        mkdir(buf, 0755);
        *p = '/';
    }
    mkdir(buf, 0755);
}

bool install_check_digest(const char *path, Str expected) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    Sha256 s;
    sha256_init(&s);
    static _Thread_local u8 buf[65536];
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) sha256_update(&s, buf, (usize)n);
    close(fd);
    char hex[65];
    sha256_finish(&s, hex);
    return n == 0 && str_eq(str_from_cstr(hex), expected);
}

static Str cutoff_date(Arena *arena) {
    time_t t = time(NULL) - MIN_AGE_S;
    struct tm tm;
    gmtime_r(&t, &tm);
    char buf[32];
    strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return str_dup(arena, str_from_cstr(buf));
}

// --- downloading --------------------------------------------------------------------

static bool fetch(Installer *in, Arena *arena, const char *url, const char *to, u64 total,
                  Str *out) {
    char *argv[] = {"curl",          "-fsSL",  "--proto",           "=https",
                    "--proto-redir", "=https", "--connect-timeout", "15",
                    "--retry",       "2",      (char *)url,         to ? "-o" : NULL,
                    (char *)to,      NULL};
    return run(in, arena, argv, NULL, to ? 1800 : 60, to, total, out);
}

static bool unpack(Installer *in, Arena *arena, const char *file, const char *dir,
                   const char *entry) {
    Str name = str_from_cstr(file);
    if (str_ends_with(name, S(".zip"))) {
        char *unzip[] = {"unzip", "-q", "-o", (char *)file, "-d", (char *)dir, NULL};
        char *bsdtar[] = {"bsdtar", "-xf", (char *)file, "-C", (char *)dir, NULL};
        if (run(in, arena, unzip, NULL, 300, NULL, 0, NULL) ||
            run(in, arena, bsdtar, NULL, 300, NULL, 0, NULL))
            return true;
        if (!process_find(arena, "unzip") && !process_find(arena, "bsdtar"))
            report(in, INSTALL_FAILED, "install \"unzip\" to unpack it");
        return false;
    }
    if (str_ends_with(name, S(".tar.gz"))) {
        char *tar[] = {"tar", "-xzf", (char *)file, "-C", (char *)dir, NULL};
        return run(in, arena, tar, NULL, 300, NULL, 0, NULL);
    }
    char *program = str_cstr(arena, str_fmt(arena, "%s/%s", dir, entry));
    // A single program as it is.
    if (!str_ends_with(name, S(".gz"))) return rename(file, program) == 0;
    // A single compressed program: gzip removes the suffix.
    char *gunzip[] = {"gzip", "-d", (char *)file, NULL};
    char *plain = str_cstr(arena, str_sub(name, 0, name.len - 3));
    return run(in, arena, gunzip, NULL, 300, NULL, 0, NULL) && rename(plain, program) == 0;
}

bool install_pick_release(const JsonValue *releases, Str before, Arena *arena, const char *prefix,
                          const char *suffix, ReleaseAsset *out) {
    for (u32 i = 0; releases && releases->type == JSON_ARRAY && i < releases->item_count; i++) {
        const JsonValue *r = releases->items[i], *assets = json_get(r, "assets");
        Str date = json_str(json_get(r, "published_at"), S("~"));
        if (json_bool(json_get(r, "draft"), true) || json_bool(json_get(r, "prerelease"), true) ||
            str_cmp(date, before) > 0)
            continue;
        *out = (ReleaseAsset){.version = json_str(json_get(r, "tag_name"), S(""))};
        for (u32 k = 0; assets && assets->type == JSON_ARRAY && k < assets->item_count; k++) {
            const JsonValue *a = assets->items[k];
            Str name = json_str(json_get(a, "name"), S(""));
            Str digest = json_str(json_get(a, "digest"), S(""));
            bool named = suffix ? str_starts_with(name, str_from_cstr(prefix)) &&
                                      str_ends_with(name, str_from_cstr(suffix))
                                : str_eq(name, str_from_cstr(prefix));
            if (!named ||
                !str_starts_with(digest, S("sha256:")) || digest.len != 71 ||
                (out->name.len && str_cmp(name, out->name) < 0))
                continue;
            out->name = name;
            out->sha256 = str_sub(digest, 7, digest.len);
            out->url = json_str(json_get(a, "browser_download_url"), S(""));
            out->size = (u64)MAX(json_int(json_get(a, "size"), 0), 0);
        }
        // The tag names a folder: nothing that could lead out of it.
        bool plain = out->version.len && out->version.len < 100 && out->version.ptr[0] != '.';
        for (usize c = 0; c < out->version.len; c++) plain &= out->version.ptr[c] != '/';
        if (plain && out->name.len && str_find_char(out->name, '/') == STR_NPOS &&
            str_starts_with(out->url, S("https://")))
            return true;
    }
    UNUSED(arena);
    return false;
}

// --- downloaded versions ----------------------------------------------------------------
// <data_dir>/programs/<name>/<version>/rev.json holds the command to run, and is
// written last: a folder without it is an interrupted download.

typedef struct VersionDir {
    char *path;
    i64 time;
} VersionDir;

static int newest_first(const void *a, const void *b) {
    i64 x = ((const VersionDir *)a)->time, y = ((const VersionDir *)b)->time;
    return x > y ? -1 : x < y;
}

static char *server_dir(Installer *in, Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%s/programs/%s", in->data_dir, in->recipe->name));
}

// The command of the newest version; with `clean`, the oldest ones are removed.
static char **installed(Installer *in, Arena *arena, bool clean) {
    char *base = server_dir(in, arena), **argv = NULL;
    DIR *d = opendir(base);
    if (!d) return NULL;
    Array(VersionDir) dirs = {0};
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        // What a download left when Rev ended in the middle of it: nobody comes back for it.
        int pid = 0;
        if (clean && sscanf(e->d_name, ".tmp-%d", &pid) == 1 && pid > 0 && pid != (int)getpid() &&
            kill(pid, 0) != 0 && errno == ESRCH)
            remove_tree(in, str_cstr(arena, str_fmt(arena, "%s/%s", base, e->d_name)));
        if (e->d_name[0] == '.') continue;
        VersionDir v = {str_cstr(arena, str_fmt(arena, "%s/%s", base, e->d_name)), 0};
        FileInfo info = os_file_info(str_cstr(arena, str_fmt(arena, "%s/rev.json", v.path)));
        v.time = info.mtime_ns;
        if (info.exists) array_push(&dirs, v);
    }
    closedir(d);
    if (dirs.len) qsort(dirs.items, dirs.len, sizeof(VersionDir), newest_first);
    for (usize i = 0; i < dirs.len; i++) {
        if (clean && i >= KEEP_VERSIONS) remove_tree(in, dirs.items[i].path);
        Str json;
        if (argv ||
            !os_read_file(arena, str_cstr(arena, str_fmt(arena, "%s/rev.json", dirs.items[i].path)),
                          &json))
            continue;
        const JsonValue *v = json_parse(arena, json, NULL);
        u32 n = v && v->type == JSON_ARRAY ? v->item_count : 0;
        char **words = arena_alloc_n(arena, char *, n + 1);
        for (u32 k = 0; k < n; k++) words[k] = str_cstr(arena, json_str(v->items[k], S("")));
        // The Node.js it was installed with may be gone by now.
        if (n && os_file_info(words[0]).exists &&
            (n < 2 || words[1][0] != '/' || os_file_info(words[1]).exists))
            argv = words;
    }
    array_free(&dirs);
    return argv;
}

// Moves a finished download to its version's folder and records its command.
static bool adopt(Installer *in, Arena *arena, const char *tmp, Str version, const char *node) {
    const Recipe *r = in->recipe;
    char *dir = str_cstr(arena, str_fmt(arena, "%s/%.*s", server_dir(in, arena), STR_ARG(version)));
    Str entry = str_from_cstr(r->entry);
    usize hole = str_find(entry, S("{version}"));
    if (hole != STR_NPOS)
        entry = str_fmt(arena, "%.*s%.*s%.*s", (int)hole, entry.ptr, STR_ARG(version),
                        STR_ARG(str_sub(entry, hole + 9, entry.len)));
    char *program = str_cstr(arena, str_fmt(arena, "%s/%.*s", tmp, STR_ARG(entry)));
    if (!os_file_info(program).exists) return false;
    if (!node) chmod(program, 0755);
    // It has to run here before it replaces anything.
    if (r->check && !run(in, arena, split(arena, program, NULL, r->check), tmp, 30, NULL, 0, NULL))
        return false;
    if (os_file_info(dir).exists) remove_tree(in, dir); // an interrupted attempt
    if (rename(tmp, dir) != 0) return false;
    program = str_cstr(arena, str_fmt(arena, "%s/%.*s", dir, STR_ARG(entry)));
    char **argv =
        node ? split(arena, node, program, r->args) : split(arena, program, NULL, r->args);
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_array(&w);
    for (; *argv; argv++) json_write_str(&w, str_from_cstr(*argv));
    json_end_array(&w);
    bool ok = os_write_file(str_cstr(arena, str_fmt(arena, "%s/rev.json", dir)),
                            (Str){(const char *)out.items, out.len});
    array_free(&out);
    return ok;
}

// Present, and still able to run.
static bool have_version(Installer *in, Arena *arena, Str version) {
    return installed(in, arena, false) &&
           os_file_info(str_cstr(arena, str_fmt(arena, "%s/%.*s/rev.json", server_dir(in, arena),
                                                STR_ARG(version))))
               .exists;
}

static bool download_github(Installer *in, Arena *arena, const char *tmp) {
    const Recipe *r = in->recipe;
    if (!r->prefix) {
        report(in, INSTALL_FAILED,
               "no download for this system; install it with your package manager");
        return false;
    }
    Str prefix = str_from_cstr(r->prefix), list;
    char *url = str_cstr(
        arena, str_fmt(arena, "https://api.github.com/repos/%s/releases?per_page=15", r->repo));
    if (!fetch(in, arena, url, NULL, 0, &list)) {
        report(in, INSTALL_FAILED, "cannot reach github.com");
        return false;
    }
    ReleaseAsset a;
    if (!install_pick_release(json_parse(arena, list, NULL), cutoff_date(arena), arena,
                              str_cstr(arena, prefix), r->suffix, &a)) {
        report(in, INSTALL_FAILED, "no suitable release found");
        return false;
    }
    if (have_version(in, arena, a.version)) return true;
    char *file = str_cstr(arena, str_fmt(arena, "%s/%.*s", tmp, STR_ARG(a.name)));
    if (!fetch(in, arena, str_cstr(arena, a.url), file, a.size, NULL)) {
        report(in, INSTALL_FAILED, "download failed");
        return false;
    }
    if (!install_check_digest(file, a.sha256)) {
        report(in, INSTALL_FAILED, "the download does not match its checksum; not used");
        return false;
    }
    report(in, INSTALL_WORKING, "unpacking");
    if (!unpack(in, arena, file, tmp, r->entry)) return false;
    os_remove_file(file);
    return adopt(in, arena, tmp, a.version, NULL);
}

static bool download(Installer *in, Arena *arena) {
    char *tmp = str_cstr(arena, str_fmt(arena, "%s/.tmp-%d", server_dir(in, arena), (int)getpid()));
    make_dirs(tmp);
    bool ok = download_github(in, arena, tmp);
    if (os_file_info(tmp).exists) remove_tree(in, tmp);
    return ok;
}

// --- the thread -----------------------------------------------------------------------

static void ready(Installer *in, char **argv) {
    for (; *argv; argv++) array_push(&in->command, strdup(*argv));
    array_push(&in->command, NULL);
    report(in, INSTALL_READY, "%s", "");
}

// A copy the person installed. It must work: rustup, for one, puts a
// rust-analyzer in PATH that only says it is not installed.
static bool in_path(Installer *in, Arena *arena) {
    const Recipe *r = in->recipe;
    if (getenv("REV_IGNORE_INSTALLED_PROGRAMS")) return false; // to check the downloads
    char *program = r->program ? process_find(arena, r->program) : NULL;
    if (!program) return false;
#ifdef __APPLE__
    // Without the developer tools, the programs in /usr/bin are stubs that
    // open a dialog asking to install them.
    if (str_starts_with(str_from_cstr(program), S("/usr/bin/"))) {
        char *select[] = {"/usr/bin/xcode-select", "-p", NULL};
        if (!run(in, arena, select, NULL, 10, NULL, 0, NULL)) return false;
    }
#endif
    if (r->check && !run(in, arena, split(arena, program, NULL, r->check), NULL, 20, NULL, 0, NULL))
        return false;
    ready(in, split(arena, program, NULL, r->args));
    return true;
}

static void *install_thread(void *arg) {
    Installer *in = arg;
    Arena *arena = arena_new(0);
    if (in_path(in, arena)) {
        // Ready.
    } else {
        char **argv = in->data_dir ? installed(in, arena, true) : NULL;
        if (argv) ready(in, argv);
        if (in->data_dir && in->allow_download) {
            char *base = server_dir(in, arena);
            char *stamp = str_cstr(arena, str_fmt(arena, "%s/.checked", base));
            char *failed_stamp = str_cstr(arena, str_fmt(arena, "%s/.check-failed", base));
            FileInfo checked = os_file_info(stamp), failed = os_file_info(failed_stamp);
            i64 now = (i64)time(NULL);
            bool due = !checked.exists || now - checked.mtime_ns / 1000000000 > UPDATE_EVERY_S;
            // With a copy to run, a check that just failed waits: not at every start.
            if (failed.exists && now - failed.mtime_ns / 1000000000 < RETRY_AFTER_S) due = false;
            if (!argv || due) {
                report(in, INSTALL_WORKING, "looking for a download");
                make_dirs(base);
                if (download(in, arena)) {
                    os_write_file(stamp, S(""));
                    os_remove_file(failed_stamp);
                } else if (!atomic_load(&in->cancel)) {
                    os_write_file(failed_stamp, S(""));
                }
                if (!argv && (argv = installed(in, arena, false)) != NULL) ready(in, argv);
            }
        }
        // Does nothing when it is ready, or already failed for a better reason.
        report(in, INSTALL_FAILED, "%s",
               in->allow_download ? "could not be installed" : "not installed");
    }
    arena_free(arena);
    scratch_release();
    return NULL;
}

Installer *install_start(const char *server, const char *data_dir, const char *log_dir,
                         bool allow_download, void (*wake)(void *), void *user) {
    const Recipe *r = find_recipe(server);
    ASSERT(r);
    Installer *in = calloc(1, sizeof *in);
    ASSERT(in);
    in->recipe = r;
    in->data_dir = data_dir ? strdup(data_dir) : NULL;
    in->log_dir = log_dir ? strdup(log_dir) : NULL;
    in->allow_download = allow_download && data_dir;
    in->wake = wake;
    in->user = user;
    if (data_dir) make_dirs(data_dir);
    snprintf(in->progress, sizeof in->progress, "starting");
    pthread_mutex_init(&in->mutex, NULL);
    ASSERT(pthread_create(&in->thread, NULL, install_thread, in) == 0);
    return in;
}

InstallState install_poll(Installer *in, char *progress, usize cap) {
    pthread_mutex_lock(&in->mutex);
    InstallState state = in->state;
    snprintf(progress, cap, "%s", in->progress);
    pthread_mutex_unlock(&in->mutex);
    return state;
}

char *const *install_command(const Installer *in) {
    return in->command.items;
}

void install_free(Installer *in) {
    if (!in) return;
    atomic_store(&in->cancel, true);
    pthread_join(in->thread, NULL);
    for (usize i = 0; i < in->command.len; i++) free(in->command.items[i]);
    array_free(&in->command);
    pthread_mutex_destroy(&in->mutex);
    free(in->data_dir);
    free(in->log_dir);
    free(in);
}
