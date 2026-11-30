/* SPDX-FileCopyrightText: 2026 N.Leiten
 * SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
 */
#ifndef KWPACING_ARCHIVE_FINDNEXT_LOCATOR_H
#define KWPACING_ARCHIVE_FINDNEXT_LOCATOR_H
#include <stddef.h>
#include <stdint.h>

/* Search only a caller-validated executable section. Returns 1 for a unique
 * candidate, 0 when absent, -1 for ambiguity or invalid arguments. A match is
 * discovery only: the caller must validate the ABI and neighboring call sites. */
int kw_archive_findnext_locate(const uint8_t *code, size_t length, size_t *offset);
int kw_archive_live_findnext_locate(const uint8_t *code, size_t length, size_t *offset);
int kw_archive_direct_locate(const uint8_t *code, size_t length, size_t *offset);
#endif
