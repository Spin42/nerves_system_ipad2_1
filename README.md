# nerves_system_ipad2

A [Nerves](https://nerves-project.org) system for the first-generation Wi-Fi
iPad 2. Nerves runs from the iPad's internal flash, next to iOS, and is
started from an icon on the iOS home screen.

**This is experimental.** It writes to the iPad's flash with a driver that
was reverse engineered, on a partition taken from the iOS Data volume. Use an
iPad you can afford to restore, and back it up first.

## Supported device

Exactly one configuration, checked by every tool before it does anything:

| | |
|---|---|
| Model | iPad2,1 (K93AP), Wi-Fi only, 16 GB |
| iOS | 9.3.5 (13G36), jailbroken, with OpenSSH |
| Computer | Linux, with a USB cable to the iPad |

Other iPad 2 variants (iPad2,2, iPad2,3, iPad2,4) are not supported.

Nothing is tied to one particular iPad: the tools find the Nerves partition
by name, wherever it is, and take the disk's size from the device. Two
limits remain. The flash driver knows one flash package (Apple's PPN
controller firmware `020076P`, as found in the 16 GB model that was tested)
and refuses any other; and all of this has run on a single iPad so far.
[docs/DESIGN.md](docs/DESIGN.md#what-is-and-is-not-specific-to-one-ipad) has
the list.

## How it works

```
 iOS home screen        Nerves icon
        │
        ▼
 helper (root, on iOS)  reads the Nerves disk: which firmware slot is
        │               active, whether to revert it; puts that slot's
        │               kernel where iBEC loads it
        ▼
 kloader → iBEC         Apple's second-stage loader, patched to boot
        │               that kernel instead of iOS
        ▼
 Linux + initramfs      takes over the flash controller, attaches the
        │               Nerves disk, mounts the slot's root filesystem
        ▼
 Nerves                 your application
```

There is no boot loader on the device other than Apple's: **every restart
returns to iOS**, and Nerves is started again from the icon (or over SSH to
iOS). The kernel is part of the firmware, so a firmware update or revert
changes the kernel too. [docs/DESIGN.md](docs/DESIGN.md) has the details.

## What you need

On the computer:

- Elixir and the usual [Nerves prerequisites](https://hexdocs.pm/nerves/installation.html),
  including `fwup`
- `clang`, `python3` with Pillow, `openssl`, `dpkg-deb`, `rsvg-convert`
- an `ld64` for `arm-apple-darwin` ([cctools-port](https://github.com/tpoechtrager/cctools-port))
  and [`ldid`](https://github.com/ProcursusTeam/ldid), to link and sign the
  three small iOS programs

Three downloads that this repository may not contain:

| File | Why | Where |
|---|---|---|
| `iPad2,1_8.4.1_12H321_Restore.ipsw` | Apple's loader iBEC and device tree come out of it | Apple, for example through [ipsw.me](https://ipsw.me) |
| [iBoot32Patcher](https://github.com/iH8sn0w/iBoot32Patcher) | removes iBEC's signature checks | build it from source |
| `kloader` | starts iBEC from iOS | `resources/kloader` in [Legacy-iOS-Kit](https://github.com/LukeZGD/Legacy-iOS-Kit); the build pins its SHA-256 |

The package you build contains Apple's code and kloader. **Do not
redistribute it**; everyone builds their own.

## Build

```sh
# 1. The Nerves system and a firmware (the first build compiles a kernel
#    and takes a while)
cd example
mix deps.get
MIX_TARGET=ipad2 mix firmware
cd ..

# 2. Tell the scripts where the downloads and tools are
cp local.conf.example local.conf
$EDITOR local.conf

# 3. Apple's boot files, from your IPSW (once)
scripts/build-bootchain

# 4. The iOS package
scripts/build-ios-package
```

The example firmware accepts the SSH keys in `~/.ssh/id_*.pub`.

## Install

With the iPad on your network and its address known:

```sh
scripts/install root@IPAD-ADDRESS
```

The first run installs the launcher package, which shrinks the iOS Data
partition by 1 GiB and adds a partition named `Nerves`. iOS only shows a new
partition after a restart, so the script asks you to **restart the iPad and
run the same command again**. The second run writes the firmware and checks
it by reading it back.

The Data volume is checked before it is shrunk, and needs at least 1.5 GiB
free. Partitions other than Data are left as they are. `IPAD_SSH` replaces the `ssh` command if you need options
(`IPAD_SSH="ssh -i ~/.ssh/ipad" scripts/install root@…`).

## Use

1. Connect the iPad to the computer by USB.
2. Tap **Nerves**. The screen goes dark, and about half a minute later the
   IEx prompt appears on the iPad's screen. When the firmware brings a new
   kernel, its first start takes about a minute longer, while the helper
   installs that kernel.
3. The iPad is a USB network device. It gives the computer an address, as
   other Nerves USB gadget targets do, and answers as `nerves-XXXX.local`,
   where `XXXX` are the last four characters of its serial number:

   ```sh
   ssh nerves-XXXX.local
   ```

To update the firmware, build it and upload it as usual:

```sh
cd example
MIX_TARGET=ipad2 mix firmware
mix upload nerves-XXXX.local
```

The upload ends with a restart, which lands in iOS; tap **Nerves** again.
The new firmware gets one trial start. If it does not validate itself (the
example does so once all its applications have started), the next start goes
back to the previous firmware.

Without the screen, start Nerves from the computer:

```sh
ssh root@IPAD-ADDRESS /usr/libexec/nerves-ipad2-helper boot
```

`… helper check` reports what a start would do without doing it.

## When something goes wrong

- **Nerves does not come up.** If the kernel started but could not reach the
  root filesystem, the iPad's screen says why, a root shell is available on
  the USB serial port (`/dev/ttyACM0` on the computer), and the iPad returns
  to iOS by itself after ten minutes.
- **The iPad stays dark.** Hold Home and Power until the Apple logo appears;
  it starts iOS.
- **Start over.** `scripts/install --force-firmware root@IPAD-ADDRESS`
  rewrites the firmware and erases Nerves' application data.
- **A watchdog** restarts the iPad into iOS if the Erlang VM stops
  responding for a minute.

Removing the package (`dpkg -r local.nerves.ipad2`) removes the launcher. It
does **not** give the 1 GiB back to iOS: there is no tool here to remove the
partition and grow Data again. Restoring the iPad with iTunes does.

## What works

| | |
|---|---|
| Internal flash, read and write | yes; see the limits in [docs/DESIGN.md](docs/DESIGN.md#the-flash-driver) |
| A/B firmware slots with their own kernel, trial start, revert | yes |
| USB networking and SSH, `mix upload` | yes |
| Screen console (IEx on the display) | yes |
| Hardware watchdog (`/dev/watchdog0`, used by `nerves_heart`) | yes |
| Serial number | the iPad's own, provided by the launcher |
| Wi-Fi | not yet: the driver is built, but the chip needs Apple's firmware, which is not included |
| Bluetooth, audio, touch, GPU, cameras | untested under Nerves |
| Starting without iOS | no |

## Tests

`scripts/test` runs on the computer: the partition planner, the firmware
environment editor, slot selection, the kernel container, the whole
install–upgrade–revert sequence on a disk image made by `fwup`, and, when ARM
emulation is available, the initramfs's own scripts with the hardware mocked.

## Repository layout

| | |
|---|---|
| `nerves_defconfig`, `linux/`, `dts/` | Buildroot configuration, kernel patches and configuration, device tree |
| `packages/k93-nand/` | the flash driver and the steps that take the controller over from iBoot |
| `initramfs/` | the init script that leads to the root filesystem |
| `boot/` | builds a slot's boot image; the trampoline iBEC jumps to |
| `fwup.conf`, `fwup-ops.conf`, `fwup_include/` | disk layout, firmware tasks, runtime operations |
| `rootfs_overlay/` | erlinit configuration and the pre-run script |
| `ios/` | the launcher app, its root helper, the partition tool |
| `scripts/` | `build-bootchain`, `build-ios-package`, `install`, `test` |
| `example/` | a firmware project that uses this system |

## Licence and credits

GPL-2.0-only; see [LICENSE](LICENSE). The Nerves logo is used under the
Nerves project's trademark guidelines
([ios/assets/LicenseRef-Nerves-Logo.txt](ios/assets/LicenseRef-Nerves-Logo.txt));
this project is not affiliated with or endorsed by the Nerves project or by
Apple.

This work stands on:

- [Project Cascadia](https://github.com/Project-Cascadia), whose Linux port
  to Apple's A5 provides the kernel platform code, the device tree, the
  loader trampoline and the iBEC patch used here
  ([docs/DESIGN.md](docs/DESIGN.md#provenance) lists the files)
- kloader by winocm, and iBoot32Patcher by iH8sn0w
- the Nerves project
