/* SPDX-License-Identifier: GPL-2.0 */
/*
 * sbtest.h - khung test dùng chung cho bộ test sbpipe.
 *
 * Mỗi chương trình test khai báo một mảng struct sb_tc rồi gọi sb_run_all().
 * Mỗi test case chạy trong một tiến trình con riêng, có giới hạn thời gian:
 * nếu driver bị deadlock thì test case đó bị tính KHÔNG ĐẠT thay vì treo cả
 * bộ test. Trước mỗi test case, hai thiết bị được rút sạch dữ liệu.
 *
 * Kết quả in ra theo dạng (run_tests.sh dựa vào đúng dạng này):
 *   [PASS] TC05 (R1) mô tả
 *   [FAIL] TC05 (R1) mô tả -- lý do
 */
#ifndef SBTEST_H
#define SBTEST_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/types.h>
#include <sys/wait.h>

#define SB_DEV0		"/dev/sbpipe0"
#define SB_DEV1		"/dev/sbpipe1"
#define SB_ATOMIC_MAX	64	/* ghi <= 64 byte là nguyên tử */
#define SB_BLOCK_MS	300	/* sau ngần này mà chưa trả về thì coi là đang ngủ */
#define SB_WAKE_MS	3000	/* sau khi được đánh thức phải trả về trong ngần này */
#define SB_TC_TIMEOUT_S	10	/* giới hạn thời gian mặc định của một test case */

/* ---------- thời gian ---------- */

static inline long long sb_now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static inline void sb_msleep(int ms)
{
	struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };

	while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
		;
}

/* ---------- kiểm tra điều kiện ---------- */

/*
 * SB_CHECK(điều_kiện, "định dạng", ...): nếu điều kiện sai thì in lý do và
 * làm test case trả về 1 (không đạt). Chỉ dùng trực tiếp trong hàm test case.
 */
#define SB_CHECK(cond, fmt, ...)					\
	do {								\
		if (!(cond)) {						\
			printf("    ly do: %s:%d: (%s) sai: " fmt "\n",	\
			       __FILE__, __LINE__, #cond, ##__VA_ARGS__); \
			fflush(stdout);					\
			return 1;					\
		}							\
	} while (0)

/* ---------- thiết bị ---------- */

/* Dung lượng ring buffer (tham số module capacity); -1 nếu không đọc được. */
static inline long sb_capacity(void)
{
	FILE *f = fopen("/sys/module/sbpipe/parameters/capacity", "r");
	long cap = -1;

	if (!f)
		return -1;
	if (fscanf(f, "%ld", &cap) != 1)
		cap = -1;
	fclose(f);
	return cap;
}

/* Đọc bỏ toàn bộ dữ liệu còn trong thiết bị. Trả 0 nếu thành công. */
static inline int sb_drain(const char *path)
{
	char tmp[4096];
	int fd = open(path, O_RDONLY | O_NONBLOCK);
	ssize_t r;

	if (fd < 0)
		return -1;
	do {
		r = read(fd, tmp, sizeof(tmp));
	} while (r > 0);
	close(fd);
	return 0;
}

/* Ghi đủ n byte (lặp khi ghi được một phần). Trả n, hoặc -1 khi lỗi. */
static inline ssize_t sb_write_all(int fd, const void *buf, size_t n)
{
	size_t done = 0;

	while (done < n) {
		ssize_t r = write(fd, (const char *)buf + done, n - done);

		if (r < 0)
			return -1;
		done += (size_t)r;
	}
	return (ssize_t)done;
}

/* Đọc đủ n byte (lặp khi đọc được một phần). Trả số byte đọc được, -1 khi lỗi. */
static inline ssize_t sb_read_all(int fd, void *buf, size_t n)
{
	size_t done = 0;

	while (done < n) {
		ssize_t r = read(fd, (char *)buf + done, n - done);

		if (r < 0)
			return -1;
		if (r == 0)
			break;
		done += (size_t)r;
	}
	return (ssize_t)done;
}

/* Mẫu dữ liệu kiểm chứng được: byte thứ i phụ thuộc seed và i. */
static inline unsigned char sb_pattern_byte(unsigned int seed, size_t i)
{
	return (unsigned char)((seed * 131u + (unsigned int)i * 7u + 13u) & 0xff);
}

static inline void sb_pattern_fill(void *buf, size_t n, unsigned int seed)
{
	size_t i;

	for (i = 0; i < n; i++)
		((unsigned char *)buf)[i] = sb_pattern_byte(seed, i);
}

/* Trả 0 nếu buf đúng mẫu, ngược lại trả (vị trí sai đầu tiên + 1). */
static inline size_t sb_pattern_check(const void *buf, size_t n, unsigned int seed)
{
	size_t i;

	for (i = 0; i < n; i++)
		if (((const unsigned char *)buf)[i] != sb_pattern_byte(seed, i))
			return i + 1;
	return 0;
}

/* ---------- con trỏ user không hợp lệ ---------- */

/* Một trang nhớ PROT_NONE: mọi truy cập từ kernel đều gây -EFAULT. */
static inline void *sb_bad_ptr(void)
{
	void *p = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	return p == MAP_FAILED ? NULL : p;
}

/*
 * Con trỏ có đúng valid byte đầu hợp lệ (đọc/ghi được), ngay sau đó là trang
 * PROT_NONE. Dùng để kiểm tra trường hợp chỉ một phần vùng nhớ hợp lệ.
 */
static inline void *sb_edge_ptr(size_t valid)
{
	long ps = sysconf(_SC_PAGESIZE);
	char *p = mmap(NULL, (size_t)ps * 2, PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	if (p == MAP_FAILED || valid > (size_t)ps)
		return NULL;
	if (mprotect(p + ps, (size_t)ps, PROT_NONE) != 0)
		return NULL;
	return p + ps - valid;
}

/* ---------- một lời gọi read()/write() chạy trong thread riêng ---------- */

/*
 * Dùng để kiểm tra lời gọi có đang ngủ hay không:
 *   struct sb_io io;
 *   sb_io_start(&io, fd, buf, len, 0);       // read() trong thread riêng
 *   sb_msleep(SB_BLOCK_MS);
 *   SB_CHECK(!sb_io_done(&io), "read phai dang ngu");
 *   ... đánh thức ...
 *   SB_CHECK(sb_io_wait(&io, SB_WAKE_MS), "read phai thuc day");
 *   io.ret, io.err là giá trị trả về và errno của lời gọi.
 */
struct sb_io {
	int fd;
	void *buf;
	size_t len;
	int is_write;
	pthread_t th;
	int done;		/* 1 khi lời gọi đã trả về (đọc bằng sb_io_done) */
	ssize_t ret;
	int err;
	long long t_start_ms;
	long long t_done_ms;
};

static inline void *sb_io_thread(void *arg)
{
	struct sb_io *io = arg;
	ssize_t r;

	errno = 0;
	if (io->is_write)
		r = write(io->fd, io->buf, io->len);
	else
		r = read(io->fd, io->buf, io->len);
	io->err = errno;
	io->ret = r;
	io->t_done_ms = sb_now_ms();
	__atomic_store_n(&io->done, 1, __ATOMIC_SEQ_CST);
	return NULL;
}

static inline int sb_io_start(struct sb_io *io, int fd, void *buf, size_t len,
			      int is_write)
{
	memset(io, 0, sizeof(*io));
	io->fd = fd;
	io->buf = buf;
	io->len = len;
	io->is_write = is_write;
	io->t_start_ms = sb_now_ms();
	return pthread_create(&io->th, NULL, sb_io_thread, io);
}

static inline int sb_io_done(struct sb_io *io)
{
	return __atomic_load_n(&io->done, __ATOMIC_SEQ_CST);
}

/* Chờ tối đa timeout_ms; trả 1 nếu lời gọi đã trả về, 0 nếu vẫn đang ngủ. */
static inline int sb_io_wait(struct sb_io *io, int timeout_ms)
{
	long long deadline = sb_now_ms() + timeout_ms;

	while (!sb_io_done(io)) {
		if (sb_now_ms() > deadline)
			return 0;
		sb_msleep(5);
	}
	pthread_join(io->th, NULL);
	return 1;
}

/* ---------- chạy danh sách test case ---------- */

struct sb_tc {
	const char *id;		/* mã số, ví dụ "TC05" */
	const char *req;	/* yêu cầu được kiểm tra, ví dụ "R1" */
	const char *name;	/* mô tả ngắn (không dấu) */
	int (*fn)(void);	/* trả 0 nếu đạt, khác 0 nếu không đạt */
	int timeout_s;		/* 0 = SB_TC_TIMEOUT_S */
};

/* Chạy lần lượt các test case; trả 0 nếu tất cả đạt, 1 nếu có test không đạt. */
static inline int sb_run_all(const struct sb_tc *tcs, int n)
{
	int failed = 0;
	int i;

	setvbuf(stdout, NULL, _IOLBF, 0);
	for (i = 0; i < n; i++) {
		int timeout_s = tcs[i].timeout_s ? tcs[i].timeout_s : SB_TC_TIMEOUT_S;
		long long deadline;
		const char *why = "";
		int status = 0, timed_out = 0, ok;
		pid_t pid;

		sb_drain(SB_DEV0);
		sb_drain(SB_DEV1);
		fflush(stdout);

		pid = fork();
		if (pid < 0) {
			printf("[FAIL] %s (%s) %s -- fork loi\n",
			       tcs[i].id, tcs[i].req, tcs[i].name);
			failed = 1;
			continue;
		}
		if (pid == 0) {
			int rc;

			setpgid(0, 0);
			/* Nếu chương trình test bị kết thúc từ ngoài thì test case cũng phải chết theo. */
			prctl(PR_SET_PDEATHSIG, SIGKILL);
			rc = tcs[i].fn();
			fflush(stdout);
			_exit(rc ? 1 : 0);
		}
		setpgid(pid, pid);

		deadline = sb_now_ms() + (long long)timeout_s * 1000;
		while (waitpid(pid, &status, WNOHANG) != pid) {
			if (sb_now_ms() > deadline) {
				timed_out = 1;
				kill(-pid, SIGKILL);
				waitpid(pid, &status, 0);
				break;
			}
			sb_msleep(10);
		}
		kill(-pid, SIGKILL);	/* dọn tiến trình/thread còn sót của test case */

		ok = !timed_out && WIFEXITED(status) && WEXITSTATUS(status) == 0;
		if (timed_out)
			why = " -- qua thoi gian (nghi deadlock)";
		else if (WIFSIGNALED(status))
			why = " -- chuong trinh test bi tin hieu ket thuc";
		printf("[%s] %s (%s) %s%s\n", ok ? "PASS" : "FAIL",
		       tcs[i].id, tcs[i].req, tcs[i].name, why);
		if (!ok)
			failed = 1;
	}
	sb_drain(SB_DEV0);
	sb_drain(SB_DEV1);
	return failed;
}

#endif /* SBTEST_H */
