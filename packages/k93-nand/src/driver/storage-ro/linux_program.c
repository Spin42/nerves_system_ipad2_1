// SPDX-License-Identifier: GPL-2.0-only
/* The partition's PIO reads and DMA writes use one owner for all windows. */
#include <linux/io.h>
#include "linux_program.h"

#define NAME "k93-linux-nand"
static struct nw_location target;
#define K93_GROUP_OWNER_SAMPLES
#include "../program-live/mmio.h"
static const u8 *payload;
struct k93_program_times k93_program_times;

static const u8 *payload_bytes(void)
{
    return payload;
}

void __iomem *k93_linux_register(unsigned address)
{
    unsigned i;
    for (i = 0; i < ARRAY_SIZE(windows); ++i) {
        const struct window *w = &windows[i];
        if (w->base && address >= w->start && address - w->start <= w->size - 4)
            return w->base + (address - w->start);
    }
    return NULL;
}

int k93_linux_hw_open(void)
{
    int err;
    dev = root_device_register(NAME);
    if (IS_ERR(dev)) {
        err = PTR_ERR(dev);
        dev = NULL;
        return err;
    }
    err = dma_coerce_mask_and_coherent(dev, DMA_BIT_MASK(32));
    for (unsigned bus = 0; !err && bus < ARRAY_SIZE(lanes); ++bus)
        err = k93_dma_buffers_alloc_program(&lanes[bus].buffers, dev);
    if (!err)
        err = claim_windows();
    /* Both buses remain exclusively owned, with their IRQs disabled, until
     * the volume closes. Partial admission unwinds in release_program_hardware. */
    for (unsigned bus = 0; !err && bus < 2; ++bus)
        err = claim_bus_irqs(bus);
    return err;
}

void k93_linux_hw_close(void)
{
    release_program_hardware();
}

/* The volume mutex serializes CPU access. Each active NAND bus keeps its
 * own mapped payload, descriptor pages and completion evidence. */
static void begin_page(const struct nw_location *where, const u8 *record)
{
    struct program_lane *lane = &lanes[where->bus];
    const struct k93_dma_buffers *b = &lane->buffers;
    const struct k93_scratch_buffers addresses = {
        b->main.dma, b->metadata.dma, b->descriptors[0].dma, b->descriptors[1].dma
    };
    target = *where;
    payload = record;
    memset(&lane->program, 0, sizeof(lane->program));
    lane->snapshot_valid = lane->modified = lane->started = lane->recovered_stopped = 0;
    lane->status_submitted = lane->status_acked = false;
    lane->start_ns = ktime_get_ns();
    __module_get(THIS_MODULE);
    lane->buffers.retained = true;
    k93_submit_page(&lane->program, where, &addresses, &ops);
}

static int end_page(const struct nw_location *where)
{
    struct program_lane *lane = &lanes[where->bus];
    struct k93_scratch_program *s = &lane->program;
    bool handed_off = false;
    target = *where;
    if (s->result == K93_SCRATCH_RUNNING)
        k93_finish_page(s, where, &ops);
    if (s->result == K93_SCRATCH_COMPLETED_UNVERIFIED ||
        (s->mmio_attempted && !lane->started && !s->confirm_attempted))
        handed_off = finish_controller();
    if (s->mmio_attempted && !handed_off) {
        pr_err(NAME ": retained bank=%u row=%#x result=%u last=%#x/%#x gates=%#x\n",
               where->bank, where->row, s->result, s->last_address, s->last_value, opened);
        return -EIO;
    }
    if (handed_off && s->result == K93_SCRATCH_COMPLETED_UNVERIFIED &&
        lane->status_submitted && lane->status_acked) {
        k93_program_times.setup_ns += lane->submit_time_ns - lane->start_ns;
        k93_program_times.status_ns += lane->ack_time_ns - lane->submit_time_ns;
        k93_program_times.finish_ns += ktime_get_ns() - lane->ack_time_ns;
    }
    lane->buffers.retained = false;
    module_put(THIS_MODULE);
    return handed_off && s->result == K93_SCRATCH_COMPLETED_UNVERIFIED ? 0 : -EIO;
}

static bool transport_free(void)
{
    return !opened && !lanes[0].buffers.retained && !lanes[1].buffers.retained;
}

#include "program_four.inc"

int k93_linux_program(const struct nw_location *where, const u8 *record)
{
    if (!nw_destination_valid(where) || !transport_free())
        return -EIO;
    begin_page(where, record);
    return end_page(where);
}

int k93_linux_program_pair(const struct nw_location where[2], const u8 *first, const u8 *second)
{
    int second_rc, first_rc;
    if (!nw_destination_valid(&where[0]) || !nw_destination_valid(&where[1]) ||
        where[0].bus == where[1].bus || !transport_free())
        return -EIO;
    begin_page(&where[0], first);
    if (lanes[where[0].bus].program.result != K93_SCRATCH_RUNNING)
        return end_page(&where[0]);
    begin_page(&where[1], second);
    /* Finish in reverse order so the peer stays in its known status-wait
     * state until the second controller releases CE and both DMA gates. */
    second_rc = end_page(&where[1]);
    if (lanes[where[1].bus].buffers.retained)
        return -EIO;
    first_rc = end_page(&where[0]);
    return second_rc || first_rc || !transport_free() ? -EIO : 0;
}

#include "linux_receive.inc"
