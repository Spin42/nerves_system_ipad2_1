/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_BLOCK_ALLOC_H
#define K93_BLOCK_ALLOC_H

#include "k93_program.h"

/* Select from a clean K93 checkpoint with no pending runtime erases.
 * The caller verifies that the selected NAND block is physically erased.
 * Selection does not modify the checkpoint or reserve the destination. */
static inline int k93_select_free_except(const uint8_t *checkpoint, size_t bytes,
                                         uint32_t excluded, uint32_t *block)
{
    const size_t stride = K93_CHECKPOINT_RECORD_BYTES;
    const uint32_t blocks = 1952;
    uint32_t best_block = blocks, best_wear = 0xffffffffU;
    uint32_t i;

    if (!checkpoint || !block || bytes != 10 * stride)
        return -1;

    /* ApplePPNFTL 13G36, 0x80c88044. A strict unsigned comparison in
     * ascending block order preserves the first ID at equal wear. */
    for (i = 0; i < blocks; ++i) {
        const uint8_t *wear;
        uint32_t count;

        if (checkpoint[5 * stride + i] != 0xff)
            continue;
        if (checkpoint[8 * stride + 2 * i] || checkpoint[8 * stride + 2 * i + 1] ||
            checkpoint[9 * stride + 2 * i] || checkpoint[9 * stride + 2 * i + 1])
            return -1;
        wear = checkpoint + 7 * stride + 4 * i;
        count = (uint32_t)wear[0] | (uint32_t)wear[1] << 8 |
                (uint32_t)wear[2] << 16 | (uint32_t)wear[3] << 24;
        if (i != excluded && count < best_wear) {
            best_wear = count;
            best_block = i;
        }
    }
    if (best_block == blocks)
        return -1;
    *block = best_block;
    return 0;
}

static inline int k93_select_free_block(const uint8_t *checkpoint, size_t bytes,
                                        uint32_t *block)
{
    return k93_select_free_except(checkpoint, bytes, 1952, block);
}

#endif
