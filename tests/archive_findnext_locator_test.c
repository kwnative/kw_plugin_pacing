/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#include "../src/implementation/archive_findnext_locator.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void)
{
    const unsigned char signature[] = {0x55,0x8b,0xec,0x81,0xec,0x30,0x01,0,0,0xa1,1,2,3,4,0x33,0xc5,
        0x89,0x45,0xec,0x89,0x8d,0xe0,0xfe,0xff,0xff,0x8b,0x45,0x08,0x89,0x45,0xfc,0x8b,0x45,0xfc,0x83,0x38,0};
    unsigned char data[128] = {0};
    size_t at = 99;
    assert(kw_archive_findnext_locate(data, sizeof(data), &at) == 0 && at == 99);
    memcpy(data + 5, signature, sizeof(signature));
    assert(kw_archive_findnext_locate(data, sizeof(data), &at) == 1 && at == 5);
    data[5 + 10] ^= 0xff;
    assert(kw_archive_findnext_locate(data, sizeof(data), &at) == 1 && at == 5);
    memcpy(data + 70, signature, sizeof(signature));
    assert(kw_archive_findnext_locate(data, sizeof(data), &at) == -1);
    assert(kw_archive_findnext_locate(data, 5, &at) == 0);
    assert(kw_archive_findnext_locate(NULL, 0, &at) == -1);
    {
        const unsigned char direct[] = {0x55,0x8b,0xec,0x81,0xec,0x84,0,0,0,0x89,0x4d,0xb0,0x83,
                                         0x4d,0xf8,0xff,0x83,0x65,0xfc,0,0x83,0x7d,0x1c,0,0x74,0x08};
        memset(data, 0, sizeof(data)); memcpy(data + 9, direct, sizeof(direct));
        assert(kw_archive_direct_locate(data, sizeof(data), &at) == 1 && at == 9);
        memcpy(data + 70, direct, sizeof(direct));
        assert(kw_archive_direct_locate(data, sizeof(data), &at) == -1);
    }
    {
        const unsigned char prefix[] = {0x55,0x8b,0xec,0x81,0xec,0x10,0x01,0,0,0x53,0x56,0x8b,0x75,0x08,0x33,0xdb};
        const unsigned char advance[] = {0xff,0x86,0x08,0x01,0,0};
        unsigned char live[512] = {0};
        memcpy(live + 7, prefix, sizeof(prefix)); memcpy(live + 7 + 0x38, advance, sizeof(advance));
        live[7 + 0x8c] = live[7 + 0x9c] = 0xe8;
        assert(kw_archive_live_findnext_locate(live, sizeof(live), &at) == 1 && at == 7);
        memcpy(live + 260, live + 7, 0xa1);
        assert(kw_archive_live_findnext_locate(live, sizeof(live), &at) == -1);
        live[260 + 0x38] ^= 1;
        assert(kw_archive_live_findnext_locate(live, sizeof(live), &at) == 1 && at == 7);
        live[7 + 0x8c] = 0x90;
        assert(kw_archive_live_findnext_locate(live, sizeof(live), &at) == 0);
    }
    puts("PASS unique candidate, relocation mask and ambiguous rejection");
}
