/* Windows code pages of the original: CP1250 (Polish Windows, the pages' text) and CP1252.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef WSM_UTIL_CP1250_H
#define WSM_UTIL_CP1250_H

#include <stdint.h>

/* Unicode of a byte (0xfffd for the unassigned CP1250 codes). */
uint16_t cp1250_to_ucs(uint8_t b);
uint16_t cp1252_to_ucs(uint8_t b);
/* CP1250 byte of a code point, -1 if it has none. */
int ucs_to_cp1250(uint32_t c);

#endif
