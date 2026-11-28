/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_INDEX_GC_H
#define K93_INDEX_GC_H
#include "k93_program.h"

/* These routines only generate records. The caller serializes all writes and
 * verifies each physical destination. All checkpoint/output storage is owned
 * by the caller and must be disjoint. */
int k93_gc_select(const uint8_t *checkpoint, size_t bytes, const uint16_t controls[3],
                  uint32_t *victim, uint32_t *live);
int k93_gc_begin(const uint8_t *checkpoint, size_t bytes, uint32_t start,
                 const uint16_t controls[3], uint32_t victim, struct k93_clean_update *out);
int k93_gc_begin_zero(const uint8_t *checkpoint, size_t bytes, uint32_t start,
                      const uint16_t controls[3], uint32_t victim, struct k93_clean_update *out);
int k93_gc_move(struct k93_clean_update *out, uint32_t victim, uint32_t window,
                uint32_t source_token, const uint8_t source[K93_CHECKPOINT_RECORD_BYTES]);
int k93_gc_check_moves(struct k93_clean_update *out, uint32_t victim, uint32_t remaining);
int k93_gc_finish_moves(struct k93_clean_update *out, uint32_t victim);
/* Called on a fresh begin from the independently reloaded move checkpoint.
 * Only publish the resulting checkpoint once erase and readback succeed. */
int k93_gc_release(struct k93_clean_update *out, uint32_t victim);
#endif
