#include "sbtest.h"
#include <stdarg.h>

/*
 * stress.c - Kiểm thử đồng thời và tải nặng cho driver sbpipe (TC12, TC20).
 */

#define TC12_NW			4
#define TC12_MIN_REC		8
#define TC12_MAX_REC		SB_ATOMIC_MAX
#define TC12_MAX_READ_CHUNK	300

#define TC20_NW			4
#define TC20_NR			4
#define TC20_MAX_SEQ		(1ULL << 27)	/* 2^27 bản ghi = 16 MB mỗi bitmap */
#define TC20_BITMAP_WORDS	(TC20_MAX_SEQ / 64ULL)

/* Bản ghi 64 byte cố định dùng trong TC20. */
struct tc20_rec {
	char magic[4];		/* "SBP1" */
	uint32_t writer_id;	/* 0..3 */
	uint64_t seq;		/* số thứ tự từ 0 */
	uint8_t payload[44];	/* mẫu phụ thuộc writer_id và seq */
	uint32_t checksum;	/* tổng kiểm tra toàn bản ghi */
};

_Static_assert(sizeof(struct tc20_rec) == SB_ATOMIC_MAX,
	       "kich thuoc tc20_rec phai dung 64 byte");

/* Ghi nhận vi phạm đầu tiên xảy ra ở bất kỳ thread nào. */
struct stress_violation {
	pthread_mutex_t lock;
	int has_err;
	const char *kind;
	int thread_id;
	uint64_t expected_seq;
	uint64_t actual_seq;
	char detail[256];
};

/* Bộ đồng bộ khởi động để mọi thread mở xong fd trước khi bắt đầu đọc/ghi. */
struct start_gate {
	pthread_mutex_t lock;
	pthread_cond_t cond;
	int ready;
	int go;
};

static void sigusr1_noop(int sig)
{
	(void)sig;
}

/* Cài SIGUSR1 không có SA_RESTART để đánh thức thread đang ngủ khi dừng sớm. */
static int install_abort_signal(void)
{
	struct sigaction sa;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = sigusr1_noop;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;
	return sigaction(SIGUSR1, &sa, NULL);
}

/* Đọc thời gian chạy từ biến môi trường STRESS_SECS (mặc định 60). */
static int get_stress_secs(void)
{
	const char *env = getenv("STRESS_SECS");
	char *end = NULL;
	long v;

	if (!env || !*env)
		return 60;
	errno = 0;
	v = strtol(env, &end, 10);
	if (errno != 0 || end == env || *end != '\0' || v <= 0 || v > 86400)
		return 60;
	return (int)v;
}

/* Hàm băm trộn 64 bit (SplitMix64) dùng sinh mẫu và tổng kiểm tra. */
static inline uint64_t mix64(uint64_t x)
{
	x ^= x >> 30;
	x *= 0xbf58476d1ce4e5b9ULL;
	x ^= x >> 27;
	x *= 0x94d049bb133111ebULL;
	x ^= x >> 31;
	return x;
}

/* PRNG nhẹ riêng cho từng thread, tránh tranh chấp khóa toàn cục. */
static inline uint64_t rng_next(uint64_t *state)
{
	uint64_t x = *state;

	x ^= x >> 12;
	x ^= x << 25;
	x ^= x >> 27;
	*state = x;
	return x * 0x2545f4914f6cdd1dULL;
}

static void gate_init(struct start_gate *g)
{
	pthread_mutex_init(&g->lock, NULL);
	pthread_cond_init(&g->cond, NULL);
	g->ready = 0;
	g->go = 0;
}

static void gate_destroy(struct start_gate *g)
{
	pthread_cond_destroy(&g->cond);
	pthread_mutex_destroy(&g->lock);
}

/* Thread con báo đã mở fd xong và chờ tín hiệu xuất phát từ thread chính. */
static void gate_ready_and_wait(struct start_gate *g)
{
	pthread_mutex_lock(&g->lock);
	g->ready++;
	pthread_cond_broadcast(&g->cond);
	while (!g->go)
		pthread_cond_wait(&g->cond, &g->lock);
	pthread_mutex_unlock(&g->lock);
}

/* Thread chính chờ đủ expected thread mở fd rồi phát lệnh chạy đồng loạt. */
static void gate_wait_and_release(struct start_gate *g, int expected)
{
	pthread_mutex_lock(&g->lock);
	while (g->ready < expected)
		pthread_cond_wait(&g->cond, &g->lock);
	g->go = 1;
	pthread_cond_broadcast(&g->cond);
	pthread_mutex_unlock(&g->lock);
}

static void gate_force_release(struct start_gate *g)
{
	pthread_mutex_lock(&g->lock);
	g->go = 1;
	pthread_cond_broadcast(&g->cond);
	pthread_mutex_unlock(&g->lock);
}

static void violation_init(struct stress_violation *v)
{
	memset(v, 0, sizeof(*v));
	pthread_mutex_init(&v->lock, NULL);
}

static void violation_destroy(struct stress_violation *v)
{
	pthread_mutex_destroy(&v->lock);
}

/* Ghi lại vi phạm đầu tiên và bật cờ dừng sớm cho toàn bộ các thread. */
static void record_violation(struct stress_violation *v,
			     int *writer_stop, int *abort_flag,
			     const char *kind, int thread_id,
			     uint64_t expected_seq, uint64_t actual_seq,
			     const char *fmt, ...)
	__attribute__((format(printf, 8, 9)));

static void record_violation(struct stress_violation *v,
			     int *writer_stop, int *abort_flag,
			     const char *kind, int thread_id,
			     uint64_t expected_seq, uint64_t actual_seq,
			     const char *fmt, ...)
{
	pthread_mutex_lock(&v->lock);
	if (!v->has_err) {
		va_list ap;

		v->has_err = 1;
		v->kind = kind;
		v->thread_id = thread_id;
		v->expected_seq = expected_seq;
		v->actual_seq = actual_seq;
		va_start(ap, fmt);
		vsnprintf(v->detail, sizeof(v->detail), fmt, ap);
		va_end(ap);
	}
	pthread_mutex_unlock(&v->lock);

	__atomic_store_n(writer_stop, 1, __ATOMIC_SEQ_CST);
	__atomic_store_n(abort_flag, 1, __ATOMIC_SEQ_CST);
}

/* ==================== TC12 ==================== */

struct tc12_ctx;

struct tc12_writer {
	pthread_t th;
	int id;
	int started;
	int done;
	uint64_t written;
	struct tc12_ctx *ctx;
} __attribute__((aligned(64)));

struct tc12_reader {
	pthread_t th;
	int started;
	int done;
	int eof_reached;
	uint64_t exp_seq[TC12_NW];
	uint64_t total_records;
	uint64_t total_bytes;
	struct tc12_ctx *ctx;
} __attribute__((aligned(64)));

struct tc12_ctx {
	int writer_stop;
	int abort_flag;
	struct start_gate gate;
	struct stress_violation viol;
	struct tc12_writer writers[TC12_NW];
	struct tc12_reader reader;
};

/* Byte mẫu thứ pos phụ thuộc cả số hiệu thread ghi và số thứ tự bản ghi. */
static inline uint8_t tc12_pattern_byte(uint32_t tid, uint32_t seq, size_t pos)
{
	uint64_t h = mix64(((uint64_t)tid << 48) ^
			   ((uint64_t)seq * 0x9e3779b97f4a7c15ULL) ^
			   ((uint64_t)pos * 0x517cc1b727220a95ULL));

	return (uint8_t)(h & 0xffu);
}

static void *tc12_writer_fn(void *arg)
{
	struct tc12_writer *w = arg;
	struct tc12_ctx *ctx = w->ctx;
	uint64_t rng = 0x123456789abcdef0ULL ^
		       ((uint64_t)(w->id + 1) * 0x9e3779b97f4a7c15ULL);
	uint8_t rec[TC12_MAX_REC];
	uint32_t seq = 0;
	int fd;

	fd = open(SB_DEV1, O_WRONLY);
	if (fd < 0) {
		record_violation(&ctx->viol, &ctx->writer_stop, &ctx->abort_flag,
				 "open ghi that bai", w->id, 0, 0,
				 "open(%s) ret=%d errno=%d", SB_DEV1, fd, errno);
	}

	gate_ready_and_wait(&ctx->gate);

	if (fd >= 0 && !__atomic_load_n(&ctx->abort_flag, __ATOMIC_ACQUIRE)) {
		while (!__atomic_load_n(&ctx->writer_stop, __ATOMIC_RELAXED) &&
		       seq < UINT32_MAX) {
			size_t len = TC12_MIN_REC +
				     (size_t)(rng_next(&rng) %
					      (TC12_MAX_REC - TC12_MIN_REC + 1));
			uint8_t xsum = 0;
			ssize_t ret;
			size_t i;

			rec[0] = (uint8_t)len;
			rec[1] = (uint8_t)w->id;
			rec[2] = (uint8_t)(seq & 0xffu);
			rec[3] = (uint8_t)((seq >> 8) & 0xffu);
			rec[4] = (uint8_t)((seq >> 16) & 0xffu);
			rec[5] = (uint8_t)((seq >> 24) & 0xffu);
			for (i = 6; i < len - 1; i++)
				rec[i] = tc12_pattern_byte((uint32_t)w->id, seq, i);
			for (i = 0; i < len - 1; i++)
				xsum ^= rec[i];
			rec[len - 1] = xsum;

			do {
				ret = write(fd, rec, len);
			} while (ret < 0 && errno == EINTR &&
				 !__atomic_load_n(&ctx->abort_flag, __ATOMIC_RELAXED) &&
				 !__atomic_load_n(&ctx->writer_stop, __ATOMIC_RELAXED));

			if (ret < 0 && errno == EINTR)
				break;

			if (ret != (ssize_t)len) {
				record_violation(&ctx->viol, &ctx->writer_stop,
						 &ctx->abort_flag,
						 "write khong nguyen tu/loi",
						 w->id, seq, seq,
						 "len=%zu ret=%zd errno=%d",
						 len, ret, errno);
				break;
			}

			seq++;
			__atomic_store_n(&w->written, (uint64_t)seq, __ATOMIC_RELAXED);
		}
	}

	if (fd >= 0 && close(fd) != 0) {
		record_violation(&ctx->viol, &ctx->writer_stop, &ctx->abort_flag,
				 "close ghi that bai", w->id, seq, seq,
				 "errno=%d", errno);
	}

	__atomic_store_n(&w->written, (uint64_t)seq, __ATOMIC_RELEASE);
	__atomic_store_n(&w->done, 1, __ATOMIC_RELEASE);
	return NULL;
}

static void *tc12_reader_fn(void *arg)
{
	struct tc12_reader *r = arg;
	struct tc12_ctx *ctx = r->ctx;
	uint64_t rng = 0xfedcba9876543210ULL;
	uint8_t buf[TC12_MAX_REC + TC12_MAX_READ_CHUNK + 64];
	size_t avail = 0;
	int fd;

	fd = open(SB_DEV1, O_RDONLY);
	if (fd < 0) {
		record_violation(&ctx->viol, &ctx->writer_stop, &ctx->abort_flag,
				 "open doc that bai", -1, 0, 0,
				 "open(%s) ret=%d errno=%d", SB_DEV1, fd, errno);
	}

	gate_ready_and_wait(&ctx->gate);

	while (fd >= 0 && !__atomic_load_n(&ctx->abort_flag, __ATOMIC_RELAXED)) {
		size_t req = 1 + (size_t)(rng_next(&rng) % TC12_MAX_READ_CHUNK);
		ssize_t n;
		size_t off = 0;

		n = read(fd, buf + avail, req);
		if (n < 0) {
			if (errno == EINTR) {
				if (__atomic_load_n(&ctx->abort_flag, __ATOMIC_RELAXED))
					break;
				continue;
			}
			record_violation(&ctx->viol, &ctx->writer_stop,
					 &ctx->abort_flag, "read loi",
					 -1, 0, 0, "ret=%zd errno=%d", n, errno);
			break;
		}

		if (n == 0) {
			if (avail != 0) {
				record_violation(&ctx->viol, &ctx->writer_stop,
						 &ctx->abort_flag,
						 "con byte thua khi EOF",
						 -1, 0, avail,
						 "thua=%zu byte", avail);
			} else {
				r->eof_reached = 1;
			}
			break;
		}

		avail += (size_t)n;
		r->total_bytes += (uint64_t)n;

		while (off < avail) {
			uint8_t rec_len = buf[off];
			const uint8_t *rec;
			uint8_t tid, xsum;
			uint32_t seq;
			size_t i;

			if (rec_len < TC12_MIN_REC || rec_len > TC12_MAX_REC) {
				int bad_tid = (avail - off >= 2) ? buf[off + 1] : -1;

				record_violation(&ctx->viol, &ctx->writer_stop,
						 &ctx->abort_flag,
						 "do dai ban ghi khong hop le",
						 bad_tid, 0, rec_len,
						 "rec_len=%u", rec_len);
				break;
			}

			if (avail - off < (size_t)rec_len)
				break;

			rec = buf + off;
			tid = rec[1];
			seq = (uint32_t)rec[2] |
			      ((uint32_t)rec[3] << 8) |
			      ((uint32_t)rec[4] << 16) |
			      ((uint32_t)rec[5] << 24);

			if (tid >= TC12_NW) {
				record_violation(&ctx->viol, &ctx->writer_stop,
						 &ctx->abort_flag,
						 "so hieu thread ghi khong hop le",
						 (int)tid, 0, seq,
						 "tid=%u rec_len=%u", tid, rec_len);
				break;
			}

			xsum = 0;
			for (i = 0; i < (size_t)rec_len - 1; i++)
				xsum ^= rec[i];
			if (xsum != rec[rec_len - 1]) {
				record_violation(&ctx->viol, &ctx->writer_stop,
						 &ctx->abort_flag,
						 "sai XOR (tron du lieu)",
						 (int)tid, r->exp_seq[tid], seq,
						 "xor_tinh=0x%02x xor_nhan=0x%02x",
						 xsum, rec[rec_len - 1]);
				break;
			}

			for (i = 6; i < (size_t)rec_len - 1; i++) {
				uint8_t exp_b = tc12_pattern_byte(tid, seq, i);

				if (rec[i] != exp_b) {
					record_violation(&ctx->viol,
							 &ctx->writer_stop,
							 &ctx->abort_flag,
							 "sai mau du lieu (tron du lieu)",
							 (int)tid,
							 r->exp_seq[tid], seq,
							 "pos=%zu exp=0x%02x got=0x%02x",
							 i, exp_b, rec[i]);
					break;
				}
			}
			if (__atomic_load_n(&ctx->abort_flag, __ATOMIC_RELAXED))
				break;

			if ((uint64_t)seq < r->exp_seq[tid]) {
				record_violation(&ctx->viol, &ctx->writer_stop,
						 &ctx->abort_flag,
						 "ban ghi bi lap hoac sai thu tu",
						 (int)tid, r->exp_seq[tid], seq,
						 "tid=%u", tid);
				break;
			}
			if ((uint64_t)seq > r->exp_seq[tid]) {
				record_violation(&ctx->viol, &ctx->writer_stop,
						 &ctx->abort_flag,
						 "mat ban ghi (nhay so thu tu)",
						 (int)tid, r->exp_seq[tid], seq,
						 "tid=%u", tid);
				break;
			}

			r->exp_seq[tid]++;
			r->total_records++;
			off += (size_t)rec_len;
		}

		if (off > 0) {
			if (off < avail)
				memmove(buf, buf + off, avail - off);
			avail -= off;
		}
	}

	if (fd >= 0 && close(fd) != 0) {
		record_violation(&ctx->viol, &ctx->writer_stop, &ctx->abort_flag,
				 "close doc that bai", -1, 0, 0,
				 "errno=%d", errno);
	}

	__atomic_store_n(&r->done, 1, __ATOMIC_RELEASE);
	return NULL;
}

static int tc12_writers_done(struct tc12_ctx *ctx)
{
	int i;

	for (i = 0; i < TC12_NW; i++) {
		if (ctx->writers[i].started &&
		    !__atomic_load_n(&ctx->writers[i].done, __ATOMIC_ACQUIRE))
			return 0;
	}
	return 1;
}

static int tc12_all_done(struct tc12_ctx *ctx)
{
	if (!tc12_writers_done(ctx))
		return 0;
	if (ctx->reader.started &&
	    !__atomic_load_n(&ctx->reader.done, __ATOMIC_ACQUIRE))
		return 0;
	return 1;
}

static void tc12_wake_blocked(struct tc12_ctx *ctx)
{
	int i;

	sb_drain(SB_DEV1);
	for (i = 0; i < TC12_NW; i++) {
		if (ctx->writers[i].started &&
		    !__atomic_load_n(&ctx->writers[i].done, __ATOMIC_ACQUIRE))
			pthread_kill(ctx->writers[i].th, SIGUSR1);
	}
	if (ctx->reader.started &&
	    !__atomic_load_n(&ctx->reader.done, __ATOMIC_ACQUIRE))
		pthread_kill(ctx->reader.th, SIGUSR1);
}

static int tc12(void)
{
	struct tc12_ctx ctx;
	int stress_secs = get_stress_secs();
	int run_secs = stress_secs < 10 ? stress_secs : 10;
	long cap = sb_capacity();
	long long t_start, writers_done_ms = 0;
	uint64_t sum_written = 0;
	int i, rc, spawn_err = 0;

	SB_CHECK(cap >= SB_ATOMIC_MAX, "sb_capacity()=%ld", cap);
	SB_CHECK(install_abort_signal() == 0, "sigaction errno=%d", errno);

	memset(&ctx, 0, sizeof(ctx));
	gate_init(&ctx.gate);
	violation_init(&ctx.viol);

	ctx.reader.ctx = &ctx;
	rc = pthread_create(&ctx.reader.th, NULL, tc12_reader_fn, &ctx.reader);
	if (rc != 0) {
		spawn_err = rc;
		record_violation(&ctx.viol, &ctx.writer_stop, &ctx.abort_flag,
				 "pthread_create reader loi", -1, 0, 0, "rc=%d", rc);
	} else {
		ctx.reader.started = 1;
	}

	for (i = 0; i < TC12_NW && !spawn_err; i++) {
		ctx.writers[i].id = i;
		ctx.writers[i].ctx = &ctx;
		rc = pthread_create(&ctx.writers[i].th, NULL,
				    tc12_writer_fn, &ctx.writers[i]);
		if (rc != 0) {
			spawn_err = rc;
			record_violation(&ctx.viol, &ctx.writer_stop,
					 &ctx.abort_flag,
					 "pthread_create writer loi",
					 i, 0, 0, "rc=%d", rc);
			break;
		}
		ctx.writers[i].started = 1;
	}

	if (spawn_err)
		gate_force_release(&ctx.gate);
	else
		gate_wait_and_release(&ctx.gate, TC12_NW + 1);

	t_start = sb_now_ms();
	while (sb_now_ms() - t_start < (long long)run_secs * 1000) {
		if (__atomic_load_n(&ctx.abort_flag, __ATOMIC_ACQUIRE) ||
		    tc12_writers_done(&ctx))
			break;
		sb_msleep(50);
	}

	__atomic_store_n(&ctx.writer_stop, 1, __ATOMIC_SEQ_CST);

	while (!tc12_all_done(&ctx)) {
		if (__atomic_load_n(&ctx.abort_flag, __ATOMIC_ACQUIRE)) {
			tc12_wake_blocked(&ctx);
		} else if (tc12_writers_done(&ctx)) {
			if (writers_done_ms == 0)
				writers_done_ms = sb_now_ms();
			else if (sb_now_ms() - writers_done_ms > 15000) {
				record_violation(&ctx.viol, &ctx.writer_stop,
						 &ctx.abort_flag,
						 "reader treo khi cho EOF",
						 -1, 0, 0,
						 "qua 15s sau khi dong writer");
				tc12_wake_blocked(&ctx);
			}
		}
		sb_msleep(5);
	}

	for (i = 0; i < TC12_NW; i++) {
		if (ctx.writers[i].started)
			pthread_join(ctx.writers[i].th, NULL);
		sum_written += ctx.writers[i].written;
	}
	if (ctx.reader.started)
		pthread_join(ctx.reader.th, NULL);

	printf("    tc12: writers=[%llu,%llu,%llu,%llu] doc=%llu bytes=%llu\n",
	       (unsigned long long)ctx.writers[0].written,
	       (unsigned long long)ctx.writers[1].written,
	       (unsigned long long)ctx.writers[2].written,
	       (unsigned long long)ctx.writers[3].written,
	       (unsigned long long)ctx.reader.total_records,
	       (unsigned long long)ctx.reader.total_bytes);

	gate_destroy(&ctx.gate);

	if (ctx.viol.has_err) {
		char msg[384];

		snprintf(msg, sizeof(msg),
			 "vi_pham='%s' thread=%d mong_doi=%llu thuc_te=%llu (%s)",
			 ctx.viol.kind, ctx.viol.thread_id,
			 (unsigned long long)ctx.viol.expected_seq,
			 (unsigned long long)ctx.viol.actual_seq,
			 ctx.viol.detail);
		violation_destroy(&ctx.viol);
		SB_CHECK(0, "%s", msg);
	}
	violation_destroy(&ctx.viol);

	SB_CHECK(ctx.reader.eof_reached, "thread doc chua nhan EOF");
	for (i = 0; i < TC12_NW; i++) {
		SB_CHECK(ctx.reader.exp_seq[i] == ctx.writers[i].written,
			 "writer %d: da ghi %llu nhung doc %llu",
			 i, (unsigned long long)ctx.writers[i].written,
			 (unsigned long long)ctx.reader.exp_seq[i]);
	}
	SB_CHECK(ctx.reader.total_records == sum_written,
		 "tong doc %llu != tong ghi %llu",
		 (unsigned long long)ctx.reader.total_records,
		 (unsigned long long)sum_written);
	SB_CHECK(sum_written > 0, "khong ghi duoc ban ghi nao");
	return 0;
}

/* ==================== TC20 ==================== */

struct tc20_ctx;

struct tc20_writer {
	pthread_t th;
	int id;
	int started;
	int done;
	uint64_t count;
	struct tc20_ctx *ctx;
} __attribute__((aligned(64)));

struct tc20_reader {
	pthread_t th;
	int id;
	int started;
	int done;
	int eof_reached;
	uint64_t count;
	int has_prev[TC20_NW];
	uint64_t prev_seq[TC20_NW];
	struct tc20_ctx *ctx;
} __attribute__((aligned(64)));

struct tc20_ctx {
	int writer_stop;
	int abort_flag;
	struct start_gate gate;
	struct stress_violation viol;
	uint64_t *bitmaps[TC20_NW];
	struct tc20_writer writers[TC20_NW];
	struct tc20_reader readers[TC20_NR];
};

/* Sinh 44 byte mẫu phụ thuộc mạnh vào cả writer_id và seq. */
static inline void tc20_fill_payload(uint8_t payload[44], uint32_t wid,
				     uint64_t seq)
{
	uint64_t base = mix64(((uint64_t)wid << 56) ^
			      (seq * 0x9e3779b97f4a7c15ULL) ^
			      0x5342503154433230ULL);
	uint64_t v;
	int k;

	for (k = 0; k < 5; k++) {
		v = mix64(base + (uint64_t)k * 0xbf58476d1ce4e5b9ULL);
		memcpy(payload + k * 8, &v, 8);
	}
	v = mix64(base + 5ULL * 0xbf58476d1ce4e5b9ULL);
	memcpy(payload + 40, &v, 4);
}

/* Tính tổng kiểm tra 32 bit trên toàn bộ 60 byte đầu cùng writer_id và seq. */
static inline uint32_t tc20_calc_checksum(const struct tc20_rec *r)
{
	const uint8_t *p = (const uint8_t *)r;
	uint64_t h = 0x9e3779b97f4a7c15ULL ^
		     ((uint64_t)r->writer_id << 32) ^ r->seq;
	uint64_t w;
	int i;

	for (i = 0; i < 7; i++) {
		memcpy(&w, p + i * 8, 8);
		h = mix64(h ^ w);
	}
	w = 0;
	memcpy(&w, p + 56, 4);
	h = mix64(h ^ w);
	return (uint32_t)(h ^ (h >> 32));
}

static void *tc20_writer_fn(void *arg)
{
	struct tc20_writer *w = arg;
	struct tc20_ctx *ctx = w->ctx;
	struct tc20_rec rec;
	uint64_t seq = 0;
	int fd;

	fd = open(SB_DEV0, O_WRONLY);
	if (fd < 0) {
		record_violation(&ctx->viol, &ctx->writer_stop, &ctx->abort_flag,
				 "open ghi that bai", w->id, 0, 0,
				 "open(%s) ret=%d errno=%d", SB_DEV0, fd, errno);
	}

	gate_ready_and_wait(&ctx->gate);

	memcpy(rec.magic, "SBP1", 4);
	rec.writer_id = (uint32_t)w->id;

	if (fd >= 0 && !__atomic_load_n(&ctx->abort_flag, __ATOMIC_ACQUIRE)) {
		while (!__atomic_load_n(&ctx->writer_stop, __ATOMIC_RELAXED) &&
		       seq < TC20_MAX_SEQ) {
			ssize_t ret;

			rec.seq = seq;
			tc20_fill_payload(rec.payload, (uint32_t)w->id, seq);
			rec.checksum = tc20_calc_checksum(&rec);

			do {
				ret = write(fd, &rec, sizeof(rec));
			} while (ret < 0 && errno == EINTR &&
				 !__atomic_load_n(&ctx->abort_flag, __ATOMIC_RELAXED) &&
				 !__atomic_load_n(&ctx->writer_stop, __ATOMIC_RELAXED));

			if (ret < 0 && errno == EINTR)
				break;

			if (ret != (ssize_t)sizeof(rec)) {
				record_violation(&ctx->viol, &ctx->writer_stop,
						 &ctx->abort_flag,
						 "write khong du 64 byte",
						 w->id, seq, seq,
						 "ret=%zd errno=%d", ret, errno);
				break;
			}

			seq++;
			__atomic_store_n(&w->count, seq, __ATOMIC_RELAXED);
		}
	}

	if (fd >= 0 && close(fd) != 0) {
		record_violation(&ctx->viol, &ctx->writer_stop, &ctx->abort_flag,
				 "close ghi that bai", w->id, seq, seq,
				 "errno=%d", errno);
	}

	__atomic_store_n(&w->count, seq, __ATOMIC_RELEASE);
	__atomic_store_n(&w->done, 1, __ATOMIC_RELEASE);
	return NULL;
}

static void *tc20_reader_fn(void *arg)
{
	struct tc20_reader *r = arg;
	struct tc20_ctx *ctx = r->ctx;
	struct tc20_rec rec;
	uint8_t exp_payload[44];
	uint64_t local_cnt = 0;
	int fd;

	fd = open(SB_DEV0, O_RDONLY);
	if (fd < 0) {
		record_violation(&ctx->viol, &ctx->writer_stop, &ctx->abort_flag,
				 "open doc that bai", r->id, 0, 0,
				 "open(%s) ret=%d errno=%d", SB_DEV0, fd, errno);
	}

	gate_ready_and_wait(&ctx->gate);

	while (fd >= 0 && !__atomic_load_n(&ctx->abort_flag, __ATOMIC_RELAXED)) {
		uint32_t wid, exp_csum;
		uint64_t exp_s, mask, old;
		size_t word_idx;
		ssize_t n;

		n = read(fd, &rec, sizeof(rec));
		if (n < 0) {
			if (errno == EINTR) {
				if (__atomic_load_n(&ctx->abort_flag, __ATOMIC_RELAXED))
					break;
				continue;
			}
			record_violation(&ctx->viol, &ctx->writer_stop,
					 &ctx->abort_flag, "read loi",
					 r->id, 0, 0,
					 "ret=%zd errno=%d", n, errno);
			break;
		}

		if (n == 0) {
			r->eof_reached = 1;
			break;
		}

		if (n != (ssize_t)sizeof(rec)) {
			record_violation(&ctx->viol, &ctx->writer_stop,
					 &ctx->abort_flag,
					 "read khong dung 64 byte",
					 r->id, sizeof(rec), (uint64_t)n,
					 "ret=%zd", n);
			break;
		}

		if (memcmp(rec.magic, "SBP1", 4) != 0) {
			record_violation(&ctx->viol, &ctx->writer_stop,
					 &ctx->abort_flag,
					 "sai nhan dang SBP1 (tron du lieu)",
					 r->id, 0, rec.seq,
					 "magic=%02x%02x%02x%02x wid=%u",
					 (uint8_t)rec.magic[0],
					 (uint8_t)rec.magic[1],
					 (uint8_t)rec.magic[2],
					 (uint8_t)rec.magic[3],
					 rec.writer_id);
			break;
		}

		wid = rec.writer_id;
		if (wid >= TC20_NW) {
			record_violation(&ctx->viol, &ctx->writer_stop,
					 &ctx->abort_flag,
					 "sai so hieu thread ghi",
					 (int)wid, 0, rec.seq,
					 "reader=%d wid=%u", r->id, wid);
			break;
		}

		exp_s = r->has_prev[wid] ? r->prev_seq[wid] + 1 : 0;

		if (rec.seq >= TC20_MAX_SEQ) {
			record_violation(&ctx->viol, &ctx->writer_stop,
					 &ctx->abort_flag,
					 "so thu tu vuot gioi han bitmap",
					 (int)wid, exp_s, rec.seq,
					 "reader=%d", r->id);
			break;
		}

		exp_csum = tc20_calc_checksum(&rec);
		if (rec.checksum != exp_csum) {
			record_violation(&ctx->viol, &ctx->writer_stop,
					 &ctx->abort_flag,
					 "sai tong kiem tra (tron du lieu)",
					 (int)wid, exp_s, rec.seq,
					 "reader=%d csum=0x%08x!=0x%08x",
					 r->id, rec.checksum, exp_csum);
			break;
		}

		tc20_fill_payload(exp_payload, wid, rec.seq);
		if (memcmp(rec.payload, exp_payload, sizeof(exp_payload)) != 0) {
			record_violation(&ctx->viol, &ctx->writer_stop,
					 &ctx->abort_flag,
					 "sai mau du lieu (tron du lieu)",
					 (int)wid, exp_s, rec.seq,
					 "reader=%d", r->id);
			break;
		}

		word_idx = (size_t)(rec.seq >> 6);
		mask = 1ULL << (rec.seq & 63ULL);
		old = __atomic_fetch_or(&ctx->bitmaps[wid][word_idx], mask,
					__ATOMIC_ACQ_REL);
		if (old & mask) {
			record_violation(&ctx->viol, &ctx->writer_stop,
					 &ctx->abort_flag,
					 "ban ghi bi doc hai lan",
					 (int)wid, rec.seq, rec.seq,
					 "reader=%d wid=%u", r->id, wid);
			break;
		}

		if (r->has_prev[wid] && rec.seq <= r->prev_seq[wid]) {
			record_violation(&ctx->viol, &ctx->writer_stop,
					 &ctx->abort_flag,
					 "so thu tu khong tang dan",
					 (int)wid, r->prev_seq[wid] + 1, rec.seq,
					 "reader=%d prev=%llu",
					 r->id,
					 (unsigned long long)r->prev_seq[wid]);
			break;
		}
		r->prev_seq[wid] = rec.seq;
		r->has_prev[wid] = 1;

		local_cnt++;
		__atomic_store_n(&r->count, local_cnt, __ATOMIC_RELAXED);
	}

	if (fd >= 0 && close(fd) != 0) {
		record_violation(&ctx->viol, &ctx->writer_stop, &ctx->abort_flag,
				 "close doc that bai", r->id, 0, 0,
				 "errno=%d", errno);
	}

	__atomic_store_n(&r->count, local_cnt, __ATOMIC_RELEASE);
	__atomic_store_n(&r->done, 1, __ATOMIC_RELEASE);
	return NULL;
}

static int tc20_writers_done(struct tc20_ctx *ctx)
{
	int i;

	for (i = 0; i < TC20_NW; i++) {
		if (ctx->writers[i].started &&
		    !__atomic_load_n(&ctx->writers[i].done, __ATOMIC_ACQUIRE))
			return 0;
	}
	return 1;
}

static int tc20_all_done(struct tc20_ctx *ctx)
{
	int i;

	if (!tc20_writers_done(ctx))
		return 0;
	for (i = 0; i < TC20_NR; i++) {
		if (ctx->readers[i].started &&
		    !__atomic_load_n(&ctx->readers[i].done, __ATOMIC_ACQUIRE))
			return 0;
	}
	return 1;
}

static void tc20_wake_blocked(struct tc20_ctx *ctx)
{
	int i;

	sb_drain(SB_DEV0);
	for (i = 0; i < TC20_NW; i++) {
		if (ctx->writers[i].started &&
		    !__atomic_load_n(&ctx->writers[i].done, __ATOMIC_ACQUIRE))
			pthread_kill(ctx->writers[i].th, SIGUSR1);
	}
	for (i = 0; i < TC20_NR; i++) {
		if (ctx->readers[i].started &&
		    !__atomic_load_n(&ctx->readers[i].done, __ATOMIC_ACQUIRE))
			pthread_kill(ctx->readers[i].th, SIGUSR1);
	}
}

static void tc20_sum_progress(struct tc20_ctx *ctx, uint64_t *w_sum,
			      uint64_t *r_sum)
{
	uint64_t ws = 0, rs = 0;
	int i;

	for (i = 0; i < TC20_NW; i++)
		ws += __atomic_load_n(&ctx->writers[i].count, __ATOMIC_RELAXED);
	for (i = 0; i < TC20_NR; i++)
		rs += __atomic_load_n(&ctx->readers[i].count, __ATOMIC_RELAXED);
	*w_sum = ws;
	*r_sum = rs;
}

static void tc20_free_bitmaps(struct tc20_ctx *ctx)
{
	int i;

	for (i = 0; i < TC20_NW; i++) {
		free(ctx->bitmaps[i]);
		ctx->bitmaps[i] = NULL;
	}
}

/* Quét bitmap sau khi chạy để tìm bản ghi bị mất hoặc bản ghi thừa ngoài phạm vi. */
static int tc20_scan_bitmaps(struct tc20_ctx *ctx, int *bad_w,
			     uint64_t *bad_seq, const char **bad_kind)
{
	int w;

	for (w = 0; w < TC20_NW; w++) {
		uint64_t total = ctx->writers[w].count;
		size_t full_words = (size_t)(total >> 6);
		unsigned int rem = (unsigned int)(total & 63ULL);
		const uint64_t *bm = ctx->bitmaps[w];
		size_t idx;

		for (idx = 0; idx < full_words; idx++) {
			if (bm[idx] != ~0ULL) {
				unsigned int b;

				for (b = 0; b < 64; b++) {
					if (!(bm[idx] & (1ULL << b))) {
						*bad_w = w;
						*bad_seq = ((uint64_t)idx << 6) + b;
						*bad_kind = "mat ban ghi";
						return -1;
					}
				}
			}
		}

		if (full_words < TC20_BITMAP_WORDS) {
			uint64_t exp_mask = rem ? ((1ULL << rem) - 1ULL) : 0ULL;
			uint64_t word = bm[full_words];

			if ((word & exp_mask) != exp_mask) {
				unsigned int b;

				for (b = 0; b < rem; b++) {
					if (!(word & (1ULL << b))) {
						*bad_w = w;
						*bad_seq = ((uint64_t)full_words << 6) + b;
						*bad_kind = "mat ban ghi";
						return -1;
					}
				}
			}
			if ((word & ~exp_mask) != 0ULL) {
				unsigned int b;

				for (b = rem; b < 64; b++) {
					if (word & (1ULL << b)) {
						*bad_w = w;
						*bad_seq = ((uint64_t)full_words << 6) + b;
						*bad_kind = "ban ghi ngoai so luong da ghi";
						return -1;
					}
				}
			}
			for (idx = full_words + 1; idx < TC20_BITMAP_WORDS; idx++) {
				if (bm[idx] != 0ULL) {
					unsigned int b;

					for (b = 0; b < 64; b++) {
						if (bm[idx] & (1ULL << b)) {
							*bad_w = w;
							*bad_seq = ((uint64_t)idx << 6) + b;
							*bad_kind = "ban ghi ngoai so luong da ghi";
							return -1;
						}
					}
				}
			}
		}
	}
	return 0;
}

static int tc20(void)
{
	struct tc20_ctx ctx;
	int stress_secs = get_stress_secs();
	long cap = sb_capacity();
	long long t_start, t_end, writers_done_ms = 0;
	int next_report_s = 10;
	uint64_t sum_written = 0, sum_read = 0, total_bytes;
	double elapsed_s, mb_per_s;
	int bad_w = -1, bm_err = 0;
	uint64_t bad_seq = 0;
	const char *bad_kind = "";
	int i, rc, spawn_err = 0;

	SB_CHECK(cap >= SB_ATOMIC_MAX, "sb_capacity()=%ld", cap);
	SB_CHECK(install_abort_signal() == 0, "sigaction errno=%d", errno);

	memset(&ctx, 0, sizeof(ctx));
	for (i = 0; i < TC20_NW; i++) {
		ctx.bitmaps[i] = calloc(TC20_BITMAP_WORDS, sizeof(uint64_t));
		if (!ctx.bitmaps[i]) {
			tc20_free_bitmaps(&ctx);
			SB_CHECK(0, "khong cap phat duoc bitmap writer %d", i);
		}
	}

	gate_init(&ctx.gate);
	violation_init(&ctx.viol);

	for (i = 0; i < TC20_NR && !spawn_err; i++) {
		ctx.readers[i].id = i;
		ctx.readers[i].ctx = &ctx;
		rc = pthread_create(&ctx.readers[i].th, NULL,
				    tc20_reader_fn, &ctx.readers[i]);
		if (rc != 0) {
			spawn_err = rc;
			record_violation(&ctx.viol, &ctx.writer_stop,
					 &ctx.abort_flag,
					 "pthread_create reader loi",
					 i, 0, 0, "rc=%d", rc);
			break;
		}
		ctx.readers[i].started = 1;
	}

	for (i = 0; i < TC20_NW && !spawn_err; i++) {
		ctx.writers[i].id = i;
		ctx.writers[i].ctx = &ctx;
		rc = pthread_create(&ctx.writers[i].th, NULL,
				    tc20_writer_fn, &ctx.writers[i]);
		if (rc != 0) {
			spawn_err = rc;
			record_violation(&ctx.viol, &ctx.writer_stop,
					 &ctx.abort_flag,
					 "pthread_create writer loi",
					 i, 0, 0, "rc=%d", rc);
			break;
		}
		ctx.writers[i].started = 1;
	}

	if (spawn_err)
		gate_force_release(&ctx.gate);
	else
		gate_wait_and_release(&ctx.gate, TC20_NW + TC20_NR);

	t_start = sb_now_ms();
	for (;;) {
		long long elapsed_ms = sb_now_ms() - t_start;

		while (next_report_s <= stress_secs &&
		       elapsed_ms >= (long long)next_report_s * 1000) {
			uint64_t ws, rs;

			tc20_sum_progress(&ctx, &ws, &rs);
			printf("    t=%ds written=%llu read=%llu\n",
			       next_report_s,
			       (unsigned long long)ws,
			       (unsigned long long)rs);
			fflush(stdout);
			next_report_s += 10;
		}

		if (elapsed_ms >= (long long)stress_secs * 1000 ||
		    __atomic_load_n(&ctx.abort_flag, __ATOMIC_ACQUIRE) ||
		    tc20_writers_done(&ctx))
			break;

		sb_msleep(50);
	}

	__atomic_store_n(&ctx.writer_stop, 1, __ATOMIC_SEQ_CST);

	while (!tc20_all_done(&ctx)) {
		if (__atomic_load_n(&ctx.abort_flag, __ATOMIC_ACQUIRE)) {
			tc20_wake_blocked(&ctx);
		} else if (tc20_writers_done(&ctx)) {
			if (writers_done_ms == 0)
				writers_done_ms = sb_now_ms();
			else if (sb_now_ms() - writers_done_ms > 15000) {
				record_violation(&ctx.viol, &ctx.writer_stop,
						 &ctx.abort_flag,
						 "reader treo khi cho EOF",
						 -1, 0, 0,
						 "qua 15s sau khi dong writer");
				tc20_wake_blocked(&ctx);
			}
		}
		sb_msleep(5);
	}

	t_end = sb_now_ms();

	for (i = 0; i < TC20_NW; i++) {
		if (ctx.writers[i].started)
			pthread_join(ctx.writers[i].th, NULL);
		sum_written += ctx.writers[i].count;
	}
	for (i = 0; i < TC20_NR; i++) {
		if (ctx.readers[i].started)
			pthread_join(ctx.readers[i].th, NULL);
		sum_read += ctx.readers[i].count;
	}

	if (!ctx.viol.has_err)
		bm_err = tc20_scan_bitmaps(&ctx, &bad_w, &bad_seq, &bad_kind);

	tc20_free_bitmaps(&ctx);
	gate_destroy(&ctx.gate);

	total_bytes = sum_read * sizeof(struct tc20_rec);
	elapsed_s = (double)(t_end - t_start) / 1000.0;
	mb_per_s = elapsed_s > 0.0 ?
		   ((double)total_bytes / (1024.0 * 1024.0)) / elapsed_s : 0.0;

	printf("    writers: w0=%llu w1=%llu w2=%llu w3=%llu (total=%llu)\n",
	       (unsigned long long)ctx.writers[0].count,
	       (unsigned long long)ctx.writers[1].count,
	       (unsigned long long)ctx.writers[2].count,
	       (unsigned long long)ctx.writers[3].count,
	       (unsigned long long)sum_written);
	printf("    readers: r0=%llu r1=%llu r2=%llu r3=%llu (total=%llu)\n",
	       (unsigned long long)ctx.readers[0].count,
	       (unsigned long long)ctx.readers[1].count,
	       (unsigned long long)ctx.readers[2].count,
	       (unsigned long long)ctx.readers[3].count,
	       (unsigned long long)sum_read);
	printf("    tong_byte=%llu thoi_gian=%.2fs thong_luong=%.2f MB/s\n",
	       (unsigned long long)total_bytes, elapsed_s, mb_per_s);

	if (ctx.viol.has_err) {
		char msg[384];

		snprintf(msg, sizeof(msg),
			 "vi_pham='%s' thread=%d mong_doi=%llu thuc_te=%llu (%s)",
			 ctx.viol.kind, ctx.viol.thread_id,
			 (unsigned long long)ctx.viol.expected_seq,
			 (unsigned long long)ctx.viol.actual_seq,
			 ctx.viol.detail);
		violation_destroy(&ctx.viol);
		SB_CHECK(0, "%s", msg);
	}
	violation_destroy(&ctx.viol);

	SB_CHECK(bm_err == 0, "%s: writer=%d seq=%llu (written=%llu)",
		 bad_kind, bad_w, (unsigned long long)bad_seq,
		 bad_w >= 0 ? (unsigned long long)ctx.writers[bad_w].count : 0ULL);
	for (i = 0; i < TC20_NR; i++)
		SB_CHECK(ctx.readers[i].eof_reached, "reader %d chua nhan EOF", i);
	SB_CHECK(sum_read == sum_written,
		 "tong doc %llu != tong ghi %llu",
		 (unsigned long long)sum_read, (unsigned long long)sum_written);
	SB_CHECK(sum_written > 0, "khong ghi duoc ban ghi nao");
	return 0;
}

int main(void)
{
	int stress_secs = get_stress_secs();
	struct sb_tc tcs[] = {
		{
			.id = "TC12",
			.req = "R6, C1",
			.name = "ban ghi nguyen tu do dai thay doi, 4 luong ghi va 1 luong doc",
			.fn = tc12,
			.timeout_s = 90,
		},
		{
			.id = "TC20",
			.req = "C1, R6",
			.name = "stress test 4 luong ghi va 4 luong doc",
			.fn = tc20,
			.timeout_s = stress_secs + 120,
		},
	};

	return sb_run_all(tcs, (int)(sizeof(tcs) / sizeof(tcs[0])));
}
