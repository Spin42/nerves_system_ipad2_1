// SPDX-License-Identifier: GPL-2.0-only
/* K93 little-endian on-media layout. No user-supplied addresses or writes. */
#ifndef K93_DIRTY_RECOVERY_H
#define K93_DIRTY_RECOVERY_H
#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#endif
#define DR_BLOCKS 1952
#define DR_PAGES 1985640
#define DR_WINDOWS 976
#define DR_RECORD 8208
struct dirty_image {
    u8 start[4], cp[10][DR_RECORD], heads[DR_BLOCKS][24];
    u32 recovered[DR_PAGES];
    u8 index[DR_WINDOWS][DR_RECORD], stream[2][1024][20];
};
struct dirty_counts {
    u16 data[DR_BLOCKS], index[DR_BLOCKS];
    u32 mapped, windows, stale;
};
int k93_dirty_unchanged(const struct dirty_image *im, struct dirty_counts *counts);
#endif
