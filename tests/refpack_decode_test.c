/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#include "../src/implementation/refpack_decode.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void)
{
    const unsigned char encoded[] = {0x10, 0xfb, 0, 0, 10, 0xe0, 'a', 'b', 'c', 'd', 0x0c, 3, 0xfc};
    unsigned char output[16];
    memset(output, 0xa5, sizeof(output));
    assert(kw_refpack_decode_blocks(encoded, sizeof(encoded), output, 10));
    assert(!memcmp(output, "abcdabcdab", 10) && output[10] == 0xa5);
#ifdef KW_REFPACK_RESEARCH
    memset(output, 0xa5, sizeof(output));
    assert(kw_refpack_decode_scratch(encoded, sizeof(encoded), output, 10));
    assert(!memcmp(output, "abcdabcdab", 10) && output[10] == 0xa5);
#endif
    for (size_t n = 0; n < sizeof(encoded); ++n) {
        memset(output, 0xa5, sizeof(output));
        assert(!kw_refpack_decode_blocks(encoded, n, output, 10));
        for (size_t i = 0; i < sizeof(output); ++i) assert(output[i] == 0xa5);
#ifdef KW_REFPACK_RESEARCH
        assert(!kw_refpack_decode_scratch(encoded, n, output, 10));
        for (size_t i = 0; i < sizeof(output); ++i) assert(output[i] == 0xa5);
#endif
    }
    memset(output, 0xa5, sizeof(output));
    assert(!kw_refpack_decode_blocks(encoded, sizeof(encoded), output, 9));
    assert(!kw_refpack_decode_blocks(output, sizeof(output), output + 1, 10));
    assert(!kw_refpack_decode_blocks(NULL, 10, output, 10));
    assert(!kw_refpack_decode_blocks((const unsigned char *)(UINTPTR_MAX - 3), 8, output, 10));
    for (size_t i = 0; i < sizeof(output); ++i) assert(output[i] == 0xa5);
    {
        unsigned char stream[5 + 1 + 64 + 3 + 1], actual[144], expected[144];
        for (unsigned count = 3; count < 64; ++count) {
            for (unsigned distance = 1; distance <= 64; ++distance) {
                size_t p = 0;
                stream[p++] = 0x10; stream[p++] = 0xfb; stream[p++] = 0; stream[p++] = 0;
                stream[p++] = (unsigned char)(64 + count); stream[p++] = 0xef;
                for (unsigned i = 0; i < 64; ++i) stream[p++] = expected[i] = (unsigned char)(i * 3 + 1);
                if (count <= 10) {
                    stream[p++] = (unsigned char)((count - 3) << 2);
                    stream[p++] = (unsigned char)(distance - 1);
                } else {
                    stream[p++] = (unsigned char)(0x80 | (count - 4));
                    stream[p++] = 0; stream[p++] = (unsigned char)(distance - 1);
                }
                stream[p++] = 0xfc;
                for (unsigned i = 0; i < count; ++i) expected[64 + i] = expected[64 + i - distance];
                memset(actual, 0xa5, sizeof(actual));
                assert(kw_refpack_decode_blocks(stream, p, actual, 64 + count));
                assert(!memcmp(actual, expected, 64 + count));
                assert(actual[64 + count] == 0xa5);
            }
        }
    }
    {
        uint32_t seed = 0x982fe123u;
        unsigned char mutated[sizeof(encoded)], guarded[18];
        for (unsigned trial = 0; trial < 20000; ++trial) {
            size_t length;
            memcpy(mutated, encoded, sizeof(mutated));
            seed = seed * 1664525u + 1013904223u;
            length = seed % (sizeof(mutated) + 1);
            for (unsigned edit = 0; edit < 3; ++edit) {
                size_t position;
                seed = seed * 1664525u + 1013904223u;
                position = 5 + seed % (sizeof(mutated) - 5);
                seed = seed * 1664525u + 1013904223u;
                mutated[position] = (unsigned char)(seed >> 24);
            }
            memset(guarded, 0xa5, sizeof(guarded));
            if (!kw_refpack_decode_blocks(mutated, length, guarded + 1, 10)) {
                for (size_t i = 0; i < sizeof(guarded); ++i) assert(guarded[i] == 0xa5);
            }
            assert(guarded[0] == 0xa5);
            for (size_t i = 11; i < sizeof(guarded); ++i) assert(guarded[i] == 0xa5);
        }
    }
#if (defined(__i386__) || defined(__x86_64__)) && defined(__GNUC__)
    if (__builtin_cpu_supports("sse2")) {
        unsigned char long_input[80] = {0x10, 0xfb, 0, 1, 4, 0xef}, scalar[260], vector[260];
        for (unsigned i = 0; i < 64; ++i) long_input[6 + i] = (unsigned char)(i + 1);
        long_input[70] = 0xc0; long_input[71] = 0; long_input[72] = 63; long_input[73] = 187;
        long_input[74] = 0xe0; long_input[75] = 1; long_input[76] = 2; long_input[77] = 3; long_input[78] = 4;
        long_input[79] = 0xfc;
        kw_refpack_set_sse2(0);
        assert(kw_refpack_decode_blocks(long_input, sizeof(long_input), scalar, sizeof(scalar)));
        kw_refpack_set_sse2(1);
        assert(kw_refpack_decode_blocks(long_input, sizeof(long_input), vector, sizeof(vector)));
        assert(!memcmp(scalar, vector, sizeof(scalar)) && !memcmp(vector, vector + 64, 64));
        if (__builtin_cpu_supports("avx2")) {
            kw_refpack_set_avx2(1);
            assert(kw_refpack_decode_blocks(long_input, sizeof(long_input), vector, sizeof(vector)));
            assert(!memcmp(scalar, vector, sizeof(scalar)));
            kw_refpack_set_avx2(0);
        }
        kw_refpack_set_sse2(0);
    }
#endif
#if UINTPTR_MAX == UINT32_MAX
    {
        uint32_t state[28] = {0}, before[28];
        unsigned char scratch[16];
        state[5] = sizeof(encoded); state[6] = sizeof(output);
        state[10] = state[12] = (uint32_t)(uintptr_t)encoded;
        state[11] = state[13] = (uint32_t)(uintptr_t)output;
        memcpy(before, state, sizeof(state));
        assert(kw_refpack_try_whole(state, encoded, sizeof(encoded), output, sizeof(output)));
        before[6] -= 10; before[8] = 10; before[13] += 10;
        assert(!memcmp(state, before, sizeof(state)) && !memcmp(output, "abcdabcdab", 10));
        memcpy(state, before, sizeof(state));
        state[6] = sizeof(output); state[8] = 0; state[13] = state[11];
        memset(output, 0xa5, sizeof(output));
        assert(kw_refpack_try_whole_scratch(state, encoded, sizeof(encoded), output, sizeof(output), scratch, sizeof(scratch)));
        assert(!memcmp(output, "abcdabcdab", 10) && output[10] == 0xa5);
        state[5] = sizeof(encoded) - 1; state[6] = sizeof(output); state[8] = 0; state[13] = state[11];
        memcpy(before, state, sizeof(state)); memset(output, 0xa5, sizeof(output));
        assert(!kw_refpack_try_whole_scratch(state, encoded, sizeof(encoded) - 1, output, sizeof(output), scratch, sizeof(scratch)));
        assert(!memcmp(state, before, sizeof(state)));
        for (size_t i = 0; i < sizeof(output); ++i) assert(output[i] == 0xa5);
        state[5] = sizeof(encoded); state[6] = sizeof(output); state[8] = 0; state[13] = state[11];
        assert(!kw_refpack_try_whole_scratch(state, encoded, sizeof(encoded), output, sizeof(output), output, sizeof(output)));
        memset(output, 0xa5, sizeof(output));
        state[14] = 1;
        memcpy(before, state, sizeof(state));
        assert(!kw_refpack_try_whole(state, encoded, sizeof(encoded), output, sizeof(output)));
        assert(!memcmp(state, before, sizeof(state)));
        for (size_t i = 0; i < sizeof(output); ++i) assert(output[i] == 0xa5);
    }
    {
        uint32_t state[28] = {0}, before[28];
        unsigned char *ring = calloc(1, 65536);
        const unsigned char input[] = {'a', 'b', 'c', 'd'};
        assert(ring);
        state[5] = sizeof(input); state[6] = sizeof(output);
        state[12] = (uint32_t)(uintptr_t)input; state[13] = (uint32_t)(uintptr_t)output;
        state[14] = 11; state[15] = 2; state[17] = 32; state[18] = sizeof(input);
        state[21] = state[22] = (uint32_t)(uintptr_t)ring; state[26] = 65536;
        assert(kw_refpack_try_stream_literals(state, input, sizeof(input), ring, 65536, output, sizeof(output)));
        assert(!memcmp(ring, input, sizeof(input)) && state[14] == 2 && state[24] == 4 && state[18] == 0);
        memcpy(before, state, sizeof(state));
        assert(!kw_refpack_try_stream_literals(state, input, sizeof(input), ring, 65536, output, sizeof(output)));
        assert(!memcmp(state, before, sizeof(state)));
        free(ring);
    }
    {
        uint32_t state[28] = {0}, before[28];
        unsigned char *ring = calloc(1, 65536);
        const unsigned char commands[] = {0xe0, 'a', 'b', 'c', 'd', 0x04, 0x03, 0xfc};
        assert(ring);
        state[5] = sizeof(commands); state[6] = sizeof(output); state[12] = (uint32_t)(uintptr_t)commands;
        state[13] = (uint32_t)(uintptr_t)output; state[14] = 2; state[17] = 8;
        state[21] = state[22] = (uint32_t)(uintptr_t)ring; state[26] = 65536;
        assert(kw_refpack_try_stream_commands(state, commands, sizeof(commands), ring, 65536, output, sizeof(output)));
        assert(state[14] == 2 && state[24] == 8 && state[5] == 1 && state[19] == 0x0403 && !memcmp(ring, "abcdabcd", 8));
        memcpy(before, state, sizeof(state));
        assert(!kw_refpack_try_stream_commands(state, commands + 7, 1, ring, 65536, output, sizeof(output)));
        assert(!memcmp(state, before, sizeof(state)));
        free(ring);
    }
    {
        uint32_t state[28] = {0}, before[28];
        unsigned char *ring = calloc(1, 65536);
        const unsigned char suffix[] = {3};
        assert(ring);
        memcpy(ring, "abcd", 4);
        state[5] = sizeof(suffix); state[6] = sizeof(output); state[12] = (uint32_t)(uintptr_t)suffix;
        state[13] = (uint32_t)(uintptr_t)output; state[14] = 4; state[15] = 5; state[16] = 1; state[17] = 8;
        state[19] = 4; state[21] = (uint32_t)(uintptr_t)ring; state[22] = state[21] + 4;
        state[24] = 4; state[26] = 65536;
        assert(kw_refpack_try_stream_header(state, suffix, sizeof(suffix)));
        assert(state[14] == 8 && state[19] == 0x0403 && state[5] == 0);
        assert(kw_refpack_try_stream_pending_copy(state, ring, 65536, output, sizeof(output)));
        assert(state[14] == 2 && state[24] == 8 && !memcmp(ring, "abcdabcd", 8));
        memcpy(before, state, sizeof(state));
        assert(!kw_refpack_try_stream_pending_copy(state, ring, 65536, output, sizeof(output)));
        assert(!memcmp(state, before, sizeof(state)));
        free(ring);
    }
    {
        uint32_t state[28] = {0}, before[28];
        unsigned char *ring = calloc(1, 65536);
        int status = -1;
        assert(ring);
        ring[65534] = 'a'; ring[65535] = 'b'; ring[0] = 'c'; ring[1] = 'd';
        state[6] = 2; state[13] = (uint32_t)(uintptr_t)output; state[14] = 14;
        state[21] = (uint32_t)(uintptr_t)ring; state[22] = state[21] + 65534;
        state[24] = 4; state[26] = 65536;
        assert(kw_refpack_try_stream_flush(state, ring, 65536, output, 2, &status));
        assert(!status && state[24] == 2 && state[22] == state[21] + 65536 && !memcmp(output, "ab", 2));
        state[6] = 2;
        assert(kw_refpack_try_stream_flush(state, ring, 65536, output + 2, 2, &status));
        assert(status == 1 && state[24] == 0 && state[22] == state[21] + 2 && !memcmp(output, "abcd", 4));
        memcpy(before, state, sizeof(state));
        assert(!kw_refpack_try_stream_flush(state, ring, 65536, output + 4, 0, &status));
        assert(!memcmp(state, before, sizeof(state)));
        free(ring);
    }
#endif
    puts("PASS RefPack literal/backreference, truncated input, invalid size and alias refusal");
    return 0;
}
