/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_VFL_SEARCH_H
#define K93_VFL_SEARCH_H
#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif
struct k93_vfl_selection { uint32_t group,page,sequence,reads; uint8_t valid; };
/* Callback: 0 = successfully read page; 1 = positively identified erased page;
 * negative = error. Timeout, uncorrectable data, or incomplete reception must
 * never be translated to erased. Group locations come from a validated seed.
 * This format allocates pages contiguously within each group.
 * Caller owns exclusive access and two buffers of 8192 and 16 bytes. */
typedef int (*k93_vfl_read_group)(void *,uint32_t,uint32_t,uint8_t *,uint8_t *);
int k93_vfl_find_snapshot(uint32_t group_pages,k93_vfl_read_group,void *,
 uint8_t data[8192],uint8_t meta[16],struct k93_vfl_selection *);
#endif
