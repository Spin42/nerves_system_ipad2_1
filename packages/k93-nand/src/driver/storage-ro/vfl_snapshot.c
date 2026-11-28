// SPDX-License-Identifier: GPL-2.0-only
/* Snapshot offsets and replicated-read arithmetic from ApplePPNFTL
 * 80c95598/80c9563c and 80c95604. No NAND access or recovery writes. */
#include "vfl_snapshot.h"
static uint32_t le16(const uint8_t *p){return p[0]|((uint32_t)p[1]<<8);}
int k93_vfl_snapshot_group_address(const uint8_t snapshot[8192],const uint8_t metadata[16],
 const struct k93_vfl_snapshot_geometry *g,uint32_t group,uint32_t offset,
 uint32_t replica,struct k93_vfl_snapshot_address *out)
{
 uint32_t slot,pbank,block,vblocks,i;
 if(!snapshot||!metadata||!g||!out||metadata[0]!=0x20||metadata[2]!=0xff)return -1;
 if(!g->banks||g->banks>128||!g->physical_blocks||g->physical_blocks>32768||
    !g->slc_pages||g->slc_pages>32768||!g->blocks_per_group||g->blocks_per_group>32||
    !g->replicas||g->replicas>32||g->blocks_per_group*g->replicas>32||
    g->blocks_per_group*g->slc_pages>32768)return -1;
 if(group>1||replica>=g->replicas)return -1;
 vblocks=le16(snapshot+0x5c);
 if(!vblocks||vblocks>g->physical_blocks)return -1;
 for(i=0;i<3;i++)if(le16(snapshot+0x54+2*i)>=vblocks)return -1;
 if(offset>=g->blocks_per_group*g->slc_pages)return -1;
 slot=(group*g->blocks_per_group+offset/g->slc_pages)*g->replicas+replica;
 block=le16(snapshot+0x100+slot*4);pbank=le16(snapshot+0x102+slot*4);
 if(block>=g->physical_blocks||pbank>=g->banks)return -1;
 out->bank=pbank;out->block=block;out->page=offset%g->slc_pages;out->group=group;
 return 0;
}
int k93_vfl_snapshot_map_address(const uint8_t snapshot[8192],const uint8_t metadata[16],
 const struct k93_vfl_snapshot_geometry *g,uint32_t bank,uint32_t fragment,
 uint32_t replica,struct k93_vfl_snapshot_address *out)
{
 uint32_t token;
 if(!snapshot||!g||bank>=g->banks||bank>=128||fragment>15||
    fragment*2048>=g->physical_blocks)return -1;
 token=le16(snapshot+0x200+bank*32+fragment*2);
 return k93_vfl_snapshot_group_address(snapshot,metadata,g,token>>15,token&32767,replica,out);
}
