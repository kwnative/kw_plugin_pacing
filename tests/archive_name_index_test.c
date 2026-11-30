/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#include "../src/implementation/archive_name_index.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    struct kw_archive_entry entries[4096];
    struct kw_archive_index index = {0};
    char names[4096][24], query[24];
    uint32_t seed = 7;
    size_t i, q;
    for (i = 0; i < 4096; ++i) {
        seed = seed * 1664525u + 1013904223u;
        snprintf(names[i], sizeof(names[i]), "dir/name%u", seed % 173);
        entries[i].name = names[i];
        entries[i].ordinal = (uint32_t)i;
    }
    assert(kw_archive_index_build(&index, entries, 4096));
    for (q = 0; q < 200; ++q) {
        uint32_t after = 0, actual = 0;
        int initial = 1;
        snprintf(query, sizeof(query), "dir/name%zu", q);
        for (i = 0; i < 4096; ++i) if (!strcmp(query, names[i])) {
            assert(kw_archive_index_next(&index, query, after, initial, &actual) == 1);
            assert(actual == i);
            after = actual; initial = 0;
        }
        assert(kw_archive_index_next(&index, query, after, initial, &actual) == 0);
    }
    assert(kw_archive_index_next(&index, "dir/*", 0, 1, &seed) == -1);
    assert(kw_archive_index_next(&index, "dir/?", 0, 1, &seed) == -1);
    {
        struct kw_archive_entry invalid = {NULL, 0};
        struct kw_archive_entry owned = {names[0], 9};
        uint32_t actual = 0;
        char saved[24];
        strcpy(saved, names[0]);
        assert(!kw_archive_index_build(&index, &invalid, 1));
        assert(kw_archive_index_next(&index, saved, 0, 1, &actual) == 1);
        assert(kw_archive_index_build(&index, &owned, 1));
        names[0][0] = 'X';
        assert(kw_archive_index_next(&index, saved, 0, 1, &actual) == 1 && actual == 9);
    }
    kw_archive_index_destroy(&index);
    puts("PASS exact lookup, duplicate order and wildcard fallback");
    return 0;
}
