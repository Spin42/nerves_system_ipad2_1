/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_SCRATCH_SEQUENCER_H
#define K93_SCRATCH_SEQUENCER_H

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif

#define K93_SEQ_WORDS 44u
#define K93_SEQ_FIRST 0x312c1000u
#define K93_SEQ_CONTROL 0x31200004u
#define K93_SEQ_CLOCK_KHZ 171000u

enum k93_seq_result {
    K93_SEQ_INVALID, K93_SEQ_OWNER_LOST, K93_SEQ_IO_ERROR,
    K93_SEQ_UNAVAILABLE, K93_SEQ_MISMATCH, K93_SEQ_MATCH
};

struct k93_seq_observation {
    uint32_t initial_control, final_control;
    uint32_t words[K93_SEQ_WORDS];
    uint64_t mismatch_mask;
    unsigned words_read;
};

/* The caller holds the exact K93/020076P bus0 owner, power and clock through
 * the operation. All callbacks are bounded and return 1 on success. */
struct k93_seq_ops {
    int (*held)(void *);
    int (*read32)(void *, uint32_t address, uint32_t *value);
};

/* Read the native debug admission bit before any macro word and recheck it
 * afterwards. This interface has no write callback. */
enum k93_seq_result k93_seq_observe(struct k93_seq_observation *, uint32_t clock_khz,
                                   const struct k93_seq_ops *, void *);

/* Install into idle controller RAM. Caller must separately guarantee exclusive ownership,
 * idle sequencer and empty queues, including across the readback. On a
 * mismatch, replace exactly the 44 volatile macro words once and observe them
 * independently. A failed store may already have changed the controller.
 * Never invoke this routine as an automatic recovery or from the observer. */
enum k93_seq_result k93_seq_install(struct k93_seq_observation *,
    uint32_t clock_khz, const struct k93_seq_ops *,
    int (*store32)(void *, uint32_t, uint32_t), void *, unsigned *attempted);

#endif
