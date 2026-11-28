/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_VFL_SEED_H
#define K93_VFL_SEED_H
#include "vfl_load.h"
struct k93_vfl_seed_result {uint32_t bank,block,sequence,reads;uint8_t valid;};
/* First-block offsets are supplied by the geometry backend (CAU zero skips
 * its boot blocks). Scan in block-major, bank-minor order; never wrap blocks.
 * Follow newer seed location tables using decreasing unsigned sequences.
 * Budget bounds both scan and relocation chains. Caller owns exclusive access
 * and disjoint seed/scratch buffers. Callback: 0 data, 1 erased, 2 retired
 * after verified completion, negative error. Retired blocks are skipped only
 * here; they must not masquerade as erased boundaries in snapshot search. */
int k93_vfl_find_seed(const struct k93_vfl_snapshot_geometry *,const uint32_t *first_blocks,
 uint32_t budget,k93_vfl_read_physical,void *,uint8_t seed[8192],uint8_t seed_meta[16],
 uint8_t scratch[8192],uint8_t scratch_meta[16],struct k93_vfl_seed_result *);
#endif
