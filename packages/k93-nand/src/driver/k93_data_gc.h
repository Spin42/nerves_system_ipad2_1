/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_DATA_GC_H
#define K93_DATA_GC_H
#include "k93_program.h"

struct k93_data_move {
    uint32_t lpn, source, target;
};

/* Caller checks ownership against the full logical map and stages the entire
 * transaction. The data member of out tracks pending index repairs.
 * dest_record is disjoint from all inputs and out. */
int k93_data_gc_select(const uint8_t *checkpoint, size_t bytes, const uint16_t controls[3],
                       uint32_t *victim, uint32_t *live);
int k93_data_gc_begin(const uint8_t *checkpoint, size_t bytes, uint32_t start,
                      const uint16_t controls[3], uint32_t victim, struct k93_clean_update *out);
int k93_data_gc_move(struct k93_clean_update *out, uint32_t victim, uint32_t lpn,
                     uint32_t source_token, uint32_t index_token,
                     const uint8_t index_record[K93_CHECKPOINT_RECORD_BYTES],
                     const uint8_t source_record[K93_CHECKPOINT_RECORD_BYTES],
                     uint8_t dest_record[K93_CHECKPOINT_RECORD_BYTES]);
int k93_data_gc_index(struct k93_clean_update *out, uint32_t window, uint32_t index_token,
                      const uint8_t index_record[K93_CHECKPOINT_RECORD_BYTES],
                      const struct k93_data_move *moves, size_t count);
int k93_data_gc_finish_moves(struct k93_clean_update *out, uint32_t victim);
/* Begin again from the reloaded zero-live checkpoint. Publish the release
 * after verifying every page of the physical erase. */
int k93_data_gc_release(struct k93_clean_update *out, uint32_t victim);
#endif
