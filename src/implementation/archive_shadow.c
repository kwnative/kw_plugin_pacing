/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <kwf/plugin.h>
#include "archive_shadow.h"
#include "archive_findnext_locator.h"
#include "archive_directory.h"

typedef unsigned char (__attribute__((thiscall)) *iterator_fn)(void *, void *, void *);
typedef const char *(__attribute__((thiscall)) *direct_fn)(void *, const char *, int32_t, uint64_t *, uint64_t *, uint32_t *, int32_t *);
typedef void (__cdecl *normalizer_fn)(char *);
typedef unsigned char (__cdecl *matcher_fn)(const char *, const char *);
#define ARCHIVE_CACHE_SLOTS 64u
#define ARCHIVE_CACHE_LIMIT (16u * 1024u * 1024u)
struct slot {
    const unsigned char *base;
    struct kw_archive_directory directory;
    struct kw_archive_index live_names;
    char normalization[96];
    uint32_t age;
    size_t cost;
};
static struct slot slots[ARCHIVE_CACHE_SLOTS];
static size_t cache_cost;
static CRITICAL_SECTION lock;
static uint32_t clock_tick, compared, mismatches, indexed, active_mode;
static uint32_t diagnostics_seen;
static volatile LONG hook_calls;
static volatile LONG direct_calls;
static volatile LONG direct_named_calls;
static volatile LONG direct_indexed_once;
static volatile LONG live_compared, live_mismatches;
static volatile LONG verify_once;
static uintptr_t site;
static uintptr_t direct_site;
static int early_upstream_conflict;
static unsigned char original[9];
static unsigned char direct_original[9];
static iterator_fn stock;
static direct_fn direct_stock;
static normalizer_fn live_normalize;
static matcher_fn live_match;
static int live_iterator;
static const struct kwf_context *host_context;

static int readable(const void *memory, size_t length)
{
    uintptr_t at = (uintptr_t)memory, end;
    if (!at || length > UINTPTR_MAX - at) return 0;
    end = at + length;
    while (at < end) {
        MEMORY_BASIC_INFORMATION info;
        uintptr_t limit;
        if (!VirtualQuery((const void *)at, &info, sizeof(info)) || info.State != MEM_COMMIT ||
            (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
            !(info.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                              PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return 0;
        limit = (uintptr_t)info.BaseAddress + info.RegionSize;
        if (limit <= at) return 0;
        at = limit < end ? limit : end;
    }
    return 1;
}
static uint32_t big32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static int overlap(const void *a, size_t as, const void *b, size_t bs)
{
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    if (!x || !y) return 0;
    if (x > UINTPTR_MAX - as || y > UINTPTR_MAX - bs) return 1;
    return x < y + bs && y < x + as;
}
/* The upstream installer leaves this identity file beside its configuration.
 * Treat its presence as a conflict even if its configuration is missing: the
 * upstream loader may still load with defaults. False positives are preferable
 * to two independent patchers writing the same engine function. */
static int upstream_present(const wchar_t *directory)
{
    static const wchar_t *const names[] = {L"kw-unchained.toml", L"kw-unchained-backup\\install-id.txt"};
    wchar_t path[MAX_PATH];
    size_t i, length = wcslen(directory);
    for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        DWORD error;
        if (length + 1 + wcslen(names[i]) + 1 > MAX_PATH) return 1;
        swprintf(path, MAX_PATH, L"%ls\\%ls", directory, names[i]);
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return 1;
        error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return 1;
    }
    return 0;
}
static int upstream_conflict(const struct kwf_context *ctx)
{
    wchar_t executable[MAX_PATH], *separator;
    DWORD length;
    if (!ctx || !ctx->root_directory || upstream_present((const wchar_t *)ctx->root_directory)) return 1;
    length = GetModuleFileNameW(NULL, executable, MAX_PATH);
    if (!length || length >= MAX_PATH || !(separator = wcsrchr(executable, L'\\'))) return 1;
    *separator = 0;
    return upstream_present(executable);
}
int kw_archive_upstream_conflict(const struct kwf_context *ctx)
{
    return early_upstream_conflict || upstream_conflict(ctx);
}
void kw_archive_shadow_early_probe(const struct kwf_context *ctx)
{
    early_upstream_conflict = upstream_conflict(ctx);
    ctx->host->log(ctx->owner, early_upstream_conflict ?
        "early archive conflict probe: possible upstream installation; archive hooks will be skipped" :
        "early archive conflict probe: no upstream marker found");
}
static void diagnostic_once(uint32_t bit, const char *reason, uint32_t a, uint32_t b, uint32_t c)
{
    char message[160];
    if (diagnostics_seen & bit) return;
    diagnostics_seen |= bit;
    snprintf(message, sizeof(message), "archive candidate %s a=%08lx b=%08lx c=%08lx", reason,
             (unsigned long)a, (unsigned long)b, (unsigned long)c);
    host_context->host->log(host_context->owner, message);
}
static struct slot *directory_slot(const unsigned char *base)
{
    uint32_t bytes, i, victim = 0;
    uint64_t estimate;
    struct slot *slot = NULL;
    if (!readable(base, 16) || (memcmp(base, "BIG4", 4) && memcmp(base, "BIGF", 4))) return NULL;
    bytes = big32(base + 12);
    if (bytes < 16 || bytes > 1024u * 1024u || !readable(base, bytes)) return NULL;
    estimate = (uint64_t)bytes * 4 + (uint64_t)big32(base + 8) * (sizeof(uint32_t) + 3 * sizeof(struct kw_archive_entry));
    if (estimate > ARCHIVE_CACHE_LIMIT) return NULL;
    for (i = 0; i < ARCHIVE_CACHE_SLOTS; ++i) {
        if (slots[i].base == base) { slot = &slots[i]; break; }
        if (!slots[i].base || slots[i].age < slots[victim].age) victim = i;
    }
    if (!slot) slot = &slots[victim];
    if (slot->base != base || slot->directory.bytes != bytes || !slot->directory.snapshot ||
        memcmp(slot->directory.snapshot, base, bytes)) {
        while (cache_cost - slot->cost + (size_t)estimate > ARCHIVE_CACHE_LIMIT) {
            struct slot *oldest = NULL;
            for (i = 0; i < ARCHIVE_CACHE_SLOTS; ++i)
                if (&slots[i] != slot && slots[i].base && (!oldest || slots[i].age < oldest->age)) oldest = &slots[i];
            if (!oldest) return NULL;
            cache_cost -= oldest->cost;
            kw_archive_directory_destroy(&oldest->directory);
            kw_archive_index_destroy(&oldest->live_names);
            memset(oldest, 0, sizeof(*oldest));
        }
        if (!kw_archive_directory_build(&slot->directory, base, bytes)) return NULL;
        kw_archive_index_destroy(&slot->live_names);
        slot->normalization[0] = 0;
        cache_cost = cache_cost - slot->cost + (size_t)estimate;
        slot->cost = (size_t)estimate;
        slot->base = base;
    }
    slot->age = ++clock_tick;
    return slot;
}

/* The active iterator's normalization differs from the other engine lookup.
 * Build its index using the engine helper itself. Non-ASCII names and locale
 * changes fall back to the engine scan rather than assuming a code page. */
static int live_index(struct slot *slot)
{
    char fingerprint[96];
    struct kw_archive_entry *entries;
    char *names, *out;
    uint32_t i;
    int ok;
    for (i = 0; i < 95; ++i) fingerprint[i] = (char)(i + 32);
    fingerprint[95] = 0;
    live_normalize(fingerprint);
    if (slot->normalization[0] && !strcmp(slot->normalization, fingerprint)) return 1;
    entries = malloc((size_t)slot->directory.count * sizeof(*entries));
    names = malloc(slot->directory.bytes);
    if (!entries || !names) { free(entries); free(names); return 0; }
    out = names;
    for (i = 0; i < slot->directory.count; ++i) {
        const unsigned char *src = slot->directory.snapshot + slot->directory.records[i] + 8;
        size_t length = strlen((const char *)src) + 1;
        for (size_t j = 0; j + 1 < length; ++j) if (src[j] >= 128) { free(entries); free(names); return 0; }
        memcpy(out, src, length);
        live_normalize(out);
        entries[i].name = out;
        entries[i].ordinal = i;
        out += length;
    }
    ok = kw_archive_index_build(&slot->live_names, entries, slot->directory.count);
    if (ok) memcpy(slot->normalization, fingerprint, sizeof(fingerprint));
    free(entries); free(names);
    return ok;
}

static uint32_t live_candidate(const struct kw_archive_index *index, const char *pattern, int32_t previous, uint32_t count)
{
    size_t prefix = strcspn(pattern, "*?"), lo = 0, hi = index->count;
    uint32_t best = count;
    while (lo < hi) {
        size_t middle = lo + (hi - lo) / 2;
        if (strncmp(index->entries[middle].name, pattern, prefix) < 0) lo = middle + 1;
        else hi = middle;
    }
    while (lo < index->count && !strncmp(index->entries[lo].name, pattern, prefix)) {
        const struct kw_archive_entry *entry = &index->entries[lo++];
        if ((previous < 0 || entry->ordinal > (uint32_t)previous) && entry->ordinal < best &&
            live_match(entry->name, pattern)) best = entry->ordinal;
    }
    return best;
}
static int prepare_shadow(const uint32_t *cursor, uint32_t *copy)
{
    const uint32_t *node;
    const unsigned char *base;
    const char *pattern;
    struct slot *slot;
    if (!readable(cursor, 0x110) || !cursor[0]) { diagnostic_once(1, "invalid-cursor", 0, 0, 0); return 0; }
    pattern = (const char *)(cursor + 4);
    if (!memchr(pattern, 0, 256) || strchr(pattern, '*') || strchr(pattern, '?')) { diagnostic_once(2, "wildcard-or-long", 0, 0, 0); return 0; }
    node = (const uint32_t *)(uintptr_t)cursor[0];
    if (!readable(node, 24)) { diagnostic_once(4, "unreadable-node", 0, 0, 0); return 0; }
    if (!node[3] || node[3] != node[4] || node[5]) {
        diagnostic_once(8, "unsupported-node", node[3], node[4], node[5]); return 0;
    }
    base = (const unsigned char *)(uintptr_t)node[3];
    slot = directory_slot(base);
    if (!slot) { diagnostic_once(64, "directory-unavailable", 0, 0, 0); return 0; }
    memcpy(copy, cursor, 0x110);
    return kw_archive_prepare_cursor(&slot->directory, base, slot->directory.bytes, pattern, (uint32_t)(uintptr_t)base, copy) == 1;
}
/* The active iterator stores its archive node at +0, the already-normalized
 * pattern at +4 and its ordinal cursor at +0x108. Use the engine's own
 * normalizer and matcher; the stock iterator still returns all metadata and
 * performs archive transitions. Unsupported or changing directories fall back. */
static int prepare_live(void *state, const void *original_state, const void *result)
{
    uint32_t *cursor = state, *node;
    const unsigned char *base;
    const char *pattern;
    struct slot *slot;
    int32_t previous;
    uint32_t at = 0, count = 0, seen_count = 0;
    struct seen_node { uint32_t *node, next; const unsigned char *base; } seen[ARCHIVE_CACHE_SLOTS];
    if (!live_normalize || !live_match || !readable(state, 0x10c)) { diagnostic_once(256, "live-state", 0, 0, 0); return 0; }
    pattern = (const char *)state + 4;
    node = (uint32_t *)(uintptr_t)cursor[0];
    previous = (int32_t)cursor[66];
    if (!memchr(pattern, 0, 256)) return 0;
    for (;;) {
        if (seen_count == ARCHIVE_CACHE_SLOTS || !readable(node, 24) || overlap(original_state, 0x10c, node, 24) ||
            overlap(result, 0x128, node, 24) || !node[3] || node[3] != node[4]) return 0;
        for (uint32_t i = 0; i < seen_count; ++i) if (seen[i].node == node) return 0;
        base = (const unsigned char *)(uintptr_t)node[3];
        slot = directory_slot(base);
        if (!slot || overlap(original_state, 0x10c, base, slot->directory.bytes) ||
            overlap(result, 0x128, base, slot->directory.bytes) || previous < -1 || !slot->directory.count ||
            slot->directory.count > INT32_MAX || (previous != -1 && (uint32_t)previous >= slot->directory.count)) return 0;
        seen[seen_count++] = (struct seen_node){node, node[0], base};
        count = slot->directory.count;
        for (const unsigned char *p = (const unsigned char *)pattern; *p; ++p) if (*p >= 128) return 0;
        if (*pattern == '*' || *pattern == '?') {
            /* An empty literal prefix selects the entire sorted index. Scan in
             * native order instead, so a wildcard enumeration does not rescan
             * every name for each individual result. */
            for (at = (uint32_t)(previous + 1); at < count; ++at) {
                char name[260];
                const char *source = (const char *)slot->directory.snapshot + slot->directory.records[at] + 8;
                strcpy(name, source);
                live_normalize(name);
                if (live_match(name, pattern)) break;
            }
        } else {
            if (!live_index(slot)) return 0;
            at = live_candidate(&slot->live_names, pattern, previous, count);
        }
        if (at < count || !node[0]) break;
        node = (uint32_t *)(uintptr_t)node[0]; previous = -1;
    }
    for (uint32_t i = 0; i < seen_count; ++i) {
        struct slot *current = NULL;
        if (!readable(seen[i].node, 24) || seen[i].node[0] != seen[i].next ||
            seen[i].node[3] != (uint32_t)(uintptr_t)seen[i].base || seen[i].node[4] != seen[i].node[3]) return 0;
        for (uint32_t j = 0; j < ARCHIVE_CACHE_SLOTS; ++j) if (slots[j].base == seen[i].base) { current = &slots[j]; break; }
        if (!current || !readable(seen[i].base, current->directory.bytes) ||
            memcmp(current->directory.snapshot, seen[i].base, current->directory.bytes)) return 0;
    }
    cursor[0] = (uint32_t)(uintptr_t)node;
    cursor[66] = (at < count ? at : count) - 1;
    return 1;
}
static unsigned char live_hook(void *self, void *state, void *result)
{
    if (!hook_calls && InterlockedCompareExchange(&hook_calls, 1, 0) == 0)
        host_context->host->log(host_context->owner, "archive active iterator received first call");
    if (overlap(state, 0x10c, result, 0x128)) return stock(self, state, result);
    if (active_mode == 2) {
        if (TryEnterCriticalSection(&lock)) {
            if (prepare_live(state, state, result)) {
                char message[96]; ++indexed;
                if (indexed == 1 || !(indexed % 1024)) {
                    snprintf(message, sizeof(message), "archive active iterator indexed lookups=%lu", (unsigned long)indexed);
                    host_context->host->log(host_context->owner, message);
                }
            }
            LeaveCriticalSection(&lock);
        }
    } else if (readable(state, 0x10c) && readable(result, 0x128)) {
        uint32_t copy[67]; unsigned char expected[0x128], shadow_result, observed;
        int checking = 0;
        memcpy(copy, state, sizeof(copy)); memcpy(expected, result, sizeof(expected));
        if (TryEnterCriticalSection(&lock)) {
            if (prepare_live(copy, state, result)) { shadow_result = stock(self, copy, expected); checking = 1; }
            LeaveCriticalSection(&lock);
        } else diagnostic_once(4096, "live-lock-busy", 0, 0, 0);
        if (checking) {
            LONG comparisons, mismatch_count;
            observed = stock(self, state, result);
            comparisons = InterlockedIncrement(&live_compared);
            if (shadow_result != observed || memcmp(copy, state, sizeof(copy)) || memcmp(expected, result, sizeof(expected)))
                InterlockedIncrement(&live_mismatches);
            mismatch_count = live_mismatches;
            if (mismatch_count || comparisons == 1 || !(comparisons % 1024)) {
                char message[128];
                snprintf(message, sizeof(message), "archive active iterator shadow comparisons=%ld mismatches=%ld", comparisons, mismatch_count);
                host_context->host->log(host_context->owner, message);
            }
            return observed;
        }
    }
    return stock(self, state, result);
}
static unsigned char __attribute__((fastcall)) shadow_hook(void *self, void *unused, void *state, void *result)
{
    uint32_t copy[68];
    unsigned char expected[0x128], observed;
    unsigned char shadow_result = 0;
    int checking = 0;
    (void)unused;
    if (live_iterator) return live_hook(self, state, result);
    if (!hook_calls && InterlockedCompareExchange(&hook_calls, 1, 0) == 0)
        host_context->host->log(host_context->owner, "archive hook received first iterator call");
    if (active_mode == 2) {
        if (TryEnterCriticalSection(&lock)) {
            if (prepare_shadow((const uint32_t *)state, copy)) {
                char message[96];
                memcpy(state, copy, 16);
                ++indexed;
                if (indexed == 1 || !(indexed % 1024)) {
                    snprintf(message, sizeof(message), "archive indexed lookups=%lu", (unsigned long)indexed);
                    host_context->host->log(host_context->owner, message);
                }
            }
            LeaveCriticalSection(&lock);
        }
        return stock(self, state, result);
    }
    if (readable(result, sizeof(expected)) && TryEnterCriticalSection(&lock)) {
        if (prepare_shadow((const uint32_t *)state, copy)) {
            memcpy(expected, result, sizeof(expected));
            shadow_result = stock(self, copy, expected);
            checking = 1;
        }
        LeaveCriticalSection(&lock);
    }
    observed = stock(self, state, result);
    if (checking && TryEnterCriticalSection(&lock)) {
        char message[128];
        ++compared;
        if (shadow_result != observed || memcmp(copy, state, 16) || memcmp(expected, result, sizeof(expected))) ++mismatches;
        if (mismatches || compared == 1 || !(compared % 1024)) {
            snprintf(message, sizeof(message), "archive shadow comparisons=%lu mismatches=%lu", (unsigned long)compared,
                     (unsigned long)mismatches);
            host_context->host->log(host_context->owner, message);
        }
        LeaveCriticalSection(&lock);
    }
    return observed;
}
static const char * __attribute__((fastcall)) direct_hook(void *self, void *unused, const char *name, int32_t index,
                                                           uint64_t *offset, uint64_t *size, uint32_t *saved, int32_t *saved_index)
{
    const uint32_t *archive = self;
    const unsigned char *base;
    uint32_t ordinal = 0, record = 0;
    int supported = 0;
    (void)unused;
    if (!direct_calls && InterlockedCompareExchange(&direct_calls, 1, 0) == 0) {
        char message[160];
        host_context->host->log(host_context->owner, "archive direct hook received first call");
        if (readable(archive, 12)) {
            snprintf(message, sizeof(message), "archive direct first layout=%08lx/%08lx/%08lx index=%ld saved=%u/%u",
                     (unsigned long)archive[0], (unsigned long)archive[1], (unsigned long)archive[2], (long)index,
                     saved != NULL, saved_index != NULL);
            host_context->host->log(host_context->owner, message);
        }
    }
    if (name && !direct_named_calls && InterlockedCompareExchange(&direct_named_calls, 1, 0) == 0 && readable(archive, 12)) {
        char message[160];
        snprintf(message, sizeof(message), "archive direct first named layout=%08lx/%08lx/%08lx index=%ld saved=%u/%u",
                 (unsigned long)archive[0], (unsigned long)archive[1], (unsigned long)archive[2], (long)index,
                 saved != NULL, saved_index != NULL);
        host_context->host->log(host_context->owner, message);
    }
    /* The common file-open path asks for a name without iterator cache state.
     * Other calls retain the exact native path and side effects. */
    if (name && !index && readable(archive, 12) && archive[0] && archive[0] == archive[1] &&
        (!archive[2] || active_mode == 1) && readable(name, 260) && memchr(name, 0, 260) &&
        (!saved || readable(saved, 4)) && (!saved_index || readable(saved_index, 4)) &&
        !overlap(saved, 4, saved_index, 4) && !overlap(saved, 4, offset, 8) && !overlap(saved, 4, size, 8) &&
        !overlap(saved_index, 4, offset, 8) && !overlap(saved_index, 4, size, 8) &&
        !overlap(offset, 8, size, 8) && !overlap(offset, 8, name, strlen(name) + 1) &&
        !overlap(size, 8, name, strlen(name) + 1) &&
        !overlap(saved, 4, name, strlen(name) + 1) && !overlap(saved_index, 4, name, strlen(name) + 1) &&
        TryEnterCriticalSection(&lock)) {
        struct slot *slot;
        base = (const unsigned char *)(uintptr_t)archive[0];
        slot = directory_slot(base);
        if (!slot) diagnostic_once(128, "direct-directory-unavailable", archive[0], archive[1], archive[2]);
        if (slot && kw_archive_directory_direct(&slot->directory, base, slot->directory.bytes, name, &ordinal, &record) == 1 &&
            (uintptr_t)base <= UINT32_MAX - record && ordinal <= INT32_MAX &&
            !overlap(saved, 4, archive, 12) && !overlap(saved_index, 4, archive, 12) &&
            !overlap(saved, 4, base, slot->directory.bytes) && !overlap(saved_index, 4, base, slot->directory.bytes) &&
            !overlap(offset, 8, archive, 12) && !overlap(size, 8, archive, 12) &&
            !overlap(offset, 8, base, slot->directory.bytes) && !overlap(size, 8, base, slot->directory.bytes))
            supported = 1;
        LeaveCriticalSection(&lock);
        if (supported) {
            uint32_t cached = (uint32_t)(uintptr_t)base + record;
            int32_t cached_index = (int32_t)ordinal;
            if (active_mode == 2) {
                const char *result = direct_stock(self, name, cached_index, offset, size, &cached, &cached_index);
                if (saved) *saved = cached;
                if (saved_index) *saved_index = cached_index;
                if (!direct_indexed_once && InterlockedCompareExchange(&direct_indexed_once, 1, 0) == 0)
                    host_context->host->log(host_context->owner, "archive direct indexed first lookup");
                return result;
            }
            {
                uint64_t shadow_offset = 0, shadow_size = 0;
                uint32_t shadow_archive[3] = {archive[0], archive[1], 0};
                const char *shadow = direct_stock(shadow_archive, name, cached_index, offset ? &shadow_offset : NULL,
                                                  size ? &shadow_size : NULL, &cached, &cached_index);
                const char *result = direct_stock(self, name, index, offset, size, saved, saved_index);
                if (TryEnterCriticalSection(&lock)) {
                    char message[128]; ++compared;
                    if (shadow != result || (offset && shadow_offset != *offset) || (size && shadow_size != *size) ||
                        (saved && cached != *saved) || (saved_index && cached_index != *saved_index)) ++mismatches;
                    if (mismatches || compared == 1 || !(compared % 1024)) {
                        snprintf(message, sizeof(message), "archive direct shadow comparisons=%lu mismatches=%lu",
                                 (unsigned long)compared, (unsigned long)mismatches);
                        host_context->host->log(host_context->owner, message);
                    }
                    LeaveCriticalSection(&lock);
                }
                return result;
            }
        }
    }
    return direct_stock(self, name, index, offset, size, saved, saved_index);
}
static int executable_span(const struct kwf_context *ctx, uintptr_t address, size_t length)
{
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)ctx->game_image;
    const IMAGE_NT_HEADERS32 *nt = (const IMAGE_NT_HEADERS32 *)(ctx->game_image + (uint32_t)dos->e_lfanew);
    const IMAGE_SECTION_HEADER *sections = IMAGE_FIRST_SECTION(nt);
    if (address < ctx->game_image || address - ctx->game_image > ctx->game_image_size ||
        length > ctx->game_image_size - (address - ctx->game_image)) return 0;
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        uintptr_t relative = address - ctx->game_image;
        if (!(sections[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) || relative < sections[i].VirtualAddress) continue;
        relative -= sections[i].VirtualAddress;
        if (relative <= sections[i].Misc.VirtualSize && length <= sections[i].Misc.VirtualSize - relative)
            return readable((const void *)address, length);
    }
    return 0;
}
static int resolve_live_helpers(const struct kwf_context *ctx, uintptr_t candidate)
{
    static const unsigned char normalize_prefix[] = {0x56,0x57,0x8b,0x7c,0x24,0x0c,0x80,0x3f,0x00,0x8b,0xf7,0x74};
    static const unsigned char match_prefix[] = {0x55,0x8b,0xec,0x51,0x53,0x57,0x8b,0x7d,0x08,0x8b,0xc7,0x8d};
    int32_t a, b;
    uintptr_t normalizer, matcher;
    if (!executable_span(ctx, candidate, 0xa1)) return 0;
    memcpy(&a, (const void *)(candidate + 0x8d), 4);
    memcpy(&b, (const void *)(candidate + 0x9d), 4);
    normalizer = (uint32_t)(candidate + 0x91) + (uint32_t)a;
    matcher = (uint32_t)(candidate + 0xa1) + (uint32_t)b;
    if (!executable_span(ctx, normalizer, sizeof(normalize_prefix)) || !executable_span(ctx, matcher, sizeof(match_prefix)) ||
        memcmp((const void *)normalizer, normalize_prefix, sizeof(normalize_prefix)) ||
        memcmp((const void *)matcher, match_prefix, sizeof(match_prefix))) return 0;
    live_normalize = (normalizer_fn)(void *)normalizer;
    live_match = (matcher_fn)(void *)matcher;
    return 1;
}
void kw_archive_shadow_prepare(const struct kwf_context *ctx, unsigned mode)
{
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)ctx->game_image;
    IMAGE_NT_HEADERS32 *nt;
    IMAGE_SECTION_HEADER *section;
    size_t matches = 0, found = 0, live_matches = 0, live_found = 0, direct_matches = 0, direct_found = 0;
    unsigned i;
    if ((mode != 1 && mode != 2) || sizeof(void *) != 4 || !ctx->root_directory || ctx->game_image_size < sizeof(*nt)) return;
    /* Recheck during prepare as well: the filesystem may have changed since
     * the early probe, or a loader without the optional probe may call us. */
    if (early_upstream_conflict || upstream_conflict(ctx)) {
        ctx->host->log(ctx->owner, "archive hook disabled: possible kw-unchained installation");
        return;
    }
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || (uint32_t)dos->e_lfanew > ctx->game_image_size - sizeof(*nt)) return;
    nt = (IMAGE_NT_HEADERS32 *)(ctx->game_image + (uint32_t)dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) return;
    section = IMAGE_FIRST_SECTION(nt);
    if ((uintptr_t)section < ctx->game_image || (uintptr_t)section - ctx->game_image > ctx->game_image_size ||
        nt->FileHeader.NumberOfSections > (ctx->game_image_size - ((uintptr_t)section - ctx->game_image)) / sizeof(*section)) return;
    for (i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        size_t at;
        uint32_t start = section[i].VirtualAddress, size = section[i].Misc.VirtualSize;
        if (!(section[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) || start > ctx->game_image_size || size > ctx->game_image_size - start) continue;
        int result;
        result = kw_archive_live_findnext_locate((const uint8_t *)(ctx->game_image + start), size, &at);
        if (result < 0) live_matches = 2;
        if (result == 1) { live_found = start + at; ++live_matches; }
        result = kw_archive_findnext_locate((const uint8_t *)(ctx->game_image + start), size, &at);
        if (result < 0) matches = 2;
        if (result == 1) { found = start + at; ++matches; }
        result = kw_archive_direct_locate((const uint8_t *)(ctx->game_image + start), size, &at);
        if (result < 0) direct_matches = 2;
        if (result == 1) { direct_found = start + at; ++direct_matches; }
    }
    if (live_matches == 1 && live_found <= ctx->game_image_size - 0xa1 &&
        resolve_live_helpers(ctx, ctx->game_image + live_found)) {
        site = ctx->game_image + live_found;
        live_iterator = 1;
    } else if (matches == 1 && found <= ctx->game_image_size - sizeof(original)) {
        site = ctx->game_image + found;
        live_iterator = 0;
    }
    if (site) {
        memcpy(original, (const void *)site, sizeof(original));
        if (ctx->host->reserve(ctx->owner, site, sizeof(original)) != KWF_OK) site = 0;
    }
    if (direct_matches == 1 && direct_found <= ctx->game_image_size - sizeof(direct_original)) {
        direct_site = ctx->game_image + direct_found;
        memcpy(direct_original, (const void *)direct_site, sizeof(direct_original));
        if (ctx->host->reserve(ctx->owner, direct_site, sizeof(direct_original)) != KWF_OK) direct_site = 0;
    }
    if (!site && !direct_site) return;
    host_context = ctx;
    active_mode = mode;
    if (site) ctx->host->log(ctx->owner, live_iterator ? "active archive iterator located" : "alternate archive iterator located");
    ctx->host->log(ctx->owner, mode == 1 ? "archive shadow hook reserved; original results remain authoritative" :
                                          "experimental archive index hook reserved; stock iterator completes each lookup");
}
void kw_archive_shadow_activate(void)
{
    unsigned char *trampoline, replacement[9] = {0xe9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90};
    uint32_t relative;
    DWORD old;
    if (!site && !direct_site) return;
    InitializeCriticalSection(&lock);
    if (!site) goto direct_install;
    trampoline = VirtualAlloc(NULL, 14, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!trampoline) { site = 0; goto direct_install; }
    memcpy(trampoline, original, 9); trampoline[9] = 0xe9;
    relative = (uint32_t)(site + 9) - (uint32_t)(uintptr_t)(trampoline + 14);
    memcpy(trampoline + 10, &relative, 4);
    if (!VirtualProtect(trampoline, 14, PAGE_EXECUTE_READ, &old)) { VirtualFree(trampoline, 0, MEM_RELEASE); site = 0; goto direct_install; }
    FlushInstructionCache(GetCurrentProcess(), trampoline, 14);
    stock = (iterator_fn)(void *)trampoline;
    relative = (uint32_t)(uintptr_t)shadow_hook - (uint32_t)(site + 5);
    memcpy(replacement + 1, &relative, 4);
    if (host_context->host->write(host_context->owner, site, original, replacement, sizeof(replacement)) != KWF_OK) {
        VirtualFree(trampoline, 0, MEM_RELEASE); stock = NULL; site = 0;
        host_context->host->log(host_context->owner, "archive shadow hook conflict; original retained");
    }
direct_install:
    if (direct_site) {
        unsigned char *direct_stub = VirtualAlloc(NULL, 14, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!direct_stub) { direct_site = 0; return; }
        memcpy(direct_stub, direct_original, 9); direct_stub[9] = 0xe9;
        relative = (uint32_t)(direct_site + 9) - (uint32_t)(uintptr_t)(direct_stub + 14);
        memcpy(direct_stub + 10, &relative, 4);
        if (!VirtualProtect(direct_stub, 14, PAGE_EXECUTE_READ, &old)) { VirtualFree(direct_stub, 0, MEM_RELEASE); direct_site = 0; return; }
        FlushInstructionCache(GetCurrentProcess(), direct_stub, 14);
        direct_stock = (direct_fn)(void *)direct_stub;
        relative = (uint32_t)(uintptr_t)direct_hook - (uint32_t)(direct_site + 5);
        memcpy(replacement + 1, &relative, 4);
        if (host_context->host->write(host_context->owner, direct_site, direct_original, replacement, sizeof(replacement)) != KWF_OK) {
            VirtualFree(direct_stub, 0, MEM_RELEASE); direct_stock = NULL; direct_site = 0;
            host_context->host->log(host_context->owner, "archive direct hook conflict; original retained");
        } else host_context->host->log(host_context->owner, "archive direct hook active");
    }
}
void kw_archive_shadow_verify(void)
{
    uint32_t relative;
    unsigned char expected[5] = {0xe9, 0, 0, 0, 0};
    if (!site || verify_once || InterlockedCompareExchange(&verify_once, 1, 0)) return;
    relative = (uint32_t)(uintptr_t)shadow_hook - (uint32_t)(site + 5);
    memcpy(expected + 1, &relative, 4);
    if (live_iterator && active_mode == 1) {
        char message[128];
        snprintf(message, sizeof(message), "archive active iterator at first wait comparisons=%ld mismatches=%ld", live_compared, live_mismatches);
        host_context->host->log(host_context->owner, message);
    } else if (live_iterator && active_mode == 2) {
        char message[112];
        snprintf(message, sizeof(message), "archive active iterator at first wait indexed=%lu", (unsigned long)indexed);
        host_context->host->log(host_context->owner, message);
    }
    host_context->host->log(host_context->owner, !memcmp((const void *)site, expected, sizeof(expected)) ?
        "archive hook remains installed at first pacing wait" : "archive hook changed after activation; acceleration may be bypassed");
}
