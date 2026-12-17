/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Requests shared by the kmod block-access module and user-space programs.
 *
 * Every request names a user buffer and a size in bytes. The *OFFSET
 * variants also give a byte offset on the device; the others use the
 * module's current offset, which every request advances by its size.
 */
#ifndef KMOD_IOCTL_DEFINES_H
#define KMOD_IOCTL_DEFINES_H

#include <linux/ioctl.h>

struct block_rw_ops {
	char *data;
	unsigned int size;
};

struct block_rwoffset_ops {
	char *data;
	unsigned int size;
	unsigned int offset;
};

#define KMOD_IOC_MAGIC 'k'

#define BREAD		_IOW(KMOD_IOC_MAGIC, 1, struct block_rw_ops)
#define BWRITE		_IOW(KMOD_IOC_MAGIC, 2, struct block_rw_ops)
#define BREADOFFSET	_IOW(KMOD_IOC_MAGIC, 3, struct block_rwoffset_ops)
#define BWRITEOFFSET	_IOW(KMOD_IOC_MAGIC, 4, struct block_rwoffset_ops)

#endif /* KMOD_IOCTL_DEFINES_H */
