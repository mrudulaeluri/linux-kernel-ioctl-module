#include <linux/blkdev.h>
#include <linux/completion.h>
#include <linux/dcache.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/fcntl.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/kref.h>
#include <linux/kthread.h>
#include <linux/limits.h>
#include <linux/rwsem.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/freezer.h>
#include <linux/module.h>
#include <linux/uaccess.h>

#include <linux/ioctl.h>

#include <linux/usb/ch9.h>
#include <linux/usb/gadget.h>
#include <linux/usb/composite.h>

#include <linux/cdev.h>
#include <linux/nospec.h>

#include "../ioctl-defines.h"

#include <linux/vmalloc.h>

/* Device-related definitions */
static dev_t            dev = 0;
static struct class*    kmod_class;
static struct cdev      kmod_cdev;

/* Buffers for different operation requests */
struct block_rw_ops rw_request;
struct block_rwoffset_ops rwoffset_request;

bool kmod_ioctl_init(void);
void kmod_ioctl_teardown(void);

static long kmod_ioctl(struct file *f, unsigned int cmd, unsigned long arg) {
    static unsigned long current_offset = 0;
    struct file *usb_file;
    struct block_device *bdev;
    struct bio *bio;
    void *kernbuf;
    unsigned int size;
    unsigned int offset;
    int i, ret;
    
    switch (cmd)
    {
        case BREAD:
        case BWRITE:
            if (copy_from_user(&rw_request, (void __user *)arg, sizeof(rw_request)))
                return -EFAULT;
            size = rw_request.size;
            kernbuf = vmalloc(size);
            if (!kernbuf)
                return -ENOMEM;
            if (cmd == BWRITE)
                if (copy_from_user(kernbuf, rw_request.data, size)) return -EFAULT;
            usb_file = bdev_file_open_by_path("/dev/sdb", BLK_OPEN_READ | BLK_OPEN_WRITE, NULL, NULL);
            if (IS_ERR(usb_file)) return -EIO;
            bdev = file_bdev(usb_file);
            for (i = 0; i < size; i += 512) {
                bio = bio_alloc(bdev, 1, cmd == BREAD ? REQ_OP_READ : REQ_OP_WRITE, GFP_NOIO);
                bio_set_dev(bio, bdev);
                bio->bi_iter.bi_sector = current_offset / 512 + i / 512;
                bio->bi_opf = cmd == BREAD ? REQ_OP_READ : REQ_OP_WRITE;
                bio_add_page(bio, vmalloc_to_page(kernbuf + i), min(512U, size - i), offset_in_page(kernbuf + i));
                submit_bio_wait(bio);
                bio_put(bio);
            }
            if (cmd == BREAD)
                if (copy_to_user(rw_request.data, kernbuf, size)) return -EFAULT;
            current_offset += size;
            vfree(kernbuf);
            break;

        case BREADOFFSET:
        case BWRITEOFFSET:
            if (copy_from_user(&rwoffset_request, (void __user *)arg, sizeof(rwoffset_request)))
                return -EFAULT;
            size = rwoffset_request.size;
            offset = rwoffset_request.offset;
            kernbuf = vmalloc(size);
            if (!kernbuf)
                return -ENOMEM;
            if (cmd == BWRITEOFFSET)
                if (copy_from_user(kernbuf, rwoffset_request.data, size)) return -EFAULT;
            usb_file = bdev_file_open_by_path("/dev/sdb", BLK_OPEN_READ | BLK_OPEN_WRITE, NULL, NULL);
            if (IS_ERR(usb_file)) return -EIO;
            bdev = file_bdev(usb_file);
            for (i = 0; i < size; i += 512) {
                bio = bio_alloc(bdev, 1, cmd == BREADOFFSET ? REQ_OP_READ : REQ_OP_WRITE, GFP_NOIO);
                bio_set_dev(bio, bdev);
                bio->bi_iter.bi_sector = offset / 512 + i / 512;
                bio->bi_opf = cmd == BREADOFFSET ? REQ_OP_READ : REQ_OP_WRITE;
                bio_add_page(bio, vmalloc_to_page(kernbuf + i), min(512U, size - i), offset_in_page(kernbuf + i));
                submit_bio_wait(bio);
                bio_put(bio);
            }
            if (cmd == BREADOFFSET)
                if (copy_to_user(rwoffset_request.data, kernbuf, size)) return -EFAULT;
            current_offset = offset + size;
            vfree(kernbuf);
            break;

        default: 
            printk("Error: incorrect operation requested, returning.\n");
            return -1;
    }

    return 0;
}



static int kmod_open(struct inode* inode, struct file* file) {
    printk("Opened kmod. \n");
    return 0;
}

static int kmod_release(struct inode* inode, struct file* file) {
    printk("Closed kmod. \n");
    return 0;
}

static struct file_operations fops = 
{
    .owner          = THIS_MODULE,
    .open           = kmod_open,
    .release        = kmod_release,
    .unlocked_ioctl = kmod_ioctl,
};

/* Initialize the module for IOCTL commands */
bool kmod_ioctl_init(void) {

    /* Allocate a character device. */
    if (alloc_chrdev_region(&dev, 0, 1, "usbaccess") < 0) {
        printk("error: couldn't allocate \'usbaccess\' character device.\n");
        return false;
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
    return true;

classfailed:
    class_destroy(kmod_class);
cdevfailed:
    unregister_chrdev_region(dev, 1);
    return false;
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
