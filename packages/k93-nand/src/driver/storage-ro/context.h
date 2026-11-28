/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_STORAGE_CONTEXT_H
#define K93_STORAGE_CONTEXT_H
#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif
/* Fields checked by ApplePPNFTL 80c8d6d0 before context loading. Backend
 * geometry comes from initialization, not from trusting the header itself. */
struct k93_context_geometry {
 uint32_t mode,logical_pages;
 uint16_t directory_entries,table_pages,index_entries;
 uint8_t field_9c;
};
struct k93_context_header {
 uint64_t generation;
 uint32_t header_token,directory_token;
 uint8_t valid;
};
/* Parse only the verified 8KiB single-directory-page CX01 layout.
 * Success does NOT establish latest generation, commit state, or replay
 * completeness. This result alone must never select an active checkpoint. */
int k93_context_parse(const uint8_t data[8192],const uint8_t meta[16],
 const struct k93_context_geometry *,uint32_t token,uint32_t virtual_pages,
 struct k93_context_header *);
#endif
