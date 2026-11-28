#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Build boot.img, a firmware slot's boot image, from the kernel, device tree
# and initramfs in the images directory. Called from post-createfs.sh with
# Buildroot's environment.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
gcc=$(ls "$HOST_DIR"/bin/*-linux-gnueabihf-gcc | head -n 1)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
python3 "$here/make-boot-image.py" header "$BINARIES_DIR/zImage" "$work/staging-generated.h"
# The iPad 2's framebuffer geometry, and a stack below the kernel.
"$gcc" -static -nostdlib -nostartfiles -O2 -fno-builtin -ffreestanding \
    -DBOARD_K93 -DFB_TEXT_W=1024 -DFB_TEXT_H=768 -DFB_TEXT_STRIDE=4096 -DBOOT_STACK_TOP=0x80007000 \
    -I"$work" -I"$here/loader" -Wl,--build-id=none -Wl,-T,"$here/loader/linux-boot.ld" \
    -o "$work/loader.elf" "$here/loader/linux_boot_start.S" "$here/loader/linux_boot.c"
"${gcc%gcc}objcopy" -O binary "$work/loader.elf" "$work/loader.bin"
python3 "$here/make-boot-image.py" image "$work/loader.bin" "$BINARIES_DIR/zImage" "$BINARIES_DIR/k93ap.dtb" \
    "$BINARIES_DIR/initramfs.gz" "$BINARIES_DIR/boot.img"
