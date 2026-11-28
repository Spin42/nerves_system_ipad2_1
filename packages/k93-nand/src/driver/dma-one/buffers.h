/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_DMA_BUFFERS_H
#define K93_DMA_BUFFERS_H
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include "../k93_dma_plan.h"

struct k93_dma_allocation {
    void *cpu;
    dma_addr_t dma;
    size_t size;
};
struct k93_dma_buffers {
    struct device *dev;
    struct k93_dma_allocation main, metadata, descriptors[2];
    struct k93_dma_plan plans[2];
    bool retained;
};
/* Fresh zeroed context only. No MMIO, submission or channel enabling. */
int k93_dma_buffers_alloc(struct k93_dma_buffers *, struct device *);
int k93_dma_buffers_alloc_receive(struct k93_dma_buffers *, struct device *, unsigned bus);
int k93_dma_buffers_alloc_program(struct k93_dma_buffers *, struct device *);
/* Release only before admission. Caller serializes all calls and must pin the
 * module BEFORE setting retained and BEFORE the first hardware access. */
int k93_dma_buffers_release(struct k93_dma_buffers *);
#endif
