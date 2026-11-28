// SPDX-License-Identifier: GPL-2.0
/* One fixed IOP PMGR clock-disable write, no reset, enable, or NAND command. */
#include <linux/module.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/of.h>
#include <linux/delay.h>
static const resource_size_t addresses[] = {
  0x3f10107c, 0x37000010, 0x3f1010c4, 0x3f1010c8, 0x3f1010cc, 0x3f1010d0,
  0x31200004, 0x3124000c, 0x31300004, 0x3134000c, 0x3f1000b8
};
static int __init probe_init(void)
{
    void __iomem *regs[11] = {NULL};
    bool held[11] = {false};
    u32 before[11], after[10], clock = ~0u, again, seed;
    unsigned polls = 0;
    int i, ret = 0, accepted = 1;
    if (!of_machine_is_compatible("apple,k93ap")) return -ENODEV;
    for (i = 0; i < 11; ++i) {
        if (!request_mem_region(addresses[i], 4, "k93-iop-clock-off")) { ret = -EBUSY; goto out; }
        held[i] = true;
        regs[i] = ioremap(addresses[i], 4);
        if (!regs[i]) { ret = -ENOMEM; goto out; }
    }
    pr_info("k93-iop-clock-off-v1: begin guarded one-write trial\n");
    for (i = 0; i < 11; ++i) before[i] = readl(regs[i]);
    if (before[0] != 0x300 || before[1] != 0xfffffe18 || before[10] != 0xb0000001) goto refused;
    for (i = 2; i < 6; ++i) if (before[i] != 0x2ff) goto refused;
    for (i = 6; i < 10; ++i) if (before[i]) goto refused;
    writel(before[10] & ~0x80000000u, regs[10]);
    for (polls = 1; polls <= 1000; ++polls) {
        clock = readl(regs[10]);
        if (!(clock & 0x40000000)) break;
        udelay(1);
    }
    seed = readl(regs[0]);
    again = readl(regs[10]);
    for (i = 0; i < 10; ++i) {
        after[i] = readl(regs[i]);
        if (after[i] != before[i]) accepted = 0;
        pr_info("k93-iop-clock-off-v1: guard=%d before=0x%08x after=0x%08x\n", i, before[i], after[i]);
    }
    if (clock != 0x30000001 || again != 0x30000001 || seed != before[0]) accepted = 0;
    pr_info("k93-iop-clock-off-v1: value=complete initial=0x%08x written=0x%08x clock=0x%08x seed=0x%08x again=0x%08x polls=%u accepted=%d halt_proven=0\n",
            before[10], before[10] & ~0x80000000u, clock, seed, again, polls > 1000 ? 1000 : polls, accepted);
    goto out;
refused:
    pr_info("k93-iop-clock-off-v1: value=refused no_write=1\n");
    for (i = 0; i < 11; ++i) pr_info("k93-iop-clock-off-v1: guard=%d value=0x%08x\n", i, before[i]);
out:
    for (i = 10; i >= 0; --i) {
        if (regs[i]) iounmap(regs[i]);
        if (held[i]) release_mem_region(addresses[i], 4);
    }
    return ret;
}
static void __exit probe_exit(void) {}
module_init(probe_init);
module_exit(probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("K93 fixed guarded IOP clock-disable experiment; no re-enable");
