/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#ifndef KWPACING_ARCHIVE_DIRECTORY_H
#define KWPACING_ARCHIVE_DIRECTORY_H
#include "archive_name_index.h"
struct kw_archive_directory {
    struct kw_archive_index names;
    struct kw_archive_index direct_names;
    unsigned char *snapshot;
    uint32_t *records;
    uint32_t bytes, count;
};
/* The caller must zero-initialize dir and supply a readable bounded directory.
 * Rebuild is transactional. A failure leaves the previous directory untouched. */
int kw_archive_directory_build(struct kw_archive_directory *dir, const unsigned char *data, size_t available);
void kw_archive_directory_destroy(struct kw_archive_directory *dir);
/* -1: unsupported, invalid or changed (use original traversal); 0: absent;
 * 1: selected ordinal and record offset in the current validated directory. */
int kw_archive_directory_next(const struct kw_archive_directory *dir, const unsigned char *data, size_t available, const char *pattern,
                              uint32_t after, int initial, uint32_t *ordinal, uint32_t *record);
/* Prepare a copy of the engine cursor for one exact-name candidate. The caller
 * passes the current archive's 32-bit directory address; unsupported, absent or
 * changed requests leave all cursor words untouched and must use stock code. */
int kw_archive_prepare_cursor(const struct kw_archive_directory *dir, const unsigned char *data, size_t available, const char *pattern,
                              uint32_t directory_address, uint32_t cursor[4]);
/* Direct file-open lookup folds ASCII case but does not normalize separators. */
int kw_archive_directory_direct(const struct kw_archive_directory *dir, const unsigned char *data, size_t available, const char *name,
                                uint32_t *ordinal, uint32_t *record);
/* Internal query helpers over owned immutable data. A live-engine caller must
 * have validated its current directory against this snapshot in the SAME
 * callback-free phase; these helpers deliberately do not re-read engine memory.
 * Keep the checked APIs above for independent/publicly callable queries. */
int kw_archive_prepare_cursor_snapshot(const struct kw_archive_directory *dir, const char *pattern, uint32_t directory_address, uint32_t cursor[4]);
int kw_archive_directory_direct_snapshot(const struct kw_archive_directory *dir, const char *name, uint32_t *ordinal, uint32_t *record);
#endif
