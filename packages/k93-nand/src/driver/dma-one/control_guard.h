/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_DMA_CONTROL_GUARD_H
#define K93_DMA_CONTROL_GUARD_H
/* First retained DMA trial: RX2 transitioned to idle0; FMI completion bit2
 * (mask0x2) and both DMA completion/stopped/zero-count snapshots followed.
 * Caller clears and verifies this event before starting the new transfer.
 * Accept idle only in the admitted receive phase and latch it: RX must not
 * reappear afterward. This is not a substitute for channel completion checks.
 */
static inline int k93_dma_control_matches(unsigned expected, unsigned attempted,
 unsigned observed, unsigned fmi_status, unsigned *idle_seen)
{
 if(expected!=2)return observed==expected;
 if(observed==2)return !*idle_seen;
 if(observed==0 && attempted==3 && (*idle_seen || (fmi_status&2))) {
  *idle_seen=1;return 1;
 }
 return 0;
}
#endif
