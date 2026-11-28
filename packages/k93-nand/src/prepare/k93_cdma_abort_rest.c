// SPDX-License-Identifier: GPL-2.0
/* Fixed channels 6-8 clock/abort/clock-off; no descriptor or NAND commands. */
#include <linux/module.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/of.h>
#include <linux/delay.h>
static const resource_size_t addresses[] = {
  0x3f10107c, 0x37000010, 0x3f1010c4, 0x3f1010c8, 0x3f1010cc, 0x3f1010d0,
  0x31200004, 0x3124000c, 0x31300004, 0x3134000c,
  0x37000000, 0x37000008,
  0x37006000, 0x3700600c, 0x37007000, 0x3700700c, 0x37008000, 0x3700800c
};
static int __init probe_init(void)
{
    void __iomem *regs[18] = {NULL};
    bool held[18] = {false};
    u32 guard[10], on, off, csr, dbr, again, bit;
    unsigned polls, completed = 0;
    int i, channel, ret = 0;
    if (!of_machine_is_compatible("apple,k93ap")) return -ENODEV;
    for (i = 0; i < 18; ++i) {
        if (!request_mem_region(addresses[i], 4, "k93-cdma-abort-rest")) { ret = -EBUSY; goto out; }
        held[i] = true;
        regs[i] = ioremap(addresses[i], 4);
        if (!regs[i]) { ret = -ENOMEM; goto out; }
    }
    pr_info("k93-cdma-abort-rest-v1: begin fixed channel 6-8 trial\n");
    for (channel = 6; channel <= 8; ++channel) {
        int idx = 12 + 2*(channel-6);
        for (i = 0; i < 10; ++i) guard[i] = readl(regs[i]);
        if ((guard[0] & 0xff) || (guard[1] & 0x1e0)) goto refused;
        for (i = 2; i < 6; ++i) if ((guard[i] & 0xff) != 0xff) goto refused;
        for (i = 6; i < 10; ++i) if (guard[i]) goto refused;
        pr_info("k93-cdma-abort-rest-v1: guarded channel=%d opening then immediate abort\n", channel);
        bit = 1u << channel;
        csr = dbr = again = ~0u;
        polls = 0;
        writel(bit, regs[10]);
        writel(2, regs[idx]);
        on = readl(regs[1]);
        if (on == (guard[1] | bit)) {
            for (polls = 1; polls <= 1000; ++polls) {
                csr = readl(regs[idx]);
                if ((csr & 0x30000) == 0x20000) break;
                udelay(1);
            }
            dbr = readl(regs[idx+1]);
            (void)readl(regs[1]);
            again = readl(regs[idx]);
        }
        writel(bit, regs[11]);
        off = readl(regs[1]);
        pr_info("k93-cdma-abort-rest-v1: channel=%d on=0x%08x csr=0x%08x dbr=0x%08x again=0x%08x polls=%u off=0x%08x\n",
                channel, on, csr, dbr, again, polls > 1000 ? 1000 : polls, off);
        if (on != (guard[1] | bit) || off != guard[1] ||
            csr != 0x20000 || again != 0x20000 || dbr != 0) goto done;
        ++completed;
    }
    goto done;
refused:
    pr_info("k93-cdma-abort-rest-v1: guard refused channel=%d; no writes to this channel\n", channel);
done:
    pr_info("k93-cdma-abort-rest-v1: value=complete accepted_channels=%u drain_proven=0\n", completed);
out:
    for (i = 17; i >= 0; --i) {
        if (regs[i]) iounmap(regs[i]);
        if (held[i]) release_mem_region(addresses[i], 4);
    }
    return ret;
}
static void __exit probe_exit(void) {}
module_init(probe_init);
module_exit(probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("K93 guarded channel 6-8 abort experiments");
