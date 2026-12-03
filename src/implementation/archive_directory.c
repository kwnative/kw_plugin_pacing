/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#include "archive_directory.h"
#include <stdlib.h>
#include <string.h>
#define KW_ARCHIVE_MAX_DIRECTORY (16u * 1024u * 1024u)
#define KW_ARCHIVE_MAX_ENTRIES 100000u
static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
void kw_archive_directory_destroy(struct kw_archive_directory *dir)
{
    if (!dir)
        return;
    kw_archive_index_destroy(&dir->names);
    kw_archive_index_destroy(&dir->direct_names);
    free(dir->snapshot);
    free(dir->records);
    memset(dir, 0, sizeof(*dir));
}
int kw_archive_directory_build(struct kw_archive_directory *dir, const unsigned char *data, size_t available)
{
    struct kw_archive_directory candidate = {0};
    struct kw_archive_entry *entries = NULL;
    uint32_t i, cursor = 16;
    int ok = 0;
    if (!dir || !data || available < 16 || (memcmp(data, "BIG4", 4) && memcmp(data, "BIGF", 4)))
        return 0;
    candidate.count = be32(data + 8);
    candidate.bytes = be32(data + 12);
    if (candidate.count > KW_ARCHIVE_MAX_ENTRIES || candidate.bytes < 16 || candidate.bytes > KW_ARCHIVE_MAX_DIRECTORY ||
        candidate.bytes > available || candidate.count > (candidate.bytes - 16) / 9)
        return 0;
    candidate.snapshot = malloc(candidate.bytes);
    candidate.records = candidate.count ? malloc((size_t)candidate.count * sizeof(*candidate.records)) : NULL;
    entries = candidate.count ? malloc((size_t)candidate.count * sizeof(*entries)) : NULL;
    if (!candidate.snapshot || (candidate.count && (!candidate.records || !entries)))
        goto done;
    memcpy(candidate.snapshot, data, candidate.bytes);
    for (i = 0; i < candidate.count; ++i) {
        char *name, *end;
        if (cursor > candidate.bytes - 9)
            goto done;
        candidate.records[i] = cursor;
        name = (char *)candidate.snapshot + cursor + 8;
        end = memchr(name, 0, candidate.bytes - cursor - 8);
        if (!end || end == name || (size_t)(end - name) > 259)
            goto done;
        cursor = (uint32_t)(end - (char *)candidate.snapshot) + 1;
        entries[i].name = name;
        entries[i].ordinal = i;
    }
    /* Direct lookup folds ASCII case but retains original separators. */
    for (i = 0; i < candidate.count; ++i) {
        char *p = (char *)entries[i].name;
        for (; *p; ++p)
            if (*p >= 'A' && *p <= 'Z')
                *p = (char)(*p + ('a' - 'A'));
    }
    if (!kw_archive_index_build(&candidate.direct_names, entries, candidate.count))
        goto done;
    memcpy(candidate.snapshot, data, candidate.bytes);
    /* Normalize a separate copy: snapshot must remain byte-identical for stale
     * detection, while the engine changes separators and trims trailing '/'. */
    for (i = 0; i < candidate.count; ++i) {
        char *name = (char *)entries[i].name, *end = name + strlen(name), *p;
        for (p = name; p < end; ++p)
            if (*p == '\\')
                *p = '/';
        while (end > name && end[-1] == '/')
            *--end = 0;
    }
    if (!kw_archive_index_build(&candidate.names, entries, candidate.count))
        goto done;
    memcpy(candidate.snapshot, data, candidate.bytes);
    kw_archive_directory_destroy(dir);
    *dir = candidate;
    memset(&candidate, 0, sizeof(candidate));
    ok = 1;
done:
    free(entries);
    kw_archive_directory_destroy(&candidate);
    return ok;
}
int kw_archive_directory_next(const struct kw_archive_directory *dir, const unsigned char *data, size_t available, const char *pattern,
                              uint32_t after, int initial, uint32_t *ordinal, uint32_t *record)
{
    int result;
    if (!dir || !data || !dir->snapshot || !record || !ordinal || available < dir->bytes || memcmp(data, dir->snapshot, dir->bytes))
        return -1;
    result = kw_archive_index_next(&dir->names, pattern, after, initial, ordinal);
    if (result == 1) {
        if (*ordinal >= dir->count)
            return -1;
        *record = dir->records[*ordinal];
    }
    return result;
}
int kw_archive_prepare_cursor(const struct kw_archive_directory *dir, const unsigned char *data, size_t available, const char *pattern,
                              uint32_t directory_address, uint32_t cursor[4])
{
    if (!dir || !data || !dir->snapshot || available < dir->bytes || memcmp(data, dir->snapshot, dir->bytes))
        return -1;
    return kw_archive_prepare_cursor_snapshot(dir, pattern, directory_address, cursor);
}
int kw_archive_prepare_cursor_snapshot(const struct kw_archive_directory *dir, const char *pattern, uint32_t directory_address, uint32_t cursor[4])
{
    uint32_t ordinal, record;
    int result;
    if (!dir || !dir->snapshot || !dir->records || !cursor || !directory_address || !pattern)
        return -1;
    result = kw_archive_index_next(&dir->names, pattern, cursor[1], cursor[1] == UINT32_MAX, &ordinal);
    if (result == 1) {
        if (ordinal >= dir->count)
            return -1;
        record = dir->records[ordinal];
    }
    if (result != 1)
        return result;
    if (directory_address > UINT32_MAX - record)
        return -1;
    cursor[1] = ordinal - 1;
    cursor[2] = directory_address + record;
    cursor[3] = ordinal;
    return 1;
}
int kw_archive_directory_direct_snapshot(const struct kw_archive_directory *dir, const char *name, uint32_t *ordinal, uint32_t *record)
{
    char folded[260];
    size_t i;
    int result;
    if (!dir || !dir->snapshot || !dir->records || !name || !ordinal || !record)
        return -1;
    for (i = 0; i < sizeof(folded) - 1 && name[i]; ++i) {
        unsigned char c = (unsigned char)name[i];
        folded[i] = (char)(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
    }
    if (name[i])
        return -1;
    folded[i] = 0;
    result = kw_archive_index_next(&dir->direct_names, folded, 0, 1, ordinal);
    if (result == 1) {
        if (*ordinal >= dir->count)
            return -1;
        *record = dir->records[*ordinal];
    }
    return result;
}
int kw_archive_directory_direct(const struct kw_archive_directory *dir, const unsigned char *data, size_t available, const char *name,
                                uint32_t *ordinal, uint32_t *record)
{
    if (!dir || !data || !dir->snapshot || available < dir->bytes || memcmp(data, dir->snapshot, dir->bytes))
        return -1;
    return kw_archive_directory_direct_snapshot(dir, name, ordinal, record);
}
