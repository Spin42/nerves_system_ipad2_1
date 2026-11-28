// SPDX-License-Identifier: GPL-2.0-only
#include "k93_dma_plan.h"

static void le32(uint8_t *p, uint32_t v)
{
    unsigned i;
    for (i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

struct dma_range {
    uint32_t start, size;
};

static int valid_range(struct dma_range range, uint32_t alignment)
{
    return range.start && !(range.start & (alignment - 1)) &&
           range.start <= UINT32_MAX - (range.size - 1);
}

static int overlap(struct dma_range a, struct dma_range b)
{
    return (uint64_t)a.start < (uint64_t)b.start + b.size &&
           (uint64_t)b.start < (uint64_t)a.start + a.size;
}

static void encode_plan(struct k93_dma_plan *p, uint32_t channel,
                        uint32_t payload, uint32_t descriptors, int transmit)
{
    uint32_t port = channel - 5;
    uint32_t main = !(port & 1);
    uint32_t count = main ? 8192 : 16;
    uint32_t config = (port << 16) | (main ? 0x58 : 0) | (transmit ? 2 : 0);
    uint32_t base = 0x37000000 + channel * 0x1000;
    uint32_t fifo = 0x31200014 + (port / 2) * 0x100000 + (port & 1) * 4;
    uint32_t slot;
    for (slot = 0; slot < sizeof(p->descriptors); ++slot) p->descriptors[slot] = 0;
    /* The firmware prelinks 32-byte slots and writes a zero flags sentinel in
     * the following slot even for one segment. Retain that following slot. */
    for (slot = 0; slot < 127; ++slot)
        le32(p->descriptors + slot * 32, descriptors + (slot + 1) * 32);
    le32(p->descriptors + 4, transmit ? 0x103 : 0x02000103);
    le32(p->descriptors + 8, payload);
    le32(p->descriptors + 12, count);
    p->writes[0] = (struct k93_dma_write){0x37000000, 1u << channel};
    p->writes[1] = (struct k93_dma_write){base, 2};
    p->writes[2] = (struct k93_dma_write){base + 4, config};
    p->writes[3] = (struct k93_dma_write){base + 8, fifo};
    p->writes[4] = (struct k93_dma_write){base + 12, count};
    p->writes[5] = (struct k93_dma_write){base + 20, descriptors};
    p->writes[6] = (struct k93_dma_write){base, 0x021c0009};
}

int k93_dma_plan_receive(struct k93_dma_plan *out, uint32_t channel,
                         uint32_t payload, uint32_t descriptors)
{
    struct dma_range data = {payload, channel == 5 ? 8192 : 16};
    struct dma_range desc = {descriptors, 4096};

    if (!out || (channel != 5 && channel != 6) ||
        !valid_range(data, channel == 5 ? 4 : 1) ||
        !valid_range(desc, 32) || overlap(data, desc))
        return 0;
    encode_plan(out, channel, payload, descriptors, 0);
    return 1;
}

static int plan_pair(struct k93_dma_plan out[2], uint32_t bus, uint32_t main,
                     uint32_t metadata, uint32_t main_desc, uint32_t metadata_desc,
                     int transmit)
{
    struct dma_range ranges[] = {{main, 8192}, {metadata, 16},
                                 {main_desc, 4096}, {metadata_desc, 4096}};
    const uint32_t alignments[] = {4, 1, 32, 32};
    unsigned int i, j;

    if (!out || bus > 1)
        return 0;
    for (i = 0; i < 4; ++i) {
        if (!valid_range(ranges[i], alignments[i]))
            return 0;
        for (j = 0; j < i; ++j)
            if (overlap(ranges[i], ranges[j]))
                return 0;
    }
    encode_plan(&out[0], 5 + 2 * bus, main, main_desc, transmit);
    encode_plan(&out[1], 6 + 2 * bus, metadata, metadata_desc, transmit);
    return 1;
}

int k93_dma_plan_receive_pair(struct k93_dma_plan out[2], uint32_t bus,
                              uint32_t main, uint32_t metadata,
                              uint32_t main_desc, uint32_t metadata_desc)
{
    return plan_pair(out, bus, main, metadata, main_desc, metadata_desc, 0);
}

int k93_dma_plan_program(struct k93_dma_plan out[2], uint32_t bus, uint32_t main,
                         uint32_t metadata, uint32_t main_desc, uint32_t metadata_desc)
{
    return plan_pair(out, bus, main, metadata, main_desc, metadata_desc, 1);
}

enum k93_dma_event k93_dma_receive_event(uint32_t csr, uint32_t remaining)
{
    if (csr & 0x140000) return K93_DMA_FAULT;
    if ((csr & 0x80008) != 0x80008) return K93_DMA_WAIT;
    return remaining ? K93_DMA_PARTIAL : K93_DMA_EVENT_COMPLETE;
}

int k93_dma_stopped_snapshot(uint32_t csr, uint32_t remaining)
{
    return !remaining && !(csr & 0x140000) && (csr & 0x30000) == 0x20000;
}
