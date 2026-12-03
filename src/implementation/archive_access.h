/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin */
#ifndef KWPACING_ARCHIVE_ACCESS_H
#define KWPACING_ARCHIVE_ACCESS_H
#include <stdint.h>
#include <stddef.h>
#include "archive_profile.h"
/* Stack-owned evidence, scoped to one callback-free validation phase. Never
 * retain it between lookups, across native callbacks, or across lock release. */
struct kw_archive_access {
    struct {
        uintptr_t begin, end;
    } ranges[8];
    unsigned count, replace;
};
static inline void kw_archive_access_reset(struct kw_archive_access *access)
{
    access->count = access->replace = 0;
}
static inline int kw_archive_access_readable(struct kw_archive_access *access, const void *memory, size_t length)
{
    uintptr_t at = (uintptr_t)memory, end;
    uint64_t begin = kw_archive_profile_begin();
    int valid = 0;
    if (!at || length > UINTPTR_MAX - at)
        goto done;
    end = at + length;
    while (at < end) {
        uintptr_t limit = 0;
        for (unsigned i = 0; access && i < access->count; ++i) {
            if (at >= access->ranges[i].begin && at < access->ranges[i].end) {
                limit = access->ranges[i].end;
                kw_archive_profile_count(KW_AP_ACCESS_HIT, 1);
                break;
            }
        }
        if (!limit) {
            MEMORY_BASIC_INFORMATION info;
            kw_archive_profile_count(KW_AP_ACCESS_QUERY, 1);
            if (!VirtualQuery((const void *)at, &info, sizeof(info)) || info.State != MEM_COMMIT || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
                !(info.Protect &
                  (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) ||
                (uintptr_t)info.BaseAddress > at || info.RegionSize > UINTPTR_MAX - (uintptr_t)info.BaseAddress)
                goto done;
            limit = (uintptr_t)info.BaseAddress + info.RegionSize;
            if (limit <= at)
                goto done;
            if (access) {
                unsigned slot = access->count < 8 ? access->count++ : access->replace++ % 8;
                access->ranges[slot].begin = (uintptr_t)info.BaseAddress;
                access->ranges[slot].end = limit;
            }
        }
        at = limit < end ? limit : end;
    }
    valid = 1;
done:
    kw_archive_profile_end(KW_AP_ACCESS, begin);
    return valid;
}
#endif
