/* SPDX-License-Identifier: GPL-2.0-only */
static int prepare(void *arg, const struct k93_scratch_buffers *a,
                   const struct k93_dma_plan plans[2])
{
    const u8 *data = payload_bytes();
    unsigned i;
    if (a->main != TX_MEMBER(buffers).main.dma || a->metadata != TX_MEMBER(buffers).metadata.dma ||
        a->main_desc != TX_MEMBER(buffers).descriptors[0].dma || a->metadata_desc != TX_MEMBER(buffers).descriptors[1].dma ||
        !owned(NULL, &TX_MEMBER(program)) || !idle_bus(target.bus) ||
        readl(windows[target.bus].base + 0x40008) != 0x22020)
        return 0;
    memcpy(TX_MEMBER(buffers).main.cpu, data, 8192);
    memcpy(TX_MEMBER(buffers).metadata.cpu, data + 8192, 16);
    for (i = 0; i < 2; ++i)
        memcpy(TX_MEMBER(buffers).descriptors[i].cpu, plans[i].descriptors, 4096);
    dma_wmb();
    return 1;
}

/* The core can access only its selected controller and two claimed channels. */
static void __iomem *regptr(u32 addr)
{
    unsigned i;
    if (addr & 3)
        return NULL;
    for (i = 0; i <= 2; ++i) {
        const struct window *w = i ? &windows[2 + 2 * target.bus + i] : &windows[target.bus];
        if (addr >= w->start && addr - w->start <= w->size - 4)
            return w->base + (addr - w->start);
    }
    return NULL;
}

static int rd(void *arg, u32 addr, u32 *value)
{
    void __iomem *p = regptr(addr);
    if (!p)
        return 0;
    *value = readl(p);
    return 1;
}

static const unsigned fields[] = {4, 8, 12, 20};

static int channel_gate(unsigned slot, bool open, unsigned stopped)
{
    unsigned mask = 1u << (5 + 2 * target.bus + slot);
    unsigned fifo = FMI_BASE + target.bus * FMI_SIZE + 0x14 + 4 * slot;
    void __iomem *ch = windows[3 + 2 * target.bus + slot].base;
    unsigned i;
    if (open) {
        if (opened & mask)
            return 0;
        writel(mask, windows[2].base);
        opened |= mask;
        if (!owned(NULL, &TX_MEMBER(program)) || readl(ch) != 0x20000 || readl(ch + 12))
            return 0;
        for (i = 0; i < ARRAY_SIZE(fields); ++i)
            TX_MEMBER(saved)[slot][i] = readl(ch + fields[i]);
        TX_MEMBER(snapshot_valid) |= 1u << slot;
        /* A zero FIFO is the cold channel reset state. Preserve the bus port
         * using its full physical address if the prior owner used that port. */
        return !TX_MEMBER(saved)[slot][1] || TX_MEMBER(saved)[slot][1] == (fifo & 0xffffff);
    }
    if (!(opened & mask) || !(TX_MEMBER(snapshot_valid) & (1u << slot)) ||
        ((TX_MEMBER(started) & (1u << slot)) && !(stopped & (1u << slot))))
        return 0;
    for (i = 0; (TX_MEMBER(modified) & (1u << slot)) && i < ARRAY_SIZE(fields); ++i) {
        unsigned value = i == 1 && TX_MEMBER(saved)[slot][i] ? fifo : TX_MEMBER(saved)[slot][i];
        if (readl(ch) != 0x20000)
            return 0;
        writel(value, ch + fields[i]);
        if (readl(ch + fields[i]) != TX_MEMBER(saved)[slot][i])
            return 0;
    }
    if (readl(ch) != 0x20000 || readl(ch + 12))
        return 0;
    writel(mask, windows[2].base + 8);
    opened &= ~mask;
    return owned(NULL, &TX_MEMBER(program));
}

static int gate(unsigned slot, bool open)
{
    return channel_gate(slot, open, TX_MEMBER(program).dma_stopped | TX_MEMBER(recovered_stopped));
}

static int wr(void *arg, u32 addr, u32 value)
{
    void __iomem *p;
    if (addr == CDMA_BASE || addr == CDMA_BASE + 8) {
        unsigned first = 1u << (5 + 2 * target.bus);
        if (value != first && value != 2 * first)
            return 0;
        return gate(value != first, addr == CDMA_BASE);
    }
    p = regptr(addr);
    if (!p)
        return 0;
    if (addr >= CDMA_BASE) {
        unsigned slot = (addr >> 12 & 0xf) - (5 + 2 * target.bus);
        if (slot > 1 || !(opened & (1u << (5 + 2 * target.bus + slot))))
            return 0;
        TX_MEMBER(modified) |= 1u << slot;
        if ((addr & 0xfff) == 0 && value == 0x021c0009)
            TX_MEMBER(started) |= 1u << slot; /* Latch before the doorbell. */
    }
    writel(value, p);
    if (addr == windows[target.bus].start + 0xc0000 && value == 0x11000605) {
        TX_MEMBER(status_submitted) = true;
#ifdef K93_GROUP_OWNER_SAMPLES
        TX_MEMBER(submit_time_ns) = ktime_get_ns();
#endif
    }
    if (addr == windows[target.bus].start + 0xc0020 && value == 1) {
        TX_MEMBER(status_acked) = true;
#ifdef K93_GROUP_OWNER_SAMPLES
        TX_MEMBER(ack_time_ns) = ktime_get_ns();
#endif
    }
    return 1;
}

