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
#include <linux/vmalloc.h>

#include "ioctl-defines.h"
#include "kmod.h"

static dev_t kmod_dev;
static struct class *kmod_class;
static struct cdev kmod_cdev;

/* Per open file: the current offset, and a lock that serialises requests. */
struct kmod_file {
	struct mutex lock;	/* serialises requests and protects offset */
	u64 offset;
};

/*
 * Move @size bytes between the vmalloc buffer @buf and the device, starting
 * at @sector. Each bio carries as many pages as it can hold (up to
 * BIO_MAX_VECS); the block layer splits it further if the device needs
 * that. Bios are submitted one after another and each is waited for.
 */
static int kmod_submit(struct block_device *bdev, enum req_op op,
		       sector_t sector, void *buf, u32 size)
{
	u32 done = 0;
	int ret;

	while (done < size) {
		unsigned int pages = DIV_ROUND_UP(size - done, PAGE_SIZE);
		struct bio *bio;

		bio = bio_alloc(bdev, min_t(unsigned int, pages, BIO_MAX_VECS),
				op, GFP_KERNEL);
		if (!bio)
			return -ENOMEM;
		bio->bi_iter.bi_sector = sector + (done >> SECTOR_SHIFT);

		while (done < size) {
			void *p = buf + done;
			u32 len = min_t(u32, size - done,
					PAGE_SIZE - offset_in_page(p));

			if (bio_add_page(bio, vmalloc_to_page(p), len,
					 offset_in_page(p)) != len)
				break;
			done += len;
		}
		if (!bio->bi_iter.bi_size) {
			/* Not even one page fitted: cannot make progress. */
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

static const struct file_operations kmod_fops = {
	.owner		= THIS_MODULE,
	.open		= kmod_open,
	.release	= kmod_release,
	.unlocked_ioctl	= kmod_ioctl,
};

int kmod_ioctl_init(void)
{
	struct device *dev;
	int ret;

	ret = alloc_chrdev_region(&kmod_dev, 0, 1, "usbaccess");
	if (ret) {
		pr_err("kmod: cannot allocate a character device number: %d\n", ret);
		return ret;
	}

	cdev_init(&kmod_cdev, &kmod_fops);
	kmod_cdev.owner = THIS_MODULE;
	ret = cdev_add(&kmod_cdev, kmod_dev, 1);
	if (ret) {
		pr_err("kmod: cannot add the character device: %d\n", ret);
		goto unregister;
	}

	kmod_class = class_create("kmod_class");
	if (IS_ERR(kmod_class)) {
		ret = PTR_ERR(kmod_class);
		pr_err("kmod: cannot create the device class: %d\n", ret);
		goto del_cdev;
	}

	dev = device_create(kmod_class, NULL, kmod_dev, NULL, "kmod");
	if (IS_ERR(dev)) {
		ret = PTR_ERR(dev);
		pr_err("kmod: cannot create /dev/kmod: %d\n", ret);
		goto destroy_class;
	}
	return 0;

destroy_class:
	class_destroy(kmod_class);
del_cdev:
	cdev_del(&kmod_cdev);
unregister:
	unregister_chrdev_region(kmod_dev, 1);
	return ret;
}

void kmod_ioctl_teardown(void)
{
	device_destroy(kmod_class, kmod_dev);
	class_destroy(kmod_class);
	cdev_del(&kmod_cdev);
	unregister_chrdev_region(kmod_dev, 1);
}
