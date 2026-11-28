/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef IPAD2_K93_METADATA_H
#define IPAD2_K93_METADATA_H
#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stddef.h>
#include <stdint.h>
#endif

/* Apply the observed row-indexed XOR to a supplied 16-byte metadata record.
 * Only bytes 0..11 change. The same operation reverses itself at the same row.
 * Caller must establish that the record needs this transform: it is conditional
 * in AppleIOPFMI, not a universal physical-spare decoder.
 * Returns 0 without modification for null or non-16-byte input, otherwise 1.
 * No device access, allocation, padding, status interpretation or ownership test.
 */
int k93_ppn_xor_metadata(uint32_t row, uint8_t *metadata, size_t length);
#endif
