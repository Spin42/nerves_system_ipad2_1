// SPDX-License-Identifier: GPL-2.0-only
#include "packet.h"
#include "../k93_scratch_program.c"

enum k93_scratch_result nw_program(struct k93_scratch_program *s, const struct nw_location *p,
    const struct k93_scratch_buffers *b, const struct k93_scratch_ops *ops, void *arg)
{
    if (!p || !nw_destination_valid(p))
        return K93_SCRATCH_REJECTED;
    return program_once(s, p->bus, p->row, 1, b, 2000000, ops, arg);
}
