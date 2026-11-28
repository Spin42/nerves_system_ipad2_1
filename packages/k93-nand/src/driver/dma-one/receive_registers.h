/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_RECEIVE_REGISTERS_H
#define K93_RECEIVE_REGISTERS_H
#include "../k93_dma_read.h"

static inline int k93_rx_channel_store(const struct k93_dma_plan *plan, uint32_t base,
                                       uint32_t address, uint32_t value)
{
    unsigned i;
    if (address == base && (value == 2 || value == 0x80000))
        return 1;
    for (i = 1; i < 7; ++i)
        if (plan->writes[i].address == address && plan->writes[i].value == value)
            return 1;
    return 0;
}

static inline int k93_rx_fmi_store(uint32_t off, uint32_t v, uint32_t row)
{
 switch(off) {
 case 4:if(v!=0&&v!=3&&v!=6)return 0;break;
 case 0:if(v!=5)return 0;break;
 case 0x40000:if(v!=1)return 0;break;
 case 0x40008:if(v!=0x22020)return 0;break;
 case 0x4000c:if(v>1)return 0;break;
 case 0x40014:if(v!=0x370a&&v!=0x7d77&&v!=0x7a&&v!=0x77)return 0;break;
 case 0x40018:if(v!=K93_PIO_RAW_BYTES)return 0;break;
 case 0x4001c:if(v!=row)return 0;break;
 case 0x40020:if(v!=7)return 0;break;
 case 0x40010:if(v!=0&&v!=1&&v!=3&&v!=0xb&&v!=0x50)return 0;break;
 case 0x40040:if(v!=0&&v!=0x20)return 0;break;
 case 0x10:case 0x40024:if(v)return 0;break;
 case 0x40044:if(v!=1&&v!=3&&v!=0xb&&v!=0x31ffff)return 0;break;
 case 0xc:if(v!=2&&v!=0x100&&v!=0x10f)return 0;break;
 case 0x4004c:if(v!=0x4040)return 0;break;
 case 0x34:if(v!=0x20840008)return 0;break;
 default:return 0;
 }
 return 1;
}
#endif
