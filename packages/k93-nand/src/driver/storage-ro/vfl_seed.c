// SPDX-License-Identifier: GPL-2.0-only
/* Read-only part of ApplePPNFTL 80c91a4c seed scan and relocation walk. */
#include "vfl_seed.h"
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
static uint32_t seq(const uint8_t *m)
{return m[4]|((uint32_t)m[5]<<8)|((uint32_t)m[6]<<16)|((uint32_t)m[7]<<24);}
static int validate(const uint8_t *s,const uint8_t *m,const struct k93_vfl_snapshot_geometry *g)
{
 struct k93_vfl_snapshot_address a;
 uint32_t group,block,replica;
 if(k93_vfl_snapshot_group_address(s,m,g,0,0,0,&a))return -1;
 for(group=0;group<2;group++)for(block=0;block<g->blocks_per_group;block++)
  for(replica=0;replica<g->replicas;replica++)
   if(k93_vfl_snapshot_group_address(s,m,g,group,block*g->slc_pages,replica,&a))return -1;
 return 0;
}
static int read_one(k93_vfl_read_physical read,void *ctx,uint32_t bank,uint32_t block,
 uint32_t budget,uint8_t *s,uint8_t *m,struct k93_vfl_seed_result *out)
{
 int result;
 if(out->reads>=budget)return -1;
 out->reads++;result=read(ctx,bank,block,0,s,m);
 return result==0||result==1||result==2?result:-1;
}
int k93_vfl_find_seed(const struct k93_vfl_snapshot_geometry *g,const uint32_t *first,
 uint32_t budget,k93_vfl_read_physical read,void *ctx,uint8_t seed[8192],uint8_t meta[16],
 uint8_t scratch[8192],uint8_t scratch_meta[16],struct k93_vfl_seed_result *out)
{
 uint32_t offset,bank,block,slot,slots;int result,found=0;
 if(!out)return -1;
 out->valid=0;out->reads=0;
 if(!g||!first||!read||!seed||!meta||!scratch||!scratch_meta||!budget||
    !g->banks||g->banks>128||!g->physical_blocks||g->physical_blocks>32768||
    !g->slc_pages||g->slc_pages>32768||!g->blocks_per_group||g->blocks_per_group>32||
    !g->replicas||g->replicas>32||g->blocks_per_group*g->replicas>32||
    g->blocks_per_group*g->slc_pages>32768)return -1;
 for(bank=0;bank<g->banks;bank++)if(first[bank]>=g->physical_blocks)return -1;
 for(offset=0;offset<g->physical_blocks&&!found;offset++)for(bank=0;bank<g->banks;bank++){
  block=offset+first[bank];if(block>=g->physical_blocks)continue;
  result=read_one(read,ctx,bank,block,budget,scratch,scratch_meta,out);
  if(result<0)return -1;
  if(result||scratch_meta[0]!=0x20||scratch_meta[2]!=0xff)continue;
  if(validate(scratch,scratch_meta,g))return -1;
  memcpy(seed,scratch,8192);memcpy(meta,scratch_meta,16);
  out->bank=bank;out->block=block;out->sequence=seq(meta);found=1;break;
 }
 if(!found)return 1;
 slots=2*g->blocks_per_group*g->replicas;
 slot=0;
 while(slot<slots){
  block=seed[0x100+slot*4]|((uint32_t)seed[0x101+slot*4]<<8);
  bank=seed[0x102+slot*4]|((uint32_t)seed[0x103+slot*4]<<8);
  result=read_one(read,ctx,bank,block,budget,scratch,scratch_meta,out);
  if(result<0)return -1;
  if(!result&&scratch_meta[0]==0x20&&scratch_meta[2]==0xff&&seq(scratch_meta)<out->sequence){
   if(validate(scratch,scratch_meta,g))return -1;
   memcpy(seed,scratch,8192);memcpy(meta,scratch_meta,16);
   out->bank=bank;out->block=block;out->sequence=seq(meta);slot=0;
  }else slot++;
 }
 out->valid=1;return 0;
}
