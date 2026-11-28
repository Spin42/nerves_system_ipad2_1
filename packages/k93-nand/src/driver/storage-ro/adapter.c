// SPDX-License-Identifier: GPL-2.0-only
/* Experimental System-only read-only block driver for 020076P CX01.
 * Block interface follows Project-Cascadia apple_ftl_main.c at 62b1491970c5.
 * NAND protocol/guards reuse the validated local bounded PIO reader.
 */
#include <linux/module.h>
#include <linux/blk-mq.h>
#include <linux/blkdev.h>
#include <linux/bvec.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/of.h>
#include <linux/mutex.h>
#include <linux/ktime.h>
#include <linux/sched.h>
#include <linux/sysfs.h>
#include <linux/vmalloc.h>
#include <linux/reboot.h>
#include <linux/workqueue.h>
#include <crypto/sha2.h>
#include <linux/unaligned.h>
#include "../k93_pio.h"
#include "../read-one/control_guard.h"
#include "map.h"
#include "lwvm.h"
#include "physical_result.h"
#include "vfl_seed.h"
#include "vfl_discover.h"
#include "context.h"
#include "recovery.h"
#include "reserve_gate.h"
static int reserve_bank=-1,reserve_centre=-1;
module_param(reserve_bank,int,0400);
module_param(reserve_centre,int,0400);
MODULE_PARM_DESC(reserve_bank,"Explicit three-block MLC-view survey bank, disabled by default");
MODULE_PARM_DESC(reserve_centre,"Centre of three available reserve blocks; no disk published");
/* Linux severity numbers: 3 error, 4 warning, 6 info, 7 debug. */
static unsigned int log_level=6;
module_param(log_level,uint,0644);
MODULE_PARM_DESC(log_level,"Maximum emitted severity: 0 quiet, 3 errors, 4 warnings, 6 info (default), 7 debug");
#define k93_err(...) do { if (READ_ONCE(log_level)>=3) printk(KERN_ERR __VA_ARGS__); } while (0)
#define k93_warn(...) do { if (READ_ONCE(log_level)>=4) printk(KERN_WARNING __VA_ARGS__); } while (0)
#define k93_info(...) do { if (READ_ONCE(log_level)>=6) printk(KERN_INFO __VA_ARGS__); } while (0)
#define k93_debug(...) do { if (READ_ONCE(log_level)>=7) printk(KERN_DEBUG __VA_ARGS__); } while (0)
static bool enable;
static int file_data_page=-1;
static bool snapshot_file, probe_free_sector;
module_param(probe_free_sector,bool,0400);
MODULE_PARM_DESC(probe_free_sector,"Examine the first three native sectors of unassigned LwVM chunk 953");
module_param(snapshot_file,bool,0400);
MODULE_PARM_DESC(snapshot_file,"Capture the clean checkpoint index and next data slot for offline file write preparation");
module_param(file_data_page,int,0400);
MODULE_PARM_DESC(file_data_page,"Hash one interior Data page and its two neighbors; no disk published");
static bool probe_retired;
static bool probe_vfl;
static bool probe_controls;
static bool probe_context;
static bool audit_dirty;
#ifndef K93_LINUX_NAND
module_param(audit_dirty,bool,0400);
#else
module_param_named(recover_dirty,audit_dirty,bool,0400);
MODULE_PARM_DESC(recover_dirty,"Resume a verified interrupted append or seal a verified unchanged dirty marker");
#endif
static bool probe_firmware;
static bool scratch_mlc_only;
module_param(scratch_mlc_only,bool,0400);
MODULE_PARM_DESC(scratch_mlc_only,"Limit the fixed physical survey to MLC rows");
static bool probe_scratch_trial;
module_param(probe_scratch_trial,bool,0400);
MODULE_PARM_DESC(probe_scratch_trial,"Capture both physical views of bank 0 blocks 1968..1970");
static bool probe_scratch_slc;
module_param(probe_scratch_slc,bool,0400);
MODULE_PARM_DESC(probe_scratch_slc,"Read SLC rows of the three surveyed scratch candidates on bank 0");
static bool probe_vfl_journal;
module_param(probe_vfl_journal,bool,0400);
MODULE_PARM_DESC(probe_vfl_journal,"Read both four-replica K93 VFL journal groups in the SLC view");
static bool probe_saved_journal;
module_param(probe_saved_journal,bool,0400);
MODULE_PARM_DESC(probe_saved_journal,"Read the eight previously captured physical journal blocks without VFL discovery");
static bool probe_boot_table;
static unsigned int boot_table_copy;
module_param(probe_boot_table,bool,0400);
module_param(boot_table_copy,uint,0400);
MODULE_PARM_DESC(probe_boot_table,"Capture one boot-table wire image from block 0 using the MLC read view");
MODULE_PARM_DESC(boot_table_copy,"Boot-table copy 0..3, controller times two plus page within block 0");
static bool probe_recovery_heads;
static bool probe_recovery_footers;
module_param(probe_recovery_footers,bool,0400);
MODULE_PARM_DESC(probe_recovery_footers,"Capture discovered data/index block footers for recovery analysis; no disk");
module_param(probe_recovery_heads,bool,0400);
MODULE_PARM_DESC(probe_recovery_heads,"Read first-page metadata of discovered virtual blocks; no disk");
module_param(probe_firmware,bool,0400);
MODULE_PARM_DESC(probe_firmware,"Read firmware identity on both buses; no disk");
static bool checkpoint_scan,context_ready,context_recovery;
module_param(probe_context,bool,0400);
MODULE_PARM_DESC(probe_context,"Inspect newest control records and tails; no disk");
module_param(probe_controls,bool,0400);
MODULE_PARM_DESC(probe_controls,"Read three discovered FTL control headers only; no disk");
module_param(probe_vfl,bool,0400);
MODULE_PARM_DESC(probe_vfl,"Discover VFL only; no FTL checkpoint or disk");
module_param(probe_retired,bool,0400);
MODULE_PARM_DESC(probe_retired,"One SLC retired-block diagnostic, no disk or discovery");
module_param(enable,bool,0400);
MODULE_PARM_DESC(enable,"Explicit enable for the experimental 020076P backend");
static DEFINE_MUTEX(lock);
static void __iomem *fmi,*windows[2],*guards[15];
#ifndef K93_LINUX_NAND
static bool held[15],window_held[2];
#endif
static bool failed,directory_ready,controller_retained;
static bool recovery_ready;
#ifdef K93_LINUX_NAND
static bool readonly_recovery;
static bool incomplete_checkpoint;
static u32 interrupted_token;
module_param(readonly_recovery, bool, 0444);
#endif
static struct k93_recovery_map recovered_map;
static struct k93_system_partition volume_partition;
static bool linux_partition;
module_param(linux_partition,bool,0400);
MODULE_PARM_DESC(linux_partition,"Expose the unencrypted Linux LwVM partition");
/* Which Linux-type LwVM partition the volume driver serves. "Linux" is one
 * filesystem on the whole device. Any other name is a disk with its own
 * partition table, which the kernel scans. */
static char *volume_name="Linux";
module_param(volume_name,charp,0444);
MODULE_PARM_DESC(volume_name,"Name of the Linux-type LwVM partition to expose (letters only)");
static char named_disk[DISK_NAME_LEN];
static bool whole_filesystem(void)
{
 return !strcmp(volume_name,"Linux");
}
static bool volume_name_valid(void)
{
 unsigned i;
 for(i=0;volume_name[i];i++)
  if(i>=16||!((volume_name[i]|32)>='a'&&(volume_name[i]|32)<='z'))return false;
 return i>0;
}
static const char *disk_name(void)
{
 unsigned i;
 if(!linux_partition)return "k93system";
 if(whole_filesystem())return "k93linux1g";
 memcpy(named_disk,"k93",3);
 for(i=0;volume_name[i];i++)named_disk[3+i]=volume_name[i]|32;
 named_disk[3+i]=0;
 return named_disk;
}
static u32 expected_control,expected_ce,control_guard,ce_guard;
static struct k93_pio state;
static u8 raw[K93_PIO_RAW_BYTES],directory[8192],index_page[8192],index_meta[16],data_page[8192];
#ifdef K93_LINUX_NAND
#define K93_REQUEST_PAGES 64
#else
#define K93_REQUEST_PAGES 1
#endif
static u8 xfer[K93_REQUEST_PAGES * 8192];
/* This mode returns from init before VFL discovery or disk registration, so
 * the one captured wire image stays unchanged for the lifetime of the file. */
static bool boot_table_exported;
static struct bin_attribute boot_table_attribute={
 .attr={.name="boot_table_wire",.mode=0400},
 .size=sizeof(raw),.private=raw,.read=sysfs_bin_attr_simple_read
};
static u8 directory_meta[16];
static u32 cached_index=U32_MAX,cached_data=U32_MAX;
static u32 cached_token;
static u8 cached_meta[16];
static struct k93_vfl_map virtual_map;
static struct k93_vfl_entry virtual_entries[4*2048];
static u8 vfl_seed[8192],vfl_seed_meta[16],vfl_snapshot[8192],vfl_snapshot_meta[16];
static u8 vfl_scratch[8192],vfl_scratch_meta[16];
static u8 context_capture[10*8208];
static u32 selected_context_token;
static bool context_exported;
static u8 recovery_heads[1952*24];
static bool heads_exported;
#define FOOTER_RECORD_BYTES (8+8192+16)
#define FOOTER_CAPTURE_BYTES (1952*FOOTER_RECORD_BYTES)
static u8 *recovery_footers;
static bool footers_exported;
static ssize_t footers_read(struct file *file,struct kobject *kobj,struct bin_attribute *attr,
 char *buf,loff_t offset,size_t count)
{
 (void)file;(void)kobj;(void)attr;
 if(offset<0)return -EINVAL;
 if(offset>=FOOTER_CAPTURE_BYTES)return 0;
 count=min_t(size_t,count,FOOTER_CAPTURE_BYTES-(size_t)offset);
 memcpy(buf,recovery_footers+offset,count);return count;
}
static struct bin_attribute footers_attribute={
 .attr={.name="recovery_footers",.mode=0400},.size=FOOTER_CAPTURE_BYTES,.read=footers_read
};
static ssize_t heads_read(struct file *file,struct kobject *kobj,struct bin_attribute *attr,
 char *buf,loff_t offset,size_t count)
{
 (void)file;(void)kobj;(void)attr;
 if(offset<0)return -EINVAL;
 if(offset>=sizeof(recovery_heads))return 0;
 count=min_t(size_t,count,sizeof(recovery_heads)-(size_t)offset);
 memcpy(buf,recovery_heads+offset,count);return count;
}
static struct bin_attribute heads_attribute={
 .attr={.name="recovery_heads",.mode=0400},.size=sizeof(recovery_heads),.read=heads_read
};
static ssize_t context_read(struct file *file,struct kobject *kobj,struct bin_attribute *attr,
 char *buf,loff_t offset,size_t count)
{
 (void)file;(void)kobj;(void)attr;
 if(offset<0)return -EINVAL;
 if(offset>=sizeof(context_capture))return 0;
 count=min_t(size_t,count,sizeof(context_capture)-(size_t)offset);
 memcpy(buf,context_capture+offset,count);return count;
}
static struct bin_attribute context_attribute={
 .attr={.name="context_capture",.mode=0400},.size=sizeof(context_capture),.read=context_read
};
static struct blk_mq_tag_set tags;
static struct gendisk *disk;
static int major;
#include "physical_io.inc"
static int read_vfl(void *ctx,u32 bank,u32 block,u32 page,u8 *main,u8 *meta)
{
 (void)ctx;
 return read_physical(bank,block,page,1,main,meta);
}
static int discover_vfl(void)
{
 /* Backend geometry for the 020076P firmware verified on both buses.
  * Other firmware/row encodings are rejected before discovery. */
 const struct k93_vfl_snapshot_geometry geometry={4,2048,128,1,4};
 const u32 first_blocks[4]={1,1,0,0};
 struct k93_vfl_seed_result seed;
 struct k93_vfl_selection selected;
 u8 digest[32];
 int result;
 result=k93_vfl_find_seed(&geometry,first_blocks,512,read_vfl,NULL,
  vfl_seed,vfl_seed_meta,vfl_scratch,vfl_scratch_meta,&seed);
 if(result){k93_err("k93-storage-ro: seed discovery stopped result=%d reads=%u\n",result,seed.reads);return -EIO;}
 k93_debug("k93-storage-ro: seed bank=%u block=%u sequence=%u reads=%u\n",seed.bank,seed.block,seed.sequence,seed.reads);
 result=k93_vfl_discover_map(vfl_seed,vfl_seed_meta,&geometry,256,read_vfl,NULL,
  vfl_snapshot,vfl_snapshot_meta,vfl_scratch,vfl_scratch_meta,&selected,
  &virtual_map,virtual_entries,ARRAY_SIZE(virtual_entries));
 if(result){k93_err("k93-storage-ro: map discovery stopped result=%d reads=%u\n",result,selected.reads);return -EIO;}
 k93_debug("k93-storage-ro: discovered VFL group=%u page=%u sequence=%u virtual_blocks=%u\n",
  selected.group,selected.page,selected.sequence,virtual_map.virtual_blocks);
 if(READ_ONCE(log_level)>=7){sha256((u8 *)virtual_entries,virtual_map.count*sizeof(*virtual_entries),digest);
 k93_debug("k93-storage-ro: VFL map sha256=%*phN\n",32,digest);
 }
 return 0;
}
#include "reserve_probe.inc"

#define JOURNAL_RECORD_BYTES (K93_PIO_RAW_BYTES + 1)
static struct bin_attribute journal_attribute = {
 .attr={.name="vfl_journal",.mode=0400},.size=8*128*JOURNAL_RECORD_BYTES,
 .read=sysfs_bin_attr_simple_read
};
static bool journal_exported;

static struct bin_attribute slc_attribute = {
 .attr={.name="scratch_slc",.mode=0400},.size=3*128*JOURNAL_RECORD_BYTES,
 .read=sysfs_bin_attr_simple_read
};
static bool slc_exported;

#include "scratch_trial.inc"

static int capture_scratch_slc(void)
{
 const struct k93_vfl_snapshot_geometry geometry={4,2048,128,1,4};
 struct k93_vfl_snapshot_address fragment;
 struct k93_reserve_gate map_check={0};
 unsigned block,page;
 u8 *record;
 int ret;
 if(k93_vfl_snapshot_map_address(vfl_snapshot,vfl_snapshot_meta,&geometry,0,0,0,&fragment))
  return -EINVAL;
 ret=read_vfl(NULL,fragment.bank,fragment.block,fragment.page,vfl_scratch,vfl_scratch_meta);
 if(ret!=K93_STORAGE_READ_DATA)return -EIO;
 if(k93_reserve_arm(&map_check,&virtual_map,0,1969,vfl_scratch,vfl_scratch_meta))return -EPERM;
 record=vmalloc(slc_attribute.size);
 if(!record)return -ENOMEM;
 slc_attribute.private=record;
 for(block=1968;block<=1970;block++)for(page=0;page<128;page++){
  ret=read_vfl(NULL,0,block,page,vfl_scratch,vfl_scratch_meta);
  if(ret!=K93_STORAGE_READ_DATA&&ret!=K93_STORAGE_READ_ERASED){
   k93_err("k93-storage-ro: SLC scratch survey stopped block=%u page=%u result=%d\n",block,page,ret);
   return -EIO;
  }
  memcpy(record,raw,sizeof(raw));record[sizeof(raw)]=state.status;
  record+=JOURNAL_RECORD_BYTES;
 }
 ret=sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj,&slc_attribute);
 if(!ret)slc_exported=true;
 return ret;
}


static int capture_vfl_journal(bool use_snapshot)
{
 const struct k93_vfl_snapshot_geometry geometry={4,2048,128,1,4};
 struct k93_vfl_snapshot_address addr;
 const unsigned int slots=8;
 unsigned slot,page;
 u8 *record;
 int ret;

 /* Resolve all eight blocks before the first capture read and enforce the
  * exact address set established by this device's preserved snapshot. */
 for(slot=0;use_snapshot&&slot<slots;slot++){
  ret=k93_vfl_snapshot_group_address(vfl_snapshot,vfl_snapshot_meta,&geometry,
    slot/4,0,slot%4,&addr);
  if(ret||addr.bank!=2+slot%2||addr.block!=1+slot/2)return -EPERM;
 }
 record=vmalloc(journal_attribute.size);
 if(!record)return -ENOMEM;
 journal_attribute.private=record;
 for(slot=0;slot<slots;slot++)for(page=0;page<128;page++){
  ret=read_physical(2+slot%2,1+slot/2,page,1,vfl_scratch,vfl_scratch_meta);
  if(ret!=K93_STORAGE_READ_DATA&&ret!=K93_STORAGE_READ_ERASED){
   k93_err("k93-storage-ro: VFL journal stopped at slot=%u page=%u result=%d\n",slot,page,ret);
   return -EIO;
  }
  memcpy(record,raw,sizeof(raw));
  record[sizeof(raw)]=state.status;
  record+=JOURNAL_RECORD_BYTES;
 }
 ret=sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj,&journal_attribute);
 if(!ret)journal_exported=true;
 return ret;
}

static int read_token(u32 token,u8 *main,u8 meta[16])
{
 struct k93_vfl_entry physical;u32 page;
 if(k93_vfl_translate(&virtual_map,token,&physical,&page))return -EIO;
 return read_physical(physical.bank,physical.block,page,0,main,meta);
}
static u32 context_word(const u8 *p)
{return p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
static int capture_recovery_heads(void)
{
 u32 block,j;int result;u8 *record;
 if(virtual_map.virtual_blocks!=1952)return -EINVAL;
 memset(recovery_heads,0xff,sizeof(recovery_heads));
 checkpoint_scan=true;
 for(block=0;block<virtual_map.virtual_blocks;block++){
  result=read_token(block*virtual_map.banks*virtual_map.pages_per_block,vfl_scratch,vfl_scratch_meta);
  if(result!=K93_STORAGE_READ_DATA&&result!=K93_STORAGE_READ_ERASED){
   checkpoint_scan=false;return -EIO;
  }
  record=recovery_heads+block*24;
  for(j=0;j<4;j++){record[j]=block>>(8*j);record[4+j]=(u32)result>>(8*j);}
  if(result==K93_STORAGE_READ_DATA)memcpy(record+8,vfl_scratch_meta,16);
  if((block&127)==127)k93_debug("k93-storage-ro: recovery heads captured=%u\n",block+1);
 }
 checkpoint_scan=false;
 return 0;
}
static int capture_recovery_footers(void)
{
 u32 block,j,stride=virtual_map.banks*virtual_map.pages_per_block;int result;u8 *record,*head;
 if(virtual_map.virtual_blocks!=1952||stride!=1024)return -EINVAL;
 recovery_footers=vmalloc(FOOTER_CAPTURE_BYTES);
 if(!recovery_footers)return -ENOMEM;
 memset(recovery_footers,0xff,FOOTER_CAPTURE_BYTES);
 checkpoint_scan=true;
 for(block=0;block<virtual_map.virtual_blocks;block++){
  head=recovery_heads+block*24;record=recovery_footers+block*FOOTER_RECORD_BYTES;
  result=2; /* Not read: erased/control/other header. */
  if(context_word(head+4)==K93_STORAGE_READ_DATA&&(head[8]==0||head[8]==0x1e)){
   result=read_token(block*stride+stride-1,vfl_scratch,vfl_scratch_meta);
   if(result!=K93_STORAGE_READ_DATA&&result!=K93_STORAGE_READ_ERASED){checkpoint_scan=false;return -EIO;}
   if(result==K93_STORAGE_READ_DATA){memcpy(record+8,vfl_scratch,8192);memcpy(record+8+8192,vfl_scratch_meta,16);}
  }
  for(j=0;j<4;j++){record[j]=block>>(8*j);record[4+j]=(u32)result>>(8*j);}
  if((block&127)==127)k93_debug("k93-storage-ro: recovery footers captured=%u\n",block+1);
 }
 checkpoint_scan=false;return 0;
}
static int check_context_reverse(void)
{
 const u8 *reverse=context_capture+8208,*dir=context_capture+4*8208;
 u32 block=context_word(context_capture+12),entry,slot,later,lpn,token,actual;
 u32 reads=0,checked=0,mismatches=0;bool needed;
 if(block>=virtual_map.virtual_blocks)return -EIO;
 for(slot=1024;slot<2048;slot++)if(context_word(reverse+4*slot)!=U32_MAX)return -EIO;
 for(slot=0;slot<1024;slot++){
  lpn=context_word(reverse+4*slot);
  if(lpn!=U32_MAX&&lpn>=context_word(context_capture+8))return -EIO;
 }
 for(entry=0;entry<976;entry++){
  needed=false;
  for(slot=0;slot<1024;slot++){
   lpn=context_word(reverse+4*slot);
   if(lpn!=U32_MAX&&lpn/2048==entry){needed=true;break;}
  }
  if(!needed)continue;
  token=context_word(dir+4*entry);
  if(read_token(token,index_page,index_meta))return -EIO;
  reads++;
  for(slot=0;slot<1024;slot++){
   lpn=context_word(reverse+4*slot);
   if(lpn==U32_MAX||lpn/2048!=entry)continue;
   /* Later appends supersede earlier entries for the same logical page. */
   for(later=slot+1;later<1024;later++)if(context_word(reverse+4*later)==lpn)break;
   if(later<1024)continue;
   if(index_meta[0]!=0x1e||context_word(index_meta+12)!=entry*2048)return -EIO;
   actual=context_word(index_page+4*(lpn%2048));
   if(actual!=block*virtual_map.banks*virtual_map.pages_per_block+slot){
    k93_debug("k93-storage-ro: reverse-map difference lpn=%u slot=%u index_token=%u reverse_token=%u\n",
      lpn,slot,actual,block*virtual_map.banks*virtual_map.pages_per_block+slot);
    mismatches++;
   }
   checked++;
  }
 }
 k93_debug("k93-storage-ro: data reverse map inspected pages=%u index_reads=%u differences=%u; diagnostic only\n",checked,reads,mismatches);
 return 0;
}
static int capture_context(u32 token,u64 generation)
{
 u32 i,j;u64 observed;u8 digest[32];
 for(i=0;i<10;i++){
  int status=read_token(token+i,vfl_scratch,vfl_scratch_meta);
  if(status==K93_STORAGE_READ_ERASED)return -ENODATA;
  if(status!=K93_STORAGE_READ_DATA)return -EIO;
  observed=0;for(j=0;j<6;j++)observed|=(u64)vfl_scratch_meta[2+j]<<(8*j);
  if(vfl_scratch_meta[0]!=0x1f||observed!=generation)return -EUCLEAN;
  memcpy(context_capture+i*8208,vfl_scratch,8192);
  memcpy(context_capture+i*8208+8192,vfl_scratch_meta,16);
 }
 if(READ_ONCE(log_level)>=7){sha256(context_capture,sizeof(context_capture),digest);
 k93_debug("k93-storage-ro: context capture token=%u pages=10 generation=%llu sha256=%*phN\n",
  token,(unsigned long long)generation,32,digest);
 }
 selected_context_token=token;
 context_ready=!context_recovery;
 return probe_context&&!context_recovery?check_context_reverse():0;
}
#ifdef K93_LINUX_NAND
/* A missing body page with a blank commit tail is an interrupted candidate.
 * Only its immediate marked predecessor can describe the last committed map.
 * At ring rotation this predecessor lives in the preceding control block. */
static int capture_predecessor(u32 next, u32 old_block, u64 next_generation)
{
 const struct k93_context_geometry geometry={3,1985640,976,1,2048,0x63};
 struct k93_context_header h;
 u32 prev=next%1024 ? next-11 : old_block*1024+1012;
 int rc;

 if(!next_generation || prev/1024>=1952)return -EUCLEAN;
 rc=read_token(prev,vfl_scratch,vfl_scratch_meta);
 if(rc!=K93_STORAGE_READ_DATA)return rc==K93_STORAGE_READ_ERASED ? -EUCLEAN : -EIO;
 if(k93_context_parse(vfl_scratch,vfl_scratch_meta,&geometry,prev,1952*1024,&h) ||
    h.generation+1!=next_generation)return -EUCLEAN;
 for(u32 t=next+10;t/1024==next/1024;++t){
  rc=read_token(t,vfl_scratch,vfl_scratch_meta);
  if(rc!=K93_STORAGE_READ_ERASED)return rc==K93_STORAGE_READ_DATA ? -EUCLEAN : -EIO;
 }
 context_recovery=true;
 rc=capture_context(prev,h.generation);
 if(rc)return rc;
 rc=read_token(prev+10,vfl_scratch,vfl_scratch_meta);
 if(rc!=K93_STORAGE_READ_DATA)return rc==K93_STORAGE_READ_ERASED ? -EUCLEAN : -EIO;
 if(memcmp(vfl_scratch,context_capture+2*8208,8192) ||
    memcmp(vfl_scratch_meta,context_capture+2*8208+8192,16))return -EUCLEAN;
 interrupted_token=next;
 incomplete_checkpoint=true;
 return 0;
}
#endif
static int read_control_headers(void)
{
 u32 blocks[3],i,j,token,newest=0,valid=0,last_token=U32_MAX;u8 digest[32];
 struct k93_context_header headers[3]={{0}},header;
 /* Verified current backend geometry; not derived from untrusted headers. */
 const struct k93_context_geometry geometry={3,1985640,976,1,2048,0x63};
 u32 stride=virtual_map.banks*virtual_map.pages_per_block;
 u32 capacity=virtual_map.virtual_blocks*stride;
 u64 previous=0;
 for(i=0;i<3;i++){
  blocks[i]=vfl_snapshot[0x54+2*i]|((u32)vfl_snapshot[0x55+2*i]<<8);
  if(blocks[i]>=virtual_map.virtual_blocks)return -EUCLEAN;
  for(j=0;j<i;j++)if(blocks[i]==blocks[j])return -EUCLEAN;
 }
 for(i=0;i<3;i++){
  int result;
  token=blocks[i]*virtual_map.banks*virtual_map.pages_per_block;
  result=read_token(token,vfl_scratch,vfl_scratch_meta);
  if(result==K93_STORAGE_READ_ERASED)continue;
  if(result)return -EIO;
  if(k93_context_parse(vfl_scratch,vfl_scratch_meta,&geometry,token,capacity,&headers[i]))return -EUCLEAN;
  for(j=0;j<i;j++)if(headers[j].valid&&headers[i].generation==headers[j].generation)return -EUCLEAN;
  if(!valid||headers[i].generation>headers[newest].generation)newest=i;
  valid++;
  if(READ_ONCE(log_level)>=7){sha256(vfl_scratch,sizeof(vfl_scratch),digest);
  k93_debug("k93-storage-ro: control index=%u block=%u token=%u meta=%*phN sha256=%*phN\n",
   i,blocks[i],token,16,vfl_scratch_meta,32,digest);
 }
  /* printk hex buffers are limited to 64 bytes per conversion. */
  for(j=0;j<160;j+=32)
   k93_debug("k93-storage-ro: control index=%u offset=%u bytes=%*phN\n",i,j,32,vfl_scratch+j);
 }
 if(!valid){
  context_recovery=true;
  k93_debug("k93-storage-ro: no written control headers; reconstruct from data blocks\n");
  return 0;
 }
 if(probe_context||checkpoint_scan){
  /* Context length 10 and stride 11 were replayed from Apple's size
   * arithmetic for this backend geometry. This is inspection, not selection. */
  for(i=0;i+10<stride;i+=11){
   int result;
   token=blocks[newest]*stride+i;
   result=read_token(token,vfl_scratch,vfl_scratch_meta);
   if(result==K93_STORAGE_READ_ERASED){
    k93_debug("k93-storage-ro: context end block=%u offset=%u token=%u erased=1\n",blocks[newest],i,token);
    if(!i)return -EIO;
    context_recovery=true;
    k93_debug("k93-storage-ro: recovery checkpoint token=%u generation=%llu; reconstructing in RAM\n",
     token-11,(unsigned long long)previous);
    /* Keep the marked predecessor until its directory can be verified. */
#ifdef K93_LINUX_NAND
    return capture_context(token-11,previous);
#else
    return (probe_context||audit_dirty)?capture_context(token-11,previous):0;
#endif
   }
   if(result)return -EIO;
   if(k93_context_parse(vfl_scratch,vfl_scratch_meta,&geometry,token,capacity,&header)){
#ifdef K93_LINUX_NAND
    if(i)return capture_predecessor(token,blocks[(newest+2)%3],previous+1);
#endif
    return -EUCLEAN;
   }
   if(i&&header.generation<=previous)return -EUCLEAN;
   previous=header.generation;
   last_token=token;
   if(READ_ONCE(log_level)>=7){sha256(vfl_scratch,sizeof(vfl_scratch),digest);
   k93_debug("k93-storage-ro: context block=%u offset=%u token=%u generation=%llu directory=%u sha256=%*phN\n",
    blocks[newest],i,token,(unsigned long long)header.generation,header.directory_token,32,digest);
 }
   result=read_token(token+10,vfl_scratch,vfl_scratch_meta);
   if(result<0||result==K93_STORAGE_READ_RETIRED)return -EIO;
   if(result==K93_STORAGE_READ_ERASED){
    k93_debug("k93-storage-ro: context tail token=%u erased=1; loading normal checkpoint\n",token+10);
    int rc=capture_context(token,header.generation);
#ifdef K93_LINUX_NAND
    if(rc==-ENODATA||rc==-EUCLEAN)
     return capture_predecessor(token,blocks[(newest+2)%3],header.generation);
#endif
    return rc;
   }
   if(READ_ONCE(log_level)>=7){sha256(vfl_scratch,sizeof(vfl_scratch),digest);
   k93_debug("k93-storage-ro: context tail token=%u meta=%*phN sha256=%*phN\n",token+10,16,vfl_scratch_meta,32,digest);
 }
  }
  if(last_token!=U32_MAX){
   context_recovery=true;
   k93_debug("k93-storage-ro: full control block; recovery checkpoint token=%u\n",last_token);
#ifdef K93_LINUX_NAND
   return capture_context(last_token,previous);
#else
   return (probe_context||audit_dirty)?capture_context(last_token,previous):0;
#endif
  }
 }
 return 0;
}
static int load_index_page(u32 token)
{
 if (cached_index == token)
  return 0;
 cached_index = U32_MAX;
 if (read_token(token, index_page, index_meta))
  return -EIO;
 cached_index = token;
 return 0;
}
#ifdef K93_LINUX_NAND
#include "volume_index_cache.inc"
#endif
static int mapped_data_token(u32 index, u32 lpn, u32 *token)
{
#ifdef K93_LINUX_NAND
 if (volume_indexes)
  return volume_data_token(index, lpn, token);
 if (cached_index == index)
  ++volume_index_hits;
 else
  ++volume_index_reads;
#endif
 if (load_index_page(index))
  return -EIO;
 return k93_data_token(index_page, index_meta, lpn, token);
}
typedef int (*data_reader)(u32 token, u8 *main, u8 meta[16]);
static int read_parent_page(u32 lpn, bool allow_hole, data_reader read_data)
{
 u32 token=U32_MAX;u8 meta[16]={0};
 const char *stage="recovery";
 int mapped;
 if(failed||(!directory_ready&&!recovery_ready)||lpn>=976u*2048u)return -EIO;
 if(cached_data==lpn)return 0;
 if(recovery_ready){
  if(lpn>=recovered_map.logical_pages)goto bad_map;
  token=recovered_map.tokens[lpn];
  if(token==U32_MAX && allow_hole)goto hole;
  if(token>=recovered_map.virtual_blocks*recovered_map.pages_per_block)goto bad_map;
  goto data_read;
 }
 stage="directory";
 mapped=k93_index_token(directory,directory_meta,lpn,&token);
 if(mapped==K93_MAP_UNMAPPED && allow_hole)goto hole;
 if(mapped)goto bad_map;
 stage="index";
 mapped=mapped_data_token(token,lpn,&token);
 if(mapped==K93_MAP_UNMAPPED && allow_hole)goto hole;
 if(mapped)goto bad_map;
data_read:
 stage="data";
 if(read_data(token,data_page,meta))return -EIO;
 if(k93_data_matches(meta,lpn))goto bad_map;
 if(file_data_page>=0){cached_token=token;memcpy(cached_meta,meta,sizeof(cached_meta));}
 cached_data=lpn;return 0;
hole:
 cached_data=U32_MAX;
 memset(data_page,0,8192);
 return 0;
bad_map:
 failed=true;
 if(file_data_page>=0){
  u32 word=lpn%2048;
  k93_err("k93-storage-ro: file mapping rejected lpn=%u stage=%s checkpoint=%u directory=%u index_meta=%*phN entry=%u token=%u data_meta=%*phN\n",
   lpn,stage,selected_context_token,context_word(directory+4*(lpn/2048)),16,index_meta,
   context_word(index_page+4*word),token,16,meta);
  if(!strcmp(stage,"index")&&word+2<2048)
   k93_err("k93-storage-ro: successive index entries %u %u %u\n",
    context_word(index_page+4*word),context_word(index_page+4*(word+1)),context_word(index_page+4*(word+2)));
 }else k93_err("k93-storage-ro: mapping rejected lpn=%u; no retry\n",lpn);
 return -EIO;
}
static int parent_page(u32 lpn)
{
 return read_parent_page(lpn,false,read_token);
}
static int discover_partition(void)
{
 if(volume_partition.valid)return 0;
 if(parent_page(0))return -EIO;
 /* This backend currently supports the verified 8KiB CX01 / 16MiB LwVM
  * chunk format. Other capacities/formats need discovered profile support. */
 if(linux_partition){
  memcpy(xfer,data_page,4096);
  if(parent_page(2047) || memcmp(xfer,data_page,4096) ||
     k93_lwvm_named(data_page,16u<<20,volume_name,&volume_partition)){
   failed=true;return -EINVAL;
  }
 }else if(k93_lwvm_system(data_page,16u<<20,&volume_partition)){
  failed=true;return -EINVAL;
 }
 return 0;
}
static int logical_page_with(u32 relative, data_reader read_data)
{
 u32 lpn;
 if(failed||discover_partition()||k93_lwvm_system_lpn(&volume_partition,relative,&lpn))return -EIO;
 return read_parent_page(lpn,linux_partition,read_data);
}
static int logical_page(u32 relative)
{
 return logical_page_with(relative,read_token);
}
#include "file_snapshot.inc"

/* Readback after a native update must not depend on the next append slots
 * being eligible for another update. Capture exactly the selected checkpoint
 * token and the three file records already read by inspect_file_pages(). */
static u8 file_page_records[4 + 3 * SNAP_PAGE];
static bool file_pages_exported;
static struct bin_attribute file_pages_attribute = {
 .attr={.name="file_page_records",.mode=0400},.size=sizeof(file_page_records),
 .private=file_page_records,.read=sysfs_bin_attr_simple_read
};

/* Two LwVM sectors (main+native metadata) and three little-endian data
 * tokens. U32_MAX explicitly encodes an absent mapping, not an erased NAND
 * row or a claim about the bytes synthesized by a filesystem reader. */
#define FREE_CHUNK 953u
static u8 free_layout[2*SNAP_PAGE+3*4];
static bool free_layout_exported;
static struct bin_attribute free_layout_attribute = {
 .attr={.name="free_sector_layout",.mode=0400},.size=sizeof(free_layout),
 .private=free_layout,.read=sysfs_bin_attr_simple_read
};

static int check_free_layout(struct k93_system_partition *part)
{
 unsigned i;
 if(!context_ready||!directory_ready||context_recovery)return -EINVAL;
 for(i=0;i<2;i++){
  u8 *record=free_layout+i*SNAP_PAGE;
  if(parent_page(i?2047:0)||k93_lwvm_data(data_page,16u<<20,part)||
     get_unaligned_le16(data_page+2048+2*FREE_CHUNK)!=0xf111)return -EINVAL;
  memcpy(record,data_page,8192);
  memcpy(record+8192,cached_meta,16);
 }
 return memcmp(free_layout,free_layout+SNAP_PAGE,4096)?-EUCLEAN:0;
}

static int read_free_sector(u32 lpn,u8 *record,u32 *selected)
{
 u32 idx=lpn/2048,token=context_word(directory+4*idx);
 if(directory_meta[0]!=0x1f)return -EUCLEAN;
 if(token!=U32_MAX){
  if(token>=K93_VIRTUAL_PAGES||read_token(token,vfl_scratch,vfl_scratch_meta)||
     vfl_scratch_meta[0]!=0x1e||context_word(vfl_scratch_meta+12)!=idx*2048)
   return -EUCLEAN;
  token=context_word(vfl_scratch+4*(lpn%2048));
 }
 *selected=token;
 if(token==U32_MAX){
  memset(record,0xff,SNAP_PAGE);
  return 0;
 }
 if(token>=K93_VIRTUAL_PAGES||parent_page(lpn)||cached_token!=token)return -EIO;
 memcpy(record,data_page,8192);memcpy(record+8192,cached_meta,16);
 return 0;
}

static int inspect_file_pages(void)
{
 struct k93_system_partition *part;
 struct k93_vfl_entry physical;
 u32 page,lpns[3],relative,token,i;
 u8 digest[32],*record;
 int ret=-EINVAL;
 part=kzalloc(sizeof(*part),GFP_KERNEL);
 if(!part)return -ENOMEM;
 if(probe_free_sector){
  if(check_free_layout(part))goto done;
 }else{
  if(parent_page(0)||k93_lwvm_data(data_page,16u<<20,part))goto done;
  if(file_data_page<1||(u64)(file_data_page+2ULL)*8192>part->bytes)goto done;
 }
 for(i=0;i<3;i++){
  relative=file_data_page-1+i;
  record=file_page_records+4+i*SNAP_PAGE;
  if(probe_free_sector){
   lpns[i]=FREE_CHUNK*2048+i;
   if(read_free_sector(lpns[i],record,&token))goto done;
   put_unaligned_le32(token,free_layout+2*SNAP_PAGE+i*4);
   if(token==U32_MAX){
    k93_info("k93-storage-ro: free sector lpn=%u unallocated\n",lpns[i]);
    continue;
   }
  }else{
   if(k93_lwvm_system_lpn(part,relative,&lpns[i])||parent_page(lpns[i]))goto done;
   token=cached_token;
   memcpy(record,data_page,8192);memcpy(record+8192,cached_meta,16);
  }
  if(k93_vfl_translate(&virtual_map,token,&physical,&page))goto done;
  sha256(record,8192,digest);
  k93_info("k93-storage-ro: file relative=%u lpn=%u token=%u bank=%u block=%u page=%u meta=%*phN sha256=%*phN\n",
           relative,lpns[i],token,physical.bank,physical.block,page,16,record+8192,32,digest);
 }
 if(probe_free_sector){
  ret=sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj,&free_layout_attribute);
  if(ret)goto done;
  free_layout_exported=true;
 }
 if(snapshot_file){
  ret=snapshot_file_inputs(lpns,file_page_records+4);
  if(ret)goto done;
 }
 if(context_ready){
  ret=sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj,&context_attribute);
  if(ret)goto done;
  context_exported=true;
  if(!snapshot_file){
   put_unaligned_le32(selected_context_token,file_page_records);
   ret=sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj,&file_pages_attribute);
   if(ret)goto done;
   file_pages_exported=true;
  }
 }
 ret=0;
done:
 kfree(part);return ret;
}
#ifdef K93_LINUX_NAND
#include "linux_volume.inc"
#include "paired_read.inc"
#include "data_tail_audit.inc"
#endif
static blk_status_t queue_rq(struct blk_mq_hw_ctx *hctx,const struct blk_mq_queue_data *bd)
{
 struct request *rq=bd->rq;struct req_iterator iter;struct bio_vec bv;
 u64 offset=(u64)blk_rq_pos(rq)*512;u32 length=blk_rq_bytes(rq),done=0;
 blk_status_t status=BLK_STS_OK;(void)hctx;
 blk_mq_start_request(rq);
#ifdef K93_LINUX_NAND
 if(req_op(rq)!=REQ_OP_READ){
  mutex_lock(&lock);
  status=errno_to_blk_status(linux_write_request(rq));
  mutex_unlock(&lock);
  goto end;
 }
#endif
 if(req_op(rq)!=REQ_OP_READ||!length||length>sizeof(xfer)||
    length>volume_partition.bytes||offset>volume_partition.bytes-length){status=BLK_STS_IOERR;goto end;}
 mutex_lock(&lock);
 while(done<length){
  u32 within=offset%8192,n=min(length-done,8192-within);
  const u8 *src=data_page;
#ifdef K93_LINUX_NAND
  struct k93_cached_page *dirty=dirty_page(offset/8192);
  if(failed){status=BLK_STS_IOERR;break;}
  if (!dirty && !within && ((length - done >= 16384 && READ_ONCE(pair_read)) ||
                            (length - done >= 8192 && READ_ONCE(dma_read)))) {
   int rc = read_requested_run(offset / 8192, (length - done) / 8192, xfer + done);
   if (rc < 0) {status=BLK_STS_IOERR;break;}
   if (rc) {done+=rc*8192;offset+=rc*8192;continue;}
  }
  if(dirty){
   if(read_cached_range(dirty,within,n)){status=BLK_STS_IOERR;break;}
   src=dirty->data;
  }
  else if(logical_page_with(offset/8192,READ_ONCE(dma_read) ? read_token_dma : read_token)){
   status=BLK_STS_IOERR;break;
  }
#else
  if(logical_page(offset/8192)){status=BLK_STS_IOERR;break;}
#endif
  memcpy(xfer+done,src+within,n);offset+=n;done+=n;
 }
 if(status==BLK_STS_OK){
  done=0;rq_for_each_segment(bv,rq,iter){memcpy_to_bvec(&bv,xfer+done);done+=bv.bv_len;}
 }
 mutex_unlock(&lock);
end:blk_mq_end_request(rq,status);return BLK_STS_OK;
}
static const struct blk_mq_ops mq_ops={.queue_rq=queue_rq};
static const struct block_device_operations fops={
 .owner=THIS_MODULE,
#ifdef K93_LINUX_NAND
 .release=linux_disk_release,
#endif
};
static int rebuild_recovery_map(void)
{
 struct k93_recovery_block *blocks=NULL;
 struct k93_recovery_page *pages=NULL;
 u32 block,n=0,i,j,slot,count,lpn,closed=0,scanned=0;u64 generation;
 int ret,result;u8 *head;
 k93_info("k93-storage-ro: rebuilding logical-page map in RAM\n");
 ret=capture_recovery_heads();if(ret)return ret;
 blocks=vmalloc(1952*sizeof(*blocks));pages=vmalloc(1023*sizeof(*pages));
 recovered_map.tokens=vmalloc(1985640u*sizeof(u32));
 if(!blocks||!pages||!recovered_map.tokens){ret=-ENOMEM;goto done;}
 for(block=0;block<1952;block++){
  head=recovery_heads+block*24;
  if(context_word(head+4)==K93_STORAGE_READ_ERASED)continue;
  if(context_word(head+4)!=K93_STORAGE_READ_DATA){ret=-EIO;goto done;}
  if(head[8]==0x1e||head[8]==0x1f)continue;
  if(head[8]!=0||context_word(head+20)>=1985640){ret=-EINVAL;goto done;}
  generation=0;for(j=0;j<6;j++)generation|=(u64)head[10+j]<<(8*j);
  blocks[n].generation=generation;blocks[n++].block=block;
 }
 if(!n||k93_recovery_order(blocks,n,1952)||
    k93_recovery_init(&recovered_map,recovered_map.tokens,1985640,1952,1024)){
  ret=-EINVAL;goto done;
 }
 checkpoint_scan=true;
 for(i=0;i<n;i++){
  block=blocks[i].block;generation=blocks[i].generation;
  result=read_token(block*1024+1023,vfl_scratch,vfl_scratch_meta);
  if(result!=K93_STORAGE_READ_DATA&&result!=K93_STORAGE_READ_ERASED){ret=-EIO;goto done;}
  if(result==K93_STORAGE_READ_DATA&&vfl_scratch_meta[0]==0x1c){
   ret=k93_recovery_data_footer(&recovered_map,block,generation,vfl_scratch,8192,vfl_scratch_meta);
   closed++;
  }else{
   count=0;
   for(slot=0;slot<1023;slot++){
    result=read_token(block*1024+slot,vfl_scratch,vfl_scratch_meta);
    if(result!=K93_STORAGE_READ_DATA&&result!=K93_STORAGE_READ_ERASED){ret=-EIO;goto done;}
    if(!slot&&(result!=K93_STORAGE_READ_DATA||memcmp(vfl_scratch_meta,recovery_heads+block*24+8,16))){ret=-EIO;goto done;}
    lpn=result==K93_STORAGE_READ_DATA?context_word(vfl_scratch_meta+12):U32_MAX;
    if(result==K93_STORAGE_READ_DATA&&vfl_scratch_meta[0]==0&&lpn<1985640){
     pages[count].slot=slot;pages[count++].lpn=lpn;
    }else if(!i)break; /* Native newest-open-block scan ends at first non-data. */
   }
   ret=k93_recovery_data_pages(&recovered_map,block,generation,pages,count);
   scanned++;
   k93_debug("k93-storage-ro: recovery page scan block=%u valid_pages=%u\n",block,count);
  }
  if(ret){ret=-EINVAL;goto done;}
  if((i&127)==127)k93_debug("k93-storage-ro: recovery mapped_blocks=%u\n",i+1);
 }
 recovery_ready=true;ret=0;
 k93_info("k93-storage-ro: recovery map ready data_blocks=%u closed=%u scanned=%u; RAM only\n",n,closed,scanned);
done:
 checkpoint_scan=false;vfree(blocks);vfree(pages);return ret;
}
#include "dirty_audit.inc"
#ifdef K93_LINUX_NAND
#include "checkpoint_verify.inc"
#include "checkpoint_resume.inc"
#include "checkpoint_mount.inc"
#endif
#ifndef K93_LINUX_NAND
#include "data_victim_capture.inc"
#endif
static void release_all(void)
{
#ifdef K93_LINUX_NAND
 if(notifier_active)unregister_reboot_notifier(&cache_notifier);
 cancel_delayed_work_sync(&cache_flush_work);
 cancel_delayed_work_sync(&frontier_seal_work);
 close_map_hash_queue();
 kvfree(volume_indexes);
#else
 int i;
 if(victim_attribute.private){
  sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj,&victim_attribute);
  vfree(victim_attribute.private);victim_attribute.private=NULL;
 }
#endif
 release_scratch_trial();
 if(boot_table_exported)
  sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj,&boot_table_attribute);
 boot_table_exported=false;
 if(journal_exported)sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj,&journal_attribute);
 journal_exported=false;vfree(journal_attribute.private);journal_attribute.private=NULL;
 if(slc_exported)sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj,&slc_attribute);
 slc_exported=false;vfree(slc_attribute.private);slc_attribute.private=NULL;
 release_reserve();
 if(free_layout_exported)sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj,&free_layout_attribute);
 free_layout_exported=false;
 if(file_pages_exported)sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj,&file_pages_attribute);
 file_pages_exported=false;
 if(file_controls_exported)sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj,&controls_attribute);
 file_controls_exported=false;
 if(file_snapshot_exported)sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj,&snapshot_attribute);
 file_snapshot_exported=false;vfree(file_snapshot);file_snapshot=NULL;
 if(footers_exported){sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj,&footers_attribute);footers_exported=false;}
  release_dirty_audit();
 if(heads_exported){sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj,&heads_attribute);heads_exported=false;}
 if(context_exported){sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj,&context_attribute);context_exported=false;}
 vfree(recovery_footers);recovery_footers=NULL;
 vfree(recovered_map.tokens);recovered_map.tokens=NULL;recovery_ready=false;
#ifdef K93_LINUX_NAND
 kvfree(write_pages);
 kvfree(pending);
 k93_linux_hw_close();
#else
 for(i=14;i>=0;i--){if(i>=6&&i<=9)continue;if(guards[i])iounmap(guards[i]);if(held[i])release_mem_region(addr[i],4);}
 for(i=1;i>=0;i--){if(windows[i])iounmap(windows[i]);if(window_held[i])release_mem_region(0x31200000+i*0x100000,0x100000);}
#endif
}
static int __init init(void)
{
 int i,ret=-EBUSY;
 struct queue_limits lim={.logical_block_size=512,.physical_block_size=8192,
  .max_hw_sectors=sizeof(xfer)/512,.max_segments=sizeof(xfer)/512,.max_segment_size=sizeof(xfer)};
 if(!enable||!of_machine_is_compatible("apple,k93ap"))return -ENODEV;
 if(!volume_name_valid())return -EINVAL;
#ifndef K93_LINUX_NAND
 if(data_victim < -1 || data_victim >= 1952)return -EINVAL;
 if(data_victim >= 0 && (reserve_bank!=-1||reserve_centre!=-1||file_data_page!=-1||
    probe_free_sector||snapshot_file||linux_partition||probe_retired||probe_vfl||
    probe_controls||probe_context||probe_firmware||probe_recovery_heads||probe_recovery_footers||
    probe_boot_table||probe_vfl_journal||probe_saved_journal||probe_scratch_slc||probe_scratch_trial))
  return -EINVAL;
#endif
 if(scratch_mlc_only && !probe_scratch_trial)return -EINVAL;
 if(probe_vfl_journal+probe_saved_journal+probe_boot_table+probe_scratch_slc+probe_scratch_trial>1)return -EINVAL;
 if(boot_table_copy>3||(boot_table_copy&&!probe_boot_table))return -EINVAL;
 if((probe_boot_table||probe_vfl_journal||probe_saved_journal||probe_scratch_slc||probe_scratch_trial)&&(reserve_bank!=-1||reserve_centre!=-1||file_data_page!=-1||
    snapshot_file||probe_retired||probe_vfl||probe_controls||probe_context||
    probe_firmware||probe_recovery_heads||probe_recovery_footers))return -EINVAL;
 if(probe_free_sector && file_data_page!=1)return -EINVAL;
 if(snapshot_file&&file_data_page<1)return -EINVAL;
 if(file_data_page != -1 && (file_data_page<1||reserve_bank!=-1||reserve_centre!=-1||
    probe_retired||probe_vfl||probe_controls||probe_context||probe_firmware||
    probe_recovery_heads||probe_recovery_footers))return -EINVAL;
 if((reserve_bank!=-1||reserve_centre!=-1)&&
    (reserve_bank<0||reserve_bank>3||reserve_centre<1947||reserve_centre>2046||
     probe_retired||probe_vfl||probe_controls||probe_context||probe_firmware||
     probe_recovery_heads||probe_recovery_footers))return -EINVAL;
#ifdef K93_LINUX_NAND
 linux_partition=true;
 ret=k93_linux_hw_open();
 if(ret)goto fail;
 open_map_hash_queue();
 for(i=0;i<2;i++)windows[i]=k93_linux_register(0x31200000+i*0x100000);
 for(i=0;i<ARRAY_SIZE(addr);i++){
  guards[i]=k93_linux_register(addr[i]);
  if(!guards[i]){ret=-ENODEV;goto fail;}
 }
#else
 for(i=0;i<2;i++){
  resource_size_t base=0x31200000+i*0x100000;
  if(!request_mem_region(base,0x100000,"k93-storage-ro"))goto fail;
  window_held[i]=true;windows[i]=ioremap(base,0x100000);if(!windows[i]){ret=-ENOMEM;goto fail;}
 }
 for(i=0;i<15;i++){
  if(i>=6&&i<=9){guards[i]=windows[(i-6)/2]+(i%2?0x4000c:4);continue;}
  if(!request_mem_region(addr[i],4,"k93-storage-ro-guard"))goto fail;
  held[i]=true;guards[i]=ioremap(addr[i],4);if(!guards[i]){ret=-ENOMEM;goto fail;}
 }
#endif
 for(i=0;i<2;i++){fmi=windows[i];control_guard=6+2*i;ce_guard=control_guard+1;if(!ownership(NULL,&state)){ret=-EBUSY;goto fail;}}
 if(probe_firmware){
  u8 firmware[16];
  for(i=0;i<2;i++){
   ret=read_firmware(i,firmware);
   if(ret){if(controller_retained)return 0;goto fail;}
  }
  k93_info("k93-storage-ro: firmware diagnostic complete; no disk\n");return 0;
 }
 ret=verify_firmware();
 if(ret){if(controller_retained)return 0;goto fail;}
 if(probe_boot_table){
  u32 bank=boot_table_copy/2,page=boot_table_copy%2;
  ret=read_physical(bank,0,page,0,vfl_scratch,vfl_scratch_meta);
  if(ret!=K93_STORAGE_READ_DATA){if(controller_retained)return 0;ret=-EIO;goto fail;}
  ret=sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj,&boot_table_attribute);
  if(ret)goto fail;
  boot_table_exported=true;
  k93_info("k93-storage-ro: boot table bank=%u block=0 page=%u slc=0 bytes=%u status=%02x row=%08x\n",
           bank,page,state.bytes,state.status,state.row);
  return 0;
 }
 if(probe_retired){
  ret=read_physical(2,0,0,1,vfl_scratch,vfl_scratch_meta);
  k93_info("k93-storage-ro: retired diagnostic result=%d status=%02x bytes=%u retained=%u; no disk\n",
   ret,state.status,state.bytes,controller_retained);
  if(controller_retained)return 0;
  if(ret!=K93_STORAGE_READ_RETIRED){ret=-EIO;goto fail;}
  return 0;
 }
 if(probe_scratch_trial){
  ret=capture_scratch_trial(scratch_mlc_only);
  if(ret){if(controller_retained)return 0;goto fail;}
  k93_info("k93-storage-ro: fixed scratch survey complete bank=0 blocks=1968..1970 MLC=768 SLC=%u; no disk\n",scratch_mlc_only?0:384);
  return 0;
 }
 if(probe_saved_journal){
  ret=capture_vfl_journal(false);
  if(ret){if(controller_retained)return 0;goto fail;}
  k93_info("k93-storage-ro: physical journal capture complete slots=8 pages=1024 map_discovery=0\n");
  return 0;
 }
 ret=discover_vfl();
 if(!ret&&probe_scratch_slc){
  ret=capture_scratch_slc();
  if(ret){if(controller_retained)return 0;goto fail;}
  k93_info("k93-storage-ro: SLC scratch survey complete bank=0 blocks=1968..1970 pages=384; no disk\n");
  return 0;
 }
 if(!ret&&probe_vfl_journal){
  ret=capture_vfl_journal(true);
  if(ret){if(controller_retained)return 0;goto fail;}
  k93_info("k93-storage-ro: VFL journal capture complete groups=2 replicas=4 pages=1024; no disk\n");
  return 0;
 }
 if(!ret&&reserve_bank>=0){
  ret=capture_reserve();
  if(ret){if(controller_retained)return 0;goto fail;}
  k93_info("k93-storage-ro: reserve MLC-view survey complete bank=%d centre=%d pages=768; no disk\n",reserve_bank,reserve_centre);
  return 0;
 }
 if(!ret&&(probe_recovery_heads||probe_recovery_footers)){
  ret=capture_recovery_heads();
  if(ret){if(controller_retained)return 0;goto fail;}
  if(probe_recovery_footers){
   ret=capture_recovery_footers();
   if(ret){if(controller_retained)return 0;goto fail;}
   ret=sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj,&footers_attribute);
   if(ret)goto fail;
   footers_exported=true;
  }
  ret=sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj,&heads_attribute);
  if(ret)goto fail;
  heads_exported=true;
  k93_info("k93-storage-ro: recovery heads complete blocks=1952; no disk\n");return 0;
 }
 if(!ret&&(probe_controls||probe_context)){
  ret=read_control_headers();
  if(!ret){
   if(probe_context){
    /* Export only a captured normal-load candidate, never an empty buffer. */
    if(context_capture[0]!='C'||context_capture[1]!='X'){ret=-EIO;goto fail;}
    ret=sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj,&context_attribute);
    if(ret)goto fail;
    context_exported=true;
   }
   k93_info("k93-storage-ro: control diagnostic complete; no disk\n");return 0;
  }
 }
 if(!ret&&probe_vfl){k93_info("k93-storage-ro: VFL diagnostic complete; no disk\n");return 0;}
 if(!ret){
  checkpoint_scan=true;ret=read_control_headers();checkpoint_scan=false;
#ifdef K93_LINUX_NAND
  /* A tail inspection ends before dirty recovery or disk registration. */
  if (inspect_data_token != U32_MAX || inspect_index_token != U32_MAX) {
   bool index = inspect_index_token != U32_MAX;
   if (index && inspect_data_token != U32_MAX)
    ret = -EINVAL;
   if (!ret)
    ret = inspect_stream_tail(index ? inspect_index_token : inspect_data_token, index);
   if (!ret || controller_retained)
    return 0;
   goto fail;
  }
#endif
#ifdef K93_LINUX_NAND
  ret = open_linux_mapping(ret);
#else
  if(!ret&&context_recovery)ret=rebuild_recovery_map();
#endif
  if(!ret&&!context_ready&&!recovery_ready)ret=-ENODATA;
  if(!ret&&context_ready){
   memcpy(directory,context_capture+4*8208,8192);
   memcpy(directory_meta,context_capture+4*8208+8192,16);
   for(i=0;i<976;i++){
    u32 token=context_word(directory+4*i);
    if(token!=U32_MAX&&token>=virtual_map.virtual_blocks*virtual_map.banks*virtual_map.pages_per_block){ret=-EINVAL;break;}
   }
   if(!ret)directory_ready=true;
  }
 }
#ifndef K93_LINUX_NAND
 if(!ret&&audit_dirty){
  ret=capture_dirty_audit(context_capture, selected_context_token);
  if(!ret)return 0;
  goto fail;
 }
 if(!ret&&data_victim>=0){
  ret=capture_data_victim();
  if(!ret||controller_retained)return 0;
  goto fail;
 }
#endif
 if(!ret&&file_data_page>=0){
  ret=inspect_file_pages();
  if(!ret){
   k93_info("k93-storage-ro: file page survey complete with %s mapping; no disk\n",
            recovery_ready?"recovered":"checkpoint");
   return 0;
  }
 }else if(!ret)ret=discover_partition();
 if(ret){
  /* A failed physical operation retains its module reference and MMIO claims.
   * Publish no disk, but finish loading so the retained state stays available. */
  if(controller_retained){k93_err("k93-storage-ro: probe stopped; controller retained; no disk published\n");return 0;}
  goto fail;
 }
#ifdef K93_LINUX_NAND
 if(volume_partition.bytes!=(1ULL<<30)){ret=-EINVAL;goto fail;}
 if(!readonly_recovery){
  if(!context_ready||!directory_ready||recovery_ready){ret=-EROFS;goto fail;}
  if(cache_erase_refs){
   ret=check_index_references(U32_MAX);
   if(ret){
    if(controller_retained)return 0;
    goto fail;
   }
  }
  if(!pending)pending=kvzalloc(sizeof(*pending),GFP_KERNEL);
  if(!pending){ret=-ENOMEM;goto fail;}
  write_pages=kvmalloc_array(K93_CACHE_PAGES,sizeof(*write_pages),GFP_KERNEL);
  if(!write_pages){ret=-ENOMEM;goto fail;}
  if(cache_indexes)
   volume_indexes=kvmalloc_array(K93_VOLUME_INDEX_SLOTS,sizeof(*volume_indexes),GFP_KERNEL);
  if(writeback)lim.features |= BLK_FEAT_WRITE_CACHE | BLK_FEAT_FUA;
  ret=register_reboot_notifier(&cache_notifier);
  if(ret)goto fail;
  notifier_active=true;
 }
#endif
 major=register_blkdev(0,disk_name());if(major<0){ret=major;goto fail;}
 tags.ops=&mq_ops;tags.nr_hw_queues=1;tags.queue_depth=1;tags.numa_node=NUMA_NO_NODE;tags.flags=BLK_MQ_F_BLOCKING;
#ifdef K93_LINUX_NAND
 /* A synchronous index reclaim checks the disk-wide map and can take more
  * than 100 seconds on K93. Each physical command has its own deadline. */
 tags.timeout=5*60*HZ;
#endif
 ret=blk_mq_alloc_tag_set(&tags);if(ret)goto unreg;
 disk=blk_mq_alloc_disk(&tags,&lim,NULL);if(IS_ERR(disk)){ret=PTR_ERR(disk);goto free_tags;}
 disk->major=major;disk->first_minor=0;
 if(linux_partition&&!whole_filesystem())disk->minors=16;
 else{disk->minors=1;disk->flags|=GENHD_FL_NO_PART;}
 disk->fops=&fops;strscpy(disk->disk_name,disk_name(),DISK_NAME_LEN);
 set_capacity(disk,volume_partition.bytes/512);
#ifdef K93_LINUX_NAND
 set_disk_ro(disk,readonly_recovery);
 if (readonly_recovery)
  k93_info("k93-linux-nand: read-only recovery, writes and flushes disabled\n");
#else
 set_disk_ro(disk,true);
#endif
 ret=add_disk(disk);if(ret){put_disk(disk);goto free_tags;}
 k93_info("k93-storage-ro: /dev/%s ready: %llu bytes, %s mapping\n",
  disk_name(),(unsigned long long)volume_partition.bytes,recovery_ready?"recovered":"checkpoint");return 0;
free_tags:blk_mq_free_tag_set(&tags);
unreg:unregister_blkdev(major,disk_name());
fail:k93_err("k93-storage-ro: initialization failed: %d; no disk published\n",ret);release_all();return ret;
}
static void __exit fini(void)
{if(!disk){release_all();return;}
#ifdef K93_LINUX_NAND
 mutex_lock(&lock);seal_frontier();mutex_unlock(&lock);
#endif
 del_gendisk(disk);put_disk(disk);blk_mq_free_tag_set(&tags);unregister_blkdev(major,disk_name());release_all();}
module_init(init);module_exit(fini);
MODULE_LICENSE("GPL");
#ifdef K93_LINUX_NAND
MODULE_DESCRIPTION("K93 Linux partition with batched native CX01 writes and durable flushes");
#else
MODULE_DESCRIPTION("K93 partition read-only PIO block driver with NAND discovery");
#endif
