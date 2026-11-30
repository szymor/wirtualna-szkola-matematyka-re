/* Virtual file system over the disc: an ISO 9660 image or an extracted directory.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Names are matched case-insensitively, '/' and '\' are both accepted, the ISO ';1' suffix and the
 * trailing '.' of extensionless names are stripped; listings are sorted upper-case paths
 * (PORTING_GUIDELINES.md §3). Python reference: tools/iso9660.py. Files are read whole. */
#ifndef WSM_VFS_VFS_H
#define WSM_VFS_VFS_H

#include <stddef.h>
#include <stdint.h>

typedef struct Vfs Vfs;

/* path: an .iso file or a directory (the disc root). Returns NULL and fills err on failure. */
Vfs *vfs_open(const char *path, char *err, size_t errlen);
void vfs_close(Vfs *v);

/* Number of files and their normalised paths (sorted, e.g. "DATA/PAGE1.BDF"). */
size_t vfs_count(const Vfs *v);
const char *vfs_name(const Vfs *v, size_t i);
uint32_t vfs_size(const Vfs *v, size_t i);
/* Index of a file by (unnormalised) name, or -1. */
long vfs_find(const Vfs *v, const char *name);

/* Reads a whole file into a malloc'd buffer (caller frees). Returns 0 on success. */
int vfs_read(Vfs *v, const char *name, uint8_t **data, size_t *len, char *err, size_t errlen);
const char *vfs_volume_id(const Vfs *v); /* "" for directories */

#endif
