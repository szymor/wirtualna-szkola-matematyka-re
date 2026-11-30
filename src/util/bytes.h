/* Bounds-checked little-endian reader over a byte buffer.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Errors are sticky: after the first out-of-range read every read returns 0 / NULL and
 * rd->err holds a message, so parsers can read a whole record and check once. */
#ifndef WSM_UTIL_BYTES_H
#define WSM_UTIL_BYTES_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
    char err[160];
} Reader;

void rd_init(Reader *rd, const uint8_t *data, size_t len);
int rd_ok(const Reader *rd);
void rd_fail(Reader *rd, const char *fmt, ...);

uint8_t rd_u8(Reader *rd);
uint16_t rd_u16(Reader *rd);
uint32_t rd_u32(Reader *rd);
int32_t rd_i32(Reader *rd);
/* Returns a pointer into the buffer (no copy) or NULL. */
const uint8_t *rd_bytes(Reader *rd, size_t n);
/* MFC 4.2 CArchive >> CString (ANSI): u8 len; 0xFF -> u16; 0xFFFF -> u32. Pointer into buffer. */
const uint8_t *rd_cstring(Reader *rd, uint32_t *len);
/* Records an error if got != want. */
void rd_expect_u32(Reader *rd, uint32_t want, uint32_t got, const char *what);

uint16_t le16(const uint8_t *p);
uint32_t le32(const uint8_t *p);

#endif
