#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# Runs inside the test VM as root. Loads the module on a scratch disk and
# measures throughput for 512 B, 4 KiB, 64 KiB and 1 MiB requests, three runs
# each, printing the median.
#
#   tests/run-bench.sh <scratch block device> [MiB per run, default 16]
set -eu
DEV=${1:?usage: run-bench.sh <scratch block device> [MiB]}
MIB=${2:-16}
cd "$(dirname "$0")/.."

insmod ./kmod.ko device="$DEV" 2>/dev/null || {
	[ -e /dev/sdb ] || ln -s "$DEV" /dev/sdb
	insmod ./kmod.ko
}
for i in 1 2 3 4 5; do [ -c /dev/kmod ] && break; sleep 0.2; done

median() { sort -n | sed -n 2p; }
printf '%-10s %12s %12s\n' size write_MBps read_MBps
for size in 512 4096 65536 1048576; do
	runs=$(for r in 1 2 3; do ./tests/kmod_bench /dev/kmod "$size" "$MIB"; done)
	w=$(echo "$runs" | sed 's/.*write_MBps=\([0-9.]*\).*/\1/' | median)
	rd=$(echo "$runs" | sed 's/.*read_MBps=\([0-9.]*\).*/\1/' | median)
	printf '%-10s %12s %12s\n' "$size" "$w" "$rd"
done
rmmod kmod
