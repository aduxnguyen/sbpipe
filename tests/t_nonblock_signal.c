#include "sbtest.h"

/*
 * t_nonblock_signal.c - kiểm thử chế độ O_NONBLOCK và xử lý tín hiệu khi ngủ
 * (TC13, TC14, TC15).
 */

static volatile sig_atomic_t sig_count;

static void sigusr1_handler(int signo)
{
	(void)signo;
	sig_count++;
}

/* Cài handler SIGUSR1 với hoặc không có cờ SA_RESTART, đồng thời bỏ chặn. */
static int setup_sigusr1(int restart)
{
	struct sigaction sa;
	sigset_t set;

	sigemptyset(&set);
	sigaddset(&set, SIGUSR1);
	if (pthread_sigmask(SIG_UNBLOCK, &set, NULL) != 0)
		return -1;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = sigusr1_handler;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = restart ? SA_RESTART : 0;
	return sigaction(SIGUSR1, &sa, NULL);
}

/* TC13 (R7): O_NONBLOCK trả EAGAIN khi lẽ ra phải ngủ, không bị treo. */
static int tc13(void)
{
	long cap_l = sb_capacity();
	size_t cap, bad;
	unsigned char *wbuf;
	unsigned char extra[100];
	unsigned char rbuf[10];
	long long t0, dt;
	ssize_t ret;
	int fd, err;

	SB_CHECK(cap_l >= 10, "sb_capacity() khong hop le: %ld", cap_l);
	cap = (size_t)cap_l;

	wbuf = malloc(cap);
	SB_CHECK(wbuf != NULL, "malloc(%zu) that bai", cap);
	sb_pattern_fill(wbuf, cap, 13);
	sb_pattern_fill(extra, sizeof(extra), 14);

	fd = open(SB_DEV0, O_RDWR | O_NONBLOCK);
	SB_CHECK(fd >= 0, "open(%s) that bai: fd=%d errno=%d",
		 SB_DEV0, fd, errno);

	/* 1. Đọc 10 byte khi buffer rỗng -> -1/EAGAIN. */
	t0 = sb_now_ms();
	errno = 0;
	ret = read(fd, rbuf, sizeof(rbuf));
	err = errno;
	dt = sb_now_ms() - t0;
	SB_CHECK(ret == -1 && err == EAGAIN,
		 "read khi rong: ret=%zd errno=%d (mong doi -1/EAGAIN)",
		 ret, err);
	SB_CHECK(dt <= 500, "read khi rong mat %lld ms (> 500 ms)", dt);

	/* 2. Ghi đầy CAP byte -> trả CAP. */
	t0 = sb_now_ms();
	errno = 0;
	ret = write(fd, wbuf, cap);
	err = errno;
	dt = sb_now_ms() - t0;
	SB_CHECK(ret == (ssize_t)cap,
		 "write CAP byte: ret=%zd errno=%d (mong doi %zu)",
		 ret, err, cap);
	SB_CHECK(dt <= 500, "write CAP byte mat %lld ms (> 500 ms)", dt);

	/* 3. Ghi 1 byte khi buffer đầy -> -1/EAGAIN. */
	t0 = sb_now_ms();
	errno = 0;
	ret = write(fd, extra, 1);
	err = errno;
	dt = sb_now_ms() - t0;
	SB_CHECK(ret == -1 && err == EAGAIN,
		 "write 1 byte khi day: ret=%zd errno=%d (mong doi -1/EAGAIN)",
		 ret, err);
	SB_CHECK(dt <= 500, "write 1 byte khi day mat %lld ms (> 500 ms)", dt);

	/* 4. Ghi 100 byte khi buffer đầy -> -1/EAGAIN. */
	t0 = sb_now_ms();
	errno = 0;
	ret = write(fd, extra, sizeof(extra));
	err = errno;
	dt = sb_now_ms() - t0;
	SB_CHECK(ret == -1 && err == EAGAIN,
		 "write 100 byte khi day: ret=%zd errno=%d (mong doi -1/EAGAIN)",
		 ret, err);
	SB_CHECK(dt <= 500, "write 100 byte khi day mat %lld ms (> 500 ms)", dt);

	/* 5. Đọc 10 byte khi có dữ liệu -> trả 10 byte đúng mẫu. */
	memset(rbuf, 0, sizeof(rbuf));
	t0 = sb_now_ms();
	errno = 0;
	ret = read(fd, rbuf, sizeof(rbuf));
	err = errno;
	dt = sb_now_ms() - t0;
	SB_CHECK(ret == 10,
		 "read 10 byte: ret=%zd errno=%d (mong doi 10)", ret, err);
	SB_CHECK(dt <= 500, "read 10 byte mat %lld ms (> 500 ms)", dt);
	bad = sb_pattern_check(rbuf, 10, 13);
	SB_CHECK(bad == 0, "du lieu doc sai mau tai byte %zu", bad);

	SB_CHECK(close(fd) == 0, "close(fd) that bai: errno=%d", errno);
	free(wbuf);
	return 0;
}

/* TC14 (R8): read() đang ngủ nhận tín hiệu SIGUSR1 (không và có SA_RESTART). */
static int tc14(void)
{
	struct sb_io io;
	char rbuf[64];
	ssize_t ret;
	int fd_r, fd_w, rc, err;

	fd_r = open(SB_DEV0, O_RDONLY);
	SB_CHECK(fd_r >= 0, "open(O_RDONLY) that bai: fd=%d errno=%d",
		 fd_r, errno);
	fd_w = open(SB_DEV0, O_WRONLY);
	SB_CHECK(fd_w >= 0, "open(O_WRONLY) that bai: fd=%d errno=%d",
		 fd_w, errno);

	/* (a) Không có SA_RESTART: read() bị ngắt trả -1/EINTR. */
	sig_count = 0;
	SB_CHECK(setup_sigusr1(0) == 0,
		 "setup_sigusr1(0) that bai: errno=%d", errno);

	memset(rbuf, 0, sizeof(rbuf));
	rc = sb_io_start(&io, fd_r, rbuf, sizeof(rbuf), 0);
	SB_CHECK(rc == 0, "sb_io_start(read a) that bai: rc=%d", rc);

	sb_msleep(SB_BLOCK_MS);
	SB_CHECK(!sb_io_done(&io),
		 "read() o buoc (a) phai dang ngu (ret=%zd errno=%d)",
		 io.ret, io.err);

	rc = pthread_kill(io.th, SIGUSR1);
	SB_CHECK(rc == 0, "pthread_kill(read a) that bai: rc=%d", rc);

	SB_CHECK(sb_io_wait(&io, SB_WAKE_MS),
		 "read() khong thuc day sau SIGUSR1 (khong SA_RESTART)");
	SB_CHECK(io.ret == -1 && io.err == EINTR,
		 "read() sau SIGUSR1: ret=%zd errno=%d (mong doi -1/EINTR)",
		 io.ret, io.err);
	SB_CHECK(sig_count == 1,
		 "handler o buoc (a) chay %d lan (mong doi 1)", (int)sig_count);

	/* Kiểm tra thiết bị không hỏng trạng thái: ghi 3 byte rồi đọc lại. */
	errno = 0;
	ret = write(fd_w, "ABC", 3);
	err = errno;
	SB_CHECK(ret == 3, "write 3 byte sau EINTR: ret=%zd errno=%d", ret, err);

	memset(rbuf, 0, sizeof(rbuf));
	errno = 0;
	ret = read(fd_r, rbuf, sizeof(rbuf));
	err = errno;
	SB_CHECK(ret == 3, "read 3 byte sau EINTR: ret=%zd errno=%d", ret, err);
	SB_CHECK(memcmp(rbuf, "ABC", 3) == 0,
		 "du lieu 3 byte sau EINTR sai: '%.*s'", 3, rbuf);

	/* (b) Có SA_RESTART: handler chạy nhưng read() tự gọi lại và ngủ tiếp. */
	sig_count = 0;
	SB_CHECK(setup_sigusr1(1) == 0,
		 "setup_sigusr1(1) that bai: errno=%d", errno);

	memset(rbuf, 0, sizeof(rbuf));
	rc = sb_io_start(&io, fd_r, rbuf, sizeof(rbuf), 0);
	SB_CHECK(rc == 0, "sb_io_start(read b) that bai: rc=%d", rc);

	sb_msleep(SB_BLOCK_MS);
	SB_CHECK(!sb_io_done(&io),
		 "read() o buoc (b) phai dang ngu (ret=%zd errno=%d)",
		 io.ret, io.err);

	rc = pthread_kill(io.th, SIGUSR1);
	SB_CHECK(rc == 0, "pthread_kill(read b) that bai: rc=%d", rc);

	sb_msleep(SB_BLOCK_MS);
	SB_CHECK(sig_count == 1,
		 "handler o buoc (b) chay %d lan (mong doi 1)", (int)sig_count);
	SB_CHECK(!sb_io_done(&io),
		 "read() voi SA_RESTART phai tiep tuc ngu (ret=%zd errno=%d)",
		 io.ret, io.err);

	errno = 0;
	ret = write(fd_w, "DATA", 4);
	err = errno;
	SB_CHECK(ret == 4, "write 4 byte DATA: ret=%zd errno=%d", ret, err);

	SB_CHECK(sb_io_wait(&io, SB_WAKE_MS),
		 "read() khong thuc day sau khi ghi DATA");
	SB_CHECK(io.ret == 4,
		 "read() sau khi ghi DATA: ret=%zd errno=%d (mong doi 4)",
		 io.ret, io.err);
	SB_CHECK(memcmp(rbuf, "DATA", 4) == 0,
		 "du lieu doc duoc sai: '%.*s'", 4, rbuf);

	SB_CHECK(close(fd_r) == 0, "close(fd_r) that bai: errno=%d", errno);
	SB_CHECK(close(fd_w) == 0, "close(fd_w) that bai: errno=%d", errno);
	return 0;
}

/* TC15 (R8): write() đang ngủ nhận tín hiệu SIGUSR1 (không và có SA_RESTART). */
static int tc15(void)
{
	long cap_l = sb_capacity();
	size_t cap, rest_cap, total, expected_rest, bad;
	unsigned char *pat9, *rest;
	unsigned char pat_a[64];
	unsigned char pat10[64];
	unsigned char r100[100];
	struct sb_io io;
	ssize_t ret;
	int fd_w, fd_r, rc, err;

	SB_CHECK(cap_l >= 100, "sb_capacity() khong hop le: %ld", cap_l);
	cap = (size_t)cap_l;
	rest_cap = cap + 128;

	pat9 = malloc(cap);
	SB_CHECK(pat9 != NULL, "malloc(pat9, %zu) that bai", cap);
	rest = malloc(rest_cap);
	SB_CHECK(rest != NULL, "malloc(rest, %zu) that bai", rest_cap);

	sb_pattern_fill(pat9, cap, 9);
	sb_pattern_fill(pat_a, sizeof(pat_a), 99);
	sb_pattern_fill(pat10, sizeof(pat10), 10);

	fd_w = open(SB_DEV0, O_WRONLY);
	SB_CHECK(fd_w >= 0, "open(O_WRONLY) that bai: fd=%d errno=%d",
		 fd_w, errno);
	fd_r = open(SB_DEV0, O_RDONLY | O_NONBLOCK);
	SB_CHECK(fd_r >= 0, "open(O_RDONLY|O_NONBLOCK) that bai: fd=%d errno=%d",
		 fd_r, errno);

	/* Điều kiện ban đầu: ghi đầy CAP byte Mẫu(9). */
	errno = 0;
	ret = sb_write_all(fd_w, pat9, cap);
	err = errno;
	SB_CHECK(ret == (ssize_t)cap,
		 "sb_write_all CAP byte Mau(9): ret=%zd errno=%d", ret, err);

	/* (a) Không có SA_RESTART: write() 64 byte bị ngắt trả -1/EINTR. */
	sig_count = 0;
	SB_CHECK(setup_sigusr1(0) == 0,
		 "setup_sigusr1(0) that bai: errno=%d", errno);

	rc = sb_io_start(&io, fd_w, pat_a, sizeof(pat_a), 1);
	SB_CHECK(rc == 0, "sb_io_start(write a) that bai: rc=%d", rc);

	sb_msleep(SB_BLOCK_MS);
	SB_CHECK(!sb_io_done(&io),
		 "write() o buoc (a) phai dang ngu (ret=%zd errno=%d)",
		 io.ret, io.err);

	rc = pthread_kill(io.th, SIGUSR1);
	SB_CHECK(rc == 0, "pthread_kill(write a) that bai: rc=%d", rc);

	SB_CHECK(sb_io_wait(&io, SB_WAKE_MS),
		 "write() khong thuc day sau SIGUSR1 (khong SA_RESTART)");
	SB_CHECK(io.ret == -1 && io.err == EINTR,
		 "write() sau SIGUSR1: ret=%zd errno=%d (mong doi -1/EINTR)",
		 io.ret, io.err);
	SB_CHECK(sig_count == 1,
		 "handler o buoc (a) chay %d lan (mong doi 1)", (int)sig_count);

	/* (b) Có SA_RESTART: write() 64 byte Mẫu(10) tiếp tục ngủ sau tín hiệu. */
	sig_count = 0;
	SB_CHECK(setup_sigusr1(1) == 0,
		 "setup_sigusr1(1) that bai: errno=%d", errno);

	rc = sb_io_start(&io, fd_w, pat10, sizeof(pat10), 1);
	SB_CHECK(rc == 0, "sb_io_start(write b) that bai: rc=%d", rc);

	sb_msleep(SB_BLOCK_MS);
	SB_CHECK(!sb_io_done(&io),
		 "write() o buoc (b) phai dang ngu (ret=%zd errno=%d)",
		 io.ret, io.err);

	rc = pthread_kill(io.th, SIGUSR1);
	SB_CHECK(rc == 0, "pthread_kill(write b) that bai: rc=%d", rc);

	sb_msleep(SB_BLOCK_MS);
	SB_CHECK(sig_count == 1,
		 "handler o buoc (b) chay %d lan (mong doi 1)", (int)sig_count);
	SB_CHECK(!sb_io_done(&io),
		 "write() voi SA_RESTART phai tiep tuc ngu (ret=%zd errno=%d)",
		 io.ret, io.err);

	/* Đọc 100 byte giải phóng chỗ: phải đúng Mẫu(9)[0..100), write() trả 64. */
	memset(r100, 0, sizeof(r100));
	errno = 0;
	ret = read(fd_r, r100, sizeof(r100));
	err = errno;
	SB_CHECK(ret == 100,
		 "read 100 byte: ret=%zd errno=%d (mong doi 100)", ret, err);
	bad = sb_pattern_check(r100, 100, 9);
	SB_CHECK(bad == 0,
		 "100 byte dau sai Mau(9) tai vi tri %zu", bad);

	SB_CHECK(sb_io_wait(&io, SB_WAKE_MS),
		 "write() khong thuc day sau khi doc 100 byte");
	SB_CHECK(io.ret == 64,
		 "write() sau khi co cho: ret=%zd errno=%d (mong doi 64)",
		 io.ret, io.err);

	/* Đọc hết phần còn lại: Mẫu(9)[100..CAP) rồi Mẫu(10)[0..64). */
	total = 0;
	for (;;) {
		SB_CHECK(total < rest_cap,
			 "du lieu con lai vuot qua gioi han (%zu byte)", total);
		errno = 0;
		ret = read(fd_r, rest + total, rest_cap - total);
		err = errno;
		if (ret == -1 && err == EAGAIN)
			break;
		SB_CHECK(ret > 0,
			 "read phan con lai that bai: ret=%zd errno=%d",
			 ret, err);
		total += (size_t)ret;
	}

	expected_rest = (cap - 100) + 64;
	SB_CHECK(total == expected_rest,
		 "so byte con lai=%zu (mong doi %zu)", total, expected_rest);
	SB_CHECK(memcmp(rest, pat9 + 100, cap - 100) == 0,
		 "phan Mau(9)[100..CAP) khong khop");
	bad = sb_pattern_check(rest + (cap - 100), 64, 10);
	SB_CHECK(bad == 0,
		 "phan Mau(10)[0..64) sai tai vi tri %zu", bad);

	SB_CHECK(close(fd_r) == 0, "close(fd_r) that bai: errno=%d", errno);
	SB_CHECK(close(fd_w) == 0, "close(fd_w) that bai: errno=%d", errno);
	free(pat9);
	free(rest);
	return 0;
}

int main(void)
{
	static const struct sb_tc tcs[] = {
		{
			.id        = "TC13",
			.req       = "R7",
			.name      = "O_NONBLOCK tra EAGAIN",
			.fn        = tc13,
			.timeout_s = 0,
		},
		{
			.id        = "TC14",
			.req       = "R8",
			.name      = "read() dang ngu nhan tin hieu",
			.fn        = tc14,
			.timeout_s = 0,
		},
		{
			.id        = "TC15",
			.req       = "R8",
			.name      = "write() dang ngu nhan tin hieu",
			.fn        = tc15,
			.timeout_s = 0,
		},
	};

	return sb_run_all(tcs, (int)(sizeof(tcs) / sizeof(tcs[0])));
}
