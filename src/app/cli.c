// cli: what `rev` does from a terminal: opening a local repository in the application (the
// one running, when there is one), and the commands an agent listens for comments with.
#include "app/app.h"

#include "platform/os.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

static void usage(void) {
    printf("%s",
           "Rev " REV_VERSION ": pull requests, issues and local changes, reviewed.\n"
           "\n"
           "Usage:\n"
           "  rev                    Open the application\n"
           "  rev review [path]      Review the changes of a local repository (default: .)\n"
           "  rev open [path]        Browse the files of a local repository\n"
           "  rev agent              Instructions for a coding agent\n"
           "  rev --help             This help\n"
           "  rev --version          The version\n"
           "\n"
           "Options of the application, for its tests:\n"
           "  --script <file>        Run a script of keys and clicks, with the window hidden\n"
           "  --size <W>x<H>         The size of the window, in points\n");
}

static void agent_help(void) {
    printf("%s",
           "You are connected to Rev, where the person reviews the changes of this repository\n"
           "and comments on them. Work like this:\n"
           "\n"
           "1. Run `rev agent wait` in the background, from inside the repository. It blocks\n"
           "   until the person writes comments, prints them, and exits. While it runs, Rev\n"
           "   shows that you are listening.\n"
           "2. For each comment printed, do what it asks (change the code, or answer).\n"
           "3. Answer each thread: `rev agent reply <thread> \"<what you did>\"`.\n"
           "   Add --resolve when the comment is fully dealt with.\n"
           "4. Run `rev agent wait` again, and repeat until it says you were disconnected.\n"
           "\n"
           "Other commands:\n"
           "  rev agent threads              The open threads, with their comments\n"
           "  rev agent resolve <thread>     Resolve a thread without a reply\n"
           "  rev agent request-review [note]  Ask the person to review your changes in Rev\n"
           "  rev agent stop                 Stop being shown as listening\n"
           "\n"
           "Exit codes of `rev agent wait`: 0 comments were printed, 2 disconnected by the\n"
           "person (stop listening), 3 another agent is already listening in this worktree.\n");
}

// --- the application already running
// --------------------------------------------------------------------

static void ipc_dir(char *out, usize cap) {
    snprintf(out, cap, "%s/ipc", g.data_dir);
}

// The Rev that listens keeps its pid file locked for as long as it runs. A file left by one
// that ended, or whose pid another program has since, is locked by nobody.
static int g_ipc_lock = -1;

static bool app_running(void) {
    if (g_ipc_lock >= 0) return false; // this one
    char path[1100];
    snprintf(path, sizeof path, "%s/ipc/pid", g.data_dir);
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) return false;
    bool held = flock(fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK;
    close(fd); // which also gives back a lock taken here
    return held;
}

static bool ipc_send(const char *cmd, const char *path) {
    char dir[1024], file[1200], tmp[1200];
    ipc_dir(dir, sizeof dir);
    os_make_dir(dir);
    u64 stamp = os_now_ns();
    snprintf(tmp, sizeof tmp, "%s/%llx-%d.tmp", dir, (unsigned long long)stamp, (int)getpid());
    snprintf(file, sizeof file, "%s/%llx-%d.cmd", dir, (unsigned long long)stamp, (int)getpid());
    char text[1200];
    int n = snprintf(text, sizeof text, "%s\n%s\n", cmd, path);
    if (!os_write_file(tmp, (Str){text, (usize)n})) return false;
    return rename(tmp, file) == 0;
}

// What was asked of a Rev that ended before taking it is not opened by the next one.
static void ipc_forget_commands(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        usize len = strlen(e->d_name);
        if (len < 5 ||
            (strcmp(e->d_name + len - 4, ".cmd") != 0 && strcmp(e->d_name + len - 4, ".tmp") != 0))
            continue;
        char file[1400];
        snprintf(file, sizeof file, "%s/%s", dir, e->d_name);
        os_remove_file(file);
    }
    closedir(d);
}

void ipc_listen(void) {
    if (g.script) return; // a scripted run is not the person's application
    char dir[1024], path[1100];
    ipc_dir(dir, sizeof dir);
    os_make_dir(dir);
    snprintf(path, sizeof path, "%s/pid", dir);
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) != 0) {
        // Another Rev on this data folder listens: what is asked goes to that one.
        bool other = errno == EWOULDBLOCK;
        close(fd);
        if (other) return;
        fd = -1;
    }
    char text[32];
    int n = snprintf(text, sizeof text, "%d\n", (int)getpid());
    if (fd < 0 || ftruncate(fd, 0) != 0 || write(fd, text, (usize)n) != n) {
        ui_toast("`rev review` from a terminal will not reach this window: %s could not be "
                 "written (%s)",
                 path, strerror(errno));
        if (fd >= 0) close(fd);
        return;
    }
    g_ipc_lock = fd;
    ipc_forget_commands(dir);
}

// At quit: nobody listens any more.
void ipc_close(void) {
    if (g_ipc_lock < 0) return;
    char path[1100];
    snprintf(path, sizeof path, "%s/ipc/pid", g.data_dir);
    os_remove_file(path);
    close(g_ipc_lock);
    g_ipc_lock = -1;
}

void ipc_poll(void) {
    // A dialog or a menu that is open, perhaps with text in it, is not closed from outside:
    // what was asked waits for it.
    if (g_ipc_lock < 0 || g.overlay != OV_NONE) return;
    char dir[1024];
    ipc_dir(dir, sizeof dir);
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        usize len = strlen(e->d_name);
        if (len < 5 || strcmp(e->d_name + len - 4, ".cmd") != 0) continue;
        char file[1400];
        snprintf(file, sizeof file, "%s/%s", dir, e->d_name);
        Str text;
        if (os_read_file(g.frame, file, &text)) {
            usize nl = str_find_char(text, '\n');
            if (nl != STR_NPOS) {
                Str cmd = str_sub(text, 0, nl);
                Str path = str_trim(str_sub(text, nl + 1, text.len));
                if (path.len)
                    nav_local(str_cstr(g.frame, path),
                              str_eq(cmd, S("open")) ? LS_FILES : LS_REVIEW, true);
                window_show(g.window);
                g.dirty = true;
            }
        }
        os_remove_file(file);
    }
    closedir(d);
}

// --- rev agent
// ---------------------------------------------------------------------------------------------------

static bool worktree_top(char *top, usize cap) {
    char cwd[1024];
    if (!getcwd(cwd, sizeof cwd) || !repo_top(cwd, top, cap)) {
        fprintf(stderr, "rev: not inside a git repository\n");
        return false;
    }
    return true;
}

static void agent_files(const char *top, char *beat, char *flag, usize cap) {
    char path[1100];
    local_threads_path(top, path, sizeof path);
    snprintf(beat, cap, "%s.agent", path);
    snprintf(flag, cap, "%s.disconnect", path);
}

static void beat_write(const char *beat, i64 ahead) {
    char text[32];
    int n = snprintf(text, sizeof text, "%d\n", (int)getpid());
    os_write_file(beat, (Str){text, (usize)n});
    if (ahead) {
        // Still connected while the comments are worked on: the beat is good for a while.
        struct timeval tv[2] = {{.tv_sec = time(NULL) + ahead}, {.tv_sec = time(NULL) + ahead}};
        utimes(beat, tv);
    }
}

static void thread_print(const LocalThread *t, bool only_new) {
    printf("[thread %llu] %s", (unsigned long long)t->id, t->path);
    if (t->line) printf(":%u", t->line);
    if (t->start_line && t->start_line < t->line) printf(" (lines %u-%u)", t->start_line, t->line);
    if (t->commit[0]) printf(" (on commit %.7s)", t->commit);
    printf("\n");
    for (const char *q = t->quote; *q;) {
        const char *nl = strchr(q, '\n');
        int len = nl ? (int)(nl - q) : (int)strlen(q);
        printf("  > %.*s\n", len, q);
        q += len + (nl ? 1 : 0);
    }
    for (usize i = 0; i < t->comments.len; i++) {
        const LocalComment *c = &t->comments.items[i];
        bool is_new = strcmp(c->author, "you") == 0 && !c->delivered;
        if (only_new && !is_new && i + 3 < t->comments.len) continue; // the last few give context
        printf("  %s%s: %s\n", is_new ? "(new) " : "",
               strcmp(c->author, "you") == 0 ? "person" : c->author, c->body);
    }
    printf("\n");
}

static bool comment_is_fresh(const LocalComment *c) {
    return strcmp(c->author, "you") == 0 && !c->delivered;
}

// The comments of the person no agent was given yet, in the threads still open.
static u32 fresh_comments(const LocalThreads *lt) {
    u32 fresh = 0;
    for (usize i = 0; i < lt->threads.len; i++) {
        const LocalThread *t = &lt->threads.items[i];
        for (usize k = 0; !t->resolved && k < t->comments.len; k++)
            if (comment_is_fresh(&t->comments.items[k])) fresh++;
    }
    return fresh;
}

static int threads_unsaved(void) {
    fprintf(stderr, "rev: the comments could not be saved: %s\n", strerror(errno));
    return 1;
}

static int agent_wait(const char *top) {
    char beat[1200], flag[1200];
    agent_files(top, beat, flag, sizeof beat);
    // One agent per worktree.
    FileInfo info = os_file_info(beat);
    if (info.exists && (i64)time(NULL) - info.mtime_ns / 1000000000ll < 5) {
        FILE *f = fopen(beat, "r");
        long pid = 0;
        if (f) {
            if (fscanf(f, "%ld", &pid) != 1) pid = 0;
            fclose(f);
        }
        if (pid > 0 && pid != (long)getpid() && kill((pid_t)pid, 0) == 0) {
            fprintf(stderr, "rev: another agent is already listening in this worktree\n");
            return 3;
        }
    }
    os_remove_file(flag);
    LocalThreads lt = {0};
    for (;;) {
        if (os_file_info(flag).exists) {
            os_remove_file(flag);
            os_remove_file(beat);
            printf("Disconnected by the person. Stop listening: do not run `rev agent wait` again "
                   "until asked.\n");
            return 2;
        }
        beat_write(beat, 0);
        local_threads_load(&lt, top);
        if (fresh_comments(&lt)) {
            // Counted again under the lock: what is given is what the file then says.
            if (!local_threads_begin(&lt, top)) return threads_unsaved();
            u32 fresh = fresh_comments(&lt);
            printf("%u new comment%s from the person:\n\n", fresh, fresh == 1 ? "" : "s");
            for (usize i = 0; i < lt.threads.len; i++) {
                LocalThread *t = &lt.threads.items[i];
                if (t->resolved) continue;
                bool has = false;
                for (usize k = 0; k < t->comments.len; k++)
                    if (comment_is_fresh(&t->comments.items[k])) has = true;
                if (!has) continue;
                thread_print(t, true);
                for (usize k = 0; k < t->comments.len; k++) t->comments.items[k].delivered = true;
            }
            printf("Deal with each, answer with `rev agent reply <thread> \"<text>\"` (add "
                   "--resolve when done), then run `rev agent wait` again.\n");
            if (!local_threads_commit(&lt)) return threads_unsaved();
            beat_write(beat, 900);
            return 0;
        }
        fflush(stdout);
        os_sleep_ms(1000);
    }
}

// A threads file that is there and cannot be read is not "no threads": the agent is told.
static bool threads_readable(const char *path) {
    if (!os_file_info(path).exists) return true;
    Arena *a = arena_new(KB(64));
    Str text, error = {0};
    bool ok = os_read_file(a, path, &text);
    if (!ok)
        fprintf(stderr, "rev: the comments could not be read: %s: %s\n", path, strerror(errno));
    else if (!(ok = json_parse(a, text, &error) != NULL))
        fprintf(stderr, "rev: the comments could not be read: %s: %.*s\n", path, STR_ARG(error));
    arena_free(a);
    return ok;
}

static int agent_main(int argc, char **argv) {
    if (argc < 1) {
        agent_help();
        return 0;
    }
    const char *cmd = argv[0];
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0) {
        agent_help();
        return 0;
    }
    char top[1024];
    if (!worktree_top(top, sizeof top)) return 1;
    char beat[1200], flag[1200];
    agent_files(top, beat, flag, sizeof beat);
    if (strcmp(cmd, "wait") == 0) return agent_wait(top);
    if (strcmp(cmd, "stop") == 0) {
        os_remove_file(beat);
        return 0;
    }
    LocalThreads lt = {0};
    local_threads_load(&lt, top);
    if (!threads_readable(lt.path)) return 1;
    if (strcmp(cmd, "threads") == 0) {
        u32 n = 0;
        for (usize i = 0; i < lt.threads.len; i++)
            if (!lt.threads.items[i].resolved) thread_print(&lt.threads.items[i], false), n++;
        if (!n) printf("No open threads.\n");
        return 0;
    }
    if (strcmp(cmd, "reply") == 0 || strcmp(cmd, "resolve") == 0) {
        bool reply = strcmp(cmd, "reply") == 0, resolve = !reply;
        const char *id_arg = NULL, *text = NULL;
        for (int i = 1; i < argc; i++) {
            if (strcmp(argv[i], "--resolve") == 0)
                resolve = true;
            else if (!id_arg)
                id_arg = argv[i];
            else if (!text)
                text = argv[i];
        }
        if (!id_arg || (reply && (!text || !*text))) {
            fprintf(stderr, reply ? "usage: rev agent reply <thread> \"<text>\" [--resolve]\n"
                                  : "usage: rev agent resolve <thread>\n");
            return 1;
        }
        u64 id = strtoull(id_arg, NULL, 10);
        if (!local_thread_find(&lt, id)) {
            fprintf(stderr, "rev: no thread %s\n", id_arg);
            return 1;
        }
        if (!local_threads_begin(&lt, top)) return threads_unsaved();
        LocalThread *t = local_thread_find(&lt, id);
        if (!t) {
            // Gone between the look and the lock: nothing is changed.
            local_threads_commit(&lt);
            fprintf(stderr, "rev: no thread %s\n", id_arg);
            return 1;
        }
        if (reply) {
            local_thread_reply(&lt, t, "agent", text);
            array_last(&t->comments).delivered = true;
        }
        if (resolve) {
            t->resolved = true;
            t->resolved_at = (i64)time(NULL);
        }
        if (!local_threads_commit(&lt)) return threads_unsaved();
        printf(resolve ? "Thread %s resolved.\n" : "Replied to thread %s.\n", id_arg);
        return 0;
    }
    if (strcmp(cmd, "request-review") == 0) {
        if (!local_threads_begin(&lt, top)) return threads_unsaved();
        lt.review_requested = true;
        snprintf(lt.request_note, sizeof lt.request_note, "%s", argc > 1 ? argv[1] : "");
        if (!local_threads_commit(&lt)) return threads_unsaved();
        if (app_running()) {
            ipc_send("review", top);
            printf("Review requested: Rev shows it to the person.\n");
        } else {
            printf("Review requested. Rev is not running: the person sees it when they run "
                   "`rev review`.\n");
        }
        return 0;
    }
    fprintf(stderr, "rev: unknown agent command: %s\n\n", cmd);
    agent_help();
    return 1;
}

// --- the icon, as a PNG file: for the application bundle (make app)
// ------------------------------------

static u32 crc_update(u32 crc, const u8 *data, usize len) {
    for (usize i = 0; i < len; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return crc;
}

static void png_chunk(FILE *f, const char *type, const u8 *data, u32 len) {
    u8 head[8] = {(u8)(len >> 24), (u8)(len >> 16), (u8)(len >> 8), (u8)len,
                  (u8)type[0],     (u8)type[1],     (u8)type[2],    (u8)type[3]};
    fwrite(head, 1, 8, f);
    if (len) fwrite(data, 1, len, f);
    u32 crc = crc_update(0xffffffffu, head + 4, 4);
    crc = ~crc_update(crc, data, len);
    u8 tail[4] = {(u8)(crc >> 24), (u8)(crc >> 16), (u8)(crc >> 8), (u8)crc};
    fwrite(tail, 1, 4, f);
}

// Not compressed: the rows go in stored blocks, which every reader takes.
static bool write_icon(const char *path, int size) {
    if (size < 8 || size > 2048) return false;
    usize row = (usize)size * 4 + 1, raw_len = row * (usize)size;
    u8 *rgba = malloc((usize)size * (usize)size * 4), *raw = malloc(raw_len);
    u8 *z = malloc(raw_len + raw_len / 65535 * 5 + 16);
    ASSERT(rgba && raw && z);
    logo_icon(size, rgba);
    for (int y = 0; y < size; y++) {
        raw[(usize)y * row] = 0;
        memcpy(raw + (usize)y * row + 1, rgba + (usize)y * (usize)size * 4, (usize)size * 4);
    }
    usize n = 0;
    z[n++] = 0x78, z[n++] = 0x01;
    u32 a = 1, b = 0;
    for (usize at = 0; at < raw_len;) {
        usize len = MIN(raw_len - at, 65535);
        z[n++] = at + len == raw_len;
        z[n++] = (u8)len, z[n++] = (u8)(len >> 8), z[n++] = (u8)~len, z[n++] = (u8)(~len >> 8);
        memcpy(z + n, raw + at, len);
        for (usize i = 0; i < len; i++) a = (a + raw[at + i]) % 65521, b = (b + a) % 65521;
        n += len, at += len;
    }
    u32 adler = b << 16 | a;
    z[n++] = (u8)(adler >> 24), z[n++] = (u8)(adler >> 16), z[n++] = (u8)(adler >> 8),
    z[n++] = (u8)adler;
    FILE *f = fopen(path, "wb");
    bool ok = f != NULL;
    if (ok) {
        fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
        u8 ihdr[13] = {(u8)(size >> 24),
                       (u8)(size >> 16),
                       (u8)(size >> 8),
                       (u8)size,
                       (u8)(size >> 24),
                       (u8)(size >> 16),
                       (u8)(size >> 8),
                       (u8)size,
                       8,
                       6,
                       0,
                       0,
                       0};
        png_chunk(f, "IHDR", ihdr, sizeof ihdr);
        png_chunk(f, "IDAT", z, (u32)n);
        png_chunk(f, "IEND", NULL, 0);
        ok = fclose(f) == 0;
    }
    free(rgba);
    free(raw);
    free(z);
    return ok;
}

// --- the entry
// ---------------------------------------------------------------------------------------------------

// What follows `rev`: read once, here, for the terminal and for the application alike.
bool cli_parse(int argc, char **argv, CliArgs *args, char *error, usize cap) {
    *args = (CliArgs){0};
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--script") == 0) {
            if (i + 1 >= argc) {
                snprintf(error, cap, "--script needs a file");
                return false;
            }
            args->script = argv[++i];
        } else if (strcmp(a, "--size") == 0) {
            char rest = 0;
            if (i + 1 >= argc ||
                sscanf(argv[++i], "%dx%d%c", &args->width, &args->height, &rest) != 2 ||
                args->width < CLI_SIZE_MIN || args->width > CLI_SIZE_MAX ||
                args->height < CLI_SIZE_MIN || args->height > CLI_SIZE_MAX) {
                snprintf(error, cap, "--size needs <W>x<H>, each from %d to %d", CLI_SIZE_MIN,
                         CLI_SIZE_MAX);
                return false;
            }
        } else if (strcmp(a, "review") == 0 || strcmp(a, "open") == 0) {
            if (args->command) {
                snprintf(error, cap, "%s: only one of review and open", a);
                return false;
            }
            args->command = a;
            args->path = i + 1 < argc && argv[i + 1][0] != '-' ? argv[++i] : ".";
        } else {
            snprintf(error, cap, "unknown %s: %s", a[0] == '-' ? "option" : "command", a);
            return false;
        }
    }
    return true;
}

int cli_main(int argc, char **argv, bool *run_app, CliArgs *args) {
    *run_app = false;
    *args = (CliArgs){0};
    const char *cmd = argc > 1 ? argv[1] : "";
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        usage();
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-v") == 0) {
        printf("rev " REV_VERSION "\n");
        return 0;
    }
    if (strcmp(cmd, "--write-icon") == 0) {
        if (argc < 4 || !write_icon(argv[2], atoi(argv[3]))) {
            fprintf(stderr, "usage: rev --write-icon <file.png> <size>\n");
            return 1;
        }
        return 0;
    }
    if (strcmp(cmd, "agent") == 0) return agent_main(argc - 2, argv + 2);
    char error[300];
    if (!cli_parse(argc, argv, args, error, sizeof error)) {
        fprintf(stderr, "rev: %s\n\n", error);
        usage();
        return 1;
    }
    if (args->command) {
        char *abs = realpath(args->path, NULL);
        if (!abs) {
            fprintf(stderr, "rev: %s: no such file or directory\n", args->path);
            return 1;
        }
        char top[sizeof args->local];
        bool fits = strlen(abs) < sizeof args->local;
        if (fits) snprintf(args->local, sizeof args->local, "%s", abs);
        free(abs);
        if (!fits) {
            fprintf(stderr, "rev: %s: the path is too long\n", args->path);
            return 1;
        }
        if (!repo_top(args->local, top, sizeof top)) {
            fprintf(stderr, "rev: %s is not in a git repository\n", args->local);
            return 1;
        }
        // The application already open takes it.
        if (!args->script && app_running() && ipc_send(args->command, args->local)) return 0;
    }
    *run_app = true;
    return 0;
}

// Settings > About > Install CLI: a link to this program where the shell finds it.
bool cli_install(char *where, usize cap, char *error, usize ecap) {
    char exe[1024] = "";
#ifdef __APPLE__
    uint32_t size = sizeof exe;
    if (_NSGetExecutablePath(exe, &size) != 0) exe[0] = 0;
#else
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    exe[n > 0 ? n : 0] = 0;
#endif
    // By realpath's own allocation: the longest path differs between systems.
    char *real = exe[0] ? realpath(exe, NULL) : NULL;
    if (!real) {
        snprintf(error, ecap, "the program's own path could not be found");
        return false;
    }
    const char *home = getenv("HOME");
    char local[1024];
    snprintf(local, sizeof local, "%s/.local/bin", home ? home : "");
    const char *dirs[] = {"/usr/local/bin", local};
    for (u32 i = 0; i < ARRAY_LEN(dirs); i++) {
        if (i == 1) {
            char parent[1024];
            snprintf(parent, sizeof parent, "%s/.local", home ? home : "");
            os_make_dir(parent);
            os_make_dir(local);
        }
        if (access(dirs[i], W_OK) != 0) continue;
        char link[1100];
        snprintf(link, sizeof link, "%s/rev", dirs[i]);
        struct stat st;
        if (lstat(link, &st) == 0) {
            if (!S_ISLNK(st.st_mode)) {
                snprintf(error, ecap, "%s exists and is not a link", link);
                free(real);
                return false;
            }
            unlink(link);
        }
        if (symlink(real, link) == 0) {
            snprintf(where, cap, "%s", link);
            free(real);
            return true;
        }
    }
    snprintf(error, ecap, "neither /usr/local/bin nor ~/.local/bin can be written to");
    free(real);
    return false;
}
