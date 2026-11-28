/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_CONTROL_GUARD_H
#define K93_CONTROL_GUARD_H
/* Exact readbacks observed on this K93, not a general register specification.
 * STOP 6 -> 0: diagnostic-fmi-stop and retained guard snapshot.
 * RX 3 -> 2: authorized-read-v3 guard log, before first FIFO read.
 * No permissive bit mask: unexpected later-phase values still stop the reader.
 */
static inline unsigned int k93_control_expected(unsigned int command)
{
 return command==6 ? 0 : command==3 ? 2 : command;
}
#endif
