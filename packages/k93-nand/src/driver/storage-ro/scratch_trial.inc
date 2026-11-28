// SPDX-License-Identifier: GPL-2.0-only
/* Fixed physical comparison for the K93 journal-reserved scratch trial.
 * Host verifies the complete same-boot reservation journal before handoff.
 * No disk, caller-supplied address, or write operation is exposed. */
#define SCRATCH_TRIAL_PAGES (3u*(256u+128u))
static struct bin_attribute scratch_trial_attribute={
 .attr={.name="scratch_trial",.mode=0400},.size=SCRATCH_TRIAL_PAGES*JOURNAL_RECORD_BYTES,
 .read=sysfs_bin_attr_simple_read
};
static bool scratch_trial_exported;

static int capture_scratch_trial(bool mlc_only)
{
 u8 *record;
 unsigned slc,block,page;
 int ret;
 scratch_trial_attribute.size=JOURNAL_RECORD_BYTES*(mlc_only?768:SCRATCH_TRIAL_PAGES);
 record=vmalloc(scratch_trial_attribute.size);
 if(!record)return -ENOMEM;
 scratch_trial_attribute.private=record;
 /* Use the same full erased-page transfer as the prior MLC survey. */
 checkpoint_scan=true;
 for(slc=0;slc<(mlc_only?1u:2u);slc++)for(block=1968;block<=1970;block++)
  for(page=0;page<(slc?128u:256u);page++){
   ret=read_physical(0,block,page,slc,vfl_scratch,vfl_scratch_meta);
   if((ret!=K93_STORAGE_READ_DATA&&ret!=K93_STORAGE_READ_ERASED)||
      state.row!=((slc<<22)|(block<<8)|page)){
    checkpoint_scan=false;
    if(!controller_retained){__module_get(THIS_MODULE);controller_retained=true;}
    k93_err("k93-storage-ro: fixed survey stopped block=%u page=%u slc=%u status=%02x; retained\n",
            block,page,slc,state.status);
    return -EIO;
   }
   memcpy(record,raw,sizeof(raw));record[sizeof(raw)]=state.status;
   record+=JOURNAL_RECORD_BYTES;
  }
 checkpoint_scan=false;
 ret=sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj,&scratch_trial_attribute);
 if(!ret)scratch_trial_exported=true;
 return ret;
}

static void release_scratch_trial(void)
{
 if(scratch_trial_exported)sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj,&scratch_trial_attribute);
 scratch_trial_exported=false;vfree(scratch_trial_attribute.private);scratch_trial_attribute.private=NULL;
}
