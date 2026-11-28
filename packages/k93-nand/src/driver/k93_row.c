// SPDX-License-Identifier: GPL-2.0-only
#include "k93_row.h"

/* Adapted geometry-driven row construction from Project-Cascadia PR #52,
 * commit 702a9ed8e3d1800ca29af3628be0a6113e879173, apple_ppn.c make_row().
 * K93 values are independently verified against its iBEC and ApplePPNFTL.
 * In particular its SLC bit is 22, not the reference package's bit 23. */
const struct k93_ppn_geometry k93_ppn_geometry = {
    2u, 2048u, 256u, 128u, 8u, 11u, 3u
};

int k93_ppn_encode_geometry_row(const struct k93_ppn_geometry *g,
                               uint32_t cau, uint32_t block, uint32_t page,
                               uint32_t slc, uint32_t *row)
{
    uint32_t cau_shift, slc_shift;
    /* Check individual widths before any shift or addition of widths. */
    if (!g || !row || g->page_bits >= 32u || g->block_bits >= 32u ||
        g->cau_bits >= 32u)
        return 0;
    cau_shift = g->page_bits + g->block_bits;
    slc_shift = cau_shift + g->cau_bits;
    if (slc_shift >= 32u || !g->caus || !g->blocks || !g->mlc_pages ||
        !g->slc_pages || g->slc_pages > g->mlc_pages ||
        g->caus > (1u << g->cau_bits) ||
        g->blocks > (1u << g->block_bits) ||
        g->mlc_pages > (1u << g->page_bits))
        return 0;
    if (cau >= g->caus || block >= g->blocks || slc > 1u)
        return 0;
    if (page >= (slc ? g->slc_pages : g->mlc_pages))
        return 0;
    *row = page | (block << g->page_bits) | (cau << cau_shift) |
           (slc << slc_shift);
    return 1;
}

int k93_ppn_encode_row(uint32_t cau, uint32_t block, uint32_t page,
                       uint32_t slc, uint32_t *row)
{
    return k93_ppn_encode_geometry_row(&k93_ppn_geometry, cau, block, page,
                                       slc, row);
}
