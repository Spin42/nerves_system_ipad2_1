/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_STORAGE_RECOVERY_H
#define K93_STORAGE_RECOVERY_H
#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#include <stddef.h>
#endif
/* Pure recovery building block. Caller must classify blocks and supply them
 * newest first. No media access, ordering discovery, repair or publication. */
struct k93_recovery_map {
 uint32_t *tokens;
 uint32_t logical_pages,virtual_blocks,pages_per_block;
 uint64_t previous_generation;
 uint8_t started;
};
struct k93_recovery_block {uint64_t generation;uint32_t block;};
struct k93_recovery_page {uint32_t slot,lpn;};
/* Sort one class of blocks newest first. Duplicate IDs/generations are
 * ambiguous and rejected before modifying the array. */
int k93_recovery_order(struct k93_recovery_block *,size_t count,uint32_t blocks);
/* Clear an output map to the unmapped sentinel. */
int k93_recovery_init(struct k93_recovery_map *,uint32_t *tokens,
 uint32_t logical_pages,uint32_t blocks,uint32_t pages_per_block);
/* Apply one complete data-block reverse map. Requires a 0x1c footer and strict
 * descending block generations. Footer values >= logical_pages are invalid
 * entries, matching ApplePPNFTL 80c8f66c. Existing mappings win. */
int k93_recovery_data_footer(struct k93_recovery_map *,uint32_t block,
 uint64_t block_generation,const uint8_t *footer,size_t bytes,const uint8_t meta[16]);
/* For a missing footer, caller supplies validated data-page metadata in
 * ascending slot order. Erased/non-data slots are omitted. */
int k93_recovery_data_pages(struct k93_recovery_map *,uint32_t block,
 uint64_t block_generation,const struct k93_recovery_page *,size_t count);
#endif
