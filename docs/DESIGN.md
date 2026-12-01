# Design

How Nerves starts and runs on an iPad2,1, and where each piece lives in this
repository.

## The boot chain

The iPad's boot ROM and iBoot only start software signed by Apple, so Linux
is started from a running, jailbroken iOS:

1. **The launcher** (`ios/app`) is a home-screen app with one button. It runs
   the root helper.
2. **The helper** (`ios/helper`, setuid root) does what a boot loader would:
   it reads the firmware environment on the Nerves disk, decides which slot
   to start, and makes sure `/kernelcache` on the iOS System volume holds
   that slot's kernel. It then schedules a few real-time-clock wakes and runs
   kloader.
3. **kloader** puts iOS to sleep and, on wake, starts **iBEC**, Apple's
   second-stage loader from iOS 8.4.1, with signature checks removed and one
   change of behaviour: instead of iOS, it loads `/kernelcache`, `/ramdisk`
   and `/devicetree` from the System volume (`ios/bootchain`; see
   [Apple's files](#apples-files)).
4. `/kernelcache` is an img3 container whose payload is a Mach-O with one
   segment: **the bundle**, loaded at 0x80000000. The bundle starts with a
   small trampoline (`boot/loader`) that copies the initramfs to its place
   and jumps to the Linux kernel that follows it.
5. **The initramfs** (`initramfs/init`) takes the flash controller over from
   the state iBoot leaves it in, loads the flash driver, mounts the active
   slot's root filesystem and hands over to it.
6. **erlinit** starts the Erlang VM, as on any Nerves system.

A restart always goes through Apple's boot ROM, so it returns to iOS. The
kernel's restart handler triggers the hardware watchdog to get there.

### Why the helper chooses the slot

The usual place for slot logic is a boot loader such as U-Boot. Here the only
loader is iBEC, which knows nothing about firmware slots, and the first code
of ours that runs is already the kernel. Two designs were tried:

- a small loader kernel that reads the slots and starts the chosen kernel
  with `kexec`. It works on this hardware, but boots two kernels on every
  start and needs two copies of the flash driver;
- **the helper reads the Nerves disk from iOS** and gives iBEC the chosen
  slot's kernel directly. This is what is implemented: one kernel per start,
  and the iOS package contains no Linux at all.

The cost is that a firmware's kernel is copied to the iOS System volume on
the first start after it changes. iBEC reads that volume without replaying
its journal, so the helper syncs, waits 40 seconds and syncs again before it
trusts the new file; that start takes about a minute longer.

## The Nerves disk

Installing the package shrinks the iOS Data partition by 1 GiB and adds a
partition named `Nerves` to the partition table that iOS manages
(`ios/partition`). Inside that partition, in 512-byte blocks:

| Offset | Size | Contents |
|---|---|---|
| 0 | 1 block | MBR, never rewritten after installation |
| 1 MiB | 128 KiB | firmware environment, in U-Boot's format |
| 2 MiB | up to 32 MiB | boot image of slot A (no filesystem) |
| 34 MiB | up to 32 MiB | boot image of slot B |
| 66 MiB | 192 MiB | partition 1: root filesystem A (squashfs) |
| 258 MiB | 192 MiB | partition 2: root filesystem B |
| 450 MiB | 574 MiB | partition 3: application data (ext4, `/root`) |

`fwup_include/fwup-common.conf` defines the layout. Linux sees the disk as
`/dev/k93nerves` with partitions `k93nerves1` to `k93nerves3`; iOS sees it as
`/dev/disk0s1sN`.

### A slot's boot image

`boot/make-boot-image.py` builds `boot.img` when the system is built:

- a 512-byte header: `NIPB`, format version 1, payload length, SHA-256 of
  the payload;
- the payload: the bundle (trampoline, kernel, device tree, initramfs) as a
  Mach-O in Apple's `complzss` wrapper, with every byte stored as a literal.

The payload needs no further processing: the helper checks its hash and puts
it into an img3 container built from a template that
the prepare step derives from the IPSW's own kernel image.

### The firmware environment

The variables that carry the slot state:

| Variable | Meaning |
|---|---|
| `nerves_fw_active` | `a` or `b`: the slot to start |
| `<slot>.nerves_fw_validated` | `1` once that slot's firmware has declared itself good; `0` after an upgrade |
| `nerves_fw_booted` | `0` after an upgrade, `1` once the upgraded slot has been started |
| `<slot>.ipad2_boot_block` | where that slot's boot image starts on the disk |
| `nerves_serial_number` | the iPad's serial number, written by the helper |
| `ipad2_deadman` | optional: restart this many seconds after the kernel starts; killing its `sleep` process cancels it for that start |

Three programs read them and must agree: `fwup` (`fwup.conf`,
`fwup-ops.conf`), the helper on iOS (`ios/lib`), and the initramfs
(`fw_printenv`). `scripts/test` runs the first two against each other on a
disk image.

### Trial and revert

An upgrade writes the inactive slot, makes it active, and marks it
unvalidated. The rule the helper applies at each start (`ios/lib/slot.c`):

- the active slot is validated: start it;
- it is unvalidated and has not been started yet: record the start
  (`nerves_fw_booted=1`) and start it. This is its trial;
- it is unvalidated and was already started: make the other slot active
  again, if that one is validated, and start that.

Firmware validates itself with `Nerves.Runtime.validate_firmware/0`; the
example leaves that to `nerves_runtime`'s startup guard, which does it once
all applications have started. `Nerves.Runtime.revert/0` and
`Nerves.Runtime.FwupOps.status/0` work as on other systems.

## What is and is not specific to one iPad

Discovered on each iPad, never assumed:

- **Where the Nerves partition is.** The partition tool, the helper and the
  flash driver each find it by its name in the partition table. Its number
  and position differ between iPads: third on a stock table, later if other
  partitions were added.
- **The size of the disk.** The partition tool reads it from the device and
  finds the backup partition table through the headers. The planner is
  tested on tables for 16, 32 and 64 GB disks.
- **Other partitions.** Only Data, the second partition, is shrunk; every
  other entry is carried over unchanged.
- **The serial number**, and from it the host name.
- **The firmware's layout.** The helper learns where a slot's boot image is
  from the firmware environment, not from a constant.

Fixed by design:

- The Nerves partition is 1 GiB, and the layout inside it is the one in
  `fwup_include/fwup-common.conf`.
- The model and iOS build: iPad2,1 on 13G36. The iBEC patch, the device tree
  and the kernel's platform code are for this board.

Limits that are not by choice:

- **The flash driver supports one flash package**, the one whose PPN
  controllers report firmware `020076P` and 2 CAUs of 2048 blocks. Its
  geometry is built into the driver. Apple fitted flash from several
  manufacturers, so an iPad2,1 of the same capacity may still differ: one
  with firmware `010900P_R010000` and 2064 blocks per CAU has been reported.
  Such an iPad is refused before anything is changed (see
  [The flash check](#the-flash-check)).

## The flash check

Before the helper opens any disk, and before the partition tool reads or
writes the partition table (so before the package's installation shrinks
Data), both check that the flash is the one this system was built and
tested for. iOS describes its flash in the IORegistry entry of class
`IOFlashStorageDevice`; `ios/lib/flash_read.c` reads that entry's
properties, its `controllers` array included, as `key=value` lines, and
`ios/lib/flash_check.c` requires every line of `ios/lib/flash_profile.h` to
be there with exactly that value: a PPN device with 2 controllers, each with
firmware `020076P`, 2 CAUs of 2048 blocks of 256 MLC (128 SLC) pages of 8224
bytes, and the disk's chip enables, block and page geometry and metadata
size.

On any other flash the launcher says so and stops, the partition tool exits
with status 16 (the package's installation then leaves storage as it is),
and nothing on the iPad has been read or changed;
`nerves-ipad2-helper flash` prints what iOS reports and the first property
that differs. In Linux the flash driver checks the controllers' firmware
again before its first page read.
- **All iPads present the same USB network addresses**, because they come
  from the kernel command line in the firmware. Connect one at a time to a
  computer, or change `g_cdc.host_addr` and `g_cdc.dev_addr` in
  `dts/k93ap.dts` per device.
- Everything has been run on one iPad.

## The flash driver

`packages/k93-nand` holds the block driver for the iPad's PPN NAND through
Apple's own on-flash formats (VFL, the FTL's checkpoints and index, and the
LwVM partition map), so that iOS and Linux share one flash without
reformatting it. It came out of reverse engineering and has these properties
and limits:

- It attaches one LwVM partition per load, chosen by name.
- Every programmed page is read back and compared before a write is
  acknowledged.
- Sequential reads are about half as fast as iOS's; a durable 4 KiB write
  takes about 22 ms, against about 15 ms on iOS.
- It has survived repeated forced restarts during writes without losing
  acknowledged data. It has **not** been tested against a real power cut
  (the battery cannot easily be disconnected).
- It is not suitable for anything you cannot afford to lose.

The six modules in `packages/k93-nand/src/prepare` take the controller over
from iBoot once per power-on. Each checks the controller's state, makes one
bounded change and reports it; `k93-prepare` loads them in order and stops
at the first unexpected report. Nothing is retried.

One kernel option matters: with suspend support (`CONFIG_SUSPEND`) enabled,
the driver fails to initialise. The configuration leaves it off.

## The USB port

The kernel's built-in `g_cdc` gadget offers a network function and a serial
function on the dock connector's USB port. Two things about it are specific
to this hardware:

- iBoot leaves the port in its own state, so the initramfs disconnects and
  reconnects it once to make the host enumerate the Linux gadget.
- **Something must always read the serial function.** Hosts probe new USB
  serial ports; data left unread on the iPad stalls the gadget's receive
  path, and the network function stops receiving with it. The initramfs
  drains the port, and so does `rootfs_overlay/usr/sbin/ipad2-pre-run` once
  Nerves runs. The cause in the USB controller driver is not fixed.

The network function is configured with `VintageNetDirect` in the example,
so the iPad hands the computer an address.

## Other hardware notes

- **Watchdog.** The SoC's watchdog block has one free-running 24 MHz counter
  and a compare register. The counter is also the system clocksource, so the
  watchdog driver (`linux/0002-…`) never writes it and moves the compare
  value instead. Its timeout is limited to 170 seconds by the counter's
  period.
- **Entropy.** The SoC has no hardware random number generator driver.
  `rngd` runs before the Erlang VM so that loading the crypto NIF does not
  block.
- **Serial console.** The dock connector's UART carries kernel messages
  (115200 baud) at warning level and above.

## What has been checked on an iPad

On one iPad2,1 (16 GB, iOS 9.3.5), as of 2026-11-28, with the boot chain
described here:

- `scripts/install`: the launcher package over an earlier version, and the
  firmware written to the Nerves disk and read back;
- starts from the helper to an IEx prompt with USB networking, DHCP to the
  computer, SSH by address and by `nerves-XXXX.local`: about 35 seconds, or
  about 100 seconds on the first start after a kernel change;
- a firmware upload over SSH into the other slot, followed by the helper
  recording the trial, installing that slot's kernel and starting it, and
  the firmware validating itself;
- the helper reverting a trial that was used without validating (the state
  was set from iOS rather than produced by a crash);
- the serial number reaching Nerves, and `/dev/watchdog0` present.

Checked earlier on the same iPad with a previous boot chain and the same
kernel drivers: partition creation by the package with iOS continuing to
work, the watchdog restarting the iPad when the heartbeat stops, and
repeated forced restarts during writes without loss of acknowledged data.

Not checked: any other iPad, a real power cut during a write, long-term
wear, and everything listed as untested in the README.

## Apple's files

`scripts/prepare` (or `mix ipad2.prepare`) builds the iOS package on the
user's computer, from two inputs it fetches from their original sources and
checks against pinned hashes:

- **The iPad2,1 iOS 8.4.1 restore image**, from Apple's download server,
  checked against Apple's SHA-1. `ios/bootchain/derive.py` takes iBEC and
  the device tree out of it and decrypts them with the published firmware
  keys of that build, turns off iBEC's signature checks (the same eight
  bytes that iBoot32Patcher writes into this image), applies
  `patch-ibec-upgrade.py`, and builds the ramdisk, device tree and kernel
  container template that iBEC needs.
- **kloader**, from a fixed revision of Legacy-iOS-Kit, checked against its
  SHA-256. kloader carries no licence, so it is fetched rather than shipped.

Every input being pinned, the derived files are the same for everyone:
`ios/bootchain/expected.txt` lists their sizes and hashes, `derive.py`
refuses anything else, and the helper checks the installed files against the
same list before each start.

With `--from-cascadia DIR`, the patched iBEC, the device tree and the IPSW
come from a Project Cascadia checkout that ran `./cascadia k93 firmware`; the
result is checked against the same list and is identical.

The package also carries the launcher's three iOS programs. Building them
needs Apple's `ld64` linker (on Linux, cctools-port), so `ios/prebuilt`
holds them built; `scripts/build-ios-programs` rebuilds them reproducibly,
and `ios/prebuilt/SOURCES` records the digest of the sources they come from,
which `scripts/test` compares. `scripts/make-package.py` writes the `.deb`
without dpkg, with fixed timestamps, so the same inputs give the same
package.

## Provenance

Files derived from [Project Cascadia](https://github.com/rzxvx/Project-Cascadia)'s
`devices/a5` tree, GPL-2.0:

- `linux/0001-…patch`: the kernel's Apple A5 platform code and drivers
- `dts/k93ap.dts`: the device tree, with a different command line
- `boot/loader/`: the trampoline
- `ios/bootchain/patch-ibec-upgrade.py`, `ios/bootchain/img3pack.py`: the
  iBEC patch and the img3 packer

Written for this project: everything else, including the flash driver, the
watchdog driver, the initramfs, the iOS programs and the firmware layout.

No file in this repository contains Apple's code or kloader. The prepare
step derives Apple's files on the user's computer; see
[Apple's files](#apples-files).