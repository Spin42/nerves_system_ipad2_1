// SPDX-License-Identifier: GPL-2.0-only
#include "linux_erase.h"
#include "../k93_scratch_erase.c"

int k93_linux_emit_erase(const struct nw_location *where,
                         struct k93_scratch_restore *transaction,
                         const struct k93_erase_ops *ops, void *context)
{
    if (!k93_linux_erase_location(where))
        return 0;
    return erase_row(transaction, ops, context, 5000000, where->row);
}
