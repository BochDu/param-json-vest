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

static void check_snapshot(const pjv_storage *storage, const char *path,
                           const char *expected, size_t expected_size)
{
    char *data;
    size_t size;
    EXPECT(storage->read_all(storage->user, path, &data, &size), PJV_OK);
    CHECK(data && size == expected_size);
    CHECK(!memcmp(data, expected, size));
    storage->release_read(storage->user, data, size);
}

static void expect_short_write(const pjv_storage *storage, const char *path,
                               const char *snapshot, size_t size)
{
    struct rlimit original;
    CHECK(getrlimit(RLIMIT_FSIZE, &original) == 0);
    const struct rlimit limit = { .rlim_cur = 1, .rlim_max = original.rlim_max };
    struct sigaction ignore = { .sa_handler = SIG_IGN };
    struct sigaction previous;
    CHECK(sigemptyset(&ignore.sa_mask) == 0);
    CHECK(sigaction(SIGXFSZ, &ignore, &previous) == 0);
    CHECK(setrlimit(RLIMIT_FSIZE, &limit) == 0);
    const pjv_status status = storage->replace_atomic(storage->user, path, snapshot, size);
    CHECK(setrlimit(RLIMIT_FSIZE, &original) == 0);
    CHECK(sigaction(SIGXFSZ, &previous, NULL) == 0);
    EXPECT(status, PJV_STORAGE_ERROR);
}

int main(void)
{
    char directory[] = "pjv-posix-XXXXXX";
    CHECK(mkdtemp(directory));
    char path[sizeof(directory) + sizeof("/snapshot.") + sizeof(PJV_SNAPSHOT_EXTENSION)];
    const int length = snprintf(path, sizeof(path), "%s/snapshot.%s",
                                directory, PJV_SNAPSHOT_EXTENSION);
    CHECK(length > 0 && (size_t)length < sizeof(path));
    expected_path = path;

    demo_posix_options options = { .on_commit = on_commit };
    const pjv_storage storage = demo_posix_storage(&options);
    char *data;
    size_t size;
    EXPECT(storage.read_all(storage.user, path, &data, &size), PJV_NOT_FOUND);

    const char first[] = { '\x01', '\x02', '\x03' };
    const char second[] = { 'P', 'J', 'V', 'B', '\0', '\x01', '\x7f' };
    EXPECT(storage.replace_atomic(storage.user, path, first, sizeof(first)), PJV_OK);
    check_snapshot(&storage, path, first, sizeof(first));
    CHECK(commits == 1);
    EXPECT(storage.replace_atomic(storage.user, path, second, sizeof(second)), PJV_OK);
    check_snapshot(&storage, path, second, sizeof(second));
    CHECK(commits == 2);

    expect_short_write(&storage, path, first, sizeof(first));
    check_snapshot(&storage, path, second, sizeof(second));
    CHECK(commits == 2);

    CHECK(unlink(path) == 0);
    CHECK(mkdir(path, 0700) == 0);
    EXPECT(storage.replace_atomic(storage.user, path, first, sizeof(first)), PJV_STORAGE_ERROR);
    CHECK(commits == 2);
    CHECK(rmdir(path) == 0);

    if (pathconf(directory, _PC_NAME_MAX) >= 255) {
        char long_path[sizeof(directory) + 1 + 255];
        const size_t prefix = sizeof(directory);
        memcpy(long_path, directory, prefix - 1);
        long_path[prefix - 1] = '/';
        memset(long_path + prefix, 's', 255);
        long_path[prefix + 255] = '\0';
        expected_path = long_path;
        EXPECT(storage.replace_atomic(storage.user, long_path, first, sizeof(first)), PJV_OK);
        EXPECT(storage.replace_atomic(storage.user, long_path, second, sizeof(second)), PJV_OK);
        check_snapshot(&storage, long_path, second, sizeof(second));
        CHECK(commits == 4 && unlink(long_path) == 0);
    }
    CHECK(rmdir(directory) == 0);
    return EXIT_SUCCESS;
}
