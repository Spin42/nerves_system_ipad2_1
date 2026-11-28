/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_PIO_H
#define K93_PIO_H
#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/limits.h>
#ifndef UINT64_MAX
#define UINT64_MAX U64_MAX
#endif
#else
#include <stdint.h>
#endif
#ifndef __KERNEL__
#include <stddef.h>
#endif
#define K93_PIO_RAW_BYTES 8208u
/* Experimental raw PIO path. Not a validated physical backend. The 8208-byte
 * request matches the captured constructor; generic PIO burst continuation needs
 * exact-device validation. Preserve all bytes; do not infer metadata placement. */
enum k93_pio_result { K93_PIO_FRESH, K93_PIO_RUNNING, K93_PIO_RAW_UNVERIFIED,
 K93_PIO_INVALID, K93_PIO_TIMEOUT, K93_PIO_OWNERSHIP, K93_PIO_IO, K93_PIO_STATUS, K93_PIO_STATUS_CAPTURED };
struct k93_pio {
 enum k93_pio_result result;
 uint32_t bytes, last_reg, last_value, row;
 uint64_t last_time, deadline;
 uint8_t status, attempted, last_read_valid;
 /* Opt-in full receive for exact status 0x49; never classed as valid data. */
 uint8_t capture_status49;
 /* Experimental full receive on retired-block status; never valid data. */
 uint8_t capture_status45;
 /* Receive four 1024-byte sectors per start. Poll FIFO readiness separately
  * for each sector. Only applies to the burst callback. */
 uint8_t grouped_rx;
 /* Under exclusive driver ownership, guard a contiguous set of register
  * setup operations as a phase. Starts, FIFO accesses and waits recheck. */
 uint8_t phase_rx;
 /* Under exclusive ownership, bracket one four-sector RX operation with
  * ownership checks. Keep per-sector readiness and bounded polling. */
 uint8_t guard_rx_group;
 /* Receive four 1028-byte sectors followed by four 1024-byte sectors. */
 uint8_t packed_rx;
};
struct k93_pio_ops {
 /* Clock in monotonically increasing microseconds. Every callback must return
  * within a bound; this deadline cannot recover a stalled MMIO bus access. */
 uint64_t (*now)(void *);
 /* Exact held-ownership/profile/clock admission, then phase-aware rechecks.
  * Must not modify hardware. The caller holds exclusivity for the entire call. */
 int (*guard)(void *,const struct k93_pio *);
 int (*read)(void *,uint32_t offset,uint32_t *);
 int (*write)(void *,uint32_t offset,uint32_t value);
};
/* One bus0/CE0 page, no DMA, reset, feature changes or retry. Context must be
 * fresh; callbacks must not reenter or reset it. Poll loops also have a finite
 * iteration limit in case the supplied clock stops advancing. On failure no further callback is issued; state/buffer remain diagnostic
 * and controller cleanup is NOT claimed. The caller must retain ownership.
 * Row uses k93_ppn_encode_row. Raw data is not an integrity-verified capture. */
enum k93_pio_result k93_pio_read(struct k93_pio *,uint32_t cau,uint32_t block,
 uint32_t page,uint32_t slc,uint8_t *raw,size_t capacity,uint64_t budget_us,
 const struct k93_pio_ops *,void *);
/* A synchronous callback drains only an already-ready RX FIFO burst, in wire
 * byte order. It consumes exactly words, returns before the next command, and
 * never changes registers or controller ownership. */
typedef void (*k93_fifo_drain)(void *context, uint8_t *dst, unsigned words);
enum k93_pio_result k93_pio_read_bursts(struct k93_pio *,uint32_t cau,uint32_t block,
 uint32_t page,uint32_t slc,uint8_t *raw,size_t capacity,uint64_t budget_us,
 const struct k93_pio_ops *,void *,k93_fifo_drain);
/* Both halves require the same exclusively held bus and transaction. The
 * caller may operate the other bus between status submission and collection. */
enum k93_pio_result k93_pio_start_read(struct k93_pio *,uint32_t cau,uint32_t block,
 uint32_t page,uint32_t slc,uint8_t *raw,size_t capacity,uint64_t budget_us,
 const struct k93_pio_ops *,void *,k93_fifo_drain);
enum k93_pio_result k93_pio_finish_read(struct k93_pio *,uint8_t *raw,size_t capacity,
 const struct k93_pio_ops *,void *,k93_fifo_drain);
/* Fixed read-only GET_FEATURE(0x9080), 16 firmware bytes. Same one-shot and
 * retain-on-failure contract as page reads; no SET_FEATURE or NAND reset. */
enum k93_pio_result k93_pio_firmware(struct k93_pio *,uint8_t *,size_t,
 uint64_t,const struct k93_pio_ops *,void *);
#endif
