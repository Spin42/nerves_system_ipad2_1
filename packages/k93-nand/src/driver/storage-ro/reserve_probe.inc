// SPDX-License-Identifier: GPL-2.0-only
/* Included after VFL discovery. Separate diagnostic; no write or dump API. */
#define RESERVE_PAGES 768u
#define RESERVE_RAW_BYTES (RESERVE_PAGES*8208u)
/* Snapshot and selected map fragment precede data and per-page statuses. */
#define RESERVE_PREFIX (2u*8208u)
#define RESERVE_BYTES (RESERVE_PREFIX+RESERVE_RAW_BYTES+RESERVE_PAGES)
static u8 *reserve_capture;
static bool reserve_exported;
static struct k93_reserve_gate reserve_gate;
static ssize_t reserve_read(struct file *f,struct kobject *k,struct bin_attribute *a,
 char *buf,loff_t offset,size_t count)
{
 (void)f;(void)k;(void)a;
 if(offset<0)return -EINVAL;
 if(offset>=RESERVE_BYTES)return 0;
 count=min_t(size_t,count,RESERVE_BYTES-(size_t)offset);
 memcpy(buf,reserve_capture+offset,count);return count;
}
static struct bin_attribute reserve_attribute={
 .attr={.name="reserve_capture",.mode=0400},.size=RESERVE_BYTES,.read=reserve_read
};
static void reserve_pack(u8 *out,const u8 *data,const u8 *meta)
{
 memcpy(out,data,1024);memcpy(out+1024,meta,16);memcpy(out+1040,data+1024,7168);
}
static void release_reserve(void)
{
 if(reserve_exported)sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj,&reserve_attribute);
 reserve_exported=false;vfree(reserve_capture);reserve_capture=NULL;
}
static int capture_reserve(void)
{
 const struct k93_vfl_snapshot_geometry geometry={4,2048,128,1,4};
 struct k93_vfl_snapshot_address address;
 u32 i,block,page;int ret;
 if(k93_vfl_snapshot_map_address(vfl_snapshot,vfl_snapshot_meta,&geometry,
     reserve_bank,0,0,&address))return -EINVAL;
 /* Reload the fragment identified by this boot's selected snapshot. */
 ret=read_vfl(NULL,address.bank,address.block,address.page,vfl_scratch,vfl_scratch_meta);
 if(ret!=K93_STORAGE_READ_DATA)return -EIO;
 if(k93_reserve_arm(&reserve_gate,&virtual_map,reserve_bank,reserve_centre,
     vfl_scratch,vfl_scratch_meta))return -EPERM;
 reserve_capture=vmalloc(RESERVE_BYTES);
 if(!reserve_capture)return -ENOMEM;
 reserve_pack(reserve_capture,vfl_snapshot,vfl_snapshot_meta);
 reserve_pack(reserve_capture+8208,vfl_scratch,vfl_scratch_meta);
 /* No disk is published and module initialization serializes this capture. */
 checkpoint_scan=true;
 for(i=0;i<RESERVE_PAGES;i++){
  block=reserve_centre-1+i/256;page=i%256;
  if(k93_reserve_take(&reserve_gate,reserve_bank,block,page,0)){ret=-EPERM;goto stop;}
  ret=read_physical(reserve_bank,block,page,0,vfl_scratch,vfl_scratch_meta);
  if(ret!=K93_STORAGE_READ_DATA&&ret!=K93_STORAGE_READ_ERASED){ret=-EIO;goto stop;}
  /* raw is the complete checked transfer, including erased-page metadata. */
  memcpy(reserve_capture+RESERVE_PREFIX+i*8208,raw,8208);
  reserve_capture[RESERVE_PREFIX+RESERVE_RAW_BYTES+i]=state.status;
 }
 checkpoint_scan=false;
 ret=sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj,&reserve_attribute);
 if(!ret)reserve_exported=true;
 return ret;
stop:
 checkpoint_scan=false;k93_reserve_stop(&reserve_gate);
 k93_err("k93-storage-ro: reserve survey stopped page=%u result=%d; no complete capture\n",i,ret);
 return ret;
}
