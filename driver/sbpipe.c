// SPDX-License-Identifier: GPL-2.0
/*
 * sbpipe - character device hoat dong nhu pipe, phat trien tu simplebuf (Lab 5).
 *
 *   /dev/sbpipe0, /dev/sbpipe1: moi thiet bi co ring buffer rieng (capacity
 *   byte), mutex rieng va hai hang doi cho (rq cho tien trinh doc, wq cho
 *   tien trinh ghi). Cac thiet bi khong dung chung trang thai.
 *
 * Bat bien (chi dung khi giu dev->lock):
 *   0 <= head < capacity
 *   0 <= count <= capacity
 *   du lieu hop le: buf[head], buf[(head+1)%cap], ..., buf[(head+count-1)%cap]
 *   tail = (head + count) % capacity la vi tri ghi tiep theo
 *
 * Cac bien the co y gay loi (dung de chung minh bo test phat hien loi that):
 *   SBPIPE_BUG_NOLOCK     : bo hoan toan mutex (race tren head/count).
 *   SBPIPE_BUG_SLEEPLOCK  : ngu trong wait_event khi van giu mutex, ma phia
 *                           danh thuc can chinh mutex do -> treo.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/poll.h>
#include <linux/sched/signal.h>
#include <linux/uaccess.h>
#include <linux/minmax.h>

#define SBPIPE_NAME		"sbpipe"
#define SBPIPE_NR_DEVS		2
#define SBPIPE_ATOMIC		64		/* write() <= 64 byte la nguyen tu */
#define SBPIPE_MAX_CAPACITY	(1U << 20)

static unsigned int capacity = 4096;
module_param(capacity, uint, 0444);
MODULE_PARM_DESC(capacity, "Dung luong ring buffer moi thiet bi (byte, 64..1048576, mac dinh 4096)");

struct sbpipe_dev {
	struct cdev cdev;
	dev_t devt;
	struct device *device;

	char *buf;			/* ring buffer, capacity byte          */
	size_t head;			/* vi tri byte cu nhat                 */
	size_t count;			/* so byte dang co trong buffer        */
	unsigned int nwriters;		/* so file dang mo co FMODE_WRITE      */
	unsigned int nreaders;		/* so file dang mo co FMODE_READ       */

	struct mutex lock;		/* bao ve buf, head, count, n*         */
	wait_queue_head_t rq;		/* tien trinh doc cho du lieu / EOF    */
	wait_queue_head_t wq;		/* tien trinh ghi cho cho trong        */
};

static dev_t sbpipe_first;
static struct class *sbpipe_class;
static struct sbpipe_dev sbpipe_devs[SBPIPE_NR_DEVS];

/* ---------------------------------------------------------------------- */
/* Khoa. Bien the NOLOCK bien cac ham nay thanh rong.                      */
/* ---------------------------------------------------------------------- */
#ifdef SBPIPE_BUG_NOLOCK
static inline int sb_lock_intr(struct sbpipe_dev *d) { return 0; }
static inline void sb_lock(struct sbpipe_dev *d) { }
static inline void sb_unlock(struct sbpipe_dev *d) { }
#else
static inline int sb_lock_intr(struct sbpipe_dev *d)
{
	return mutex_lock_interruptible(&d->lock);
}
static inline void sb_lock(struct sbpipe_dev *d) { mutex_lock(&d->lock); }
static inline void sb_unlock(struct sbpipe_dev *d) { mutex_unlock(&d->lock); }
#endif

/* So byte con trong. Doc khong khoa chi dung lam goi y trong dieu kien cho. */
static inline size_t sb_free(const struct sbpipe_dev *d)
{
	size_t c = READ_ONCE(d->count);

	return c >= capacity ? 0 : capacity - c;
}

static inline size_t sb_count(const struct sbpipe_dev *d)
{
	return READ_ONCE(d->count);
}

/* ---------------------------------------------------------------------- */
/* open / release                                                          */
/* ---------------------------------------------------------------------- */
static int sbpipe_open(struct inode *inode, struct file *filp)
{
	struct sbpipe_dev *dev = container_of(inode->i_cdev, struct sbpipe_dev, cdev);
	int ret;

	ret = stream_open(inode, filp);	/* lseek/pread/pwrite -> -ESPIPE */
	if (ret)
		return ret;
	filp->private_data = dev;

	if (sb_lock_intr(dev))
		return -ERESTARTSYS;
	if (filp->f_mode & FMODE_WRITE)
		dev->nwriters++;
	if (filp->f_mode & FMODE_READ)
		dev->nreaders++;
	sb_unlock(dev);
	return 0;
}

static int sbpipe_release(struct inode *inode, struct file *filp)
{
	struct sbpipe_dev *dev = filp->private_data;
	bool last_writer = false;

	sb_lock(dev);
	if (filp->f_mode & FMODE_WRITE) {
		dev->nwriters--;
		last_writer = (dev->nwriters == 0);
	}
	if (filp->f_mode & FMODE_READ)
		dev->nreaders--;
	sb_unlock(dev);

	/* Tien trinh doc dang ngu tren buffer rong phai thuc day de tra ve 0. */
	if (last_writer)
		wake_up_interruptible(&dev->rq);
	return 0;
}

/* ---------------------------------------------------------------------- */
/* read                                                                    */
/* ---------------------------------------------------------------------- */
static ssize_t sbpipe_read(struct file *filp, char __user *ubuf,
			   size_t len, loff_t *ppos)
{
	struct sbpipe_dev *dev = filp->private_data;
	size_t head, count, n, first;

	if (len == 0)
		return 0;

	if (sb_lock_intr(dev))
		return -ERESTARTSYS;

	while (dev->count == 0) {
		if (dev->nwriters == 0) {		/* het file */
			sb_unlock(dev);
			return 0;
		}
		if (filp->f_flags & O_NONBLOCK) {
			sb_unlock(dev);
			return -EAGAIN;
		}
#ifdef SBPIPE_BUG_SLEEPLOCK
		/* LOI CO Y: ngu trong khi van giu dev->lock. */
		if (wait_event_interruptible(dev->rq, sb_count(dev) > 0 ||
					     READ_ONCE(dev->nwriters) == 0)) {
			sb_unlock(dev);
			return -ERESTARTSYS;
		}
#else
		/* (1) nha khoa truoc khi ngu */
		sb_unlock(dev);
		/* (2) ngu cho toi khi dieu kien co the da dung */
		if (wait_event_interruptible(dev->rq, sb_count(dev) > 0 ||
					     READ_ONCE(dev->nwriters) == 0))
			return -ERESTARTSYS;
		/* (3) lay lai khoa, vong while kiem tra lai dieu kien */
		if (sb_lock_intr(dev))
			return -ERESTARTSYS;
#endif
	}

	/* Chup trang thai mot lan; kep n <= capacity de khong bao gio truy
	 * cap ngoai buf, ke ca trong bien the NOLOCK. */
	head = dev->head % capacity;
	count = dev->count;
	n = min3(len, count, (size_t)capacity);
	first = min(n, (size_t)capacity - head);

	if (copy_to_user(ubuf, dev->buf + head, first) ||
	    copy_to_user(ubuf + first, dev->buf, n - first)) {
		/* Khong cap nhat head/count: buffer khong thay doi. */
		sb_unlock(dev);
		return -EFAULT;
	}

	dev->head = (head + n) % capacity;
	dev->count = count - n;
	sb_unlock(dev);

	wake_up_interruptible(&dev->wq);	/* da giai phong cho trong */
	return n;
}

/* ---------------------------------------------------------------------- */
/* write                                                                   */
/* ---------------------------------------------------------------------- */
static ssize_t sbpipe_write(struct file *filp, const char __user *ubuf,
			    size_t len, loff_t *ppos)
{
	struct sbpipe_dev *dev = filp->private_data;
	size_t need, head, count, room, tail, n, first;

	if (len == 0)
		return 0;

	/* <= 64 byte: phai co du cho cho TOAN BO, ghi mot lan.
	 * > 64 byte: chi can con >= 1 byte trong, ghi nhieu nhat co the. */
	need = (len <= SBPIPE_ATOMIC) ? len : 1;

	if (sb_lock_intr(dev))
		return -ERESTARTSYS;

	while (sb_free(dev) < need) {
		if (filp->f_flags & O_NONBLOCK) {
			sb_unlock(dev);
			return -EAGAIN;
		}
#ifdef SBPIPE_BUG_SLEEPLOCK
		/* LOI CO Y: ngu trong khi van giu dev->lock. */
		if (wait_event_interruptible(dev->wq, sb_free(dev) >= need)) {
			sb_unlock(dev);
			return -ERESTARTSYS;
		}
#else
		sb_unlock(dev);
		if (wait_event_interruptible(dev->wq, sb_free(dev) >= need))
			return -ERESTARTSYS;
		if (sb_lock_intr(dev))
			return -ERESTARTSYS;
#endif
	}

	head = dev->head % capacity;
	count = min(dev->count, (size_t)capacity);
	room = capacity - count;
	tail = (head + count) % capacity;
	n = min3(len, room, (size_t)capacity);
	first = min(n, (size_t)capacity - tail);

	/* Chep vao vung trong; chi "cong bo" (tang count) khi chep xong toan
	 * bo. Neu loi -EFAULT, count khong doi nen buffer khong thay doi. */
	if (copy_from_user(dev->buf + tail, ubuf, first) ||
	    copy_from_user(dev->buf, ubuf + first, n - first)) {
		sb_unlock(dev);
		return -EFAULT;
	}

	dev->count = count + n;
	sb_unlock(dev);

	wake_up_interruptible(&dev->rq);	/* da co du lieu */
	return n;
}

/* ---------------------------------------------------------------------- */
/* poll                                                                    */
/* ---------------------------------------------------------------------- */
static __poll_t sbpipe_poll(struct file *filp, struct poll_table_struct *wait)
{
	struct sbpipe_dev *dev = filp->private_data;
	__poll_t mask = 0;

	poll_wait(filp, &dev->rq, wait);
	poll_wait(filp, &dev->wq, wait);

	sb_lock(dev);
	if (dev->count > 0)
		mask |= EPOLLIN | EPOLLRDNORM;
	if (sb_free(dev) > 0)
		mask |= EPOLLOUT | EPOLLWRNORM;
	if ((filp->f_mode & FMODE_READ) && dev->nwriters == 0)
		mask |= EPOLLHUP;
	sb_unlock(dev);
	return mask;
}

static const struct file_operations sbpipe_fops = {
	.owner   = THIS_MODULE,		/* giu module khi con file mo -> rmmod bi tu choi */
	.open    = sbpipe_open,
	.release = sbpipe_release,
	.read    = sbpipe_read,
	.write   = sbpipe_write,
	.poll    = sbpipe_poll,
	/* Khong co .llseek: stream_open() xoa FMODE_LSEEK nen lseek() -> -ESPIPE */
};

static char *sbpipe_devnode(const struct device *dev, umode_t *mode)
{
	if (mode)
		*mode = 0666;
	return NULL;
}

/* ---------------------------------------------------------------------- */
/* init / exit                                                             */
/* ---------------------------------------------------------------------- */
static void sbpipe_destroy_dev(struct sbpipe_dev *dev)
{
	if (dev->device)
		device_destroy(sbpipe_class, dev->devt);
	if (dev->cdev.ops)
		cdev_del(&dev->cdev);
	kfree(dev->buf);
	memset(dev, 0, sizeof(*dev));
}

static int __init sbpipe_init(void)
{
	int ret, i;

	if (capacity < SBPIPE_ATOMIC || capacity > SBPIPE_MAX_CAPACITY) {
		pr_err("sbpipe: capacity=%u khong hop le (%d..%u)\n",
		       capacity, SBPIPE_ATOMIC, SBPIPE_MAX_CAPACITY);
		return -EINVAL;
	}

	ret = alloc_chrdev_region(&sbpipe_first, 0, SBPIPE_NR_DEVS, SBPIPE_NAME);
	if (ret < 0) {
		pr_err("sbpipe: alloc_chrdev_region failed: %d\n", ret);
		return ret;
	}

	sbpipe_class = class_create(SBPIPE_NAME);
	if (IS_ERR(sbpipe_class)) {
		ret = PTR_ERR(sbpipe_class);
		pr_err("sbpipe: class_create failed: %d\n", ret);
		goto err_region;
	}
	sbpipe_class->devnode = sbpipe_devnode;

	for (i = 0; i < SBPIPE_NR_DEVS; i++) {
		struct sbpipe_dev *dev = &sbpipe_devs[i];

		/* Khoi tao toan bo trang thai TRUOC cdev_add(). */
		dev->devt = MKDEV(MAJOR(sbpipe_first), MINOR(sbpipe_first) + i);
		dev->buf = kmalloc(capacity, GFP_KERNEL);
		if (!dev->buf) {
			ret = -ENOMEM;
			goto err_devs;
		}
		mutex_init(&dev->lock);
		init_waitqueue_head(&dev->rq);
		init_waitqueue_head(&dev->wq);

		cdev_init(&dev->cdev, &sbpipe_fops);
		dev->cdev.owner = THIS_MODULE;
		ret = cdev_add(&dev->cdev, dev->devt, 1);
		if (ret < 0) {
			kobject_put(&dev->cdev.kobj);
			dev->cdev.ops = NULL;
			pr_err("sbpipe: cdev_add(%d) failed: %d\n", i, ret);
			goto err_devs;
		}

		dev->device = device_create(sbpipe_class, NULL, dev->devt, NULL,
					    SBPIPE_NAME "%d", i);
		if (IS_ERR(dev->device)) {
			ret = PTR_ERR(dev->device);
			dev->device = NULL;
			pr_err("sbpipe: device_create(%d) failed: %d\n", i, ret);
			goto err_devs;
		}
	}

	pr_info("sbpipe: loaded, major=%u, capacity=%u%s\n",
		MAJOR(sbpipe_first), capacity,
#if defined(SBPIPE_BUG_NOLOCK)
		" [BUGGY VARIANT: NOLOCK]"
#elif defined(SBPIPE_BUG_SLEEPLOCK)
		" [BUGGY VARIANT: SLEEP WITH LOCK HELD]"
#else
		""
#endif
		);
	return 0;

err_devs:
	for (i = SBPIPE_NR_DEVS - 1; i >= 0; i--)
		sbpipe_destroy_dev(&sbpipe_devs[i]);
	class_destroy(sbpipe_class);
err_region:
	unregister_chrdev_region(sbpipe_first, SBPIPE_NR_DEVS);
	return ret;
}

static void __exit sbpipe_exit(void)
{
	int i;

	/* .owner = THIS_MODULE dam bao khong con file nao mo khi toi day. */
	for (i = SBPIPE_NR_DEVS - 1; i >= 0; i--)
		sbpipe_destroy_dev(&sbpipe_devs[i]);
	class_destroy(sbpipe_class);
	unregister_chrdev_region(sbpipe_first, SBPIPE_NR_DEVS);
	pr_info("sbpipe: unloaded\n");
}

module_init(sbpipe_init);
module_exit(sbpipe_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Sinh vien LTDKTB");
#if defined(SBPIPE_BUG_NOLOCK)
MODULE_DESCRIPTION("sbpipe - BUGGY variant without locking (for test validation only)");
#elif defined(SBPIPE_BUG_SLEEPLOCK)
MODULE_DESCRIPTION("sbpipe - BUGGY variant sleeping with lock held (for test validation only)");
#else
MODULE_DESCRIPTION("sbpipe - pipe-like character device with ring buffer, mutex, wait queues and poll");
#endif
