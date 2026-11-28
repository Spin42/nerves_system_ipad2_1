/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_RESERVE_GATE_H
#define K93_RESERVE_GATE_H
#include "vfl_map.h"
/* Separate survey fence. Never grants ordinary dump or write access.
 * Caller must supply a fragment from its newly selected/validated VFL snapshot
 * and hold exclusive controller serialization throughout the survey. */
struct k93_reserve_gate {
 uint32_t bank,first,next;
 uint8_t armed,failed;
};
int k93_reserve_arm(struct k93_reserve_gate *,const struct k93_vfl_map *,
 uint32_t bank,uint32_t centre,const uint8_t fragment[8192],const uint8_t meta[16]);
/* Consume each MLC request before I/O. No retries, rewinds or mode switching.
 * Caller must latch any physical read failure with k93_reserve_stop. */
int k93_reserve_take(struct k93_reserve_gate *,uint32_t bank,uint32_t block,
 uint32_t page,uint32_t slc);
void k93_reserve_stop(struct k93_reserve_gate *);
#endif
