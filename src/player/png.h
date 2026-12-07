/* Minimal PNG writer (png.c). SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef WSM_PNG_H
#define WSM_PNG_H

#include <stdint.h>

/* Packed 8-bit RGB, `w` x `h`; returns 0 on success. */
int png_write(const char *path, const uint8_t *rgb, int w, int h);

#endif
