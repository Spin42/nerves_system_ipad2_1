/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_STORAGE_MAP_H
#define K93_STORAGE_MAP_H
#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif
#define K93_SYSTEM_PAGES 254369u
/* Positive means an explicit absent mapping after metadata validation. */
#define K93_MAP_UNMAPPED 1
#define K93_VIRTUAL_PAGES (1952u*1024u)
/* Supplied LwVM chunk array must already have passed header CRC and uniqueness
 * validation. Returns zero only for a complete, bounded translation. */
int k93_system_lpn(const uint16_t chunks[125], uint32_t relative, uint32_t *parent);
int k93_index_token(const uint8_t directory[8192], const uint8_t meta[16],
                    uint32_t lpn, uint32_t *token);
int k93_data_token(const uint8_t index[8192], const uint8_t meta[16],
                   uint32_t lpn, uint32_t *token);
int k93_data_matches(const uint8_t meta[16], uint32_t lpn);
#endif
