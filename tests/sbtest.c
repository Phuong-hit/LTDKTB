// SPDX-License-Identifier: GPL-2.0
/*
 * sbtest - bo test cho driver sbpipe.
 *
 *   sbtest <tc> [-d dev0] [-e dev1] [-c capacity] [-t seconds]
 *
 * Moi test case la mot lenh con (tc01 ... tc17). Tra ve ma thoat 0 neu dat,
 * khac 0 neu khong dat (1 = sai ket qua, 3 = qua thoi gian / treo).
 * TC14 (rmmod) va TC18 (dmesg) duoc thuc hien trong run_tests.sh.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* Tham so va tien ich chung                                          */
/* ------------------------------------------------------------------ */
static const char *g_tc = "?";
static const char *g_dev0 = "/dev/sbpipe0";
static const char *g_dev1 = "/dev/sbpipe1";
static size_t g_cap = 4096;
static int g_secs = 60;

#define ATOMIC_MAX 64

static void logmsg(const char *tag, const char *fmt, ...)
{
	va_list ap;

	printf("[%s] %-5s ", g_tc, tag);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
	fflush(stdout);
}

#define INFO(...)  logmsg("info", __VA_ARGS__)
#define FAIL(...)  do { logmsg("FAIL", __VA_ARGS__); fflush(stdout); _exit(1); } while (0)
#define CHECK(cond, ...) do {						\
		if (!(cond)) {						\
			logmsg("FAIL", __VA_ARGS__);			\
			logmsg("FAIL", "  (dieu kien sai: %s, errno=%d %s)", \
			       #cond, errno, strerror(errno));		\
			fflush(stdout);					\
			_exit(1);					\
		}							\
		logmsg("ok", __VA_ARGS__);				\
	} while (0)

static void on_alarm(int sig)
{
	static const char msg[] = "[watchdog] FAIL: TIMEOUT - test bi treo (co the do ngu khi giu lock hoac mat danh thuc)\n";
	(void)sig;
	if (write(1, msg, sizeof(msg) - 1) < 0) { /* ignore */ }
	_exit(3);
}

static void watchdog(unsigned int secs)
{
	signal(SIGALRM, on_alarm);
	alarm(secs);
}

static uint64_t now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sleep_ms(unsigned int ms)
{
	struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };

	while (nanosleep(&ts, &ts) && errno == EINTR)
		;
}

static pid_t my_gettid(void) { return (pid_t)syscall(SYS_gettid); }

static int xopen(const char *path, int flags)
{
	int fd = open(path, flags);

	if (fd < 0)
		FAIL("open(%s, 0x%x) that bai: %s", path, flags, strerror(errno));
	return fd;
}

static uint8_t pat(size_t i, unsigned int seed)
{
	return (uint8_t)(i * 31u + seed * 7u + (i >> 8) + 1u);
}

static void fill_pat(uint8_t *b, size_t n, size_t start, unsigned int seed)
{
	for (size_t i = 0; i < n; i++)
		b[i] = pat(start + i, seed);
}

static int check_pat(const uint8_t *b, size_t n, size_t start, unsigned int seed)
{
	for (size_t i = 0; i < n; i++)
		if (b[i] != pat(start + i, seed))
			return 0;
	return 1;
}

/* Lam rong thiet bi: mo O_RDWR|O_NONBLOCK va doc den -EAGAIN. */
static size_t drain(const char *path)
{
	int fd = xopen(path, O_RDWR | O_NONBLOCK);
	uint8_t b[4096];
	size_t total = 0;
	ssize_t r;

	while ((r = read(fd, b, sizeof(b))) > 0)
		total += (size_t)r;
	if (r < 0 && errno != EAGAIN)
		FAIL("drain: read loi: %s", strerror(errno));
	close(fd);
	return total;
}

/* Ghi chinh xac n byte mau (seed) bang fd khong chan; tra ve so byte ghi. */
static size_t write_pat_nb(int fd, size_t n, unsigned int seed)
{
	uint8_t *b = malloc(n ? n : 1);
	size_t off = 0;

	fill_pat(b, n, 0, seed);
	while (off < n) {
		ssize_t r = write(fd, b + off, n - off);

		if (r < 0)
			break;
		off += (size_t)r;
	}
	free(b);
	return off;
}

/* Doc het (khong chan) vao buf, toi da max byte. */
static size_t read_all_nb(int fd, uint8_t *buf, size_t max)
{
	size_t off = 0;
	ssize_t r;

	while (off < max && (r = read(fd, buf + off, max - off)) > 0)
		off += (size_t)r;
	return off;
}

/* Trang thai tien trinh/luong tu /proc: 'S' = ngu interruptible. */
static char task_state(pid_t tid)
{
	char path[64], buf[512], *p;
	FILE *f;

	snprintf(path, sizeof(path), "/proc/self/task/%d/stat", tid);
	f = fopen(path, "r");
	if (!f)
		return '?';
	if (!fgets(buf, sizeof(buf), f)) {
		fclose(f);
		return '?';
	}
	fclose(f);
	p = strrchr(buf, ')');
	return (p && p[1] == ' ') ? p[2] : '?';
}

/* ------------------------------------------------------------------ */
/* Thao tac chay trong luong rieng (de kiem tra viec ngu / danh thuc)  */
/* ------------------------------------------------------------------ */
enum op_kind { OP_READ, OP_WRITE, OP_POLL, OP_OPEN };

struct op {
	enum op_kind kind;
	int fd;
	void *buf;
	size_t len;
	short events;
	int timeout;
	const char *path;
	int flags;
	/* ket qua */
	ssize_t ret;
	int err;
	short revents;
	pid_t tid;
	atomic_int started;
	atomic_int done;
	pthread_t th;
};

static void *op_thread(void *arg)
{
	struct op *o = arg;
	struct pollfd pfd;

	o->tid = my_gettid();
	atomic_store(&o->started, 1);
	errno = 0;
	switch (o->kind) {
	case OP_READ:
		o->ret = read(o->fd, o->buf, o->len);
		break;
	case OP_WRITE:
		o->ret = write(o->fd, o->buf, o->len);
		break;
	case OP_POLL:
		pfd.fd = o->fd;
		pfd.events = o->events;
		pfd.revents = 0;
		o->ret = poll(&pfd, 1, o->timeout);
		o->revents = pfd.revents;
		break;
	case OP_OPEN:
		o->ret = open(o->path, o->flags);
		break;
	}
	o->err = errno;
	atomic_store(&o->done, 1);
	return NULL;
}

static void op_start(struct op *o)
{
	atomic_store(&o->started, 0);
	atomic_store(&o->done, 0);
	if (pthread_create(&o->th, NULL, op_thread, o))
		FAIL("pthread_create");
	while (!atomic_load(&o->started))
		sleep_ms(1);
}

/* Cho toi da ms mili-giay; tra ve 1 neu thao tac da xong. */
static int op_wait(struct op *o, unsigned int ms)
{
	uint64_t end = now_ms() + ms;

	while (!atomic_load(&o->done)) {
		if (now_ms() >= end)
			return 0;
		sleep_ms(1);
	}
	pthread_join(o->th, NULL);
	return 1;
}

static struct op op_read(int fd, void *buf, size_t len)
{
	struct op o = { .kind = OP_READ, .fd = fd, .buf = buf, .len = len };
	return o;
}

static struct op op_write(int fd, void *buf, size_t len)
{
	struct op o = { .kind = OP_WRITE, .fd = fd, .buf = buf, .len = len };
	return o;
}

/* Kiem tra luong dang thuc su ngu (khong ket thuc, khong spin). */
static void expect_sleeping(struct op *o, unsigned int ms, const char *what)
{
	char st;

	sleep_ms(ms);
	CHECK(!atomic_load(&o->done), "%s van dang cho sau %u ms", what, ms);
	st = task_state(o->tid);
	CHECK(st == 'S', "%s o trang thai ngu interruptible (state=%c)", what, st);
}

/* ------------------------------------------------------------------ */
/* TC01 - cau truc: 2 thiet bi, major dong, cdev, class, device         */
/* ------------------------------------------------------------------ */
static unsigned int sysfs_major(const char *name, unsigned int *minor)
{
	char path[128];
	unsigned int ma = 0, mi = 0;
	FILE *f;

	snprintf(path, sizeof(path), "/sys/class/sbpipe/%s/dev", name);
	f = fopen(path, "r");
	if (!f)
		FAIL("khong mo duoc %s", path);
	if (fscanf(f, "%u:%u", &ma, &mi) != 2)
		FAIL("khong doc duoc %s", path);
	fclose(f);
	*minor = mi;
	return ma;
}

static int tc01(void)
{
	struct stat s0, s1;
	unsigned int ma0, mi0, ma1, mi1, pmaj = 0, m;
	char line[128], name[64];
	FILE *f;

	CHECK(stat(g_dev0, &s0) == 0 && S_ISCHR(s0.st_mode), "%s ton tai va la character device", g_dev0);
	CHECK(stat(g_dev1, &s1) == 0 && S_ISCHR(s1.st_mode), "%s ton tai va la character device", g_dev1);
	CHECK(major(s0.st_rdev) == major(s1.st_rdev), "hai thiet bi cung major (%u)", major(s0.st_rdev));
	CHECK(minor(s0.st_rdev) == 0 && minor(s1.st_rdev) == 1, "minor lan luot 0 va 1");
	ma0 = sysfs_major("sbpipe0", &mi0);
	ma1 = sysfs_major("sbpipe1", &mi1);
	CHECK(ma0 == major(s0.st_rdev) && mi0 == 0 && ma1 == ma0 && mi1 == 1,
	      "/sys/class/sbpipe/sbpipe{0,1}/dev = %u:%u, %u:%u khop voi /dev", ma0, mi0, ma1, mi1);

	f = fopen("/proc/devices", "r");
	CHECK(f != NULL, "mo /proc/devices");
	while (fgets(line, sizeof(line), f))
		if (sscanf(line, "%u %63s", &m, name) == 2 && !strcmp(name, "sbpipe"))
			pmaj = m;
	fclose(f);
	CHECK(pmaj == ma0, "/proc/devices co 'sbpipe' voi major %u (cap phat dong)", pmaj);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC02 - moi thiet bi buffer rieng, dung luong = capacity              */
/* ------------------------------------------------------------------ */
static int tc02(void)
{
	int a, b;
	size_t n;
	uint8_t *buf = malloc(g_cap + 16);
	char w[8] = { 0 };

	drain(g_dev0);
	drain(g_dev1);
	a = xopen(g_dev0, O_RDWR | O_NONBLOCK);
	b = xopen(g_dev1, O_RDWR | O_NONBLOCK);

	n = write_pat_nb(a, g_cap + 1000, 2);
	CHECK(n == g_cap, "sbpipe0 nhan dung capacity=%zu byte truoc khi day (nhan %zu)", g_cap, n);
	errno = 0;
	CHECK(read(b, buf, 10) < 0 && errno == EAGAIN, "sbpipe1 van rong khi sbpipe0 day");
	CHECK(write(b, "WORLD", 5) == 5, "ghi 'WORLD' vao sbpipe1 thanh cong khi sbpipe0 day");
	n = read_all_nb(a, buf, g_cap + 16);
	CHECK(n == g_cap && check_pat(buf, n, 0, 2), "sbpipe0 tra lai dung %zu byte da ghi", g_cap);
	CHECK(read(b, w, sizeof(w)) == 5 && !memcmp(w, "WORLD", 5), "sbpipe1 tra lai 'WORLD', khong bi anh huong");
	close(a);
	close(b);
	free(buf);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC03 - stream: lseek/pread -> ESPIPE                                 */
/* ------------------------------------------------------------------ */
static int tc03(void)
{
	int fd = xopen(g_dev0, O_RDWR | O_NONBLOCK);
	char c;

	errno = 0;
	CHECK(lseek(fd, 0, SEEK_SET) == -1 && errno == ESPIPE, "lseek(SEEK_SET) tra ve -1/ESPIPE");
	errno = 0;
	CHECK(lseek(fd, 10, SEEK_CUR) == -1 && errno == ESPIPE, "lseek(SEEK_CUR) tra ve -1/ESPIPE");
	errno = 0;
	CHECK(lseek(fd, 0, SEEK_END) == -1 && errno == ESPIPE, "lseek(SEEK_END) tra ve -1/ESPIPE");
	errno = 0;
	CHECK(pread(fd, &c, 1, 0) == -1 && errno == ESPIPE, "pread tra ve -1/ESPIPE");
	errno = 0;
	CHECK(pwrite(fd, &c, 1, 0) == -1 && errno == ESPIPE, "pwrite tra ve -1/ESPIPE");
	close(fd);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC04 - read() khi co du lieu: <= so byte yeu cau, FIFO, xoa khoi buffer */
/* ------------------------------------------------------------------ */
static int tc04(void)
{
	int fd;
	char b[128];
	uint8_t *w, *r;
	size_t pre = g_cap - 10;

	drain(g_dev0);
	fd = xopen(g_dev0, O_RDWR | O_NONBLOCK);

	CHECK(write(fd, "ABCDEFGHIJ", 10) == 10, "ghi 10 byte 'ABCDEFGHIJ'");
	CHECK(read(fd, b, 4) == 4 && !memcmp(b, "ABCD", 4), "read(4) tra ve 4 byte cu nhat 'ABCD'");
	CHECK(read(fd, b, 100) == 6 && !memcmp(b, "EFGHIJ", 6), "read(100) chi tra ve 6 byte con lai 'EFGHIJ'");
	errno = 0;
	CHECK(read(fd, b, 1) < 0 && errno == EAGAIN, "du lieu da doc bi xoa: buffer rong (EAGAIN)");

	/* vong quanh (wrap-around) */
	w = malloc(g_cap);
	r = malloc(g_cap);
	CHECK(write_pat_nb(fd, pre, 4) == pre && read_all_nb(fd, r, pre) == pre,
	      "dua head toi vi tri capacity-10 = %zu", pre);
	fill_pat(w, 100, 0, 5);
	CHECK(write(fd, w, 100) == 100, "ghi 100 byte vat qua cuoi ring buffer");
	CHECK(read(fd, r, 37) == 37 && check_pat(r, 37, 0, 5), "doc 37 byte dau dung thu tu");
	CHECK(read(fd, r, 1000) == 63 && check_pat(r, 63, 37, 5), "doc 63 byte con lai dung thu tu (qua diem wrap)");
	close(fd);
	free(w);
	free(r);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC05 - read() rong, con writer: ngu cho toi khi co du lieu           */
/* ------------------------------------------------------------------ */
static int tc05(void)
{
	int fw, fr;
	char b[100];
	struct op o;
	uint64_t t0;

	drain(g_dev0);
	fw = xopen(g_dev0, O_WRONLY);
	fr = xopen(g_dev0, O_RDONLY);
	o = op_read(fr, b, sizeof(b));
	op_start(&o);
	expect_sleeping(&o, 300, "read() tren buffer rong");
	t0 = now_ms();
	CHECK(write(fw, "hello", 5) == 5, "tien trinh khac ghi 'hello'");
	CHECK(op_wait(&o, 2000), "read() duoc danh thuc sau %llu ms", (unsigned long long)(now_ms() - t0));
	CHECK(o.ret == 5 && !memcmp(b, "hello", 5), "read() tra ve 5 byte 'hello' (ret=%zd)", o.ret);
	close(fr);
	close(fw);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC06 - read() rong, khong con writer: tra ve 0                       */
/* ------------------------------------------------------------------ */
static int tc06(void)
{
	int fw, fr;
	char b[16];
	struct op o;
	uint64_t t0;

	drain(g_dev0);
	/* (a) khong co writer nao mo */
	fr = xopen(g_dev0, O_RDONLY);
	t0 = now_ms();
	CHECK(read(fr, b, sizeof(b)) == 0 && now_ms() - t0 < 500, "khong co writer: read() tra ve 0 ngay");
	close(fr);

	/* (b) con du lieu sau khi writer dong: doc het roi moi EOF */
	fw = xopen(g_dev0, O_WRONLY);
	fr = xopen(g_dev0, O_RDONLY);
	CHECK(write(fw, "xyz", 3) == 3, "writer ghi 'xyz' roi dong");
	close(fw);
	CHECK(read(fr, b, sizeof(b)) == 3 && !memcmp(b, "xyz", 3), "reader van doc duoc 'xyz' sau khi writer dong");
	CHECK(read(fr, b, sizeof(b)) == 0, "sau do read() tra ve 0 (EOF)");
	close(fr);

	/* (c) reader dang ngu duoc danh thuc khi writer cuoi cung dong */
	fw = xopen(g_dev0, O_WRONLY);
	fr = xopen(g_dev0, O_RDONLY);
	o = op_read(fr, b, sizeof(b));
	op_start(&o);
	expect_sleeping(&o, 300, "read() khi con writer mo");
	close(fw);
	CHECK(op_wait(&o, 2000) && o.ret == 0, "dong writer cuoi cung -> reader dang ngu tra ve 0 (ret=%zd)", o.ret);
	close(fr);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC07 - write() con cho trong: luu nhieu nhat co the, tra ve so byte  */
/* ------------------------------------------------------------------ */
static int tc07(void)
{
	int fd;
	uint8_t *a = malloc(g_cap), *b = malloc(300), *r = malloc(g_cap + 300);
	size_t first = g_cap - 100;

	drain(g_dev0);
	fd = xopen(g_dev0, O_RDWR | O_NONBLOCK);
	fill_pat(a, first, 0, 7);
	fill_pat(b, 300, 0, 8);
	CHECK(write(fd, a, first) == (ssize_t)first, "ghi %zu byte khi buffer rong -> tra ve %zu", first, first);
	CHECK(write(fd, b, 300) == 100, "ghi 300 byte khi chi con 100 byte trong -> tra ve 100 (ghi mot phan)");
	errno = 0;
	CHECK(write(fd, b, 300) < 0 && errno == EAGAIN, "buffer day: ghi tiep (O_NONBLOCK) -> EAGAIN");
	CHECK(read_all_nb(fd, r, g_cap + 300) == g_cap, "doc lai dung capacity=%zu byte", g_cap);
	CHECK(check_pat(r, first, 0, 7) && check_pat(r + first, 100, 0, 8), "noi dung = %zu byte dau + 100 byte dau cua lan ghi thu hai", first);
	close(fd);
	free(a);
	free(b);
	free(r);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC08 - write() khi day: ngu cho toi khi reader giai phong cho        */
/* ------------------------------------------------------------------ */
static int tc08(void)
{
	int fnb, fw;
	uint8_t big[200], *r = malloc(g_cap + 16);
	struct op o;
	uint64_t t0;

	drain(g_dev0);
	fnb = xopen(g_dev0, O_RDWR | O_NONBLOCK);
	fw = xopen(g_dev0, O_WRONLY);
	CHECK(write_pat_nb(fnb, g_cap, 9) == g_cap, "lam day buffer (%zu byte)", g_cap);
	fill_pat(big, sizeof(big), 0, 10);
	o = op_write(fw, big, sizeof(big));
	op_start(&o);
	expect_sleeping(&o, 300, "write(200) tren buffer day");
	t0 = now_ms();
	CHECK(read(fnb, r, 5) == 5 && check_pat(r, 5, 0, 9), "reader doc 5 byte");
	CHECK(op_wait(&o, 2000), "writer duoc danh thuc sau %llu ms", (unsigned long long)(now_ms() - t0));
	CHECK(o.ret == 5, "write(200) luu dung 5 byte vua duoc giai phong (ret=%zd)", o.ret);
	CHECK(read_all_nb(fnb, r, g_cap + 16) == g_cap, "buffer lai day (%zu byte)", g_cap);
	CHECK(check_pat(r, g_cap - 5, 5, 9) && check_pat(r + g_cap - 5, 5, 0, 10), "noi dung dung thu tu FIFO");
	close(fw);
	close(fnb);
	free(r);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC09 - write() <= 64 byte: luu toan bo mot lan                       */
/* ------------------------------------------------------------------ */
static int tc09(void)
{
	int fnb, fw;
	uint8_t rec[ATOMIC_MAX], *r = malloc(g_cap + 16);
	struct op o;
	size_t got;

	drain(g_dev0);
	fnb = xopen(g_dev0, O_RDWR | O_NONBLOCK);
	fw = xopen(g_dev0, O_WRONLY);

	/* (a) con 30 byte trong, ghi 40 byte khong chan -> EAGAIN, khong ghi mot phan */
	CHECK(write_pat_nb(fnb, g_cap - 30, 11) == g_cap - 30, "de lai dung 30 byte trong");
	fill_pat(rec, 40, 0, 12);
	errno = 0;
	CHECK(write(fnb, rec, 40) < 0 && errno == EAGAIN, "write(40) khi con 30 byte trong (O_NONBLOCK) -> EAGAIN, khong ghi 30 byte");
	CHECK(write(fnb, rec, 30) == 30, "write(30) vua khit cho trong -> 30");
	CHECK(read_all_nb(fnb, r, g_cap + 16) == g_cap && check_pat(r + g_cap - 30, 30, 0, 12),
	      "buffer chi chua dung du lieu tung write() tron ven");

	/* (b) write(40) chan: chi ket thuc khi co >= 40 byte trong */
	CHECK(write_pat_nb(fnb, g_cap - 30, 13) == g_cap - 30, "lai de 30 byte trong");
	o = op_write(fw, rec, 40);
	op_start(&o);
	expect_sleeping(&o, 300, "write(40) khi con 30 byte trong");
	CHECK(read(fnb, r, 5) == 5, "reader giai phong 5 byte (con 35 < 40)");
	expect_sleeping(&o, 300, "write(40) khi con 35 byte trong (khong duoc ghi mot phan)");
	CHECK(read(fnb, r, 10) == 10, "reader giai phong them 10 byte (con 45 >= 40)");
	CHECK(op_wait(&o, 2000) && o.ret == 40, "write(40) hoan tat, tra ve 40 (ret=%zd)", o.ret);
	got = read_all_nb(fnb, r, g_cap + 16);
	CHECK(got == g_cap - 30 - 15 + 40 && check_pat(r + got - 40, 40, 0, 12),
	      "40 byte nam lien nhau o cuoi buffer (%zu byte)", got);

	/* (c) dung 64 byte khi con dung 64 byte trong */
	CHECK(write_pat_nb(fnb, g_cap - 64, 14) == g_cap - 64, "de lai 64 byte trong");
	fill_pat(rec, 64, 0, 15);
	CHECK(write(fnb, rec, 64) == 64, "write(64) -> 64");
	got = read_all_nb(fnb, r, g_cap + 16);
	CHECK(got == g_cap && check_pat(r + g_cap - 64, 64, 0, 15), "64 byte duoc luu nguyen ven");
	close(fw);
	close(fnb);
	free(r);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC10 - O_NONBLOCK: le ra phai ngu -> EAGAIN                          */
/* ------------------------------------------------------------------ */
static int tc10(void)
{
	int fd, fl;
	uint8_t b[256], *r = malloc(g_cap + 16);
	uint64_t t0;

	drain(g_dev0);
	fd = xopen(g_dev0, O_RDWR | O_NONBLOCK);
	t0 = now_ms();
	errno = 0;
	CHECK(read(fd, b, 10) == -1 && errno == EAGAIN && now_ms() - t0 < 200, "read() buffer rong -> EAGAIN ngay lap tuc");
	CHECK(write_pat_nb(fd, g_cap, 16) == g_cap, "lam day buffer");
	errno = 0;
	CHECK(write(fd, b, 1) == -1 && errno == EAGAIN, "write(1) buffer day -> EAGAIN");
	errno = 0;
	CHECK(write(fd, b, 200) == -1 && errno == EAGAIN, "write(200) buffer day -> EAGAIN");
	CHECK(read_all_nb(fd, r, g_cap + 16) == g_cap && check_pat(r, g_cap, 0, 16), "EAGAIN khong lam thay doi buffer");
	close(fd);

	/* bat O_NONBLOCK bang fcntl tren fd von la blocking */
	fd = xopen(g_dev0, O_RDWR);
	fl = fcntl(fd, F_GETFL);
	CHECK(fcntl(fd, F_SETFL, fl | O_NONBLOCK) == 0, "fcntl(F_SETFL, O_NONBLOCK)");
	errno = 0;
	CHECK(read(fd, b, 10) == -1 && errno == EAGAIN, "read() sau fcntl -> EAGAIN");
	close(fd);
	free(r);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC11 - dang ngu nhan tin hieu -> -ERESTARTSYS                        */
/* ------------------------------------------------------------------ */
static atomic_int g_sigcount;
static void on_usr1(int s) { (void)s; atomic_fetch_add(&g_sigcount, 1); }

static void set_usr1(int restart)
{
	struct sigaction sa;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_usr1;
	sa.sa_flags = restart ? SA_RESTART : 0;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGUSR1, &sa, NULL);
}

static int tc11(void)
{
	int fw, fr, fnb;
	char b[16];
	uint8_t *r = malloc(g_cap + 16), w10[10];
	struct op o;
	pid_t pid;
	int st;
	uint64_t t0;

	drain(g_dev0);
	fw = xopen(g_dev0, O_WRONLY);
	fr = xopen(g_dev0, O_RDONLY);
	fnb = xopen(g_dev0, O_RDWR | O_NONBLOCK);

	/* (a) read dang ngu + tin hieu (khong SA_RESTART) -> EINTR */
	set_usr1(0);
	o = op_read(fr, b, sizeof(b));
	op_start(&o);
	expect_sleeping(&o, 200, "read() tren buffer rong");
	pthread_kill(o.th, SIGUSR1);
	CHECK(op_wait(&o, 2000) && o.ret == -1 && o.err == EINTR,
	      "read() bi ngat boi SIGUSR1 -> -1/EINTR (ret=%zd err=%d)", o.ret, o.err);
	CHECK(write(fw, "abc", 3) == 3 && read(fr, b, sizeof(b)) == 3 && !memcmp(b, "abc", 3),
	      "sau khi bi ngat, buffer khong mat/them du lieu");

	/* (b) write dang ngu + tin hieu -> EINTR, buffer khong doi */
	CHECK(write_pat_nb(fnb, g_cap, 17) == g_cap, "lam day buffer");
	memset(w10, 'Z', sizeof(w10));
	o = op_write(fw, w10, sizeof(w10));
	op_start(&o);
	expect_sleeping(&o, 200, "write() tren buffer day");
	pthread_kill(o.th, SIGUSR1);
	CHECK(op_wait(&o, 2000) && o.ret == -1 && o.err == EINTR,
	      "write() bi ngat boi SIGUSR1 -> -1/EINTR (ret=%zd err=%d)", o.ret, o.err);
	CHECK(read_all_nb(fnb, r, g_cap + 16) == g_cap && check_pat(r, g_cap, 0, 17),
	      "buffer giu nguyen %zu byte cu, khong co byte 'Z' nao", g_cap);

	/* (c) SA_RESTART: kernel tu khoi dong lai -> chung to tra ve -ERESTARTSYS
	 *     (neu driver tra -EINTR thi read() se tra ve -1/EINTR du co SA_RESTART) */
	set_usr1(1);
	atomic_store(&g_sigcount, 0);
	o = op_read(fr, b, sizeof(b));
	op_start(&o);
	expect_sleeping(&o, 200, "read() tren buffer rong");
	pthread_kill(o.th, SIGUSR1);
	sleep_ms(300);
	CHECK(atomic_load(&g_sigcount) == 1, "handler SIGUSR1 da chay 1 lan");
	expect_sleeping(&o, 1, "read() sau tin hieu voi SA_RESTART (da duoc khoi dong lai)");
	CHECK(write(fw, "q", 1) == 1 && op_wait(&o, 2000) && o.ret == 1 && b[0] == 'q',
	      "read() khoi dong lai va nhan du lieu 'q' (ret=%zd) => driver tra ve -ERESTARTSYS", o.ret);
	o = op_write(fw, w10, sizeof(w10));
	CHECK(write_pat_nb(fnb, g_cap, 18) == g_cap, "lam day buffer");
	op_start(&o);
	expect_sleeping(&o, 200, "write() tren buffer day");
	pthread_kill(o.th, SIGUSR1);
	expect_sleeping(&o, 300, "write() sau tin hieu voi SA_RESTART (da duoc khoi dong lai)");
	CHECK(read(fnb, r, 20) == 20 && op_wait(&o, 2000) && o.ret == 10,
	      "write() khoi dong lai va hoan tat (ret=%zd)", o.ret);
	drain(g_dev0);

	/* (d) SIGKILL tien trinh dang ngu trong read() -> ket thuc ngay */
	pid = fork();
	if (pid == 0) {
		char c;
		int f = open(g_dev0, O_RDONLY);

		if (read(f, &c, 1) < 0) { /* khong toi duoc */ }
		_exit(0);
	}
	sleep_ms(300);
	t0 = now_ms();
	kill(pid, SIGKILL);
	CHECK(waitpid(pid, &st, 0) == pid && WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL && now_ms() - t0 < 1000,
	      "tien trinh con dang ngu trong read() bi SIGKILL ket thuc ngay");
	close(fnb);
	close(fr);
	close(fw);
	free(r);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC12 - con tro user khong hop le -> EFAULT, buffer khong doi         */
/* ------------------------------------------------------------------ */
/* volatile de trinh bien dich khong phan tich con tro (tranh canh bao) */
static void *volatile g_badptr = (void *)8;

static int tc12(void)
{
	long pg = sysconf(_SC_PAGESIZE);
	uint8_t *m, *r = malloc(g_cap + 16);
	char b[32];
	int fd;
	struct pollfd p;

	drain(g_dev0);
	fd = xopen(g_dev0, O_RDWR | O_NONBLOCK);
	m = mmap(NULL, 2 * pg, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	CHECK(m != MAP_FAILED && mprotect(m + pg, pg, PROT_NONE) == 0, "tao vung nho: trang 1 hop le, trang 2 PROT_NONE");
	memset(m, 'M', pg);

	/* write */
	errno = 0;
	CHECK(write(fd, g_badptr, 10) == -1 && errno == EFAULT, "write(con tro 0x8, khong hop le) -> EFAULT");
	errno = 0;
	CHECK(write(fd, m + pg, 10) == -1 && errno == EFAULT, "write(con tro vao trang PROT_NONE) -> EFAULT");
	errno = 0;
	CHECK(write(fd, m + pg - 32, 64) == -1 && errno == EFAULT, "write(64) 32 byte hop le + 32 byte loi -> EFAULT");
	errno = 0;
	CHECK(write(fd, m + pg - 100, 300) == -1 && errno == EFAULT, "write(300) loi mot phan -> EFAULT");
	p.fd = fd; p.events = POLLIN; p.revents = 0;
	CHECK(poll(&p, 1, 0) == 0, "sau cac lan EFAULT buffer van rong (poll khong bao POLLIN)");

	/* loi o doan thu hai khi ghi vat qua diem wrap */
	CHECK(write_pat_nb(fd, g_cap - 20, 19) == g_cap - 20 && read_all_nb(fd, r, g_cap) == g_cap - 20,
	      "dua tail toi capacity-20");
	errno = 0;
	CHECK(write(fd, m + pg - 50, 100) == -1 && errno == EFAULT, "write(100) vat qua wrap, loi o doan sau -> EFAULT");
	CHECK(write(fd, "OK", 2) == 2 && read(fd, b, sizeof(b)) == 2 && !memcmp(b, "OK", 2),
	      "buffer khong chua byte nao cua lan ghi loi");

	/* read */
	CHECK(write(fd, "hello world", 11) == 11, "ghi 'hello world'");
	errno = 0;
	CHECK(read(fd, g_badptr, 11) == -1 && errno == EFAULT, "read(con tro 0x8, khong hop le) -> EFAULT");
	errno = 0;
	CHECK(read(fd, m + pg - 4, 11) == -1 && errno == EFAULT, "read() 4 byte hop le + 7 byte loi -> EFAULT");
	mprotect(m, pg, PROT_READ);
	errno = 0;
	CHECK(read(fd, m, 11) == -1 && errno == EFAULT, "read() vao trang chi doc -> EFAULT");
	CHECK(read(fd, b, sizeof(b)) == 11 && !memcmp(b, "hello world", 11), "du lieu 'hello world' van con nguyen");
	munmap(m, 2 * pg);
	close(fd);
	free(r);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC13 - poll()                                                       */
/* ------------------------------------------------------------------ */
static short poll_now(int fd)
{
	struct pollfd p = { .fd = fd, .events = POLLIN | POLLOUT };

	if (poll(&p, 1, 0) < 0)
		FAIL("poll loi: %s", strerror(errno));
	return p.revents;
}

static int tc13(void)
{
	int fd, fr;
	short ev;
	uint8_t b[64], *r = malloc(g_cap);
	struct op o;
	uint64_t t0;

	drain(g_dev0);
	fd = xopen(g_dev0, O_RDWR | O_NONBLOCK);
	ev = poll_now(fd);
	CHECK((ev & POLLOUT) && !(ev & POLLIN), "buffer rong: POLLOUT, khong POLLIN (revents=0x%x)", ev);
	CHECK(write(fd, "x", 1) == 1, "ghi 1 byte");
	ev = poll_now(fd);
	CHECK((ev & POLLOUT) && (ev & POLLIN), "co du lieu va con cho: POLLIN|POLLOUT (revents=0x%x)", ev);
	CHECK(write_pat_nb(fd, g_cap - 1, 20) == g_cap - 1, "lam day buffer");
	ev = poll_now(fd);
	CHECK((ev & POLLIN) && !(ev & POLLOUT), "buffer day: POLLIN, khong POLLOUT (revents=0x%x)", ev);
	read_all_nb(fd, r, g_cap);

	/* poll cho POLLIN duoc danh thuc khi co du lieu */
	o = (struct op){ .kind = OP_POLL, .fd = fd, .events = POLLIN, .timeout = 5000 };
	op_start(&o);
	expect_sleeping(&o, 300, "poll(POLLIN) tren buffer rong");
	t0 = now_ms();
	CHECK(write(fd, "y", 1) == 1, "ghi 1 byte");
	CHECK(op_wait(&o, 2000) && o.ret == 1 && (o.revents & POLLIN),
	      "poll(POLLIN) thuc day sau %llu ms voi POLLIN", (unsigned long long)(now_ms() - t0));
	CHECK(read(fd, b, 1) == 1, "read() sau POLLIN thanh cong ngay");

	/* poll cho POLLOUT duoc danh thuc khi co cho trong */
	CHECK(write_pat_nb(fd, g_cap, 21) == g_cap, "lam day buffer");
	o = (struct op){ .kind = OP_POLL, .fd = fd, .events = POLLOUT, .timeout = 5000 };
	op_start(&o);
	expect_sleeping(&o, 300, "poll(POLLOUT) tren buffer day");
	CHECK(read(fd, b, 1) == 1, "doc 1 byte");
	CHECK(op_wait(&o, 2000) && o.ret == 1 && (o.revents & POLLOUT), "poll(POLLOUT) thuc day voi POLLOUT");
	CHECK(write(fd, b, 1) == 1, "write() sau POLLOUT thanh cong ngay");
	read_all_nb(fd, r, g_cap);
	close(fd);

	/* khong con writer: reader thay POLLHUP (giong pipe) */
	fr = xopen(g_dev0, O_RDONLY | O_NONBLOCK);
	ev = poll_now(fr);
	CHECK((ev & POLLHUP) && !(ev & POLLIN), "fd chi doc, khong co writer: POLLHUP (revents=0x%x)", ev);
	close(fr);
	free(r);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC15 - stress 4 writer + 4 reader, ban ghi 64 byte tu kiem chung     */
/* ------------------------------------------------------------------ */
#define NW 4
#define NR 4
#define REC 64
#define MAXSEQ (1ULL << 28)		/* toi da ban ghi/writer (bitmap 32 MiB) */
#define MAGIC 0x53425031u		/* "SBP1" */

struct rec {
	uint32_t magic;
	uint16_t wid;
	uint16_t len;
	uint64_t seq;
	uint8_t payload[40];
	uint64_t csum;
};
_Static_assert(sizeof(struct rec) == REC, "rec phai dung 64 byte");

static uint64_t mix64(uint64_t x)
{
	x ^= x >> 33; x *= 0xff51afd7ed558ccdULL;
	x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ULL;
	x ^= x >> 33;
	return x;
}

static void rec_make(struct rec *r, unsigned int wid, uint64_t seq)
{
	uint64_t h = mix64(((uint64_t)wid << 56) ^ seq);

	r->magic = MAGIC;
	r->wid = (uint16_t)wid;
	r->len = REC;
	r->seq = seq;
	for (int i = 0; i < 40; i++)
		r->payload[i] = (uint8_t)(h >> ((i % 8) * 8)) ^ (uint8_t)i;
	r->csum = mix64(h ^ 0x5a5a5a5aULL);
}

static int rec_ok(const struct rec *r)
{
	struct rec e;

	if (r->magic != MAGIC || r->wid >= NW || r->len != REC || r->seq >= MAXSEQ)
		return 0;
	rec_make(&e, r->wid, r->seq);
	return !memcmp(&e, r, sizeof(e));
}

static atomic_int g_stop;
static uint64_t g_written[NW];
static _Atomic uint64_t *g_seen[NW];		/* bitmap ban ghi da doc */
static atomic_ullong g_dup, g_corrupt, g_misalign, g_order, g_bytes_read;
static int g_wfd[NW];

static uint64_t xorshift(uint64_t *s)
{
	*s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17;
	return *s;
}

static void *stress_writer(void *arg)
{
	unsigned int wid = (unsigned int)(uintptr_t)arg;
	struct rec buf[8];
	uint64_t seq = 0, rnd = 0x9e3779b97f4a7c15ULL * (wid + 1);

	while (!atomic_load(&g_stop) && seq + 8 < MAXSEQ) {
		unsigned int k = 1 + (unsigned int)(xorshift(&rnd) % 8);
		size_t len = (size_t)k * REC, off = 0;

		for (unsigned int i = 0; i < k; i++)
			rec_make(&buf[i], wid, seq + i);
		while (off < len) {
			ssize_t r = write(g_wfd[wid], (char *)buf + off, len - off);

			if (r <= 0) {
				printf("[tc15] FAIL: writer %u write() = %zd errno=%d\n", wid, r, errno);
				atomic_fetch_add(&g_corrupt, 1);
				goto out;
			}
			off += (size_t)r;
		}
		seq += k;
	}
out:
	g_written[wid] = seq;
	close(g_wfd[wid]);		/* writer cuoi cung dong -> reader nhan EOF */
	return NULL;
}

static void *stress_reader(void *arg)
{
	const char *path = arg;
	int fd = xopen(path, O_RDONLY);
	struct rec buf[8];
	uint64_t last[NW], rnd = (uint64_t)(uintptr_t)&fd | 1;

	for (int i = 0; i < NW; i++)
		last[i] = UINT64_MAX;
	for (;;) {
		unsigned int k = 1 + (unsigned int)(xorshift(&rnd) % 8);
		ssize_t r = read(fd, buf, (size_t)k * REC);

		if (r == 0)
			break;			/* EOF: moi writer da dong */
		if (r < 0) {
			printf("[tc15] FAIL: read() errno=%d\n", errno);
			atomic_fetch_add(&g_corrupt, 1);
			break;
		}
		atomic_fetch_add(&g_bytes_read, (unsigned long long)r);
		if (r % REC) {
			atomic_fetch_add(&g_misalign, 1);
			continue;
		}
		for (ssize_t i = 0; i < r / REC; i++) {
			struct rec *p = &buf[i];
			uint64_t bit, old;

			if (!rec_ok(p)) {
				atomic_fetch_add(&g_corrupt, 1);
				continue;
			}
			if (last[p->wid] != UINT64_MAX && p->seq <= last[p->wid])
				atomic_fetch_add(&g_order, 1);
			last[p->wid] = p->seq;
			bit = 1ULL << (p->seq % 64);
			old = atomic_fetch_or(&g_seen[p->wid][p->seq / 64], bit);
			if (old & bit)
				atomic_fetch_add(&g_dup, 1);
		}
	}
	close(fd);
	return NULL;
}

static int tc15(void)
{
	pthread_t wt[NW], rt[NR];
	uint64_t lost = 0, extra = 0, total = 0, t0;

	if (g_cap % REC)
		FAIL("capacity phai la boi so cua %d cho stress test", REC);
	watchdog((unsigned int)g_secs + 120);
	drain(g_dev0);
	for (int i = 0; i < NW; i++) {
		g_seen[i] = calloc(MAXSEQ / 64, sizeof(uint64_t));
		if (!g_seen[i])
			FAIL("calloc bitmap");
		g_wfd[i] = xopen(g_dev0, O_WRONLY);	/* mo writer truoc reader */
	}
	INFO("%d writer + %d reader, %d giay, ban ghi %d byte, capacity=%zu", NW, NR, g_secs, REC, g_cap);
	t0 = now_ms();
	for (int i = 0; i < NR; i++)
		pthread_create(&rt[i], NULL, stress_reader, (void *)g_dev0);
	for (int i = 0; i < NW; i++)
		pthread_create(&wt[i], NULL, stress_writer, (void *)(uintptr_t)i);
	for (int s = 1; s <= g_secs; s++) {
		sleep_ms(1000);
		if (s % 10 == 0)
			INFO("t=%2ds  da doc %llu MiB", s, (unsigned long long)(atomic_load(&g_bytes_read) >> 20));
	}
	atomic_store(&g_stop, 1);
	for (int i = 0; i < NW; i++)
		pthread_join(wt[i], NULL);
	for (int i = 0; i < NR; i++)
		pthread_join(rt[i], NULL);

	for (int w = 0; w < NW; w++) {
		uint64_t ok = 0;

		for (uint64_t q = 0; q < MAXSEQ / 64; q++) {
			uint64_t v = atomic_load(&g_seen[w][q]);

			if (!v)
				continue;
			for (int b = 0; b < 64; b++)
				if (v & (1ULL << b)) {
					if (q * 64 + b < g_written[w])
						ok++;
					else
						extra++;
				}
		}
		lost += g_written[w] - ok;
		total += g_written[w];
		INFO("writer %d: ghi %llu ban ghi, doc duoc %llu", w,
		     (unsigned long long)g_written[w], (unsigned long long)ok);
	}
	INFO("tong %llu ban ghi (%llu MiB) trong %.1f s",
	     (unsigned long long)total, (unsigned long long)((total * REC) >> 20), (now_ms() - t0) / 1000.0);
	INFO("mat=%llu  doc-hai-lan=%llu  hong/tron-lan=%llu  lech-bien=%llu  sai-thu-tu=%llu  thua=%llu",
	     (unsigned long long)lost, (unsigned long long)atomic_load(&g_dup),
	     (unsigned long long)atomic_load(&g_corrupt), (unsigned long long)atomic_load(&g_misalign),
	     (unsigned long long)atomic_load(&g_order), (unsigned long long)extra);
	CHECK(total > 0, "co du lieu duoc truyen");
	CHECK(lost == 0, "khong byte nao bi mat");
	CHECK(atomic_load(&g_dup) == 0, "khong ban ghi nao bi doc hai lan");
	CHECK(atomic_load(&g_corrupt) == 0 && atomic_load(&g_misalign) == 0 && extra == 0,
	      "khong ban ghi nao bi hong/tron lan");
	CHECK(atomic_load(&g_order) == 0, "thu tu FIFO cua tung writer duoc giu");
	CHECK(atomic_load(&g_bytes_read) == total * REC, "tong byte doc = tong byte ghi = %llu",
	      (unsigned long long)(total * REC));
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC16 - write() <= 64 byte khong bao gio xen ke (ban ghi do dai thay doi) */
/* ------------------------------------------------------------------ */
#define V_MAGIC 0xA5

static void vrec_make(uint8_t *b, unsigned int len, unsigned int wid, uint32_t seq)
{
	uint8_t sum = 0;

	b[0] = V_MAGIC;
	b[1] = (uint8_t)len;
	b[2] = (uint8_t)wid;
	memcpy(b + 4, &seq, 4);
	for (unsigned int i = 8; i < len; i++)
		b[i] = (uint8_t)(seq * 13u + wid * 101u + i);
	for (unsigned int i = 0; i < len; i++)
		if (i != 3)
			sum += b[i];
	b[3] = (uint8_t)~sum;
}

static void *v_writer(void *arg)
{
	unsigned int wid = (unsigned int)(uintptr_t)arg;
	uint8_t b[ATOMIC_MAX];
	uint32_t seq = 0;
	uint64_t rnd = 0x1234567ULL * (wid + 3);

	while (!atomic_load(&g_stop)) {
		unsigned int len = 12 + (unsigned int)(xorshift(&rnd) % (ATOMIC_MAX - 12 + 1));
		ssize_t r;

		vrec_make(b, len, wid, seq);
		r = write(g_wfd[wid], b, len);
		if (r != (ssize_t)len) {
			printf("[tc16] FAIL: writer %u write(%u) = %zd (khong nguyen tu)\n", wid, len, r);
			atomic_fetch_add(&g_corrupt, 1);
			break;
		}
		seq++;
	}
	g_written[wid] = seq;
	close(g_wfd[wid]);
	return NULL;
}

static int tc16(void)
{
	pthread_t wt[NW];
	int fd;
	uint8_t *st = malloc(1 << 16);
	size_t have = 0;
	uint32_t next[NW] = { 0 };
	uint64_t recs = 0, bad = 0, rnd = 77;
	int secs = g_secs;

	watchdog((unsigned int)secs + 60);
	drain(g_dev0);
	for (int i = 0; i < NW; i++)
		g_wfd[i] = xopen(g_dev0, O_WRONLY);
	fd = xopen(g_dev0, O_RDONLY);
	INFO("%d writer ghi ban ghi 12..64 byte, 1 reader doc kich thuoc ngau nhien, %d giay", NW, secs);
	for (int i = 0; i < NW; i++)
		pthread_create(&wt[i], NULL, v_writer, (void *)(uintptr_t)i);

	uint64_t end = now_ms() + (uint64_t)secs * 1000;
	for (;;) {
		size_t want = 1 + (size_t)(xorshift(&rnd) % 1000);
		ssize_t r;

		if (!atomic_load(&g_stop) && now_ms() >= end)
			atomic_store(&g_stop, 1);
		r = read(fd, st + have, want);
		if (r == 0)
			break;
		if (r < 0)
			FAIL("read loi: %s", strerror(errno));
		have += (size_t)r;
		/* tach ban ghi */
		size_t pos = 0;
		while (have - pos >= 2) {
			uint8_t *p = st + pos;
			unsigned int len = p[1];
			uint8_t sum = 0;
			uint32_t seq;

			if (p[0] != V_MAGIC || len < 12 || len > ATOMIC_MAX) {
				bad++;
				break;
			}
			if (have - pos < len)
				break;
			for (unsigned int i = 0; i < len; i++)
				if (i != 3)
					sum += p[i];
			memcpy(&seq, p + 4, 4);
			if ((uint8_t)~sum != p[3] || p[2] >= NW || seq != next[p[2]]) {
				bad++;
				break;
			}
			uint8_t chk[ATOMIC_MAX];
			vrec_make(chk, len, p[2], seq);
			if (memcmp(chk, p, len)) {
				bad++;
				break;
			}
			next[p[2]]++;
			recs++;
			pos += len;
		}
		if (bad) {
			INFO("phat hien ban ghi bi tron lan/hong tai ban ghi thu %llu", (unsigned long long)recs);
			break;
		}
		memmove(st, st + pos, have - pos);
		have -= pos;
	}
	atomic_store(&g_stop, 1);
	if (bad) {
		/* rut het de writer khong bi ket */
		uint8_t tmp[4096];
		while (read(fd, tmp, sizeof(tmp)) > 0)
			;
	}
	for (int i = 0; i < NW; i++)
		pthread_join(wt[i], NULL);
	close(fd);
	INFO("da kiem tra %llu ban ghi", (unsigned long long)recs);
	CHECK(bad == 0 && atomic_load(&g_corrupt) == 0, "moi write() <= 64 byte xuat hien lien mach, khong xen ke");
	CHECK(have == 0, "khong con byte le o cuoi luong (%zu)", have);
	for (int i = 0; i < NW; i++)
		CHECK(next[i] == g_written[i], "writer %d: %u/%llu ban ghi, dung thu tu, khong mat", i, next[i],
		      (unsigned long long)g_written[i]);
	free(st);
	return 0;
}

/* ------------------------------------------------------------------ */
/* TC17 - khong ngu khi giu lock ma phia danh thuc can                  */
/* ------------------------------------------------------------------ */
static void must_finish(struct op *o, const char *what)
{
	op_start(o);
	CHECK(op_wait(o, 2000), "%s hoan tat trong < 2 s khi co tien trinh khac dang ngu trong driver", what);
}

static int tc17(void)
{
	int fw, fr, fnb;
	char b[128], c = 'k';
	uint8_t *r = malloc(g_cap + 16);
	struct op sleeper, o;

	watchdog(30);
	drain(g_dev0);
	drain(g_dev1);
	fw = xopen(g_dev0, O_WRONLY);
	fr = xopen(g_dev0, O_RDONLY);

	/* (a) mot reader ngu tren buffer rong */
	sleeper = op_read(fr, b, sizeof(b));
	op_start(&sleeper);
	expect_sleeping(&sleeper, 300, "reader tren buffer rong");
	o = (struct op){ .kind = OP_OPEN, .path = g_dev0, .flags = O_RDWR | O_NONBLOCK };
	must_finish(&o, "open() thiet bi");
	fnb = (int)o.ret;
	CHECK(fnb >= 0, "open() thanh cong");
	o = (struct op){ .kind = OP_POLL, .fd = fnb, .events = POLLIN | POLLOUT, .timeout = 0 };
	must_finish(&o, "poll()");
	o = op_write(fw, &c, 1);
	must_finish(&o, "write() danh thuc reader");
	CHECK(op_wait(&sleeper, 2000) && sleeper.ret == 1, "reader dang ngu duoc danh thuc va nhan 1 byte");

	/* (b) mot writer ngu tren buffer day */
	CHECK(write_pat_nb(fnb, g_cap, 22) == g_cap, "lam day buffer");
	sleeper = op_write(fw, b, 100);
	op_start(&sleeper);
	expect_sleeping(&sleeper, 300, "writer tren buffer day");
	o = op_read(fr, r, 100);
	must_finish(&o, "read() giai phong cho");
	CHECK(op_wait(&sleeper, 2000) && sleeper.ret > 0, "writer dang ngu duoc danh thuc (ret=%zd)", sleeper.ret);

	/* (c) thiet bi kia khong bi anh huong khi sbpipe0 co tien trinh ngu */
	drain(g_dev0);
	sleeper = op_read(fr, b, sizeof(b));
	op_start(&sleeper);
	expect_sleeping(&sleeper, 200, "reader tren sbpipe0");
	{
		int f1 = xopen(g_dev1, O_RDWR | O_NONBLOCK);

		o = op_write(f1, "ab", 2);
		must_finish(&o, "write() tren sbpipe1");
		o = op_read(f1, b, 2);
		must_finish(&o, "read() tren sbpipe1");
		close(f1);
	}
	CHECK(write(fw, "e", 1) == 1 && op_wait(&sleeper, 2000), "don dep: reader sbpipe0 ket thuc");
	close(fnb);
	close(fr);
	close(fw);
	free(r);
	return 0;
}

/* ------------------------------------------------------------------ */
static const struct {
	const char *name;
	int (*fn)(void);
	const char *desc;
} tests[] = {
	{ "tc01", tc01, "Cau truc: 2 thiet bi, major dong, cdev/class/device" },
	{ "tc02", tc02, "Buffer rieng tung thiet bi, dung luong = capacity" },
	{ "tc03", tc03, "Stream: lseek()/pread()/pwrite() -> ESPIPE" },
	{ "tc04", tc04, "read() co du lieu: <= so byte yeu cau, FIFO, xoa khoi buffer" },
	{ "tc05", tc05, "read() buffer rong, con writer: ngu toi khi co du lieu" },
	{ "tc06", tc06, "read() buffer rong, khong con writer: tra ve 0" },
	{ "tc07", tc07, "write() con cho: luu nhieu nhat co the, tra ve so byte" },
	{ "tc08", tc08, "write() buffer day: ngu toi khi reader giai phong cho" },
	{ "tc09", tc09, "write() <= 64 byte: luu toan bo mot lan" },
	{ "tc10", tc10, "O_NONBLOCK: le ra phai ngu -> EAGAIN" },
	{ "tc11", tc11, "Dang ngu nhan tin hieu -> -ERESTARTSYS" },
	{ "tc12", tc12, "Con tro user khong hop le -> EFAULT, buffer khong doi" },
	{ "tc13", tc13, "poll(): POLLIN khi co du lieu, POLLOUT khi con cho" },
	{ "tc15", tc15, "Stress 4 writer/4 reader: moi byte doc dung mot lan" },
	{ "tc16", tc16, "Stress: write() <= 64 byte khong xen ke" },
	{ "tc17", tc17, "Khong ngu khi giu lock ma phia danh thuc can" },
};

static void usage(void)
{
	fprintf(stderr, "usage: sbtest <tc> [-d dev0] [-e dev1] [-c capacity] [-t seconds]\n");
	for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++)
		fprintf(stderr, "  %s  %s\n", tests[i].name, tests[i].desc);
	exit(2);
}

int main(int argc, char **argv)
{
	int opt;

	if (argc < 2)
		usage();
	g_tc = argv[1];
	optind = 2;
	while ((opt = getopt(argc, argv, "d:e:c:t:")) != -1) {
		switch (opt) {
		case 'd': g_dev0 = optarg; break;
		case 'e': g_dev1 = optarg; break;
		case 'c': g_cap = strtoul(optarg, NULL, 0); break;
		case 't': g_secs = atoi(optarg); break;
		default: usage();
		}
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
		if (strcmp(g_tc, tests[i].name))
			continue;
		INFO("%s", tests[i].desc);
		if (!getenv("SBTEST_NO_WATCHDOG") && strcmp(g_tc, "tc15") && strcmp(g_tc, "tc16"))
			watchdog(30);
		tests[i].fn();
		logmsg("PASS", "%s", tests[i].desc);
		return 0;
	}
	usage();
	return 2;
}
