/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_DMA_PLAN_H
#define K93_DMA_PLAN_H
#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/limits.h>
#ifndef UINT32_MAX
#define UINT32_MAX U32_MAX
#endif
#else
#include <stdint.h>
#endif

/* Pure encoders for untransformed, single-segment DMA.
 * No MMIO or allocation. Addresses must be independently validated DMA mappings.
 * Publish the descriptor page with the platform DMA barrier before executing
 * writes. This plan does not prove ownership, completion, or safe reclamation.
 */
struct k93_dma_write { uint32_t address, value; };
/* Fixed bus-0 FIFO addresses as exposed by stopped K93 channels 5 and 6. */
static inline uint32_t k93_tx_fifo_readback(unsigned slot)
{
    return slot == 0 ? 0x00200014u : 0x00200018u;
}
struct k93_dma_plan {
    uint8_t descriptors[4096];
    struct k93_dma_write writes[7];
};
/* channel 5: 8192 main bytes; channel 6: 16 metadata bytes. Descriptor mapping
 * must be 32-byte aligned and disjoint from the payload. Failure leaves out
 * unchanged. Caller must also reject overlap between different channel mappings.
 */
int k93_dma_plan_receive(struct k93_dma_plan *out, uint32_t channel,
                         uint32_t payload, uint32_t descriptors);

/* Receive main and metadata on the selected bus. Validate all four mappings
 * together before emitting either descriptor or channel setup. */
int k93_dma_plan_receive_pair(struct k93_dma_plan out[2], uint32_t bus,
                              uint32_t main, uint32_t metadata,
                              uint32_t main_desc, uint32_t metadata_desc);

/* Prepare both transmit channels for one K93 program. Caller supplies four
 * already-mapped, disjoint DMA ranges. On success out[0] describes main and
 * out[1] metadata. Failure leaves both plans untouched. These large output
 * records require caller-owned storage outside the kernel stack. */
int k93_dma_plan_program(struct k93_dma_plan out[2], uint32_t bus,
                         uint32_t main, uint32_t metadata,
                         uint32_t main_desc, uint32_t metadata_desc);

enum k93_dma_event {
    K93_DMA_WAIT, K93_DMA_FAULT, K93_DMA_PARTIAL, K93_DMA_EVENT_COMPLETE
};
/* Classify one admitted single-segment receive snapshot, with no software
 * segments remaining. An event is NOT a drain proof or permission to free RAM.
 * Error bits fail closed even if firmware interrupt dispatch bits are absent.
 * PARTIAL is terminal for this one-attempt reader: never refill or restart.
 */
enum k93_dma_event k93_dma_receive_event(uint32_t csr, uint32_t remaining);
/* Separate conservative stopped/zero-count observation, consistent with the
 * prior live stopped-channel probes. It does not prove transfer completion,
 * exclusive ownership, or a stable/global drain. */
int k93_dma_stopped_snapshot(uint32_t csr, uint32_t remaining);
#endif
