#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include <SDL3/SDL_filesystem.h>

#include "platforms/desktop/desktop_storage.h"

/* Contract tests for the desktop PalStorage backend. Contract:
 * docs/pal_contracts.md, "Storage". Decisions: docs/desktop_platform.md.
 * argv[1] is a writable directory supplied by CTest; init creates it when
 * missing. Every key written here is overwritten before it is read, missing
 * keys are never written, and directories a check depends on are removed
 * first, so results do not depend on files left by an earlier run.
 * SDL is used only to inspect and prepare the file system around the
 * backend. */

static unsigned failures = 0u;

static void check(const char* name, bool ok) {
    (void)printf("%-54s %s\n", name, ok ? "pass" : "FAIL");
    if (!ok) {
        ++failures;
    }
}

/* Sentinel that a failing read must overwrite with zero. */
constexpr uint32_t untouched_size = 0xA5A5A5A5u;

static const uint8_t sample[] = {0x00u, 0x01u, 0x7Fu, 0x80u, 0xFFu,
                                 0x0Au, 0x0Du, 0x1Au, 0x00u, 0x42u};

static const uint32_t sample_size = sizeof(sample);

static bool write_sample(PalStorage pal, const char* key) {
    return pal.write(pal.context, key, sample, sample_size) == PAL_OK;
}

static bool read_matches_sample(PalStorage pal, const char* key) {
    uint8_t buffer[sizeof(sample)] = {};
    uint32_t size                  = untouched_size;
    PalStatus status =
        pal.read(pal.context, key, buffer, sizeof(buffer), &size);
    return status == PAL_OK && size == sample_size
           && memcmp(buffer, sample, sample_size) == 0;
}

/* Writes root/name into path; false when it does not fit a root. */
static bool join_path(char path[static DESKTOP_STORAGE_ROOT_CAPACITY],
                      const char* root, const char* name) {
    int length =
        snprintf(path, DESKTOP_STORAGE_ROOT_CAPACITY, "%s/%s", root, name);
    return length > 0 && (size_t)length < DESKTOP_STORAGE_ROOT_CAPACITY;
}

static bool is_directory(const char* path) {
    SDL_PathInfo info;
    return SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_DIRECTORY;
}

static bool path_exists(const char* path) {
    return SDL_GetPathInfo(path, nullptr);
}

/* A path of exactly length bytes under root. Components stay at 99 bytes,
 * well below host file name limits, so init is able to create it. */
static bool build_long_root(char path[static DESKTOP_STORAGE_ROOT_CAPACITY],
                            const char* root, size_t length) {
    size_t root_length = strlen(root);
    if (root_length + 2u > length || length >= DESKTOP_STORAGE_ROOT_CAPACITY) {
        return false;
    }

    memcpy(path, root, root_length);
    for (size_t index = root_length; index < length; ++index) {
        path[index] = (index - root_length) % 100u == 0u ? '/' : 'c';
    }
    path[length - 1u] = 'c';
    path[length]      = '\0';
    return true;
}

static void test_init(const char* root) {
    check("init(NULL, root) -> INVALID_ARGUMENT",
          desktop_storage_init(nullptr, root) == PAL_INVALID_ARGUMENT);

    DesktopStorage storage;
    check("init with null root -> INVALID_ARGUMENT",
          desktop_storage_init(&storage, nullptr) == PAL_INVALID_ARGUMENT
              && !storage.initialized);
    check("init with empty root -> INVALID_ARGUMENT",
          desktop_storage_init(&storage, "") == PAL_INVALID_ARGUMENT
              && !storage.initialized);

    static char long_root[DESKTOP_STORAGE_ROOT_CAPACITY + 1u];
    memset(long_root, 'a', DESKTOP_STORAGE_ROOT_CAPACITY);
    long_root[DESKTOP_STORAGE_ROOT_CAPACITY] = '\0';
    check("root without room for terminator -> UNSUPPORTED",
          desktop_storage_init(&storage, long_root) == PAL_UNSUPPORTED
              && !storage.initialized);

    char exact_root[DESKTOP_STORAGE_ROOT_CAPACITY];
    bool built =
        build_long_root(exact_root, root, DESKTOP_STORAGE_ROOT_CAPACITY - 1u);
    check("root at exactly capacity -> OK, directory created",
          built && desktop_storage_init(&storage, exact_root) == PAL_OK
              && storage.initialized
              && storage.root_length == DESKTOP_STORAGE_ROOT_CAPACITY - 1u
              && is_directory(exact_root));

    return;
}

static void test_context(PalStorage pal) {
    uint8_t buffer[4] = {};
    uint32_t size     = untouched_size;
    check("read with null context -> INVALID_ARGUMENT, size 0",
          pal.read(nullptr, "key", buffer, sizeof(buffer), &size)
                  == PAL_INVALID_ARGUMENT
              && size == 0u);
    check("write with null context -> INVALID_ARGUMENT",
          pal.write(nullptr, "key", sample, sample_size)
              == PAL_INVALID_ARGUMENT);

    DesktopStorage uninitialized = {};
    PalStorage raw               = desktop_storage_interface(&uninitialized);
    size                         = untouched_size;
    check("read when uninitialized -> INVALID_STATE, size 0",
          raw.read(raw.context, "key", buffer, sizeof(buffer), &size)
                  == PAL_INVALID_STATE
              && size == 0u);
    check("write when uninitialized -> INVALID_STATE",
          raw.write(raw.context, "key", sample, sample_size)
              == PAL_INVALID_STATE);

    return;
}

static void test_round_trip(PalStorage pal) {
    check("write -> OK", write_sample(pal, "round_trip"));
    check("read returns the written bytes",
          read_matches_sample(pal, "round_trip"));

    uint8_t larger[sizeof(sample) + 8u] = {};
    uint32_t size                       = untouched_size;
    PalStatus status =
        pal.read(pal.context, "round_trip", larger, sizeof(larger), &size);
    check("larger buffer -> OK, size is the object size",
          status == PAL_OK && size == sample_size
              && memcmp(larger, sample, sample_size) == 0);

    const uint8_t shorter[] = {0x11u, 0x22u, 0x33u};
    status = pal.write(pal.context, "round_trip", shorter, sizeof(shorter));
    size   = untouched_size;
    uint8_t buffer[sizeof(sample)] = {};
    PalStatus reread =
        pal.read(pal.context, "round_trip", buffer, sizeof(buffer), &size);
    check("shorter replacement leaves no old trailing bytes",
          status == PAL_OK && reread == PAL_OK && size == sizeof(shorter)
              && memcmp(buffer, shorter, sizeof(shorter)) == 0);

    check(
        "keys name independent objects",
        write_sample(pal, "independent_a")
            && pal.write(pal.context, "independent_b", shorter, sizeof(shorter))
                   == PAL_OK
            && read_matches_sample(pal, "independent_a"));

    return;
}

/* A directory where a file is expected makes the file inaccessible. */
static void test_atomic_writes(PalStorage pal, const char* root) {
    char staging[DESKTOP_STORAGE_ROOT_CAPACITY];
    check("successful write leaves no staging file",
          write_sample(pal, "atomic") && join_path(staging, root, "atomic.tmp")
              && !path_exists(staging));

    char blocker[DESKTOP_STORAGE_ROOT_CAPACITY];
    bool blocked =
        join_path(blocker, root, "atomic.tmp") && SDL_CreateDirectory(blocker);
    const uint8_t replacement[] = {0x11u, 0x22u, 0x33u};
    PalStatus status =
        pal.write(pal.context, "atomic", replacement, sizeof(replacement));
    check("failed write -> IO_ERROR", blocked && status == PAL_IO_ERROR);
    check("  previous object preserved", read_matches_sample(pal, "atomic"));
    (void)SDL_RemovePath(blocker);

    blocked        = join_path(blocker, root, "atomic_new.tmp")
                     && SDL_CreateDirectory(blocker);
    status         = pal.write(pal.context, "atomic_new", sample, sample_size);
    uint32_t size  = untouched_size;
    PalStatus read = pal.read(pal.context, "atomic_new", nullptr, 0u, &size);
    check("failed first write leaves the object absent",
          blocked && status == PAL_IO_ERROR && read == PAL_NOT_FOUND);
    (void)SDL_RemovePath(blocker);

    return;
}

static void test_missing_object(PalStorage pal) {
    uint8_t buffer[4] = {};
    uint32_t size     = untouched_size;
    check("missing object -> NOT_FOUND, size 0",
          pal.read(pal.context, "never_written", buffer, sizeof(buffer), &size)
                  == PAL_NOT_FOUND
              && size == 0u);

    size = untouched_size;
    check("size query of missing object -> NOT_FOUND, size 0",
          pal.read(pal.context, "never_written", nullptr, 0u, &size)
                  == PAL_NOT_FOUND
              && size == 0u);

    return;
}

static void test_unreadable_object(PalStorage pal, const char* root) {
    char directory[DESKTOP_STORAGE_ROOT_CAPACITY];
    bool prepared = join_path(directory, root, "unreadable.bin")
                    && SDL_CreateDirectory(directory);

    uint8_t buffer[4] = {};
    uint32_t size     = untouched_size;
    check("object path is a directory -> IO_ERROR, size 0",
          prepared
              && pal.read(pal.context, "unreadable", buffer, sizeof(buffer),
                          &size)
                     == PAL_IO_ERROR
              && size == 0u);

    return;
}

static void test_buffer_sizes(PalStorage pal) {
    check("sizing object written", write_sample(pal, "sizing"));

    uint32_t size    = untouched_size;
    PalStatus status = pal.read(pal.context, "sizing", nullptr, 0u, &size);
    check("size query -> BUFFER_TOO_SMALL, required size",
          status == PAL_BUFFER_TOO_SMALL && size == sample_size);

    uint8_t short_buffer[sizeof(sample) - 1u] = {};
    size                                      = untouched_size;
    status = pal.read(pal.context, "sizing", short_buffer, sizeof(short_buffer),
                      &size);
    check("one byte short -> BUFFER_TOO_SMALL, required size",
          status == PAL_BUFFER_TOO_SMALL && size == sample_size);

    check("exact capacity -> OK", read_matches_sample(pal, "sizing"));

    /* Larger than one measuring step, so the remainder is counted in pieces. */
    static uint8_t large[1000u];
    for (uint32_t index = 0u; index < sizeof(large); ++index) {
        large[index] = (uint8_t)index;
    }
    status          = pal.write(pal.context, "large", large, sizeof(large));
    size            = untouched_size;
    PalStatus query = pal.read(pal.context, "large", nullptr, 0u, &size);
    check("multi-chunk size query reports the full size",
          status == PAL_OK && query == PAL_BUFFER_TOO_SMALL
              && size == sizeof(large));

    return;
}

static void test_empty_object(PalStorage pal) {
    check("write empty object with null data -> OK",
          pal.write(pal.context, "empty", nullptr, 0u) == PAL_OK);

    uint32_t size = untouched_size;
    check("size query of empty object -> OK, size 0",
          pal.read(pal.context, "empty", nullptr, 0u, &size) == PAL_OK
              && size == 0u);

    uint8_t buffer[4] = {};
    size              = untouched_size;
    check("read empty object into a buffer -> OK, size 0",
          pal.read(pal.context, "empty", buffer, sizeof(buffer), &size)
                  == PAL_OK
              && size == 0u);

    return;
}

static void test_invalid_buffers(PalStorage pal) {
    check("buffer object written", write_sample(pal, "buffers"));

    check("read with null size -> INVALID_ARGUMENT",
          pal.read(pal.context, "buffers", nullptr, 0u, nullptr)
              == PAL_INVALID_ARGUMENT);

    uint32_t size = untouched_size;
    check("null data with capacity -> INVALID_ARGUMENT, size 0",
          pal.read(pal.context, "buffers", nullptr, 4u, &size)
                  == PAL_INVALID_ARGUMENT
              && size == 0u);

    check("write null data with size -> INVALID_ARGUMENT",
          pal.write(pal.context, "buffers", nullptr, 4u)
              == PAL_INVALID_ARGUMENT);
    check("  object preserved", read_matches_sample(pal, "buffers"));

    return;
}

static void test_keys(PalStorage pal) {
    static const char* const invalid_keys[] = {
        "",         "a.b", "../escape", "dir/key",
        "dir\\key", "a b", "\xC3\xA9",  "key\n",
    };

    uint8_t buffer[4]      = {};
    uint32_t null_key_size = untouched_size;
    bool reads_ok =
        pal.read(pal.context, nullptr, buffer, sizeof(buffer), &null_key_size)
            == PAL_INVALID_ARGUMENT
        && null_key_size == 0u;
    bool writes_ok = pal.write(pal.context, nullptr, sample, sample_size)
                     == PAL_INVALID_ARGUMENT;
    for (size_t index = 0u;
         index < sizeof(invalid_keys) / sizeof(invalid_keys[0]); ++index) {
        uint32_t size = untouched_size;
        reads_ok      = reads_ok
                        && pal.read(pal.context, invalid_keys[index], buffer,
                                    sizeof(buffer), &size)
                               == PAL_INVALID_ARGUMENT
                        && size == 0u;
        writes_ok =
            writes_ok
            && pal.write(pal.context, invalid_keys[index], sample, sample_size)
                   == PAL_INVALID_ARGUMENT;
    }
    check("null, empty or non-name keys reject reads", reads_ok);
    check("null, empty or non-name keys reject writes", writes_ok);

    check("every allowed character class -> OK",
          write_sample(pal, "AZaz09_-")
              && read_matches_sample(pal, "AZaz09_-"));

    char key[DESKTOP_STORAGE_MAX_KEY_LENGTH + 2u];
    memset(key, 'k', DESKTOP_STORAGE_MAX_KEY_LENGTH);
    key[DESKTOP_STORAGE_MAX_KEY_LENGTH] = '\0';
    check("key at the length limit -> OK",
          write_sample(pal, key) && read_matches_sample(pal, key));

    key[DESKTOP_STORAGE_MAX_KEY_LENGTH]      = 'k';
    key[DESKTOP_STORAGE_MAX_KEY_LENGTH + 1u] = '\0';
    uint32_t size                            = untouched_size;
    check("key one over the limit: read -> UNSUPPORTED, size 0",
          pal.read(pal.context, key, buffer, sizeof(buffer), &size)
                  == PAL_UNSUPPORTED
              && size == 0u);
    check("key one over the limit: write -> UNSUPPORTED",
          pal.write(pal.context, key, sample, sample_size) == PAL_UNSUPPORTED);

    /* Too long and invalid: the invalid character wins. */
    key[0] = '.';
    check("too long key, invalid char -> INVALID_ARGUMENT",
          pal.write(pal.context, key, sample, sample_size)
              == PAL_INVALID_ARGUMENT);

    return;
}

static void test_persistence(PalStorage pal, const char* root) {
    check("persisted object written", write_sample(pal, "persisted"));

    /* A fresh instance on the same root stands in for a simulator restart. */
    DesktopStorage restarted;
    PalStatus status = desktop_storage_init(&restarted, root);
    check("new instance on the same root reads the object",
          status == PAL_OK
              && read_matches_sample(desktop_storage_interface(&restarted),
                                     "persisted"));

    char with_separator[DESKTOP_STORAGE_ROOT_CAPACITY];
    int length = snprintf(with_separator, sizeof(with_separator), "%s/", root);
    DesktopStorage separated;
    status = length > 0 && (size_t)length < sizeof(with_separator)
                 ? desktop_storage_init(&separated, with_separator)
                 : PAL_UNSUPPORTED;
    check("root with trailing separator names the same objects",
          status == PAL_OK
              && read_matches_sample(desktop_storage_interface(&separated),
                                     "persisted"));

    return;
}

/* Removes what test_root_creation left behind, deepest first. */
static void remove_created_root(const char* parent, const char* nested) {
    char object[DESKTOP_STORAGE_ROOT_CAPACITY];
    if (join_path(object, nested, "created.bin")) {
        (void)SDL_RemovePath(object);
    }
    (void)SDL_RemovePath(nested);
    (void)SDL_RemovePath(parent);

    return;
}

static void test_root_creation(const char* root) {
    char parent[DESKTOP_STORAGE_ROOT_CAPACITY];
    char nested[DESKTOP_STORAGE_ROOT_CAPACITY];
    bool built = join_path(parent, root, "created_parent")
                 && join_path(nested, parent, "created_child");
    if (built) {
        remove_created_root(parent, nested);
    }

    DesktopStorage storage;
    PalStatus status = built && !path_exists(parent)
                           ? desktop_storage_init(&storage, nested)
                           : PAL_INVALID_STATE;
    PalStorage pal   = desktop_storage_interface(&storage);
    check("init creates a missing root and its parents",
          status == PAL_OK && is_directory(nested));
    check("  objects are stored in it",
          status == PAL_OK && write_sample(pal, "created")
              && read_matches_sample(pal, "created"));
    if (built) {
        remove_created_root(parent, nested);
    }

    char file_root[DESKTOP_STORAGE_ROOT_CAPACITY];
    status = join_path(file_root, root, "persisted.bin")
                 ? desktop_storage_init(&storage, file_root)
                 : PAL_INVALID_STATE;
    check("root naming a regular file -> IO_ERROR",
          status == PAL_IO_ERROR && !storage.initialized);

    return;
}

int main(int argc, char* argv[]) {
    if (argc != 2) {
        (void)fprintf(stderr, "usage: %s <directory>\n", argv[0]);
        return EXIT_FAILURE;
    }
    const char* root = argv[1];

    test_init(root);

    DesktopStorage storage;
    PalStatus status = desktop_storage_init(&storage, root);
    PalStorage pal   = desktop_storage_interface(&storage);
    check("init on the test directory -> OK", status == PAL_OK);
    check("interface exposes the storage as its context",
          pal.context == &storage && pal.read != nullptr
              && pal.write != nullptr);
    if (status != PAL_OK) {
        (void)printf("\nCannot use %s; remaining checks skipped.\n", root);
        return EXIT_FAILURE;
    }

    test_context(pal);
    test_round_trip(pal);
    test_atomic_writes(pal, root);
    test_missing_object(pal);
    test_unreadable_object(pal, root);
    test_buffer_sizes(pal);
    test_empty_object(pal);
    test_invalid_buffers(pal);
    test_keys(pal);
    test_persistence(pal, root);
    test_root_creation(root);

    if (failures > 0u) {
        (void)printf("\n%u check(s) failed.\n", failures);
        return EXIT_FAILURE;
    }

    (void)puts("\nAll checks passed.");

    return EXIT_SUCCESS;
}
