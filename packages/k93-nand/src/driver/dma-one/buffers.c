// SPDX-License-Identifier: GPL-2.0-only
#include <linux/errno.h>
#include <linux/string.h>
#include "buffers.h"

static bool valid(const struct k93_dma_allocation *a)
{
    return a->cpu && a->dma && a->dma <= U32_MAX &&
           a->size && a->size - 1 <= U32_MAX - a->dma;
}

static bool overlap(const struct k93_dma_allocation *a,
                    const struct k93_dma_allocation *b)
{
    return (u64)a->dma < (u64)b->dma + b->size &&
           (u64)b->dma < (u64)a->dma + a->size;
}

int k93_dma_buffers_release(struct k93_dma_buffers *b)
{
    struct k93_dma_allocation *a[] = {
        &b->main, &b->metadata, &b->descriptors[0], &b->descriptors[1]
    };
    unsigned int i;
    if (b->retained) return -EBUSY;
    for (i = 0; i < ARRAY_SIZE(a); ++i) {
        if (a[i]->cpu) dma_free_coherent(b->dev, a[i]->size, a[i]->cpu, a[i]->dma);
        memset(a[i], 0, sizeof(*a[i]));
    }
    b->dev = NULL;
    return 0;
}

static int alloc_buffers(struct k93_dma_buffers *b, struct device *dev, bool transmit, unsigned bus)
{
    struct k93_dma_allocation *a[] = {
        &b->main, &b->metadata, &b->descriptors[0], &b->descriptors[1]
    };
    const size_t sizes[] = {8192, 16, 4096, 4096};
    unsigned int i, j;
    int ret = -ENOMEM;
    if (!dev || b->dev || b->retained || bus > 1) return -EINVAL;
    for (i = 0; i < ARRAY_SIZE(a); ++i) if (a[i]->cpu) return -EINVAL;
    b->dev = dev;
    for (i = 0; i < ARRAY_SIZE(a); ++i) {
        a[i]->size = sizes[i];
        a[i]->cpu = dma_alloc_coherent(dev, sizes[i], &a[i]->dma, GFP_KERNEL);
        if (!a[i]->cpu) goto fail;
        if (!valid(a[i])) { ret = -ERANGE; goto fail; }
        for (j = 0; j < i; ++j)
            if (overlap(a[i], a[j])) { ret = -EINVAL; goto fail; }
        memset(a[i]->cpu, 0xa5, a[i]->size);
    }
    if (transmit) {
        if (!k93_dma_plan_program(b->plans, 0, b->main.dma, b->metadata.dma,
                                  b->descriptors[0].dma, b->descriptors[1].dma)) {
            ret = -EINVAL;
            goto fail;
        }
    } else if (!k93_dma_plan_receive_pair(b->plans, bus, b->main.dma, b->metadata.dma,
                                          b->descriptors[0].dma, b->descriptors[1].dma)) {
        ret = -EINVAL;
        goto fail;
    }
    for (i = 0; i < 2; ++i)
        memcpy(b->descriptors[i].cpu, b->plans[i].descriptors, 4096);
    /* Coherent allocation does not replace descriptor publication ordering. */
    dma_wmb();
    return 0;
fail:
    k93_dma_buffers_release(b);
    return ret;
}

int k93_dma_buffers_alloc(struct k93_dma_buffers *b, struct device *dev)
{
    return alloc_buffers(b, dev, false, 0);
}

int k93_dma_buffers_alloc_receive(struct k93_dma_buffers *b, struct device *dev, unsigned bus)
{
    return alloc_buffers(b, dev, false, bus);
}

int k93_dma_buffers_alloc_program(struct k93_dma_buffers *b, struct device *dev)
{
    return alloc_buffers(b, dev, true, 0);
}
