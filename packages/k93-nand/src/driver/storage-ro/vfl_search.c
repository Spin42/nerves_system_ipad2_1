// SPDX-License-Identifier: GPL-2.0-only
/* Read-side selection based on ApplePPNFTL 80c91c72..80c91fb8.
 * Unlike the original mount routine, any ambiguous read or inconsistent
 * metadata aborts. No fallback repair, writeback or NAND reset is performed. */
#include "vfl_search.h"
#include "vfl_select.h"
static uint32_t sequence(const uint8_t *p)
{return p[4]|((uint32_t)p[5]<<8)|((uint32_t)p[6]<<16)|((uint32_t)p[7]<<24);}
static int read_checked(k93_vfl_read_group read,void *ctx,uint32_t group,uint32_t page,
 uint8_t *data,uint8_t *meta,struct k93_vfl_selection *out)
{
 int result;out->reads++;
 result=read(ctx,group,page,data,meta);
 if(result==0&&meta[0]!=0x20)return -1;
 return result==0||result==1?result:-1;
}
int k93_vfl_find_snapshot(uint32_t pages,k93_vfl_read_group read,void *ctx,
 uint8_t data[8192],uint8_t meta[16],struct k93_vfl_selection *out)
{
 int valid[2]={0,0},group,result;uint32_t seq[2]={0,0},i,low=0,high,mid;
 if(!out)return -1;
 out->valid=0;out->reads=0;
 if(!read||!data||!meta||!pages||pages>32768)return -1;
 for(i=0;i<2;i++){
  result=read_checked(read,ctx,i,0,data,meta,out);
  if(result<0)return -1;
  if(!result){if(meta[2]!=0xff)return -1;valid[i]=1;seq[i]=sequence(meta);}
 }
 group=k93_vfl_select_group(valid[0],seq[0],valid[1],seq[1]);
 if(group<0)return 1;
 high=pages-1;
 while(low<high){
  mid=low+(high-low+1)/2;
  result=read_checked(read,ctx,(uint32_t)group,mid,data,meta,out);
  if(result<0)return -1;
  if(result==1)high=mid-1;
  else {if(sequence(meta)>seq[group])return -1;low=mid;}
 }
 /* Trailing mapping fragments can follow a snapshot. Search backward to the
  * last snapshot record, rather than treating a map fragment as a snapshot. */
 for(;;){
  result=read_checked(read,ctx,(uint32_t)group,low,data,meta,out);
  if(result!=0||sequence(meta)>seq[group])return -1;
  if(meta[2]==0xff){out->group=(uint32_t)group;out->page=low;out->sequence=sequence(meta);out->valid=1;return 0;}
  if(low==0)return -1;
  low--;
 }
}
