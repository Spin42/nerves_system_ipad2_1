# Design

## Boot chain

```
iOS 9.3.5 -> Nerves.app -> setuid helper -> kloader -> patched iBEC
          -> kernel + initramfs from the iOS System partition (stage 1)
          -> Nerves kernel and root filesystem from the Nerves partition
```

The helper verifies the model, the build and the SHA-256 of every boot file,
schedules real-time-clock wakes and runs kloader. kloader takes over on the
first wake after it puts the system to sleep, so nobody has to press Home.

iBEC loads one fixed path, `/kernelcache`, from the iOS System partition.
Linux cannot write that partition. The stage-1 kernel is therefore fixed by
the installed package, and everything a firmware update may replace has to
live on the Nerves partition.

## Storage

Flash is shared with iOS through Apple's translation layer. Nerves gets its
own LwVM partition, `Nerves`, carved from the end of Data by the package
installer. A Linux driver for this flash package (K93 PPN, developed in the
`ipad2` research project) exposes that partition as a block device.

Planned layout inside the 1 GiB partition, written by `fwup`:

| Area | Size | Content |
| --- | --- | --- |
| Boot state | 1 MiB | Active slot and validation flag (U-Boot environment format, for Nerves tooling) |
| boot-a, boot-b | 32 MiB each | Kernel, device tree, initramfs |
| rootfs-a, rootfs-b | 192 MiB each | Read-only squashfs |
| Application data | remainder, about 570 MiB | Writable filesystem |

A read-only root suits this flash: the driver's slow paths are all on writes.

## A/B slots that include the kernel

Requirement: a firmware update replaces the kernel as well as the root
filesystem, with rollback.

Plan: the stage-1 kernel acts as the boot loader. Its initramfs reads the boot
state, loads the active slot's kernel from `boot-a` or `boot-b` and starts it
with kexec. A slot that never marks itself valid is abandoned on the next
start.

Unknowns, in the order they will be tested:

1. Whether kexec works on this SoC at all (interrupt controller, second CPU,
   USB). First test: kexec the same kernel into a RAM system with the flash
   driver not loaded.
2. Handing the flash controller from the stage-1 kernel to the slot kernel.
   Today's driver takes it from the state iBEC leaves, through a preparation
   that is deliberately not repeatable.

Fallback if kexec is not workable: every start passes through iOS, and the
helper runs as root there. A firmware update stages the new kernel in a raw
area of the Nerves partition; on the next launch the helper verifies it,
installs it as `/kernelcache`, syncs twice 40 s apart (iBEC does not replay
the HFS+ journal), then boots.

## Phases

| Phase | Content | State |
| --- | --- | --- |
| 1 | iOS package: app, helper, partition tool, build script | Builds; device run pending |
| 2 | Kernel build owned by this repository; flash driver as a module in the initramfs; partition tables on the block device; select the partition by name | Not started |
| 3 | kexec feasibility, then slot selection and revert | Not started |
| 4 | `nerves_system_ipad2` proper: `mix.exs`, `nerves_defconfig`, `fwup.conf`, `erlinit`, VintageNet over USB and Wi-Fi | Not started |
| 5 | First install path: `fwup` over SSH from the RAM fallback system | Not started |

## Known limits carried over from the flash driver

- No physical power cut has been tested; only resets with the flash powered.
- Block rollover and collection stall writes for one to four seconds.
- Reads run at about half of iOS's speed.
- iOS occasionally needs two start attempts and has once needed a forced
  restart.

## Other partitions on the disk

The planner shrinks the second partition, Data, and appends one entry for the
released range. It does not care what else is on the disk. Two layouts have
had their resulting LwVM header run through Apple's own LwVM validator in
emulation: `System, Data` gaining a third partition, and `System, Data, Linux`
gaining `Nerves` as a fourth. In both, only the partition count, the checksum,
Data's end, the new entry and the ownership of the moved 16 MiB chunks change.
Apple's validator does not examine chunk ownership; the flash driver's own
parser does.
The second of these has also been applied to a device: the header iOS wrote
was byte-identical to the validated one apart from the generated partition
GUID.
