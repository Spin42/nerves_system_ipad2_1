// SPDX-License-Identifier: GPL-2.0-only
#include "vfl_discover.h"
struct group_reader {
 const uint8_t *seed,*meta;
 const struct k93_vfl_snapshot_geometry *geometry;
 k93_vfl_read_physical read;
 void *context;
};
static int read_group(void *context,uint32_t group,uint32_t page,uint8_t *data,uint8_t *meta)
{
 struct group_reader *r=context;
 struct k93_vfl_snapshot_address a;
 if(k93_vfl_snapshot_group_address(r->seed,r->meta,r->geometry,group,page,0,&a))return -1;
 return r->read(r->context,a.bank,a.block,a.page,data,meta);
}
int k93_vfl_discover_map(const uint8_t seed[8192],const uint8_t seed_meta[16],
 const struct k93_vfl_snapshot_geometry *g,uint32_t mlc_pages,
 k93_vfl_read_physical read,void *context,uint8_t selected[8192],uint8_t selected_meta[16],
 uint8_t scratch[8192],uint8_t scratch_meta[16],struct k93_vfl_selection *selection,
 struct k93_vfl_map *map,struct k93_vfl_entry *entries,uint32_t capacity)
{
 struct group_reader r={seed,seed_meta,g,read,context};
 struct k93_vfl_snapshot_address a;
 uint32_t group,block;
 if(map){map->valid=0;map->failed=1;}
 if(selection){selection->valid=0;selection->reads=0;}
 if(!map||!selection)return -1;
 if(!read||!selected||!selected_meta||!scratch||!scratch_meta||!entries)return -1;
 if(k93_vfl_snapshot_group_address(seed,seed_meta,g,0,0,0,&a))return -1;
 /* Check all locations that search may visit before touching NAND. */
 for(group=0;group<2;group++)for(block=0;block<g->blocks_per_group;block++)
  if(k93_vfl_snapshot_group_address(seed,seed_meta,g,group,block*g->slc_pages,0,&a))return -1;
 if(k93_vfl_find_snapshot(g->blocks_per_group*g->slc_pages,read_group,&r,
                         selected,selected_meta,selection))return -1;
 return k93_vfl_load_map(selected,selected_meta,g,mlc_pages,read,context,
                         scratch,scratch_meta,map,entries,capacity);
}
