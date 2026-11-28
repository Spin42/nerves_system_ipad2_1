/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_DMA_READ_H
#define K93_DMA_READ_H
#include "k93_pio.h"
#include "k93_dma_plan.h"
/* Reuse PIO diagnostic outcome vocabulary, never a verified-data verdict. */
struct k93_dma_read {
    enum k93_pio_result result;
    uint32_t bytes, last_reg, last_value, row, bus;
    uint64_t last_time, deadline;
    uint8_t status, attempted, last_read_valid;
    uint32_t expected_control, expected_ce, enabled_channels;
    uint32_t dma_attempted, completed_channels, stopped_channels;
    uint32_t csr[2], remaining[2];
};
struct k93_dma_read_ops {
    uint64_t (*now)(void *);
    int (*guard)(void *, const struct k93_dma_read *);
    int (*read)(void *, uint32_t physical_register, uint32_t *);
    int (*write)(void *, uint32_t physical_register, uint32_t);
    /* Pure validation of both plans, published coherent mappings and retention.
     * Must not access MMIO. Reject altered plans or overlapping mappings. */
    int (*preflight)(void *, const struct k93_dma_plan plans[2]);
};
/* Serial, fresh context; caller pins module and retains mappings before entry.
 * One overall deadline and finite polls. Any failure latches: no cleanup,
 * refill, retry or buffer release is inferred. Hardware callbacks must be
 * bounded; software cannot recover a stalled bus. Experimental composition of
 * the PIO command prefix and firmware DMA profile, not yet device validated.
 * Success permits a backend to apply dma_rmb and retain a diagnostic copy;
 * it does not establish physical page identity, payload integrity or global drain.
 */
enum k93_pio_result k93_dma_read_once(struct k93_dma_read *, uint32_t cau,
    uint32_t block, uint32_t page, uint32_t slc, const struct k93_dma_plan plans[2],
    uint64_t budget, const struct k93_dma_read_ops *, void *);
enum k93_pio_result k93_dma_read_on_bus(struct k93_dma_read *, uint32_t bus,
    uint32_t cau, uint32_t block, uint32_t page, uint32_t slc,
    const struct k93_dma_plan plans[2], uint64_t budget, const struct k93_dma_read_ops *, void *);
#endif
