/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#include "archive_name_index.h"
#include <stdlib.h>
#include <string.h>

static int entry_compare(const void *a, const void *b)
{
    const struct kw_archive_entry *left = a, *right = b;
    int order = strcmp(left->name, right->name);
    if (order) return order;
    return (left->ordinal > right->ordinal) - (left->ordinal < right->ordinal);
}

int kw_archive_index_build(struct kw_archive_index *index, const struct kw_archive_entry *entries, size_t count)
{
    struct kw_archive_entry *copy;
    char *names, *cursor;
    size_t i, bytes = 0;
    if (!index || (count && !entries) || count > SIZE_MAX / sizeof(*copy)) return 0;
    for (i = 0; i < count; ++i) {
        size_t length;
        if (!entries[i].name) return 0;
        length = strlen(entries[i].name);
        if (length > 259 || bytes > SIZE_MAX - length - 1) return 0;
        bytes += length + 1;
    }
    copy = count ? malloc(count * sizeof(*copy)) : NULL;
    if (count && !copy) return 0;
    names = bytes ? malloc(bytes) : NULL;
    if (bytes && !names) { free(copy); return 0; }
    cursor = names;
    if (count) {
        for (i = 0; i < count; ++i) {
            size_t length = strlen(entries[i].name) + 1;
            memcpy(cursor, entries[i].name, length);
            copy[i].name = cursor;
            copy[i].ordinal = entries[i].ordinal;
            cursor += length;
        }
        qsort(copy, count, sizeof(*copy), entry_compare);
    }
    free(index->entries);
    free(index->names);
    index->entries = copy;
    index->count = count;
    index->names = names;
    return 1;
}

void kw_archive_index_destroy(struct kw_archive_index *index)
{
    if (!index) return;
    free(index->entries);
    free(index->names);
    index->entries = NULL;
    index->count = 0;
    index->names = NULL;
}

int kw_archive_index_next(const struct kw_archive_index *index, const char *name, uint32_t after, int initial, uint32_t *ordinal)
{
    size_t lo = 0, hi;
    if (!index || !name || !ordinal || strchr(name, '*') || strchr(name, '?')) return -1;
    hi = index->count;
    while (lo < hi) {
        size_t middle = lo + (hi - lo) / 2;
        const struct kw_archive_entry *entry = &index->entries[middle];
        int order = strcmp(entry->name, name);
        if (order < 0 || (!order && !initial && entry->ordinal <= after)) lo = middle + 1;
        else hi = middle;
    }
    if (lo == index->count || strcmp(index->entries[lo].name, name)) return 0;
    *ordinal = index->entries[lo].ordinal;
    return 1;
}
