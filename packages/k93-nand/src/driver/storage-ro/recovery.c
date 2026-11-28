/* SPDX-License-Identifier: GPL-2.0-only
 * Read-only reconstruction primitive derived from ApplePPNFTL 80c8e52c's
 * closed-block branch. This is not yet a complete recovery driver.
 */
#include "recovery.h"
#define UNMAPPED ((uint32_t)~0u)
static uint32_t le32(const uint8_t *p)
{return p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
int k93_recovery_order(struct k93_recovery_block *items,size_t count,uint32_t blocks)
{
 size_t i,j;struct k93_recovery_block item;
 if(!items||!blocks||count>blocks)return -1;
 for(i=0;i<count;i++){
  if(items[i].block>=blocks||items[i].generation>=0xffffffffffffULL)return -1;
  for(j=0;j<i;j++)if(items[j].block==items[i].block||items[j].generation==items[i].generation)return -1;
 }
 for(i=1;i<count;i++){
  item=items[i];j=i;
  while(j&&items[j-1].generation<item.generation){items[j]=items[j-1];j--;}
  items[j]=item;
 }
 return 0;
}
int k93_recovery_init(struct k93_recovery_map *m,uint32_t *tokens,
 uint32_t pages,uint32_t blocks,uint32_t stride)
{
 uint32_t n;
 if(!m||!tokens||!pages||!blocks||stride<2||stride>2048||blocks>UNMAPPED/stride||pages>blocks*stride)return -1;
 m->tokens=tokens;m->logical_pages=pages;m->virtual_blocks=blocks;
 m->pages_per_block=stride;m->previous_generation=0;m->started=0;
 for(n=0;n<pages;n++)tokens[n]=UNMAPPED;
 return 0;
}
int k93_recovery_data_footer(struct k93_recovery_map *m,uint32_t block,
 uint64_t generation,const uint8_t *footer,size_t bytes,const uint8_t meta[16])
{
 uint32_t slot,lpn;uint64_t footer_generation=0;unsigned n;
 if(!m||!m->tokens||!footer||!meta||!m->logical_pages||!m->virtual_blocks||
    m->pages_per_block<2||m->pages_per_block>2048||
    m->virtual_blocks>UNMAPPED/m->pages_per_block||block>=m->virtual_blocks||
    bytes!=8192||meta[0]!=0x1c||generation>=0xffffffffffffULL||
    (m->started&&generation>=m->previous_generation))return -1;
 for(n=0;n<6;n++)footer_generation|=(uint64_t)meta[2+n]<<(8*n);
 /* A closed footer stores the block seed, commonly header generation minus
  * one. Apple does not require it to exceed the first-page generation. */
 if(footer_generation==0xffffffffffffULL)return -1;
 /* One page reserved at block end for this backend's reverse map. */
 slot=m->pages_per_block-1;
 while(slot){
  slot--;lpn=le32(footer+slot*4);
  if(lpn<m->logical_pages&&m->tokens[lpn]==UNMAPPED)
   m->tokens[lpn]=block*m->pages_per_block+slot;
 }
 m->previous_generation=generation;m->started=1;return 0;
}
int k93_recovery_data_pages(struct k93_recovery_map *m,uint32_t block,
 uint64_t generation,const struct k93_recovery_page *pages,size_t count)
{
 size_t n;uint32_t lpn;
 if(!m||!m->tokens||!pages||!m->logical_pages||!m->virtual_blocks||
    m->pages_per_block<2||m->pages_per_block>2048||
    m->virtual_blocks>UNMAPPED/m->pages_per_block||block>=m->virtual_blocks||
    count>m->pages_per_block-1||generation>=0xffffffffffffULL||
    (m->started&&generation>=m->previous_generation))return -1;
 for(n=0;n<count;n++)if(pages[n].slot>=m->pages_per_block-1||pages[n].lpn>=m->logical_pages||
    (n&&pages[n].slot<=pages[n-1].slot))return -1;
 for(n=count;n;n--){
  lpn=pages[n-1].lpn;
  if(m->tokens[lpn]==UNMAPPED)m->tokens[lpn]=block*m->pages_per_block+pages[n-1].slot;
 }
 m->previous_generation=generation;m->started=1;return 0;
}
