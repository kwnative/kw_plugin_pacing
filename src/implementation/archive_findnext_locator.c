/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#include "archive_findnext_locator.h"
#include <string.h>

int kw_archive_live_findnext_locate(const uint8_t *code, size_t length, size_t *offset)
{
    static const uint8_t prefix[] = {0x55,0x8b,0xec,0x81,0xec,0x10,0x01,0,0,0x53,0x56,0x8b,0x75,0x08,0x33,0xdb};
    static const uint8_t advance[] = {0xff,0x86,0x08,0x01,0x00,0x00};
    size_t found = 0;
    unsigned count = 0;
    if (!code || !offset) return -1;
    if (length < 0xa1) return 0;
    for (size_t i = 0; i <= length - 0xa1; ++i) {
        if (code[i] != prefix[0] || memcmp(code + i, prefix, sizeof(prefix)) ||
            memcmp(code + i + 0x38, advance, sizeof(advance)) || code[i + 0x8c] != 0xe8 || code[i + 0x9c] != 0xe8) continue;
        found = i;
        if (++count > 1) return -1;
    }
    if (!count) return 0;
    *offset = found;
    return 1;
}

int kw_archive_findnext_locate(const uint8_t *code, size_t length, size_t *offset)
{
    static const uint8_t prefix[] = {0x55, 0x8b, 0xec, 0x81, 0xec, 0x30, 0x01, 0x00, 0x00, 0xa1};
    static const uint8_t suffix[] = {0x33, 0xc5, 0x89, 0x45, 0xec, 0x89, 0x8d, 0xe0, 0xfe, 0xff, 0xff, 0x8b,
                                     0x45, 0x08, 0x89, 0x45, 0xfc, 0x8b, 0x45, 0xfc, 0x83, 0x38, 0x00};
    const size_t size = sizeof(prefix) + 4 + sizeof(suffix);
    size_t i, found = 0;
    int count = 0;
    if (!code || !offset) return -1;
    if (length < size) return 0;
    for (i = 0; i <= length - size; ++i) {
        if (code[i] == prefix[0] && !memcmp(code + i, prefix, sizeof(prefix)) &&
            !memcmp(code + i + sizeof(prefix) + 4, suffix, sizeof(suffix))) {
            found = i;
            if (++count > 1) return -1;
        }
    }
    if (!count) return 0;
    *offset = found;
    return 1;
}
int kw_archive_direct_locate(const uint8_t *code, size_t length, size_t *offset)
{
    static const uint8_t pattern[] = {0x55,0x8b,0xec,0x81,0xec,0x84,0,0,0,0x89,0x4d,0xb0,0x83,
                                      0x4d,0xf8,0xff,0x83,0x65,0xfc,0,0x83,0x7d,0x1c,0,0x74,0x08};
    size_t i, found = 0; int count = 0;
    if (!code || !offset) return -1;
    if (length < sizeof(pattern)) return 0;
    for (i = 0; i <= length - sizeof(pattern); ++i)
        if (code[i] == pattern[0] && !memcmp(code + i, pattern, sizeof(pattern))) {
            found = i;
            if (++count > 1) return -1;
        }
    if (!count) return 0;
    *offset = found;
    return 1;
}
