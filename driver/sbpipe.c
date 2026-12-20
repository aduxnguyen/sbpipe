// SPDX-License-Identifier: GPL-2.0
/*
 * sbpipe - character device hoạt động như pipe, phát triển từ simplebuf (Lab 5).
 *
 * Hai thiết bị độc lập /dev/sbpipe0 và /dev/sbpipe1. Mỗi thiết bị có một
 * ring buffer dung lượng "capacity" byte (tham số module), một mutex và hai
 * hàng đợi chờ (một cho tiến trình đọc, một cho tiến trình ghi).
 *
 * Bất biến của mỗi thiết bị (luôn đúng khi không ai giữ dev->lock):
 *   0 <= head < capacity
 *   0 <= count <= capacity
 *   dữ liệu hợp lệ là count byte bắt đầu từ head, quay vòng theo capacity
 *   writers = số phiên mở đang có quyền ghi (FMODE_WRITE)
 *
 * Quy tắc khóa:
 *   - head, count, writers và nội dung buf chỉ được sửa khi giữ dev->lock.
 *   - Không bao giờ ngủ chờ dữ liệu/chỗ trống khi còn giữ dev->lock: phía
 *     đánh thức cần chính lock đó để thay đổi trạng thái.
 *   - Driver không dùng spinlock nên không có đoạn nào ngủ trong ngữ cảnh
 *     nguyên tử.
 */
#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/version.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/uaccess.h>
#include <linux/slab.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/sched/signal.h>
#include <linux/poll.h>
#include <linux/minmax.h>

#define DEVICE_NAME		"sbpipe"
#define DEVICE_COUNT		2
#define SBPIPE_ATOMIC_MAX	64		/* ghi <= 64 byte là nguyên tử */
#define SBPIPE_CAP_MAX		(16UL << 20)	/* giới hạn trên của capacity */

static unsigned long capacity = 4096;
module_param(capacity, ulong, 0444);
MODULE_PARM_DESC(capacity,
		 "Dung luong ring buffer cua moi thiet bi, tinh bang byte (mac dinh 4096)");

/* Trạng thái riêng của từng thiết bị; các thiết bị không dùng chung gì. */
struct sbpipe_dev {
	struct cdev cdev;
	dev_t devt;

	struct mutex lock;		/* bảo vệ buf, head, count, writers */
	wait_queue_head_t read_wq;	/* tiến trình đọc chờ dữ liệu hoặc EOF */
	wait_queue_head_t write_wq;	/* tiến trình ghi chờ chỗ trống */

	char *buf;			/* ring buffer, dài capacity byte */
	size_t capacity;
	size_t head;			/* vị trí byte cũ nhất */
	size_t count;			/* số byte đang lưu */
	unsigned int writers;		/* số phiên mở có quyền ghi */
};

static dev_t first_dev;
static struct sbpipe_dev devices[DEVICE_COUNT];
static struct class *sbclass;

/*
 * Các hàm khóa. Hai macro SBPIPE_BUG_* chỉ dùng để tạo bản driver lỗi cố ý
 * (make BUG=nolock hoặc BUG=sleeplock) nhằm chứng minh bộ test bắt được lỗi;
 * bản nộp không định nghĩa macro nào.
 */
static int sbpipe_lock(struct sbpipe_dev *dev)
{
#ifdef SBPIPE_BUG_NOLOCK
	return 0;
#else
	return mutex_lock_interruptible(&dev->lock);
#endif
}

static void sbpipe_lock_nointr(struct sbpipe_dev *dev)
{
#ifndef SBPIPE_BUG_NOLOCK
	mutex_lock(&dev->lock);
#endif
}

static void sbpipe_unlock(struct sbpipe_dev *dev)
{
#ifndef SBPIPE_BUG_NOLOCK
	mutex_unlock(&dev->lock);
#endif
}

/*
 * Số byte đang lưu và số byte còn trống. Dùng READ_ONCE vì hai hàm này cũng
 * được gọi không giữ lock trong điều kiện của wait_event (chỉ là gợi ý, luôn
 * được kiểm tra lại sau khi lấy lock). Phép min() giữ kết quả trong
 * [0, capacity] kể cả ở bản lỗi cố ý, để lỗi đó không ghi ra ngoài buffer.
 */
static size_t sbpipe_used(const struct sbpipe_dev *dev)
{
	return min(READ_ONCE(dev->count), dev->capacity);
}

static size_t sbpipe_space(const struct sbpipe_dev *dev)
{
	return dev->capacity - sbpipe_used(dev);
}

/* Đọc không còn phải chờ: có dữ liệu, hoặc hết tiến trình ghi (EOF). */
static bool sbpipe_read_ready(const struct sbpipe_dev *dev)
{
	return sbpipe_used(dev) > 0 || READ_ONCE(dev->writers) == 0;
}

/* Chép n byte cũ nhất ra user; không đổi head/count. Gọi khi giữ lock. */
static int sbpipe_copy_out(const struct sbpipe_dev *dev, char __user *ubuf,
			   size_t n)
{
	size_t head = dev->head;
	size_t first = min(n, dev->capacity - head);

	if (copy_to_user(ubuf, dev->buf + head, first))
		return -EFAULT;
	if (n > first && copy_to_user(ubuf + first, dev->buf, n - first))
		return -EFAULT;
	return 0;
}

/* Chép n byte từ user vào sau byte mới nhất; không đổi count. Gọi khi giữ lock. */
static int sbpipe_copy_in(struct sbpipe_dev *dev, const char __user *ubuf,
			  size_t n)
{
	size_t tail = (dev->head + sbpipe_used(dev)) % dev->capacity;
	size_t first = min(n, dev->capacity - tail);

	if (copy_from_user(dev->buf + tail, ubuf, first))
		return -EFAULT;
	if (n > first && copy_from_user(dev->buf, ubuf + first, n - first))
		return -EFAULT;
	return 0;
}

static int sbpipe_open(struct inode *inode, struct file *filp)
{
	struct sbpipe_dev *dev;

	dev = container_of(inode->i_cdev, struct sbpipe_dev, cdev);
	filp->private_data = dev;

	if (filp->f_mode & FMODE_WRITE) {
		if (sbpipe_lock(dev))
			return -ERESTARTSYS;
		WRITE_ONCE(dev->writers, dev->writers + 1);
		sbpipe_unlock(dev);
	}

	/* Thiết bị là luồng tuần tự: không có vị trí file, lseek() trả ESPIPE. */
	return stream_open(inode, filp);
}

static int sbpipe_release(struct inode *inode, struct file *filp)
{
	struct sbpipe_dev *dev = filp->private_data;
	bool last_writer;

	if (!(filp->f_mode & FMODE_WRITE))
		return 0;

	sbpipe_lock_nointr(dev);
	WRITE_ONCE(dev->writers, dev->writers - 1);
	last_writer = dev->writers == 0;
	sbpipe_unlock(dev);

	/* Tiến trình đọc đang ngủ phải thức dậy để nhận EOF. */
	if (last_writer)
		wake_up_interruptible(&dev->read_wq);
	return 0;
}

static ssize_t sbpipe_read(struct file *filp, char __user *ubuf, size_t len,
			   loff_t *ppos)
{
	struct sbpipe_dev *dev = filp->private_data;
	size_t n;

	if (len == 0)
		return 0;
	if (sbpipe_lock(dev))
		return -ERESTARTSYS;

	while (sbpipe_used(dev) == 0) {
		if (dev->writers == 0) {
			sbpipe_unlock(dev);
			return 0;	/* rỗng và không còn tiến trình ghi: EOF */
		}
		if (filp->f_flags & O_NONBLOCK) {
			sbpipe_unlock(dev);
			return -EAGAIN;
		}
#ifdef SBPIPE_BUG_SLEEP_LOCKED
		/* LỖI CỐ Ý: ngủ khi vẫn giữ lock mà tiến trình ghi cần. */
		if (wait_event_interruptible(dev->read_wq,
					     sbpipe_read_ready(dev))) {
			sbpipe_unlock(dev);
			return -ERESTARTSYS;
		}
#else
		/* Nhả lock rồi mới ngủ; thức dậy thì lấy lại lock và kiểm tra lại. */
		sbpipe_unlock(dev);
		if (wait_event_interruptible(dev->read_wq,
					     sbpipe_read_ready(dev)))
			return -ERESTARTSYS;
		if (sbpipe_lock(dev))
			return -ERESTARTSYS;
#endif
	}

	n = min(len, sbpipe_used(dev));
	if (sbpipe_copy_out(dev, ubuf, n)) {
		sbpipe_unlock(dev);
		return -EFAULT;		/* head/count chưa đổi: buffer nguyên vẹn */
	}
	dev->head = (dev->head + n) % dev->capacity;
	WRITE_ONCE(dev->count, dev->count - n);
	sbpipe_unlock(dev);

	wake_up_interruptible(&dev->write_wq);	/* vừa giải phóng chỗ trống */
	return n;
}

static ssize_t sbpipe_write(struct file *filp, const char __user *ubuf,
			    size_t len, loff_t *ppos)
{
	struct sbpipe_dev *dev = filp->private_data;
	size_t need, n;

	if (len == 0)
		return 0;

	/*
	 * Ghi tối đa 64 byte là nguyên tử: phải chờ đủ chỗ cho toàn bộ. Ghi lớn
	 * hơn chỉ cần 1 byte trống và lưu được bao nhiêu thì trả về bấy nhiêu.
	 */
	need = len <= SBPIPE_ATOMIC_MAX ? len : 1;

	if (sbpipe_lock(dev))
		return -ERESTARTSYS;

	while (sbpipe_space(dev) < need) {
		if (filp->f_flags & O_NONBLOCK) {
			sbpipe_unlock(dev);
			return -EAGAIN;
		}
		/* Nhả lock rồi mới ngủ; thức dậy thì lấy lại lock và kiểm tra lại. */
		sbpipe_unlock(dev);
		if (wait_event_interruptible(dev->write_wq,
					     sbpipe_space(dev) >= need))
			return -ERESTARTSYS;
		if (sbpipe_lock(dev))
			return -ERESTARTSYS;
	}

	n = min(len, sbpipe_space(dev));
	if (sbpipe_copy_in(dev, ubuf, n)) {
		sbpipe_unlock(dev);
		return -EFAULT;		/* count chưa đổi: buffer nguyên vẹn */
	}
	WRITE_ONCE(dev->count, dev->count + n);
	sbpipe_unlock(dev);

	wake_up_interruptible(&dev->read_wq);	/* vừa có dữ liệu mới */
	return n;
}

static __poll_t sbpipe_poll(struct file *filp, poll_table *wait)
{
	struct sbpipe_dev *dev = filp->private_data;
	__poll_t mask = 0;
	size_t used;

	poll_wait(filp, &dev->read_wq, wait);
	poll_wait(filp, &dev->write_wq, wait);

	sbpipe_lock_nointr(dev);
	used = sbpipe_used(dev);
	sbpipe_unlock(dev);

	if (used > 0)
		mask |= EPOLLIN | EPOLLRDNORM;		/* có dữ liệu để đọc */
	if (used < dev->capacity)
		mask |= EPOLLOUT | EPOLLWRNORM;		/* còn chỗ trống để ghi */
	return mask;
}

static const struct file_operations sbpipe_fops = {
	.owner   = THIS_MODULE,
	.open    = sbpipe_open,
	.release = sbpipe_release,
	.read    = sbpipe_read,
	.write   = sbpipe_write,
	.poll    = sbpipe_poll,
};

static void sbpipe_free_buffers(void)
{
	int i;

	for (i = 0; i < DEVICE_COUNT; i++) {
		kvfree(devices[i].buf);
		devices[i].buf = NULL;
	}
}

static int __init sbpipe_init(void)
{
	struct device *d;
	int ret, i;

	if (capacity < SBPIPE_ATOMIC_MAX || capacity > SBPIPE_CAP_MAX) {
		pr_err("sbpipe: capacity=%lu khong hop le (phai tu %d den %lu)\n",
		       capacity, SBPIPE_ATOMIC_MAX, SBPIPE_CAP_MAX);
		return -EINVAL;
	}

	/* Khởi tạo xong trạng thái trước khi thiết bị có thể được mở. */
	for (i = 0; i < DEVICE_COUNT; i++) {
		mutex_init(&devices[i].lock);
		init_waitqueue_head(&devices[i].read_wq);
		init_waitqueue_head(&devices[i].write_wq);
		devices[i].capacity = capacity;
		devices[i].head = 0;
		devices[i].count = 0;
		devices[i].writers = 0;
		devices[i].buf = kvzalloc(capacity, GFP_KERNEL);
		if (!devices[i].buf) {
			ret = -ENOMEM;
			goto err_buffers;
		}
	}

	ret = alloc_chrdev_region(&first_dev, 0, DEVICE_COUNT, DEVICE_NAME);
	if (ret < 0)
		goto err_buffers;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
	sbclass = class_create(DEVICE_NAME);
#else
	sbclass = class_create(THIS_MODULE, DEVICE_NAME);
#endif
	if (IS_ERR(sbclass)) {
		ret = PTR_ERR(sbclass);
		goto err_region;
	}

	for (i = 0; i < DEVICE_COUNT; i++) {
		devices[i].devt = MKDEV(MAJOR(first_dev), MINOR(first_dev) + i);

		cdev_init(&devices[i].cdev, &sbpipe_fops);
		devices[i].cdev.owner = THIS_MODULE;
		ret = cdev_add(&devices[i].cdev, devices[i].devt, 1);
		if (ret < 0)
			goto err_devices;

		d = device_create(sbclass, NULL, devices[i].devt, NULL,
				  DEVICE_NAME "%d", i);
		if (IS_ERR(d)) {
			ret = PTR_ERR(d);
			goto err_cdev;
		}
	}

	pr_info("sbpipe: registered %d devices (major=%u, capacity=%lu)\n",
		DEVICE_COUNT, MAJOR(first_dev), capacity);
	return 0;

err_cdev:
	cdev_del(&devices[i].cdev);
err_devices:
	while (--i >= 0) {
		device_destroy(sbclass, devices[i].devt);
		cdev_del(&devices[i].cdev);
	}
	class_destroy(sbclass);
err_region:
	unregister_chrdev_region(first_dev, DEVICE_COUNT);
err_buffers:
	sbpipe_free_buffers();
	return ret;
}

static void __exit sbpipe_exit(void)
{
	int i;

	for (i = DEVICE_COUNT - 1; i >= 0; i--) {
		device_destroy(sbclass, devices[i].devt);
		cdev_del(&devices[i].cdev);
	}
	class_destroy(sbclass);
	unregister_chrdev_region(first_dev, DEVICE_COUNT);
	sbpipe_free_buffers();
	pr_info("sbpipe: unregistered\n");
}

module_init(sbpipe_init);
module_exit(sbpipe_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Nguyen Anh Dung");
MODULE_DESCRIPTION("sbpipe: character device hoat dong nhu pipe (bai tap lon LDD)");
