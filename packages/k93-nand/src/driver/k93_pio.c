/* SPDX-License-Identifier: GPL-2.0-only
 * PIO command/receive ordering adapted from Cascadia apple_ppn.c; K93 bounds,
 * raw preservation, one-shot admission and failure policy added here. */
#include "k93_pio.h"
#include "k93_row.h"
struct io { struct k93_pio *s; const struct k93_pio_ops *o; void *p; unsigned phases; };
static int fail(struct io *i,enum k93_pio_result r) {i->s->result=r;return 0;}
static int tick(struct io *i) {
 uint64_t t=i->o->now(i->p);
 if(t<i->s->last_time || t>=i->s->deadline)return fail(i,K93_PIO_TIMEOUT);
 i->s->last_time=t;return 1;
}
static int guard(struct io *i) {
 if(!tick(i))return 0;
 if(i->o->guard(i->p,i->s)!=1)return fail(i,K93_PIO_OWNERSHIP);
 return tick(i);
}
static int wr(struct io *i,uint32_t r,uint32_t v) {
 /* The remaining writes stage a K93 register value or acknowledge an event.
  * Only the owner can issue another start; revalidate before every strobe,
  * CE transition, and first access following a change in control or CE. */
 int edge = r==4 || r==0x40000 || r==0x4000c || r==0x40010 ||
            i->s->last_reg==4 || i->s->last_reg==0x4000c;
 if(!(i->phases && !edge ? tick(i) : guard(i)))return 0;
 i->s->attempted=1;i->s->last_reg=r;i->s->last_value=v;
 if(i->o->write(i->p,r,v)!=1)return fail(i,K93_PIO_IO);
 return tick(i);
}
static int rd(struct io *i,uint32_t r,uint32_t *v) {
 i->s->last_read_valid=0;
 if(!(i->phases ? tick(i) : guard(i)))return 0;
 i->s->last_reg=r;
 if(i->o->read(i->p,r,v)!=1)return fail(i,K93_PIO_IO);
 i->s->last_value=*v;i->s->last_read_valid=1;return tick(i);
}
static int poll_bits(struct io *i,uint32_t reg,uint32_t mask,int any,int initial_guard) {
 uint32_t v;unsigned polls;
 for(polls=0;polls<100000;++polls) {
  if(i->phases && (polls || initial_guard) && !(polls%16) && !guard(i))return 0;
  if(!rd(i,reg,&v))return 0;
  if(any?(v&mask):(v&mask)==mask)return 1;
 }
 return fail(i,K93_PIO_TIMEOUT);
}
static int wait_bits(struct io *i,uint32_t reg,uint32_t mask,int any) {
 return poll_bits(i,reg,mask,any,1);
}
static int phase(struct io *i,uint32_t bits) {
 return wait_bits(i,0x40044,bits,0)&&wr(i,0x40044,bits);
}
static int command(struct io *i,uint32_t op) {
 return wr(i,0x40014,op)&&wr(i,0x40010,1)&&phase(i,1);
}
static int clear_events(struct io *i) {
 return wr(i,0x40040,0)&&wr(i,0x10,0)&&wr(i,0x40044,0x31ffff)&&wr(i,0xc,0x10f);
}
enum k93_pio_result k93_pio_start_read(struct k93_pio *s,uint32_t cau,uint32_t block,
 uint32_t page,uint32_t slc,uint8_t *raw,size_t capacity,uint64_t budget,
 const struct k93_pio_ops *o,void *p,k93_fifo_drain drain) {
 struct io i={s,o,p,0};uint32_t row;
 if(!s)return K93_PIO_INVALID;
 if(s->result!=K93_PIO_FRESH || s->attempted || s->bytes)return s->result;
 i.phases=drain && s->phase_rx;
 if(!o || !o->now || !o->guard || !o->read || !o->write || !raw ||
    capacity<K93_PIO_RAW_BYTES || !budget ||
    !k93_ppn_encode_row(cau,block,page,slc,&row)) {s->result=K93_PIO_INVALID;return s->result;}
 s->last_time=o->now(p);
 if(budget>UINT64_MAX-s->last_time){s->result=K93_PIO_INVALID;return s->result;}
 s->deadline=s->last_time+budget;s->row=row;s->result=K93_PIO_RUNNING;
 /* Host control only; no PMGR pulse or NAND reset opcode. */
 if(!wr(&i,4,6)||!wr(&i,0x40000,1)||!wr(&i,0x40008,0x22020)||
    !wr(&i,0x4000c,1)||!clear_events(&i)||
    !wr(&i,0x40014,0x370a)||!wr(&i,0x40018,K93_PIO_RAW_BYTES)||
    !wr(&i,0x4001c,row)||!wr(&i,0x40020,7)||!wr(&i,0x40010,0xb)||!phase(&i,0xb))return s->result;
 if(!wr(&i,0x40014,0x7d77)||!wr(&i,0x40010,3)||!phase(&i,3)||
    !clear_events(&i)||!wr(&i,0x40008,0x22020)||!wr(&i,0x4004c,0x4040)||
    !wr(&i,0x40024,0)||!wr(&i,0x40040,0x20)||!wr(&i,0x40010,0x50))return s->result;
 return K93_PIO_RUNNING;
}

enum k93_pio_result k93_pio_finish_read(struct k93_pio *s,uint8_t *raw,size_t capacity,
 const struct k93_pio_ops *o,void *p,k93_fifo_drain drain) {
 struct io i={s,o,p,0};uint32_t v;unsigned n,word;
 if(!s||!o||!o->now||!o->guard||!o->read||!o->write||!raw||capacity<K93_PIO_RAW_BYTES)
  return K93_PIO_INVALID;
 if(s->result!=K93_PIO_RUNNING)return s->result;
 if(!s->attempted||s->bytes||s->last_reg!=0x40010||s->last_value!=0x50)
  return K93_PIO_INVALID;
 i.phases=drain && s->phase_rx;
 if(!wait_bits(&i,0xc,0x100,0)||!rd(&i,0x40048,&v))goto done;
 s->status=(uint8_t)v;
 if(!wr(&i,0xc,0x100)||!wr(&i,0x40010,0)||!wr(&i,0x40008,0x22020))goto done;
 if(s->status!=0x40 && !(s->capture_status49 && s->status==0x49) &&
    !(s->capture_status45 && s->status==0x45)){fail(&i,K93_PIO_STATUS);goto done;}
 if(!command(&i,0x7a))goto done;
 /* Each sector has its own ready indication. Packing the metadata into the
  * first four-sector transfer leaves exactly 4096 bytes for the second. */
 while(s->bytes<K93_PIO_RAW_BYTES) {
  unsigned sector, sectors=1;
  int grouped=drain && s->grouped_rx;
  int group_guard=i.phases && grouped && s->guard_rx_group;
  n=K93_PIO_RAW_BYTES-s->bytes;
  if(n>1024) {
   n=grouped && s->packed_rx && !s->bytes ? 1028 : 1024;
   if(grouped)sectors=4;
  }
  if(!wr(&i,0,5)||!wr(&i,0x34,((n<<8)&0x7fc00)|sectors)||!wr(&i,4,3))goto done;
  if(group_guard && !guard(&i))goto done;
  for(sector=0;sector<sectors;++sector) {
   if(!poll_bits(&i,0x1c,0x18,1,!group_guard))goto done;
   if(drain) {
    if(!group_guard && !guard(&i))goto done;
    s->last_reg=0x14;
    drain(p,raw+s->bytes,n/4);
    s->bytes+=n;
    s->last_read_valid=1;
    s->last_value=(uint32_t)raw[s->bytes-4]|((uint32_t)raw[s->bytes-3]<<8)|
                  ((uint32_t)raw[s->bytes-2]<<16)|((uint32_t)raw[s->bytes-1]<<24);
    if((!group_guard || sector+1==sectors) && !guard(&i))goto done;
    if(!tick(&i))goto done;
    continue;
   }
   for(word=0;word<n/4;++word) {
    int ok=rd(&i,0x14,&v);
    /* Preserve each completed FIFO pop even if its final clock check expires. */
    if(s->last_read_valid) {
     raw[s->bytes++]=(uint8_t)v;raw[s->bytes++]=(uint8_t)(v>>8);
     raw[s->bytes++]=(uint8_t)(v>>16);raw[s->bytes++]=(uint8_t)(v>>24);
    }
    if(!ok)goto done;
   }
  }
 }
 if(!command(&i,0x77)||!wr(&i,0x4000c,0)||!wr(&i,4,0)||!guard(&i))goto done;
 s->result=s->status==0x40?K93_PIO_RAW_UNVERIFIED:K93_PIO_STATUS_CAPTURED;
done:
 return s->result;
}

enum k93_pio_result k93_pio_read_bursts(struct k93_pio *s,uint32_t cau,uint32_t block,
 uint32_t page,uint32_t slc,uint8_t *raw,size_t capacity,uint64_t budget,
 const struct k93_pio_ops *o,void *p,k93_fifo_drain drain) {
 enum k93_pio_result rc;
 if(s && (s->result!=K93_PIO_FRESH || s->attempted || s->bytes))return s->result;
 rc=k93_pio_start_read(s,cau,block,page,slc,raw,capacity,budget,o,p,drain);
 if(rc==K93_PIO_RUNNING)return k93_pio_finish_read(s,raw,capacity,o,p,drain);
 return rc;
}

enum k93_pio_result k93_pio_read(struct k93_pio *s,uint32_t cau,uint32_t block,
 uint32_t page,uint32_t slc,uint8_t *raw,size_t capacity,uint64_t budget,
 const struct k93_pio_ops *o,void *p) {
 return k93_pio_read_bursts(s,cau,block,page,slc,raw,capacity,budget,o,p,0);
}

enum k93_pio_result k93_pio_firmware(struct k93_pio *s,uint8_t *raw,
 size_t capacity,uint64_t budget,const struct k93_pio_ops *o,void *p)
{
 struct io i={s,o,p,0};uint32_t v;unsigned word;
 if(!s)return K93_PIO_INVALID;
 if(s->result!=K93_PIO_FRESH||s->attempted||s->bytes)return s->result;
 if(!o||!o->now||!o->guard||!o->read||!o->write||!raw||capacity<16||!budget){
  s->result=K93_PIO_INVALID;return s->result;
 }
 s->last_time=o->now(p);
 if(budget>UINT64_MAX-s->last_time){s->result=K93_PIO_INVALID;return s->result;}
 s->deadline=s->last_time+budget;s->result=K93_PIO_RUNNING;
 /* Cascadia get_feature: two address bytes are encoded as ADDRNUM=1,
  * unlike the eight-byte page request's ADDRNUM=7. Preserve K93 timing. */
 if(!wr(&i,4,6)||!wr(&i,0x40000,1)||!wr(&i,0x40008,0x22020)||
    !wr(&i,0x4000c,1)||!clear_events(&i)||
    !wr(&i,0x40014,0xe7ee)||!wr(&i,0x40018,0x9080)||
    !wr(&i,0x40020,1)||!wr(&i,0x40010,0xb)||!phase(&i,0xb))goto done;
 if(!wr(&i,0x40014,0x7d77)||!wr(&i,0x40010,3)||!phase(&i,3)||
    !clear_events(&i)||!wr(&i,0x40008,0x22020)||!wr(&i,0x4004c,0x4040)||
    !wr(&i,0x40024,0)||!wr(&i,0x40040,0x20)||!wr(&i,0x40010,0x50)||
    !wait_bits(&i,0xc,0x100,0)||!rd(&i,0x40048,&v))goto done;
 s->status=(uint8_t)v;
 if(!wr(&i,0xc,0x100)||!wr(&i,0x40010,0)||!wr(&i,0x40008,0x22020))goto done;
 if(s->status!=0x40){fail(&i,K93_PIO_STATUS);goto done;}
 if(!command(&i,0x7a)||!wr(&i,0,5)||!wr(&i,0x34,0x1001)||
    !wr(&i,4,3)||!wait_bits(&i,0x1c,0x18,1))goto done;
 for(word=0;word<4;word++){
  int ok=rd(&i,0x14,&v);
  if(s->last_read_valid){
   raw[s->bytes++]=(uint8_t)v;raw[s->bytes++]=(uint8_t)(v>>8);
   raw[s->bytes++]=(uint8_t)(v>>16);raw[s->bytes++]=(uint8_t)(v>>24);
  }
  if(!ok)goto done;
 }
 if(!wr(&i,4,6)||!command(&i,0x77)||!wr(&i,0x4000c,0)||
    !wr(&i,4,0)||!guard(&i))goto done;
 s->result=K93_PIO_RAW_UNVERIFIED;
done:
 return s->result;
}
