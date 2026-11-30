/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#ifndef KWPACING_ARCHIVE_SHADOW_H
#define KWPACING_ARCHIVE_SHADOW_H
#include <kwf/plugin.h>
void kw_archive_shadow_early_probe(const struct kwf_context *ctx);
int kw_archive_upstream_conflict(const struct kwf_context *ctx);
/* Experimental comparison mode. Both functions fail closed and never disable
 * the independent native-wait patch when archive discovery is unsupported. */
/* mode 1 compares, mode 2 applies an indexed cursor before the stock call. */
void kw_archive_shadow_prepare(const struct kwf_context *ctx, unsigned mode);
void kw_archive_shadow_activate(void);
void kw_archive_shadow_verify(void);
#endif
