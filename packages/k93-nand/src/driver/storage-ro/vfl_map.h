/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_VFL_MAP_H
#define K93_VFL_MAP_H
#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif
struct k93_vfl_entry { uint16_t bank,block; };
struct k93_vfl_map {
 uint32_t banks,physical_blocks,virtual_blocks,pages_per_block,count;
 struct k93_vfl_entry *entries;
 uint8_t valid,failed;
 uint16_t fragments[256];
};
int k93_vfl_map_init(struct k93_vfl_map *,struct k93_vfl_entry *,uint32_t capacity,
 uint32_t banks,uint32_t physical_blocks,uint32_t virtual_blocks,uint32_t pages_per_block);
/* 8192-byte map page; selected snapshot must identify this fragment. */
int k93_vfl_map_add(struct k93_vfl_map *,uint32_t physical_bank,uint32_t fragment,
 const uint8_t data[8192],const uint8_t meta[16]);
int k93_vfl_map_finish(struct k93_vfl_map *);
int k93_vfl_translate(const struct k93_vfl_map *,uint32_t token,
 struct k93_vfl_entry *,uint32_t *page);
#endif
