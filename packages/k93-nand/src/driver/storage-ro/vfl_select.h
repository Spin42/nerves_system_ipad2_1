/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_VFL_SELECT_H
#define K93_VFL_SELECT_H
#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif
/* Select between two already-readable snapshot group headers. Mirrors the
 * observed Apple comparison: unsigned lower sequence wins; equal selects 1.
 * This selects a group only, not its latest committed snapshot or map. */
int k93_vfl_select_group(int valid0,uint32_t seq0,int valid1,uint32_t seq1);
#endif
