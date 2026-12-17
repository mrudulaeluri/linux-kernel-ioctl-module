/* SPDX-License-Identifier: GPL-2.0 */
#ifndef KMOD_H
#define KMOD_H

#include <linux/fs.h>

/* The block device opened at load time and released at unload. */
extern struct file *kmod_bdev_file;

int kmod_ioctl_init(void);
void kmod_ioctl_teardown(void);

#endif /* KMOD_H */
