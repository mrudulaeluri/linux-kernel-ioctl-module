// SPDX-License-Identifier: GPL-2.0
/*
 * Functional tests for the kmod block-access module.
 *
 * Usage: kmod_test <control device> <block device>
 *        e.g. kmod_test /dev/kmod /dev/vda
 *
 * The block device is read directly (O_DIRECT) to confirm that data written
 * through the module really landed at the requested offset. Its contents are
 * overwritten: only ever point this at a scratch disk inside a VM.
 *
 * Output is TAP: one "ok N - name" or "not ok N - name" line per check,
 * then a summary. The exit status is 0 only if every check passed.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../ioctl-defines.h"

#define SECTOR 512u
#define MAGIC 0x6b6d6f64u /* "kmod" */

static const char *ctl_path;
static const char *blk_path;
static uint64_t dev_size;
static unsigned int max_req = 1u << 20;
static int n_pass, n_fail;

__attribute__((format(printf, 2, 3)))
static void check(int cond, const char *fmt, ...)
{
	va_list ap;

	if (cond)
		n_pass++;
	else
		n_fail++;
	printf("%s %d - ", cond ? "ok" : "not ok", n_pass + n_fail);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
	fflush(stdout);
}

static void *xalloc(size_t len)
{
	void *p;

	if (posix_memalign(&p, 4096, len ? len : 4096)) {
		perror("posix_memalign");
		exit(2);
	}
	return p;
}

/* Every sector carries its own absolute sector number and a generation. */
struct stamp {
	uint32_t magic;
	uint32_t gen;
	uint64_t sector;
};

static void fill(unsigned char *buf, size_t len, uint64_t off, uint32_t gen)
{
	size_t i, j;

	for (i = 0; i < len; i += SECTOR) {
		struct stamp st = { MAGIC, gen, (off + i) / SECTOR };

		for (j = sizeof(st); j < SECTOR; j++)
			buf[i + j] = (unsigned char)(st.sector * 31 + j * 7 + gen);
		memcpy(buf + i, &st, sizeof(st));
	}
}

/* Returns the number of sectors that do not match the expected pattern. */
static size_t verify(const unsigned char *buf, size_t len, uint64_t off,
		     uint32_t gen)
{
	unsigned char *want = xalloc(len);
	size_t i, bad = 0;

	fill(want, len, off, gen);
	for (i = 0; i < len; i += SECTOR)
		if (memcmp(buf + i, want + i, SECTOR))
			bad++;
	free(want);
	return bad;
}

static int rw_cur(int fd, unsigned long cmd, void *buf, unsigned int size)
{
	struct block_rw_ops op = { .data = buf, .size = size };

	return ioctl(fd, cmd, &op) ? -errno : 0;
}

static int rw_off(int fd, unsigned long cmd, void *buf, unsigned int size,
		  uint64_t off)
{
	struct block_rwoffset_ops op = { .data = buf, .size = size };

	op.offset = off;
	if ((uint64_t)op.offset != off)
		return -EOVERFLOW; /* the header's offset type cannot hold it */
	return ioctl(fd, cmd, &op) ? -errno : 0;
}

static int raw_read(void *buf, size_t len, uint64_t off)
{
	int fd = open(blk_path, O_RDONLY | O_DIRECT);
	ssize_t n;

	if (fd < 0)
		return -errno;
	n = pread(fd, buf, len, off);
	close(fd);
	return n == (ssize_t)len ? 0 : -EIO;
}

static int raw_write(const void *buf, size_t len, uint64_t off)
{
	int fd = open(blk_path, O_WRONLY | O_DIRECT);
	ssize_t n;

	if (fd < 0)
		return -errno;
	n = pwrite(fd, buf, len, off);
	fsync(fd);
	close(fd);
	return n == (ssize_t)len ? 0 : -EIO;
}

static int open_ctl(void)
{
	int fd = open(ctl_path, O_RDWR);

	if (fd < 0) {
		fprintf(stderr, "open %s: %s\n", ctl_path, strerror(errno));
		exit(2);
	}
	return fd;
}

/* Write with an explicit offset, read back through the module and raw. */
static void roundtrip(int fd, unsigned int size, uint64_t off, uint32_t gen,
		      const char *what)
{
	unsigned char *w = xalloc(size), *r = xalloc(size);
	int ret;

	fill(w, size, off, gen);
	ret = rw_off(fd, BWRITEOFFSET, w, size, off);
	check(ret == 0, "%s: write %u B at %llu (ret %d)", what, size,
	      (unsigned long long)off, ret);
	memset(r, 0, size);
	ret = rw_off(fd, BREADOFFSET, r, size, off);
	check(ret == 0 && verify(r, size, off, gen) == 0,
	      "%s: read back %u B at %llu matches byte for byte (ret %d)",
	      what, size, (unsigned long long)off, ret);
	memset(r, 0, size);
	ret = raw_read(r, size, off);
	check(ret == 0 && verify(r, size, off, gen) == 0,
	      "%s: data is on the disk at %llu", what,
	      (unsigned long long)off);
	free(w);
	free(r);
}

static void test_basic(int fd)
{
	static const unsigned int sizes[] = { 512, 4096, 65536, 1u << 20 };
	unsigned int i;

	for (i = 0; i < 4; i++)
		roundtrip(fd, sizes[i], 8u << 20, 10 + i, "explicit offset");
}

static void test_current_offset(int fd)
{
	const uint64_t base = 16u << 20;
	unsigned char *w = xalloc(8192), *r = xalloc(8192);
	int ret;

	/* An explicit-offset request moves the current offset past it. */
	fill(w, 512, base, 20);
	ret = rw_off(fd, BWRITEOFFSET, w, 512, base);
	check(ret == 0, "current offset: seed write at %llu",
	      (unsigned long long)base);

	fill(w, 4096, base + 512, 21);
	ret = rw_cur(fd, BWRITE, w, 4096);
	check(ret == 0, "current offset: BWRITE 4 KiB (ret %d)", ret);
	fill(w, 4096, base + 512 + 4096, 22);
	ret = rw_cur(fd, BWRITE, w, 4096);
	check(ret == 0, "current offset: second BWRITE advances (ret %d)", ret);

	ret = raw_read(r, 8192, base + 512);
	check(ret == 0 && verify(r, 4096, base + 512, 21) == 0 &&
	      verify(r + 4096, 4096, base + 512 + 4096, 22) == 0,
	      "current offset: BWRITEs landed right after the seed write");

	ret = rw_off(fd, BREADOFFSET, r, 512, base);
	check(ret == 0 && verify(r, 512, base, 20) == 0,
	      "current offset: BREADOFFSET re-positions (ret %d)", ret);
	ret = rw_cur(fd, BREAD, r, 4096);
	check(ret == 0 && verify(r, 4096, base + 512, 21) == 0,
	      "current offset: BREAD continues where the last request ended");
	ret = rw_cur(fd, BREAD, r, 4096);
	check(ret == 0 && verify(r, 4096, base + 512 + 4096, 22) == 0,
	      "current offset: second BREAD advances");
	free(w);
	free(r);
}

static void test_boundaries(int fd)
{
	unsigned char *b = xalloc(8192);
	const uint64_t last = dev_size - SECTOR;
	int ret;

	roundtrip(fd, 512, 0, 30, "first sector");
	roundtrip(fd, 512, last, 31, "last sector");
	roundtrip(fd, 4096, dev_size - 4096, 32, "request ending at the device end");

	fill(b, 1024, last, 33);
	ret = rw_off(fd, BWRITEOFFSET, b, 1024, last);
	check(ret == -EINVAL, "write crossing the device end is rejected (ret %d)",
	      ret);
	ret = rw_off(fd, BREADOFFSET, b, 512, dev_size);
	check(ret == -EINVAL, "read at the device end is rejected (ret %d)", ret);
	ret = rw_off(fd, BREADOFFSET, b, 512, dev_size + (8u << 20));
	check(ret == -EINVAL, "read past the device end is rejected (ret %d)",
	      ret);

	/* Current-offset requests must respect the end of the device too. */
	ret = rw_off(fd, BREADOFFSET, b, 512, last - SECTOR);
	check(ret == 0, "position the current offset at the last sector");
	ret = rw_cur(fd, BWRITE, b, 1024);
	check(ret == -EINVAL,
	      "current-offset write crossing the device end is rejected (ret %d)",
	      ret);

	/*
	 * Offsets above 4 GiB must not wrap. With a 32-bit offset in the
	 * request this cannot even be expressed, which is reported as a
	 * failure: 4 GiB + 512 would otherwise silently become 512.
	 */
	if (dev_size < (1ull << 32)) {
		ret = rw_off(fd, BREADOFFSET, b, 512, (1ull << 32) + SECTOR);
		check(ret == -EINVAL,
		      "offset 4 GiB + 512 on a smaller disk is rejected, not wrapped (ret %d)",
		      ret);
	}
	free(b);
}

static void test_invalid(int fd)
{
	unsigned char *b = xalloc(2u << 20);
	unsigned int bad_sizes[] = { 0, 100, 513, max_req + SECTOR, 2 * max_req };
	unsigned int i;
	int ret;

	for (i = 0; i < sizeof(bad_sizes) / sizeof(bad_sizes[0]); i++) {
		ret = rw_off(fd, BREADOFFSET, b, bad_sizes[i], 0);
		check(ret == -EINVAL, "read of size %u is rejected (ret %d)",
		      bad_sizes[i], ret);
		ret = rw_off(fd, BWRITEOFFSET, b, bad_sizes[i], 0);
		check(ret == -EINVAL, "write of size %u is rejected (ret %d)",
		      bad_sizes[i], ret);
	}
	ret = rw_cur(fd, BREAD, b, 0);
	check(ret == -EINVAL, "current-offset read of size 0 is rejected (ret %d)",
	      ret);
	ret = rw_off(fd, BREADOFFSET, b, 512, 100);
	check(ret == -EINVAL, "unaligned offset 100 is rejected (ret %d)", ret);
	ret = rw_off(fd, BWRITEOFFSET, b, 512, 4097);
	check(ret == -EINVAL, "unaligned offset 4097 is rejected (ret %d)", ret);

	ret = ioctl(fd, _IOW(KMOD_IOC_MAGIC, 99, int), 0) ? -errno : 0;
	check(ret == -ENOTTY, "unknown command returns ENOTTY (ret %d)", ret);

	ret = ioctl(fd, BREADOFFSET, (void *)8) ? -errno : 0;
	check(ret == -EFAULT, "bad request pointer returns EFAULT (ret %d)", ret);
	ret = rw_off(fd, BWRITEOFFSET, (void *)8, 4096, 0);
	check(ret == -EFAULT, "bad write buffer returns EFAULT (ret %d)", ret);
	ret = rw_off(fd, BREADOFFSET, (void *)8, 4096, 0);
	check(ret == -EFAULT, "bad read buffer returns EFAULT (ret %d)", ret);

	free(b);
	roundtrip(fd, 4096, 24u << 20, 40, "after rejected requests");
}

/*
 * Several processes, each with its own open file, stream through their own
 * region using the current offset. Each process must see only its own data.
 */
#define NPROC 8
#define CHUNKS 64
#define CHUNK 4096u

static int region_worker(int id)
{
	const uint64_t base = (32ull << 20) + (uint64_t)id * CHUNKS * CHUNK;
	unsigned char *b = xalloc(CHUNK);
	int fd = open_ctl(), errs = 0, i, round;

	for (round = 0; round < 4; round++) {
		uint32_t gen = 100 + id * 10 + round;

		for (i = 0; i < CHUNKS; i++) {
			uint64_t off = base + (uint64_t)i * CHUNK;

			fill(b, CHUNK, off, gen);
			if (i == 0 ? rw_off(fd, BWRITEOFFSET, b, CHUNK, off) :
				     rw_cur(fd, BWRITE, b, CHUNK))
				errs++;
		}
		for (i = 0; i < CHUNKS; i++) {
			uint64_t off = base + (uint64_t)i * CHUNK;

			memset(b, 0, CHUNK);
			if (i == 0 ? rw_off(fd, BREADOFFSET, b, CHUNK, off) :
				     rw_cur(fd, BREAD, b, CHUNK))
				errs++;
			else if (verify(b, CHUNK, off, gen))
				errs++;
		}
	}
	close(fd);
	return errs ? 1 : 0;
}

static void test_concurrent_files(void)
{
	pid_t pids[NPROC];
	int i, st, bad = 0;

	for (i = 0; i < NPROC; i++) {
		pids[i] = fork();
		if (pids[i] == 0)
			_exit(region_worker(i));
	}
	for (i = 0; i < NPROC; i++) {
		waitpid(pids[i], &st, 0);
		if (!WIFEXITED(st) || WEXITSTATUS(st))
			bad++;
	}
	check(bad == 0,
	      "%d processes with their own open file stream through their own regions without corruption (%d failed)",
	      NPROC, bad);
}

/*
 * Several processes share one open file and read with the current offset.
 * Every read must claim a distinct, whole 4 KiB block of the region.
 */
#define SHARED_READS 32

static void test_shared_file(void)
{
	const uint64_t base = 48ull << 20;
	const unsigned int total = NPROC * SHARED_READS;
	unsigned char *b = xalloc(CHUNK), *seen = calloc(total, 1);
	int fd = open_ctl(), pfd[2], i, st, torn = 0, dup = 0, missing = 0;
	uint64_t got;

	for (i = 0; i < (int)total; i++) {
		fill(b, CHUNK, base + (uint64_t)i * CHUNK, 7);
		raw_write(b, CHUNK, base + (uint64_t)i * CHUNK);
	}
	/* Position the shared current offset at the start of the region. */
	rw_off(fd, BREADOFFSET, b, SECTOR, base - SECTOR);

	if (pipe(pfd))
		exit(2);
	for (i = 0; i < NPROC; i++) {
		if (fork() == 0) {
			int k;

			close(pfd[0]);
			for (k = 0; k < SHARED_READS; k++) {
				struct stamp s0;
				uint64_t start = UINT64_MAX;

				if (rw_cur(fd, BREAD, b, CHUNK) == 0) {
					memcpy(&s0, b, sizeof(s0));
					if (s0.magic == MAGIC &&
					    verify(b, CHUNK, s0.sector * SECTOR, 7) == 0)
						start = s0.sector * SECTOR;
				}
				if (write(pfd[1], &start, sizeof(start)) < 0)
					_exit(1);
			}
			_exit(0);
		}
	}
	close(pfd[1]);
	while (read(pfd[0], &got, sizeof(got)) == sizeof(got)) {
		if (got == UINT64_MAX || got < base ||
		    (got - base) % CHUNK || (got - base) / CHUNK >= total) {
			torn++;
			continue;
		}
		if (seen[(got - base) / CHUNK]++)
			dup++;
	}
	while (wait(&st) > 0)
		;
	for (i = 0; i < (int)total; i++)
		if (!seen[i])
			missing++;
	check(torn == 0 && dup == 0 && missing == 0,
	      "%d processes sharing one open file: %u reads got distinct whole blocks (torn %d, duplicate %d, missing %d)",
	      NPROC, total, torn, dup, missing);
	close(fd);
	free(seen);
	free(b);
}

int main(int argc, char **argv)
{
	FILE *f;
	int fd, bfd;

	if (argc != 3) {
		fprintf(stderr, "usage: %s <control device> <block device>\n",
			argv[0]);
		return 2;
	}
	ctl_path = argv[1];
	blk_path = argv[2];

	bfd = open(blk_path, O_RDONLY);
	if (bfd < 0 || ioctl(bfd, BLKGETSIZE64, &dev_size)) {
		perror(blk_path);
		return 2;
	}
	close(bfd);
	f = fopen("/sys/module/kmod/parameters/max_request", "r");
	if (f) {
		if (fscanf(f, "%u", &max_req) != 1)
			max_req = 1u << 20;
		fclose(f);
	}
	printf("# device %s, %llu bytes; max request %u bytes\n", blk_path,
	       (unsigned long long)dev_size, max_req);

	fd = open_ctl();
	test_basic(fd);
	test_current_offset(fd);
	test_boundaries(fd);
	test_invalid(fd);
	close(fd);
	test_concurrent_files();
	test_shared_file();

	printf("1..%d\n# passed %d, failed %d\n", n_pass + n_fail, n_pass,
	       n_fail);
	return n_fail ? 1 : 0;
}
