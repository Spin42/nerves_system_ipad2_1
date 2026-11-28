/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef IPAD2_K93_ROW_H
#define IPAD2_K93_ROW_H
#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/limits.h>
#ifndef UINT64_MAX
#define UINT64_MAX U64_MAX
#endif
#else
#include <stdint.h>
#endif

/* Geometry-profile approach follows Project-Cascadia PR #52. This structure
 * describes row arithmetic only: it does not select an FTL or authorize I/O. */
struct k93_ppn_geometry {
    uint32_t caus, blocks, mlc_pages, slc_pages;
    uint32_t page_bits, block_bits, cau_bits;
};
extern const struct k93_ppn_geometry k93_ppn_geometry;
int k93_ppn_encode_geometry_row(const struct k93_ppn_geometry *geometry,
                               uint32_t cau, uint32_t block, uint32_t page,
                               uint32_t slc, uint32_t *row);

/* Pure arithmetic for the observed K93 profile, not a controller interface.
 * cau is controller-local; no bus/CE selection is implied.
 * Returns 1 on success, 0 on invalid input; leaves *row unchanged on failure.
 * slc must be exactly 0 or 1. Output ownership/safety is NOT established here.
 */
int k93_ppn_encode_row(uint32_t cau, uint32_t block, uint32_t page,
                       uint32_t slc, uint32_t *row);
#endif
