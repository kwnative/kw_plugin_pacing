/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 * Minimal PE definitions for the 32-bit Linux timing-resolver fixture. */
#ifndef KWMOD_TIMING_TEST_WINDOWS_H
#define KWMOD_TIMING_TEST_WINDOWS_H
#include <stdint.h>
#include <stddef.h>
typedef int BOOL;
typedef uint32_t DWORD;
#define TRUE 1
#define FALSE 0
#define MEM_COMMIT 0x1000u
#define MEM_RESERVE 0x2000u
#define MEM_RELEASE 0x8000u
#define PAGE_READWRITE 4u
#define IMAGE_DOS_SIGNATURE 0x5a4d
#define IMAGE_NT_SIGNATURE 0x4550
#define IMAGE_FILE_MACHINE_I386 0x14c
#define IMAGE_NT_OPTIONAL_HDR32_MAGIC 0x10b
#define IMAGE_SCN_MEM_EXECUTE 0x20000000u
#define IMAGE_SCN_MEM_READ 0x40000000u
#define IMAGE_SCN_MEM_WRITE 0x80000000u
typedef struct { uint16_t e_magic; unsigned char pad[58]; int32_t e_lfanew; } IMAGE_DOS_HEADER;
typedef struct {
    uint16_t Machine, NumberOfSections; uint32_t TimeDateStamp, PointerToSymbolTable, NumberOfSymbols;
    uint16_t SizeOfOptionalHeader, Characteristics;
} IMAGE_FILE_HEADER;
typedef struct {
    uint16_t Magic; unsigned char pad0[14]; uint32_t AddressOfEntryPoint; unsigned char pad_entry[8];
    uint32_t ImageBase; unsigned char pad1[24];
    uint32_t SizeOfImage, SizeOfHeaders; unsigned char pad2[160];
} IMAGE_OPTIONAL_HEADER32;
typedef struct { uint32_t Signature; IMAGE_FILE_HEADER FileHeader; IMAGE_OPTIONAL_HEADER32 OptionalHeader; } IMAGE_NT_HEADERS32;
typedef struct {
    unsigned char Name[8]; union { uint32_t PhysicalAddress, VirtualSize; } Misc;
    uint32_t VirtualAddress, SizeOfRawData, PointerToRawData, PointerToRelocations, PointerToLinenumbers;
    uint16_t NumberOfRelocations, NumberOfLinenumbers; uint32_t Characteristics;
} IMAGE_SECTION_HEADER;
#define IMAGE_FIRST_SECTION(nt) ((IMAGE_SECTION_HEADER *)((unsigned char *)&(nt)->OptionalHeader + (nt)->FileHeader.SizeOfOptionalHeader))
void *VirtualAlloc(void *, size_t, DWORD, DWORD);
BOOL VirtualFree(void *, size_t, DWORD);
DWORD GetLastError(void);
#endif
