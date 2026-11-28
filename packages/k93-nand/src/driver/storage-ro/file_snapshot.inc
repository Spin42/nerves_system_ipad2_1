/* SPDX-License-Identifier: GPL-2.0-only */
/* Read-only fixture for preparing a single file update on the host. Pages
 * contain main then metadata. Missing index pages have all bytes set to FF. */
#define SNAP_PAGE 8208u
#define SNAP_INDEX 4u
#define SNAP_FILE (SNAP_INDEX + 976u)
#define SNAP_PREVIOUS (SNAP_FILE + 3u)
#define SNAP_NEXT (SNAP_PREVIOUS + 1u)
/* Erased pages used by the independent host checkpoint publication check. */
#define SNAP_INDEX_NEXT (SNAP_NEXT + 1u)
#define SNAP_CONTROL_TAIL (SNAP_INDEX_NEXT + 1u)
#define SNAP_BYTES (32u + (SNAP_CONTROL_TAIL + 12u) * SNAP_PAGE)
static u8 *file_snapshot;
static bool file_snapshot_exported, file_controls_exported;
/* Three VFL control heads, then checkpoint header/marker pairs preceding
 * the selected checkpoint. Store the token, read status, main and metadata. */
#define CONTROL_RECORD (8u + SNAP_PAGE)
static struct bin_attribute controls_attribute;

static u8 *snapshot_page(unsigned int index)
{
 return file_snapshot + 32 + index * SNAP_PAGE;
}

static ssize_t snapshot_read(struct file *file,struct kobject *kobj,
 struct bin_attribute *attr,char *buf,loff_t offset,size_t count)
{
 if(offset<0)return -EINVAL;
 if(offset>=attr->size)return 0;
 count=min_t(size_t,count,attr->size-(size_t)offset);
 memcpy(buf,file_snapshot+(attr==&controls_attribute?SNAP_BYTES:0)+offset,count);
 return count;
}
static struct bin_attribute snapshot_attribute={
 .attr={.name="file_snapshot",.mode=0400},.size=SNAP_BYTES,.read=snapshot_read
};

static struct bin_attribute controls_attribute={
 .attr={.name="file_controls",.mode=0400},.read=snapshot_read
};

static int snapshot_control_path(unsigned int count)
{
 u32 base=selected_context_token & ~1023u;
 unsigned int i;
 checkpoint_scan=true;
 for(i=0;i<count;i++){
  u8 *p=file_snapshot+SNAP_BYTES+i*CONTROL_RECORD;
  u32 token=i<3?get_unaligned_le16(vfl_snapshot+0x54+2*i)*1024u:
      base+11*((i-3)/2)+10*((i-3)%2);
  int ret=read_token(token,p+8,p+8+8192);
  if(ret!=K93_STORAGE_READ_DATA && ret!=K93_STORAGE_READ_ERASED){
   checkpoint_scan=false;
   return -EIO;
  }
  put_unaligned_le32(token,p);
  put_unaligned_le32(state.status,p+4);
  if(ret==K93_STORAGE_READ_ERASED)memcpy(p+8,raw,SNAP_PAGE);
 }
 checkpoint_scan=false;
 return 0;
}

static int snapshot_file_inputs(const u32 lpns[3],const u8 *records)
{
 const struct k93_vfl_snapshot_geometry geometry={4,2048,128,1,4};
 struct k93_vfl_snapshot_address address;
 u32 block=context_word(context_capture+12);
 u32 slot=context_capture[0x6e]|((u32)context_capture[0x6f]<<8);
 u32 i,token,next,index_block=context_word(context_capture+24);
 u32 index_slot=context_capture[0x70]|((u32)context_capture[0x71]<<8);
 u32 offset=selected_context_token%1024, controls=3;
 u8 *p;
 int ret;
 if(!context_ready||context_recovery||block>=1952||slot<1||slot>=1023)return -EINVAL;
 if(index_block>=1952||index_slot>=1023||selected_context_token%1024>1002)return -EINVAL;
 next=block*1024+slot;
 while(offset>=11){offset-=11;controls+=2;}
 if(offset)return -EINVAL;
 controls_attribute.size=controls*CONTROL_RECORD;
 file_snapshot=vmalloc(SNAP_BYTES+controls_attribute.size);
 if(!file_snapshot)return -ENOMEM;
 memset(file_snapshot,0xff,SNAP_BYTES);
 memcpy(file_snapshot,"K93FILE2",8);
 put_unaligned_le32(selected_context_token,file_snapshot+8);
 put_unaligned_le32(next,file_snapshot+12);
 for(i=0;i<4;i++){
  if(k93_vfl_snapshot_map_address(vfl_snapshot,vfl_snapshot_meta,&geometry,i,0,0,&address))
   return -EINVAL;
  p=snapshot_page(i);
  if(read_vfl(NULL,address.bank,address.block,address.page,p,p+8192))return -EIO;
 }
 for(i=0;i<976;i++){
  token=context_word(directory+i*4);
  if(token==U32_MAX)continue;
  p=snapshot_page(SNAP_INDEX+i);
  if(read_token(token,p,p+8192)||p[8192]!=0x1e||context_word(p+8192+12)!=i*2048)
   return -EIO;
 }
 for(i=0;i<3;i++){
  put_unaligned_le32(lpns[i],file_snapshot+16+4*i);
  memcpy(snapshot_page(SNAP_FILE+i),records+i*SNAP_PAGE,SNAP_PAGE);
 }
 p=snapshot_page(SNAP_PREVIOUS);
 if(read_token(next-1,p,p+8192)||p[8192]!=0||
    context_word(p+8192+12)!=context_word(context_capture+8208+4*(slot-1)))return -EIO;
 checkpoint_scan=true;
 for(i=SNAP_NEXT;i<SNAP_CONTROL_TAIL+12;i++){
  if(i==SNAP_NEXT)token=next;
  else if(i==SNAP_INDEX_NEXT)token=index_block*1024+index_slot;
  else token=selected_context_token+10+(i-SNAP_CONTROL_TAIL);
  ret=read_token(token,vfl_scratch,vfl_scratch_meta);
  if(ret!=K93_STORAGE_READ_ERASED){checkpoint_scan=false;return -EIO;}
  memcpy(snapshot_page(i),raw,SNAP_PAGE);
 }
 checkpoint_scan=false;
 put_unaligned_le32(state.status,file_snapshot+28);
 ret=snapshot_control_path(controls);
 if(ret)return ret;
 ret=sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj,&controls_attribute);
 if(ret)return ret;
 file_controls_exported=true;
 ret=sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj,&snapshot_attribute);
 if(!ret)file_snapshot_exported=true;
 return ret;
}
