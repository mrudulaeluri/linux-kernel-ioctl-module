#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# Runs inside the test VM as root: loads the module against a scratch disk,
# runs the functional tests, unloads it, and checks the kernel log for KASAN,
# lockdep and other reports and kmemleak for leaks.
#
#   tests/run-tests.sh <scratch block device>
#
# Exit status 0 means every test passed and the kernel reported nothing.
set -u
DEV=${1:?usage: run-tests.sh <scratch block device>}
cd "$(dirname "$0")/.."

fail=0
mountpoint -q /sys/kernel/debug || mount -t debugfs none /sys/kernel/debug
KMEMLEAK=/sys/kernel/debug/kmemleak
[ -w "$KMEMLEAK" ] && echo clear > "$KMEMLEAK"

# The original module ignored its parameter and always opened /dev/sdb.
[ -e /dev/sdb ] || ln -s "$DEV" /dev/sdb

dmesg -C
echo "== insmod kmod.ko device=$DEV"
if ! insmod ./kmod.ko device="$DEV"; then
	echo "FAIL: insmod"
	exit 1
fi
for i in 1 2 3 4 5; do [ -c /dev/kmod ] && break; sleep 0.2; done

echo "== functional tests"
./tests/kmod_test /dev/kmod "$DEV" || fail=1

echo "== rmmod kmod"
if timeout 30 rmmod kmod; then
	echo "unload: ok"
else
	echo "FAIL: rmmod did not complete"
	fail=1
fi

leaks=unknown
if [ -w "$KMEMLEAK" ]; then
	# kmemleak needs a couple of scans before it reports an object.
	sleep 6; echo scan > "$KMEMLEAK"; sleep 6; echo scan > "$KMEMLEAK"
	cat "$KMEMLEAK" > /tmp/kmemleak.txt
	leaks=$(grep -c '^unreferenced object' /tmp/kmemleak.txt)
	if [ "$leaks" -gt 0 ]; then
		echo "== kmemleak report"
		cat /tmp/kmemleak.txt
		fail=1
	fi
fi
echo "kmemleak: $leaks unreferenced objects"

dmesg > /tmp/dmesg.txt
pattern='BUG:|WARNING:|KASAN|UBSAN|possible circular locking|possible recursive locking|inconsistent lock state|sleeping function called from invalid context|suspicious RCU usage|INFO: task .* blocked|Oops|general protection fault'
splats=$(grep -cE "$pattern" /tmp/dmesg.txt)
echo "kernel reports: $splats"
if [ "$splats" -gt 0 ]; then
	echo "== kernel log"
	cat /tmp/dmesg.txt
	fail=1
fi

[ "$fail" -eq 0 ] && echo "RESULT: PASS" || echo "RESULT: FAIL"
exit "$fail"
