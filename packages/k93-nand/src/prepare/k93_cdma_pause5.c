// SPDX-License-Identifier: GPL-2.0
/* One guarded channel-5 pause/abort observation. No descriptors/NAND commands. */
#include <linux/module.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/of.h>
#include <linux/delay.h>
static const resource_size_t addresses[] = {
  0x3f10107c,0x37000010,0x3f1010c4,0x3f1010c8,0x3f1010cc,0x3f1010d0,
  0x31200004,0x3124000c,0x31300004,0x3134000c,0x3f1000b8,
  0x37000000,0x37000008,0x37005000,0x3700500c
};
static const u32 expected[] = {0x300,0xfffffe18,0x2ff,0x2ff,0x2ff,0x2ff,0,0,0,0,0x30000001};
static int __init probe_init(void)
{
    void __iomem *regs[15] = {NULL};
    bool held[15] = {false};
    u32 guards[11], after[11], on=~0u, off=~0u, initial=~0u, initial_dbr=~0u;
    u32 paused=~0u, stopped=~0u, dbr=~0u, again=~0u;
    unsigned pause_polls=0, stop_polls=0;
    int i, ret=0, accepted=0, pause_written=0, abort_written=0;
    if (!of_machine_is_compatible("apple,k93ap")) return -ENODEV;
    for (i=0; i<15; ++i) {
        if (!request_mem_region(addresses[i],4,"k93-cdma-pause5")) { ret=-EBUSY; goto out; }
        held[i]=true;
        regs[i]=ioremap(addresses[i],4);
        if (!regs[i]) { ret=-ENOMEM; goto out; }
    }
    pr_info("k93-cdma-pause5-v1: begin fixed guarded trial\n");
    for (i=0; i<11; ++i) guards[i]=readl(regs[i]);
    for (i=0; i<11; ++i) if (guards[i]!=expected[i]) goto refused;
    writel(0x20,regs[11]);
    on=readl(regs[1]);
    if (on!=0xfffffe38) goto close;
    initial=readl(regs[13]);
    initial_dbr=readl(regs[14]);
    if (initial!=0x20000 || initial_dbr) goto close;
    writel(initial|4,regs[13]);
    pause_written=1;
    for (pause_polls=1; pause_polls<=1000; ++pause_polls) {
        paused=readl(regs[13]);
        if (paused&0x200000) break;
        udelay(1);
    }
    if (!(paused&0x200000) || (paused&0x30000)!=0x20000 || (paused&0x40000)) goto close;
    writel(2,regs[13]);
    abort_written=1;
    for (stop_polls=1; stop_polls<=1000; ++stop_polls) {
        stopped=readl(regs[13]);
        if (stopped==0x20000) break;
        udelay(1);
    }
    dbr=readl(regs[14]);
    (void)readl(regs[1]);
    again=readl(regs[13]);
    accepted=stopped==0x20000 && again==0x20000 && dbr==0;
close:
    writel(0x20,regs[12]);
    off=readl(regs[1]);
    if (off!=0xfffffe18) accepted=0;
    for (i=0; i<11; ++i) {
        after[i]=readl(regs[i]);
        if (after[i]!=guards[i]) accepted=0;
        pr_info("k93-cdma-pause5-v1: guard=%d before=0x%08x after=0x%08x\n",i,guards[i],after[i]);
    }
    pr_info("k93-cdma-pause5-v1: initial=0x%08x initial_dbr=0x%08x on=0x%08x pause_written=%d paused=0x%08x pause_polls=%u abort_written=%d\n",
        initial,initial_dbr,on,pause_written,paused,pause_polls>1000?1000:pause_polls,abort_written);
    pr_info("k93-cdma-pause5-v1: value=complete stopped=0x%08x dbr=0x%08x again=0x%08x stop_polls=%u off=0x%08x accepted=%d global_drain_proven=0\n",
        stopped,dbr,again,stop_polls>1000?1000:stop_polls,off,accepted);
    goto out;
refused:
    pr_info("k93-cdma-pause5-v1: value=refused no_write=1\n");
    for (i=0; i<11; ++i) pr_info("k93-cdma-pause5-v1: guard=%d value=0x%08x\n",i,guards[i]);
out:
    for (i=14; i>=0; --i) {
        if (regs[i]) iounmap(regs[i]);
        if (held[i]) release_mem_region(addresses[i],4);
    }
    return ret;
}
static void __exit probe_exit(void) {}
module_init(probe_init);
module_exit(probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("K93 fixed channel5 pause/abort trial with IOP clock-off guards");
