#ifndef UNWIRED_PLATFORM_DESKTOP_STORAGE_H
#define UNWIRED_PLATFORM_DESKTOP_STORAGE_H

#include <stddef.h>
#include <stdint.h>

#include "pal/storage.h"

/* Storage limits are implementation choices, so they live here and not in
 * pal/storage.h. Rationale: docs/desktop_platform.md. */

/* Bytes reserved for the root directory path, including the terminator. */
constexpr uint32_t DESKTOP_STORAGE_ROOT_CAPACITY = 512;
/* Longest accepted key, excluding the terminator. Longer valid keys are
 * rejected with PAL_UNSUPPORTED. */
constexpr uint32_t DESKTOP_STORAGE_MAX_KEY_LENGTH = 64;

/* Platform-owned state; App and UI see only the PalStorage table. */
typedef struct {
    size_t root_length;
    char root[DESKTOP_STORAGE_ROOT_CAPACITY];
    bool initialized;
} DesktopStorage;

/* Binds storage to the root directory, creating it and any missing parents;
 * one file is kept per object. root is copied, so it is borrowed only for the
 * call. Returns PAL_INVALID_ARGUMENT for a null storage or a null or empty
 * root, PAL_UNSUPPORTED for a root that does not fit
 * DESKTOP_STORAGE_ROOT_CAPACITY and PAL_IO_ERROR when the directory cannot be
 * created. On failure storage stays uninitialized. Required before the
 * storage table is used. */
PalStatus desktop_storage_init(DesktopStorage* storage, const char* root);

/* The returned context points at *storage, which must outlive App/UI use.
 * Pal holds a pointer to the table, so the platform keeps the returned value
 * in storage that also outlives App/UI use. */
PalStorage desktop_storage_interface(DesktopStorage* storage);

#endif
