#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# One command: build the module and tests against a kernel tree, boot that
# kernel in a virtme-ng VM with a fresh 256 MiB scratch disk, and run the
# tests (or the benchmark) inside it. Nothing touches a host disk.
#
#   tests/vm-test.sh          # tests, on a freshly built debug kernel
#   tests/vm-test.sh bench    # benchmark, on a kernel without debugging options
#
# KDIR selects an already built kernel tree; without it, tests/build-kernel.sh
# downloads and builds the kernel into .kernel/ first.
#
# Needs: virtme-ng (vng), qemu-system-x86_64, and ideally /dev/kvm.
set -eu
cd "$(dirname "$0")/.."
MODE=${1:-test}
if [ -z "${KDIR:-}" ]; then
	# Benchmarks run on a kernel without KASAN and lockdep, which would
	# otherwise dominate the timings.
	[ "$MODE" = bench ] && export KERNEL_DEBUG=0
	KDIR=$(tests/build-kernel.sh)
fi

make KDIR="$KDIR"
cc -O2 -Wall -Wextra -o tests/kmod_test tests/kmod_test.c
cc -O2 -Wall -Wextra -o tests/kmod_bench tests/kmod_bench.c

DISK=$(mktemp /tmp/kmod-disk.XXXXXX)
truncate -s 256M "$DISK"
trap 'rm -f "$DISK"' EXIT

if [ "$MODE" = bench ]; then
	CMD="tests/run-bench.sh /dev/vda"
else
	CMD="tests/run-tests.sh /dev/vda"
fi
# A raw virtio disk (/dev/vda in the guest), bypassing the host page cache.
vng --run "$KDIR" --user root --memory 2G --cpus 4 --rwdir "$PWD" \
	--qemu-opts="-drive file=$DISK,format=raw,if=virtio,cache=none" \
	--exec "cd $PWD && $CMD"
