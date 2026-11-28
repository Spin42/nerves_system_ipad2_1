// SPDX-License-Identifier: GPL-2.0-only
#include <linux/io.h>
#include "linux_program.h"
#include "../k93_dma_plan.c"
#define K93_SEQ_GUARD_WORDS 8
#include "../k93_scratch_sequencer.c"
#include "../native-write/program.c"

enum k93_scratch_result k93_submit_page(struct k93_scratch_program *s,
    const struct nw_location *p, const struct k93_scratch_buffers *b,
    const struct k93_scratch_ops *ops)
{
    if (!nw_destination_valid(p))
        return K93_SCRATCH_REJECTED;
    return submit_program(s, p->bus, p->row, 1, b, 2000000, ops, NULL);
}

enum k93_scratch_result k93_finish_page(struct k93_scratch_program *s,
    const struct nw_location *p, const struct k93_scratch_ops *ops)
{
    return finish_program(s, p->bus, p->row, 1, ops, NULL);
}
