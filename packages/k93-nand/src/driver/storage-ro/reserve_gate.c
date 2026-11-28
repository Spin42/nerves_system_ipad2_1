// SPDX-License-Identifier: GPL-2.0-only
#include "reserve_gate.h"
void k93_reserve_stop(struct k93_reserve_gate *g)
{
 if(g){g->armed=0;g->failed=1;}
}
int k93_reserve_arm(struct k93_reserve_gate *g,const struct k93_vfl_map *m,
 uint32_t bank,uint32_t centre,const uint8_t data[8192],const uint8_t meta[16])
{
 uint32_t b,i;
 if(!g)return -1;
 /* A gate belongs to one module/session and may only be armed once. */
 if(g->armed||g->failed||g->next)goto bad;
 if(!m||!m->valid||m->failed||!m->entries||m->banks!=4||
    m->physical_blocks!=2048||m->pages_per_block!=256||
    !m->virtual_blocks||m->virtual_blocks>2048||m->count!=4*m->virtual_blocks||
    !data||!meta||bank>=4||centre<1947||centre>2046||
    meta[0]!=0x20||meta[1]!=bank||meta[2]!=0)goto bad;
 for(b=centre-1;b<=centre+1;b++){
  if(data[b*4]!=0xf0||data[b*4+1]!=0xbf||data[b*4+2]!=0xff||data[b*4+3]!=0xff)goto bad;
  for(i=0;i<m->count;i++)
   if(m->entries[i].bank==bank&&m->entries[i].block==b)goto bad;
 }
 g->bank=bank;g->first=centre-1;g->next=0;g->armed=1;return 0;
bad:k93_reserve_stop(g);return -1;
}
int k93_reserve_take(struct k93_reserve_gate *g,uint32_t bank,uint32_t block,
 uint32_t page,uint32_t slc)
{
 if(!g)return -1;
 if(!g->armed||g->failed||g->next>=768||slc||bank!=g->bank||
    block!=g->first+g->next/256||page!=g->next%256){
  k93_reserve_stop(g);return -1;
 }
 g->next++;
 if(g->next==768)g->armed=0;
 return 0;
}
