// SPDX-License-Identifier: GPL-2.0
/* Fixed stop/deselect experiment, no DMA enable or NAND command submission. */
#include <linux/module.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/of.h>
static const resource_size_t addresses[] = {
  0x3f10107c, 0x37000010, 0x3f1010c4, 0x3f1010c8, 0x3f1010cc, 0x3f1010d0,
  0x31200004, 0x3124000c, 0x31300004, 0x3134000c
};
static int __init probe_init(void)
{
    void __iomem *regs[10] = {NULL};
    bool held[10] = {false};
    u32 guards[6], before[4], after[4], mirrors[4], power_after, enabled_after;
    int i, ret = 0;
    if (!of_machine_is_compatible("apple,k93ap")) return -ENODEV;
    for (i = 0; i < 10; ++i) {
        if (!request_mem_region(addresses[i], 4, "k93-fmi-stop")) { ret = -EBUSY; goto out; }
        held[i] = true;
        regs[i] = ioremap(addresses[i], 4);
        if (!regs[i]) { ret = -ENOMEM; goto out; }
    }
    pr_info("k93-fmi-stop-v1: begin fixed guards; four stores maximum\n");
    for (i = 0; i < 6; ++i) guards[i] = readl(regs[i]);
    if ((guards[0] & 0xff) || (guards[1] & 0x1e0)) { ret = -EAGAIN; goto refused; }
    for (i = 2; i < 6; ++i)
        if ((guards[i] & 0xff) != 0xff) { ret = -EAGAIN; goto refused; }
    for (i = 0; i < 4; ++i) before[i] = readl(regs[6+i]);
    pr_info("k93-fmi-stop-v1: guarded power=0x%08x enabled=0x%08x fmi_power=0x%08x,0x%08x,0x%08x,0x%08x\n",
        guards[0], guards[1], guards[2], guards[3], guards[4], guards[5]);
    /* Exact captured control value and deselection leaf; no mode/timing change. */
    writel(6, regs[6]);
    writel(0, regs[7]);
    writel(6, regs[8]);
    writel(0, regs[9]);
    for (i = 0; i < 4; ++i) {
        mirrors[i] = readl(regs[1]);
        after[i] = readl(regs[6+i]);
    }
    power_after = readl(regs[0]);
    enabled_after = readl(regs[1]);
    for (i = 0; i < 4; ++i)
        pr_info("k93-fmi-stop-v1: register=%d before=0x%08x seed=0x%08x after=0x%08x\n",
                i, before[i], mirrors[i], after[i]);
    pr_info("k93-fmi-stop-v1: value=complete power_after=0x%08x enabled_after=0x%08x halt_proven=0\n",
                power_after, enabled_after);
    goto out;
refused:
    pr_info("k93-fmi-stop-v1: refused before writes\n");
out:
    for (i = 9; i >= 0; --i) {
        if (regs[i]) iounmap(regs[i]);
        if (held[i]) release_mem_region(addresses[i], 4);
    }
    return ret;
}
static void __exit probe_exit(void) {}
module_init(probe_init);
module_exit(probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("K93 fixed FMI stop/deselect; no DMA enable or NAND commands");
