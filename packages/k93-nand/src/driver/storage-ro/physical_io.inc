/* SPDX-License-Identifier: GPL-2.0-only */
static const resource_size_t addr[]={
 0x3f10107c,0x37000010,0x3f1010c4,0x3f1010c8,0x3f1010cc,0x3f1010d0,
 0x31200004,0x3124000c,0x31300004,0x3134000c,0x3f1000b8,
 0x3f100044,0x3f100010,0x3f100018,0x3f100020
};
static const u32 expected[]={0x300,0xfffffe18,0x2ff,0x2ff,0x2ff,0x2ff,
 0,0,0,0,0x30000001,0xa0000006,0xa0018642,0xa0010559,0x40000000};
static u64 now(void *p){(void)p;cond_resched();return ktime_to_us(ktime_get());}
static inline u32 sample_reg(void __iomem *reg)
{
#ifdef K93_LINUX_NAND
    return readl_relaxed(reg);
#else
    return readl(reg);
#endif
}
#ifdef K93_LINUX_NAND
/* Nonzero only while the outer read has CE asserted and its PIO status
 * request outstanding. Both windows remain exclusively held by this module. */
static unsigned waiting_ce_guard;
/* A serial destination probe disqualifies a one-bit erased-page mismatch. */
static bool probing_blank;
enum tail_read_mode { TAIL_READ_OFF, TAIL_READ_CONFIGURED, TAIL_READ_WORD };
static enum tail_read_mode inspecting_blank;
static bool pair_read = true;
module_param(pair_read, bool, 0644);
#endif
static int sample_ownership(void *p,const struct k93_pio *s) {
 unsigned i;(void)p;(void)s;
 /* These registers are passive status samples. Order the entire sample
  * before allowing the next command; there is no DMA payload consumption
  * or dependent device write between the individual reads. */
 for(i=0;i<ARRAY_SIZE(addr);++i) {
  u32 want=i==control_guard?expected_control:i==ce_guard?expected_ce:expected[i];
#ifdef K93_LINUX_NAND
  if (waiting_ce_guard && i == waiting_ce_guard)
   want = 1;
#endif
  u32 got=sample_reg(guards[i]);
  if(got!=want){
   k93_warn("k93-storage-ro: guard index=%u address=%08llx expected=%08x observed=%08x\n",
    i,(unsigned long long)addr[i],want,got);
   return 0;
  }
 }
 /* PIO must not add sequencer work. Empty queues are an admission condition,
  * not a proof of stopped execution or a complete handoff. */
 {
  u32 cmd=sample_reg(fmi+0xc0004),operand=readl(fmi+0xc0018);
#ifdef K93_LINUX_NAND
  if (waiting_ce_guard) {
   void __iomem *peer = windows[(waiting_ce_guard - 7) / 2];
   if (waiting_ce_guard == ce_guard ||
       (sample_reg(peer + 0xc0004) & 63) || (readl(peer + 0xc0018) & 63))
    return 0;
  }
#endif
  if((cmd&63)||(operand&63)){
   k93_warn("k93-storage-ro: queue guard command=%08x operand=%08x\n",cmd,operand);
   return 0;
  }
 }
 return 1;
}
#ifdef K93_LINUX_NAND
#include "linux_program.h"
static u64 read_guard_ns, array_start_ns, array_status_ns;
static bool profile_guards;
module_param(profile_guards, bool, 0644);
static int ownership(void *p, const struct k93_pio *s)
{
    u64 start;
    int ok;
    if (!READ_ONCE(profile_guards))
        return sample_ownership(p, s);
    start = ktime_get_ns();
    ok = sample_ownership(p, s);
    read_guard_ns += ktime_get_ns() - start;
    return ok;
}
#else
static inline int ownership(void *p, const struct k93_pio *s)
{
    return sample_ownership(p, s);
}
#endif
static int rd(void *p,u32 off,u32 *v) {
 (void)p;
 switch(off){case 0x40044:case 0xc:case 0x40048:case 0x1c:case 0x14:break;default:return 0;}
 *v=readl(fmi+off);
#ifdef K93_LINUX_NAND
 if(off==0x40048 && array_start_ns){
  array_status_ns+=ktime_get_ns()-array_start_ns;
  array_start_ns=0;
 }
#endif
 return 1;
}
static int wr(void *p,u32 off,u32 v) {
 (void)p;
 switch(off) {
 case 4:if(v!=0&&v!=3&&v!=6)return 0;break;
 case 0:if(v!=5)return 0;break;
 case 0x40000:if(v!=1)return 0;break;
 case 0x40008:if(v!=0x22020)return 0;break;
 case 0x4000c:if(v>1)return 0;break;
 case 0x40014:if(v!=0x370a&&v!=0x7d77&&v!=0x7a&&v!=0x77)return 0;break;
 case 0x40018:if(v!=K93_PIO_RAW_BYTES)return 0;break;
 case 0x4001c:if(v!=state.row)return 0;break;
 case 0x40020:if(v!=7)return 0;break;
 case 0x40010:if(v!=0&&v!=1&&v!=3&&v!=0xb&&v!=0x50)return 0;break;
 case 0x40040:if(v!=0&&v!=0x20)return 0;break;
 case 0x10:case 0x40024:if(v)return 0;break;
 case 0x40044:if(v!=1&&v!=3&&v!=0xb&&v!=0x31ffff)return 0;break;
 case 0xc:if(v!=0x100&&v!=0x10f)return 0;break;
 case 0x4004c:if(v!=0x4040)return 0;break;
 case 0x34:
  if(v==0x40404 && state.grouped_rx && state.packed_rx)break;
  if(v==0x40004 && state.grouped_rx)break;
  if(v!=0x40001&&v!=0x1001)return 0;
  break;
 default:return 0;
 }
 writel(v,fmi+off);
#ifdef K93_LINUX_NAND
 if(off==0x40010 && v==0xb && READ_ONCE(profile_guards))
  array_start_ns=ktime_get_ns();
#endif
 /* Command values are not necessarily retained readback values. */
 if(off==4)expected_control=k93_control_expected(v);
 if(off==0x4000c)expected_ce=v;
 return 1;
}
static const struct k93_pio_ops ops={now,ownership,rd,wr};
/* Separate allowlist: the page reader cannot issue feature queries, and the
 * identity reader cannot issue page reads or arbitrary feature addresses. */
static int firmware_wr(void *p,u32 off,u32 v)
{
 switch(off){
 case 0x40014:
  if(v!=0xe7ee&&v!=0x7d77&&v!=0x7a&&v!=0x77)return 0;
  break;
 case 0x40018:if(v!=0x9080)return 0;break;
 case 0x40020:if(v!=1)return 0;break;
 case 0x4001c:return 0;
 case 0x34:if(v!=0x1001)return 0;return wr(p,off,v);
 default:return wr(p,off,v);
 }
 writel(v,fmi+off);return 1;
}
static const struct k93_pio_ops firmware_ops={now,ownership,rd,firmware_wr};
static int read_firmware(u32 bus,u8 firmware[16])
{
 if(failed||bus>=2)return -EIO;
 fmi=windows[bus];control_guard=6+2*bus;ce_guard=control_guard+1;
 expected_control=expected_ce=0;memset(&state,0,sizeof(state));
 if(!ownership(NULL,&state)){failed=true;return -EIO;}
 __module_get(THIS_MODULE);
 k93_pio_firmware(&state,firmware,16,10000000,&firmware_ops,NULL);
 if(state.result!=K93_PIO_RAW_UNVERIFIED||state.status!=0x40||state.bytes!=16||
    expected_control||expected_ce||!ownership(NULL,&state)){
  failed=true;controller_retained=true;
  k93_err("k93-storage-ro: firmware STOP bus=%u result=%u bytes=%u status=%02x; retained\n",
   bus,state.result,state.bytes,state.status);return -EIO;
 }
 module_put(THIS_MODULE);
 k93_debug("k93-storage-ro: firmware bus=%u bytes=%*phN\n",bus,16,firmware);
 return 0;
}
static int verify_firmware(void)
{
 static const u8 supported[16]="020076P";
 u8 firmware[16];unsigned bus;int ret;
 for(bus=0;bus<2;bus++){
  ret=read_firmware(bus,firmware);if(ret)return ret;
  if(memcmp(firmware,supported,sizeof(supported))){
   k93_err("k93-storage-ro: unsupported NAND firmware on bus=%u; no page reads\n",bus);
   return -ENODEV;
  }
 }
 return 0;
}
/* On a controller failure retain the module and MMIO claims. A second request
 * returns EIO; no reset, automatic retry, program or erase is issued. */
#ifdef K93_LINUX_NAND
static bool fifo_bursts = true;
module_param(fifo_bursts, bool, 0644);
static bool grouped_rx = true;
module_param(grouped_rx, bool, 0644);
static bool packed_rx = true;
module_param(packed_rx, bool, 0644);
static bool guard_rx_group = true;
module_param(guard_rx_group, bool, 0644);
static bool phase_rx = true;
module_param(phase_rx, bool, 0644);
/* Sample under the volume mutex so 64-bit totals are coherent on ARMv7. */
struct k93_io_time { u64 calls, ns; };
static struct k93_io_time read_data_time, read_erased_time, program_time;
static u64 fifo_ns;
static void account_io(struct k93_io_time *sample, u64 start)
{
    sample->calls++;
    sample->ns += ktime_get_ns() - start;
}
static int io_time_get(char *buf, const struct kernel_param *kp)
{
    int length;
    mutex_lock(&lock);
    length = scnprintf(buf, PAGE_SIZE,
        "read_data=%llu read_data_ns=%llu read_erased=%llu read_erased_ns=%llu program=%llu program_ns=%llu fifo_ns=%llu read_guard_ns=%llu array_status_ns=%llu program_setup_ns=%llu program_status_ns=%llu program_finish_ns=%llu\n",
        read_data_time.calls, read_data_time.ns, read_erased_time.calls, read_erased_time.ns,
        program_time.calls, program_time.ns, fifo_ns, read_guard_ns, array_status_ns,
        k93_program_times.setup_ns, k93_program_times.status_ns, k93_program_times.finish_ns);
    mutex_unlock(&lock);
    return length;
}
static const struct kernel_param_ops io_time_ops = { .get = io_time_get };
module_param_cb(io_time, &io_time_ops, NULL, 0444);
static void drain_ready_fifo(void *unused, u8 *dst, unsigned words)
{
    u64 start = ktime_get_ns();
    readsl(fmi + 0x14, dst, words);
    rmb();
    fifo_ns += ktime_get_ns() - start;
}

static void set_read_mode(void)
{
 state.grouped_rx=READ_ONCE(grouped_rx);
 state.packed_rx=READ_ONCE(packed_rx);
 state.phase_rx=READ_ONCE(phase_rx);
 state.guard_rx_group=READ_ONCE(guard_rx_group);
}
#endif

static void select_read_bus(u32 bank, u32 ce)
{
 fmi=windows[bank%2];
 control_guard=6+2*(bank%2);
 ce_guard=control_guard+1;
 expected_control=0;
 expected_ce=ce;
}

static int prepare_physical(u32 bank, u32 block, u32 page, u32 slc, u8 *main, u8 *meta)
{
 if(failed||bank>=4||block>=2048||slc>1||page>=(slc?128:256)||!main||!meta)return -EIO;
 select_read_bus(bank,0);
 memset(&state,0,sizeof(state));
 state.capture_status49=slc||probe_context||checkpoint_scan;
 state.capture_status45=slc;
 if(!ownership(NULL,&state)){failed=true;return -EIO;}
 __module_get(THIS_MODULE);
#ifdef K93_LINUX_NAND
 set_read_mode();
#endif
 return 0;
}

static int collect_physical(u32 bank,u32 block,u32 page,u32 slc,u8 *main,u8 meta[16],u64 start, bool run_probe)
{
 int result,complete,idle;
 complete=state.bytes==sizeof(raw)&&
   ((state.result==K93_PIO_RAW_UNVERIFIED&&state.status==0x40)||
    (state.result==K93_PIO_STATUS_CAPTURED&&
     ((state.capture_status49&&state.status==0x49)||(slc&&state.status==0x45))));
 idle=complete&&!expected_control&&!expected_ce&&ownership(NULL,&state);
 result=k93_storage_classify_physical(&state,raw,sizeof(raw),idle,slc||probe_context||checkpoint_scan);
 if(result==K93_STORAGE_READ_ERROR) {
  if(state.status==0x49 && complete){
   unsigned j,nonblank=0,bits=0,first=sizeof(raw);
   for(j=0;j<sizeof(raw);j++){
    if(raw[j]==0xff)continue;
    if(!nonblank)first=j;
    nonblank++;bits+=hweight8((u8)~raw[j]);
   }
   k93_err("k93-storage-ro: erased-page rejection idle=%d nonblank_bytes=%u zero_bits=%u first_offset=%u\n",
           idle,nonblank,bits,first);
#ifdef K93_LINUX_NAND
   /* idle includes the outstanding peer CE and both queue checks.
    * The reporting scheduler retires that peer before any diagnosis. */
   if (idle && !slc && ((run_probe && bits == 1) ||
       (!waiting_ce_guard && (inspecting_blank || (probing_blank && bits == 1))))) {
    module_put(THIS_MODULE);
    return -EBADMSG;
   }
#endif
  }
  failed=true;controller_retained=true;
  k93_err("k93-storage-ro: STOP bank=%u block=%u page=%u slc=%u result=%u bytes=%u status=%02x row=%08x; retained\n",
         bank,block,page,slc,state.result,state.bytes,state.status,state.row);
  return -EIO;
 }
 if(result==K93_STORAGE_READ_DATA){
  memcpy(main,raw,1024);memcpy(main+1024,raw+1040,7168);memcpy(meta,raw+1024,16);
 }
#ifdef K93_LINUX_NAND
 if(result==K93_STORAGE_READ_DATA)account_io(&read_data_time,start);
 if(result==K93_STORAGE_READ_ERASED)account_io(&read_erased_time,start);
#else
 (void)start; (void)run_probe;
#endif
 module_put(THIS_MODULE);return result;
}

static int read_physical(u32 bank, u32 block, u32 page, u32 slc, u8 *main, u8 meta[16])
{
 u64 start = 0;
#ifdef K93_LINUX_NAND
 start = ktime_get_ns();
#endif
 if (prepare_physical(bank, block, page, slc, main, meta))
  return -EIO;
#ifdef K93_LINUX_NAND
 k93_pio_read_bursts(&state,bank/2,block,page,slc,raw,sizeof(raw),10000000,&ops,NULL,
                     inspecting_blank != TAIL_READ_WORD && READ_ONCE(fifo_bursts) ? drain_ready_fifo : NULL);
#else
 k93_pio_read(&state,bank/2,block,page,slc,raw,sizeof(raw),10000000,&ops,NULL);
#endif
 return collect_physical(bank,block,page,slc,main,meta,start,false);
}

#ifdef K93_LINUX_NAND
struct pending_read {
    struct k93_vfl_entry loc;
    u32 page;
    u8 *main, *meta;
    struct k93_pio transaction;
    u64 array_start;
};

/* With alternating buses, each completed transfer frees its bus for the
 * next array read while its peer waits. Only one CPU touches the FIFO. */
static int read_physical_run_report(struct pending_read *reads, unsigned count, int expected,
                                    unsigned *suspect)
{
    k93_fifo_drain drain = READ_ONCE(fifo_bursts) ? drain_ready_fifo : NULL;
    u64 start = ktime_get_ns();
    unsigned issued = 0, consumed = 0, active = 0;
    int mismatch = 0;
    if (suspect && expected != K93_STORAGE_READ_ERASED)
        return -EINVAL;
    if (waiting_ce_guard || failed || count < 2)
        return -EIO;
    for (unsigned i = 1; i < count; ++i)
        if (reads[i-1].loc.bank % 2 == reads[i].loc.bank % 2)
            return -EINVAL;
    while (consumed < count) {
        struct pending_read *r;
        int result;
        while (!mismatch && active < 2 && issued < count) {
            r = &reads[issued];
            if (prepare_physical(r->loc.bank, r->loc.block, r->page, 0, r->main, r->meta))
                goto stop;
            ++active;
            array_start_ns = 0;
            if (k93_pio_start_read(&state,r->loc.bank/2,r->loc.block,r->page,0,raw,
                                   sizeof(raw),10000000,&ops,NULL,drain) != K93_PIO_RUNNING ||
                expected_ce != 1 || expected_control || !ownership(NULL, &state))
                goto stop;
            r->transaction = state;
            r->array_start = array_start_ns;
            waiting_ce_guard = ce_guard;
            ++issued;
        }
        if (!active)
            break;
        r = &reads[consumed];
        /* While finishing the oldest read, guard the newer CE if present. */
        waiting_ce_guard = active == 2 ? 7 + 2 * (reads[consumed+1].loc.bank % 2) : 0;
        select_read_bus(r->loc.bank, 1);
        state = r->transaction;
        array_start_ns = r->array_start;
        k93_pio_finish_read(&state,raw,sizeof(raw),&ops,NULL,drain);
        result = collect_physical(r->loc.bank,r->loc.block,r->page,0,r->main,r->meta,start,suspect != NULL);
        if (result == -EBADMSG && suspect) {
            if (!mismatch) {
                *suspect = consumed;
                mismatch = -EBADMSG;
            }
        } else if (result < 0) {
            goto stop;
        } else if (result != expected) {
            mismatch = -EIO;
        }
        --active;
        ++consumed;
        start = ktime_get_ns();
    }
    return mismatch;
stop:
    /* Any unfinished bus still holds its module reference. Do not issue a
     * second command on either bus after an uncertain transfer. */
    failed = true;
    if (active)
        controller_retained = true;
    pr_err("k93-linux-nand: read pair stopped bus=%u row=%#x result=%u bytes=%u status=%#x\n",
           (control_guard - 6) / 2, state.row, state.result, state.bytes, state.status);
    return -EIO;
}

static int read_physical_run(struct pending_read *reads, unsigned count, int expected)
{
    return read_physical_run_report(reads, count, expected, NULL);
}

static int read_physical_pair(struct pending_read reads[2], int expected)
{
    return read_physical_run(reads, 2, expected);
}
#endif
