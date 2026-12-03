/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/implementation/archive_profile.h"
static void KWF_CALL log_message(void *owner, const char *message)
{
    (void)owner;
    assert(message && *message);
}
extern void kw_archive_profile_test_close(void);
int main(void)
{
    wchar_t temporary[MAX_PATH], directory[MAX_PATH], subdir[MAX_PATH], pattern[MAX_PATH], path[MAX_PATH];
    assert(GetTempPathW(MAX_PATH, temporary));
    assert(swprintf(directory, MAX_PATH, L"%ls\\kw-archive-profile-test-%lu", temporary, (unsigned long)GetCurrentProcessId()) > 0);
    assert(CreateDirectoryW(directory, NULL));
    assert(swprintf(subdir, MAX_PATH, L"%ls\\kw_pacing", directory) > 0);
    assert(swprintf(pattern, MAX_PATH, L"%ls\\archive-profile-*.log", subdir) > 0);
    struct kwf_host host = {0};
    host.log = log_message;
    struct kwf_context context = {0};
    context.host = &host;
    context.plugin_directory = (const uint16_t *)directory;
    kw_archive_profile_init(&context, 0);
    assert(!kw_archive_profile_enabled() && !kw_archive_profile_begin());
    SetLastError(1234);
    kw_archive_profile_init(&context, 1);
    assert(kw_archive_profile_enabled() && GetLastError() == 1234);
    uint64_t begin = kw_archive_profile_begin();
    Sleep(2);
    SetLastError(4321);
    kw_archive_profile_end(KW_AP_DIRECTORY, begin);
    kw_archive_profile_count(KW_AP_HIT, 17);
    kw_archive_profile_directory(0x123400, 8192, 300);
    kw_archive_profile_query("ADDITIONALMAPS\\MAPMETADATA_*.MANIFEST");
    kw_archive_profile_query("ADDITIONALMAPS\\MAPMETADATA_*.MANIFEST");
    kw_archive_profile_query("line\nbreak");
    char longest[256];
    memset(longest, 'x', sizeof(longest) - 1);
    longest[sizeof(longest) - 1] = 0;
    kw_archive_profile_query(longest);
    for (unsigned i = 0; i < 40; ++i) {
        char query[32];
        snprintf(query, sizeof(query), "bounded-pattern-%u", i);
        kw_archive_profile_query(query);
    }
    kw_archive_profile_poll(1);
    assert(GetLastError() == 4321);
    WIN32_FIND_DATAW data;
    HANDLE search = FindFirstFileW(pattern, &data);
    assert(search != INVALID_HANDLE_VALUE);
    assert(swprintf(path, MAX_PATH, L"%ls\\%ls", subdir, data.cFileName) > 0);
    FindClose(search);
    HANDLE input = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    assert(input != INVALID_HANDLE_VALUE);
    char text[16384];
    DWORD bytes;
    assert(ReadFile(input, text, sizeof(text) - 1, &bytes, NULL));
    text[bytes] = 0;
    assert(strstr(text, "directory_lookup count=1") && strstr(text, "cache_hit count=17") && strstr(text, "bytes=8192 entries=300 observations=1"));
    assert(strstr(text, "QUERY count=2 pattern=ADDITIONALMAPS\\MAPMETADATA_*.MANIFEST"));
    assert(strstr(text, "pattern=line?break") && !strstr(text, "pattern=line\nbreak"));
    assert(strstr(text, longest) && strstr(text, "QUERY_DROPPED count=11"));
    CloseHandle(input);
    kw_archive_profile_test_close();
    assert(DeleteFileW(path));
    assert(RemoveDirectoryW(subdir) && RemoveDirectoryW(directory));
    puts("PASS archive diagnostic opt-in, aggregate reports, LastError preservation and process-isolated output");
    return 0;
}
