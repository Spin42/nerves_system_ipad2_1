/* SPDX-License-Identifier: GPL-2.0-only */
/* The volume mutex and exclusive program owner cover both directions. A
 * receive reuses its bus's coherent buffers only while both lanes are idle. */
#include "../dma-one/control_guard.h"
#include "../dma-one/receive_registers.h"

static struct k93_dma_read rx;
static struct k93_dma_plan rx_plans[2];
static unsigned rx_idle_seen;

static int rx_held(void *unused, const struct k93_dma_read *s)
{
    void __iomem *fmi = windows[target.bus].base;
    unsigned control, event;
    if (opened != s->enabled_channels || !owned(NULL, &lanes[target.bus].program))
        return 0;
    control = readl(fmi + 4);
    event = !control && s->expected_control == 2 ? readl(fmi + 0xc) : 0;
    return k93_dma_control_matches(s->expected_control, s->dma_attempted, control, event, &rx_idle_seen) &&
        readl(fmi + 0x4000c) == s->expected_ce &&
        !(readl(fmi + 0xc0004) & 63) && !(readl(fmi + 0xc0018) & 63);
}

static int rx_read(void *unused, u32 address, u32 *value)
{
    unsigned fmi = windows[target.bus].start;
    unsigned first = 5 + 2 * target.bus;
    if (address == fmi + 0x40044 || address == fmi + 0xc || address == fmi + 0x40048)
        return rd(NULL, address, value);
    for (unsigned slot = 0; slot < 2; ++slot) {
        u32 base = CDMA_BASE + (first + slot) * 0x1000;
        if ((rx.enabled_channels & BIT(first + slot)) && (address == base || address == base + 12))
            return rd(NULL, address, value);
    }
    return 0;
}

/* The channel reads the FIFO address back in its low 24-bit form. Validate
 * all four fields while stopped, before writing the DMA start register. */
static bool rx_channel_ready(unsigned slot)
{
    const struct k93_dma_write *writes = rx_plans[slot].writes;
    u32 got;
    for (unsigned i = 2; i <= 5; ++i) {
        u32 expected = i == 3 ? writes[i].value & 0xffffff : writes[i].value;
        if (!rd(NULL, writes[i].address, &got) || got != expected)
            return false;
    }
    return rd(NULL, writes[1].address, &got) && got == 0x20000;
}

static int rx_write(void *unused, u32 address, u32 value)
{
    unsigned fmi = windows[target.bus].start;
    unsigned first = 5 + 2 * target.bus;
    for (unsigned slot = 0; slot < 2; ++slot) {
        u32 bit = BIT(first + slot), base = CDMA_BASE + (first + slot) * 0x1000;
        if (value == bit && (address == CDMA_BASE || address == CDMA_BASE + 8))
            return channel_gate(slot, address == CDMA_BASE, rx.stopped_channels);
        if (address >= base && address < base + 0x1000)
            return (rx.enabled_channels & bit) &&
                k93_rx_channel_store(&rx_plans[slot], base, address, value) &&
                (address != base || value != 0x021c0009 || rx_channel_ready(slot)) &&
                wr(NULL, address, value);
    }
    return address >= fmi && address < fmi + FMI_SIZE &&
        k93_rx_fmi_store(address - fmi, value, rx.row) && wr(NULL, address, value);
}

static int rx_preflight(void *unused, const struct k93_dma_plan plans[2])
{
    const struct k93_dma_buffers *b = &lanes[target.bus].buffers;
    if (plans != rx_plans || !b->retained || !rx_held(NULL, &rx))
        return 0;
    if (!requested_irq[2 * target.bus] || !requested_irq[2 * target.bus + 1])
        return 0;
    memset(b->metadata.cpu, 0xff, 16);
    for (unsigned i = 0; i < 2; ++i)
        memcpy(b->descriptors[i].cpu, plans[i].descriptors, 4096);
    dma_wmb();
    for (unsigned i = 0; i < 2; ++i)
        if (memcmp(b->descriptors[i].cpu, plans[i].descriptors, 4096))
            return 0;
    return 1;
}

static const struct k93_dma_read_ops rx_ops = {now, rx_held, rx_read, rx_write, rx_preflight};

int k93_linux_receive(unsigned bank, unsigned block, unsigned page, u8 *main, u8 *meta)
{
    struct nw_location loc = {.bank=bank, .bus=bank%2, .block=block, .page=page};
    struct program_lane *lane;
    struct k93_dma_buffers *b;
    bool success;
    if (!main || !meta || bank >= 4 || !k93_ppn_encode_row(bank/2,block,page,0,&loc.row) ||
        !transport_free())
        return -EIO;
    target = loc;
    lane = &lanes[loc.bus];
    b = &lane->buffers;
    if (!k93_dma_plan_receive_pair(rx_plans, loc.bus, b->main.dma, b->metadata.dma,
                                   b->descriptors[0].dma, b->descriptors[1].dma))
        return -EIO;
    rx = (struct k93_dma_read){};
    rx_idle_seen = 0;
    lane->started = lane->modified = lane->snapshot_valid = 0;
    __module_get(THIS_MODULE);
    b->retained = true;
    k93_dma_read_on_bus(&rx,loc.bus,bank/2,block,page,0,rx_plans,10000000,&rx_ops,NULL);
    success = rx.result == K93_PIO_RAW_UNVERIFIED && rx.bytes == 8208 && rx.status == 0x40 &&
        rx_idle_seen && rx.dma_attempted == 3 && rx.completed_channels == 3 &&
        rx.stopped_channels == 3 && !rx.enabled_channels && !rx.expected_control && !rx.expected_ce &&
        k93_dma_stopped_snapshot(rx.csr[0],rx.remaining[0]) &&
        k93_dma_stopped_snapshot(rx.csr[1],rx.remaining[1]) && rx_held(NULL, &rx);
    if (!success && rx.attempted) {
        pr_err(NAME ": retaining DMA read bus=%u row=%#x result=%u last=%#x gates=%#x\n",
               loc.bus, loc.row, rx.result, rx.last_reg, opened);
        return -EBUSY;
    }
    if (success) {
        dma_rmb();
        memcpy(main,b->main.cpu,8192);
        memcpy(meta,b->metadata.cpu,16);
    }
    b->retained = false;
    module_put(THIS_MODULE);
    return success ? 0 : -EIO;
}
