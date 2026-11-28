// SPDX-License-Identifier: GPL-2.0-only
/* Shared K93 PPN program DMA/controller ownership, submission and handoff.
 * Include only in a single translation unit per hardware-owning module. */
#include <crypto/sha2.h>
#include <linux/firmware.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/irqdomain.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/unaligned.h>
#include "../dma-one/buffers.h"
#include "../k93_scratch_program.h"

#define FMI_BASE 0x31200000u
#define FMI_SIZE 0x100000u
#define CDMA_BASE 0x37000000u
#define IDLE_GATES 0xfffffe18u

static const u8 *payload_bytes(void);

static struct device *dev;
static unsigned opened, irq[4];
static bool requested_irq[4];

#ifdef K93_GROUP_OWNER_SAMPLES
struct program_lane {
    struct k93_scratch_program program;
    struct k93_dma_buffers buffers;
    unsigned saved[2][4], snapshot_valid, modified, started, recovered_stopped;
    bool status_submitted, status_acked;
    u64 start_ns, submit_time_ns, ack_time_ns;
};
static struct program_lane lanes[2];
#define TX_MEMBER(member) (lanes[target.bus].member)
#else
static struct k93_scratch_program program;
static struct k93_dma_buffers buffers;
static unsigned saved[2][4], snapshot_valid, modified, started, recovered_stopped;
static bool status_submitted, status_acked;
#define TX_MEMBER(member) member
#endif

struct window {
    unsigned start, size;
    void __iomem *base;
    struct resource *claim;
};

static struct window windows[] = {
    {FMI_BASE, FMI_SIZE}, {FMI_BASE + FMI_SIZE, FMI_SIZE},
    {CDMA_BASE, 0x14}, {0x37005000, 0x1000}, {0x37006000, 0x1000},
    {0x37007000, 0x1000}, {0x37008000, 0x1000},
    {0x3f10107c, 4}, {0x3f1010c4, 16}, {0x3f1000b8, 4},
    {0x3f100044, 4}, {0x3f100010, 4}, {0x3f100018, 4}, {0x3f100020, 4}
};

static const struct { unsigned win, offset, want; } clocks[] = {
    {7, 0, 0x300}, {8, 0, 0x2ff}, {8, 4, 0x2ff}, {8, 8, 0x2ff},
    {8, 12, 0x2ff}, {9, 0, 0x30000001}, {10, 0, 0xa0000006},
    {11, 0, 0xa0018642}, {12, 0, 0xa0010559}, {13, 0, 0x40000000}
};

static int idle_bus(unsigned bus)
{
    void __iomem *regs = windows[bus].base;
    return !readl(regs + 4) && !readl(regs + 0x4000c) &&
        !(readl(regs + 0xc0004) & 63) && !(readl(regs + 0xc0018) & 63);
}

/* These are passive reads while both FMI windows are held. The last clock
 * read orders the sample before the next program or DMA operation. */
static inline u32 owner_sample(void __iomem *reg)
{
#ifdef K93_GROUP_OWNER_SAMPLES
    return readl_relaxed(reg);
#else
    return readl(reg);
#endif
}

static bool peer_owned(unsigned bus)
{
    void __iomem *peer = windows[bus].base;
#ifdef K93_GROUP_OWNER_SAMPLES
    const struct program_lane *lane = &lanes[bus];
    unsigned gates = 3u << (5 + 2 * bus);
    if (lane->buffers.retained) {
        unsigned control = owner_sample(peer + 4);
        unsigned irq_value = owner_sample(peer + 0xc0020);
        /* The sole volume owner has submitted both DMA channels and the
         * status instruction. Only the measured post-submit states qualify. */
        return lane->status_submitted && !lane->status_acked &&
            lane->program.result == K93_SCRATCH_RUNNING &&
            lane->program.confirm_attempted && lane->started == 3 &&
            (opened & gates) == gates && (control == 0x1104 ||
            control == 0x1100 || control == 0x1000) &&
            (irq_value == 0x6c || irq_value == 0x6d) &&
            owner_sample(peer + 0x4000c) == 1 &&
            (owner_sample(peer + 0xc0004) & 63) <= 2 &&
            !(owner_sample(peer + 0xc0018) & 63);
    }
    if (opened & gates)
        return false;
#endif
    return !owner_sample(peer + 4) && !owner_sample(peer + 0x4000c) &&
        !(owner_sample(peer + 0xc0004) & 63) && !(owner_sample(peer + 0xc0018) & 63);
}

static int owned(void *arg, const struct k93_scratch_program *state)
{
    unsigned i;
    if (owner_sample(windows[2].base + 0x10) != (IDLE_GATES | opened) ||
        !peer_owned(target.bus ^ 1))
        return 0;
    for (i = 0; i + 1 < ARRAY_SIZE(clocks); ++i)
        if (owner_sample(windows[clocks[i].win].base + clocks[i].offset) != clocks[i].want)
            return 0;
    return readl(windows[clocks[i].win].base + clocks[i].offset) == clocks[i].want;
}

static u64 now(void *arg)
{
    return ktime_to_us(ktime_get());
}

static int claim_windows(void)
{
    unsigned i;
    for (i = 0; i < ARRAY_SIZE(windows); ++i) {
        struct window *w = &windows[i];
        w->claim = request_mem_region(w->start, w->size, NAME);
        if (!w->claim)
            return -EBUSY;
        w->base = ioremap(w->start, w->size);
        if (!w->base)
            return -ENOMEM;
    }
    return 0;
}

static irqreturn_t dormant(int n, void *arg)
{
    return IRQ_NONE;
}

static int claim_bus_irqs(unsigned bus)
{
    struct device_node *node;
    struct irq_domain *domain;
    unsigned i;
    if (bus >= 2)
        return -EINVAL;
    node = of_find_compatible_node(NULL, NULL, "aic,1");
    if (!node)
        return -ENODEV;
    domain = irq_find_host(node);
    of_node_put(node);
    if (!domain)
        return -ENODEV;
    for (i = 2 * bus; i < 2 * bus + 2; ++i) {
        unsigned line = 55 + i;
        int err;
        if (irq_find_mapping(domain, line))
            return -EBUSY;
        irq[i] = irq_create_mapping(domain, line);
        if (!irq[i])
            return -ENODEV;
        err = request_irq(irq[i], dormant, IRQF_NO_AUTOEN, NAME, irq);
        if (err)
            return err;
        requested_irq[i] = true;
    }
    return 0;
}

static inline int claim_irqs(void)
{
    return claim_bus_irqs(target.bus);
}

#include "channel_io.inc"

static const struct k93_scratch_ops ops = { now, prepare, owned, rd, wr };

static int finish_controller(void)
{
    unsigned slot;
    void __iomem *fmi = windows[target.bus].base;
    u64 stop = now(NULL) + 100000;
    if (!TX_MEMBER(started)) {
        /* Only RAM and registers have been staged. Require independent
         * stopped snapshots before restoring any channel used in staging. */
        for (slot = 0; slot < 2; ++slot) {
            unsigned mask = 1u << (5 + 2 * target.bus + slot);
            void __iomem *ch = windows[3 + 2 * target.bus + slot].base;
            if (!(opened & mask))
                continue;
            if (!owned(NULL, &TX_MEMBER(program)) || readl(ch) != 0x20000 ||
                readl(ch) != 0x20000 || !gate(slot, false))
                return 0;
        }
    }
    /* 0x09000000 releases CE asynchronously. Wait for both queues and CE
     * before the documented controller STOP/disable handoff. */
    do {
        if ((opened & (3u << (5 + 2 * target.bus))) || !owned(NULL, &TX_MEMBER(program)))
            return 0;
        if (!(readl(fmi + 0xc0004) & 63) && !(readl(fmi + 0xc0018) & 63) &&
            !readl(fmi + 0x4000c)) {
            writel(6, fmi + 4);
            writel(0, fmi + 4);
            return idle_bus(target.bus) && owned(NULL, &TX_MEMBER(program));
        }
        cpu_relax();
    } while (now(NULL) < stop);
    return 0;
}

static void release_program_irqs(void)
{
    int i;
    for (i = ARRAY_SIZE(irq) - 1; i >= 0; --i) {
        if (requested_irq[i])
            free_irq(irq[i], irq);
        if (irq[i])
            irq_dispose_mapping(irq[i]);
        irq[i] = 0;
        requested_irq[i] = false;
    }
}

static void release_program_hardware(void)
{
    int i;
    release_program_irqs();
    for (i = ARRAY_SIZE(windows) - 1; i >= 0; --i) {
        if (windows[i].base)
            iounmap(windows[i].base);
        if (windows[i].claim)
            release_mem_region(windows[i].start, windows[i].size);
        windows[i].base = NULL;
        windows[i].claim = NULL;
    }
    if (dev) {
#ifdef K93_GROUP_OWNER_SAMPLES
        for (i = 0; i < ARRAY_SIZE(lanes); ++i)
            WARN_ON(k93_dma_buffers_release(&lanes[i].buffers));
#else
        WARN_ON(k93_dma_buffers_release(&buffers));
#endif
        root_device_unregister(dev);
        dev = NULL;
    }
}

