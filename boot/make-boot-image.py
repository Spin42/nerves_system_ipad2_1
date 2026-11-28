#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build a firmware slot's boot image.

    make-boot-image.py header ZIMAGE OUT.h
    make-boot-image.py image LOADER.bin ZIMAGE DTB INITRAMFS OUT

The image is everything iBEC needs to start Linux, ready for the launcher
on iOS to put into an img3 container without further processing:

  header   512 bytes: "NIPB", format version, payload length, payload SHA-256
  payload  the bundle below as the single segment of a 32-bit ARM Mach-O at
           0x80000000, in Apple's "complzss" wrapper with every byte stored
           as a literal

  bundle   the loader trampoline, padding to 0x8000, the kernel with its
           device tree appended, padding to 4 KiB, the initramfs

The trampoline is compiled knowing where the device tree sits ("header"
writes that), finds the initramfs through a small header at 0x7F00 and
copies it to INITRD_PHYS; the device tree's linux,initrd-start and -end are
set to match.

Limits of iBEC iBoot-2261.30.37: the img3 is loaded at 0x84000000, at most
0x3f00000 bytes, and the Mach-O must end below that address.
"""
import hashlib
import struct
import sys
import zlib

LOAD = 0x80000000
KERNEL_OFF = 0x8000
HDR_OFF = 0x7F00
OVERLAY_MAGIC = 0x314C564F  # "OVL1"
INITRD_PHYS = 0x88000000
SEG_FILEOFF = 0x1000
COMP_DATA_OFF = 0x180
LOAD_MAX = 0x3F00000
MACHO_END_LIMIT = 0x84000000
IMAGE_HEADER = 512
FDT_BEGIN_NODE, FDT_END_NODE, FDT_PROP, FDT_NOP, FDT_END = 1, 2, 3, 4, 9


def fail(message):
    sys.exit("make-boot-image.py: " + message)


def set_initrd(dtb, start, end):
    magic, _, off_struct, off_strings = struct.unpack_from(">IIII", dtb, 0)
    if magic != 0xD00DFEED:
        fail("not a device tree blob")
    p, path, found = off_struct, [], {}
    while True:
        (token,) = struct.unpack_from(">I", dtb, p)
        p += 4
        if token == FDT_BEGIN_NODE:
            e = dtb.index(b"\0", p)
            path.append(dtb[p:e].decode())
            p = (e + 4) & ~3
        elif token == FDT_END_NODE:
            path.pop()
        elif token == FDT_PROP:
            length, nameoff = struct.unpack_from(">II", dtb, p)
            p += 8
            e = dtb.index(b"\0", off_strings + nameoff)
            name = dtb[off_strings + nameoff:e].decode()
            if path == ["", "chosen"] and name in ("linux,initrd-start", "linux,initrd-end"):
                if length != 4:
                    fail(name + " is not one cell")
                found[name] = p
            p = (p + length + 3) & ~3
        elif token == FDT_END:
            break
        elif token != FDT_NOP:
            fail("unexpected device tree token")
    if len(found) != 2:
        fail("the device tree has no /chosen linux,initrd-start and -end")
    struct.pack_into(">I", dtb, found["linux,initrd-start"], start)
    struct.pack_into(">I", dtb, found["linux,initrd-end"], end)


def bundle(loader, kernel, dtb, initrd):
    if len(loader) > HDR_OFF:
        fail("the loader reaches its own header")
    dtb = bytearray(dtb)
    set_initrd(dtb, INITRD_PHYS, INITRD_PHYS + len(initrd))
    out = bytearray(loader) + bytearray(KERNEL_OFF - len(loader)) + kernel + dtb
    out += bytearray(-len(out) % 4096)
    struct.pack_into("<IIII", out, HDR_OFF, OVERLAY_MAGIC, len(out), len(initrd), INITRD_PHYS)
    out += initrd
    if LOAD + ((len(out) + 0xFFF) & ~0xFFF) > MACHO_END_LIMIT:
        fail("the bundle would reach iBEC's load buffer")
    return bytes(out)


def macho(data):
    """One segment holding the bundle; the thread state enters at its start."""
    vmsize = (len(data) + 0xFFF) & ~0xFFF
    segment = struct.pack("<II16sIIIIIIII", 1, 56, b"__TEXT", LOAD, vmsize, SEG_FILEOFF, len(data), 7, 5, 0, 0)
    state = [0] * 17
    state[15] = LOAD
    state[16] = 0x1D3  # SVC mode, interrupts masked, ARM state
    thread = struct.pack("<IIII", 5, 16 + 4 * len(state), 1, len(state)) + struct.pack("<17I", *state)
    commands = segment + thread
    head = struct.pack("<IIIIIII", 0xFEEDFACE, 12, 9, 2, 2, len(commands), 1)
    return head + commands + bytes(SEG_FILEOFF - len(head) - len(commands)) + data


def complzss(plain):
    """LZSS as Apple's decoder reads it with every byte a literal."""
    body = bytearray()
    for r in range(0, len(plain), 8):
        body.append(0xFF)
        body += plain[r:r + 8]
    head = struct.pack(">4s4sIII", b"comp", b"lzss", zlib.adler32(plain) & 0xFFFFFFFF, len(plain), len(body))
    return head + bytes(COMP_DATA_OFF - len(head)) + bytes(body)


def main(argv):
    if len(argv) == 3 and argv[0] == "header":
        size = len(open(argv[1], "rb").read())
        open(argv[2], "w").write(
            "#ifndef STAGING_GENERATED_H\n#define STAGING_GENERATED_H\n"
            "#define DTB_PHYS %#xu\n#endif\n" % (LOAD + KERNEL_OFF + size))
        return 0
    if len(argv) != 6 or argv[0] != "image":
        sys.stderr.write(__doc__)
        return 2
    loader, kernel, dtb, initrd = (open(path, "rb").read() for path in argv[1:5])
    payload = complzss(macho(bundle(loader, kernel, dtb, initrd)))
    if len(payload) > LOAD_MAX:
        fail("%d bytes: more than iBEC loads" % len(payload))
    header = struct.pack("<4sII", b"NIPB", 1, len(payload)) + hashlib.sha256(payload).digest()
    with open(argv[5], "wb") as f:
        f.write(header + bytes(IMAGE_HEADER - len(header)) + payload)
    print("boot image: kernel %.1f MiB, initramfs %d KiB, %.1f MiB in all" % (
        len(kernel) / 1048576, len(initrd) >> 10, (IMAGE_HEADER + len(payload)) / 1048576))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
