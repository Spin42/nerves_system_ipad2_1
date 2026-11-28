/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_VFL_SNAPSHOT_H
#define K93_VFL_SNAPSHOT_H
#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif
struct k93_vfl_snapshot_geometry {
 uint32_t banks,physical_blocks,slc_pages,blocks_per_group,replicas;
};
struct k93_vfl_snapshot_address {uint32_t bank,block,page,group;};
/* Resolve a group page using seed locations, including nonzero replicas.
 * No location is tied to a particular device's physical blocks. */
int k93_vfl_snapshot_group_address(const uint8_t snapshot[8192],const uint8_t metadata[16],
 const struct k93_vfl_snapshot_geometry *,uint32_t group,uint32_t page,
 uint32_t replica,struct k93_vfl_snapshot_address *);
/* Decode a selected snapshot's fragment pointer, not select the snapshot.
 * Geometry must come from the format backend. Caller checks successful reads
 * and fragment metadata before passing its contents to the map decoder. */
int k93_vfl_snapshot_map_address(const uint8_t snapshot[8192],const uint8_t metadata[16],
 const struct k93_vfl_snapshot_geometry *,uint32_t bank,uint32_t fragment,
 uint32_t replica,struct k93_vfl_snapshot_address *);
#endif
