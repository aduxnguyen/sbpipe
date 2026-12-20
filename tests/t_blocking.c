#include "sbtest.h"

/*
 * tests/t_blocking.c - kiểm thử hành vi ngủ/thức dậy, EOF, ghi nguyên tử <= 64
 * byte và quy tắc không giữ lock khi ngủ (TC07, TC08, TC10, TC11, TC21).
 */

/* So sánh hai vùng nhớ; trả 0 nếu khớp, hoặc (vị trí sai đầu tiên + 1). */
static size_t find_diff(const void *actual, const void *expected, size_t n)
{
	const unsigned char *a = actual;
	const unsigned char *e = expected;
	size_t i;

	for (i = 0; i < n; i++) {
		if (a[i] != e[i])
			return i + 1;
	}
	return 0;
}

/* TC07 (R2): read() ngủ khi buffer rỗng và thức dậy khi có dữ liệu. */
static int tc07(void)
{
	char buf[100];
	struct sb_io io;
	int fd_r, fd_w, rc;
	ssize_t w;

	fd_r = open(SB_DEV0, O_RDONLY);
	SB_CHECK(fd_r >= 0, "open(O_RDONLY) that bai: ret=%d errno=%d",
		 fd_r, errno);

	fd_w = open(SB_DEV0, O_WRONLY);
	SB_CHECK(fd_w >= 0, "open(O_WRONLY) that bai: ret=%d errno=%d",
		 fd_w, errno);

	memset(buf, 0, sizeof(buf));
	rc = sb_io_start(&io, fd_r, buf, sizeof(buf), 0);
	SB_CHECK(rc == 0, "sb_io_start(read) that bai: rc=%d", rc);

	/* Sau SB_BLOCK_MS, read() vẫn phải đang ngủ vì buffer rỗng và còn writer. */
	sb_msleep(SB_BLOCK_MS);
	SB_CHECK(!sb_io_done(&io),
		 "read() tra ve som khi buffer rong: ret=%zd errno=%d",
		 io.ret, io.err);

	/* Ghi "HELLO" để đánh thức tiến trình đọc. */
	errno = 0;
	w = write(fd_w, "HELLO", 5);
	SB_CHECK(w == 5, "write('HELLO', 5) tra %zd errno=%d (mong doi 5)",
		 w, errno);

	SB_CHECK(sb_io_wait(&io, SB_WAKE_MS),
		 "read() khong thuc day trong %d ms", SB_WAKE_MS);
	SB_CHECK(io.ret == 5,
		 "read() tra %zd errno=%d (mong doi 5)", io.ret, io.err);
	SB_CHECK(memcmp(buf, "HELLO", 5) == 0,
		 "du lieu doc sai: '%.5s' (mong doi 'HELLO')", buf);

	SB_CHECK(close(fd_w) == 0, "close(fd_w) that bai: errno=%d", errno);
	SB_CHECK(close(fd_r) == 0, "close(fd_r) that bai: errno=%d", errno);
	return 0;
}

/* TC08 (R3): EOF khi buffer rỗng và không còn tiến trình ghi. */
static int tc08(void)
{
	char buf[100];
	struct sb_io io;
	int fd_r, fd_w, rc;
	ssize_t w, r;
	long long dt;

	/* (a) Không có phiên ghi: read() phải trả 0 ngay trong 1000 ms. */
	fd_r = open(SB_DEV0, O_RDONLY);
	SB_CHECK(fd_r >= 0, "buoc (a): open(O_RDONLY) that bai: ret=%d errno=%d",
		 fd_r, errno);

	rc = sb_io_start(&io, fd_r, buf, sizeof(buf), 0);
	SB_CHECK(rc == 0, "buoc (a): sb_io_start(read) that bai: rc=%d", rc);
	SB_CHECK(sb_io_wait(&io, 1000),
		 "buoc (a): read() khong tra ve trong 1000 ms khi khong co writer");
	dt = io.t_done_ms - io.t_start_ms;
	SB_CHECK(dt <= 1000,
		 "buoc (a): read() mat %lld ms (> 1000 ms)", dt);
	SB_CHECK(io.ret == 0,
		 "buoc (a): read() tra %zd errno=%d (mong doi 0)",
		 io.ret, io.err);

	/* (b) Mở thêm phiên ghi: read() ngủ, đóng phiên ghi thì thức dậy trả 0. */
	fd_w = open(SB_DEV0, O_WRONLY);
	SB_CHECK(fd_w >= 0, "buoc (b): open(O_WRONLY) that bai: ret=%d errno=%d",
		 fd_w, errno);

	rc = sb_io_start(&io, fd_r, buf, sizeof(buf), 0);
	SB_CHECK(rc == 0, "buoc (b): sb_io_start(read) that bai: rc=%d", rc);

	sb_msleep(SB_BLOCK_MS);
	SB_CHECK(!sb_io_done(&io),
		 "buoc (b): read() khong ngu khi con writer: ret=%zd errno=%d",
		 io.ret, io.err);

	SB_CHECK(close(fd_w) == 0,
		 "buoc (b): close(fd_w) that bai: errno=%d", errno);

	SB_CHECK(sb_io_wait(&io, SB_WAKE_MS),
		 "buoc (b): read() khong thuc day trong %d ms sau khi dong writer",
		 SB_WAKE_MS);
	SB_CHECK(io.ret == 0,
		 "buoc (b): read() tra %zd errno=%d (mong doi 0)",
		 io.ret, io.err);

	/* (c) Ghi 3 byte "xyz" rồi đóng writer: đọc lần 1 trả "xyz", lần 2 trả 0. */
	fd_w = open(SB_DEV0, O_WRONLY);
	SB_CHECK(fd_w >= 0, "buoc (c): open(O_WRONLY) that bai: ret=%d errno=%d",
		 fd_w, errno);

	errno = 0;
	w = write(fd_w, "xyz", 3);
	SB_CHECK(w == 3, "buoc (c): write('xyz', 3) tra %zd errno=%d (mong doi 3)",
		 w, errno);
	SB_CHECK(close(fd_w) == 0,
		 "buoc (c): close(fd_w) that bai: errno=%d", errno);

	memset(buf, 0, sizeof(buf));
	errno = 0;
	r = read(fd_r, buf, 100);
	SB_CHECK(r == 3,
		 "buoc (c): doc lan 1 tra %zd errno=%d (mong doi 3)", r, errno);
	SB_CHECK(memcmp(buf, "xyz", 3) == 0,
		 "buoc (c): du lieu doc lan 1 sai: '%.3s' (mong doi 'xyz')", buf);

	errno = 0;
	r = read(fd_r, buf, 100);
	SB_CHECK(r == 0,
		 "buoc (c): doc lan 2 tra %zd errno=%d (mong doi 0/EOF)",
		 r, errno);

	SB_CHECK(close(fd_r) == 0, "close(fd_r) that bai: errno=%d", errno);
	return 0;
}

/* TC10 (R5): write() ngủ khi buffer đầy và thức dậy khi có chỗ trống. */
static int tc10(void)
{
	long cap_l = sb_capacity();
	size_t cap, bad;
	unsigned char *pat3, *rbuf;
	unsigned char pat4[100], first10[10] = { 0 };
	struct sb_io io;
	int fd_w, fd_r, rc;
	ssize_t w, r, total;

	SB_CHECK(cap_l > 10, "sb_capacity() khong hop le: %ld", cap_l);
	cap = (size_t)cap_l;

	fd_w = open(SB_DEV0, O_WRONLY);
	SB_CHECK(fd_w >= 0, "open(O_WRONLY) that bai: ret=%d errno=%d",
		 fd_w, errno);

	fd_r = open(SB_DEV0, O_RDONLY);
	SB_CHECK(fd_r >= 0, "open(O_RDONLY) that bai: ret=%d errno=%d",
		 fd_r, errno);

	pat3 = malloc(cap);
	rbuf = calloc(cap + sizeof(pat4), 1);
	SB_CHECK(pat3 != NULL && rbuf != NULL, "malloc that bai");

	sb_pattern_fill(pat3, cap, 3);
	sb_pattern_fill(pat4, sizeof(pat4), 4);

	/* Ghi đầy CAP byte Mẫu(3). */
	errno = 0;
	w = sb_write_all(fd_w, pat3, cap);
	SB_CHECK(w == (ssize_t)cap,
		 "ghi day CAP byte Mau(3) that bai: ret=%zd cap=%zu errno=%d",
		 w, cap, errno);

	/* Ghi thêm 100 byte Mẫu(4) trong thread riêng: phải ngủ vì buffer đầy. */
	rc = sb_io_start(&io, fd_w, pat4, sizeof(pat4), 1);
	SB_CHECK(rc == 0, "sb_io_start(write) that bai: rc=%d", rc);

	sb_msleep(SB_BLOCK_MS);
	SB_CHECK(!sb_io_done(&io),
		 "write(100) khong ngu khi buffer day: ret=%zd errno=%d",
		 io.ret, io.err);

	/* Đọc 10 byte để giải phóng 10 byte trống. */
	errno = 0;
	r = read(fd_r, first10, sizeof(first10));
	SB_CHECK(r == 10, "read(10) tra %zd errno=%d (mong doi 10)", r, errno);
	bad = find_diff(first10, pat3, 10);
	SB_CHECK(bad == 0,
		 "10 byte dau sai tai vi tri %zu: got=0x%02x exp=0x%02x",
		 bad - 1,
		 (unsigned int)(bad ? first10[bad - 1] : 0),
		 (unsigned int)(bad ? pat3[bad - 1] : 0));

	/* write(100) thức dậy, ghi phần vừa đủ 10 byte trống và trả 10. */
	SB_CHECK(sb_io_wait(&io, SB_WAKE_MS),
		 "write(100) khong thuc day trong %d ms", SB_WAKE_MS);
	SB_CHECK(io.ret == 10,
		 "write(100) tra %zd errno=%d (mong doi 10)", io.ret, io.err);

	/* Đóng phiên ghi và đọc hết tới EOF: phải nhận đúng CAP byte. */
	SB_CHECK(close(fd_w) == 0, "close(fd_w) that bai: errno=%d", errno);

	errno = 0;
	total = sb_read_all(fd_r, rbuf, cap + sizeof(pat4));
	SB_CHECK(total == (ssize_t)cap,
		 "phan doc het toi EOF dai %zd errno=%d (mong doi %zu)",
		 total, errno, cap);

	bad = find_diff(rbuf, pat3 + 10, cap - 10);
	SB_CHECK(bad == 0,
		 "phan Mau(3)[10..CAP) sai tai vi tri %zu: got=0x%02x exp=0x%02x",
		 bad - 1,
		 (unsigned int)(bad ? rbuf[bad - 1] : 0),
		 (unsigned int)(bad ? pat3[10 + bad - 1] : 0));

	bad = find_diff(rbuf + (cap - 10), pat4, 10);
	SB_CHECK(bad == 0,
		 "phan Mau(4)[0..10) sai tai vi tri %zu: got=0x%02x exp=0x%02x",
		 bad - 1,
		 (unsigned int)(bad ? rbuf[cap - 10 + bad - 1] : 0),
		 (unsigned int)(bad ? pat4[bad - 1] : 0));

	SB_CHECK(close(fd_r) == 0, "close(fd_r) that bai: errno=%d", errno);
	free(pat3);
	free(rbuf);
	return 0;
}

/* TC11 (R6): ghi tối đa 64 byte là nguyên tử (một tiến trình ghi). */
static int tc11(void)
{
	long cap_l = sb_capacity();
	size_t cap, total, rem5, bad;
	unsigned char *pat5, *rbuf;
	unsigned char pat6[SB_ATOMIC_MAX], probe64[SB_ATOMIC_MAX], b1 = 0;
	struct sb_io io;
	int fd_w, fd_wn, fd_r, rc;
	ssize_t w, r;

	SB_CHECK(cap_l >= 74, "sb_capacity() khong hop le: %ld", cap_l);
	cap = (size_t)cap_l;

	fd_w = open(SB_DEV0, O_WRONLY);
	SB_CHECK(fd_w >= 0, "open(fd_w) that bai: ret=%d errno=%d",
		 fd_w, errno);

	fd_wn = open(SB_DEV0, O_WRONLY | O_NONBLOCK);
	SB_CHECK(fd_wn >= 0, "open(fd_wn) that bai: ret=%d errno=%d",
		 fd_wn, errno);

	fd_r = open(SB_DEV0, O_RDONLY | O_NONBLOCK);
	SB_CHECK(fd_r >= 0, "open(fd_r) that bai: ret=%d errno=%d",
		 fd_r, errno);

	pat5 = malloc(cap);
	rbuf = calloc(cap + SB_ATOMIC_MAX, 1);
	SB_CHECK(pat5 != NULL && rbuf != NULL, "malloc that bai");

	sb_pattern_fill(pat5, cap - 10, 5);
	sb_pattern_fill(pat6, sizeof(pat6), 6);
	memset(probe64, 'X', sizeof(probe64));

	/* Bước 1: ghi CAP - 10 byte Mẫu(5) qua fd_w (còn trống 10 byte). */
	errno = 0;
	w = sb_write_all(fd_w, pat5, cap - 10);
	SB_CHECK(w == (ssize_t)(cap - 10),
		 "buoc 1: ghi CAP-10 byte tra %zd errno=%d (mong doi %zu)",
		 w, errno, cap - 10);

	/* Bước 2: write(fd_wn, 64) phải trả -1/EAGAIN, không ghi một phần. */
	errno = 0;
	w = write(fd_wn, probe64, SB_ATOMIC_MAX);
	SB_CHECK(w == -1 && errno == EAGAIN,
		 "buoc 2: write(fd_wn, 64) tra %zd errno=%d (mong doi -1/EAGAIN)",
		 w, errno);

	/* Bước 3: write(fd_wn, "0123456789", 10) trả 10 (buffer đầy). */
	errno = 0;
	w = write(fd_wn, "0123456789", 10);
	SB_CHECK(w == 10,
		 "buoc 3: write(fd_wn, 10) tra %zd errno=%d (mong doi 10)",
		 w, errno);

	/* Bước 4: đọc 30 byte, khớp Mẫu(5)[0..30) (còn trống 30 byte). */
	errno = 0;
	r = read(fd_r, rbuf, 30);
	SB_CHECK(r == 30, "buoc 4: read(30) tra %zd errno=%d (mong doi 30)",
		 r, errno);
	bad = find_diff(rbuf, pat5, 30);
	SB_CHECK(bad == 0,
		 "buoc 4: Mau(5)[0..30) sai tai vi tri %zu: got=0x%02x exp=0x%02x",
		 bad - 1,
		 (unsigned int)(bad ? rbuf[bad - 1] : 0),
		 (unsigned int)(bad ? pat5[bad - 1] : 0));

	/* Bước 5: write(fd_w, Mẫu(6), 64) ngủ vì chỉ còn trống 30 byte. */
	rc = sb_io_start(&io, fd_w, pat6, SB_ATOMIC_MAX, 1);
	SB_CHECK(rc == 0, "buoc 5: sb_io_start(write 64) that bai: rc=%d", rc);

	sb_msleep(SB_BLOCK_MS);
	SB_CHECK(!sb_io_done(&io),
		 "buoc 5: write(64) khong ngu khi con 30 byte trong: ret=%zd errno=%d",
		 io.ret, io.err);

	/* Bước 6: đọc 33 byte (còn trống 63 byte); write(64) vẫn phải ngủ. */
	errno = 0;
	r = read(fd_r, rbuf, 33);
	SB_CHECK(r == 33, "buoc 6: read(33) tra %zd errno=%d (mong doi 33)",
		 r, errno);
	bad = find_diff(rbuf, pat5 + 30, 33);
	SB_CHECK(bad == 0,
		 "buoc 6: Mau(5)[30..63) sai tai vi tri %zu: got=0x%02x exp=0x%02x",
		 bad - 1,
		 (unsigned int)(bad ? rbuf[bad - 1] : 0),
		 (unsigned int)(bad ? pat5[30 + bad - 1] : 0));

	sb_msleep(SB_BLOCK_MS);
	SB_CHECK(!sb_io_done(&io),
		 "buoc 6: write(64) thuc day som khi chi co 63 byte trong: ret=%zd errno=%d",
		 io.ret, io.err);

	/* Bước 7: đọc thêm 1 byte (đủ 64 byte trống); write(64) thức dậy trả 64. */
	errno = 0;
	r = read(fd_r, &b1, 1);
	SB_CHECK(r == 1, "buoc 7: read(1) tra %zd errno=%d (mong doi 1)",
		 r, errno);
	SB_CHECK(b1 == pat5[63],
		 "buoc 7: byte 63 sai: got=0x%02x exp=0x%02x",
		 (unsigned int)b1, (unsigned int)pat5[63]);

	SB_CHECK(sb_io_wait(&io, SB_WAKE_MS),
		 "buoc 7: write(64) khong thuc day trong %d ms", SB_WAKE_MS);
	SB_CHECK(io.ret == SB_ATOMIC_MAX,
		 "buoc 7: write(64) tra %zd errno=%d (mong doi 64)",
		 io.ret, io.err);

	/* Bước 8: đọc hết tới EAGAIN, kiểm tra thứ tự và tổng CAP byte. */
	total = 0;
	while (total < cap + SB_ATOMIC_MAX) {
		errno = 0;
		r = read(fd_r, rbuf + total, cap + SB_ATOMIC_MAX - total);
		if (r < 0) {
			SB_CHECK(errno == EAGAIN,
				 "buoc 8: read() loi bat ngo: ret=%zd errno=%d",
				 r, errno);
			break;
		}
		SB_CHECK(r > 0, "buoc 8: read() tra 0 bat ngo");
		total += (size_t)r;
	}
	SB_CHECK(total == cap,
		 "buoc 8: tong so byte doc duoc %zu != CAP (%zu)", total, cap);

	rem5 = (cap - 10) - 64;
	bad = find_diff(rbuf, pat5 + 64, rem5);
	SB_CHECK(bad == 0,
		 "buoc 8: Mau(5)[64..CAP-10) sai tai vi tri %zu: got=0x%02x exp=0x%02x",
		 bad - 1,
		 (unsigned int)(bad ? rbuf[bad - 1] : 0),
		 (unsigned int)(bad ? pat5[64 + bad - 1] : 0));

	bad = find_diff(rbuf + rem5, "0123456789", 10);
	SB_CHECK(bad == 0,
		 "buoc 8: chuoi '0123456789' sai tai vi tri %zu", bad - 1);

	bad = find_diff(rbuf + rem5 + 10, pat6, SB_ATOMIC_MAX);
	SB_CHECK(bad == 0,
		 "buoc 8: Mau(6)[0..64) sai tai vi tri %zu: got=0x%02x exp=0x%02x",
		 bad - 1,
		 (unsigned int)(bad ? rbuf[rem5 + 10 + bad - 1] : 0),
		 (unsigned int)(bad ? pat6[bad - 1] : 0));

	SB_CHECK(close(fd_w) == 0, "close(fd_w) that bai: errno=%d", errno);
	SB_CHECK(close(fd_wn) == 0, "close(fd_wn) that bai: errno=%d", errno);
	SB_CHECK(close(fd_r) == 0, "close(fd_r) that bai: errno=%d", errno);
	free(pat5);
	free(rbuf);
	return 0;
}

/* TC21 (C2): tiến trình đang ngủ không giữ lock của thiết bị. */
static int tc21(void)
{
	long cap_l = sb_capacity();
	size_t cap, bad;
	unsigned char *fill_buf;
	unsigned char wbuf64[SB_ATOMIC_MAX], rbuf100[100] = { 0 };
	char buf_r[16], tmp[16];
	struct sb_io io_r, io_w;
	struct pollfd pfd;
	int fd_r, fd_r2, fd_w, fd_wb, rc, pr;
	ssize_t r, w;
	long long t0, dt;

	SB_CHECK(cap_l >= 100, "sb_capacity() khong hop le: %ld", cap_l);
	cap = (size_t)cap_l;

	fd_r = open(SB_DEV0, O_RDONLY);
	SB_CHECK(fd_r >= 0, "open(fd_r) that bai: ret=%d errno=%d",
		 fd_r, errno);

	fd_r2 = open(SB_DEV0, O_RDONLY | O_NONBLOCK);
	SB_CHECK(fd_r2 >= 0, "open(fd_r2) that bai: ret=%d errno=%d",
		 fd_r2, errno);

	fd_w = open(SB_DEV0, O_WRONLY | O_NONBLOCK);
	SB_CHECK(fd_w >= 0, "open(fd_w) that bai: ret=%d errno=%d",
		 fd_w, errno);

	/*
	 * (a) Khi read(fd_r) đang ngủ: poll(fd_w, POLLOUT, 0), read(fd_r2) và
	 * write(fd_w, "A", 1) đều không bị khóa chặn và hoàn tất trong 1000 ms.
	 */
	memset(buf_r, 0, sizeof(buf_r));
	rc = sb_io_start(&io_r, fd_r, buf_r, sizeof(buf_r), 0);
	SB_CHECK(rc == 0, "buoc (a): sb_io_start(read) that bai: rc=%d", rc);

	sb_msleep(SB_BLOCK_MS);
	SB_CHECK(!sb_io_done(&io_r),
		 "buoc (a): read(fd_r) khong ngu khi buffer rong: ret=%zd errno=%d",
		 io_r.ret, io_r.err);

	pfd.fd = fd_w;
	pfd.events = POLLOUT;
	pfd.revents = 0;
	t0 = sb_now_ms();
	errno = 0;
	pr = poll(&pfd, 1, 0);
	dt = sb_now_ms() - t0;
	SB_CHECK(dt <= 1000,
		 "buoc (a): poll(fd_w) mat %lld ms (> 1000 ms)", dt);
	SB_CHECK(pr == 1 && (pfd.revents & POLLOUT),
		 "buoc (a): poll(fd_w) tra %d revents=0x%x errno=%d (mong doi POLLOUT)",
		 pr, (unsigned int)(unsigned short)pfd.revents, errno);

	t0 = sb_now_ms();
	errno = 0;
	r = read(fd_r2, tmp, sizeof(tmp));
	dt = sb_now_ms() - t0;
	SB_CHECK(dt <= 1000,
		 "buoc (a): read(fd_r2) mat %lld ms (> 1000 ms)", dt);
	SB_CHECK(r == -1 && errno == EAGAIN,
		 "buoc (a): read(fd_r2) tra %zd errno=%d (mong doi -1/EAGAIN)",
		 r, errno);

	t0 = sb_now_ms();
	errno = 0;
	w = write(fd_w, "A", 1);
	dt = sb_now_ms() - t0;
	SB_CHECK(dt <= 1000,
		 "buoc (a): write(fd_w) mat %lld ms (> 1000 ms)", dt);
	SB_CHECK(w == 1,
		 "buoc (a): write(fd_w, 'A', 1) tra %zd errno=%d (mong doi 1)",
		 w, errno);

	SB_CHECK(sb_io_wait(&io_r, SB_WAKE_MS),
		 "buoc (a): read(fd_r) khong thuc day trong %d ms", SB_WAKE_MS);
	SB_CHECK(io_r.ret == 1 && buf_r[0] == 'A',
		 "buoc (a): read(fd_r) tra %zd byte=0x%02x errno=%d (mong doi 1/'A')",
		 io_r.ret, (unsigned int)(unsigned char)buf_r[0], io_r.err);

	/*
	 * (b) Ghi đầy buffer, cho write() 64 byte blocking ngủ; trong lúc nó ngủ,
	 * kiểm tra poll(fd_r2, POLLIN, 0), write(fd_w, "B", 1), read(fd_r2, 100).
	 */
	fd_wb = open(SB_DEV0, O_WRONLY);
	SB_CHECK(fd_wb >= 0,
		 "buoc (b): open(fd_wb) that bai: ret=%d errno=%d",
		 fd_wb, errno);

	fill_buf = malloc(cap);
	SB_CHECK(fill_buf != NULL, "buoc (b): malloc that bai");
	sb_pattern_fill(fill_buf, cap, 21);
	sb_pattern_fill(wbuf64, sizeof(wbuf64), 22);

	errno = 0;
	w = sb_write_all(fd_wb, fill_buf, cap);
	SB_CHECK(w == (ssize_t)cap,
		 "buoc (b): ghi day buffer tra %zd errno=%d (mong doi %zu)",
		 w, errno, cap);

	rc = sb_io_start(&io_w, fd_wb, wbuf64, SB_ATOMIC_MAX, 1);
	SB_CHECK(rc == 0, "buoc (b): sb_io_start(write 64) that bai: rc=%d", rc);

	sb_msleep(SB_BLOCK_MS);
	SB_CHECK(!sb_io_done(&io_w),
		 "buoc (b): write(64) khong ngu khi buffer day: ret=%zd errno=%d",
		 io_w.ret, io_w.err);

	pfd.fd = fd_r2;
	pfd.events = POLLIN;
	pfd.revents = 0;
	t0 = sb_now_ms();
	errno = 0;
	pr = poll(&pfd, 1, 0);
	dt = sb_now_ms() - t0;
	SB_CHECK(dt <= 1000,
		 "buoc (b): poll(fd_r2) mat %lld ms (> 1000 ms)", dt);
	SB_CHECK(pr == 1 && (pfd.revents & POLLIN),
		 "buoc (b): poll(fd_r2) tra %d revents=0x%x errno=%d (mong doi POLLIN)",
		 pr, (unsigned int)(unsigned short)pfd.revents, errno);

	t0 = sb_now_ms();
	errno = 0;
	w = write(fd_w, "B", 1);
	dt = sb_now_ms() - t0;
	SB_CHECK(dt <= 1000,
		 "buoc (b): write(fd_w) mat %lld ms (> 1000 ms)", dt);
	SB_CHECK(w == -1 && errno == EAGAIN,
		 "buoc (b): write(fd_w, 'B', 1) tra %zd errno=%d (mong doi -1/EAGAIN)",
		 w, errno);

	t0 = sb_now_ms();
	errno = 0;
	r = read(fd_r2, rbuf100, sizeof(rbuf100));
	dt = sb_now_ms() - t0;
	SB_CHECK(dt <= 1000,
		 "buoc (b): read(fd_r2, 100) mat %lld ms (> 1000 ms)", dt);
	SB_CHECK(r == 100,
		 "buoc (b): read(fd_r2, 100) tra %zd errno=%d (mong doi 100)",
		 r, errno);
	bad = find_diff(rbuf100, fill_buf, 100);
	SB_CHECK(bad == 0,
		 "buoc (b): 100 byte doc duoc sai tai vi tri %zu", bad - 1);

	SB_CHECK(sb_io_wait(&io_w, SB_WAKE_MS),
		 "buoc (b): write(64) khong thuc day trong %d ms", SB_WAKE_MS);
	SB_CHECK(io_w.ret == SB_ATOMIC_MAX,
		 "buoc (b): write(64) tra %zd errno=%d (mong doi 64)",
		 io_w.ret, io_w.err);

	SB_CHECK(close(fd_wb) == 0, "close(fd_wb) that bai: errno=%d", errno);
	SB_CHECK(close(fd_w) == 0, "close(fd_w) that bai: errno=%d", errno);
	SB_CHECK(close(fd_r2) == 0, "close(fd_r2) that bai: errno=%d", errno);
	SB_CHECK(close(fd_r) == 0, "close(fd_r) that bai: errno=%d", errno);
	free(fill_buf);
	return 0;
}

int main(void)
{
	static const struct sb_tc tcs[] = {
		{
			.id = "TC07",
			.req = "R2",
			.name = "read() ngu khi rong va thuc day khi co du lieu",
			.fn = tc07,
			.timeout_s = 0,
		},
		{
			.id = "TC08",
			.req = "R3",
			.name = "EOF khi buffer rong va khong con tien trinh ghi",
			.fn = tc08,
			.timeout_s = 0,
		},
		{
			.id = "TC10",
			.req = "R5",
			.name = "write() ngu khi day va thuc day khi co cho",
			.fn = tc10,
			.timeout_s = 0,
		},
		{
			.id = "TC11",
			.req = "R6",
			.name = "ghi toi da 64 byte la nguyen tu",
			.fn = tc11,
			.timeout_s = 0,
		},
		{
			.id = "TC21",
			.req = "C2",
			.name = "tien trinh dang ngu khong giu lock cua thiet bi",
			.fn = tc21,
			.timeout_s = 0,
		},
	};

	return sb_run_all(tcs, (int)(sizeof(tcs) / sizeof(tcs[0])));
}
