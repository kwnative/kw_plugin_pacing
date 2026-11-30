/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#include "refpack_decode.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#if (defined(__i386__) || defined(__x86_64__)) && defined(__GNUC__)
#include <emmintrin.h>
#include <immintrin.h>
static int sse2_available;
static int avx2_available;
static void __attribute__((target("sse2"))) copy_sse2(unsigned char *destination, const unsigned char *source, size_t size)
{
    while (size >= 16) {
        __m128i value = _mm_loadu_si128((const __m128i *)(const void *)source);
        _mm_storeu_si128((__m128i *)(void *)destination, value);
        source += 16; destination += 16; size -= 16;
    }
}
void kw_refpack_set_sse2(int available) { sse2_available = available != 0; }
static void __attribute__((target("avx2"))) copy_avx2(unsigned char *destination, const unsigned char *source, size_t size)
{
    while (size >= 32) {
        __m256i value = _mm256_loadu_si256((const __m256i *)(const void *)source);
        _mm256_storeu_si256((__m256i *)(void *)destination, value);
        source += 32; destination += 32; size -= 32;
    }
}
void kw_refpack_set_avx2(int available) { avx2_available = available != 0; }
#else
void kw_refpack_set_sse2(int available) { (void)available; }
void kw_refpack_set_avx2(int available) { (void)available; }
#endif

static int decode_passes(const unsigned char *input, size_t size, unsigned char *output, size_t expected, unsigned first_pass, unsigned end_pass)
{
    uintptr_t in_addr = (uintptr_t)input, out_addr = (uintptr_t)output;
    if (!input || !output || size > UINTPTR_MAX - in_addr || expected > UINTPTR_MAX - out_addr ||
        (size && expected && in_addr < out_addr + expected && out_addr < in_addr + size)) return 0;
    if (size < 5 || input[0] != 0x10 || input[1] != 0xfb ||
        (((size_t)input[2] << 16) | ((size_t)input[3] << 8) | input[4]) != expected) return 0;
    for (unsigned pass = first_pass; pass < end_pass; ++pass) {
        size_t in = 5, out = 0;
        int done = 0;
        while (!done) {
            size_t literals, count = 0, distance = 0;
            unsigned code;
            if (in >= size) return 0;
            code = input[in++];
            if (code < 0x80) {
                if (size - in < 1) return 0;
                literals = code & 3; count = ((code & 0x1c) >> 2) + 3;
                distance = ((code & 0x60) << 3) + input[in++] + 1;
            } else if (code < 0xc0) {
                if (size - in < 2) return 0;
                literals = input[in] >> 6; count = (code & 0x3f) + 4;
                distance = ((input[in] & 0x3f) << 8) + input[in + 1] + 1; in += 2;
            } else if (code < 0xe0) {
                if (size - in < 3) return 0;
                literals = code & 3; count = ((code & 0x0c) << 6) + input[in + 2] + 5;
                distance = ((code & 0x10) << 12) + (input[in] << 8) + input[in + 1] + 1; in += 3;
            } else if (code < 0xfc) literals = ((code & 0x1f) << 2) + 4;
            else { literals = code & 3; done = 1; }
            if (literals > size - in || literals > expected - out) return 0;
            if (pass) {
                if (literals <= 3) {
                    for (size_t i = 0; i < literals; ++i) output[out + i] = input[in + i];
                } else memcpy(output + out, input + in, literals);
            }
            in += literals; out += literals;
            if (count > expected - out || (count && distance > out)) return 0;
            if (pass && count >= 16 && distance == 1) {
                memset(output + out, output[out - 1], count);
                out += count;
            } else if (pass && count && count < 16) {
                if (distance >= count && count >= 8) {
                    uint64_t first, last;
                    memcpy(&first, output + out - distance, 8);
                    memcpy(&last, output + out - distance + count - 8, 8);
                    memcpy(output + out, &first, 8);
                    memcpy(output + out + count - 8, &last, 8);
                } else if (distance >= count && count >= 4) {
                    uint32_t first, last;
                    memcpy(&first, output + out - distance, 4);
                    memcpy(&last, output + out - distance + count - 4, 4);
                    memcpy(output + out, &first, 4);
                    memcpy(output + out + count - 4, &last, 4);
                } else for (size_t i = 0; i < count; ++i) output[out + i] = output[out + i - distance];
                out += count;
            } else if (pass && count >= 16 && count < 32 && distance >= count) {
                unsigned char first[16], last[16];
                memcpy(first, output + out - distance, 16);
                memcpy(last, output + out - distance + count - 16, 16);
                memcpy(output + out, first, 16);
                memcpy(output + out + count - 16, last, 16);
                out += count;
            } else if (pass && count >= 32 && count < 64 && distance >= count) {
                unsigned char first[32], last[32];
                memcpy(first, output + out - distance, 32);
                memcpy(last, output + out - distance + count - 32, 32);
                memcpy(output + out, first, 32);
                memcpy(output + out + count - 32, last, 32);
                out += count;
            } else if (pass && count && distance >= 8) {
                size_t remaining = count;
#if (defined(__i386__) || defined(__x86_64__)) && defined(__GNUC__)
                if (avx2_available && distance >= 32 && remaining >= 128) {
                    size_t amount = remaining & ~(size_t)31;
                    copy_avx2(output + out, output + out - distance, amount);
                    out += amount; remaining -= amount;
                }
                if (sse2_available && distance >= 16 && remaining >= 64) {
                    size_t amount = remaining & ~(size_t)15;
                    copy_sse2(output + out, output + out - distance, amount);
                    out += amount; remaining -= amount;
                }
#endif
                while (distance >= 16 && remaining >= 16) {
                    uint32_t a, b, c, d;
                    memcpy(&a, output + out - distance, 4);
                    memcpy(&b, output + out - distance + 4, 4);
                    memcpy(&c, output + out - distance + 8, 4);
                    memcpy(&d, output + out - distance + 12, 4);
                    memcpy(output + out, &a, 4);
                    memcpy(output + out + 4, &b, 4);
                    memcpy(output + out + 8, &c, 4);
                    memcpy(output + out + 12, &d, 4);
                    out += 16; remaining -= 16;
                }
                while (remaining >= 8) {
                    uint32_t lo, hi;
                    memcpy(&lo, output + out - distance, sizeof(lo));
                    memcpy(&hi, output + out - distance + sizeof(lo), sizeof(hi));
                    memcpy(output + out, &lo, sizeof(lo));
                    memcpy(output + out + sizeof(lo), &hi, sizeof(hi));
                    out += 8; remaining -= 8;
                }
                while (remaining--) { output[out] = output[out - distance]; ++out; }
            } else if (pass && count) {
                size_t remaining = count;
                size_t chunk = remaining < distance ? remaining : distance;
                memcpy(output + out, output + out - distance, chunk);
                out += chunk; remaining -= chunk;
                size_t available = chunk;
                while (remaining) {
                    chunk = remaining < available ? remaining : available;
                    memcpy(output + out, output + out - available, chunk);
                    out += chunk; remaining -= chunk;
                    available += chunk;
                }
            } else out += count;
        }
        if (out != expected) return 0;
    }
    return 1;
}

int kw_refpack_decode_blocks(const unsigned char *input, size_t size, unsigned char *output, size_t expected)
{
    return decode_passes(input, size, output, expected, 0, 2);
}

#ifdef KW_REFPACK_RESEARCH
int kw_refpack_decode_scratch(const unsigned char *input, size_t size, unsigned char *output, size_t expected)
{
    unsigned char *scratch;
    uintptr_t in_addr = (uintptr_t)input, out_addr = (uintptr_t)output;
    int result;
    if (!input || !output || size > UINTPTR_MAX - in_addr || expected > UINTPTR_MAX - out_addr ||
        (size && expected && in_addr < out_addr + expected && out_addr < in_addr + size)) return 0;
    scratch = malloc(expected ? expected : 1);
    if (!scratch) return 0;
    result = decode_passes(input, size, scratch, expected, 1, 2);
    if (result) memcpy(output, scratch, expected);
    free(scratch);
    return result;
}

int kw_refpack_decode_rollback(const unsigned char *input, size_t size, unsigned char *output, size_t expected)
{
    uintptr_t in_addr = (uintptr_t)input, out_addr = (uintptr_t)output;
    unsigned char *backup;
    int result;
    if (!input || !output || size > UINTPTR_MAX - in_addr || expected > UINTPTR_MAX - out_addr ||
        (size && expected && in_addr < out_addr + expected && out_addr < in_addr + size)) return 0;
    backup = malloc(expected ? expected : 1);
    if (!backup) return 0;
    memcpy(backup, output, expected);
    result = decode_passes(input, size, output, expected, 1, 2);
    if (!result) memcpy(output, backup, expected);
    free(backup);
    return result;
}

int kw_refpack_validate_only(const unsigned char *input, size_t size, unsigned char *output, size_t expected)
{
    return decode_passes(input, size, output, expected, 0, 1);
}

int kw_refpack_decode_scratch_reuse(const unsigned char *input, size_t size, unsigned char *output, size_t expected, unsigned char *scratch)
{
    if (!scratch || !decode_passes(input, size, scratch, expected, 1, 2)) return 0;
    memcpy(output, scratch, expected);
    return 1;
}

int kw_refpack_decode_rollback_reuse(const unsigned char *input, size_t size, unsigned char *output, size_t expected, unsigned char *scratch)
{
    int result;
    if (!scratch) return 0;
    memcpy(scratch, output, expected);
    result = decode_passes(input, size, output, expected, 1, 2);
    if (!result) memcpy(output, scratch, expected);
    return result;
}
#endif

static int try_whole(uint32_t state[28], const unsigned char *input, size_t input_size,
                     unsigned char *output, size_t output_size, unsigned char *scratch, size_t scratch_size)
{
    size_t expected;
    uintptr_t in_addr = (uintptr_t)input, out_addr = (uintptr_t)output, state_addr = (uintptr_t)state;
    if (!state || !input || !output || in_addr > UINT32_MAX || out_addr > UINT32_MAX ||
        state_addr > UINTPTR_MAX - 28 * sizeof(*state) || input_size < 6 || input_size > UINT32_MAX ||
        output_size > UINT32_MAX || input_size > UINTPTR_MAX - in_addr || output_size > UINTPTR_MAX - out_addr ||
        (in_addr < out_addr + output_size && out_addr < in_addr + input_size) ||
        (state_addr < in_addr + input_size && in_addr < state_addr + 28 * sizeof(*state)) ||
        (state_addr < out_addr + output_size && out_addr < state_addr + 28 * sizeof(*state))) return 0;
    if (state[14] || state[27] || state[5] != input_size || state[6] != output_size ||
        state[10] != in_addr || state[12] != in_addr || state[11] != out_addr || state[13] != out_addr ||
        input[0] != 0x10 || input[1] != 0xfb) return 0;
    expected = ((size_t)input[2] << 16) | ((size_t)input[3] << 8) | input[4];
    if (!expected || expected > output_size || expected > UINT32_MAX - out_addr) return 0;
    if (scratch) {
        uintptr_t temp = (uintptr_t)scratch;
        if (scratch_size < expected || expected > UINTPTR_MAX - temp ||
            (temp < out_addr + output_size && out_addr < temp + expected) ||
            (temp < state_addr + 28 * sizeof(*state) && state_addr < temp + expected) ||
            !decode_passes(input, input_size, scratch, expected, 1, 2)) return 0;
        memcpy(output, scratch, expected);
    } else if (!kw_refpack_decode_blocks(input, input_size, output, expected)) return 0;
    state[8] = (uint32_t)expected;
    state[9] = 0;
    state[6] -= (uint32_t)expected;
    state[13] += (uint32_t)expected;
    return 1;
}

int kw_refpack_try_whole(uint32_t state[28], const unsigned char *input, size_t input_size,
                         unsigned char *output, size_t output_size)
{
    return try_whole(state, input, input_size, output, output_size, NULL, 0);
}

int kw_refpack_try_whole_scratch(uint32_t state[28], const unsigned char *input, size_t input_size,
                                 unsigned char *output, size_t output_size, unsigned char *scratch, size_t scratch_size)
{
    if (!scratch) return 0;
    return try_whole(state, input, input_size, output, output_size, scratch, scratch_size);
}

static int block_copy(uint32_t *s)
{
    unsigned char *base = (void *)(uintptr_t)s[21], *read = (void *)(uintptr_t)s[20];
    unsigned char *write = (void *)(uintptr_t)s[22], *out = (void *)(uintptr_t)s[13];
    uint64_t total = (uint64_t)s[24] | ((uint64_t)s[25] << 32);
    uint64_t written = (uint64_t)s[8] | ((uint64_t)s[9] << 32);
    while (s[18]) {
        uint32_t amount = s[18], distance, read_offset, write_offset;
        if (total >= s[26] && !s[6]) break;
        if (read == base + s[26]) read = base;
        if (write == base + s[26] && total >= s[26]) write = base;
        read_offset = (uint32_t)(read - base); write_offset = (uint32_t)(write - base);
        distance = (write_offset + s[26] - read_offset) & (s[26] - 1);
        if (!distance) distance = s[26];
        if (amount > s[26] - read_offset) amount = s[26] - read_offset;
        if (amount > s[26] - write_offset) amount = s[26] - write_offset;
        if (total < s[26]) {
            if (amount > s[26] - total) amount = (uint32_t)(s[26] - total);
        } else {
            if (amount > s[6]) amount = s[6];
            memcpy(out, write, amount);
            out += amount; written += amount; s[6] -= amount;
        }
        if (!amount) return -1;
        if (distance == 1) memset(write, *read, amount);
        else if (amount <= 16) {
            for (uint32_t i = 0; i < amount; ++i) write[i] = read[i];
        } else if (read < write && amount > distance) {
            uint32_t copied = distance;
            memcpy(write, read, copied);
            while (copied < amount) {
                uint32_t chunk = amount - copied;
                if (chunk > copied) chunk = copied;
                memcpy(write + copied, write, chunk);
                copied += chunk;
            }
        } else memmove(write, read, amount);
        write += amount; read += amount; total += amount; s[18] -= amount;
    }
    s[20] = (uint32_t)(uintptr_t)read; s[22] = (uint32_t)(uintptr_t)write;
    s[13] = (uint32_t)(uintptr_t)out; s[24] = (uint32_t)total; s[25] = (uint32_t)(total >> 32);
    s[8] = (uint32_t)written; s[9] = (uint32_t)(written >> 32);
    if (!s[18]) s[14] = 2;
    return 0;
}

int kw_refpack_try_stream_copy(uint32_t s[28], unsigned char *ring, size_t ring_bytes, unsigned char *output, size_t output_bytes)
{
    uintptr_t base = (uintptr_t)ring, out = (uintptr_t)output, state = (uintptr_t)s;
    uintptr_t read, write, cursor, end, output_end;
    uint64_t total, written;
    uint32_t read_offset, write_offset, distance;
    if (!s || !ring || !output || (ring_bytes != 65536 && ring_bytes != 131072) ||
        ring_bytes > UINTPTR_MAX - base || output_bytes > UINTPTR_MAX - out || sizeof(uint32_t) * 28 > UINTPTR_MAX - state) return 0;
    end = base + ring_bytes; output_end = out + output_bytes;
    if (s[14] != 12 || s[27] || s[26] != ring_bytes || s[21] != base || s[18] > 1028 ||
        (state < end && base < state + sizeof(uint32_t) * 28) ||
        (state < output_end && out < state + sizeof(uint32_t) * 28) || (base < output_end && out < end)) return 0;
    read = s[20]; write = s[22]; cursor = s[13];
    if (read < base || read > end || write < base || write > end || cursor < out || cursor > output_end ||
        s[6] > output_end - cursor) return 0;
    total = (uint64_t)s[24] | ((uint64_t)s[25] << 32);
    written = (uint64_t)s[8] | ((uint64_t)s[9] << 32);
    if (UINT64_MAX - total < s[18] || UINT64_MAX - written < s[18] || (write == end && total < ring_bytes)) return 0;
    read_offset = read == end ? 0 : (uint32_t)(read - base);
    write_offset = write == end ? 0 : (uint32_t)(write - base);
    distance = (write_offset + (uint32_t)ring_bytes - read_offset) & ((uint32_t)ring_bytes - 1);
    if (!distance) distance = (uint32_t)ring_bytes;
    if (s[18] && distance > total) return 0;
    return block_copy(s) == 0;
}

static int block_literals(uint32_t s[28], const unsigned char *input, unsigned char *ring,
                          size_t ring_bytes, unsigned char *output)
{
    uintptr_t base = (uintptr_t)ring;
    uint64_t total = (uint64_t)s[24] | ((uint64_t)s[25] << 32);
    uint64_t written = (uint64_t)s[8] | ((uint64_t)s[9] << 32);
    size_t offset = s[22] - base;
    while (s[18] && s[5]) {
        size_t amount = s[18];
        if (offset == ring_bytes && total >= ring_bytes) offset = 0;
        if (amount > s[5]) amount = s[5];
        if (amount > ring_bytes - offset) amount = ring_bytes - offset;
        if (total < ring_bytes) {
            if (amount > ring_bytes - total) amount = (size_t)(ring_bytes - total);
        } else {
            if (!s[6]) break;
            if (amount > s[6]) amount = s[6];
            memcpy(output, ring + offset, amount);
            output += amount; s[6] -= (uint32_t)amount; written += amount;
        }
        if (!amount) return 0;
        memcpy(ring + offset, input, amount);
        input += amount; s[5] -= (uint32_t)amount; s[18] -= (uint32_t)amount;
        offset += amount; total += amount;
    }
    s[12] = (uint32_t)(uintptr_t)input; s[13] = (uint32_t)(uintptr_t)output;
    s[22] = (uint32_t)(base + offset); s[24] = (uint32_t)total; s[25] = (uint32_t)(total >> 32);
    s[8] = (uint32_t)written; s[9] = (uint32_t)(written >> 32);
    if (!s[18]) s[14] = s[15];
    return 1;
}

/* State 11: literal bytes enter the circular window, with displaced bytes
 * flushed to the caller once the window is full. */
int kw_refpack_try_stream_literals(uint32_t s[28], const unsigned char *input, size_t input_bytes,
                                   unsigned char *ring, size_t ring_bytes, unsigned char *output, size_t output_bytes)
{
    uintptr_t st = (uintptr_t)s, in = (uintptr_t)input, base = (uintptr_t)ring, out = (uintptr_t)output;
    uint64_t total, written;
    if (!s || !input || !ring || !output || (ring_bytes != 65536 && ring_bytes != 131072) ||
        st > UINTPTR_MAX - 28 * sizeof(*s) || input_bytes > UINTPTR_MAX - in ||
        ring_bytes > UINTPTR_MAX - base || output_bytes > UINTPTR_MAX - out ||
        (st < in + input_bytes && in < st + 28 * sizeof(*s)) ||
        (st < base + ring_bytes && base < st + 28 * sizeof(*s)) ||
        (st < out + output_bytes && out < st + 28 * sizeof(*s)) ||
        (in < base + ring_bytes && base < in + input_bytes) ||
        (in < out + output_bytes && out < in + input_bytes) ||
        (base < out + output_bytes && out < base + ring_bytes)) return 0;
    total = (uint64_t)s[24] | ((uint64_t)s[25] << 32);
    written = (uint64_t)s[8] | ((uint64_t)s[9] << 32);
    if (s[14] != 11 || s[27] || s[26] != ring_bytes || s[21] != base || s[12] != in ||
        s[13] != out || s[5] != input_bytes || s[6] != output_bytes || s[17] > INT32_MAX ||
        total > s[17] || s[18] > s[17] - total || UINT64_MAX - total < s[18] || UINT64_MAX - written < s[18] ||
        s[22] < base || s[22] > base + ring_bytes || (s[22] == base + ring_bytes && total < ring_bytes)) return 0;
    return block_literals(s, input, ring, ring_bytes, output);
}

/* State 14 flushes the remaining circular window. A successful candidate
 * returns the same completion status as the engine through result. */
int kw_refpack_try_stream_flush(uint32_t s[28], unsigned char *ring, size_t ring_bytes,
                                unsigned char *output, size_t output_bytes, int *result)
{
    uintptr_t st = (uintptr_t)s, base = (uintptr_t)ring, out = (uintptr_t)output, result_addr = (uintptr_t)result;
    uint64_t remaining, written;
    size_t cursor, amount, first;
    if (!s || !ring || !output || !result || base > UINT32_MAX || out > UINT32_MAX ||
        (ring_bytes != 65536 && ring_bytes != 131072) ||
        st > UINTPTR_MAX - 28 * sizeof(*s) || result_addr > UINTPTR_MAX - sizeof(*result) ||
        ring_bytes > UINT32_MAX - base || output_bytes > UINT32_MAX - out ||
        (st < base + ring_bytes && base < st + 28 * sizeof(*s)) ||
        (st < out + output_bytes && out < st + 28 * sizeof(*s)) ||
        (base < out + output_bytes && out < base + ring_bytes) ||
        (result_addr < st + 28 * sizeof(*s) && st < result_addr + sizeof(*result)) ||
        (result_addr < base + ring_bytes && base < result_addr + sizeof(*result)) ||
        (result_addr < out + output_bytes && out < result_addr + sizeof(*result))) return 0;
    remaining = (uint64_t)s[24] | ((uint64_t)s[25] << 32);
    written = (uint64_t)s[8] | ((uint64_t)s[9] << 32);
    if (s[14] != 14 || s[27] || s[26] != ring_bytes || s[21] != base || s[13] != out ||
        s[6] != output_bytes || !remaining || remaining > ring_bytes ||
        s[22] < base || s[22] > base + ring_bytes) return 0;
    amount = remaining < output_bytes ? (size_t)remaining : output_bytes;
    if (UINT64_MAX - written < amount) return 0;
    cursor = s[22] - base;
    if (amount) {
        if (cursor == ring_bytes) cursor = 0;
        first = ring_bytes - cursor;
        if (first > amount) first = amount;
        memcpy(output, ring + cursor, first);
        if (amount > first) memcpy(output + first, ring, amount - first);
        cursor = amount > first ? amount - first : cursor + first;
    }
    written += amount;
    remaining -= amount;
    s[22] = (uint32_t)(base + cursor);
    s[13] += (uint32_t)amount;
    s[6] -= (uint32_t)amount;
    s[8] = (uint32_t)written; s[9] = (uint32_t)(written >> 32);
    s[24] = (uint32_t)remaining; s[25] = (uint32_t)(remaining >> 32);
    *result = remaining == 0;
    return 1;
}

/* Process complete streaming commands only; leave partial/unknown commands for
 * the engine. Its state is kept at a normal command boundary after each one. */
int kw_refpack_try_stream_commands(uint32_t s[28], const unsigned char *input, size_t input_bytes,
                                   unsigned char *ring, size_t ring_bytes, unsigned char *output, size_t output_bytes)
{
    uintptr_t st = (uintptr_t)s, in = (uintptr_t)input, base = (uintptr_t)ring, out = (uintptr_t)output;
    int processed = 0;
    if (!s || !input || !ring || !output || in > UINT32_MAX || base > UINT32_MAX || out > UINT32_MAX ||
        (ring_bytes != 65536 && ring_bytes != 131072) || st > UINTPTR_MAX - 28 * sizeof(*s) ||
        input_bytes > UINT32_MAX - in || ring_bytes > UINT32_MAX - base || output_bytes > UINT32_MAX - out ||
        (st < in + input_bytes && in < st + 28 * sizeof(*s)) ||
        (st < base + ring_bytes && base < st + 28 * sizeof(*s)) ||
        (st < out + output_bytes && out < st + 28 * sizeof(*s)) ||
        (in < base + ring_bytes && base < in + input_bytes) ||
        (in < out + output_bytes && out < in + input_bytes) ||
        (base < out + output_bytes && out < base + ring_bytes) ||
        s[14] != 2 || s[27] || s[26] != ring_bytes || s[21] != base || s[12] != in || s[13] != out ||
        s[5] != input_bytes || s[6] != output_bytes || s[17] > INT32_MAX ||
        s[22] < base || s[22] > base + ring_bytes) return 0;
    while (s[5]) {
        uint64_t total = (uint64_t)s[24] | ((uint64_t)s[25] << 32), emitted, needed;
        uint64_t written = (uint64_t)s[8] | ((uint64_t)s[9] << 32);
        size_t header, literals, count, distance;
        uint32_t code = *input, packed, next;
        if (total >= s[17] || code >= 0xfc || (s[22] == base + ring_bytes && total < ring_bytes)) break;
        if (code < 0x80) {
            header = 2; if (s[5] < header) break;
            packed = (code << 8) | input[1]; literals = code & 3; count = ((code & 0x1c) >> 2) + 3;
            distance = ((code & 0x60) << 3) + input[1] + 1; next = 8;
        } else if (code < 0xc0) {
            header = 3; if (s[5] < header) break;
            packed = (code << 16) | (input[1] << 8) | input[2]; literals = input[1] >> 6;
            count = (code & 0x3f) + 4; distance = ((input[1] & 0x3f) << 8) + input[2] + 1; next = 9;
        } else if (code < 0xe0) {
            header = 4; if (s[5] < header) break;
            packed = (code << 24) | (input[1] << 16) | (input[2] << 8) | input[3]; literals = code & 3;
            count = ((code & 0x0c) << 6) + input[3] + 5;
            distance = ((code & 0x10) << 12) + (input[1] << 8) + input[2] + 1; next = 10;
        } else {
            header = 1; packed = code; literals = ((code & 0x1f) << 2) + 4; count = distance = 0; next = 2;
        }
        if (literals > s[5] - header || literals + count > s[17] - total || distance > ring_bytes ||
            (count && distance > total + literals)) break;
        emitted = total >= ring_bytes ? total - ring_bytes : 0;
        needed = total + literals + count > ring_bytes ? total + literals + count - ring_bytes - emitted : 0;
        if (needed > s[6] || UINT64_MAX - written < literals + count) break;
        s[19] = packed; s[12] += (uint32_t)header; s[5] -= (uint32_t)header; input += header;
        if (count) { s[16] = 0; s[15] = next - 3; }
        if (literals) {
            s[18] = (uint32_t)literals; s[14] = 11; s[15] = next;
            if (!block_literals(s, input, ring, ring_bytes, (unsigned char *)(uintptr_t)s[13])) return processed;
            input = (const unsigned char *)(uintptr_t)s[12];
        }
        if (count) {
            uint32_t offset = (uint32_t)(s[22] - base);
            s[20] = (uint32_t)(base + ((offset + ring_bytes - distance) & (ring_bytes - 1)));
            s[18] = (uint32_t)count; s[14] = 12;
            if (block_copy(s) != 0) return processed;
        }
        processed = 1;
    }
    return processed;
}

/* Complete a parsed back-reference after its literal prefix. Leave partial or
 * unrecognized work untouched for the engine. */
int kw_refpack_try_stream_pending_copy(uint32_t s[28], unsigned char *ring, size_t ring_bytes,
                                       unsigned char *output, size_t output_bytes)
{
    uintptr_t base = (uintptr_t)ring, st = (uintptr_t)s, out = (uintptr_t)output;
    uint64_t total, written, emitted, needed;
    uint32_t packed, code, count, distance, offset;
    if (!s || !ring || !output || (ring_bytes != 65536 && ring_bytes != 131072) || base > UINT32_MAX ||
        ring_bytes > UINT32_MAX - base || output_bytes > UINTPTR_MAX - out || st > UINTPTR_MAX - 28 * sizeof(*s) ||
        (st < base + ring_bytes && base < st + 28 * sizeof(*s)) ||
        (st < out + output_bytes && out < st + 28 * sizeof(*s)) ||
        (base < out + output_bytes && out < base + ring_bytes) || s[21] != base || s[26] != ring_bytes || s[27] ||
        s[14] < 8 || s[14] > 10 || s[22] < base || s[22] > base + ring_bytes ||
        s[13] != (uintptr_t)output || s[6] != output_bytes || s[17] > INT32_MAX) return 0;
    total = (uint64_t)s[24] | ((uint64_t)s[25] << 32);
    written = (uint64_t)s[8] | ((uint64_t)s[9] << 32);
    if (total > s[17] || (s[22] == base + ring_bytes && total < ring_bytes)) return 0;
    packed = s[19];
    if (s[14] == 8) {
        code = (packed >> 8) & 0xff;
        if (packed > 0xffff || code >= 0x80) return 0;
        count = ((code & 0x1c) >> 2) + 3; distance = ((code & 0x60) << 3) + (packed & 0xff) + 1;
    } else if (s[14] == 9) {
        code = (packed >> 16) & 0xff;
        if (packed > 0xffffff || code < 0x80 || code >= 0xc0) return 0;
        count = (code & 0x3f) + 4; distance = (packed & 0x3fff) + 1;
    } else {
        code = packed >> 24;
        if (code < 0xc0 || code >= 0xe0) return 0;
        count = ((code & 0x0c) << 6) + (packed & 0xff) + 5;
        distance = ((code & 0x10) << 12) + ((packed >> 8) & 0xffff) + 1;
    }
    if (distance > ring_bytes || distance > total || count > s[17] - total || UINT64_MAX - written < count) return 0;
    emitted = total >= ring_bytes ? total - ring_bytes : 0;
    needed = total + count > ring_bytes ? total + count - ring_bytes - emitted : 0;
    if (needed > output_bytes) return 0;
    offset = (uint32_t)(s[22] - base);
    s[20] = (uint32_t)(base + ((offset + ring_bytes - distance) & (ring_bytes - 1)));
    s[18] = count; s[14] = 12;
    return block_copy(s) == 0;
}

/* Finish a partially read command header, leaving literals or copy to the
 * normal state-machine paths. No payload or ring memory is touched. */
int kw_refpack_try_stream_header(uint32_t s[28], const unsigned char *input, size_t input_bytes)
{
    uintptr_t st = (uintptr_t)s, in = (uintptr_t)input;
    uint32_t packed, count, next, literals, width, prefix;
    if (!s || !input || in > UINT32_MAX || input_bytes > UINT32_MAX - in || st > UINTPTR_MAX - 28 * sizeof(*s) ||
        (st < in + input_bytes && in < st + 28 * sizeof(*s)) || s[14] != 4 || s[27] || s[12] != in || s[5] != input_bytes ||
        s[15] < 5 || s[15] > 7) return 0;
    next = s[15]; width = next - 4; count = s[16];
    if (!count || count > width || input_bytes < count) return 0;
    packed = s[19]; prefix = packed >> ((width - count) * 8);
    if (prefix > 255 || (next == 5 && prefix >= 0x80) ||
        (next == 6 && (prefix < 0x80 || prefix >= 0xc0)) || (next == 7 && (prefix < 0xc0 || prefix >= 0xe0))) return 0;
    for (uint32_t i = 0; i < count; ++i) packed = (packed << 8) | input[i];
    literals = next == 5 ? (packed >> 8) & 3 : next == 6 ? (packed >> 14) & 3 : (packed >> 24) & 3;
    s[19] = packed; s[12] += count; s[5] -= count; s[16] = 0; s[18] = literals;
    if (literals) { s[14] = 11; s[15] = next + 3; }
    else s[14] = next + 3;
    return 1;
}

int kw_refpack_try_stream_classify(uint32_t s[28])
{
    uint32_t code;
    if (!s || s[14] != 3 || s[27] || s[19] > 255) return 0;
    code = s[19];
    if (code < 0xe0) {
        s[16] = code < 0x80 ? 1 : code < 0xc0 ? 2 : 3;
        s[15] = s[16] + 4; s[14] = 4;
    } else {
        s[18] = code < 0xfc ? ((code & 0x1f) << 2) + 4 : code & 3;
        s[14] = 11; s[15] = 2;
    }
    return 1;
}

int kw_refpack_try_stream_parsed_header(uint32_t s[28])
{
    uint32_t code, literals, next;
    if (!s || s[27] || s[14] < 5 || s[14] > 7) return 0;
    next = s[14];
    code = next == 5 ? s[19] >> 8 : next == 6 ? s[19] >> 16 : s[19] >> 24;
    if (code > 255 || (next == 5 && code >= 0x80) || (next == 6 && (code < 0x80 || code >= 0xc0)) ||
        (next == 7 && (code < 0xc0 || code >= 0xe0))) return 0;
    literals = next == 5 ? code & 3 : next == 6 ? (s[19] >> 14) & 3 : code & 3;
    s[18] = literals;
    if (literals) { s[14] = 11; s[15] = next + 3; }
    else s[14] = next + 3;
    return 1;
}
