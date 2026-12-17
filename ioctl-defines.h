/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Requests shared by the kmod block-access module and user-space programs.
 *
 * Every request names a user buffer and a size in bytes. The *OFFSET
 * variants also give a byte offset on the device; the others use the
 * current offset of the open file, which every successful request moves to
 * the end of the data it transferred.
 *
 * Sizes must be a non-zero multiple of 512 no larger than the module's
 * max_request parameter (1 MiB by default); offsets must be multiples of
 * 512, and the whole request must lie inside the device.
 */
#ifndef KMOD_IOCTL_DEFINES_H
#define KMOD_IOCTL_DEFINES_H

#include <linux/ioctl.h>
#include <linux/types.h>

#ifdef __KERNEL__
#define KMOD_USER_PTR __user
#else
#define KMOD_USER_PTR
#endif

struct block_rw_ops {
	char KMOD_USER_PTR *data;
	unsigned int size;
};

struct block_rwoffset_ops {
	char KMOD_USER_PTR *data;
	unsigned int size;
	__u64 offset;
};

#define KMOD_IOC_MAGIC 'k'

#define BREAD		_IOW(KMOD_IOC_MAGIC, 1, struct block_rw_ops)
#define BWRITE		_IOW(KMOD_IOC_MAGIC, 2, struct block_rw_ops)
#define BREADOFFSET	_IOW(KMOD_IOC_MAGIC, 3, struct block_rwoffset_ops)
#define BWRITEOFFSET	_IOW(KMOD_IOC_MAGIC, 4, struct block_rwoffset_ops)

#endif /* KMOD_IOCTL_DEFINES_H */
