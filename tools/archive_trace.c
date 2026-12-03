/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <wchar.h>
#include <string.h>
static uint32_t big32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static int failed;
static unsigned files;
static void inventory(HANDLE out, const wchar_t *root, const wchar_t *relative, unsigned depth)
{
    wchar_t search[1024], directory[1024];
    if (depth > 32 || swprintf(directory, 1024, L"%ls%ls%ls", root, *relative ? L"\\" : L"", relative) < 0 ||
        swprintf(search, 1024, L"%ls\\*", directory) < 0) {
        failed = 1;
        return;
    }
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(search, &data);
    if (find == INVALID_HANDLE_VALUE) {
        failed = 1;
        return;
    }
    do {
        if (!wcscmp(data.cFileName, L".") || !wcscmp(data.cFileName, L"..") || (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            continue;
        wchar_t name[1024], path[1024];
        if (swprintf(name, 1024, L"%ls%ls%ls", relative, *relative ? L"\\" : L"", data.cFileName) < 0 ||
            swprintf(path, 1024, L"%ls\\%ls", root, name) < 0) {
            failed = 1;
            continue;
        }
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            inventory(out, root, name, depth + 1);
            continue;
        }
        const wchar_t *extension = wcsrchr(data.cFileName, L'.');
        if (!extension || _wcsicmp(extension, L".big"))
            continue;
        HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        unsigned char header[16] = {0};
        DWORD bytes = 0, error = 0;
        if (file == INVALID_HANDLE_VALUE)
            error = GetLastError();
        else {
            if (!ReadFile(file, header, sizeof(header), &bytes, NULL))
                error = GetLastError();
            CloseHandle(file);
        }
        int valid = bytes == 16 && (!memcmp(header, "BIG4", 4) || !memcmp(header, "BIGF", 4));
        static char utf8[131072], line[131300];
        if (!WideCharToMultiByte(CP_UTF8, 0, name, -1, utf8, sizeof(utf8), NULL, NULL)) {
            failed = 1;
            continue;
        }
        for (char *p = utf8; *p; ++p)
            if (*p == '\t' || *p == '\r' || *p == '\n')
                *p = ' ';
        snprintf(line, sizeof(line), "%s\t%llu\t%llu\t%u\t%lu\t%lu\t%lu\r\n", utf8,
                 (unsigned long long)((uint64_t)data.nFileSizeHigh << 32 | data.nFileSizeLow),
                 (unsigned long long)((uint64_t)data.ftLastWriteTime.dwHighDateTime << 32 | data.ftLastWriteTime.dwLowDateTime), valid,
                 (unsigned long)(valid ? big32(header + 8) : 0), (unsigned long)(valid ? big32(header + 12) : 0), (unsigned long)error);
        DWORD written;
        if (!WriteFile(out, line, (DWORD)strlen(line), &written, NULL) || written != strlen(line))
            failed = 1;
        ++files;
    } while (FindNextFileW(find, &data));
    if (GetLastError() != ERROR_NO_MORE_FILES)
        failed = 1;
    FindClose(find);
}
int wmain(int argc, wchar_t **argv)
{
    if (argc == 4 && !wcscmp(argv[1], L"inventory")) {
        HANDLE out = CreateFileW(argv[3], GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (out == INVALID_HANDLE_VALUE)
            return 1;
        const char header[] = "relative_path\tfile_bytes\tmtime_filetime\tvalid_big_header\tentries\tdirectory_bytes\tread_error\r\n";
        DWORD written;
        WriteFile(out, header, sizeof(header) - 1, &written, NULL);
        inventory(out, argv[2], L"", 0);
        CloseHandle(out);
        printf("BIG inventory: files=%u partial=%u (headers only; payloads were not read)\n", files, failed);
        return failed ? 1 : 0;
    }
    if (argc != 3 || (wcscmp(argv[1], L"indexed") && wcscmp(argv[1], L"indexed-unprofiled") && wcscmp(argv[1], L"stock") &&
                      wcscmp(argv[1], L"restore"))) {
        fputs("Usage: kw_archive_trace indexed|indexed-unprofiled|stock|restore ENGINE_DIRECTORY\n       kw_archive_trace inventory GAME_DIRECTORY OUTPUT.tsv\n",
              stderr);
        return 2;
    }
    wchar_t config[MAX_PATH], backup[MAX_PATH], engine[MAX_PATH];
    if (swprintf(engine, MAX_PATH, L"%ls\\cnc3ep1.dat", argv[2]) < 0 || GetFileAttributesW(engine) == INVALID_FILE_ATTRIBUTES ||
        swprintf(config, MAX_PATH, L"%ls\\plugins\\kw_pacing.ini", argv[2]) < 0 ||
        swprintf(backup, MAX_PATH, L"%ls.archive-trace-backup", config) < 0)
        return 1;
    if (!wcscmp(argv[1], L"restore")) {
        if (!CopyFileW(backup, config, FALSE)) {
            fprintf(stderr, "Config restore failed: %lu\n", (unsigned long)GetLastError());
            return 1;
        }
        if (!DeleteFileW(backup))
            return 1;
        puts("Original pacing configuration restored.");
        return 0;
    }
    if (!CopyFileW(config, backup, TRUE) && GetLastError() != ERROR_FILE_EXISTS) {
        fprintf(stderr, "Config backup failed: %lu\n", (unsigned long)GetLastError());
        return 1;
    }
    unsigned requested_index = wcscmp(argv[1], L"stock") ? 1u : 0u;
    unsigned requested_diagnostics = wcscmp(argv[1], L"indexed-unprofiled") ? 1u : 0u;
    if (!WritePrivateProfileStringW(L"pacing.rendered", L"archive_diagnostics", requested_diagnostics ? L"1" : L"0", config) ||
        !WritePrivateProfileStringW(L"pacing.rendered", L"archive_index_shadow", L"0", config) ||
        !WritePrivateProfileStringW(L"pacing.rendered", L"archive_index", requested_index ? L"1" : L"0", config))
        return 1;
    if (GetPrivateProfileIntW(L"pacing.rendered", L"archive_diagnostics", 2, config) != requested_diagnostics ||
        GetPrivateProfileIntW(L"pacing.rendered", L"archive_index_shadow", 1, config) != 0 ||
        GetPrivateProfileIntW(L"pacing.rendered", L"archive_index", 2, config) != requested_index) {
        fputs("ERROR: archive settings read-back failed; do not use this run as a comparison.\n", stderr);
        return 1;
    }
    printf("VERIFIED archive_index=%u archive_diagnostics=%u archive_index_shadow=0\n", requested_index, requested_diagnostics);
    puts("Archive options configured; existing RefPack and other pacing settings preserved. Restart the game.");
    return 0;
}
