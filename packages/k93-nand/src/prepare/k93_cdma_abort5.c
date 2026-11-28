// SPDX-License-Identifier: GPL-2.0
/* Fixed channel-5 clock/abort experiment; no descriptors or NAND commands. */
#include <linux/module.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/of.h>
#include <linux/delay.h>
static const resource_size_t addresses[] = {
  0x3f10107c, 0x37000010, 0x3f1010c4, 0x3f1010c8, 0x3f1010cc, 0x3f1010d0,
  0x31200004, 0x3124000c, 0x31300004, 0x3134000c,
  0x37000000, 0x37000008, 0x37005000, 0x3700500c
};
static int __init probe_init(void)
{
    void __iomem *regs[14] = {NULL};
    bool held[14] = {false};
    u32 guard[10], mirror_on, mirror_off, csr = ~0u, dbr = ~0u, csr_again = ~0u;
    unsigned polls = 0;
    bool mask_clear = false;
    int i, ret = 0;
    if (!of_machine_is_compatible("apple,k93ap")) return -ENODEV;
    for (i = 0; i < 14; ++i) {
        if (!request_mem_region(addresses[i], 4, "k93-cdma-abort5")) { ret = -EBUSY; goto out; }
        held[i] = true;
        regs[i] = ioremap(addresses[i], 4);
        if (!regs[i]) { ret = -ENOMEM; goto out; }
    }
    pr_info("k93-cdma-abort5-v1: begin fixed guards\n");
    for (i = 0; i < 10; ++i) guard[i] = readl(regs[i]);
    if ((guard[0] & 0xff) || (guard[1] & 0x1e0)) goto refused;
    for (i = 2; i < 6; ++i) if ((guard[i] & 0xff) != 0xff) goto refused;
    for (i = 6; i < 10; ++i) if (guard[i]) goto refused;
    pr_info("k93-cdma-abort5-v1: guarded; opening channel 5 then immediate abort\n");
    writel(0x20, regs[10]);
    writel(2, regs[12]);
    mirror_on = readl(regs[1]);
    if (mirror_on == (guard[1] | 0x20)) {
        for (polls = 1; polls <= 1000; ++polls) {
            csr = readl(regs[12]);
            if ((csr & 0x30000) == 0) { mask_clear = true; break; }
            udelay(1);
        }
        dbr = readl(regs[13]);
        /* Separate CSR from DBR with a known distinct-domain seed. */
        (void)readl(regs[1]);
        csr_again = readl(regs[12]);
    }
    writel(0x20, regs[11]);
    mirror_off = readl(regs[1]);
    pr_info("k93-cdma-abort5-v1: value=complete mirror_on=0x%08x csr=0x%08x dbr=0x%08x csr_again=0x%08x mask_clear=%u polls=%u mirror_off=0x%08x drain_proven=0\n",
        mirror_on, csr, dbr, csr_again, mask_clear, polls > 1000 ? 1000 : polls, mirror_off);
    goto out;
refused:
    pr_info("k93-cdma-abort5-v1: refused before writes\n");
    ret = -EAGAIN;
out:
    for (i = 13; i >= 0; --i) {
        if (regs[i]) iounmap(regs[i]);
        if (held[i]) release_mem_region(addresses[i], 4);
    }
    return ret;
}
static void __exit probe_exit(void) {}
module_init(probe_init);
module_exit(probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("K93 guarded channel-5 clock/abort/clock-off experiment");
