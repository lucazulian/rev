// ai/install: finds a program Rev runs but does not ship, or downloads it. There is one:
// claude-agent-acp, the external agent "Claude Agent".
//
// In order: a working copy in PATH, the newest copy downloaded before, a fresh download. A
// downloaded copy starts at once; newer versions are fetched in the background and used from
// the next start on.
//
// What is downloaded is a release archive from GitHub, checked against the SHA-256 its
// publisher lists before anything in it runs, and never one published less than three days
// ago, so that a tampered release has time to be noticed.
#ifndef REV_INSTALL_H
#define REV_INSTALL_H

#include "base/arena.h"
#include "base/base.h"
#include "base/json.h"
#include "base/str.h"

typedef struct Installer Installer;

typedef enum InstallState {
    INSTALL_WORKING,
    INSTALL_READY,
    INSTALL_FAILED,
} InstallState;

// Whether Rev knows how to get this program.
bool install_knows(const char *server);
// Starts looking on a thread of its own. Without a data_dir, or with
// downloads off, only PATH and earlier downloads are considered. `wake` is
// called from that thread whenever the state or the progress changes.
Installer *install_start(const char *server, const char *data_dir, const char *log_dir,
                         bool allow_download, void (*wake)(void *), void *user);
// progress gets "downloading 40%", or why it failed.
InstallState install_poll(Installer *in, char *progress, usize cap);
// The command to run, once ready: NULL-terminated, owned by the installer.
char *const *install_command(const Installer *in);
// Stops whatever is still going on.
void install_free(Installer *in);

// --- for tests ---

// Picks from GitHub's list of releases the newest that is final, was published
// before `before` (an ISO date), and has an asset whose name starts with
// `prefix`, ends with `suffix` and carries a digest. Of several such assets
// the last one in alphabetical order wins. With a NULL suffix the name has to
// be `prefix` exactly: a file published beside it under a longer name (its
// checksum, a signature) is never taken for it.
typedef struct ReleaseAsset {
    Str version, name, url, sha256;
    u64 size;
} ReleaseAsset;
bool install_pick_release(const JsonValue *releases, Str before, Arena *arena, const char *prefix,
                          const char *suffix, ReleaseAsset *out);
// Whether the file's SHA-256, in lowercase hex, is `expected`. False when it cannot be read.
bool install_check_digest(const char *path, Str expected);

#endif
