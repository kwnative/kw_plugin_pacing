/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#include "../src/implementation/archive_directory.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static void set32(unsigned char *p, uint32_t n) { p[0] = n >> 24; p[1] = n >> 16; p[2] = n >> 8; p[3] = n; }
int main(void)
{
    unsigned char data[128] = {0};
    struct kw_archive_directory dir = {0};
    uint32_t ordinal = 99, record = 99, cursor = 16;
    const char *names[] = {"dir\\same", "other", "dir/same", "trailing/"};
    unsigned i;
    memcpy(data, "BIG4", 4); set32(data + 8, 4);
    for (i = 0; i < 4; ++i) {
        size_t size = strlen(names[i]) + 1;
        memcpy(data + cursor + 8, names[i], size); cursor += (uint32_t)size + 8;
    }
    set32(data + 12, cursor);
    assert(kw_archive_directory_build(&dir, data, cursor));
    assert(kw_archive_directory_next(&dir, data, cursor, "dir/same", 0, 1, &ordinal, &record) == 1 && ordinal == 0 && record == 16);
    assert(kw_archive_directory_next(&dir, data, cursor, "dir/same", 0, 0, &ordinal, &record) == 1 && ordinal == 2);
    assert(kw_archive_directory_next(&dir, data, cursor, "trailing", 0, 1, &ordinal, &record) == 1 && ordinal == 3);
    assert(kw_archive_directory_direct(&dir, data, cursor, "DIR\\SAME", &ordinal, &record) == 1 && ordinal == 0);
    assert(kw_archive_directory_direct(&dir, data, cursor, "dir/same", &ordinal, &record) == 1 && ordinal == 2);
    assert(kw_archive_directory_direct(&dir, data, cursor, "TRAILING", &ordinal, &record) == 0);
    assert(kw_archive_directory_direct(&dir, data, cursor, "TRAILING/", &ordinal, &record) == 1 && ordinal == 3);
    assert(kw_archive_directory_next(&dir, data, cursor, "dir/*", 0, 1, &ordinal, &record) == -1);
    {
        uint32_t words[4] = {17, UINT32_MAX, 0, 0}, saved[4];
        assert(kw_archive_prepare_cursor(&dir, data, cursor, "dir/same", 0x1000, words) == 1);
        assert(words[0] == 17 && words[1] == UINT32_MAX && words[2] == 0x1010 && words[3] == 0);
        words[1] = 0;
        assert(kw_archive_prepare_cursor(&dir, data, cursor, "dir/same", 0x1000, words) == 1 && words[1] == 1 && words[3] == 2);
        memcpy(saved, words, sizeof(words));
        assert(kw_archive_prepare_cursor(&dir, data, cursor, "missing", 0x1000, words) == 0 && !memcmp(words, saved, sizeof(words)));
        assert(kw_archive_prepare_cursor(&dir, data, cursor, "dir/*", 0x1000, words) == -1 && !memcmp(words, saved, sizeof(words)));
        words[1] = UINT32_MAX; memcpy(saved, words, sizeof(words));
        assert(kw_archive_prepare_cursor(&dir, data, cursor, "other", UINT32_MAX, words) == -1 && !memcmp(words, saved, sizeof(words)));
    }
    assert(kw_archive_directory_next(&dir, data, cursor - 1, "other", 0, 1, &ordinal, &record) == -1);
    data[20] ^= 1;
    assert(kw_archive_directory_next(&dir, data, cursor, "other", 0, 1, &ordinal, &record) == -1);
    ordinal = 91; record = 92;
    assert(kw_archive_directory_direct(&dir, data, cursor, "other", &ordinal, &record) == -1);
    assert(ordinal == 91 && record == 92);
    {
        uint32_t words[4] = {17, UINT32_MAX, 0, 0}, saved[4];
        memcpy(saved, words, sizeof(words));
        assert(kw_archive_prepare_cursor(&dir, data, cursor, "other", 0x1000, words) == -1);
        assert(!memcmp(words, saved, sizeof(words)));
    }
    data[20] ^= 1;
    set32(data + 8, 999999);
    assert(!kw_archive_directory_build(&dir, data, cursor));
    set32(data + 8, 4);
    assert(kw_archive_directory_next(&dir, data, cursor, "other", 0, 1, &ordinal, &record) == 1 && ordinal == 1);
    {
        unsigned char fuzz[512];
        uint32_t seed = 0x37e2ab91u, round, j;
        for (round = 0; round < 10000; ++round) {
            size_t available;
            const unsigned char *previous_snapshot = dir.snapshot;
            uint32_t previous_bytes = dir.bytes, previous_count = dir.count;
            for (j = 0; j < sizeof(fuzz); ++j) {
                seed = seed * 1664525u + 1013904223u;
                fuzz[j] = (unsigned char)(seed >> 24);
            }
            memcpy(fuzz, (round & 1) ? "BIG4" : "BIGF", 4);
            seed = seed * 1664525u + 1013904223u;
            available = seed % sizeof(fuzz);
            set32(fuzz + 8, round % 70);
            set32(fuzz + 12, (round * 73u) % (sizeof(fuzz) + 16u));
            if (!kw_archive_directory_build(&dir, fuzz, available)) {
                /* Failed rebuilds must preserve the last successfully built index. */
                assert(dir.snapshot == previous_snapshot && dir.bytes == previous_bytes && dir.count == previous_count);
            } else {
                assert(dir.bytes <= available && !memcmp(dir.snapshot, fuzz, dir.bytes));
            }
        }
    }
    kw_archive_directory_destroy(&dir);
    puts("PASS BIG directory normalization, duplicates, mutation and failed-rebuild fallback");
}
