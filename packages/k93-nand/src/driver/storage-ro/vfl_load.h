/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_VFL_LOAD_H
#define K93_VFL_LOAD_H
#include "vfl_snapshot.h"
#include "vfl_map.h"
/* Read one physical SLC page. Only zero means complete, verified data.
 * All other results abort discovery; this layer never retries hardware. */
typedef int (*k93_vfl_read_physical)(void *,uint32_t,uint32_t,uint32_t,uint8_t *,uint8_t *);
/* Snapshot must have been selected by discovery. Snapshot and scratch must
 * not overlap. No map becomes usable until every fragment is validated.
 * Currently uses replica zero only; recovery of another replica is separate. */
int k93_vfl_load_map(const uint8_t snapshot[8192],const uint8_t metadata[16],
 const struct k93_vfl_snapshot_geometry *,uint32_t mlc_pages,
 k93_vfl_read_physical,void *,uint8_t scratch[8192],uint8_t scratch_meta[16],
 struct k93_vfl_map *,struct k93_vfl_entry *,uint32_t capacity);
#endif
