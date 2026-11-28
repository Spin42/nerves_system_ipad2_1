// SPDX-License-Identifier: GPL-2.0-only
/* Inverse VFL maps for the 8KiB CX01 backend. No fixed bank/block placement.
 * A selected, validated snapshot supplies fragment locations; this decoder
 * cannot select the latest snapshot or repair missing/contradictory mappings. */
#include "vfl_map.h"
int k93_vfl_map_init(struct k93_vfl_map *m,struct k93_vfl_entry *entries,uint32_t capacity,
 uint32_t banks,uint32_t physical_blocks,uint32_t virtual_blocks,uint32_t pages)
{
 uint32_t i;
 if(!m)return -1;
 m->valid=0;m->failed=1;
 if(!entries||!banks||banks>256||!physical_blocks||physical_blocks>32768||
    !virtual_blocks||virtual_blocks>physical_blocks||!pages||pages>65535||capacity<banks*virtual_blocks)return -1;
 m->banks=banks;m->physical_blocks=physical_blocks;m->virtual_blocks=virtual_blocks;
 m->pages_per_block=pages;m->count=banks*virtual_blocks;m->entries=entries;
 for(i=0;i<m->count;i++){entries[i].bank=0xffff;entries[i].block=0xffff;}
 for(i=0;i<256;i++)m->fragments[i]=0;
 m->failed=0;return 0;
}
int k93_vfl_map_add(struct k93_vfl_map *m,uint32_t bank,uint32_t fragment,
 const uint8_t data[8192],const uint8_t meta[16])
{
 uint32_t i,base;
 if(!m||m->failed||m->valid)return -1;
 if(!data||!meta||bank>=m->banks||fragment>255||fragment*2048>=m->physical_blocks||
    meta[0]!=0x20||meta[1]!=bank||meta[2]!=fragment)goto bad;
 if(m->fragments[bank]&(1u<<fragment))goto bad;
 m->fragments[bank]|=(uint16_t)(1u<<fragment);
 base=fragment*2048;
 for(i=0;i<2048&&base+i<m->physical_blocks;i++){
  uint32_t vb=(uint32_t)data[4*i]|((uint32_t)data[4*i+1]<<8),vbank=data[4*i+2],slot;
  if(vb&0x8000)continue;
  /* Nonzero flags have not been validated for this format. */
  if(vb>=m->virtual_blocks||vbank>=m->banks||data[4*i+3])goto bad;
  slot=vb*m->banks+vbank;
  if(m->entries[slot].bank!=0xffff)goto bad;
  m->entries[slot].bank=(uint16_t)bank;m->entries[slot].block=(uint16_t)(base+i);
 }
 return 0;
bad:m->failed=1;return -1;
}
int k93_vfl_map_finish(struct k93_vfl_map *m)
{
 uint32_t i,mask;
 if(!m||m->failed)return -1;
 mask=(1u<<((m->physical_blocks+2047)/2048))-1;
 for(i=0;i<m->banks;i++)if(m->fragments[i]!=mask){m->failed=1;return -1;}
 for(i=0;i<m->count;i++)if(m->entries[i].bank==0xffff){m->failed=1;return -1;}
 m->valid=1;return 0;
}
int k93_vfl_translate(const struct k93_vfl_map *m,uint32_t token,struct k93_vfl_entry *out,uint32_t *page)
{
 uint32_t stride,vb,bank;
 if(!m||!m->valid||m->failed||!out||!page)return -1;
 stride=m->banks*m->pages_per_block;vb=token/stride;bank=token%m->banks;
 if(vb>=m->virtual_blocks)return -1;
 *out=m->entries[vb*m->banks+bank];*page=(token%stride)/m->banks;return 0;
}
