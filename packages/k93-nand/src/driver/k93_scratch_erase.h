/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_SCRATCH_ERASE_H
#define K93_SCRATCH_ERASE_H
#include "storage-ro/physical_result.h"

#define K93_SCRATCH_BLOCK 1969u
#define K93_SCRATCH_MLC_PAGES (3u * 256u)
#define K93_SCRATCH_SLC_PAGES (3u * 128u)
#define K93_SCRATCH_SURVEY_PAGES (K93_SCRATCH_MLC_PAGES + K93_SCRATCH_SLC_PAGES)

enum k93_restore_phase {
    K93_RESTORE_CHECK_PROGRAM,   /* fresh state, supplied post-program capture */
    K93_RESTORE_ERASE_READY,
    K93_RESTORE_ERASE_STARTED,
    K93_RESTORE_CHECK_ERASED,
    K93_RESTORE_CONTENTS_MATCH,
    K93_RESTORE_FAILED
};

struct k93_scratch_restore {
    enum k93_restore_phase phase;
    uint32_t pages;
    uint8_t wait_status, operation_status, samples;
    uint8_t erase_submitted;
};

/* Supply pages in the original survey order, bank 0 blocks 1968..1970,
 * MLC rows 0..255 followed by SLC rows 0..127 for the same three blocks.
 * SLC data inside the programmed block may reflect the same physical cells.
 * programmed_image is the complete on-wire page 0 expected
 * at 1969 in CHECK_PROGRAM. Other pages must match the historical FF/49
 * baseline. The caller binds both captures and program data to its durable
 * session/boot identity and verifies the controller state after each read. */
int k93_scratch_observe(struct k93_scratch_restore *, uint32_t bank, uint32_t block,
                        uint32_t page, uint32_t slc, const struct k93_pio *,
                        const uint8_t *raw, size_t length, int idle_verified,
                        const uint8_t *programmed_image);

struct k93_erase_ops {
    /* Caller serializes the entire operation and supplies the monotonic timer.
     * guard must include persistent target reservation, exact 020076P profile,
     * valid power/timing, controller-level exclusive ownership and pinned bus 0
     * mapping. No callback may block past the supplied deadline. */
    uint64_t (*now)(void *);
    int (*guard)(void *, const struct k93_scratch_restore *);
    int (*read)(void *, uint32_t offset, uint32_t *value);
    int (*write)(void *, uint32_t offset, uint32_t value);
    /* Wait for/acknowledge this request's new 0x100 interrupt. A stale signal
     * is not sufficient. The captured firmware calls its scheduler here. */
    int (*wait_status_irq)(void *, uint64_t deadline);
};

/* Exactly one MLC erase at bank 0 block 1969. No address arguments, reset,
 * fallback, retry or implicit controller release. A failed submission may have
 * changed NAND. Keep device ownership on every failure. A successful return
 * requires both status samples; read back all 1,152 views to verify contents. */
int k93_scratch_erase(struct k93_scratch_restore *, const struct k93_erase_ops *,
                      void *context, uint64_t budget_us);
/* The 0x4040 comparator requires the ready bit. Either 0x10 latches native
 * recovery. Final 0x01 or 0x04 reports media failure to VFL and still allows
 * nondestructive readback after native exit and verified controller idle. */
enum k93_erase_terminal { K93_ERASE_UNCERTAIN, K93_ERASE_MEDIA_FLAGGED, K93_ERASE_NO_MEDIA_ERROR };
enum k93_erase_terminal k93_scratch_erase_terminal(uint8_t wait, uint8_t operation);

/* One status-only completion check on a previously accepted erase. The caller
 * must hold CE, confirm the erase command phase and publish no second erase. */
int k93_scratch_erase_check(struct k93_scratch_restore *, const struct k93_erase_ops *,
                            void *context, uint64_t budget_us);
#endif
