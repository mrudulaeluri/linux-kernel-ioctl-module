// SPDX-License-Identifier: GPL-2.0
/*
 * kmod: block-level read and write access to one block device from user
 * space, through ioctl requests on /dev/kmod.
 */
#include <linux/blkdev.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/moduleparam.h>

#include "kmod.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Adil Ahmad");
MODULE_DESCRIPTION("Block-level read and write access to a block device through ioctl");
MODULE_VERSION("2.0");

static char *device = "/dev/sdb";
module_param(device, charp, 0444);
MODULE_PARM_DESC(device, "Path of the block device to access (default /dev/sdb)");

struct file *kmod_bdev_file;

static int __init kmod_init(void)
{
	int ret;

	/* Exclusive open: nothing else can mount or claim the device. */
	kmod_bdev_file = bdev_file_open_by_path(device,
						BLK_OPEN_READ | BLK_OPEN_WRITE,
						&kmod_bdev_file, NULL);
	if (IS_ERR(kmod_bdev_file)) {
		ret = PTR_ERR(kmod_bdev_file);
		pr_err("kmod: cannot open %s: %d\n", device, ret);
		return ret;
	}

	ret = kmod_ioctl_init();
	if (ret) {
		fput(kmod_bdev_file);
		return ret;
	}
	pr_info("kmod: using %s (%llu bytes)\n", device,
		bdev_nr_bytes(file_bdev(kmod_bdev_file)));
	return 0;
}

static void __exit kmod_exit(void)
{
	/* No file can be open here: each open file holds a module reference. */
	kmod_ioctl_teardown();
	fput(kmod_bdev_file);
	pr_info("kmod: released %s\n", device);
}

module_init(kmod_init);
module_exit(kmod_exit);
