/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The importer's plain-C interface, for Swift and other non-C++ callers. */
#ifndef FIRMARIUM_IMPORTER_H
#define FIRMARIUM_IMPORTER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Result codes: 0 on success, otherwise 10 plus the error kind. */
enum {
	FIRMARIUM_IMPORT_OK = 0,
	FIRMARIUM_IMPORT_IO = 10,
	FIRMARIUM_IMPORT_TRUNCATED = 11,
	FIRMARIUM_IMPORT_BAD_MAGIC = 12,
	FIRMARIUM_IMPORT_CORRUPT = 13,
	FIRMARIUM_IMPORT_UNSUPPORTED = 14,
	FIRMARIUM_IMPORT_NO_SPACE = 15,
	FIRMARIUM_IMPORT_NOT_FOUND = 16,
	FIRMARIUM_IMPORT_CANCELLED = 17,
	FIRMARIUM_IMPORT_INTERNAL = 18,
};

/* Called with each progress line; returning nonzero cancels the import,
 * which then ends with FIRMARIUM_IMPORT_CANCELLED and leaves no bundle. */
typedef int (*firmarium_import_log)(void *context, const char *line);

/* Import FIRMWARE into the new bundle directory BUNDLE. TRANSFER_LIST may be
 * NULL; RESERVE_BYTES is the free space to leave on the volume. On failure,
 * a NUL-terminated description goes to ERROR (ERROR_SIZE bytes, may be 0).
 * On success MANIFEST (MANIFEST_SIZE bytes, may be 0) receives the path of
 * bundle.json. */
int firmarium_import(const char *firmware, const char *bundle, const char *transfer_list,
	uint64_t reserve_bytes, firmarium_import_log log, void *context, char *manifest,
	size_t manifest_size, char *error, size_t error_size);

#ifdef __cplusplus
}
#endif

#endif
