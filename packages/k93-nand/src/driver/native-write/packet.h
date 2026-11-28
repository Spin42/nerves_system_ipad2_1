/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_NATIVE_PACKET_H
#define K93_NATIVE_PACKET_H

#include "../k93_scratch_program.h"
#include "../k93_row.h"

#define NW_RECORDS 13u
#define NW_MAIN 8192u
#define NW_META 16u
#define NW_PAYLOAD (NW_MAIN + NW_META)
#define NW_HEADER 16u
#define NW_DESC 24u
#define NW_RECORD (NW_DESC + NW_PAYLOAD)
#define NW_GUARD (NW_DESC + 32u)
#define NW_MAX_GUARDS 8192u
/* The host build pins the same-boot physical capture after native VFL replay. */
#ifndef NW_VFL_DIGEST
#define NW_VFL_DIGEST ""
#endif

struct nw_location {
    unsigned bank, block, page, slc, bus, row;
};

static inline int nw_location_valid(const struct nw_location *p)
{
    uint32_t row;
    return p->bank < 4 && p->bus == p->bank % 2 &&
        k93_ppn_encode_row(p->bank / 2, p->block, p->page, p->slc, &row) && row == p->row;
}

static inline int nw_destination_valid(const struct nw_location *p)
{
    /* Only main-area MLC append pages. The boot area, journal and VFL
     * reservation for the Linux volume are excluded. Other corners are
     * governed by the exact signed-off packet and captured VFL mapping. */
    return nw_location_valid(p) && !p->slc && p->block > 4 &&
        !(p->bank == 0 && (p->block == 1969 || p->block == 1970));
}

enum k93_scratch_result nw_program(struct k93_scratch_program *, const struct nw_location *,
    const struct k93_scratch_buffers *, const struct k93_scratch_ops *, void *);

#ifdef __KERNEL__
void __iomem *nw_register(u32 physical);
int nw_verify_journal(void);
bool nw_read_retained(void);
int nw_read(const struct nw_location *, u8 data[NW_PAYLOAD]);
#endif

#endif
