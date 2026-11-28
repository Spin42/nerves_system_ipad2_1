/* SPDX-License-Identifier: GPL-2.0-only
 * One-attempt experimental DMA comparison core; no direct hardware access. */
#include "k93_dma_read.h"
#include "read-one/control_guard.h"
#include "k93_row.h"
struct io { struct k93_dma_read *s; const struct k93_dma_read_ops *o; void *p; uint32_t fmi; };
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
 if(r<0x100000)r+=i->fmi;
 if(!guard(i))return 0;
 i->s->attempted=1;i->s->last_reg=r;i->s->last_value=v;
 if(i->o->write(i->p,r,v)!=1)return fail(i,K93_PIO_IO);
 if(r==i->fmi+4)i->s->expected_control=k93_control_expected(v);
 if(r==i->fmi+0x4000c)i->s->expected_ce=v;
 if(r==0x37000000)i->s->enabled_channels|=v;
 if(r==0x37000008)i->s->enabled_channels&=~v;
 return tick(i);
}
static int rd(struct io *i,uint32_t r,uint32_t *v) {
 if(r<0x100000)r+=i->fmi;
 i->s->last_read_valid=0;
 if(!guard(i))return 0;
 i->s->last_reg=r;
 if(i->o->read(i->p,r,v)!=1)return fail(i,K93_PIO_IO);
 i->s->last_value=*v;i->s->last_read_valid=1;return tick(i);
}
static int wait_bits(struct io *i,uint32_t reg,uint32_t mask,int any) {
 uint32_t v;unsigned polls;
 for(polls=0;polls<100000;++polls) {
  if(!rd(i,reg,&v))return 0;
  if(any?(v&mask):(v&mask)==mask)return 1;
 }
 return fail(i,K93_PIO_TIMEOUT);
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
enum k93_pio_result k93_dma_read_on_bus(struct k93_dma_read *s,uint32_t bus,uint32_t cau,uint32_t block,
 uint32_t page,uint32_t slc,const struct k93_dma_plan plans[2],uint64_t budget,
 const struct k93_dma_read_ops *o,void *p) {
 struct io i={s,o,p,0};uint32_t row,v;unsigned channel,step,first_channel;
 if(!s)return K93_PIO_INVALID;
 if(s->result!=K93_PIO_FRESH || s->attempted || s->bytes)return s->result;
 if(!o || !o->now || !o->guard || !o->read || !o->write || !o->preflight || !plans || !budget ||
    bus>1 || !k93_ppn_encode_row(cau,block,page,slc,&row)) {s->result=K93_PIO_INVALID;return s->result;}
 s->bus=bus;
 i.fmi=0x31200000+bus*0x100000;
 first_channel=5+2*bus;
 /* Bind both plans to the selected bus before any controller command.
  * The backend separately verifies the complete plans and their mappings. */
 for(channel=0;channel<2;++channel)
  if(plans[channel].writes[0].address!=0x37000000 ||
     plans[channel].writes[0].value!=(1u<<(first_channel+channel))){
   s->result=K93_PIO_INVALID;return s->result;
  }
 s->last_time=o->now(p);
 if(budget>UINT64_MAX-s->last_time){s->result=K93_PIO_INVALID;return s->result;}
 s->deadline=s->last_time+budget;s->row=row;s->result=K93_PIO_RUNNING;
 if(o->preflight(p,plans)!=1){fail(&i,K93_PIO_INVALID);goto done;}
 /* Host control only; no PMGR pulse or NAND reset opcode. */
 if(!wr(&i,4,6)||!wr(&i,0x40000,1)||!wr(&i,0x40008,0x22020)||
    !wr(&i,0x4000c,1)||!clear_events(&i)||
    !wr(&i,0x40014,0x370a)||!wr(&i,0x40018,K93_PIO_RAW_BYTES)||
    !wr(&i,0x4001c,row)||!wr(&i,0x40020,7)||!wr(&i,0x40010,0xb)||!phase(&i,0xb))goto done;
 if(!wr(&i,0x40014,0x7d77)||!wr(&i,0x40010,3)||!phase(&i,3)||
    !clear_events(&i)||!wr(&i,0x40008,0x22020)||!wr(&i,0x4004c,0x4040)||
    !wr(&i,0x40024,0)||!wr(&i,0x40040,0x20)||!wr(&i,0x40010,0x50)||
    !wait_bits(&i,0xc,0x100,0)||!rd(&i,0x40048,&v))goto done;
 s->status=(uint8_t)v;
 if(!wr(&i,0xc,0x100)||!wr(&i,0x40010,0)||!wr(&i,0x40008,0x22020))goto done;
 if(s->status!=0x40){fail(&i,K93_PIO_STATUS);goto done;}
 if(!command(&i,0x7a))goto done;
 /* Experimental composition: proven PIO command prefix, captured separate
  * DMA streams and transfer geometry. This composition is not yet live-tested. */
 for(channel=0;channel<2;++channel) {
  s->dma_attempted|=1u<<channel;
  for(step=0;step<7;++step)
   if(!wr(&i,plans[channel].writes[step].address,plans[channel].writes[step].value))goto done;
 }
 if(!wr(&i,0,5)||!wr(&i,0x34,0x20840008)||!wr(&i,0xc,2)||!rd(&i,0xc,&v))goto done;
 if(v&2){fail(&i,K93_PIO_IO);goto done;}
 if(!wr(&i,4,3))goto done;
 for(channel=0;channel<2;++channel) {
  uint32_t base=0x37000000+(first_channel+channel)*0x1000,csr,left;
  for(step=0;step<100000;++step) {
   enum k93_dma_event event;
   if(!rd(&i,base,&csr)||!rd(&i,base+12,&left))goto done;
   s->csr[channel]=csr;s->remaining[channel]=left;
   event=k93_dma_receive_event(csr,left);
   if(event==K93_DMA_FAULT||event==K93_DMA_PARTIAL){fail(&i,K93_PIO_IO);goto done;}
   if(event==K93_DMA_EVENT_COMPLETE)break;
  }
  if(step==100000){fail(&i,K93_PIO_TIMEOUT);goto done;}
  s->completed_channels|=1u<<channel;
  if(!wr(&i,base,0x80000)||!wr(&i,base,2))goto done;
  for(step=0;step<100000;++step) {
   if(!rd(&i,base,&csr)||!rd(&i,base+12,&left))goto done;
   s->csr[channel]=csr;s->remaining[channel]=left;
   if(csr&0x140000){fail(&i,K93_PIO_IO);goto done;}
   if(k93_dma_stopped_snapshot(csr,left))break;
  }
  if(step==100000){fail(&i,K93_PIO_TIMEOUT);goto done;}
  /* Require another stopped snapshot before closing this channel clock. */
  if(!rd(&i,base,&csr)||!rd(&i,base+12,&left))goto done;
  s->csr[channel]=csr;s->remaining[channel]=left;
  if(!k93_dma_stopped_snapshot(csr,left)){fail(&i,K93_PIO_IO);goto done;}
  s->stopped_channels|=1u<<channel;
  if(!wr(&i,0x37000008,1u<<(first_channel+channel)))goto done;
 }
 if(!command(&i,0x77)||!wr(&i,0x4000c,0)||!wr(&i,4,0)||!guard(&i))goto done;
 s->bytes=8208;s->result=K93_PIO_RAW_UNVERIFIED;
done:
 return s->result;
}

/* Preserve the bus-zero interface used by the original diagnostic. */
enum k93_pio_result k93_dma_read_once(struct k93_dma_read *s,uint32_t cau,uint32_t block,
 uint32_t page,uint32_t slc,const struct k93_dma_plan plans[2],uint64_t budget,
 const struct k93_dma_read_ops *o,void *p)
{
 return k93_dma_read_on_bus(s,0,cau,block,page,slc,plans,budget,o,p);
}
