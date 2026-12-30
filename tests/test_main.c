// Test runner. Usage: rev_tests [filter]  (runs tests whose name contains filter)
#include "test.h"

#include "platform/os.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct TestCase {
    const char *name;
    TestFn fn;
} TestCase;

static TestCase g_tests[1024];
static usize g_test_count;
static int g_failures;

void test_register(const char *name, TestFn fn) {
    ASSERT(g_test_count < ARRAY_LEN(g_tests));
    g_tests[g_test_count++] = (TestCase){name, fn};
}

void test_fail(const char *file, int line, const char *fmt, ...) {
    g_failures++;
    if (g_failures > 20) return; // keep the output readable
    fprintf(stderr, "    %s:%d: ", file, line);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static int by_name(const void *a, const void *b) {
    return strcmp(((const TestCase *)a)->name, ((const TestCase *)b)->name);
}

// --- the folder of the run ---------------------------------------------------------------------

static char g_temp_dir[] = "/tmp/rev-tests-XXXXXX";

void test_temp_path(char path[TEST_TEMP_PATH_MAX], const char *name) {
    int len = snprintf(path, TEST_TEMP_PATH_MAX, "%s/%s", g_temp_dir, name);
    ASSERT(len > 0 && len < TEST_TEMP_PATH_MAX);
}

// Removes a folder and what is in it, following no link.
static void remove_tree(const char *path) {
    DIR *d = opendir(path);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child[PATH_MAX];
        if (snprintf(child, sizeof child, "%s/%s", path, e->d_name) >= (int)sizeof child) continue;
        struct stat st;
        if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode))
            remove_tree(child);
        else
            unlink(child);
    }
    if (d) closedir(d);
    rmdir(path);
}

typedef struct TempGuard {
    pid_t pid;
    int alive; // closed by the system when the runner ends
} TempGuard;

// Makes the folder of the run, and starts the process that removes it once the runner has
// ended. A process apart, because a failed assertion, a sanitizer's report or a kill leaves the
// runner no time to clean up.
static TempGuard temp_guard_start(void) {
    int ends[2];
    if (!mkdtemp(g_temp_dir) || pipe(ends) != 0) {
        perror("rev_tests: no temporary folder");
        exit(2);
    }
    // Not inherited by the programs the tests start: one left running would hide the end.
    fcntl(ends[1], F_SETFD, FD_CLOEXEC);
    pid_t pid = fork();
    if (pid < 0) {
        perror("rev_tests: no process to clean up");
        rmdir(g_temp_dir);
        exit(2);
    }
    if (pid == 0) {
        setsid(); // what interrupts or kills the runner's group leaves this one to finish
        close(ends[1]);
        char byte;
        while (read(ends[0], &byte, 1) < 0 && errno == EINTR) {
        }
        // A program that outlives the runner for a moment may still write in the folder.
        for (int i = 0; i < 50 && access(g_temp_dir, F_OK) == 0; i++) {
            if (i) os_sleep_ms(100);
            remove_tree(g_temp_dir);
        }
        _exit(access(g_temp_dir, F_OK) == 0 ? 1 : 0);
    }
    close(ends[0]);
    // What the code under test puts in the system's temporary folder goes there too.
    setenv("TMPDIR", g_temp_dir, 1);
    return (TempGuard){.pid = pid, .alive = ends[1]};
}

// Has the folder removed now, and waits for it. False when something is left.
static bool temp_guard_finish(TempGuard guard) {
    close(guard.alive);
    int status = 0;
    while (waitpid(guard.pid, &status, 0) < 0 && errno == EINTR) {
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

int main(int argc, char **argv) {
    const char *filter = argc > 1 ? argv[1] : NULL;
    TempGuard guard = temp_guard_start();
    qsort(g_tests, g_test_count, sizeof(TestCase), by_name);
    int ran = 0, failed = 0;
    u64 start = os_now_ns();
    for (usize i = 0; i < g_test_count; i++) {
        if (filter && !strstr(g_tests[i].name, filter)) continue;
        int before = g_failures;
        u64 t0 = os_now_ns();
        g_tests[i].fn();
        f64 ms = (f64)(os_now_ns() - t0) / 1e6;
        bool ok = g_failures == before;
        printf("%s %-44s %8.1f ms\n", ok ? "ok  " : "FAIL", g_tests[i].name, ms);
        ran++;
        failed += !ok;
    }
    printf("\n%d tests, %d failed, %.2f s\n", ran, failed, (f64)(os_now_ns() - start) / 1e9);
    fflush(stdout);
    bool clean = temp_guard_finish(guard);
    if (!clean) fprintf(stderr, "rev_tests: %s could not be removed\n", g_temp_dir);
    return failed || !clean ? 1 : 0;
}
