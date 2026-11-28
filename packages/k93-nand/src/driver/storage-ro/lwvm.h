/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_LWVM_H
#define K93_LWVM_H
#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif
struct k93_system_partition {
 uint64_t bytes;
 uint32_t chunk_pages, page_count, chunk_count;
 uint16_t physical_chunk[1024];
 uint8_t valid;
};
/* chunk_bytes comes from the discovered media-format profile, never inferred
 * from an iPad model name. Data sectors are 8192 bytes in this format backend.
 * On any rejection, out->valid stays zero. No on-media writes or repair. */
int k93_lwvm_system(const uint8_t header[4096],uint32_t chunk_bytes,
                    struct k93_system_partition *out);
int k93_lwvm_data(const uint8_t header[4096],uint32_t chunk_bytes,
                  struct k93_system_partition *out);
/* A partition of the Linux filesystem type with exactly this name. */
int k93_lwvm_named(const uint8_t header[4096],uint32_t chunk_bytes,const char *name,
                   struct k93_system_partition *out);
int k93_lwvm_linux(const uint8_t header[4096],uint32_t chunk_bytes,
                   struct k93_system_partition *out);
int k93_lwvm_system_lpn(const struct k93_system_partition *,uint32_t relative,uint32_t *parent);
#endif
