#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Extract and decrypt iBEC and the device tree from the iPad2,1 8.4.1 IPSW.

    extract.py IPSW OUT-DIRECTORY

The keys are the published firmware keys of this build, the same for every
iPad2,1: https://theapplewiki.com/wiki/Keys:Donner_12H321_(iPad2,1)
Decryption uses the openssl program.
"""
import hashlib
import struct
import subprocess
import sys
import zipfile
from pathlib import Path

PARTS = {
    # name: (IV, key, SHA-256 of the plaintext)
    "DeviceTree.k93ap.img3": (
        "5bffad9ad82108c5ae3d38150dc56aea",
        "12433a4c85ec86ac6e14884f01661e2c5de43adee0323d1e88d4edd8d1ae9fda",
        None),
    "iBEC.k93.RELEASE.dfu": (
        "83220a369c9525f3febb3edd331c65fb",
        "179027ef30b5008882d6dbd723ceb50c39cba40bb33ba620b71bcbc53ff2d424",
        "8c033bd9a90ab80329ae205152337052ca95d87266c2c75fce65fe980b440c4d"),
}


def encrypted_payload(image):
    """The DATA tag's ciphertext and the length of the plaintext in it."""
    if image[:4] != b"3gmI":
        sys.exit("not an img3 image")
    offset = 20
    while offset + 12 <= len(image):
        tag, total, length = struct.unpack_from("<4sII", image, offset)
        if tag == b"ATAD":
            return image[offset + 12:offset + total], length
        if total < 12:
            break
        offset += total
    sys.exit("the image has no DATA tag")


def main(argv):
    if len(argv) != 2:
        sys.stderr.write(__doc__)
        return 2
    out = Path(argv[1])
    with zipfile.ZipFile(argv[0]) as archive:
        for name, (iv, key, pin) in PARTS.items():
            members = [n for n in archive.namelist() if Path(n).name == name]
            if len(members) != 1:
                sys.exit("the IPSW does not hold exactly one %s: is it the iPad2,1 8.4.1 image?" % name)
            cipher, size = encrypted_payload(archive.read(members[0]))
            plain = subprocess.run(
                ["openssl", "enc", "-d", "-aes-256-cbc", "-nopad", "-K", key, "-iv", iv],
                input=cipher, stdout=subprocess.PIPE, check=True).stdout[:size]
            if pin and hashlib.sha256(plain).hexdigest() != pin:
                sys.exit("%s is not the expected 12H321 image" % name)
            if name.startswith("DeviceTree") and b"iPad2,1" not in plain:
                sys.exit("the device tree is not an iPad2,1's")
            (out / (name + ".dec")).write_bytes(plain)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
