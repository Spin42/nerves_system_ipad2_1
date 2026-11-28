// SPDX-License-Identifier: GPL-2.0
/* Guarded channels 6-8 pause/abort observation. No descriptors/NAND commands. */
#include <linux/module.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/of.h>
#include <linux/delay.h>
static const resource_size_t addresses[] = {
  0x3f10107c,0x37000010,0x3f1010c4,0x3f1010c8,0x3f1010cc,0x3f1010d0,
  0x31200004,0x3124000c,0x31300004,0x3134000c,0x3f1000b8,
  0x37000000,0x37000008,0x37006000,0x3700600c,0x37007000,0x3700700c,0x37008000,0x3700800c
};
static const u32 expected[] = {0x300,0xfffffe18,0x2ff,0x2ff,0x2ff,0x2ff,0,0,0,0,0x30000001};
static int trial(void __iomem **regs, int channel)
{
    int idx=13+2*(channel-6), i, accepted=0, pause_written=0, abort_written=0;
    u32 bit=1u<<channel;
    u32 guards[11], after[11], on=~0u, off=~0u, initial=~0u, initial_dbr=~0u;
    u32 paused=~0u, stopped=~0u, dbr=~0u, again=~0u;
    unsigned pause_polls=0, stop_polls=0;
    pr_info("k93-cdma-pause-rest-v1: channel=%d begin fixed guarded trial\n",channel);
    for (i=0; i<11; ++i) guards[i]=readl(regs[i]);
    for (i=0; i<11; ++i) if (guards[i]!=expected[i]) goto refused;
    writel(bit,regs[11]);
    on=readl(regs[1]);
    if (on!=(0xfffffe18|bit)) goto close;
    initial=readl(regs[idx]);
    initial_dbr=readl(regs[idx+1]);
    if (initial!=0x20000 || initial_dbr) goto close;
    writel(initial|4,regs[idx]);
    pause_written=1;
    for (pause_polls=1; pause_polls<=1000; ++pause_polls) {
        paused=readl(regs[idx]);
        if (paused&0x200000) break;
        udelay(1);
    }
    if (!(paused&0x200000) || (paused&0x30000)!=0x20000 || (paused&0x40000)) goto close;
    writel(2,regs[idx]);
    abort_written=1;
    for (stop_polls=1; stop_polls<=1000; ++stop_polls) {
        stopped=readl(regs[idx]);
        if (stopped==0x20000) break;
        udelay(1);
    }
    dbr=readl(regs[idx+1]);
    (void)readl(regs[1]);
    again=readl(regs[idx]);
    accepted=stopped==0x20000 && again==0x20000 && dbr==0;
close:
    writel(bit,regs[12]);
    off=readl(regs[1]);
    if (off!=0xfffffe18) accepted=0;
    for (i=0; i<11; ++i) {
        after[i]=readl(regs[i]);
        if (after[i]!=guards[i]) accepted=0;
        pr_info("k93-cdma-pause-rest-v1: guard=%d before=0x%08x after=0x%08x\n",i,guards[i],after[i]);
    }
    pr_info("k93-cdma-pause-rest-v1: initial=0x%08x initial_dbr=0x%08x on=0x%08x pause_written=%d paused=0x%08x pause_polls=%u abort_written=%d\n",
        initial,initial_dbr,on,pause_written,paused,pause_polls>1000?1000:pause_polls,abort_written);
    pr_info("k93-cdma-pause-rest-v1: channel_result=complete stopped=0x%08x dbr=0x%08x again=0x%08x stop_polls=%u off=0x%08x accepted=%d global_drain_proven=0\n",
        stopped,dbr,again,stop_polls>1000?1000:stop_polls,off,accepted);
    return accepted;
refused:
    pr_info("k93-cdma-pause-rest-v1: channel_result=refused no_write=1\n");
    for (i=0; i<11; ++i) pr_info("k93-cdma-pause-rest-v1: guard=%d value=0x%08x\n",i,guards[i]);
    return 0;
}
static int __init probe_init(void)
{
    void __iomem *regs[19]={NULL};
    bool held[19]={false};
    int i, ret=0, completed=0, channel;
    if (!of_machine_is_compatible("apple,k93ap")) return -ENODEV;
    for (i=0; i<19; ++i) {
        if (!request_mem_region(addresses[i],4,"k93-cdma-pause-rest")) {ret=-EBUSY;goto out;}
        held[i]=true;
        regs[i]=ioremap(addresses[i],4);
        if (!regs[i]) {ret=-ENOMEM;goto out;}
    }
    pr_info("k93-cdma-pause-rest-v1: begin guarded channels6-8 trial\n");
    for (channel=6; channel<=8; ++channel) {
        if (!trial(regs,channel)) break;
        ++completed;
    }
    pr_info("k93-cdma-pause-rest-v1: value=complete accepted_channels=%d global_drain_proven=0\n",completed);
out:
    for(i=18;i>=0;--i) {
        if(regs[i]) iounmap(regs[i]);
        if(held[i]) release_mem_region(addresses[i],4);
    }
    return ret;
}
static void __exit probe_exit(void) {}
module_init(probe_init);
module_exit(probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("K93 guarded channels6-8 pause/abort trials");
