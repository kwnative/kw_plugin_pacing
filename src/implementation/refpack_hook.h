/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#ifndef KW_PACING_REFPACK_HOOK_H
#define KW_PACING_REFPACK_HOOK_H
#include <kwf/plugin.h>
/* 1 applies complete-buffer acceleration; 2 compares with stock. */
void kw_refpack_prepare(const struct kwf_context *ctx, unsigned mode);
void kw_refpack_activate(void);
#endif
