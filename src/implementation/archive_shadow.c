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
#include "archive_profile.h"
#include "archive_access.h"
#include "archive_findnext_locator.h"
#include "archive_directory.h"

typedef unsigned char(__attribute__((thiscall)) * iterator_fn)(void *, void *, void *);
typedef const char *(__attribute__((thiscall)) * direct_fn)(void *, const char *, int32_t, uint64_t *, uint64_t *, uint32_t *, int32_t *);
typedef void(__cdecl *normalizer_fn)(char *);
typedef unsigned char(__cdecl *matcher_fn)(const char *, const char *);
#define ARCHIVE_CACHE_SLOTS 64u
#define ARCHIVE_CACHE_LIMIT (16u * 1024u * 1024u)
struct slot {
    const unsigned char *base;
    struct kw_archive_directory directory;
    struct kw_archive_index live_names;
    char normalization[96], query_pattern[256];
    uint32_t *query_bits;
    int query_ready, unsupported_live_names;
    uint32_t query_matches;
    uint32_t age;
    size_t cost;
};
/* These hints only select stock pass-through. Stale hints can miss an
 * acceleration opportunity, but can never select an outdated archive result. */
struct native_query_hint {
    const void *state;
    uint32_t node;
    char pattern[256];
};
static struct native_query_hint native_hints[16];
static unsigned native_hint_next;
static int native_query_preferred(const void *state, uint32_t node, const char *pattern)
{
    for (unsigned i = 0; i < 16; ++i)
        if (native_hints[i].state == state && native_hints[i].node == node && !strcmp(native_hints[i].pattern, pattern))
            return 1;
    return 0;
}
static void prefer_native_query(const void *state, uint32_t node, const char *pattern)
{
    struct native_query_hint *hint = &native_hints[native_hint_next++ % 16];
    hint->state = state;
    hint->node = node;
    strcpy(hint->pattern, pattern); /* The caller validated the 256-byte state pattern. */
}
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
static iterator_fn stock_target;
static direct_fn direct_target;
static void *direct_slow_entry __attribute__((used));
static normalizer_fn live_normalize;
static matcher_fn live_match;
static int live_iterator;
static const struct kwf_context *host_context;

static unsigned char stock(void *self, void *state, void *result)
{
    uint64_t begin = kw_archive_profile_begin();
    unsigned char value = stock_target(self, state, result);
    kw_archive_profile_end(KW_AP_ITERATOR_STOCK, begin);
    return value;
}
static const char *direct_stock(void *self, const char *name, int32_t index, uint64_t *offset, uint64_t *size, uint32_t *saved, int32_t *saved_index)
{
    uint64_t begin = kw_archive_profile_begin();
    const char *value = direct_target(self, name, index, offset, size, saved, saved_index);
    kw_archive_profile_end(KW_AP_DIRECT_STOCK, begin);
    return value;
}
static int archive_try_lock(void)
{
    if (TryEnterCriticalSection(&lock))
        return 1;
    kw_archive_profile_count(KW_AP_LOCK_BUSY, 1);
    return 0;
}
static int readable(const void *memory, size_t length)
{
    return kw_archive_access_readable(NULL, memory, length);
}
static int snapshot_differs(const void *a, const void *b, size_t length)
{
    uint64_t begin = kw_archive_profile_begin();
    int result = memcmp(a, b, length);
    kw_archive_profile_end(KW_AP_SNAPSHOT_COMPARE, begin);
    return result;
}
static uint32_t big32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static int overlap(const void *a, size_t as, const void *b, size_t bs)
{
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    if (!x || !y)
        return 0;
    if (x > UINTPTR_MAX - as || y > UINTPTR_MAX - bs)
        return 1;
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
        if (length + 1 + wcslen(names[i]) + 1 > MAX_PATH)
            return 1;
        swprintf(path, MAX_PATH, L"%ls\\%ls", directory, names[i]);
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
            return 1;
        error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            return 1;
    }
    return 0;
}
static int upstream_conflict(const struct kwf_context *ctx)
{
    wchar_t executable[MAX_PATH], *separator;
    DWORD length;
    if (!ctx || !ctx->root_directory || upstream_present((const wchar_t *)ctx->root_directory))
        return 1;
    length = GetModuleFileNameW(NULL, executable, MAX_PATH);
    if (!length || length >= MAX_PATH || !(separator = wcsrchr(executable, L'\\')))
        return 1;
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
    ctx->host->log(ctx->owner, early_upstream_conflict ? "early archive conflict probe: possible upstream installation; archive hooks will be skipped"
                                                       : "early archive conflict probe: no upstream marker found");
}
static void diagnostic_once(uint32_t bit, const char *reason, uint32_t a, uint32_t b, uint32_t c)
{
    char message[160];
    if (diagnostics_seen & bit)
        return;
    diagnostics_seen |= bit;
    snprintf(message, sizeof(message), "archive candidate %s a=%08lx b=%08lx c=%08lx", reason, (unsigned long)a, (unsigned long)b, (unsigned long)c);
    host_context->host->log(host_context->owner, message);
}
static struct slot *directory_slot_body(const unsigned char *base, struct kw_archive_access *access)
{
    uint32_t bytes, i, victim = 0;
    uint64_t estimate;
    struct slot *slot = NULL;
    if (!kw_archive_access_readable(access, base, 16) || (memcmp(base, "BIG4", 4) && memcmp(base, "BIGF", 4)))
        return NULL;
    bytes = big32(base + 12);
    kw_archive_profile_directory((uintptr_t)base, bytes, big32(base + 8));
    if (bytes > 1024u * 1024u)
        kw_archive_profile_count(KW_AP_DIRECTORY_CAP, 1);
    if (bytes < 16 || bytes > 1024u * 1024u || !kw_archive_access_readable(access, base, bytes))
        return NULL;
    kw_archive_profile_count(KW_AP_DIRECTORY_BYTES, bytes);
    estimate = (uint64_t)bytes * 4 + (uint64_t)big32(base + 8) * (2 * sizeof(uint32_t) + 3 * sizeof(struct kw_archive_entry)) +
               ((uint64_t)big32(base + 8) + 7) / 8;
    if (estimate > ARCHIVE_CACHE_LIMIT) {
        kw_archive_profile_count(KW_AP_MEMORY_CAP, 1);
        return NULL;
    }
    for (i = 0; i < ARCHIVE_CACHE_SLOTS; ++i) {
        if (slots[i].base == base) {
            slot = &slots[i];
            break;
        }
        if (!slots[i].base || slots[i].age < slots[victim].age)
            victim = i;
    }
    if (!slot)
        slot = &slots[victim];
    if (slot->base != base || slot->directory.bytes != bytes || !slot->directory.snapshot ||
        snapshot_differs(slot->directory.snapshot, base, bytes)) {
        kw_archive_profile_count(KW_AP_MISS, 1);
        if (slot->base && slot->base != base)
            kw_archive_profile_count(KW_AP_EVICT, 1);
        while (cache_cost - slot->cost + (size_t)estimate > ARCHIVE_CACHE_LIMIT) {
            struct slot *oldest = NULL;
            for (i = 0; i < ARCHIVE_CACHE_SLOTS; ++i)
                if (&slots[i] != slot && slots[i].base && (!oldest || slots[i].age < oldest->age))
                    oldest = &slots[i];
            if (!oldest)
                return NULL;
            kw_archive_profile_count(KW_AP_EVICT, 1);
            cache_cost -= oldest->cost;
            kw_archive_directory_destroy(&oldest->directory);
            kw_archive_index_destroy(&oldest->live_names);
            free(oldest->query_bits);
            memset(oldest, 0, sizeof(*oldest));
        }
        uint64_t build_begin = kw_archive_profile_begin();
        int built = kw_archive_directory_build(&slot->directory, base, bytes);
        kw_archive_profile_end(KW_AP_BUILD, build_begin);
        if (!built) {
            kw_archive_profile_count(KW_AP_BUILD_FAILED, 1);
            return NULL;
        }
        kw_archive_index_destroy(&slot->live_names);
        free(slot->query_bits);
        slot->query_bits = NULL;
        slot->query_ready = 0;
        slot->unsupported_live_names = 0;
        slot->normalization[0] = 0;
        cache_cost = cache_cost - slot->cost + (size_t)estimate;
        slot->cost = (size_t)estimate;
        slot->base = base;
        if (access)
            kw_archive_access_reset(access);
    } else
        kw_archive_profile_count(KW_AP_HIT, 1);
    slot->age = ++clock_tick;
    return slot;
}

static struct slot *directory_slot_access(const unsigned char *base, struct kw_archive_access *access)
{
    uint64_t begin = kw_archive_profile_begin();
    struct slot *value = directory_slot_body(base, access);
    kw_archive_profile_end(KW_AP_DIRECTORY, begin);
    return value;
}

static struct slot *directory_slot(const unsigned char *base)
{
    struct kw_archive_access access = {0};
    return directory_slot_access(base, &access);
}

/* The active iterator's normalization differs from the other engine lookup.
 * Build its index using the engine helper itself. Non-ASCII names and locale
 * changes fall back to the engine scan rather than assuming a code page. */
static void normalization_fingerprint(char fingerprint[96])
{
    for (unsigned i = 0; i < 95; ++i)
        fingerprint[i] = (char)(i + 32);
    fingerprint[95] = 0;
    live_normalize(fingerprint);
}
static int live_index(struct slot *slot, const char fingerprint[96], struct kw_archive_access *access)
{
    char local_fingerprint[96];
    struct kw_archive_entry *entries;
    char *names, *out;
    uint32_t i;
    int ok;
    if (slot->unsupported_live_names)
        return 0;
    if (!fingerprint) {
        if (access)
            kw_archive_access_reset(access);
        normalization_fingerprint(local_fingerprint);
        fingerprint = local_fingerprint;
    }
    if (slot->normalization[0] && !strcmp(slot->normalization, fingerprint))
        return 1;
    if (access)
        kw_archive_access_reset(access);
    entries = malloc((size_t)slot->directory.count * sizeof(*entries));
    names = malloc(slot->directory.bytes);
    if (!entries || !names) {
        free(entries);
        free(names);
        return 0;
    }
    out = names;
    for (i = 0; i < slot->directory.count; ++i) {
        const unsigned char *src = slot->directory.snapshot + slot->directory.records[i] + 8;
        size_t length = strlen((const char *)src) + 1;
        for (size_t j = 0; j + 1 < length; ++j)
            if (src[j] >= 128) {
                slot->unsupported_live_names = 1;
                free(entries);
                free(names);
                return 0;
            }
        memcpy(out, src, length);
        live_normalize(out);
        entries[i].name = out;
        entries[i].ordinal = i;
        out += length;
    }
    uint64_t build_begin = kw_archive_profile_begin();
    slot->query_ready = 0;
    ok = kw_archive_index_build(&slot->live_names, entries, slot->directory.count);
    kw_archive_profile_end(KW_AP_LIVE_BUILD, build_begin);
    if (ok)
        memcpy(slot->normalization, fingerprint, sizeof(slot->normalization));
    free(entries);
    free(names);
    return ok;
}

/* Repeated results of one pattern must not rescan the entire name-prefix range
 * to find the next native ordinal. Cache a compact set of matching ordinals.
 * The caller validates the complete directory before each reuse and invalidates
 * it on rebuild/normalizer changes. Native code still emits every result. */
static int live_cached_candidate(struct slot *slot, const char *pattern, int32_t previous, uint32_t *at, struct kw_archive_access *access)
{
    uint32_t words = (slot->directory.count + 31u) / 32u;
    if (!slot->query_bits) {
        if (access)
            kw_archive_access_reset(access);
        slot->query_bits = calloc(words, sizeof(*slot->query_bits));
        if (!slot->query_bits)
            return 0;
    }
    if (!slot->query_ready || strcmp(slot->query_pattern, pattern)) {
        uint64_t build_begin = kw_archive_profile_begin();
        size_t length = strlen(pattern), prefix = strcspn(pattern, "*?");
        if (length >= sizeof(slot->query_pattern))
            return 0;
        memset(slot->query_bits, 0, words * sizeof(*slot->query_bits));
        slot->query_matches = 0;
        size_t lo = 0, hi = slot->live_names.count;
        while (lo < hi) {
            size_t middle = lo + (hi - lo) / 2;
            if (strncmp(slot->live_names.entries[middle].name, pattern, prefix) < 0)
                lo = middle + 1;
            else
                hi = middle;
        }
        while (lo < slot->live_names.count && !strncmp(slot->live_names.entries[lo].name, pattern, prefix)) {
            const struct kw_archive_entry *entry = &slot->live_names.entries[lo++];
            if (access)
                kw_archive_access_reset(access);
            if (live_match(entry->name, pattern)) {
                slot->query_bits[entry->ordinal / 32u] |= UINT32_C(1) << (entry->ordinal % 32u);
                ++slot->query_matches;
            }
        }
        memcpy(slot->query_pattern, pattern, length + 1);
        slot->query_ready = 1;
        kw_archive_profile_end(KW_AP_QUERY_BUILD, build_begin);
    } else
        kw_archive_profile_count(KW_AP_QUERY_HIT, 1);
    uint32_t next = (uint32_t)(previous + 1);
    for (uint32_t word = next / 32u; word < words; ++word) {
        uint32_t bits = slot->query_bits[word];
        if (word == next / 32u)
            bits &= UINT32_MAX << (next % 32u);
        if (bits) {
            *at = word * 32u + (uint32_t)__builtin_ctz(bits);
            return 1;
        }
    }
    *at = slot->directory.count;
    return 1;
}
static int prepare_shadow(const uint32_t *cursor, uint32_t *copy)
{
    const uint32_t *node;
    const unsigned char *base;
    const char *pattern;
    struct slot *slot;
    if (!readable(cursor, 0x110) || !cursor[0]) {
        diagnostic_once(1, "invalid-cursor", 0, 0, 0);
        return 0;
    }
    pattern = (const char *)(cursor + 4);
    if (!memchr(pattern, 0, 256) || strchr(pattern, '*') || strchr(pattern, '?')) {
        diagnostic_once(2, "wildcard-or-long", 0, 0, 0);
        return 0;
    }
    node = (const uint32_t *)(uintptr_t)cursor[0];
    if (!readable(node, 24)) {
        diagnostic_once(4, "unreadable-node", 0, 0, 0);
        return 0;
    }
    if (!node[3] || node[3] != node[4] || node[5]) {
        diagnostic_once(8, "unsupported-node", node[3], node[4], node[5]);
        return 0;
    }
    base = (const unsigned char *)(uintptr_t)node[3];
    slot = directory_slot(base);
    if (!slot) {
        diagnostic_once(64, "directory-unavailable", 0, 0, 0);
        return 0;
    }
    memcpy(copy, cursor, 0x110);
    return kw_archive_prepare_cursor_snapshot(&slot->directory, pattern, (uint32_t)(uintptr_t)base, copy) == 1;
}
/* The active iterator stores its archive node at +0, the already-normalized
 * pattern at +4 and its ordinal cursor at +0x108. Use the engine's own
 * normalizer and matcher; the stock iterator still returns all metadata and
 * performs archive transitions. Unsupported or changing directories fall back. */
static volatile LONG live_preparing;
static int prepare_live_body(void *state, const void *original_state, const void *result)
{
    struct kw_archive_access access = {0};
    uint32_t initial[67], *cursor = state, *node;
    const unsigned char *base;
    const char *pattern;
    struct slot *slot;
    int32_t previous;
    uint32_t at = 0, count = 0, seen_count = 0;
    struct seen_node {
        uint32_t *node, next;
        const unsigned char *base;
    } seen[ARCHIVE_CACHE_SLOTS];
    if (!live_normalize || !live_match || !kw_archive_access_readable(&access, state, 0x10c)) {
        diagnostic_once(256, "live-state", 0, 0, 0);
        return 0;
    }
    memcpy(initial, state, sizeof(initial));
    pattern = (const char *)initial + 4;
    node = (uint32_t *)(uintptr_t)cursor[0];
    previous = (int32_t)cursor[66];
    if (!memchr(pattern, 0, 256))
        return 0;
    kw_archive_profile_query(pattern);
    /* An unfiltered listing cannot skip a native result. Leave it native;
     * filtered wildcard patterns still benefit from cached matching ordinals. */
    if (!*pattern || strspn(pattern, "*") == strlen(pattern)) {
        kw_archive_profile_count(KW_AP_UNFILTERED, 1);
        return 0;
    }
    if (native_query_preferred(original_state, cursor[0], pattern)) {
        kw_archive_profile_count(KW_AP_NATIVE_PREFERRED, 1);
        return 0;
    }
    char fingerprint[96], confirmation[96];
    kw_archive_access_reset(&access);
    normalization_fingerprint(fingerprint);
    kw_archive_profile_count(KW_AP_FILTERED, 1);
    for (;;) {
        if (seen_count == ARCHIVE_CACHE_SLOTS || !kw_archive_access_readable(&access, node, 24) || overlap(original_state, 0x10c, node, 24) ||
            overlap(result, 0x128, node, 24) || !node[3] || node[3] != node[4])
            return 0;
        for (uint32_t i = 0; i < seen_count; ++i)
            if (seen[i].node == node)
                return 0;
        base = (const unsigned char *)(uintptr_t)node[3];
        slot = directory_slot_access(base, &access);
        if (!slot || overlap(original_state, 0x10c, base, slot->directory.bytes) || overlap(result, 0x128, base, slot->directory.bytes) ||
            previous < -1 || !slot->directory.count || slot->directory.count > INT32_MAX ||
            (previous != -1 && (uint32_t)previous >= slot->directory.count))
            return 0;
        seen[seen_count++] = (struct seen_node){node, node[0], base};
        count = slot->directory.count;
        for (const unsigned char *p = (const unsigned char *)pattern; *p; ++p)
            if (*p >= 128)
                return 0;
        if (!live_index(slot, fingerprint, &access)) {
            if (slot->unsupported_live_names)
                prefer_native_query(original_state, (uint32_t)(uintptr_t)node, pattern);
            return 0;
        }
        if (!live_cached_candidate(slot, pattern, previous, &at, &access))
            return 0;
        /* Dense enumerations skip too little native work to repay validation.
         * Remember a stock-only choice, rather than weakening validation. */
        if ((uint64_t)slot->query_matches * 2 >= count) {
            prefer_native_query(original_state, (uint32_t)(uintptr_t)node, pattern);
            kw_archive_profile_count(KW_AP_NATIVE_PREFERRED, 1);
            return 0;
        }
        if (at < count || !seen[seen_count - 1].next)
            break;
        node = (uint32_t *)(uintptr_t)seen[seen_count - 1].next;
        previous = -1;
    }
    kw_archive_access_reset(&access);
    normalization_fingerprint(confirmation);
    if (strcmp(fingerprint, confirmation) || !kw_archive_access_readable(&access, state, sizeof(initial)) || memcmp(state, initial, sizeof(initial)))
        return 0;
    for (uint32_t i = 0; i < seen_count; ++i) {
        struct slot *current = NULL;
        if (!kw_archive_access_readable(&access, seen[i].node, 24) || seen[i].node[0] != seen[i].next ||
            seen[i].node[3] != (uint32_t)(uintptr_t)seen[i].base || seen[i].node[4] != seen[i].node[3])
            return 0;
        for (uint32_t j = 0; j < ARCHIVE_CACHE_SLOTS; ++j)
            if (slots[j].base == seen[i].base) {
                current = &slots[j];
                break;
            }
        if (!current || !kw_archive_access_readable(&access, seen[i].base, current->directory.bytes) ||
            snapshot_differs(current->directory.snapshot, seen[i].base, current->directory.bytes))
            return 0;
    }
    cursor[0] = (uint32_t)(uintptr_t)node;
    cursor[66] = (at < count ? at : count) - 1;
    return 1;
}
static int prepare_live(void *state, const void *original_state, const void *result)
{
    /* A native callback may reenter archive lookup while our recursive lock is
     * held. Nested requests stay native and must not evict in-use snapshots. */
    if (InterlockedCompareExchange(&live_preparing, 1, 0))
        return 0;
    int value = prepare_live_body(state, original_state, result);
    InterlockedExchange(&live_preparing, 0);
    return value;
}
static unsigned char live_hook(void *self, void *state, void *result)
{
    if (!hook_calls && InterlockedCompareExchange(&hook_calls, 1, 0) == 0)
        host_context->host->log(host_context->owner, "archive active iterator received first call");
    if (overlap(state, 0x10c, result, 0x128))
        return stock(self, state, result);
    if (active_mode == 2) {
        if (archive_try_lock()) {
            if (prepare_live(state, state, result)) {
                char message[96];
                ++indexed;
                if (indexed == 1 || !(indexed % 1024)) {
                    snprintf(message, sizeof(message), "archive active iterator indexed lookups=%lu", (unsigned long)indexed);
                    host_context->host->log(host_context->owner, message);
                }
            }
            LeaveCriticalSection(&lock);
        }
    } else if (readable(state, 0x10c) && readable(result, 0x128)) {
        uint32_t copy[67];
        unsigned char expected[0x128], shadow_result, observed;
        int checking = 0;
        memcpy(copy, state, sizeof(copy));
        memcpy(expected, result, sizeof(expected));
        if (archive_try_lock()) {
            if (prepare_live(copy, state, result)) {
                shadow_result = stock(self, copy, expected);
                checking = 1;
            }
            LeaveCriticalSection(&lock);
        } else
            diagnostic_once(4096, "live-lock-busy", 0, 0, 0);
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
static unsigned char __attribute__((fastcall)) shadow_hook_body(void *self, void *unused, void *state, void *result)
{
    uint32_t copy[68];
    unsigned char expected[0x128], observed;
    unsigned char shadow_result = 0;
    int checking = 0;
    (void)unused;
    if (active_mode == 3)
        return stock(self, state, result);
    if (live_iterator)
        return live_hook(self, state, result);
    if (!hook_calls && InterlockedCompareExchange(&hook_calls, 1, 0) == 0)
        host_context->host->log(host_context->owner, "archive hook received first iterator call");
    if (active_mode == 2) {
        if (archive_try_lock()) {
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
    if (readable(result, sizeof(expected)) && archive_try_lock()) {
        if (prepare_shadow((const uint32_t *)state, copy)) {
            memcpy(expected, result, sizeof(expected));
            shadow_result = stock(self, copy, expected);
            checking = 1;
        }
        LeaveCriticalSection(&lock);
    }
    observed = stock(self, state, result);
    if (checking && archive_try_lock()) {
        char message[128];
        ++compared;
        if (shadow_result != observed || memcmp(copy, state, 16) || memcmp(expected, result, sizeof(expected)))
            ++mismatches;
        if (mismatches || compared == 1 || !(compared % 1024)) {
            snprintf(message, sizeof(message), "archive shadow comparisons=%lu mismatches=%lu", (unsigned long)compared, (unsigned long)mismatches);
            host_context->host->log(host_context->owner, message);
        }
        LeaveCriticalSection(&lock);
    }
    return observed;
}
static unsigned char __attribute__((fastcall)) shadow_hook(void *self, void *unused, void *state, void *result)
{
    uint64_t begin = kw_archive_profile_begin();
    unsigned char value = shadow_hook_body(self, unused, state, result);
    kw_archive_profile_end(KW_AP_ITERATOR, begin);
    kw_archive_profile_poll(0);
    return value;
}
static const char *__attribute__((fastcall)) direct_hook_body(void *self, void *unused, const char *name, int32_t index, uint64_t *offset,
                                                              uint64_t *size, uint32_t *saved, int32_t *saved_index)
{

    const uint32_t *archive = self;
    const unsigned char *base;
    uint32_t ordinal = 0, record = 0;
    int supported = 0;
    (void)unused;
    /* The live engine's named getter already has its own lookup machinery.
     * Native Windows traces show our validation costing seconds while the
     * underlying getter costs milliseconds. Leave that implementation intact;
     * the alternate layout still uses the checked directory candidate. */
    if (active_mode == 3 || (live_iterator && active_mode == 2) || !name || index || InterlockedCompareExchange(&live_preparing, 0, 0))
        return direct_stock(self, name, index, offset, size, saved, saved_index);
    struct kw_archive_access access = {0};
    if (!direct_calls && InterlockedCompareExchange(&direct_calls, 1, 0) == 0) {
        char message[160];
        host_context->host->log(host_context->owner, "archive direct hook received first call");
        if (kw_archive_access_readable(&access, archive, 12)) {
            snprintf(message, sizeof(message), "archive direct first layout=%08lx/%08lx/%08lx index=%ld saved=%u/%u", (unsigned long)archive[0],
                     (unsigned long)archive[1], (unsigned long)archive[2], (long)index, saved != NULL, saved_index != NULL);
            host_context->host->log(host_context->owner, message);
        }
    }
    if (name && !direct_named_calls && InterlockedCompareExchange(&direct_named_calls, 1, 0) == 0 &&
        kw_archive_access_readable(&access, archive, 12)) {
        char message[160];
        snprintf(message, sizeof(message), "archive direct first named layout=%08lx/%08lx/%08lx index=%ld saved=%u/%u", (unsigned long)archive[0],
                 (unsigned long)archive[1], (unsigned long)archive[2], (long)index, saved != NULL, saved_index != NULL);
        host_context->host->log(host_context->owner, message);
    }
    kw_archive_access_reset(&access);
    /* The common file-open path asks for a name without iterator cache state.
     * Other calls retain the exact native path and side effects. */
    if (name && !index && kw_archive_access_readable(&access, archive, 12) && archive[0] && archive[0] == archive[1] &&
        (!archive[2] || active_mode == 1) && kw_archive_access_readable(&access, name, 260) && memchr(name, 0, 260) &&
        (!saved || kw_archive_access_readable(&access, saved, 4)) && (!saved_index || kw_archive_access_readable(&access, saved_index, 4)) &&
        !overlap(saved, 4, saved_index, 4) && !overlap(saved, 4, offset, 8) && !overlap(saved, 4, size, 8) && !overlap(saved_index, 4, offset, 8) &&
        !overlap(saved_index, 4, size, 8) && !overlap(offset, 8, size, 8) && !overlap(offset, 8, name, strlen(name) + 1) &&
        !overlap(size, 8, name, strlen(name) + 1) && !overlap(saved, 4, name, strlen(name) + 1) && !overlap(saved_index, 4, name, strlen(name) + 1) &&
        archive_try_lock()) {
        struct slot *slot;
        base = (const unsigned char *)(uintptr_t)archive[0];
        slot = directory_slot_access(base, &access);
        if (!slot)
            diagnostic_once(128, "direct-directory-unavailable", archive[0], archive[1], archive[2]);
        if (slot && kw_archive_directory_direct_snapshot(&slot->directory, name, &ordinal, &record) == 1 && (uintptr_t)base <= UINT32_MAX - record &&
            ordinal <= INT32_MAX && !overlap(saved, 4, archive, 12) && !overlap(saved_index, 4, archive, 12) &&
            !overlap(saved, 4, base, slot->directory.bytes) && !overlap(saved_index, 4, base, slot->directory.bytes) &&
            !overlap(offset, 8, archive, 12) && !overlap(size, 8, archive, 12) && !overlap(offset, 8, base, slot->directory.bytes) &&
            !overlap(size, 8, base, slot->directory.bytes))
            supported = 1;
        LeaveCriticalSection(&lock);
        if (supported) {
            uint32_t cached = (uint32_t)(uintptr_t)base + record;
            int32_t cached_index = (int32_t)ordinal;
            if (active_mode == 2) {
                const char *result = direct_stock(self, name, cached_index, offset, size, &cached, &cached_index);
                if (saved)
                    *saved = cached;
                if (saved_index)
                    *saved_index = cached_index;
                if (!direct_indexed_once && InterlockedCompareExchange(&direct_indexed_once, 1, 0) == 0)
                    host_context->host->log(host_context->owner, "archive direct indexed first lookup");
                return result;
            }
            {
                uint64_t shadow_offset = 0, shadow_size = 0;
                uint32_t shadow_archive[3] = {archive[0], archive[1], 0};
                const char *shadow = direct_stock(shadow_archive, name, cached_index, offset ? &shadow_offset : NULL, size ? &shadow_size : NULL,
                                                  &cached, &cached_index);
                const char *result = direct_stock(self, name, index, offset, size, saved, saved_index);
                if (archive_try_lock()) {
                    char message[128];
                    ++compared;
                    if (shadow != result || (offset && shadow_offset != *offset) || (size && shadow_size != *size) || (saved && cached != *saved) ||
                        (saved_index && cached_index != *saved_index))
                        ++mismatches;
                    if (mismatches || compared == 1 || !(compared % 1024)) {
                        snprintf(message, sizeof(message), "archive direct shadow comparisons=%lu mismatches=%lu", (unsigned long)compared,
                                 (unsigned long)mismatches);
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
static const char *__attribute__((fastcall)) direct_hook(void *self, void *unused, const char *name, int32_t index, uint64_t *offset, uint64_t *size,
                                                         uint32_t *saved, int32_t *saved_index)
{
    uint64_t begin = kw_archive_profile_begin();
    const char *value = direct_hook_body(self, unused, name, index, offset, size, saved, saved_index);
    kw_archive_profile_end(KW_AP_DIRECT, begin);
    kw_archive_profile_poll(0);
    return value;
}
/* The native iterator calls the ordinal getter extremely often. These cases
 * never use our named-lookup candidate, so preserve their ABI and jump straight
 * to the native trampoline without entering the C validation path. Diagnostic
 * and shadow modes retain their instrumented C entry. No engine bytes live here. */
#if defined(__MINGW32__)
#define ARCHIVE_ASM_SYMBOL(name) "_" #name
#else
#define ARCHIVE_ASM_SYMBOL(name) #name
#endif
static void __attribute__((naked)) direct_native_entry(void)
{
    __asm__ volatile("cmpl $0,4(%esp)\n\tje 1f\n\tcmpl $0,8(%esp)\n\tjne 1f\n\t"
                     "jmp *" ARCHIVE_ASM_SYMBOL(direct_slow_entry) "\n\t"
                                                                   "1: jmp *" ARCHIVE_ASM_SYMBOL(direct_target) "\n\t");
}
#undef ARCHIVE_ASM_SYMBOL
static int executable_span(const struct kwf_context *ctx, uintptr_t address, size_t length)
{
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)ctx->game_image;
    const IMAGE_NT_HEADERS32 *nt = (const IMAGE_NT_HEADERS32 *)(ctx->game_image + (uint32_t)dos->e_lfanew);
    const IMAGE_SECTION_HEADER *sections = IMAGE_FIRST_SECTION(nt);
    if (address < ctx->game_image || address - ctx->game_image > ctx->game_image_size || length > ctx->game_image_size - (address - ctx->game_image))
        return 0;
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        uintptr_t relative = address - ctx->game_image;
        if (!(sections[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) || relative < sections[i].VirtualAddress)
            continue;
        relative -= sections[i].VirtualAddress;
        if (relative <= sections[i].Misc.VirtualSize && length <= sections[i].Misc.VirtualSize - relative)
            return readable((const void *)address, length);
    }
    return 0;
}
static int resolve_live_helpers(const struct kwf_context *ctx, uintptr_t candidate)
{
    static const unsigned char normalize_prefix[] = {0x56, 0x57, 0x8b, 0x7c, 0x24, 0x0c, 0x80, 0x3f, 0x00, 0x8b, 0xf7, 0x74};
    static const unsigned char match_prefix[] = {0x55, 0x8b, 0xec, 0x51, 0x53, 0x57, 0x8b, 0x7d, 0x08, 0x8b, 0xc7, 0x8d};
    int32_t a, b;
    uintptr_t normalizer, matcher;
    if (!executable_span(ctx, candidate, 0xa1))
        return 0;
    memcpy(&a, (const void *)(candidate + 0x8d), 4);
    memcpy(&b, (const void *)(candidate + 0x9d), 4);
    normalizer = (uint32_t)(candidate + 0x91) + (uint32_t)a;
    matcher = (uint32_t)(candidate + 0xa1) + (uint32_t)b;
    if (!executable_span(ctx, normalizer, sizeof(normalize_prefix)) || !executable_span(ctx, matcher, sizeof(match_prefix)) ||
        memcmp((const void *)normalizer, normalize_prefix, sizeof(normalize_prefix)) ||
        memcmp((const void *)matcher, match_prefix, sizeof(match_prefix)))
        return 0;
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
    if ((mode != 1 && mode != 2 && mode != 3) || sizeof(void *) != 4 || !ctx->root_directory || ctx->game_image_size < sizeof(*nt))
        return;
    /* Recheck during prepare as well: the filesystem may have changed since
     * the early probe, or a loader without the optional probe may call us. */
    if (early_upstream_conflict || upstream_conflict(ctx)) {
        ctx->host->log(ctx->owner, "archive hook disabled: possible kw-unchained installation");
        return;
    }
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || (uint32_t)dos->e_lfanew > ctx->game_image_size - sizeof(*nt))
        return;
    nt = (IMAGE_NT_HEADERS32 *)(ctx->game_image + (uint32_t)dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        return;
    section = IMAGE_FIRST_SECTION(nt);
    if ((uintptr_t)section < ctx->game_image || (uintptr_t)section - ctx->game_image > ctx->game_image_size ||
        nt->FileHeader.NumberOfSections > (ctx->game_image_size - ((uintptr_t)section - ctx->game_image)) / sizeof(*section))
        return;
    for (i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        size_t at;
        uint32_t start = section[i].VirtualAddress, size = section[i].Misc.VirtualSize;
        if (!(section[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) || start > ctx->game_image_size || size > ctx->game_image_size - start)
            continue;
        int result;
        result = kw_archive_live_findnext_locate((const uint8_t *)(ctx->game_image + start), size, &at);
        if (result < 0)
            live_matches = 2;
        if (result == 1) {
            live_found = start + at;
            ++live_matches;
        }
        result = kw_archive_findnext_locate((const uint8_t *)(ctx->game_image + start), size, &at);
        if (result < 0)
            matches = 2;
        if (result == 1) {
            found = start + at;
            ++matches;
        }
        result = kw_archive_direct_locate((const uint8_t *)(ctx->game_image + start), size, &at);
        if (result < 0)
            direct_matches = 2;
        if (result == 1) {
            direct_found = start + at;
            ++direct_matches;
        }
    }
    if (live_matches == 1 && live_found <= ctx->game_image_size - 0xa1 && resolve_live_helpers(ctx, ctx->game_image + live_found)) {
        site = ctx->game_image + live_found;
        live_iterator = 1;
    } else if (matches == 1 && found <= ctx->game_image_size - sizeof(original)) {
        site = ctx->game_image + found;
        live_iterator = 0;
    }
    if (site) {
        memcpy(original, (const void *)site, sizeof(original));
        if (ctx->host->reserve(ctx->owner, site, sizeof(original)) != KWF_OK)
            site = 0;
    }
    /* With live acceleration, an uninstrumented build need not touch the
     * native getter at all. Diagnostics retain a forwarding observer only. */
    if (live_iterator && mode == 2)
        ctx->host->log(ctx->owner, "archive live named getter retained: native lookup avoids redundant validation");
    if (!(live_iterator && mode == 2 && !kw_archive_profile_enabled()) && direct_matches == 1 &&
        direct_found <= ctx->game_image_size - sizeof(direct_original)) {
        direct_site = ctx->game_image + direct_found;
        memcpy(direct_original, (const void *)direct_site, sizeof(direct_original));
        if (ctx->host->reserve(ctx->owner, direct_site, sizeof(direct_original)) != KWF_OK)
            direct_site = 0;
    }
    if (!site && !direct_site)
        return;
    host_context = ctx;
    active_mode = mode;
    if (mode == 3)
        ctx->host->log(ctx->owner, "archive diagnostics observer: stock lookups only, no index candidates");
    if (site)
        ctx->host->log(ctx->owner, live_iterator ? "active archive iterator located" : "alternate archive iterator located");
    ctx->host->log(ctx->owner, mode == 3   ? "archive observer hook reserved; no index candidates applied"
                               : mode == 1 ? "archive shadow hook reserved; original results remain authoritative"
                                           : "experimental archive index hook reserved; stock iterator completes each lookup");
}
void kw_archive_shadow_activate(void)
{
    unsigned char *trampoline, replacement[9] = {0xe9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90};
    uint32_t relative;
    DWORD old;
    if (!site && !direct_site)
        return;
    InitializeCriticalSection(&lock);
    if (!site)
        goto direct_install;
    trampoline = VirtualAlloc(NULL, 14, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!trampoline) {
        site = 0;
        goto direct_install;
    }
    memcpy(trampoline, original, 9);
    trampoline[9] = 0xe9;
    relative = (uint32_t)(site + 9) - (uint32_t)(uintptr_t)(trampoline + 14);
    memcpy(trampoline + 10, &relative, 4);
    if (!VirtualProtect(trampoline, 14, PAGE_EXECUTE_READ, &old)) {
        VirtualFree(trampoline, 0, MEM_RELEASE);
        site = 0;
        goto direct_install;
    }
    FlushInstructionCache(GetCurrentProcess(), trampoline, 14);
    stock_target = (iterator_fn)(void *)trampoline;
    relative = (uint32_t)(uintptr_t)shadow_hook - (uint32_t)(site + 5);
    memcpy(replacement + 1, &relative, 4);
    if (host_context->host->write(host_context->owner, site, original, replacement, sizeof(replacement)) != KWF_OK) {
        VirtualFree(trampoline, 0, MEM_RELEASE);
        stock_target = NULL;
        site = 0;
        host_context->host->log(host_context->owner, "archive shadow hook conflict; original retained");
    }
direct_install:
    if (direct_site) {
        unsigned char *direct_stub = VirtualAlloc(NULL, 14, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!direct_stub) {
            direct_site = 0;
            return;
        }
        memcpy(direct_stub, direct_original, 9);
        direct_stub[9] = 0xe9;
        relative = (uint32_t)(direct_site + 9) - (uint32_t)(uintptr_t)(direct_stub + 14);
        memcpy(direct_stub + 10, &relative, 4);
        if (!VirtualProtect(direct_stub, 14, PAGE_EXECUTE_READ, &old)) {
            VirtualFree(direct_stub, 0, MEM_RELEASE);
            direct_site = 0;
            return;
        }
        FlushInstructionCache(GetCurrentProcess(), direct_stub, 14);
        direct_target = (direct_fn)(void *)direct_stub;
        direct_slow_entry = (void *)direct_hook;
        uintptr_t target = active_mode == 2 && !kw_archive_profile_enabled() ? (uintptr_t)direct_native_entry : (uintptr_t)direct_hook;
        relative = (uint32_t)target - (uint32_t)(direct_site + 5);
        memcpy(replacement + 1, &relative, 4);
        if (host_context->host->write(host_context->owner, direct_site, direct_original, replacement, sizeof(replacement)) != KWF_OK) {
            VirtualFree(direct_stub, 0, MEM_RELEASE);
            direct_target = NULL;
            direct_site = 0;
            host_context->host->log(host_context->owner, "archive direct hook conflict; original retained");
        } else
            host_context->host->log(host_context->owner, "archive direct hook active");
    }
}
void kw_archive_shadow_verify(void)
{
    uint32_t relative;
    unsigned char expected[5] = {0xe9, 0, 0, 0, 0};
    if (!site || verify_once || InterlockedCompareExchange(&verify_once, 1, 0))
        return;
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
    host_context->host->log(host_context->owner, !memcmp((const void *)site, expected, sizeof(expected))
                                                     ? "archive hook remains installed at first pacing wait"
                                                     : "archive hook changed after activation; acceleration may be bypassed");
}
