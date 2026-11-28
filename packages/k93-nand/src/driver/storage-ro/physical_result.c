// SPDX-License-Identifier: GPL-2.0-only
#include "physical_result.h"
#ifdef __KERNEL__
#include <linux/string.h>
#endif
int k93_storage_classify_physical(const struct k93_pio *state,const uint8_t *raw,
 size_t capacity,int idle_verified,int special_status_supported)
{
 if(!state||!raw||capacity<K93_PIO_RAW_BYTES||!idle_verified||
    state->bytes!=K93_PIO_RAW_BYTES)return K93_STORAGE_READ_ERROR;
 if(state->result==K93_PIO_RAW_UNVERIFIED&&state->status==0x40)return K93_STORAGE_READ_DATA;
 if(special_status_supported&&state->capture_status45&&state->result==K93_PIO_STATUS_CAPTURED&&
    state->status==0x45)return K93_STORAGE_READ_RETIRED;
 if(!special_status_supported||!state->capture_status49||state->result!=K93_PIO_STATUS_CAPTURED||
    state->status!=0x49)return K93_STORAGE_READ_ERROR;
 /* Include all 16 metadata bytes: an all-FF main area alone is insufficient. */
#ifdef __KERNEL__
 if(memchr_inv(raw,0xff,K93_PIO_RAW_BYTES))return K93_STORAGE_READ_ERROR;
#else
 for(unsigned i=0;i<K93_PIO_RAW_BYTES;i++)if(raw[i]!=0xff)return K93_STORAGE_READ_ERROR;
#endif
 return K93_STORAGE_READ_ERASED;
}
