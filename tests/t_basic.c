#include "sbtest.h"

/* TC03 (S3): Hai thiet bi /dev/sbpipe0 va /dev/sbpipe1 doc lap nhau. */
static int tc03(void)
{
	unsigned char wbuf0[100];
	unsigned char wbuf1[50];
	unsigned char rbuf[4096];
	struct pollfd pfd;
	ssize_t r;
	size_t bad;
	int fd0, fd1, pr;

	fd0 = open(SB_DEV0, O_RDWR | O_NONBLOCK);
	SB_CHECK(fd0 >= 0, "mo %s that bai (errno=%d)", SB_DEV0, errno);
	fd1 = open(SB_DEV1, O_RDWR | O_NONBLOCK);
	SB_CHECK(fd1 >= 0, "mo %s that bai (errno=%d)", SB_DEV1, errno);

	/* Ghi 100 byte Mau(1) vao sbpipe0. */
	sb_pattern_fill(wbuf0, sizeof(wbuf0), 1);
	errno = 0;
	r = write(fd0, wbuf0, sizeof(wbuf0));
	SB_CHECK(r == 100, "write sbpipe0 tra %zd (errno=%d), mong doi 100",
		 r, errno);

	/* sbpipe1 van phai rong khi doc va poll. */
	errno = 0;
	r = read(fd1, rbuf, sizeof(rbuf));
	SB_CHECK(r == -1 && errno == EAGAIN,
		 "read sbpipe1 tra %zd (errno=%d), mong doi -1/EAGAIN", r, errno);

	pfd.fd = fd1;
	pfd.events = POLLIN;
	pfd.revents = 0;
	errno = 0;
	pr = poll(&pfd, 1, 0);
	SB_CHECK(pr == 0 && (pfd.revents & POLLIN) == 0,
		 "poll sbpipe1 tra %d revents=0x%x (errno=%d), mong doi khong co POLLIN",
		 pr, pfd.revents, errno);

	/* Ghi 50 byte Mau(2) vao sbpipe1. */
	sb_pattern_fill(wbuf1, sizeof(wbuf1), 2);
	errno = 0;
	r = write(fd1, wbuf1, sizeof(wbuf1));
	SB_CHECK(r == 50, "write sbpipe1 tra %zd (errno=%d), mong doi 50",
		 r, errno);

	/* Doc lai tu sbpipe0 va sbpipe1, kiem tra dung du lieu tung thiet bi. */
	errno = 0;
	r = read(fd0, rbuf, 4096);
	SB_CHECK(r == 100, "read sbpipe0 tra %zd (errno=%d), mong doi 100",
		 r, errno);
	bad = sb_pattern_check(rbuf, 100, 1);
	SB_CHECK(bad == 0, "sbpipe0 sai Mau(1) tai byte %zu", bad - 1);

	errno = 0;
	r = read(fd1, rbuf, 4096);
	SB_CHECK(r == 50, "read sbpipe1 tra %zd (errno=%d), mong doi 50",
		 r, errno);
	bad = sb_pattern_check(rbuf, 50, 2);
	SB_CHECK(bad == 0, "sbpipe1 sai Mau(2) tai byte %zu", bad - 1);

	close(fd0);
	close(fd1);
	return 0;
}

/* TC04 (S4): lseek(), pread() va pwrite() phai tra -1 voi errno = ESPIPE. */
static int tc04(void)
{
	char buf[4];
	off_t off;
	ssize_t r;
	int fd;

	fd = open(SB_DEV0, O_RDWR | O_NONBLOCK);
	SB_CHECK(fd >= 0, "mo %s that bai (errno=%d)", SB_DEV0, errno);

	errno = 0;
	off = lseek(fd, 0, SEEK_SET);
	SB_CHECK(off == (off_t)-1 && errno == ESPIPE,
		 "lseek SEEK_SET tra %lld (errno=%d), mong doi -1/ESPIPE",
		 (long long)off, errno);

	errno = 0;
	off = lseek(fd, 0, SEEK_CUR);
	SB_CHECK(off == (off_t)-1 && errno == ESPIPE,
		 "lseek SEEK_CUR tra %lld (errno=%d), mong doi -1/ESPIPE",
		 (long long)off, errno);

	errno = 0;
	off = lseek(fd, 0, SEEK_END);
	SB_CHECK(off == (off_t)-1 && errno == ESPIPE,
		 "lseek SEEK_END tra %lld (errno=%d), mong doi -1/ESPIPE",
		 (long long)off, errno);

	errno = 0;
	r = pread(fd, buf, 1, 0);
	SB_CHECK(r == -1 && errno == ESPIPE,
		 "pread tra %zd (errno=%d), mong doi -1/ESPIPE", r, errno);

	errno = 0;
	r = pwrite(fd, "x", 1, 0);
	SB_CHECK(r == -1 && errno == ESPIPE,
		 "pwrite tra %zd (errno=%d), mong doi -1/ESPIPE", r, errno);

	close(fd);
	return 0;
}

/* TC05 (R1): Doc theo thu tu FIFO, doc mot phan va xoa du lieu khoi buffer. */
static int tc05(void)
{
	char buf[100];
	ssize_t r;
	int fd;

	fd = open(SB_DEV0, O_RDWR | O_NONBLOCK);
	SB_CHECK(fd >= 0, "mo %s that bai (errno=%d)", SB_DEV0, errno);

	/* Goi write va read do dai 0 phai tra 0. */
	errno = 0;
	r = write(fd, buf, 0);
	SB_CHECK(r == 0, "write 0 byte tra %zd (errno=%d), mong doi 0",
		 r, errno);

	errno = 0;
	r = read(fd, buf, 0);
	SB_CHECK(r == 0, "read 0 byte tra %zd (errno=%d), mong doi 0",
		 r, errno);

	/* Ghi 10 byte, doc 4 byte, doc 100 byte roi doc them 1 byte. */
	errno = 0;
	r = write(fd, "ABCDEFGHIJ", 10);
	SB_CHECK(r == 10, "write 10 byte tra %zd (errno=%d), mong doi 10",
		 r, errno);

	errno = 0;
	r = read(fd, buf, 4);
	SB_CHECK(r == 4 && memcmp(buf, "ABCD", 4) == 0,
		 "doc lan 1 tra %zd (errno=%d), mong doi 4 byte ABCD", r, errno);

	errno = 0;
	r = read(fd, buf, 100);
	SB_CHECK(r == 6 && memcmp(buf, "EFGHIJ", 6) == 0,
		 "doc lan 2 tra %zd (errno=%d), mong doi 6 byte EFGHIJ",
		 r, errno);

	errno = 0;
	r = read(fd, buf, 1);
	SB_CHECK(r == -1 && errno == EAGAIN,
		 "doc lan 3 tra %zd (errno=%d), mong doi -1/EAGAIN", r, errno);

	close(fd);
	return 0;
}

/* TC06 (R1): Du lieu dung qua nhieu vong quay vong ring buffer. */
static int tc06(void)
{
	long cap = sb_capacity();
	unsigned char *wbuf, *rbuf;
	size_t len, bad;
	unsigned int i;
	ssize_t r;
	int fd;

	SB_CHECK(cap > 0, "sb_capacity tra %ld khong hop le", cap);
	len = (size_t)cap * 3 / 4 + 7;

	wbuf = malloc(len);
	rbuf = malloc(len);
	SB_CHECK(wbuf != NULL && rbuf != NULL, "cap phat bo nho %zu byte that bai", len);

	fd = open(SB_DEV0, O_RDWR | O_NONBLOCK);
	SB_CHECK(fd >= 0, "mo %s that bai (errno=%d)", SB_DEV0, errno);

	for (i = 0; i < 20; i++) {
		sb_pattern_fill(wbuf, len, i);

		errno = 0;
		r = write(fd, wbuf, len);
		SB_CHECK(r == (ssize_t)len,
			 "vong %u: write tra %zd (errno=%d), mong doi %zu",
			 i, r, errno, len);

		errno = 0;
		r = read(fd, rbuf, len);
		SB_CHECK(r == (ssize_t)len,
			 "vong %u: read tra %zd (errno=%d), mong doi %zu",
			 i, r, errno, len);

		bad = sb_pattern_check(rbuf, len, i);
		SB_CHECK(bad == 0, "vong %u: sai du lieu Mau(%u) tai byte %zu",
			 i, i, bad - 1);
	}

	close(fd);
	free(wbuf);
	free(rbuf);
	return 0;
}

/* TC09 (R4): Ghi mot phan khi khong du cho va ghi tiep khi giai phong cho. */
static int tc09(void)
{
	long cap = sb_capacity();
	unsigned char *w7, *w8, *rbuf;
	unsigned char dummy[100];
	size_t ucap, total, first_part, i;
	ssize_t r;
	int fd;

	SB_CHECK(cap >= 200, "capacity=%ld qua nho (can >= 200)", cap);
	ucap = (size_t)cap;

	w7 = malloc(ucap + 1000);
	w8 = malloc(500);
	rbuf = malloc(ucap + 256);
	SB_CHECK(w7 != NULL && w8 != NULL && rbuf != NULL,
		 "cap phat bo nho that bai");

	sb_pattern_fill(w7, ucap + 1000, 7);
	sb_pattern_fill(w8, 500, 8);
	memset(dummy, 'x', sizeof(dummy));

	fd = open(SB_DEV0, O_RDWR | O_NONBLOCK);
	SB_CHECK(fd >= 0, "mo %s that bai (errno=%d)", SB_DEV0, errno);

	/* Ghi CAP + 1000 byte: chi luu duoc dung CAP byte. */
	errno = 0;
	r = write(fd, w7, ucap + 1000);
	SB_CHECK(r == (ssize_t)ucap,
		 "ghi CAP+1000 tra %zd (errno=%d), mong doi %zu",
		 r, errno, ucap);

	/* Buffer da day: ghi them 100 byte phai tra -1/EAGAIN. */
	errno = 0;
	r = write(fd, dummy, sizeof(dummy));
	SB_CHECK(r == -1 && errno == EAGAIN,
		 "ghi khi day tra %zd (errno=%d), mong doi -1/EAGAIN", r, errno);

	/* Doc 200 byte: phai khop Mau(7)[0..200). */
	errno = 0;
	r = read(fd, rbuf, 200);
	SB_CHECK(r == 200, "doc 200 byte tra %zd (errno=%d), mong doi 200",
		 r, errno);
	SB_CHECK(memcmp(rbuf, w7, 200) == 0,
		 "200 byte dau khong khop Mau(7)[0..200)");

	/* Ghi 500 byte Mau(8): chi con 200 byte trong nen tra 200. */
	errno = 0;
	r = write(fd, w8, 500);
	SB_CHECK(r == 200, "ghi 500 byte tra %zd (errno=%d), mong doi 200",
		 r, errno);

	/* Doc het bang cac lan doc cho toi khi gap EAGAIN. */
	total = 0;
	for (;;) {
		errno = 0;
		r = read(fd, rbuf + total, ucap + 256 - total);
		if (r < 0) {
			SB_CHECK(errno == EAGAIN,
				 "doc het gap errno=%d, mong doi EAGAIN", errno);
			break;
		}
		SB_CHECK(r > 0, "doc het gap EOF bat ngo (ret=0)");
		total += (size_t)r;
		SB_CHECK(total <= ucap,
			 "doc duoc %zu byte vuot qua CAP=%zu", total, ucap);
	}
	SB_CHECK(total == ucap, "tong byte doc het la %zu, mong doi %zu",
		 total, ucap);

	/* Kiem tra Mau(7)[200..CAP) roi toi Mau(8)[0..200). */
	first_part = ucap - 200;
	for (i = 0; i < first_part; i++) {
		SB_CHECK(rbuf[i] == w7[200 + i],
			 "sai Mau(7) tai vi tri doc %zu (duoc 0x%02x, mong 0x%02x)",
			 i, rbuf[i], w7[200 + i]);
	}
	for (i = 0; i < 200; i++) {
		SB_CHECK(rbuf[first_part + i] == w8[i],
			 "sai Mau(8) tai vi tri doc %zu (duoc 0x%02x, mong 0x%02x)",
			 first_part + i, rbuf[first_part + i], w8[i]);
	}

	close(fd);
	free(w7);
	free(w8);
	free(rbuf);
	return 0;
}

int main(void)
{
	static const struct sb_tc tcs[] = {
		{ "TC03", "S3", "Hai thiet bi doc lap", tc03, 0 },
		{ "TC04", "S4", "lseek tra ESPIPE", tc04, 0 },
		{ "TC05", "R1", "Doc FIFO, doc mot phan, xoa khoi buffer", tc05, 0 },
		{ "TC06", "R1", "Du lieu dung khi ring buffer quay vong", tc06, 0 },
		{ "TC09", "R4", "Ghi mot phan khi khong du cho", tc09, 0 },
	};

	return sb_run_all(tcs, (int)(sizeof(tcs) / sizeof(tcs[0])));
}
