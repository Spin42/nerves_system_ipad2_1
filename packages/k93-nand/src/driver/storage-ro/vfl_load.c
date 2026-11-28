// SPDX-License-Identifier: GPL-2.0-only
/* Build the virtual map from selected snapshot pointers, never saved addresses. */
#include "vfl_load.h"
int k93_vfl_load_map(const uint8_t snapshot[8192],const uint8_t metadata[16],
 const struct k93_vfl_snapshot_geometry *g,uint32_t mlc_pages,
 k93_vfl_read_physical read,void *ctx,uint8_t scratch[8192],uint8_t scratch_meta[16],
 struct k93_vfl_map *map,struct k93_vfl_entry *entries,uint32_t capacity)
{
 struct k93_vfl_snapshot_address address;
 uint32_t bank,fragment,fragments,virtual_blocks;
 if(!map)return -1;
 map->valid=0;map->failed=1;
 if(!snapshot||!metadata||!g||!read||!scratch||!scratch_meta)return -1;
 /* Validate geometry and seed before using it to size or index anything. */
 if(k93_vfl_snapshot_group_address(snapshot,metadata,g,0,0,0,&address))return -1;
 virtual_blocks=snapshot[0x5c]|((uint32_t)snapshot[0x5d]<<8);
 if(k93_vfl_map_init(map,entries,capacity,g->banks,g->physical_blocks,virtual_blocks,mlc_pages))return -1;
 fragments=(g->physical_blocks+2047)/2048;
 /* Preflight all pointers before any hardware read. */
 for(bank=0;bank<g->banks;bank++)for(fragment=0;fragment<fragments;fragment++)
  if(k93_vfl_snapshot_map_address(snapshot,metadata,g,bank,fragment,0,&address))goto bad;
 for(bank=0;bank<g->banks;bank++)for(fragment=0;fragment<fragments;fragment++){
  if(k93_vfl_snapshot_map_address(snapshot,metadata,g,bank,fragment,0,&address))goto bad;
  if(read(ctx,address.bank,address.block,address.page,scratch,scratch_meta))goto bad;
  if(k93_vfl_map_add(map,bank,fragment,scratch,scratch_meta))goto bad;
 }
 if(k93_vfl_map_finish(map))goto bad;
 return 0;
bad:
 map->valid=0;map->failed=1;return -1;
}
