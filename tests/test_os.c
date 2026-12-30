// Examples of the platform layer's files (src/platform/os.c).
#include "test.h"

#include "platform/os.h"

#include <pthread.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct LockWaiter {
    const char *path;
    bool has_lock; // written by the thread under the lock, read after it is joined or before
} LockWaiter;

static void *lock_waiter(void *arg) {
    LockWaiter *w = arg;
    int lock = os_lock(w->path);
    __atomic_store_n(&w->has_lock, lock >= 0, __ATOMIC_SEQ_CST);
    if (lock >= 0) os_unlock(lock);
    return NULL;
}

// One holder at a time: a second one waits until the first lets go.
TEST(os_lock_makes_the_second_holder_wait) {
    char path[TEST_TEMP_PATH_MAX];
    test_temp_path(path, "rev-lock-XXXXXX");
    CHECK(os_temp_file(path));
    int lock = os_lock(path);
    CHECK(lock >= 0);
    LockWaiter w = {.path = path};
    pthread_t thread;
    CHECK(pthread_create(&thread, NULL, lock_waiter, &w) == 0);
    os_sleep_ms(100);
    CHECK(!__atomic_load_n(&w.has_lock, __ATOMIC_SEQ_CST));
    os_unlock(lock);
    pthread_join(thread, NULL);
    CHECK(w.has_lock);
    os_remove_file(path);
}

// A program that ends while it holds the lock does not keep it.
TEST(os_lock_is_given_back_when_its_holder_ends) {
    char path[TEST_TEMP_PATH_MAX];
    test_temp_path(path, "rev-lock-XXXXXX");
    CHECK(os_temp_file(path));
    pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) _exit(os_lock(path) >= 0 ? 0 : 1);
    int status = 0;
    CHECK(waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    int lock = os_lock(path);
    CHECK(lock >= 0);
    os_unlock(lock);
    os_remove_file(path);
}

TEST(os_lock_fails_where_no_file_can_be_made) {
    CHECK(os_lock("/tmp/rev-no-such-folder/x.lock") < 0);
}
