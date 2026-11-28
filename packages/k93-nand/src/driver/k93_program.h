/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_PROGRAM_H
#define K93_PROGRAM_H
#include "storage-ro/vfl_map.h"
#ifndef __KERNEL__
#include <stddef.h>
#endif

/* Logical data page already in the whole-disk byte representation. The caller
 * supplies an allocated MLC data slot, current global counter and observed
 * request flags. Preparing bytes neither reserves the slot nor advances state.
 * The output is caller-owned (over 8 KiB, never allocate on a kernel stack).
 * Input and output must be disjoint. Failure leaves output untouched. */
struct k93_program_page {
    uint32_t bus, row;
    uint8_t main[8192], metadata[16];
};

int k93_prepare_data_program(const struct k93_vfl_map *map, uint32_t token,
                             uint32_t lpn, uint64_t counter, uint32_t flags,
                             const uint8_t *data, size_t length,
                             struct k93_program_page *out);

/* Offline candidate for a selected clean K93 checkpoint with ten 8208-byte
 * main+metadata records. The caller verifies an erased control tail, data
 * slot, and GC admission. This routine neither reserves nor programs a page. */
int k93_prepare_clean_append(const struct k93_vfl_map *map,
                             const uint8_t *checkpoint, size_t checkpoint_bytes,
                             uint32_t lpn, const uint8_t *data, size_t length,
                             uint32_t *token, struct k93_program_page *out);

#define K93_CHECKPOINT_RECORD_BYTES 8208
struct k93_clean_update {
    uint32_t marker_token, data_token, index_token, checkpoint_token;
    struct k93_program_page data;
    uint8_t marker[K93_CHECKPOINT_RECORD_BYTES], index[K93_CHECKPOINT_RECORD_BYTES];
    uint8_t checkpoint[10][K93_CHECKPOINT_RECORD_BYTES];
};

/* Prepare all records for a one-page replacement in already-open blocks.
 * Caller verifies the current clean checkpoint, available slots, source
 * index, and absence of GC. Allocate output off-stack, disjoint from inputs. */
int k93_prepare_clean_update(const struct k93_vfl_map *map,
                             const uint8_t *checkpoint, size_t checkpoint_bytes,
                             uint32_t start, uint32_t lpn, uint32_t old_index,
                             const uint8_t *index, size_t index_bytes,
                             const uint8_t *payload, size_t length,
                             struct k93_clean_update *out);
/* As above, with the current three VFL control blocks in their on-media order.
 * At offset 1012 the returned checkpoint starts in the next ring member.
 * The caller must qualify, erase and verify the destination before publishing. */
int k93_prepare_partition_update(const struct k93_vfl_map *map,
                                 const uint8_t *checkpoint, size_t checkpoint_bytes,
                                 uint32_t start, uint32_t lpn, uint32_t old_index,
                                 const uint8_t *index, size_t index_bytes,
                                 const uint8_t *payload, size_t length,
                                 struct k93_clean_update *out, const uint16_t controls[3]);

enum k93_block_op {
    K93_APPEND_DATA, K93_APPEND_INDEX, K93_DATA_FOOTER, K93_INDEX_FOOTER,
    K93_ERASE_DATA, K93_ERASE_INDEX
};
struct k93_block_action {
    uint32_t kind, token;
};
struct k93_block_actions {
    uint32_t count;
    struct k93_block_action ops[6];
    uint8_t data_footer[K93_CHECKPOINT_RECORD_BYTES];
    uint8_t index_footer[K93_CHECKPOINT_RECORD_BYTES];
};
/* Explicit actions between the dirty marker and control-block publication.
 * Erase tokens address slot zero. Caller owns and independently qualifies
 * each destination before issuing the first operation. */
int k93_prepare_volume_update(const struct k93_vfl_map *map,
                              const uint8_t *checkpoint, size_t checkpoint_bytes,
                              uint32_t start, uint32_t lpn, uint32_t old_index,
                              const uint8_t *index, size_t index_bytes,
                              const uint8_t *payload, size_t length,
                              struct k93_clean_update *out, const uint16_t controls[3],
                              struct k93_block_actions *actions);
/* Plan one append in a new index block after a confirmed unallocated-tail fault. */
int k93_prepare_index_tail_update(const struct k93_vfl_map *map,
                              const uint8_t *checkpoint, size_t checkpoint_bytes,
                              uint32_t start, uint32_t lpn, uint32_t old_index,
                              const uint8_t *index, size_t index_bytes,
                              const uint8_t *payload, size_t length,
                              struct k93_clean_update *out, const uint16_t controls[3],
                              struct k93_block_actions *actions, uint32_t rejected_index);
int k93_extend_volume_update(const struct k93_vfl_map *map,
                             struct k93_clean_update *out, uint32_t lpn,
                             const uint8_t *bytes, struct k93_program_page *next);
/* Append the first data page for another mapping window in a staged batch.
 * The caller saves the previous index record before switching windows.
 * Both destination tokens must be the next slots in the same open blocks. */
int k93_batch_next_index(const struct k93_vfl_map *map, struct k93_clean_update *out,
                         uint32_t lpn, uint32_t old_index, const uint8_t *source_index,
                         uint32_t data_token, uint32_t index_token,
                         const uint8_t *payload, struct k93_program_page *record);
#endif
