/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "archive_shadow.h"
#include "refpack_decode.h"
#include "refpack_hook.h"
#include "archive_profile.h"

typedef int (__attribute__((thiscall)) *refpack_fn)(void *);
static const struct kwf_context *host;
static uintptr_t site;
static unsigned char original[9];
static refpack_fn stock;
static volatile LONG accelerated;
static volatile LONG stream_accelerated;
static volatile LONG literal_accelerated;
static volatile LONG flush_accelerated;
static volatile LONG command_accelerated;
static volatile LONG scratch_busy;
static unsigned char *whole_scratch;
static size_t whole_scratch_capacity;
static volatile LONG compared, mismatches;
static volatile LONGLONG candidate_ticks __attribute__((aligned(8))), stock_ticks __attribute__((aligned(8)));
static unsigned hook_mode;
static volatile LONG profile_calls[32];
static volatile LONGLONG profile_ticks[32] __attribute__((aligned(8)));
#ifdef KW_REFPACK_PROFILE_BUILD
static int diagnostic_timing;
#else
#define diagnostic_timing 0
#endif
static volatile LONG timed_calls;
static volatile LONGLONG timed_ticks __attribute__((aligned(8)));
static volatile LONG timed_state_calls[32];
static volatile LONGLONG timed_state_ticks[32] __attribute__((aligned(8)));
static volatile LONG timed_scratch_hits, timed_scratch_misses;
static volatile LONGLONG timed_scratch_ticks __attribute__((aligned(8)));
static volatile LONG timed_heap_growths;
static volatile LONGLONG timed_heap_ticks __attribute__((aligned(8)));
static volatile LONG timed_access_calls;
static volatile LONGLONG timed_access_ticks __attribute__((aligned(8)));
static volatile LONG timed_copy_samples;

static int accessible(const void *pointer, size_t length, int writable)
{
    uintptr_t at = (uintptr_t)pointer, end = at + length;
    MEMORY_BASIC_INFORMATION info;
    LARGE_INTEGER before, after;
    int valid = 0;
    if (diagnostic_timing) QueryPerformanceCounter(&before);
    if (!pointer || end < at) goto done;
    while (at < end) {
        DWORD protection;
        uintptr_t next;
        if (!VirtualQuery((void *)at, &info, sizeof(info)) || info.State != MEM_COMMIT ||
            (info.Protect & (PAGE_GUARD | PAGE_NOACCESS))) goto done;
        protection = info.Protect & 0xff;
        if (writable ? (protection != PAGE_READWRITE && protection != PAGE_WRITECOPY &&
                        protection != PAGE_EXECUTE_READWRITE && protection != PAGE_EXECUTE_WRITECOPY)
                     : (protection != PAGE_READONLY && protection != PAGE_READWRITE && protection != PAGE_WRITECOPY &&
                        protection != PAGE_EXECUTE_READ && protection != PAGE_EXECUTE_READWRITE && protection != PAGE_EXECUTE_WRITECOPY))
            goto done;
        next = (uintptr_t)info.BaseAddress + info.RegionSize;
        if (next <= at) goto done;
        at = next;
    }
    valid = 1;
done:
    if (diagnostic_timing) {
        QueryPerformanceCounter(&after);
        InterlockedIncrement(&timed_access_calls);
        InterlockedExchangeAdd64(&timed_access_ticks, after.QuadPart - before.QuadPart);
    }
    return valid;
}

static int overlaps(const void *a, size_t a_size, const void *b, size_t b_size)
{
    uintptr_t aa = (uintptr_t)a, bb = (uintptr_t)b;
    if (!a_size || !b_size) return 0;
    if (a_size > UINTPTR_MAX - aa || b_size > UINTPTR_MAX - bb) return 1;
    return aa < bb + b_size && bb < aa + a_size;
}

static int profile_stock(void *self, uint32_t *state)
{
    unsigned entry = state[14];
    LARGE_INTEGER before, after, frequency;
    LONG count;
    int result;
    if (hook_mode != 2 || entry >= 32) return stock(self);
    QueryPerformanceCounter(&before);
    result = stock(self);
    QueryPerformanceCounter(&after);
    InterlockedExchangeAdd64(&profile_ticks[entry], after.QuadPart - before.QuadPart);
    count = InterlockedIncrement(&profile_calls[entry]);
    if (!(count & (count - 1))) {
        char message[160];
        QueryPerformanceFrequency(&frequency);
        snprintf(message, sizeof(message), "RefPack stock entry_state=%u calls=%ld stock_ms=%.3f", entry, count,
                 frequency.QuadPart ? (double)InterlockedCompareExchange64(&profile_ticks[entry], 0, 0) * 1000.0 / frequency.QuadPart : 0.0);
        host->host->log(host->owner, message);
    }
    return result;
}

static void try_fused_commands(uint32_t *state, int validated_tail)
{
    unsigned char *ring = (unsigned char *)(uintptr_t)state[21];
    unsigned char *output = (unsigned char *)(uintptr_t)state[13];
    const unsigned char *input = (const unsigned char *)(uintptr_t)state[12];
    if (state[14] != 2 || !state[5] || (state[26] != 65536 && state[26] != 131072) ||
        state[5] > 32u * 1024u * 1024u || state[6] > 32u * 1024u * 1024u ||
        (!validated_tail && (!accessible(input, state[5], 0) || !accessible(ring, state[26], 1) || !accessible(output, state[6], 1)))) return;
    if (kw_refpack_try_stream_commands(state, input, state[5], ring, state[26], output, state[6]) &&
        InterlockedCompareExchange(&command_accelerated, 1, 0) == 0)
        host->host->log(host->owner, "RefPack fused-command candidate received first supported call");
}

static int refpack_run(void *self)
{
    uint32_t *state = self;
    const unsigned char *input;
    unsigned char *output;
    if (!accessible(state, 28 * sizeof(*state), 1)) return stock(self);
    if (hook_mode == 1 && state[14] >= 3 && state[14] <= 10 && state[5] <= 32u * 1024u * 1024u) {
        const unsigned char *stream_input = (const unsigned char *)(uintptr_t)state[12];
        int recognized = 0;
        if (state[14] == 3) recognized = kw_refpack_try_stream_classify(state);
        if (state[14] == 4 && state[5] && accessible(stream_input, state[5], 0))
            recognized |= kw_refpack_try_stream_header(state, stream_input, state[5]);
        if (state[14] >= 5 && state[14] <= 7) recognized |= kw_refpack_try_stream_parsed_header(state);
        if (state[14] >= 8 && state[14] <= 10) recognized = 1;
        if (recognized) {
            unsigned char *ring = (unsigned char *)(uintptr_t)state[21];
            unsigned char *stream_output = (unsigned char *)(uintptr_t)state[13];
            stream_input = (const unsigned char *)(uintptr_t)state[12];
            if ((state[26] == 65536 || state[26] == 131072) && state[6] <= 32u * 1024u * 1024u &&
                accessible(ring, state[26], 1) && accessible(stream_output, state[6], 1) &&
                (!state[5] || accessible(stream_input, state[5], 0))) {
                if (state[14] == 11 && state[5])
                    (void)kw_refpack_try_stream_literals(state, stream_input, state[5], ring, state[26], stream_output, state[6]);
                if (state[14] >= 8 && state[14] <= 10)
                    (void)kw_refpack_try_stream_pending_copy(state, ring, state[26],
                                                            (unsigned char *)(uintptr_t)state[13], state[6]);
                try_fused_commands(state, 1);
            }
            return stock(self);
        }
    }
    if (hook_mode == 1 && state[14] == 2 && state[5] && (state[26] == 65536 || state[26] == 131072)) {
        try_fused_commands(state, 0);
        return stock(self);
    }
    if (hook_mode == 1 && state[14] == 14 && state[6] && (state[26] == 65536 || state[26] == 131072)) {
        unsigned char *ring = (unsigned char *)(uintptr_t)state[21];
        unsigned char *stream_output = (unsigned char *)(uintptr_t)state[13];
        int result;
        if (state[6] <= 32u * 1024u * 1024u && accessible(ring, state[26], 0) &&
            accessible(stream_output, state[6], 1) &&
            kw_refpack_try_stream_flush(state, ring, state[26], stream_output, state[6], &result)) {
            if (InterlockedCompareExchange(&flush_accelerated, 1, 0) == 0)
                host->host->log(host->owner, "RefPack streaming-flush candidate received first supported call");
            return result;
        }
    }
    if (hook_mode == 1 && state[14] == 11 && state[5] && state[6] && (state[26] == 65536 || state[26] == 131072)) {
        unsigned char *ring = (unsigned char *)(uintptr_t)state[21];
        unsigned char *stream_output = (unsigned char *)(uintptr_t)state[13];
        const unsigned char *stream_input = (const unsigned char *)(uintptr_t)state[12];
        if (state[5] <= 32u * 1024u * 1024u && state[6] <= 32u * 1024u * 1024u &&
            accessible(ring, state[26], 1) && accessible(stream_output, state[6], 1) && accessible(stream_input, state[5], 0) &&
            kw_refpack_try_stream_literals(state, stream_input, state[5], ring, state[26], stream_output, state[6])) {
            if (InterlockedCompareExchange(&literal_accelerated, 1, 0) == 0)
                host->host->log(host->owner, "RefPack streaming-literal candidate received first supported call");
            if (state[14] >= 8 && state[14] <= 10)
                (void)kw_refpack_try_stream_pending_copy(state, ring, state[26],
                                                        (unsigned char *)(uintptr_t)state[13], state[6]);
            try_fused_commands(state, 1);
            return stock(self);
        }
    }
    if (hook_mode == 1 && state[14] == 12 && state[6] && (state[26] == 65536 || state[26] == 131072)) {
        unsigned char *ring = (unsigned char *)(uintptr_t)state[21];
        unsigned char *stream_output = (unsigned char *)(uintptr_t)state[13];
        const unsigned char *stream_input = (const unsigned char *)(uintptr_t)state[12];
        if (state[6] <= 32u * 1024u * 1024u && state[5] <= 32u * 1024u * 1024u &&
            accessible(ring, state[26], 1) && accessible(stream_output, state[6], 1) &&
            (!state[5] || (accessible(stream_input, state[5], 0) &&
             !overlaps(stream_input, state[5], ring, state[26]) && !overlaps(stream_input, state[5], stream_output, state[6]))) &&
            kw_refpack_try_stream_copy(state, ring, state[26], stream_output, state[6])) {
            if (InterlockedCompareExchange(&stream_accelerated, 1, 0) == 0)
                host->host->log(host->owner, "RefPack streaming-copy candidate received first supported call");
            try_fused_commands(state, 1);
            return stock(self);
        }
    }
    input = (const unsigned char *)(uintptr_t)state[10];
    output = (unsigned char *)(uintptr_t)state[11];
    /* The engine owns these buffers for the duration of this synchronous call.
     * Keep unfamiliar layouts and oversized regions on the stock path. */
    if (state[5] < 6 || state[5] > 32u * 1024u * 1024u || !state[6] || state[6] > 32u * 1024u * 1024u ||
        !accessible(input, state[5], 0) || !accessible(output, state[6], 1)) return profile_stock(self, state);
    if (hook_mode == 2) {
        uint32_t candidate[28], actual[28], capacity = state[6];
        unsigned char *scratch = HeapAlloc(GetProcessHeap(), 0, capacity);
        unsigned char *workspace = NULL;
        size_t expected = input[0] == 0x10 && input[1] == 0xfb ?
            ((size_t)input[2] << 16) | ((size_t)input[3] << 8) | input[4] : 0;
        LARGE_INTEGER before, after, frequency;
        int result;
        if (!scratch) return profile_stock(self, state);
        memcpy(candidate, state, sizeof(candidate));
        memcpy(scratch, output, capacity);
        candidate[11] = candidate[13] = (uint32_t)(uintptr_t)scratch;
        if (expected && expected <= 4u * 1024u * 1024u && expected <= capacity)
            workspace = HeapAlloc(GetProcessHeap(), 0, expected);
        QueryPerformanceCounter(&before);
        int supported = workspace ? kw_refpack_try_whole_scratch(candidate, input, state[5], scratch, capacity, workspace, expected) :
                                    kw_refpack_try_whole(candidate, input, state[5], scratch, capacity);
        QueryPerformanceCounter(&after);
        if (workspace) HeapFree(GetProcessHeap(), 0, workspace);
        if (!supported) {
            HeapFree(GetProcessHeap(), 0, scratch);
            return profile_stock(self, state);
        }
        InterlockedExchangeAdd64(&candidate_ticks, after.QuadPart - before.QuadPart);
        QueryPerformanceCounter(&before);
        result = stock(self);
        QueryPerformanceCounter(&after);
        InterlockedExchangeAdd64(&stock_ticks, after.QuadPart - before.QuadPart);
        memcpy(actual, state, sizeof(actual));
        candidate[11] = (uint32_t)(uintptr_t)output;
        candidate[13] = (uint32_t)(uintptr_t)output + (candidate[13] - (uint32_t)(uintptr_t)scratch);
        if (result != 1 || memcmp(candidate, actual, sizeof(actual)) || memcmp(scratch, output, capacity))
            InterlockedIncrement(&mismatches);
        LONG count = InterlockedIncrement(&compared);
        if (!(count & (count - 1)) || mismatches) {
            char message[192];
            QueryPerformanceFrequency(&frequency);
            snprintf(message, sizeof(message), "RefPack shadow comparisons=%ld mismatches=%ld candidate_ms=%.3f stock_ms=%.3f",
                     count, mismatches,
                     frequency.QuadPart ? (double)InterlockedCompareExchange64(&candidate_ticks, 0, 0) * 1000.0 / frequency.QuadPart : 0.0,
                     frequency.QuadPart ? (double)InterlockedCompareExchange64(&stock_ticks, 0, 0) * 1000.0 / frequency.QuadPart : 0.0);
            host->host->log(host->owner, message);
        }
        HeapFree(GetProcessHeap(), 0, scratch);
        return result;
    }
    {
        int accepted = 0;
        size_t expected = input[0] == 0x10 && input[1] == 0xfb ?
            ((size_t)input[2] << 16) | ((size_t)input[3] << 8) | input[4] : 0;
        if (expected && expected <= 4u * 1024u * 1024u && expected <= state[6] &&
            InterlockedCompareExchange(&scratch_busy, 1, 0) == 0) {
            if (whole_scratch_capacity < expected) {
                const size_t capacity = 4u * 1024u * 1024u;
                LARGE_INTEGER before, after;
                if (diagnostic_timing) QueryPerformanceCounter(&before);
                unsigned char *next = HeapAlloc(GetProcessHeap(), 0, capacity);
                if (diagnostic_timing) {
                    QueryPerformanceCounter(&after);
                    InterlockedIncrement(&timed_heap_growths);
                    InterlockedExchangeAdd64(&timed_heap_ticks, after.QuadPart - before.QuadPart);
                }
                if (next) { whole_scratch = next; whole_scratch_capacity = capacity; }
            }
            if (whole_scratch_capacity >= expected) {
                LARGE_INTEGER before, after;
                if (diagnostic_timing) QueryPerformanceCounter(&before);
                accepted = kw_refpack_try_whole_scratch(state, input, state[5], output, state[6],
                                                        whole_scratch, whole_scratch_capacity);
                if (diagnostic_timing) {
                    QueryPerformanceCounter(&after);
                    InterlockedExchangeAdd64(&timed_scratch_ticks, after.QuadPart - before.QuadPart);
                }
            }
            InterlockedExchange(&scratch_busy, 0);
        }
        if (diagnostic_timing) {
            LONG n = InterlockedIncrement(accepted ? &timed_scratch_hits : &timed_scratch_misses);
            if (!accepted && n <= 8) {
                char message[160];
                snprintf(message, sizeof(message), "RefPack scratch fallback expected=%lu input=%lu output=%lu (diagnostic)",
                         (unsigned long)expected, (unsigned long)state[5], (unsigned long)state[6]);
                host->host->log(host->owner, message);
            }
        }
        if (!accepted && !kw_refpack_try_whole(state, input, state[5], output, state[6])) return stock(self);
    }
    if (InterlockedCompareExchange(&accelerated, 1, 0) == 0)
        host->host->log(host->owner, "RefPack complete-buffer candidate received first supported call");
    return 1;
}

static int __attribute__((fastcall)) refpack_hook_body(void *self, void *unused)
{
    LARGE_INTEGER before, after, frequency;
    LONG count;
    int result;
    unsigned entry = 32;
    (void)unused;
    if (!diagnostic_timing) return refpack_run(self);
    if (accessible(self, 28 * sizeof(uint32_t), 0)) entry = ((const uint32_t *)self)[14];
    if (entry == 12 && InterlockedIncrement(&timed_copy_samples) <= 4) {
        const uint32_t *s = self;
        char message[220];
        snprintf(message, sizeof(message), "RefPack copy sample count=%lu input=%lu output=%lu produced=%lu written=%lu "
                 "ring=%lu read_offset=%lu write_offset=%lu expected=%lu (diagnostic)",
                 (unsigned long)s[18], (unsigned long)s[5], (unsigned long)s[6], (unsigned long)s[24],
                 (unsigned long)s[8], (unsigned long)s[26], (unsigned long)(s[20] - s[21]),
                 (unsigned long)(s[22] - s[21]), (unsigned long)s[17]);
        host->host->log(host->owner, message);
    }
    QueryPerformanceCounter(&before);
    result = refpack_run(self);
    QueryPerformanceCounter(&after);
    InterlockedExchangeAdd64(&timed_ticks, after.QuadPart - before.QuadPart);
    if (entry < 32) {
        InterlockedIncrement(&timed_state_calls[entry]);
        InterlockedExchangeAdd64(&timed_state_ticks[entry], after.QuadPart - before.QuadPart);
    }
    count = InterlockedIncrement(&timed_calls);
    if (!(count & (count - 1)) || count == 96 || count == 111 || count == 112) {
        char message[160];
        QueryPerformanceFrequency(&frequency);
        snprintf(message, sizeof(message), "RefPack active calls=%ld total_ms=%.3f (diagnostic)", count,
                 frequency.QuadPart ? (double)InterlockedCompareExchange64(&timed_ticks, 0, 0) * 1000.0 / frequency.QuadPart : 0.0);
        host->host->log(host->owner, message);
        if (count == 96 || count == 111 || count == 112) {
            snprintf(message, sizeof(message), "RefPack active access_checks=%ld access_ms=%.3f (diagnostic)",
                     InterlockedCompareExchange(&timed_access_calls, 0, 0), frequency.QuadPart ?
                     (double)InterlockedCompareExchange64(&timed_access_ticks, 0, 0) * 1000.0 / frequency.QuadPart : 0.0);
            host->host->log(host->owner, message);
            snprintf(message, sizeof(message), "RefPack active scratch_hits=%ld scratch_misses=%ld scratch_ms=%.3f (diagnostic)",
                     InterlockedCompareExchange(&timed_scratch_hits, 0, 0), InterlockedCompareExchange(&timed_scratch_misses, 0, 0),
                     frequency.QuadPart ? (double)InterlockedCompareExchange64(&timed_scratch_ticks, 0, 0) * 1000.0 / frequency.QuadPart : 0.0);
            host->host->log(host->owner, message);
            snprintf(message, sizeof(message), "RefPack active heap_growths=%ld heap_ms=%.3f (diagnostic)",
                     InterlockedCompareExchange(&timed_heap_growths, 0, 0), frequency.QuadPart ?
                     (double)InterlockedCompareExchange64(&timed_heap_ticks, 0, 0) * 1000.0 / frequency.QuadPart : 0.0);
            host->host->log(host->owner, message);
            for (unsigned i = 0; i < 32; ++i) {
                LONG n = InterlockedCompareExchange(&timed_state_calls[i], 0, 0);
                if (!n) continue;
                snprintf(message, sizeof(message), "RefPack active entry_state=%u calls=%ld total_ms=%.3f (diagnostic)", i, n,
                         frequency.QuadPart ? (double)InterlockedCompareExchange64(&timed_state_ticks[i], 0, 0) * 1000.0 / frequency.QuadPart : 0.0);
                host->host->log(host->owner, message);
            }
        }
    }
    return result;
}

static int __attribute__((fastcall)) refpack_hook(void *self, void *unused)
{
    uint64_t begin = kw_archive_profile_begin();
    int value = hook_mode == 3 ? stock(self) : refpack_hook_body(self, unused);
    kw_archive_profile_end(KW_AP_REFPACK, begin);
    kw_archive_profile_poll(0);
    return value;
}

void kw_refpack_prepare(const struct kwf_context *ctx, unsigned mode)
{
    static const unsigned char prefix[] = {0x55,0x8b,0xec,0x83,0xec,0x6c,0x89,0x4d,0xe4,0x8b,0x45,0xe4,
                                           0x83,0x78,0x6c,0,0x74,0x0b,0x8b,0x45,0xe4,0x8b,0x40,0x6c,0xe9};
    static const unsigned char suffix[] = {0x8b,0x45,0xe4,0x83,0x78,0x38,0};
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS32 *nt;
    IMAGE_SECTION_HEADER *sections;
    unsigned matches = 0;
    if (!ctx || (mode != 1 && mode != 2 && mode != 3) || sizeof(void *) != 4 || ctx->game_image_size < 4096) return;
    if (kw_archive_upstream_conflict(ctx)) {
        ctx->host->log(ctx->owner, "RefPack hook disabled: possible kw-unchained installation");
        return;
    }
    dos = (IMAGE_DOS_HEADER *)ctx->game_image;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 ||
        (size_t)dos->e_lfanew > ctx->game_image_size - sizeof(*nt)) return;
    nt = (IMAGE_NT_HEADERS32 *)(ctx->game_image + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
        nt->FileHeader.NumberOfSections > 96) return;
    sections = IMAGE_FIRST_SECTION(nt);
    if ((uintptr_t)sections < ctx->game_image || (uintptr_t)sections - ctx->game_image > ctx->game_image_size ||
        nt->FileHeader.NumberOfSections * sizeof(*sections) > ctx->game_image_size - ((uintptr_t)sections - ctx->game_image)) return;
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        size_t start = sections[i].VirtualAddress, size = sections[i].Misc.VirtualSize;
        const unsigned char *base;
        if (!(sections[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) || start > ctx->game_image_size ||
            size > ctx->game_image_size - start || size < sizeof(prefix) + 4 + sizeof(suffix)) continue;
        base = (const unsigned char *)(ctx->game_image + start);
        if (!accessible(base, size, 0)) continue;
        for (size_t j = 0; j <= size - sizeof(prefix) - 4 - sizeof(suffix); ++j)
            if (!memcmp(base + j, prefix, sizeof(prefix)) && !memcmp(base + j + sizeof(prefix) + 4, suffix, sizeof(suffix))) {
                site = (uintptr_t)(base + j); ++matches;
            }
    }
    if (matches != 1 || ctx->host->reserve(ctx->owner, site, sizeof(original)) != KWF_OK) { site = 0; return; }
    memcpy(original, (const void *)site, sizeof(original));
    host = ctx;
    hook_mode = mode;
    kw_refpack_set_sse2(IsProcessorFeaturePresent(PF_XMMI64_INSTRUCTIONS_AVAILABLE));
    kw_refpack_set_avx2(IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE));
#ifdef KW_REFPACK_PROFILE_BUILD
    {
        wchar_t setting[2];
        diagnostic_timing = mode == 1 && GetEnvironmentVariableW(L"KW_REFPACK_PROFILE", setting, 2) == 1 && setting[0] == L'1';
    }
#endif
    ctx->host->log(ctx->owner, "RefPack candidate reserved; unsupported cases use stock");
}

void kw_refpack_activate(void)
{
    unsigned char patch[9] = {0xe9,0,0,0,0,0x90,0x90,0x90,0x90}, *trampoline;
    uint32_t relative;
    DWORD old;
    if (!site || !host) return;
    trampoline = VirtualAlloc(NULL, 14, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!trampoline) return;
    memcpy(trampoline, original, 9); trampoline[9] = 0xe9;
    relative = (uint32_t)(site + 9) - (uint32_t)(uintptr_t)(trampoline + 14);
    memcpy(trampoline + 10, &relative, 4);
    if (!VirtualProtect(trampoline, 14, PAGE_EXECUTE_READ, &old)) { VirtualFree(trampoline, 0, MEM_RELEASE); return; }
    FlushInstructionCache(GetCurrentProcess(), trampoline, 14);
    stock = (refpack_fn)(void *)trampoline;
    relative = (uint32_t)(uintptr_t)refpack_hook - (uint32_t)(site + 5);
    memcpy(patch + 1, &relative, 4);
    if (host->host->write(host->owner, site, original, patch, sizeof(patch)) != KWF_OK) {
        stock = NULL; VirtualFree(trampoline, 0, MEM_RELEASE);
        host->host->log(host->owner, "RefPack hook conflict; original retained");
    } else host->host->log(host->owner, "RefPack candidate active");
}
