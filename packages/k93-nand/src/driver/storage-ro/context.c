// SPDX-License-Identifier: GPL-2.0-only
#include "context.h"
static uint32_t le16(const uint8_t *p){return p[0]|((uint32_t)p[1]<<8);}
static uint32_t le32(const uint8_t *p){return le16(p)|(le16(p+2)<<16);}
int k93_context_parse(const uint8_t data[8192],const uint8_t meta[16],
 const struct k93_context_geometry *g,uint32_t token,uint32_t pages,
 struct k93_context_header *out)
{
 uint32_t mode,offset;uint64_t generation;
 if(!out)return -1;
 out->valid=0;
 if(!data||!meta||!g||!pages||token>=pages||meta[0]!=0x1f||
    data[0]!='C'||data[1]!='X'||data[2]!='0'||data[3]!='1')return -1;
 if(!g->directory_entries||g->directory_entries>2048||g->table_pages!=1||
    g->index_entries!=2048||!g->logical_pages||
    g->logical_pages>(uint32_t)g->directory_entries*g->index_entries)return -1;
 mode=g->mode==4?3:g->mode;
 if(le32(data+4)!=mode||le32(data+8)!=g->logical_pages||
    le16(data+0x64)!=g->directory_entries||le16(data+0x66)!=g->table_pages||
    le16(data+0x68)!=g->index_entries||data[0x9c]!=g->field_9c)return -1;
 generation=(uint64_t)le16(meta+2)|((uint64_t)le32(meta+4)<<16);
 /* Apple's all-ones sentinel does not supply a checkpoint generation. */
 if(generation==0xffffffffffffULL)return -1;
 /* header, two cache tables, state page, then the directory page. */
 offset=2+2*g->table_pages;
 if(offset>=pages-token)return -1;
 out->generation=generation;out->header_token=token;
 out->directory_token=token+offset;out->valid=1;return 0;
}
