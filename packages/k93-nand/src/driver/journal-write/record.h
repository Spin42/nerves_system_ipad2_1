/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_JOURNAL_RECORD_H
#define K93_JOURNAL_RECORD_H

#include "../k93_scratch_program.h"

#define K93_JOURNAL_RECORDS 16u
#define K93_JOURNAL_HEADER 80u
#define K93_JOURNAL_RECORD_SIZE (16u + 8192u + 16u)

struct k93_journal_target {
    unsigned bank, bus, block, page, row;
};

/* Each address occurs exactly once in this production packet, in native order.
 * Both CAU1 banks share CE0. BCH/SLC row encoding matches the physical dump. */
static inline int k93_journal_target(unsigned generation, unsigned index,
                                     struct k93_journal_target *target)
{
    static const unsigned first_page[] = {41, 6, 10};
    if (generation < 1 || generation > sizeof(first_page) / sizeof(first_page[0]) || index >= K93_JOURNAL_RECORDS || !target)
        return 0;
    target->bus = index % 2;
    target->bank = 2 + target->bus;
    target->block = (generation == 1 ? 1 : 3) + (index % 4) / 2;
    target->page = first_page[generation - 1] + index / 4;
    target->row = 0x480000 | (target->block << 8) | target->page;
    return 1;
}

enum k93_scratch_result k93_journal_program_once(struct k93_scratch_program *,
    unsigned generation, unsigned index, const struct k93_scratch_buffers *, uint64_t budget_us,
    const struct k93_scratch_ops *, void *opaque);
#endif
