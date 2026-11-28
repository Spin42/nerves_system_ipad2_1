// SPDX-License-Identifier: GPL-2.0-only
/* ApplePPNFTL 80c91cc4..80c91d20, binary SHA recorded by replay test. */
#include "vfl_select.h"
int k93_vfl_select_group(int valid0,uint32_t seq0,int valid1,uint32_t seq1)
{
 if(!valid0)return valid1?1:-1;
 if(!valid1)return 0;
 return seq0<seq1?0:1;
}
