# Block device access from user space through ioctl

A Linux kernel module that lets a user program read and write raw sectors
of a block device through `ioctl` calls on `/dev/kmod`. The module turns
each request into block I/O (`struct bio`) that goes through the kernel's
block layer, so the same code works for any block device: a USB stick, a
virtio disk or a SCSI disk.

Built for CSE 330 Operating Systems at Arizona State University.

## Why

User programs normally reach storage through a file system. Disk tools
(partitioners, formatters, imaging tools) need the raw blocks instead. This
module shows the kernel side of that: copying requests safely between user
and kernel space, building bios, waiting for them, and keeping per-caller
state correct when several processes use the device at once.

## Interface

`ioctl-defines.h` is shared by the module and user programs.

| Command        | Argument                   | Does                                                       |
|----------------|----------------------------|------------------------------------------------------------|
| `BREAD`        | `struct block_rw_ops`      | Read `size` bytes at this open file's current offset       |
| `BWRITE`       | `struct block_rw_ops`      | Write `size` bytes at this open file's current offset      |
| `BREADOFFSET`  | `struct block_rwoffset_ops`| Read `size` bytes at `offset`                              |
| `BWRITEOFFSET` | `struct block_rwoffset_ops`| Write `size` bytes at `offset`                             |

After a successful request the open file's current offset is the end of
that request, so `BREADOFFSET` followed by `BREAD` streams sequentially.

Rules (anything else fails with `EINVAL`): `size` is a non-zero multiple of
512 (or of the device's logical block size, if larger) and at most
`max_request`; `offset` is aligned the same way; the whole request lies
inside the device. Unknown commands return `ENOTTY`; bad user pointers
return `EFAULT`; I/O errors from the device are returned as they are.

Module parameters (read-only once loaded, under
`/sys/module/kmod/parameters/`):

| Parameter     | Default    | Meaning                                                     |
|---------------|------------|-------------------------------------------------------------|
| `device`      | `/dev/sdb` | Block device to use; opened exclusively at load, released at unload |
| `max_request` | `1048576`  | Largest request in bytes (multiple of 512, up to 64 MiB)    |

```sh
insmod kmod.ko device=/dev/vdb max_request=1048576
```

## Design

```mermaid
flowchart LR
    U["User program<br/>ioctl(fd, BWRITEOFFSET, &req)"] --> C["/dev/kmod<br/>kmod_ioctl()"]
    C --> L["Per-open-file state<br/>mutex + current offset"]
    L --> V["Validate size, alignment,<br/>device bounds"]
    V --> B["vmalloc buffer<br/>copy_from_user / copy_to_user"]
    B --> IO["bio_alloc + bio_add_page<br/>(up to 256 pages per bio)"]
    IO --> W["submit_bio_wait"]
    W --> D[("Block device<br/>opened once at load")]
```

- **Device lifetime.** `kmod-main.c` opens the device named by `device`
  with `bdev_file_open_by_path()` once, exclusively, when the module loads,
  and `fput()`s it at unload. If the device cannot be opened, the load
  fails.
- **Per-open-file state.** `open()` allocates a small struct holding the
  current offset and a mutex. A request takes the mutex, so requests on one
  open file (also when it is shared after `fork()`) are serialised and the
  offset is read, used and advanced as one step. Different open files run
  in parallel.
- **I/O path.** The data goes through a `vmalloc` buffer. Each bio carries
  as many pages of it as fit (`BIO_MAX_VECS`, 256 pages = 1 MiB with 4 KiB
  pages); the block layer splits bios further if the device needs it. Each
  bio is waited for with `submit_bio_wait()` and its status is returned.
  The buffer is freed on every path.

## Build, test and benchmark in a VM (one command)

Everything runs inside a [virtme-ng](https://github.com/arighi/virtme-ng)
VM against a 256 MiB scratch file attached as a raw virtio disk
(`/dev/vda` in the guest). Nothing touches a disk on the host.

```sh
tests/vm-test.sh          # build the debug kernel, boot it, run the tests
tests/vm-test.sh bench    # build a kernel without debugging, run the benchmark
```

Needs a Linux host (or WSL2/Docker with `/dev/kvm`) with the kernel build
tools, `qemu-system-x86_64` and `virtme-ng`. The first run downloads and
builds Linux 7.3.9 into `.kernel/` (`tests/build-kernel.sh`); later runs
reuse it. Set `KDIR=/path/to/a/built/tree` to use another kernel. To build
the module alone against the running kernel: `make`.

The test kernel has KASAN, lockdep (`PROVE_LOCKING`, `PROVE_RCU`),
`DEBUG_ATOMIC_SLEEP` and kmemleak. `tests/run-tests.sh` (run inside the VM)
loads the module, runs `tests/kmod_test`, unloads the module, then fails
the run on any kmemleak leak and on any KASAN, lockdep, RCU, atomic-sleep,
`BUG`, `WARNING` or hung-task report in the kernel log.

`tests/kmod_test` checks:

- round trips of 512 B, 4 KiB, 64 KiB and 1 MiB at explicit offsets, byte
  for byte, read back through the module and also directly from the disk
  with `O_DIRECT`;
- current-offset I/O: `BWRITE`/`BREAD` continue where the last request
  ended;
- boundaries: first sector, last sector, a request ending exactly at the
  end; requests crossing or past the end rejected; an offset above 4 GiB
  rejected on a smaller disk instead of wrapping;
- invalid input: sizes 0, 100, 513, `max_request`+512 and 2Ã—`max_request`,
  unaligned offsets, an unknown command (`ENOTTY`), bad pointers (`EFAULT`);
- concurrency: 8 processes with their own open files streaming through
  their own regions, and 8 processes sharing one open file, checking that
  every read got a distinct, whole, correctly placed block.

## Results

Measured on a laptop with an Intel Core Ultra 7 155H, inside Docker Desktop (WSL2, with KVM); the guest runs Linux 7.3.9 with 4 vCPUs and 2 GiB of RAM under QEMU 8.2.2 and virtme-ng 1.42; modules and tests built with GCC 13.3. Raw logs are in [`results/`](results).

### Tests

| Code                           | Checks passed | kmemleak objects after unload | Kernel reports | Command |
|--------------------------------|---------------|-------------------------------|----------------|---------|
| Original code (header and Makefile restored so it builds) | 35 of 56 | 4,228 | 1 `WARNING` (in `vmalloc`, from a size-0 request) | `git checkout 325d70c -- kmod-main.c kmod-ioctl.c ioctl-defines.h Makefile && tests/vm-test.sh` ([log](results/tests-original.log)) |
| Fixed (this version) | 56 of 56 | 0 | 0 | `tests/vm-test.sh` ([log](results/tests-fixed.log)) |

"Kernel reports" counts KASAN, lockdep, RCU, atomic-sleep, `BUG`,
`WARNING` and hung-task messages. After running the original code,
`git checkout HEAD -- .` restores this version.

### Throughput

`tests/vm-test.sh bench`: for each request size, `tests/kmod_bench`
writes then reads 16 MiB sequentially with `BWRITEOFFSET`/`BREADOFFSET`;
three runs, median shown, MB = 10^6 bytes. Kernel without debugging
options; scratch file on the host attached with `cache=none`.

| Request size | Write MB/s, one bio per 512 B sector | Write MB/s, multi-page bios | Read MB/s, one bio per sector | Read MB/s, multi-page bios |
|--------------|-----|-----|-----|-----|
| 512 B   | 0.6 | 0.6   | 1.0 | 1.0   |
| 4 KiB   | 0.6 | 7.9   | 1.0 | 7.5   |
| 64 KiB  | 0.6 | 113.3 | 1.1 | 113.6 |
| 1 MiB   | 0.6 | 768.9 | 1.0 | 877.0 |

With one bio per sector, every 512 bytes cost a full synchronous round
trip to the (virtual) disk, so throughput stayed at the per-sector rate
whatever the request size. With multi-page bios a request costs about one
round trip per bio, so throughput grows with request size. A 512-byte
request is one sector either way, so it does not change. These are numbers
for an image file under QEMU on one laptop, not for a physical disk; they
show the difference between the two designs, not what any real device
would reach. Logs: [one bio per sector](results/bench-one-bio-per-sector.log),
[multi-page bios](results/bench-multi-page-bios.log).

Before = commit daed3cb (all fixes, one 512-byte bio per sector,
the original design). After = commit e29975e. To reproduce the
"before" column: `git checkout daed3cb && tests/vm-test.sh bench`.

## Bugs found and fixed

The original code did not build (its `ioctl-defines.h` was missing); the
header was reconstructed from how the code used it, unchanged otherwise,
so that the original logic could be tested. Results of that baseline are
in the first row of the tests table.

| Bug | How it showed up | Fix |
|-----|------------------|-----|
| `ioctl-defines.h` missing; the Makefile only built from the module directory against the running kernel | Fresh clone did not build | Added the header; `KDIR` selects the kernel tree |
| The `device` parameter was ignored; every ioctl opened the hard-coded `/dev/sdb` and never released it | kmemleak: 4,226 leaked `struct file` objects after one test run | Open the device named by `device` once, exclusively, at load; release it at unload |
| The kernel buffer leaked when `copy_from_user` or `copy_to_user` failed | kmemleak: 2 leaked `vmalloc` buffers (the bad-pointer tests) | Single exit path that always frees it |
| Size 0 accepted | Tests 35, 36, 45 (got `ENOMEM`), plus a `WARNING` in `vmalloc` | Reject with `EINVAL` |
| Sizes not a multiple of 512, and sizes above any limit, accepted | Tests 37–44 | Reject with `EINVAL`; new `max_request` parameter (default 1 MiB) |
| Unaligned offsets accepted | Tests 46, 47 | Reject with `EINVAL` |
| Requests crossing or past the end of the device reported success | Tests 29–31, 33; kernel log "attempt to access beyond end of device" | Check against the device size, overflow-safe, with `EINVAL` |
| 32-bit offsets: nothing above 4 GiB could be addressed | Test 34 (the request struct could not hold the offset) | `__u64` offset |
| Unknown commands returned -1 (`EPERM`) | Test 48 | `ENOTTY` |
| One global current offset with no locking, shared by every caller | Test 55: all 8 processes read back wrong data; test 56: 253 of 256 reads by processes sharing a file were torn | Offset per open file, guarded by a per-file mutex |
| `bio_alloc`, `bio_add_page` and `submit_bio_wait` results ignored, so device I/O errors were reported as success | Compiler warnings and code review. Not exercised: the tests have no way to make the virtual disk fail | Check each one and return the error |
| `class_create`/`device_create` errors checked against `NULL` (they return error pointers); init could not fail | Code review. Not exercised: needs fault injection | `IS_ERR` checks, full unwind, load fails with the error |
| One 512-byte bio per sector, each waited for in turn | Benchmark: 0.6 MB/s writes at every request size | Multi-page bios (see Throughput) |
| Kernel coding style | `checkpatch.pl` | Clean: no errors or warnings (also with `--strict`) |

Running the original code on the KASAN and lockdep kernel produced no
KASAN, lockdep, RCU or atomic-sleep reports; the one kernel report was the
`vmalloc` `WARNING` above.

## Continuous integration

[`.github/workflows/ci.yml`](.github/workflows/ci.yml) runs two jobs on every push:

- **build** compiles the module against Linux 6.12.122 and 6.18.68 (LTS
  kernels; configured but unbuilt trees, so it checks compilation only)
  and fails on any compiler warning.
- **vm-test** builds the Linux 7.3.9 debug kernel (cached between runs),
  runs `checkpatch.pl`, boots the kernel with virtme-ng under KVM on the
  GitHub runner, runs the full test suite inside the VM and fails unless
  it ends with `RESULT: PASS`. The VM log is kept as a run artifact.

The benchmark is not run in CI: timings on shared runners are too noisy to
compare.

## Safety

- The module writes raw sectors and bypasses every file system. Run it only
  in a VM, against a scratch disk or image file that holds nothing you need.
  Never point `device` at a real disk.
- The device is opened exclusively, so it cannot be used while mounted or
  held by another exclusive user, but nothing stops you from naming the
  wrong device.
- `/dev/kmod` is created by udev with the default (root-only) permissions.

## Files

| File | What |
|------|------|
| `kmod-main.c` | Module load and unload, parameters, device open and release |
| `kmod-ioctl.c` | Character device, ioctl handling, validation, bio submission |
| `ioctl-defines.h` | ioctl numbers and request structs, shared with user space |
| `tests/kmod_test.c` | Functional and concurrency tests (TAP output) |
| `tests/kmod_bench.c` | Throughput for one request size |
| `tests/run-tests.sh`, `tests/run-bench.sh` | Run inside the VM |
| `tests/vm-test.sh`, `tests/build-kernel.sh` | Build the kernel and run everything in a VM |
