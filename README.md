# nerves_system_ipad2

A Nerves system for one specific tablet: the **iPad 2 Wi-Fi, model iPad2,1
(K93AP), 16 GB, running jailbroken iOS 9.3.5 (13G36)**, with the PPN flash
package 020076P. Nothing here is meant for, or tested on, any other iPad.

Nerves starts from an icon on the iOS home screen. iOS stays installed; a
restart of Nerves returns to it.

## Status

Early. What exists today:

| Piece | State |
| --- | --- |
| iOS package (`scripts/build-ios-package`) | Builds. Not yet installed on a device. |
| Home-screen app and root helper | Same code path as a launcher that has started Linux unattended on this iPad many times; rebranded, not yet run in this form. |
| Partition tool (`nerves-partition`) | Run on the development iPad: it shrank Data by 1 GiB and added `Nerves` as a fourth partition beside an existing `Linux` one. iOS restarted cleanly, Data checked clean, and the other partitions were untouched. The package's install script, which calls the same tool, has not been run. |
| Kernel, flash driver, Nerves firmware, A/B slots | Not in this repository yet. See [docs/DESIGN.md](docs/DESIGN.md). |

Until the Nerves kernel exists, the package is built around whatever K93 boot
files `BOOT_ASSETS` points at.

## What installing the package does

1. Refuses anything that is not an iPad2,1 on build 13G36.
2. Installs `Nerves.app`, a setuid-root helper, `kloader`, a patched iBEC and
   the boot files (`/kernelcache`, `/ramdisk`, `/devicetree`).
3. Makes room for Nerves, once: checks the Data filesystem, shrinks it with
   Apple's own HFS resize request while mounted, and adds a third partition
   named `Nerves` (1 GiB by default) to the partition table iOS manages.
   A restart of iOS then publishes it as `/dev/disk0s1s3`.

Step 3 changes the layout of the iPad's storage. Only Data changes: its end
moves down and the new partition takes the released space. Any other
partitions are left exactly as they are. The step is refused, leaving storage
untouched, unless every check passes: the exact disk geometry, a consistent
partition table whose second entry is `Data`, a clean filesystem check, and
enough free space. To choose another size, write the number of
MiB (256 to 4096, a multiple of 16) to `/var/root/.nerves-partition-mib`
before installing. Back up the iPad first.

`nerves-partition status` and `nerves-partition plan` describe the disk and
the intended change without writing anything.

The package conflicts with `local.ipad2.buildroot`: both own `/kernelcache`,
the one path the boot loader reads.

## Building the package

Needs `clang`, `rsvg-convert`, Python 3 with Pillow, `dpkg-deb`, an
`arm-apple-darwin` `ld64` (cctools-port), `ldid`, the pinned `kloader`, and a
directory of boot files. Copy `local.conf.example` to `local.conf`, adjust
the paths, then:

```sh
scripts/test                 # host tests
scripts/build-ios-package    # build/ios/nerves-ipad2_<version>_iphoneos-arm.deb
```

Apple's iBEC and the kloader binary are inputs, not part of this repository.

## Licence and marks

The code is GPL-2.0-only; see `LICENSE`. The app icon is the unmodified
Nerves logo, used to say that the launcher starts a Nerves system. This is
not a project of, or endorsed by, the Nerves Project; the logo's terms are in
`ios/assets/LicenseRef-Nerves-Logo.txt`.

## Credits

The boot route (kloader into a patched iBEC that loads a kernel from the iOS
System partition) and the iPad 2 kernel support come from Project Cascadia.
kloader is by winocm.
