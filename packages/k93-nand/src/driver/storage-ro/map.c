// SPDX-License-Identifier: GPL-2.0-only
/* Read-only CX01 indexed-page translation for the captured K93 format.
 * No hardware access, repair, replay, allocation or write operation. */
#include "map.h"
static uint32_t le32(const uint8_t *p)
{ return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24); }
static int token_at(const uint8_t *p, uint32_t *out)
{
 uint32_t token=le32(p);
 if(token==0xffffffffu)return K93_MAP_UNMAPPED;
 if(token>=K93_VIRTUAL_PAGES) return -1;
 *out=token;return 0;
}
int k93_system_lpn(const uint16_t chunks[125],uint32_t relative,uint32_t *parent)
{
 uint32_t chunk;
 if(!chunks||!parent||relative>=K93_SYSTEM_PAGES)return -1;
 chunk=chunks[relative/2048u];
 if(chunk>=976u)return -1;
 *parent=chunk*2048u+relative%2048u;return 0;
}
int k93_index_token(const uint8_t directory[8192],const uint8_t meta[16],uint32_t lpn,uint32_t *token)
{
 if(!directory||!meta||!token||meta[0]!=0x1f||lpn/2048u>=976u)return -1;
 return token_at(directory+4u*(lpn/2048u),token);
}
int k93_data_token(const uint8_t index[8192],const uint8_t meta[16],uint32_t lpn,uint32_t *token)
{
 if(!index||!meta||!token||meta[0]!=0x1e||lpn/2048u>=976u||
    le32(meta+12)!=(lpn/2048u)*2048u)return -1;
 return token_at(index+4u*(lpn%2048u),token);
}
int k93_data_matches(const uint8_t meta[16],uint32_t lpn)
{ return meta&&meta[0]==0&&lpn/2048u<976u&&le32(meta+12)==lpn ? 0 : -1; }
