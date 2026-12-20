#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>

#include "desktop_storage.h"

/* File-backed PalStorage backend: each object is one file named after its key
 * inside the root directory. Reads use standard C I/O; SDL is used only where
 * ISO C has no equivalent: creating the root directory, syncing written data
 * to the device and atomically replacing an existing file.
 * Contract: docs/pal_contracts.md, "Storage". File layout, limits and the
 * rules the contract leaves open: docs/desktop_platform.md.
 */

static_assert(SIZE_MAX >= UINT32_MAX,
              "uint32_t byte counts must convert to size_t without loss");

static const char object_extension[] = ".bin";
/* A write is staged here and renamed over the object. Keys cannot contain
 * '.', so a staging file never collides with another key's object. */
static const char staging_extension[] = ".tmp";

static_assert(sizeof(staging_extension) == sizeof(object_extension),
              "path_capacity assumes equally long extensions");

/* Root without its terminator, one separator, the longest key, then the
 * extension; sizeof(object_extension) counts the path terminator. */
constexpr size_t path_capacity = (DESKTOP_STORAGE_ROOT_CAPACITY - 1u) + 1u
                                 + DESKTOP_STORAGE_MAX_KEY_LENGTH
                                 + sizeof(object_extension);

/* Bytes read per step while measuring an object larger than the buffer. */
constexpr size_t measure_chunk_size = 256u;

static PalStatus validate_context(const DesktopStorage* storage) {
    if (storage == nullptr) {
        return PAL_INVALID_ARGUMENT;
    }
    if (!storage->initialized) {
        return PAL_INVALID_STATE;
    }
    return PAL_OK;
}

/* Explicit ranges rather than <ctype.h>, which depends on the locale. */
static bool key_character_is_valid(char character) {
    return (character >= 'A' && character <= 'Z')
           || (character >= 'a' && character <= 'z')
           || (character >= '0' && character <= '9') || character == '_'
           || character == '-';
}

/* Scans the whole key before checking its length, so an invalid key is never
 * reported as a valid one that merely exceeds the limit. */
static PalStatus validate_key(const char* key, size_t* length) {
    if (key == nullptr || key[0] == '\0') {
        return PAL_INVALID_ARGUMENT;
    }

    size_t index = 0u;
    for (; key[index] != '\0'; ++index) {
        if (!key_character_is_valid(key[index])) {
            return PAL_INVALID_ARGUMENT;
        }
    }
    if (index > DESKTOP_STORAGE_MAX_KEY_LENGTH) {
        return PAL_UNSUPPORTED;
    }

    *length = index;
    return PAL_OK;
}

/* Root and key lengths are bounded by init and validate_key, so the path
 * always fits. Only '/' counts as a trailing separator: it is a separator on
 * every desktop host, while '\\' is a file name character on POSIX. */
static void build_path(const DesktopStorage* storage, const char* key,
                       size_t key_length,
                       const char extension[static sizeof(object_extension)],
                       char path[static path_capacity]) {
    size_t length = storage->root_length;
    memcpy(path, storage->root, length);
    if (storage->root[length - 1u] != '/') {
        path[length] = '/';
        ++length;
    }
    memcpy(path + length, key, key_length);
    length += key_length;
    memcpy(path + length, extension, sizeof(object_extension));
}

/* Copies up to capacity bytes, then measures any remainder so a short buffer
 * still learns the required size. The remainder is counted by reading rather
 * than with ftell(), whose long result is 32-bit on some hosts. */
static PalStatus read_object(FILE* file, void* data, uint32_t capacity,
                             uint32_t* object_size) {
    size_t copied = 0u;
    if (capacity > 0u) {
        copied = fread(data, 1u, capacity, file);
        if (ferror(file)) {
            return PAL_IO_ERROR;
        }
        if (copied < capacity) {
            /* End of file reached inside the buffer. */
            *object_size = (uint32_t)copied;
            return PAL_OK;
        }
    }

    uint64_t total = copied;
    unsigned char scratch[measure_chunk_size];
    size_t chunk = 0u;
    do {
        chunk = fread(scratch, 1u, sizeof(scratch), file);
        total += chunk;
        if (total > UINT32_MAX) {
            return PAL_UNSUPPORTED;
        }
    } while (chunk == sizeof(scratch));
    if (ferror(file)) {
        return PAL_IO_ERROR;
    }

    *object_size = (uint32_t)total;
    return total > copied ? PAL_BUFFER_TOO_SMALL : PAL_OK;
}

static PalStatus desktop_storage_read(void* context, const char* key,
                                      void* data, uint32_t capacity,
                                      uint32_t* size) {
    if (size == nullptr) {
        return PAL_INVALID_ARGUMENT;
    }
    /* Every failure except PAL_BUFFER_TOO_SMALL reports zero. */
    *size = 0u;

    const DesktopStorage* storage = context;
    PalStatus status              = validate_context(storage);
    if (status != PAL_OK) {
        return status;
    }
    if (data == nullptr && capacity != 0u) {
        return PAL_INVALID_ARGUMENT;
    }

    size_t key_length = 0u;
    status            = validate_key(key, &key_length);
    if (status != PAL_OK) {
        return status;
    }

    char path[path_capacity];
    build_path(storage, key, key_length, object_extension, path);

    /* ISO C does not require fopen() to set errno; POSIX and Windows do. */
    errno      = 0;
    FILE* file = fopen(path, "rb");
    if (file == nullptr) {
        return errno == ENOENT ? PAL_NOT_FOUND : PAL_IO_ERROR;
    }

    uint32_t object_size = 0u;
    status               = read_object(file, data, capacity, &object_size);
    /* Nothing is buffered for writing, so closing cannot lose read data. */
    (void)fclose(file);

    if (status == PAL_OK || status == PAL_BUFFER_TOO_SMALL) {
        *size = object_size;
    }
    return status;
}

/* Writes the complete object and syncs it to the device before it is renamed
 * into place; otherwise a crash after the rename could expose an empty file.
 * A staging file left by a failed write is removed. */
static bool write_staging_file(const char* path, const void* data,
                               uint32_t size) {
    SDL_IOStream* stream = SDL_IOFromFile(path, "wb");
    if (stream == nullptr) {
        return false;
    }

    bool written = size == 0u || SDL_WriteIO(stream, data, size) == size;
    bool synced  = written && SDL_FlushIO(stream);
    bool closed  = SDL_CloseIO(stream);
    if (!(written && synced && closed)) {
        (void)SDL_RemovePath(path);
        return false;
    }
    return true;
}

static PalStatus desktop_storage_write(void* context, const char* key,
                                       const void* data, uint32_t size) {
    const DesktopStorage* storage = context;
    PalStatus status              = validate_context(storage);
    if (status != PAL_OK) {
        return status;
    }
    if (data == nullptr && size != 0u) {
        return PAL_INVALID_ARGUMENT;
    }

    size_t key_length = 0u;
    status            = validate_key(key, &key_length);
    if (status != PAL_OK) {
        return status;
    }

    char staging_path[path_capacity];
    char object_path[path_capacity];
    build_path(storage, key, key_length, staging_extension, staging_path);
    build_path(storage, key, key_length, object_extension, object_path);

    /* The rename replaces the object in one step, so on any failure the
     * previous object, or its absence, is left as it was. */
    if (!write_staging_file(staging_path, data, size)) {
        return PAL_IO_ERROR;
    }
    if (!SDL_RenamePath(staging_path, object_path)) {
        (void)SDL_RemovePath(staging_path);
        return PAL_IO_ERROR;
    }
    return PAL_OK;
}

PalStatus desktop_storage_init(DesktopStorage* storage, const char* root) {
    if (storage == nullptr) {
        return PAL_INVALID_ARGUMENT;
    }
    storage->root_length = 0u;
    storage->initialized = false;

    if (root == nullptr || root[0] == '\0') {
        return PAL_INVALID_ARGUMENT;
    }
    /* memchr() stops at the first match, so it never reads past a shorter
     * root's terminator. */
    const char* end = memchr(root, '\0', DESKTOP_STORAGE_ROOT_CAPACITY);
    if (end == nullptr) {
        return PAL_UNSUPPORTED;
    }

    /* Succeeds when the directory already exists; fails when the path names
     * something else, such as a regular file. */
    if (!SDL_CreateDirectory(root)) {
        return PAL_IO_ERROR;
    }

    size_t length = (size_t)(end - root);
    memcpy(storage->root, root, length + 1u);
    storage->root_length = length;
    storage->initialized = true;
    return PAL_OK;
}

PalStorage desktop_storage_interface(DesktopStorage* storage) {
    return (PalStorage){.context = storage,
                        .read    = desktop_storage_read,
                        .write   = desktop_storage_write};
}
