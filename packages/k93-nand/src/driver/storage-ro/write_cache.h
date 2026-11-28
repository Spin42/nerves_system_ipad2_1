/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_WRITE_CACHE_H
#define K93_WRITE_CACHE_H
#ifndef __KERNEL__
#include <stdbool.h>
#endif

#define K93_CACHE_PAGES 128
#define K93_ALL_SECTORS 0xffffu
struct k93_cached_page {
    u32 relative;
    u8 data[8192];
    u32 valid_sectors;
    bool unchanged;
};

#endif
