// SPDX-License-Identifier: GPL-2.0
/*
 * The /dev/kmod character device: translates read and write requests into
 * bios on the block device opened at load time.
 */
#include <linux/bio.h>
#include <linux/blkdev.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/highmem.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/vmalloc.h>

#include "ioctl-defines.h"
#include "kmod.h"

/* Device-related definitions */
static dev_t            dev = 0;
static struct class*    kmod_class;
static struct cdev      kmod_cdev;

/* Per open file: the current offset, and a lock that serialises requests. */
struct kmod_file {
	struct mutex lock;
	u64 offset;
};

/* Submit one 512-byte bio per sector, waiting for each. */
static int kmod_submit(struct block_device *bdev, enum req_op op,
		       sector_t sector, void *buf, u32 size)
{
	u32 done;
	int ret;

	for (done = 0; done < size; done += SECTOR_SIZE) {
		void *p = buf + done;
		struct bio *bio;

		bio = bio_alloc(bdev, 1, op, GFP_KERNEL);
		if (!bio)
			return -ENOMEM;
		bio->bi_iter.bi_sector = sector + (done >> SECTOR_SHIFT);
		if (bio_add_page(bio, vmalloc_to_page(p), SECTOR_SIZE,
				 offset_in_page(p)) != SECTOR_SIZE) {
			bio_put(bio);
			return -EIO;
		}
		ret = submit_bio_wait(bio);
		bio_put(bio);
		if (ret)
			return ret;
	}
	return 0;
}

/* Validate a request, then move @size bytes between @ubuf and the device. */
static int kmod_do_io(enum req_op op, u64 offset, char __user *ubuf, u32 size)
{
	struct block_device *bdev = file_bdev(kmod_bdev_file);
	u64 dev_bytes = bdev_nr_bytes(bdev);
	u32 align = max_t(u32, SECTOR_SIZE, bdev_logical_block_size(bdev));
	void *buf;
	int ret;

	if (!size || size > kmod_max_request || !IS_ALIGNED(size, align))
		return -EINVAL;
	if (!IS_ALIGNED(offset, align) || offset >= dev_bytes ||
	    size > dev_bytes - offset)
		return -EINVAL;

	buf = vmalloc(size);
	if (!buf)
		return -ENOMEM;

	if (op == REQ_OP_WRITE) {
		if (copy_from_user(buf, ubuf, size)) {
			ret = -EFAULT;
			goto out;
		}
		flush_kernel_vmap_range(buf, size);
	}

	ret = kmod_submit(bdev, op, offset >> SECTOR_SHIFT, buf, size);

	if (!ret && op == REQ_OP_READ) {
		invalidate_kernel_vmap_range(buf, size);
		if (copy_to_user(ubuf, buf, size))
			ret = -EFAULT;
	}
out:
	vfree(buf);
	return ret;
}

static long kmod_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct kmod_file *kf = f->private_data;
	void __user *uarg = (void __user *)arg;
	struct block_rwoffset_ops rwo;
	struct block_rw_ops rw;
	enum req_op op;
	long ret;

	switch (cmd) {
	case BREAD:
	case BWRITE:
		if (copy_from_user(&rw, uarg, sizeof(rw)))
			return -EFAULT;
		op = cmd == BREAD ? REQ_OP_READ : REQ_OP_WRITE;
		mutex_lock(&kf->lock);
		ret = kmod_do_io(op, kf->offset, rw.data, rw.size);
		if (!ret)
			kf->offset += rw.size;
		mutex_unlock(&kf->lock);
		return ret;

	case BREADOFFSET:
	case BWRITEOFFSET:
		if (copy_from_user(&rwo, uarg, sizeof(rwo)))
			return -EFAULT;
		op = cmd == BREADOFFSET ? REQ_OP_READ : REQ_OP_WRITE;
		mutex_lock(&kf->lock);
		ret = kmod_do_io(op, rwo.offset, rwo.data, rwo.size);
		if (!ret)
			kf->offset = rwo.offset + rwo.size;
		mutex_unlock(&kf->lock);
		return ret;

	default:
		return -ENOTTY;
	}
}

static int kmod_open(struct inode *inode, struct file *file)
{
	struct kmod_file *kf = kzalloc(sizeof(*kf), GFP_KERNEL);

	if (!kf)
		return -ENOMEM;
	mutex_init(&kf->lock);
	file->private_data = kf;
	return 0;
}

static int kmod_release(struct inode *inode, struct file *file)
{
	struct kmod_file *kf = file->private_data;

	mutex_destroy(&kf->lock);
	kfree(kf);
	return 0;
}

static struct file_operations fops = {
	.owner		= THIS_MODULE,
	.open		= kmod_open,
	.release	= kmod_release,
	.unlocked_ioctl	= kmod_ioctl,
};

/* Initialize the module for IOCTL commands */
int kmod_ioctl_init(void) {

    /* Allocate a character device. */
    if (alloc_chrdev_region(&dev, 0, 1, "usbaccess") < 0) {
        printk("error: couldn't allocate \'usbaccess\' character device.\n");
        return -EBUSY;
    }

    /* Initialize the chardev with my fops. */
    cdev_init(&kmod_cdev, &fops);
    if (cdev_add(&kmod_cdev, dev, 1) < 0) {
        printk("error: couldn't add kmod_cdev.\n");
        goto cdevfailed;
    }

#if LINUX_VERSION_CODE <= KERNEL_VERSION(6,2,16)
    if ((kmod_class = class_create(THIS_MODULE, "kmod_class")) == NULL) {
        printk("error: couldn't create kmod_class.\n");
        goto cdevfailed;
    }
#else
    if ((kmod_class = class_create("kmod_class")) == NULL) {
        printk("error: couldn't create kmod_class.\n");
        goto cdevfailed;
    }
#endif

    if ((device_create(kmod_class, NULL, dev, NULL, "kmod")) == NULL) {
        printk("error: couldn't create device.\n");
        goto classfailed;
    }

    printk("[*] IOCTL device initialization complete.\n");
    return 0;

classfailed:
    class_destroy(kmod_class);
cdevfailed:
    unregister_chrdev_region(dev, 1);
    return -ENODEV;
}

void kmod_ioctl_teardown(void) {
    /* Destroy the classes too (IOCTL-specific). */
    if (kmod_class) {
        device_destroy(kmod_class, dev);
        class_destroy(kmod_class);
    }
    cdev_del(&kmod_cdev);
    unregister_chrdev_region(dev,1);

    printk("[*] IOCTL device teardown complete.\n");
}
