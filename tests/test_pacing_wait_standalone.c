/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 * Anonymous mapped-image fixture; no engine instructions are executed. */
#include <kwengine/timing/game_layout.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef KWMOD_HOST_FIXTURE
#include <sys/mman.h>
static size_t allocation_size;
void *VirtualAlloc(void *address, size_t size, DWORD flags, DWORD protection)
{
    (void)address; (void)flags; (void)protection;
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return NULL;
    allocation_size = size;
    return p;
}
BOOL VirtualFree(void *address, size_t size, DWORD flags)
{ (void)size; (void)flags; return munmap(address, allocation_size) == 0; }
DWORD GetLastError(void) { return 0; }
u32 load_u32(const void *p) { u32 value; memcpy(&value, p, sizeof(value)); return value; }
#endif

static int test(const char *path)
{
    FILE *file = fopen(path, "rb");
    unsigned char *raw, *image;
    size_t length;
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS32 *nt;
    IMAGE_SECTION_HEADER *section;
    GamePacingWait wait, check;
    if (!file || fseek(file, 0, SEEK_END)) return 0;
    length = (size_t)ftell(file); rewind(file);
    raw = malloc(length);
    if (!raw || fread(raw, 1, length, file) != length) return 0;
    fclose(file);
    dos = (IMAGE_DOS_HEADER *)raw;
    if (length < sizeof(*dos) || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        (size_t)dos->e_lfanew + sizeof(*nt) > length) return 0;
    nt = (IMAGE_NT_HEADERS32 *)(raw + dos->e_lfanew);
    image = VirtualAlloc(NULL, nt->OptionalHeader.SizeOfImage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!image || nt->OptionalHeader.SizeOfHeaders > length) {
        fprintf(stderr, "fixture mapping failed: %lu\n", (unsigned long)GetLastError()); return 0;
    }
    memcpy(image, raw, nt->OptionalHeader.SizeOfHeaders);
    section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (section[i].PointerToRawData > length || section[i].SizeOfRawData > length - section[i].PointerToRawData ||
            section[i].VirtualAddress > nt->OptionalHeader.SizeOfImage ||
            section[i].SizeOfRawData > nt->OptionalHeader.SizeOfImage - section[i].VirtualAddress) return 0;
        memcpy(image + section[i].VirtualAddress, raw + section[i].PointerToRawData, section[i].SizeOfRawData);
    }
    /* Relocate the wait loop's absolute operands in this non-executing copy. */
    {
        unsigned matches = 0;
        for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
            if (!(section[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
            for (uint32_t j = 0; j + 31 <= section[i].SizeOfRawData; ++j) {
                unsigned char *p = image + section[i].VirtualAddress + j;
                if (p[0] != 0x6a || p[1] || p[2] != 0xff || p[3] != 0x15 || p[8] != 0xe8 ||
                    p[13] != 0x8b || p[14] != 0xd8 || p[15] != 0x2b || p[16] != 0x05 ||
                    p[21] != 0x3b || p[22] != 0xc7 || p[23] != 0x72 || p[24] != 0xe7 || p[25] != 0x89 || p[26] != 0x1d) continue;
                const unsigned offsets[] = {4, 17, 27};
                for (unsigned k = 0; k < 3; ++k) {
                    uint32_t absolute;
                    memcpy(&absolute, p + offsets[k], 4);
                    if (absolute < nt->OptionalHeader.ImageBase || absolute - nt->OptionalHeader.ImageBase >= nt->OptionalHeader.SizeOfImage) return 0;
                    absolute = (uint32_t)(uintptr_t)image + (absolute - nt->OptionalHeader.ImageBase);
                    memcpy(p + offsets[k], &absolute, 4);
                }
                ++matches;
            }
        }
        if (matches != 1) return 0;
    }
    if (!resolve_game_pacing_wait_standalone(image, nt->OptionalHeader.SizeOfImage, &wait)) {
        fprintf(stderr, "standalone wait was not resolved: %s\n", path); return 0;
    }
    /* Unrelated code may have been modified by another plugin. */
    image[0x1000] ^= 1;
    if (!resolve_game_pacing_wait_standalone(image, nt->OptionalHeader.SizeOfImage, &check) ||
        memcmp(&wait, &check, sizeof(wait))) return 0;
    image[wait.instruction] ^= 1;
    if (resolve_game_pacing_wait_standalone(image, nt->OptionalHeader.SizeOfImage, &check)) return 0;
    image[wait.instruction] ^= 1;
    image[wait.loop + 27] ^= 1;
    if (resolve_game_pacing_wait_standalone(image, nt->OptionalHeader.SizeOfImage, &check)) return 0;
    image[wait.loop + 27] ^= 1;
    {
        unsigned char saved[31];
        memcpy(saved, image + 0x1100, sizeof(saved));
        memcpy(image + 0x1100, image + wait.loop, sizeof(saved));
        if (resolve_game_pacing_wait_standalone(image, nt->OptionalHeader.SizeOfImage, &check)) return 0;
        memcpy(image + 0x1100, saved, sizeof(saved));
    }
    if (resolve_game_pacing_wait_standalone(image, 64, &check)) return 0;
    printf("PASS standalone wait: %s loop=%08lx instruction=%08lx\n", path, (unsigned long)wait.loop, (unsigned long)wait.instruction);
    VirtualFree(image, 0, MEM_RELEASE); free(raw);
    return 1;
}
int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    for (int i = 1; i < argc; ++i) if (!test(argv[i])) return 1;
    return 0;
}
