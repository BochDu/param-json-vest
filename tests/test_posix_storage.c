#define _POSIX_C_SOURCE 200809L
#include "posix_storage.h"
#include "test_check.h"

#include <signal.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

static size_t commits;
static const char *expected_path;

static void on_commit(const char *path)
{
    CHECK(path && expected_path && !strcmp(path, expected_path));
    ++commits;
}

static void check_snapshot(const pjv_storage *storage, const char *path, const char *expected)
{
    char *json;
    size_t size;
    EXPECT(storage->read_all(storage->user, path, &json, &size), PJV_OK);
    CHECK(json && size == strlen(expected));
    CHECK(!memcmp(json, expected, size + 1));
    storage->release_read(storage->user, json, size);
}

static void expect_short_write(const pjv_storage *storage, const char *path, const char *snapshot)
{
    struct rlimit original;
    CHECK(getrlimit(RLIMIT_FSIZE, &original) == 0);
    const struct rlimit limit = { .rlim_cur = 1, .rlim_max = original.rlim_max };
    struct sigaction ignore = { .sa_handler = SIG_IGN };
    struct sigaction previous;
    CHECK(sigemptyset(&ignore.sa_mask) == 0);
    CHECK(sigaction(SIGXFSZ, &ignore, &previous) == 0);
    CHECK(setrlimit(RLIMIT_FSIZE, &limit) == 0);
    const pjv_status status = storage->replace_atomic(storage->user, path, snapshot, strlen(snapshot));
    CHECK(setrlimit(RLIMIT_FSIZE, &original) == 0);
    CHECK(sigaction(SIGXFSZ, &previous, NULL) == 0);
    EXPECT(status, PJV_STORAGE_ERROR);
}

int main(void)
{
    char directory[] = "pjv-posix-XXXXXX";
    CHECK(mkdtemp(directory));
    char path[sizeof(directory) + sizeof("/snapshot.json")];
    const int length = snprintf(path, sizeof(path), "%s/snapshot.json", directory);
    CHECK(length > 0 && (size_t)length < sizeof(path));
    expected_path = path;

    demo_posix_options options = { .on_commit = on_commit };
    const pjv_storage storage = demo_posix_storage(&options);
    char *json;
    size_t size;
    EXPECT(storage.read_all(storage.user, path, &json, &size), PJV_NOT_FOUND);

    const char first[] = "{\"version\":1}";
    const char second[] = "{\"version\":2}";
    EXPECT(storage.replace_atomic(storage.user, path, first, sizeof(first) - 1), PJV_OK);
    check_snapshot(&storage, path, first);
    CHECK(commits == 1);
    EXPECT(storage.replace_atomic(storage.user, path, second, sizeof(second) - 1), PJV_OK);
    check_snapshot(&storage, path, second);
    CHECK(commits == 2);

    expect_short_write(&storage, path, first);
    check_snapshot(&storage, path, second);
    CHECK(commits == 2);

    CHECK(unlink(path) == 0);
    CHECK(mkdir(path, 0700) == 0);
    EXPECT(storage.replace_atomic(storage.user, path, first, sizeof(first) - 1), PJV_STORAGE_ERROR);
    CHECK(commits == 2);
    CHECK(rmdir(path) == 0);
    CHECK(rmdir(directory) == 0);
    return EXIT_SUCCESS;
}
