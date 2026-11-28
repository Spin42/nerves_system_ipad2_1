/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_VFL_DISCOVER_H
#define K93_VFL_DISCOVER_H
#include "vfl_load.h"
#include "vfl_search.h"
/* Compose read-only group search and map loading from a discovered seed.
 * Physical callback: 0 verified data, 1 positively identified erased page,
 * negative error. Never classify incomplete reception as erased.
 * Caller provides disjoint seed, selected snapshot, and scratch buffers and
 * exclusive access. Seed acquisition/geometry detection remain upstream. */
int k93_vfl_discover_map(const uint8_t seed[8192],const uint8_t seed_meta[16],
 const struct k93_vfl_snapshot_geometry *,uint32_t mlc_pages,
 k93_vfl_read_physical,void *,uint8_t selected[8192],uint8_t selected_meta[16],
 uint8_t scratch[8192],uint8_t scratch_meta[16],struct k93_vfl_selection *,
 struct k93_vfl_map *,struct k93_vfl_entry *,uint32_t capacity);
#endif
