/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <assert.h>
#include <stdio.h>
static unsigned query_calls;
static SIZE_T counted_query(const void *memory, MEMORY_BASIC_INFORMATION *info, SIZE_T length)
{
    ++query_calls;
    return VirtualQuery(memory, info, length);
}
#define VirtualQuery counted_query
#include "../src/implementation/archive_access.h"
#undef VirtualQuery
int main(void)
{
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    size_t page = system.dwPageSize;
    unsigned char *memory = VirtualAlloc(NULL, page * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(memory);
    struct kw_archive_access access = {0};
    assert(kw_archive_access_readable(&access, memory, 16));
    assert(kw_archive_access_readable(&access, memory + 16, page - 16));
    assert(kw_archive_access_readable(&access, memory + page, 16));
    assert(query_calls == 1);
    DWORD old;
    assert(VirtualProtect(memory + page, page, PAGE_NOACCESS, &old));
    kw_archive_access_reset(&access); /* Required boundary after calling foreign/engine code. */
    assert(kw_archive_access_readable(&access, memory, 16));
    assert(!kw_archive_access_readable(&access, memory, page + 1));
    assert(!kw_archive_access_readable(&access, memory + page, 1));
    assert(VirtualProtect(memory + page, page, PAGE_READWRITE | PAGE_GUARD, &old));
    kw_archive_access_reset(&access);
    assert(!kw_archive_access_readable(&access, memory + page, 1));
    assert(VirtualProtect(memory + page, page, PAGE_READWRITE, &old));
    kw_archive_access_reset(&access);
    assert(kw_archive_access_readable(&access, memory + page, page));
    unsigned before = query_calls;
    assert(!kw_archive_access_readable(&access, (void *)(UINTPTR_MAX - 2), 4));
    assert(!kw_archive_access_readable(&access, NULL, 1));
    assert(query_calls == before);
    LARGE_INTEGER frequency, begin, end;
    QueryPerformanceFrequency(&frequency);
    double elapsed[2];
    unsigned queries[2];
    for (unsigned mode = 0; mode < 2; ++mode) {
        query_calls = 0;
        QueryPerformanceCounter(&begin);
        for (unsigned i = 0; i < 10000; ++i) {
            kw_archive_access_reset(&access);
            struct kw_archive_access *scope = mode ? &access : NULL;
            assert(kw_archive_access_readable(scope, memory, 16));
            assert(kw_archive_access_readable(scope, memory, page));
            assert(kw_archive_access_readable(scope, memory + 16, 128));
        }
        QueryPerformanceCounter(&end);
        elapsed[mode] = (double)(end.QuadPart - begin.QuadPart) * 1000.0 / frequency.QuadPart;
        queries[mode] = query_calls;
    }
    assert(queries[0] == 30000 && queries[1] == 10000);
    assert(VirtualFree(memory, 0, MEM_RELEASE));
    printf(
        "PASS operation-local access checks: protection changes, guard pages, cross-region bounds and overflow; queries=%u->%u time_ms=%.3f->%.3f\n",
        queries[0], queries[1], elapsed[0], elapsed[1]);
    return 0;
}
