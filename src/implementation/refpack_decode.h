/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#ifndef KW_PACING_REFPACK_DECODE_H
#define KW_PACING_REFPACK_DECODE_H
#include <stddef.h>
#include <stdint.h>

/* Input and output must be disjoint. Invalid input leaves output unchanged. */
int kw_refpack_decode_blocks(const unsigned char *input, size_t size, unsigned char *output, size_t expected);
void kw_refpack_set_sse2(int available);
void kw_refpack_set_avx2(int available);
#ifdef KW_REFPACK_RESEARCH
/* Research candidate: single decode pass into temporary storage, then commit. */
int kw_refpack_decode_scratch(const unsigned char *input, size_t size, unsigned char *output, size_t expected);
int kw_refpack_decode_rollback(const unsigned char *input, size_t size, unsigned char *output, size_t expected);
int kw_refpack_validate_only(const unsigned char *input, size_t size, unsigned char *output, size_t expected);
int kw_refpack_decode_scratch_reuse(const unsigned char *input, size_t size, unsigned char *output, size_t expected, unsigned char *scratch);
int kw_refpack_decode_rollback_reuse(const unsigned char *input, size_t size, unsigned char *output, size_t expected, unsigned char *scratch);
#endif

/* The caller must validate accessibility and ownership of the supplied regions.
 * A zero result leaves both state and output unchanged. */
int kw_refpack_try_whole(uint32_t state[28], const unsigned char *input, size_t input_size,
                         unsigned char *output, size_t output_size);
int kw_refpack_try_whole_scratch(uint32_t state[28], const unsigned char *input, size_t input_size,
                                 unsigned char *output, size_t output_size, unsigned char *scratch, size_t scratch_size);
/* Caller validates access to the disjoint ring and output regions. */
int kw_refpack_try_stream_copy(uint32_t state[28], unsigned char *ring, size_t ring_bytes,
                               unsigned char *output, size_t output_bytes);
int kw_refpack_try_stream_literals(uint32_t state[28], const unsigned char *input, size_t input_bytes,
                                   unsigned char *ring, size_t ring_bytes, unsigned char *output, size_t output_bytes);
int kw_refpack_try_stream_flush(uint32_t state[28], unsigned char *ring, size_t ring_bytes,
                                unsigned char *output, size_t output_bytes, int *result);
int kw_refpack_try_stream_commands(uint32_t state[28], const unsigned char *input, size_t input_bytes,
                                   unsigned char *ring, size_t ring_bytes, unsigned char *output, size_t output_bytes);
int kw_refpack_try_stream_pending_copy(uint32_t state[28], unsigned char *ring, size_t ring_bytes,
                                       unsigned char *output, size_t output_bytes);
int kw_refpack_try_stream_header(uint32_t state[28], const unsigned char *input, size_t input_bytes);
int kw_refpack_try_stream_classify(uint32_t state[28]);
int kw_refpack_try_stream_parsed_header(uint32_t state[28]);
#endif
