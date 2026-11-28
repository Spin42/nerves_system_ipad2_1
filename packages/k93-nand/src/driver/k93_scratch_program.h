/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_SCRATCH_PROGRAM_H
#define K93_SCRATCH_PROGRAM_H

#include "k93_dma_plan.h"
#include "k93_scratch_sequencer.h"

/* The sole supported request is K93 / 020076P, bus 0, CE0, CAU0, MLC,
 * block 1969 page 0. The transport takes no caller-supplied NAND address. */
#define K93_SCRATCH_BLOCK 1969u
#define K93_SCRATCH_CLOCK_KHZ K93_SEQ_CLOCK_KHZ

enum k93_scratch_result {
    K93_SCRATCH_FRESH, K93_SCRATCH_RUNNING, K93_SCRATCH_REJECTED,
    K93_SCRATCH_LOST_OWNER, K93_SCRATCH_TIMEOUT, K93_SCRATCH_IO_ERROR,
    K93_SCRATCH_IRQ_FAULT, K93_SCRATCH_STATUS_ERROR, K93_SCRATCH_DMA_ERROR,
    K93_SCRATCH_COMPLETED_UNVERIFIED, K93_SCRATCH_MACROS_UNVERIFIED
};

struct k93_scratch_buffers {
    uint32_t main, metadata, main_desc, metadata_desc;
};

/* Allocate zeroed off-stack, pin until a separately verified drain. One
 * attempt per context. The caller serializes its entire lifetime. */
struct k93_scratch_program {
    enum k93_scratch_result result;
    uint32_t row, last_address, last_value, irq, dma_csr[2], dma_remaining[2];
    uint64_t last_time, deadline;
    unsigned dma_attempted, dma_completed, dma_stopped, mmio_attempted, confirm_attempted;
    unsigned status_valid;
    /* Live adapters request fresh W1C checks, explicit DMA STOP and support
     * for the observed 0x62 success status. Zero replays the native sequence. */
    unsigned hardware_handoff;
    uint8_t raw_status;
    enum k93_seq_result sequencer_result;
    struct k93_seq_observation sequencer;
    struct k93_dma_plan dma[2];
};

struct k93_scratch_ops {
    uint64_t (*now_us)(void *);
    /* No MMIO effects. Verify the physical preimage, persistent reservation,
     * restore contract, fresh 020076P identity, 171 MHz FMI clock, timing
     * and idle queues, exclusive bus and DMA ownership. Verify
     * retained DMA mappings, the two payloads and disjoint DMA resources.
     * Publish and sync both coherent descriptor pages and transmit buffers
     * before returning 1. It must never start either DMA channel. */
    int (*prepare)(void *, const struct k93_scratch_buffers *,
                   const struct k93_dma_plan plans[2]);
    /* Revalidate the held ownership through submission and completion. */
    int (*held)(void *, const struct k93_scratch_program *);
    int (*read32)(void *, uint32_t address, uint32_t *value);
    int (*write32)(void *, uint32_t address, uint32_t value);
};

/* Callback-backed transport core, with no live adapter. Each callback must
 * be bounded. Any error latches. Once MMIO is attempted the resources and
 * controller stay held on failure. Completion still needs independent physical
 * readback and drain; no retry, recovery feature commands or erase here. */
enum k93_scratch_result k93_scratch_program_once(struct k93_scratch_program *,
    const struct k93_scratch_buffers *, uint64_t budget_us,
    const struct k93_scratch_ops *, void *opaque);

#endif
