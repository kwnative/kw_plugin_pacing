/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <wchar.h>
#include <string.h>
#include "archive_profile.h"
#if KW_ARCHIVE_DIAGNOSTICS_BUILD
static int enabled;
static HANDLE output = INVALID_HANDLE_VALUE;
static CRITICAL_SECTION output_lock;
static LARGE_INTEGER frequency;
static volatile LONG next_report;
static volatile LONGLONG counts[KW_AP_METRICS] __attribute__((aligned(8)));
static volatile LONGLONG ticks[KW_AP_METRICS] __attribute__((aligned(8)));
static const char *names[] = {"iterator_inclusive",
                              "iterator_stock",
                              "direct_inclusive",
                              "direct_stock",
                              "refpack_inclusive",
                              "directory_lookup",
                              "directory_build",
                              "live_index_build",
                              "cache_hit",
                              "cache_miss",
                              "cache_evict",
                              "directory_cap_fallback",
                              "memory_cap_fallback",
                              "directory_build_failed",
                              "lock_busy",
                              "directory_bytes_checked",
                              "access_validation",
                              "access_queries",
                              "access_region_hits",
                              "snapshot_compare",
                              "native_unfiltered_queries",
                              "filtered_queries",
                              "pattern_cache_build",
                              "pattern_cache_hit",
                              "native_preferred_queries"};
_Static_assert(sizeof(names) / sizeof(names[0]) == KW_AP_METRICS, "archive profile metric names differ");
#define PROFILE_DIRECTORIES 256
static struct {
    volatile LONG base, bytes, entries, calls;
} directories[PROFILE_DIRECTORIES];
static volatile LONG directory_overflow;
#define PROFILE_QUERIES 32
static struct {
    char pattern[256];
    uint64_t calls;
} queries[PROFILE_QUERIES];
static unsigned query_count;
static volatile LONG query_dropped;
static void write_line(const char *line)
{
    DWORD written;
    WriteFile(output, line, (DWORD)strlen(line), &written, NULL);
}
void kw_archive_profile_init(const struct kwf_context *ctx, unsigned requested)
{
    if (!requested || enabled || !ctx || !ctx->plugin_directory)
        return;
    DWORD error = GetLastError();
    wchar_t directory[MAX_PATH], path[MAX_PATH];
    if (swprintf(directory, MAX_PATH, L"%ls\\kw_pacing", (const wchar_t *)ctx->plugin_directory) < 0 ||
        (!CreateDirectoryW(directory, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) ||
        swprintf(path, MAX_PATH, L"%ls\\archive-profile-%lu-%lu.log", directory, (unsigned long)GetCurrentProcessId(),
                 (unsigned long)GetTickCount()) < 0 ||
        !QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0)
        goto failed;
    output = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (output == INVALID_HANDLE_VALUE)
        goto failed;
    InitializeCriticalSection(&output_lock);
    next_report = (LONG)GetTickCount();
    write_line("KWPACING_ARCHIVE_PROFILE_V1 cumulative counters; inclusive times overlap; diagnostic overhead applies\r\n");
    enabled = 1;
    ctx->host->log(ctx->owner, "archive diagnostics enabled; per-process report in plugins/kw_pacing/archive-profile-*.log");
    SetLastError(error);
    return;
failed:
    ctx->host->log(ctx->owner, "archive diagnostics unavailable: could not create report or initialize clock");
    SetLastError(error);
}
void kw_archive_profile_note(const char *text)
{
    if (!enabled || !text)
        return;
    DWORD error = GetLastError();
    EnterCriticalSection(&output_lock);
    write_line(text);
    write_line("\r\n");
    LeaveCriticalSection(&output_lock);
    SetLastError(error);
}
int kw_archive_profile_enabled(void)
{
    return enabled;
}
uint64_t kw_archive_profile_begin(void)
{
    if (!enabled)
        return 0;
    DWORD error = GetLastError();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    SetLastError(error);
    return (uint64_t)now.QuadPart;
}
void kw_archive_profile_count(enum kw_archive_metric metric, uint32_t amount)
{
    if (enabled && (unsigned)metric < KW_AP_METRICS)
        InterlockedExchangeAdd64(&counts[metric], amount);
}
void kw_archive_profile_end(enum kw_archive_metric metric, uint64_t begin)
{
    if (!begin || !enabled || (unsigned)metric >= KW_AP_METRICS)
        return;
    uint64_t end = kw_archive_profile_begin();
    InterlockedIncrement64(&counts[metric]);
    if (end >= begin)
        InterlockedExchangeAdd64(&ticks[metric], (LONGLONG)(end - begin));
}
void kw_archive_profile_directory(uintptr_t base, uint32_t bytes, uint32_t entries)
{
    if (!enabled || !base)
        return;
    LONG key = (LONG)base;
    for (unsigned i = 0; i < PROFILE_DIRECTORIES; ++i) {
        LONG observed = InterlockedCompareExchange(&directories[i].base, key, 0);
        if (observed && observed != key)
            continue;
        InterlockedExchange(&directories[i].bytes, (LONG)bytes);
        InterlockedExchange(&directories[i].entries, (LONG)entries);
        InterlockedIncrement(&directories[i].calls);
        return;
    }
    InterlockedIncrement(&directory_overflow);
}
void kw_archive_profile_query(const char *pattern)
{
    if (!enabled)
        return;
    DWORD error = GetLastError();
    if (!TryEnterCriticalSection(&output_lock)) {
        InterlockedIncrement(&query_dropped);
        SetLastError(error);
        return;
    }
    unsigned i;
    for (i = 0; i < query_count; ++i)
        if (!strcmp(queries[i].pattern, pattern))
            break;
    if (i < PROFILE_QUERIES) {
        if (i == query_count) {
            strcpy(queries[i].pattern, pattern);
            ++query_count;
        }
        ++queries[i].calls;
    } else
        InterlockedIncrement(&query_dropped);
    LeaveCriticalSection(&output_lock);
    SetLastError(error);
}
void kw_archive_profile_poll(int force)
{
    if (!enabled)
        return;
    DWORD error = GetLastError();
    LONG now = (LONG)GetTickCount(), previous = InterlockedCompareExchange(&next_report, 0, 0);
    if (!force && (LONG)((DWORD)now - (DWORD)previous) < 2000)
        goto done;
    if (!TryEnterCriticalSection(&output_lock))
        goto done;
    if (!force && InterlockedCompareExchange(&next_report, now, previous) != previous) {
        LeaveCriticalSection(&output_lock);
        goto done;
    }
    InterlockedExchange(&next_report, now);
    char line[384];
    snprintf(line, sizeof(line), "SNAPSHOT tick_ms=%lu pid=%lu directory_rows_overflow=%ld\r\n", (unsigned long)(DWORD)now,
             (unsigned long)GetCurrentProcessId(), InterlockedCompareExchange(&directory_overflow, 0, 0));
    write_line(line);
    for (unsigned i = 0; i < query_count; ++i) {
        char printable[256];
        for (unsigned j = 0; j < sizeof(printable); ++j) {
            unsigned char c = (unsigned char)queries[i].pattern[j];
            printable[j] = c && (c < 32 || c > 126) ? '?' : (char)c;
            if (!c)
                break;
        }
        snprintf(line, sizeof(line), "QUERY count=%llu pattern=%s\r\n", (unsigned long long)queries[i].calls, printable);
        write_line(line);
    }
    snprintf(line, sizeof(line), "QUERY_DROPPED count=%lu\r\n", (unsigned long)(DWORD)InterlockedCompareExchange(&query_dropped, 0, 0));
    write_line(line);
    for (unsigned i = 0; i < KW_AP_METRICS; ++i) {
        snprintf(line, sizeof(line), "METRIC %s count=%llu total_ms=%.3f\r\n", names[i],
                 (unsigned long long)InterlockedCompareExchange64(&counts[i], 0, 0),
                 (double)InterlockedCompareExchange64(&ticks[i], 0, 0) * 1000.0 / frequency.QuadPart);
        write_line(line);
    }
    for (unsigned i = 0; i < PROFILE_DIRECTORIES; ++i) {
        LONG base = InterlockedCompareExchange(&directories[i].base, 0, 0);
        if (!base)
            continue;
        snprintf(line, sizeof(line), "DIRECTORY memory_id=%08lx bytes=%lu entries=%lu observations=%lu\r\n", (unsigned long)(DWORD)base,
                 (unsigned long)(DWORD)InterlockedCompareExchange(&directories[i].bytes, 0, 0),
                 (unsigned long)(DWORD)InterlockedCompareExchange(&directories[i].entries, 0, 0),
                 (unsigned long)(DWORD)InterlockedCompareExchange(&directories[i].calls, 0, 0));
        write_line(line);
    }
    LeaveCriticalSection(&output_lock);
done:
    SetLastError(error);
}

#ifdef KW_ARCHIVE_PROFILE_TESTING
/* The fixture is single-threaded. Runtime reports intentionally stay open
 * until process exit, and no teardown work runs inside DllMain. */
void kw_archive_profile_test_close(void)
{
    enabled = 0;
    CloseHandle(output);
    output = INVALID_HANDLE_VALUE;
    DeleteCriticalSection(&output_lock);
}
#endif
#endif
