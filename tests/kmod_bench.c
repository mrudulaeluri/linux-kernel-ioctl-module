// SPDX-License-Identifier: GPL-2.0
/*
 * Throughput of the kmod block-access module for one request size.
 *
 * Usage: kmod_bench <control device> <request bytes> <total MiB>
 *
 * Writes <total MiB> with BWRITEOFFSET requests of <request bytes>, starting
 * at offset 0 and moving sequentially, then reads the same range back with
 * BREADOFFSET. Prints one line:
 *   size=<bytes> total=<bytes> write_MBps=<x> read_MBps=<y>
 * where MB is 10^6 bytes. Overwrites the start of the device.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "../ioctl-defines.h"

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static double run(int fd, unsigned long cmd, char *buf, unsigned int size,
		  uint64_t total)
{
	struct block_rwoffset_ops op = { .data = buf, .size = size };
	uint64_t off;
	double t0 = now();

	for (off = 0; off < total; off += size) {
		op.offset = off;
		if (ioctl(fd, cmd, &op)) {
			fprintf(stderr, "ioctl at %llu: %s\n",
				(unsigned long long)off, strerror(errno));
			exit(1);
		}
	}
	return total / (now() - t0) / 1e6;
}

int main(int argc, char **argv)
{
	unsigned int size;
	uint64_t total;
	char *buf;
	double w, r;
	int fd;

	if (argc != 4) {
		fprintf(stderr, "usage: %s <control device> <request bytes> <total MiB>\n",
			argv[0]);
		return 2;
	}
	size = strtoul(argv[2], NULL, 0);
	total = strtoull(argv[3], NULL, 0) << 20;
	fd = open(argv[1], O_RDWR);
	if (fd < 0 || !size || total % size) {
		fprintf(stderr, "bad arguments or cannot open %s\n", argv[1]);
		return 2;
	}
	buf = malloc(size);
	memset(buf, 0xa5, size);
	w = run(fd, BWRITEOFFSET, buf, size, total);
	r = run(fd, BREADOFFSET, buf, size, total);
	printf("size=%u total=%llu write_MBps=%.1f read_MBps=%.1f\n", size,
	       (unsigned long long)total, w, r);
	free(buf);
	close(fd);
	return 0;
}
