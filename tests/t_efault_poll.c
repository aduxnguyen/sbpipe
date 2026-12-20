#include "sbtest.h"

/* Tham số cho thread phụ đánh thức poll() trong TC18 */
struct poll_wake_arg {
	int fd;
	int is_write;
	int delay_ms;
	size_t len;
	ssize_t ret;
	int err;
};

static void *poll_wake_thread(void *arg)
{
	struct poll_wake_arg *a = arg;
	char buf[64];

	sb_msleep(a->delay_ms);
	errno = 0;
	if (a->is_write) {
		memset(buf, 'P', sizeof(buf));
		a->ret = write(a->fd, buf, a->len);
	} else {
		a->ret = read(a->fd, buf, a->len);
	}
	a->err = errno;
	return NULL;
}

/* TC16 (R9): read() với con trỏ user không hợp lệ */
static int tc16(void)
{
	int fd;
	void *bad, *edge;
	char buf[128];
	ssize_t ret;
	int err;
	long ps = sysconf(_SC_PAGESIZE);

	SB_CHECK(ps > 0, "sysconf(_SC_PAGESIZE) tra %ld", ps);

	fd = open(SB_DEV0, O_RDWR | O_NONBLOCK);
	SB_CHECK(fd >= 0, "mo %s that bai: errno=%d", SB_DEV0, errno);

	/* Điều kiện ban đầu: thiết bị chứa đúng 10 byte "HELLOWORLD" */
	errno = 0;
	ret = write(fd, "HELLOWORLD", 10);
	SB_CHECK(ret == 10, "ghi khoi tao tra %zd, errno=%d", ret, errno);

	bad = sb_bad_ptr();
	SB_CHECK(bad != NULL, "sb_bad_ptr() tra NULL (errno=%d)", errno);

	edge = sb_edge_ptr(4);
	SB_CHECK(edge != NULL, "sb_edge_ptr(4) tra NULL (errno=%d)", errno);

	/* Bước 1: read vào trang PROT_NONE phải trả -1/EFAULT */
	errno = 0;
	ret = read(fd, bad, 10);
	err = errno;
	SB_CHECK(ret == -1 && err == EFAULT,
		 "read(bad, 10): ret=%zd errno=%d (mong doi -1/EFAULT)",
		 ret, err);

	/* Bước 2: read vào vùng chỉ có 4 byte đầu hợp lệ phải trả -1/EFAULT */
	errno = 0;
	ret = read(fd, edge, 10);
	err = errno;
	SB_CHECK(ret == -1 && err == EFAULT,
		 "read(edge(4), 10): ret=%zd errno=%d (mong doi -1/EFAULT)",
		 ret, err);

	/* Bước 3: buffer phải còn nguyên 10 byte "HELLOWORLD" */
	memset(buf, 0, sizeof(buf));
	errno = 0;
	ret = read(fd, buf, 100);
	err = errno;
	SB_CHECK(ret == 10,
		 "read(buf, 100): ret=%zd errno=%d (mong doi 10)", ret, err);
	SB_CHECK(memcmp(buf, "HELLOWORLD", 10) == 0,
		 "du lieu doc khong khop \"HELLOWORLD\": \"%.10s\"", buf);

	/* Bước 4: buffer đã rỗng, đọc tiếp phải trả -1/EAGAIN */
	errno = 0;
	ret = read(fd, buf, 1);
	err = errno;
	SB_CHECK(ret == -1 && err == EAGAIN,
		 "read(buf, 1) khi rong: ret=%zd errno=%d (mong doi -1/EAGAIN)",
		 ret, err);

	munmap(bad, 4096);
	munmap((char *)edge - (ps - 4), (size_t)ps * 2);
	close(fd);
	return 0;
}

/* TC17 (R9): write() với con trỏ user không hợp lệ */
static int tc17(void)
{
	int fd;
	void *bad, *edge;
	char buf[128];
	ssize_t ret;
	int err;
	long ps = sysconf(_SC_PAGESIZE);

	SB_CHECK(ps > 0, "sysconf(_SC_PAGESIZE) tra %ld", ps);

	fd = open(SB_DEV0, O_RDWR | O_NONBLOCK);
	SB_CHECK(fd >= 0, "mo %s that bai: errno=%d", SB_DEV0, errno);

	bad = sb_bad_ptr();
	SB_CHECK(bad != NULL, "sb_bad_ptr() tra NULL (errno=%d)", errno);

	edge = sb_edge_ptr(4);
	SB_CHECK(edge != NULL, "sb_edge_ptr(4) tra NULL (errno=%d)", errno);
	memcpy(edge, "XXXX", 4);

	/* Bước 1: write từ trang PROT_NONE phải trả -1/EFAULT */
	errno = 0;
	ret = write(fd, bad, 10);
	err = errno;
	SB_CHECK(ret == -1 && err == EFAULT,
		 "write(bad, 10): ret=%zd errno=%d (mong doi -1/EFAULT)",
		 ret, err);

	/* Bước 2: buffer vẫn phải rỗng */
	errno = 0;
	ret = read(fd, buf, 10);
	err = errno;
	SB_CHECK(ret == -1 && err == EAGAIN,
		 "read(buf, 10) sau write(bad): ret=%zd errno=%d (mong doi -1/EAGAIN)",
		 ret, err);

	/* Bước 3: ghi hợp lệ "ABC" phải trả 3 */
	errno = 0;
	ret = write(fd, "ABC", 3);
	err = errno;
	SB_CHECK(ret == 3, "write(\"ABC\", 3): ret=%zd errno=%d (mong doi 3)",
		 ret, err);

	/* Bước 4: write(edge(4), 10) (<= 64 byte) phải trả -1/EFAULT */
	errno = 0;
	ret = write(fd, edge, 10);
	err = errno;
	SB_CHECK(ret == -1 && err == EFAULT,
		 "write(edge(4), 10): ret=%zd errno=%d (mong doi -1/EFAULT)",
		 ret, err);

	/* Bước 5: write(edge(4), 100) (> 64 byte) phải trả -1/EFAULT */
	errno = 0;
	ret = write(fd, edge, 100);
	err = errno;
	SB_CHECK(ret == -1 && err == EFAULT,
		 "write(edge(4), 100): ret=%zd errno=%d (mong doi -1/EFAULT)",
		 ret, err);

	/* Bước 6: buffer chỉ chứa đúng 3 byte "ABC" */
	memset(buf, 0, sizeof(buf));
	errno = 0;
	ret = read(fd, buf, 100);
	err = errno;
	SB_CHECK(ret == 3,
		 "read(buf, 100): ret=%zd errno=%d (mong doi 3)", ret, err);
	SB_CHECK(memcmp(buf, "ABC", 3) == 0,
		 "du lieu doc khong khop \"ABC\": \"%.3s\"", buf);

	/* Bước 7: lần đọc cuối phải trả -1/EAGAIN */
	errno = 0;
	ret = read(fd, buf, 1);
	err = errno;
	SB_CHECK(ret == -1 && err == EAGAIN,
		 "read(buf, 1) cuoi: ret=%zd errno=%d (mong doi -1/EAGAIN)",
		 ret, err);

	munmap(bad, 4096);
	munmap((char *)edge - (ps - 4), (size_t)ps * 2);
	close(fd);
	return 0;
}

/* TC18 (R10): poll() theo trạng thái buffer và đánh thức khi có dữ liệu/chỗ trống */
static int tc18(void)
{
	long cap;
	int fd, pret, rc, err;
	ssize_t ret;
	char ch;
	char *buf;
	struct pollfd pfd;
	long long t0, dt;
	pthread_t th;
	struct poll_wake_arg arg;

	cap = sb_capacity();
	SB_CHECK(cap > 10, "sb_capacity() khong hop le: %ld", cap);

	buf = malloc((size_t)cap);
	SB_CHECK(buf != NULL, "cap phat bo dem %ld byte that bai", cap);
	sb_pattern_fill(buf, (size_t)cap, 18);

	fd = open(SB_DEV0, O_RDWR | O_NONBLOCK);
	SB_CHECK(fd >= 0, "mo %s that bai: errno=%d", SB_DEV0, errno);

	pfd.fd = fd;

	/* Bước 1: rỗng -> có POLLOUT, không có POLLIN */
	pfd.events = POLLIN | POLLOUT;
	pfd.revents = 0;
	errno = 0;
	pret = poll(&pfd, 1, 0);
	SB_CHECK(pret == 1 && (pfd.revents & POLLOUT) && !(pfd.revents & POLLIN),
		 "buoc 1 (rong): pret=%d revents=0x%x errno=%d",
		 pret, (unsigned int)pfd.revents, errno);

	/* Bước 2: ghi 1 byte -> có cả POLLIN và POLLOUT */
	errno = 0;
	ret = write(fd, "A", 1);
	SB_CHECK(ret == 1, "buoc 2 write(1): ret=%zd errno=%d", ret, errno);

	pfd.events = POLLIN | POLLOUT;
	pfd.revents = 0;
	errno = 0;
	pret = poll(&pfd, 1, 0);
	SB_CHECK(pret == 1 && (pfd.revents & POLLIN) && (pfd.revents & POLLOUT),
		 "buoc 2 (co 1 byte): pret=%d revents=0x%x errno=%d",
		 pret, (unsigned int)pfd.revents, errno);

	/* Bước 3: ghi đầy (tổng CAP byte) -> có POLLIN, không có POLLOUT */
	errno = 0;
	ret = sb_write_all(fd, buf, (size_t)(cap - 1));
	SB_CHECK(ret == cap - 1,
		 "buoc 3 ghi day (%ld byte): ret=%zd errno=%d",
		 cap - 1, ret, errno);

	pfd.events = POLLIN | POLLOUT;
	pfd.revents = 0;
	errno = 0;
	pret = poll(&pfd, 1, 0);
	SB_CHECK(pret == 1 && (pfd.revents & POLLIN) && !(pfd.revents & POLLOUT),
		 "buoc 3 (day): pret=%d revents=0x%x errno=%d",
		 pret, (unsigned int)pfd.revents, errno);

	/* Bước 4: đọc 1 byte -> có cả POLLIN và POLLOUT */
	errno = 0;
	ret = read(fd, &ch, 1);
	SB_CHECK(ret == 1, "buoc 4 read(1): ret=%zd errno=%d", ret, errno);

	pfd.events = POLLIN | POLLOUT;
	pfd.revents = 0;
	errno = 0;
	pret = poll(&pfd, 1, 0);
	SB_CHECK(pret == 1 && (pfd.revents & POLLIN) && (pfd.revents & POLLOUT),
		 "buoc 4 (sau doc 1 byte): pret=%d revents=0x%x errno=%d",
		 pret, (unsigned int)pfd.revents, errno);

	/* Bước 5: đọc hết -> có POLLOUT, không có POLLIN */
	errno = 0;
	ret = sb_read_all(fd, buf, (size_t)(cap - 1));
	SB_CHECK(ret == cap - 1,
		 "buoc 5 doc het (%ld byte): ret=%zd errno=%d",
		 cap - 1, ret, errno);

	pfd.events = POLLIN | POLLOUT;
	pfd.revents = 0;
	errno = 0;
	pret = poll(&pfd, 1, 0);
	SB_CHECK(pret == 1 && (pfd.revents & POLLOUT) && !(pfd.revents & POLLIN),
		 "buoc 5 (doc het): pret=%d revents=0x%x errno=%d",
		 pret, (unsigned int)pfd.revents, errno);

	/* Bước 6: rỗng, chờ POLLIN với timeout 200 ms -> trả 0 sau khoảng 200 ms */
	pfd.events = POLLIN;
	pfd.revents = 0;
	errno = 0;
	t0 = sb_now_ms();
	pret = poll(&pfd, 1, 200);
	dt = sb_now_ms() - t0;
	err = errno;
	SB_CHECK(pret == 0,
		 "buoc 6 (timeout 200ms): pret=%d revents=0x%x errno=%d dt=%lldms",
		 pret, (unsigned int)pfd.revents, err, dt);
	SB_CHECK(dt >= 150 && dt <= 1500,
		 "buoc 6 thoi gian cho khong hop ly: dt=%lldms (mong doi ~200ms)",
		 dt);

	/* Bước 7: rỗng, chờ POLLIN 3000 ms, thread phụ ghi 1 byte sau 200 ms */
	memset(&arg, 0, sizeof(arg));
	arg.fd = fd;
	arg.is_write = 1;
	arg.delay_ms = 200;
	arg.len = 1;

	pfd.events = POLLIN;
	pfd.revents = 0;
	t0 = sb_now_ms();
	rc = pthread_create(&th, NULL, poll_wake_thread, &arg);
	SB_CHECK(rc == 0, "buoc 7 pthread_create that bai: rc=%d", rc);

	errno = 0;
	pret = poll(&pfd, 1, 3000);
	dt = sb_now_ms() - t0;
	err = errno;
	pthread_join(th, NULL);

	SB_CHECK(arg.ret == 1,
		 "buoc 7 thread ghi 1 byte that bai: ret=%zd errno=%d",
		 arg.ret, arg.err);
	SB_CHECK(pret == 1 && (pfd.revents & POLLIN),
		 "buoc 7 poll(POLLIN): pret=%d revents=0x%x errno=%d dt=%lldms",
		 pret, (unsigned int)pfd.revents, err, dt);
	SB_CHECK(dt >= 150 && dt <= 2500,
		 "buoc 7 thoi gian thuc day ngoai khoang 150-2500ms: dt=%lldms",
		 dt);

	/* Rút 1 byte vừa ghi rồi nạp đầy buffer cho bước 8 */
	errno = 0;
	ret = read(fd, &ch, 1);
	SB_CHECK(ret == 1, "doc 1 byte truoc buoc 8: ret=%zd errno=%d",
		 ret, errno);
	errno = 0;
	ret = sb_write_all(fd, buf, (size_t)cap);
	SB_CHECK(ret == cap, "ghi day truoc buoc 8: ret=%zd errno=%d",
		 ret, errno);

	/* Bước 8: đầy, chờ POLLOUT 3000 ms, thread phụ đọc 10 byte sau 200 ms */
	memset(&arg, 0, sizeof(arg));
	arg.fd = fd;
	arg.is_write = 0;
	arg.delay_ms = 200;
	arg.len = 10;

	pfd.events = POLLOUT;
	pfd.revents = 0;
	t0 = sb_now_ms();
	rc = pthread_create(&th, NULL, poll_wake_thread, &arg);
	SB_CHECK(rc == 0, "buoc 8 pthread_create that bai: rc=%d", rc);

	errno = 0;
	pret = poll(&pfd, 1, 3000);
	dt = sb_now_ms() - t0;
	err = errno;
	pthread_join(th, NULL);

	SB_CHECK(arg.ret == 10,
		 "buoc 8 thread doc 10 byte that bai: ret=%zd errno=%d",
		 arg.ret, arg.err);
	SB_CHECK(pret == 1 && (pfd.revents & POLLOUT),
		 "buoc 8 poll(POLLOUT): pret=%d revents=0x%x errno=%d dt=%lldms",
		 pret, (unsigned int)pfd.revents, err, dt);
	SB_CHECK(dt >= 150 && dt <= 2500,
		 "buoc 8 thoi gian thuc day ngoai khoang 150-2500ms: dt=%lldms",
		 dt);

	close(fd);
	free(buf);
	return 0;
}

int main(void)
{
	static const struct sb_tc tcs[] = {
		{ "TC16", "R9",  "read voi con tro user khong hop le",  tc16, 0 },
		{ "TC17", "R9",  "write voi con tro user khong hop le", tc17, 0 },
		{ "TC18", "R10", "poll theo trang thai buffer",         tc18, 0 },
	};

	return sb_run_all(tcs, (int)(sizeof(tcs) / sizeof(tcs[0])));
}
