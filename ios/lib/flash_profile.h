/* SPDX-License-Identifier: GPL-2.0-only */
/* The flash this system supports, as iOS 9.3.5 reports it in its
 * IOFlashStorageDevice entry on the tested iPad2,1 (ios/lib/flash_check.h):
 * a PPN device with 2 controllers, each running firmware 020076P and
 * reporting 2 CAUs of 2048 blocks of 256 MLC (128 SLC) pages of 8224 bytes;
 * 2 chip enables (ce-bitmap 0x101) on 2 buses, 4096 blocks of 256 pages of
 * 8192 + 32 bytes, 16 metadata bytes per page. The flash driver and the layout
 * on the flash are built for exactly this; on anything else the launcher
 * stops before it touches a disk. iPad2,1 units with other packages exist,
 * for instance firmware 010900P_R010000 with 2064 blocks per CAU. */
#ifndef NERVES_FLASH_PROFILE_H
#define NERVES_FLASH_PROFILE_H

#define FLASH_CONTROLLER_PROFILE(n)                     \
    "controllers[" #n "].firmware-version=020076P\n"     \
    "controllers[" #n "].caus=2\n"                       \
    "controllers[" #n "].blocks-per-cau=2048\n"          \
    "controllers[" #n "].page-size=8224\n"               \
    "controllers[" #n "].pages-per-block-mlc=256\n"      \
    "controllers[" #n "].pages-per-block-slc=128\n"

#define FLASH_PROFILE                     \
    "ppn-device=true\n"                   \
    "ppn-ftl-ver=1\n"                     \
    "#databus=2\n"                        \
    "#ce=2\n"                             \
    "ce-bitmap=257\n"                     \
    "#ce-blocks=4096\n"                   \
    "#block-pages=256\n"                  \
    "#page-bytes=8192\n"                  \
    "#spare-bytes=32\n"                   \
    "logical-page-size=8192\n"            \
    "meta-per-logical-page=16\n"          \
    "valid-meta-per-logical-page=16\n"    \
    "banks-per-ce=2\n"                    \
    "bbt-format=10\n"                     \
    "controllers.count=2\n"               \
    FLASH_CONTROLLER_PROFILE(0)           \
    FLASH_CONTROLLER_PROFILE(1)
#endif
