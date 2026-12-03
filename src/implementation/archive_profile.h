/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin */
#ifndef KWPACING_ARCHIVE_PROFILE_H
#define KWPACING_ARCHIVE_PROFILE_H
#include <stdint.h>
#include <kwf/plugin.h>
enum kw_archive_metric {
    KW_AP_ITERATOR,
    KW_AP_ITERATOR_STOCK,
    KW_AP_DIRECT,
    KW_AP_DIRECT_STOCK,
    KW_AP_REFPACK,
    KW_AP_DIRECTORY,
    KW_AP_BUILD,
    KW_AP_LIVE_BUILD,
    KW_AP_HIT,
    KW_AP_MISS,
    KW_AP_EVICT,
    KW_AP_DIRECTORY_CAP,
    KW_AP_MEMORY_CAP,
    KW_AP_BUILD_FAILED,
    KW_AP_LOCK_BUSY,
    KW_AP_DIRECTORY_BYTES,
    KW_AP_ACCESS,
    KW_AP_ACCESS_QUERY,
    KW_AP_ACCESS_HIT,
    KW_AP_SNAPSHOT_COMPARE,
    KW_AP_UNFILTERED,
    KW_AP_FILTERED,
    KW_AP_QUERY_BUILD,
    KW_AP_QUERY_HIT,
    KW_AP_NATIVE_PREFERRED,
    KW_AP_METRICS
};
#ifndef KW_ARCHIVE_DIAGNOSTICS_BUILD
#define KW_ARCHIVE_DIAGNOSTICS_BUILD 0
#endif
#if KW_ARCHIVE_DIAGNOSTICS_BUILD
void kw_archive_profile_init(const struct kwf_context *ctx, unsigned enabled);
int kw_archive_profile_enabled(void);
void kw_archive_profile_note(const char *text);
uint64_t kw_archive_profile_begin(void);
void kw_archive_profile_end(enum kw_archive_metric metric, uint64_t begin);
void kw_archive_profile_count(enum kw_archive_metric metric, uint32_t amount);
void kw_archive_profile_directory(uintptr_t base, uint32_t bytes, uint32_t entries);
/* Caller supplies a validated, terminated iterator pattern of at most 255 bytes. */
void kw_archive_profile_query(const char *pattern);
void kw_archive_profile_poll(int force);
#else
static inline void kw_archive_profile_init(const struct kwf_context *ctx, unsigned enabled)
{
    (void)ctx;
    (void)enabled;
}
static inline void kw_archive_profile_note(const char *text)
{
    (void)text;
}
static inline int kw_archive_profile_enabled(void)
{
    return 0;
}
static inline uint64_t kw_archive_profile_begin(void)
{
    return 0;
}
static inline void kw_archive_profile_end(enum kw_archive_metric metric, uint64_t begin)
{
    (void)metric;
    (void)begin;
}
static inline void kw_archive_profile_count(enum kw_archive_metric metric, uint32_t amount)
{
    (void)metric;
    (void)amount;
}
static inline void kw_archive_profile_directory(uintptr_t base, uint32_t bytes, uint32_t entries)
{
    (void)base;
    (void)bytes;
    (void)entries;
}
static inline void kw_archive_profile_poll(int force)
{
    (void)force;
}
static inline void kw_archive_profile_query(const char *pattern)
{
    (void)pattern;
}
#endif
#endif
