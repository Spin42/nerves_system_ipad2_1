/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_LINUX_ERASE_H
#define K93_LINUX_ERASE_H
#include "../native-write/packet.h"
#include "../k93_scratch_erase.h"

static inline int k93_linux_erase_location(const struct nw_location *where)
{
    return where && where->page == 0 && nw_destination_valid(where);
}

int k93_linux_emit_erase(const struct nw_location *, struct k93_scratch_restore *,
                         const struct k93_erase_ops *, void *);
#endif
