/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin */
#include "../src/implementation/archive_shadow.c"
#include <assert.h>
static unsigned match_calls, normalize_calls;
static unsigned mutation, alternate_case, fingerprint_seen;
static unsigned char *callback_archive;
static uint32_t *callback_node, *callback_state;
static void __cdecl normalize_name(char *s)
{
    ++normalize_calls;
    if (strlen(s) == 95 && s[0] == ' ')
        ++fingerprint_seen;
    unsigned action = fingerprint_seen >= 2 ? mutation : 0;
    if (action && action <= 5)
        mutation = 0;
    if (action == 1)
        callback_archive[24] ^= 1;
    if (action == 2) {
        DWORD old;
        assert(VirtualProtect(callback_archive, 4096, PAGE_NOACCESS, &old));
    }
    if (action == 3)
        callback_node[0] = (uint32_t)(uintptr_t)callback_node;
    if (action == 4)
        callback_state[66] = 0;
    if (action == 5)
        assert(!prepare_live(callback_state, callback_state, NULL));
    for (; *s; ++s)
        if (*s == 'a' && alternate_case)
            *s = '@';
        else if (*s >= 'a' && *s <= 'z')
            *s -= 'a' - 'A';
}
static unsigned char __cdecl match_name(const char *name, const char *pattern)
{
    ++match_calls;
    if (mutation == 6) {
        mutation = 0;
        alternate_case = 1;
    }
    while (*pattern && *pattern != '*') {
        if (!*name || (*pattern != '?' && *name != *pattern))
            return 0;
        ++pattern;
        ++name;
    }
    return *pattern == '*' || !*name;
}
static void be32(unsigned char *p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}
int main(void)
{
    unsigned char bytes[256] = "BIG4";
    const char *names[] = {"d/b", "other", "d/a", "d/b", "d/last"};
    uint32_t used = 16;
    for (unsigned i = 0; i < 5; ++i) {
        be32(bytes + used, 100 + i);
        be32(bytes + used + 4, 10 + i);
        strcpy((char *)bytes + used + 8, names[i]);
        used += (uint32_t)strlen(names[i]) + 9;
    }
    be32(bytes + 4, used);
    be32(bytes + 8, 5);
    be32(bytes + 12, used);
    struct slot value = {0};
    live_normalize = normalize_name;
    live_match = match_name;
    assert(kw_archive_directory_build(&value.directory, bytes, used) && live_index(&value, NULL, NULL));
    const uint32_t expected[] = {0, 2, 3, 4, 5};
    int32_t previous = -1;
    unsigned built_calls = 0;
    for (unsigned i = 0; i < 5; ++i) {
        uint32_t at;
        assert(live_cached_candidate(&value, "D/*", previous, &at, NULL) && at == expected[i]);
        if (!i)
            built_calls = match_calls;
        else
            assert(match_calls == built_calls);
        previous = (int32_t)at;
    }
    uint32_t at;
    assert(live_cached_candidate(&value, "D/A", -1, &at, NULL) && at == 2 && match_calls > built_calls);
    assert(live_cached_candidate(&value, "MISSING", -1, &at, NULL) && at == 5);
    value.normalization[0] = 0; /* Force the same invalidation path as a changed native case mapping. */
    assert(live_index(&value, NULL, NULL) && !value.query_ready);
    assert(live_cached_candidate(&value, "D/*", -1, &at, NULL) && at == 0);
    uint32_t ordinal, record;
    assert(kw_archive_directory_direct_snapshot(&value.directory, "D/B", &ordinal, &record) == 1 && ordinal == 0);
    bytes[20] ^= 1;
    assert(kw_archive_directory_direct(&value.directory, bytes, used, "D/B", &ordinal, &record) == -1);
    kw_archive_directory_destroy(&value.directory);
    kw_archive_index_destroy(&value.live_names);
    free(value.query_bits);
    struct slot unsupported = {0};
    bytes[24] = 0x80;
    assert(kw_archive_directory_build(&unsupported.directory, bytes, used));
    assert(!live_index(&unsupported, NULL, NULL) && unsupported.unsupported_live_names);
    unsigned prior_normalize = normalize_calls;
    assert(!live_index(&unsupported, NULL, NULL) && normalize_calls == prior_normalize);
    kw_archive_directory_destroy(&unsupported.directory);
    kw_archive_index_destroy(&unsupported.live_names);
    /* Native callbacks run between validation phases. Their changes must cause
     * fallback before our cursor write, including a newly inaccessible page. */
    unsigned char *raw = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    assert(raw);
    memcpy(raw, bytes, used);
    raw[24] = 'd';
    uint32_t node[6] = {0, 0, 0, (uint32_t)(uintptr_t)raw, (uint32_t)(uintptr_t)raw, 0};
    uint32_t state[67] = {0}, expected_state[67];
    unsigned char result[0x128] = {0};
    callback_archive = raw;
    callback_node = node;
    callback_state = state;
    for (unsigned action = 0; action <= 6; ++action) {
        memset(state, 0, sizeof(state));
        state[0] = (uint32_t)(uintptr_t)node;
        state[66] = UINT32_MAX;
        strcpy((char *)state + 4, action == 6 ? "D/B" : "D/A");
        memcpy(expected_state, state, sizeof(state));
        mutation = action;
        fingerprint_seen = 0;
        unsigned before = normalize_calls;
        int prepared = prepare_live(state, state, result);
        if (action == 0 || action == 5) {
            assert(prepared && state[0] == expected_state[0] && state[66] == 1);
            if (action == 5)
                assert(normalize_calls - before == 2); /* one fingerprint and one confirmation */
        } else {
            if (action == 4)
                expected_state[66] = 0; /* preserve the callback's change */
            assert(!prepared && !memcmp(state, expected_state, sizeof(state)));
        }
        assert(!live_preparing);
        if (action == 1)
            raw[24] ^= 1;
        if (action == 2) {
            DWORD old;
            assert(VirtualProtect(raw, 4096, PAGE_READWRITE, &old));
        }
        node[0] = 0;
        alternate_case = 0;
    }
    VirtualFree(raw, 0, MEM_RELEASE);
    puts(
        "PASS query ordinal cache: native order, duplicate names, successive results without rematching, pattern/case invalidation and checked mutation refusal");
    puts(
        "PASS batched validation rejects callback mutation, revoked access, changed links/cursors and normalization drift; nested lookup stays native");
    return 0;
}
