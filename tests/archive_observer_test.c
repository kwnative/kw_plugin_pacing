/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin */
#include "../src/implementation/archive_shadow.c"
#include <assert.h>
static unsigned iterated, opened;
static const char *expected_name;
static int32_t expected_index = 42;
static unsigned char __attribute__((thiscall)) fake_iterator(void *self, void *state, void *result)
{
    assert(self == (void *)1 && state == (void *)2 && result == (void *)3);
    ++iterated;
    SetLastError(777);
    return 91;
}
static const char *__attribute__((thiscall)) fake_direct(void *self, const char *name, int32_t index, uint64_t *offset, uint64_t *size,
                                                       uint32_t *saved, int32_t *saved_index)
{
    assert(self == (void *)1 && name == expected_name && index == expected_index);
    *offset = 123; *size = 456; *saved = 789; *saved_index = 10;
    ++opened;
    SetLastError(778);
    return "native result";
}
int main(void)
{
    active_mode = 3;
    live_iterator = 1;
    stock_target = fake_iterator;
    direct_target = fake_direct;
    assert(shadow_hook((void *)1, NULL, (void *)2, (void *)3) == 91 && iterated == 1 && GetLastError() == 777);
    uint64_t offset = 0, size = 0;
    uint32_t saved = 0; int32_t index = 0;
    const char *value = direct_hook((void *)1, NULL, NULL, 42, &offset, &size, &saved, &index);
    assert(value && !strcmp(value, "native result") && opened == 1 && GetLastError() == 778 && offset == 123 && size == 456 &&
           saved == 789 && index == 10);
    assert(!cache_cost && !indexed);
    /* Deliberately non-readable addresses: the live native getter owns these
     * arguments, and the observer must not inspect them before forwarding. */
    active_mode = 2;
    expected_name = (const char *)1;
    expected_index = 0;
    for (unsigned i = 0; i < 10000; ++i) {
        value = direct_hook((void *)1, NULL, expected_name, 0, &offset, &size, &saved, &index);
        assert(value && !strcmp(value, "native result") && GetLastError() == 778);
    }
    assert(opened == 10001 && !cache_cost && !indexed && !direct_calls && !direct_named_calls);
    puts("PASS stock archive observer forwards arguments, return values, output state and LastError without candidate traversal");
    puts("PASS live indexed direct observer forwards 10000 calls without inspecting native arguments");
    return 0;
}
