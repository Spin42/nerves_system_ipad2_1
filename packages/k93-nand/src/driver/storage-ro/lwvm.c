// SPDX-License-Identifier: GPL-2.0-only
/* LwVM field layout follows Cascadia sftl_lwvm.c (62b1491970c5).
 * Unlike the prototype profile, partition order, size and chunk placement are
 * taken from the CRC-checked header. Capacity-dependent chunk geometry is an
 * explicit input from the format backend; unsupported formats are not guessed. */
#include "lwvm.h"
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
static uint32_t le32(const uint8_t *p)
{return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static uint64_t le64(const uint8_t *p)
{return le32(p)|((uint64_t)le32(p+4)<<32);}
static int matches_name(const uint8_t *p,const char *name)
{
 unsigned i;
 for(i=0;name[i];i++)if(p[2*i]!=(uint8_t)name[i]||p[2*i+1])return 0;
 return !p[2*i]&&!p[2*i+1];
}
static int find_partition(const uint8_t h[4096],uint32_t chunk_bytes,
                          const char *name,const uint8_t *type,struct k93_system_partition *out)
{
 uint32_t crc=~0u,nparts,i,j,partition=~0u,chunk_shift=0;uint64_t media,start,end,size;
 if(!out)return -1;
 out->valid=0;
 if(!h||chunk_bytes<8192||chunk_bytes&(chunk_bytes-1))return -1;
 while((chunk_bytes>>chunk_shift)>1)chunk_shift++;
 if(le32(h)!=0xcf88906a)return -1;
 for(i=0;i<4096;i++){
  crc^=(i>=44&&i<48)?0:h[i];
  for(j=0;j<8;j++)crc=(crc>>1)^(0xedb88320u&(0u-(crc&1)));
 }
 if(~crc!=le32(h+44))return -1;
 media=le64(h+32);nparts=le32(h+40);
 if(!media||media>(uint64_t)chunk_bytes*1024||!nparts||nparts>12)return -1;
 for(i=0;i<nparts;i++){
  const uint8_t *entry=h+512+128*i;
  start=le64(entry+32);end=le64(entry+40);
  if(end<=start||end>media)return -1;
  if(matches_name(entry+56,name)){
   if(partition!=~0u)return -1;
   if(type && (memcmp(entry,type,16) || le64(entry+48)))return -1;
   partition=i;size=end-start;
   if(size%512||size>((uint64_t)0xffffffffu*8192))return -1;
   out->bytes=size;out->page_count=(uint32_t)((size+8191)/8192);
   out->chunk_count=(uint32_t)((size+chunk_bytes-1)>>chunk_shift);
  }
 }
 if(partition==~0u||out->chunk_count>1024)return -1;
 out->chunk_pages=chunk_bytes/8192;
 for(i=0;i<1024;i++)out->physical_chunk[i]=0xffff;
 for(i=0;i<1024;i++){
  uint32_t value=(uint32_t)h[2048+2*i]|((uint32_t)h[2049+2*i]<<8);
  if(value==0xf000||value==0xf111||value==0xf3ff)continue;
  if((value>>12)>=nparts)return -1;
  if((value>>12)!=partition)continue;
  j=value&4095;
  if(j>=out->chunk_count||out->physical_chunk[j]!=0xffff||
     (uint64_t)i*chunk_bytes>=media)return -1;
  out->physical_chunk[j]=(uint16_t)i;
 }
 for(i=0;i<out->chunk_count;i++)if(out->physical_chunk[i]==0xffff)return -1;
 out->valid=1;return 0;
}
int k93_lwvm_system(const uint8_t h[4096],uint32_t chunk_bytes,struct k93_system_partition *out)
{return find_partition(h,chunk_bytes,"System",NULL,out);}
int k93_lwvm_data(const uint8_t h[4096],uint32_t chunk_bytes,struct k93_system_partition *out)
{return find_partition(h,chunk_bytes,"Data",NULL,out);}
int k93_lwvm_named(const uint8_t h[4096],uint32_t chunk_bytes,const char *name,
                   struct k93_system_partition *out)
{
 static const uint8_t linux_type[16]={0x0f,0xc6,0x3d,0xaf,0x84,0x83,0x47,0x72,
                                     0x8e,0x79,0x3d,0x69,0xd8,0x47,0x7d,0xe4};
 return find_partition(h,chunk_bytes,name,linux_type,out);
}
int k93_lwvm_linux(const uint8_t h[4096],uint32_t chunk_bytes,struct k93_system_partition *out)
{
 return k93_lwvm_named(h,chunk_bytes,"Linux",out);
}
int k93_lwvm_system_lpn(const struct k93_system_partition *p,uint32_t relative,uint32_t *parent)
{
 uint32_t chunk;uint64_t translated;
 if(!p||!p->valid||!parent||!p->chunk_pages||relative>=p->page_count)return -1;
 chunk=relative/p->chunk_pages;
 if(chunk>=p->chunk_count||p->physical_chunk[chunk]==0xffff)return -1;
 translated=(uint64_t)p->physical_chunk[chunk]*p->chunk_pages+relative%p->chunk_pages;
 if(translated>0xffffffffu)return -1;
 *parent=(uint32_t)translated;return 0;
}
