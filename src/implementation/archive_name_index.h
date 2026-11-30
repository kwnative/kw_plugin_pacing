/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#ifndef KWPACING_ARCHIVE_NAME_INDEX_H
#define KWPACING_ARCHIVE_NAME_INDEX_H
#include <stddef.h>
#include <stdint.h>

/* Internal prototype. Names must already use exact engine normalization.
 * An initialized index owns immutable copies until destroy or successful rebuild.
 * Ordinals are the archive's native entry order. */
struct kw_archive_entry { const char *name; uint32_t ordinal; };
struct kw_archive_index { struct kw_archive_entry *entries; size_t count; char *names; };
int kw_archive_index_build(struct kw_archive_index *index, const struct kw_archive_entry *entries, size_t count);
void kw_archive_index_destroy(struct kw_archive_index *index);
/* Returns 1 for a match, 0 for no match, -1 for unsupported patterns. */
int kw_archive_index_next(const struct kw_archive_index *index, const char *name, uint32_t after, int initial, uint32_t *ordinal);
#endif
