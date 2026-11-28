#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Derive the Apple-side files of the iOS package.

    derive.py IPSW KLOADER OUT [CASCADIA_IBEC CASCADIA_DEVICETREE]

From the iPad2,1 iOS 8.4.1 restore image and kloader, writes under OUT the
files listed in expected.txt, at their install paths, and checks each one
against that list:

  iBEC.upgrade          Apple's iBEC, decrypted with the published key of
                        this build, its signature checks turned off and
                        changed to start /kernelcache from the System volume
  devicetree, ramdisk   what iBEC insists on loading besides the kernel
  kernelcache.template  an empty container of the IPSW's kernel image type;
                        the helper puts a firmware slot's kernel into it
  kloader               copied as it is

CASCADIA_IBEC and CASCADIA_DEVICETREE are Project Cascadia's
build/k93/bootchain-v2/iBEC.sigpatched and
build/k93/firmware-12H321/DeviceTree.k93ap.img3.dec: given, they replace
the decryption and the signature patch here.

Decryption uses the openssl program.
"""
import hashlib
import importlib.util
import struct
import subprocess
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from img3pack import pack_plain, parse_tags  # noqa: E402

# The published firmware keys of iOS 8.4.1 (12H321) for the iPad2,1:
# https://theapplewiki.com/wiki/Keys:Donner_12H321_(iPad2,1)
KEYS = {
    "iBEC.k93.RELEASE.dfu": ("83220a369c9525f3febb3edd331c65fb",
                             "179027ef30b5008882d6dbd723ceb50c39cba40bb33ba620b71bcbc53ff2d424"),
    "DeviceTree.k93ap.img3": ("5bffad9ad82108c5ae3d38150dc56aea",
                              "12433a4c85ec86ac6e14884f01661e2c5de43adee0323d1e88d4edd8d1ae9fda"),
}
IBEC_PLAIN_SHA256 = "8c033bd9a90ab80329ae205152337052ca95d87266c2c75fce65fe980b440c4d"
# Turning off iBEC's signature checks: two calls replaced by instructions
# that report success. The same eight bytes that iBoot32Patcher writes into
# this exact image.
SIGNATURE_PATCH = ((0x19EDE, "00201860"), (0x1AA02, "01200120"))
IBEC_SIGPATCHED_SHA256 = "00673701c9ad2f57b14c34554583a669d286695cd823d90f85de94828ce50502"
DIRECTORY = "usr/local/nerves-ipad2"


def fail(message):
    sys.exit("derive.py: " + message)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def member(archive, name):
    names = [n for n in archive.namelist() if Path(n).name == name]
    if len(names) != 1:
        fail("the IPSW does not hold exactly one %s: is it the iPad2,1 8.4.1 image?" % name)
    return archive.read(names[0])


def image_of_type(archive, kind, names):
    for name in names:
        data = archive.read(name)
        if data[:4] == b"3gmI" and data[16:20][::-1] == kind:
            return data
    fail("the IPSW has no %s image" % kind.decode())


def decrypt(image, name):
    if image[:4] != b"3gmI":
        fail(name + " is not an img3 image")
    offset = 20
    while offset + 12 <= len(image):
        tag, total, length = struct.unpack_from("<4sII", image, offset)
        if tag == b"ATAD":
            iv, key = KEYS[name]
            return subprocess.run(["openssl", "enc", "-d", "-aes-256-cbc", "-nopad", "-K", key, "-iv", iv],
                                  input=image[offset + 12:offset + total], stdout=subprocess.PIPE,
                                  check=True).stdout[:length]
        if total < 12:
            break
        offset += total
    fail(name + " has no DATA tag")


def upgrade_patch(sigpatched):
    spec = importlib.util.spec_from_file_location("patch_ibec_upgrade", HERE / "patch-ibec-upgrade.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    image = bytearray(sigpatched)
    module.patch(image)
    return bytes(image)


def main(argv):
    if len(argv) not in (3, 5):
        sys.stderr.write(__doc__)
        return 2
    ipsw, kloader, out = Path(argv[0]), Path(argv[1]), Path(argv[2])
    with zipfile.ZipFile(ipsw) as archive:
        names = archive.namelist()
        if len(argv) == 5:
            sigpatched = Path(argv[3]).read_bytes()
            devicetree = Path(argv[4]).read_bytes()
        else:
            plain = decrypt(member(archive, "iBEC.k93.RELEASE.dfu"), "iBEC.k93.RELEASE.dfu")
            if sha256(plain) != IBEC_PLAIN_SHA256:
                fail("iBEC is not the expected 12H321 image")
            image = bytearray(plain)
            for offset, new in SIGNATURE_PATCH:
                image[offset:offset + 4] = bytes.fromhex(new)
            sigpatched = bytes(image)
            devicetree = decrypt(member(archive, "DeviceTree.k93ap.img3"), "DeviceTree.k93ap.img3")
        if sha256(sigpatched) != IBEC_SIGPATCHED_SHA256:
            fail("the signature-patched iBEC is not the expected image")
        kernel = image_of_type(archive, b"krnl", ["kernelcache.release.k93"])
        ramdisk = image_of_type(archive, b"rdsk", [i.filename for i in archive.infolist()
                                                   if i.filename.endswith(".dmg") and i.file_size < 100 << 20])
        tree = image_of_type(archive, b"dtre", [n for n in names if n.endswith("DeviceTree.k93ap.img3")])
    files = {
        "/ramdisk": pack_plain(ramdisk, bytes(4096)),
        "/devicetree": pack_plain(tree, devicetree),
        "/%s/kloader" % DIRECTORY: kloader.read_bytes(),
        "/%s/iBEC.upgrade" % DIRECTORY: upgrade_patch(sigpatched),
        "/%s/kernelcache.template" % DIRECTORY: pack_plain(kernel, b""),
    }
    expected = {}
    for line in (HERE / "expected.txt").read_text().splitlines():
        if line and not line.startswith("#"):
            path, size, digest = line.split()
            expected[path] = (int(size), digest)
    if set(expected) != set(files):
        fail("expected.txt does not list the files derived here")
    for path, data in files.items():
        if path.endswith(".template") or path in ("/ramdisk", "/devicetree"):
            if any(tag == b"GABK" for _, tag, _, _ in parse_tags(data)):
                fail(path + " still carries a key bag")
        if (len(data), sha256(data)) != expected[path]:
            fail("%s is not the expected file: the IPSW, kloader or the Cascadia files differ" % path)
        target = out / path.lstrip("/")
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
    print("Apple files derived and checked: %s" % ", ".join(sorted(Path(p).name for p in files)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
