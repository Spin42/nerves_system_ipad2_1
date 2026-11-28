/* SPDX-License-Identifier: GPL-2.0-only */
#include "k93_scratch_erase.h"
#include "k93_row.h"
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif

static int reject(struct k93_scratch_restore *s)
{
    s->phase = K93_RESTORE_FAILED;
    return 0;
}

int k93_scratch_observe(struct k93_scratch_restore *s, uint32_t bank, uint32_t block,
                        uint32_t page, uint32_t slc, const struct k93_pio *physical,
                        const uint8_t *raw, size_t length, int idle_verified,
                        const uint8_t *programmed_image)
{
    uint32_t row, next, per_block, expected_slc;
    int classification, programmed;
    size_t i;
    if (!s) return 0;
    if (s->phase != K93_RESTORE_CHECK_PROGRAM && s->phase != K93_RESTORE_CHECK_ERASED)
        return 0;
    expected_slc = s->pages >= K93_SCRATCH_MLC_PAGES;
    next = expected_slc ? s->pages - K93_SCRATCH_MLC_PAGES : s->pages;
    per_block = expected_slc ? 128u : 256u;
    if (bank || slc != expected_slc || s->pages >= K93_SCRATCH_SURVEY_PAGES ||
        block != K93_SCRATCH_BLOCK - 1u + next / per_block || page != next % per_block ||
        !k93_ppn_encode_row(0, block, page, slc, &row) || !physical || physical->row != row ||
        !physical->attempted || length != K93_PIO_RAW_BYTES || !raw || idle_verified != 1)
        return reject(s);
    classification = k93_storage_classify_physical(physical, raw, length, idle_verified, 1);
    programmed = s->phase == K93_RESTORE_CHECK_PROGRAM && block == K93_SCRATCH_BLOCK && !page && !slc;
    if (programmed) {
        if (classification != K93_STORAGE_READ_DATA || !programmed_image ||
            memcmp(raw, programmed_image, length) != 0) return reject(s);
        for (i = 0; i < length && raw[i] == 0xff; ++i) {}
        if (i == length) return reject(s);
    } else if (slc && s->phase == K93_RESTORE_CHECK_PROGRAM && block == K93_SCRATCH_BLOCK) {
        if (classification != K93_STORAGE_READ_DATA && classification != K93_STORAGE_READ_ERASED)
            return reject(s);
    } else if (classification != K93_STORAGE_READ_ERASED) {
        return reject(s);
    }
    if (++s->pages == K93_SCRATCH_SURVEY_PAGES) {
        s->phase = s->phase == K93_RESTORE_CHECK_PROGRAM
                 ? K93_RESTORE_ERASE_READY : K93_RESTORE_CONTENTS_MATCH;
    }
    return 1;
}

struct erase_io {
    struct k93_scratch_restore *s;
    const struct k93_erase_ops *ops;
    void *context;
    uint64_t last, deadline;
};

static int in_time(struct erase_io *io)
{
    uint64_t now = io->ops->now(io->context);
    if (now < io->last || now >= io->deadline) return 0;
    io->last = now;
    return 1;
}

static int guarded(struct erase_io *io)
{
    return in_time(io) && io->ops->guard(io->context, io->s) == 1 && in_time(io);
}

static int wr(struct erase_io *io, uint32_t reg, uint32_t value)
{
    if (!guarded(io)) return 0;
    if (reg == 0x40010 && value == 0xb)
        io->s->erase_submitted = 1;  /* Latch before a potentially side-effecting callback. */
    return io->ops->write(io->context, reg, value) == 1 && in_time(io);
}

static int rd(struct erase_io *io, uint32_t reg, uint32_t *value)
{
    return guarded(io) && io->ops->read(io->context, reg, value) == 1 && in_time(io);
}

/* Firmware helpers 0x6630, 0x6774, 0x6404 and 0x646c poll and acknowledge
 * the same register. Bound both a stalled clock and a missing event. */
static int phase(struct erase_io *io, uint32_t mask)
{
    uint32_t events, count;
    if (!wr(io, 0x40010, mask)) return 0;
    for (count = 0; count < 100000u; ++count) {
        if (!rd(io, 0x40044, &events)) return 0;
        if ((events & mask) == mask) return wr(io, 0x40044, mask);
    }
    return 0;
}

static int sample(struct erase_io *io, uint32_t opcode, uint32_t mask, uint8_t *status)
{
    uint32_t config, sampled;
    if (!wr(io, 0x40014, opcode) || !phase(io, mask) ||
        !wr(io, 0x40040, 0) || !wr(io, 0x10, 0) ||
        !wr(io, 0x40044, 0x31ffff) || !wr(io, 0xc, 0xf) ||
        !wr(io, 0x10, 0x100) || !rd(io, 0x40008, &config) ||
        !wr(io, 0x40008, config & ~0x100000u) || !wr(io, 0x4004c, 0x4040) ||
        !wr(io, 0x40024, 0) || !wr(io, 0x40040, 0x20) ||
        !wr(io, 0x40010, 0x50) || !guarded(io) ||
        io->ops->wait_status_irq(io->context, io->deadline) != 1 || !in_time(io) ||
        !rd(io, 0x40048, &sampled)) return 0;
    *status = (uint8_t)sampled;
    ++io->s->samples;
    if (!wr(io, 0x40010, 0)) return 0;
    return 1;
}

enum k93_erase_terminal k93_scratch_erase_terminal(uint8_t wait, uint8_t operation)
{
    if ((wait & 0x50) != 0x40 || (operation & 0x50) != 0x40)
        return K93_ERASE_UNCERTAIN;
    return (operation & 5) ? K93_ERASE_MEDIA_FLAGGED : K93_ERASE_NO_MEDIA_ERROR;
}

static int finish_erase(struct erase_io *io)
{
    struct k93_scratch_restore *s = io->s;
    if (!sample(io, 0x79, 1, &s->wait_status) ||
        !sample(io, 0x7d77, 3, &s->operation_status) ||
        !wr(io, 0x40014, 0x77) || !phase(io, 1) ||
        !wr(io, 0x4000c, 0) || !guarded(io))
        return reject(s);
    /* The native IOP always queries the actual operation byte, then exits
     * mode and deselects. The earlier 0x79 byte is never the erase result. */
    if (k93_scratch_erase_terminal(s->wait_status, s->operation_status) == K93_ERASE_UNCERTAIN)
        return reject(s);
    s->phase = K93_RESTORE_CHECK_ERASED;
    s->pages = 0;
    return 1;
}

int k93_scratch_erase_check(struct k93_scratch_restore *s, const struct k93_erase_ops *ops,
                            void *context, uint64_t budget_us)
{
    struct erase_io io = { .s = s, .ops = ops, .context = context };
    if (!s || s->phase != K93_RESTORE_FAILED || !s->erase_submitted ||
        !ops || !ops->now || !ops->guard || !ops->read || !ops->write ||
        !ops->wait_status_irq || !budget_us)
        return 0;
    io.last = ops->now(context);
    if (budget_us > UINT64_MAX - io.last) return 0;
    io.deadline = io.last + budget_us;
    s->phase = K93_RESTORE_ERASE_STARTED;
    s->samples = 0;
    return finish_erase(&io);
}

static int erase_row(struct k93_scratch_restore *s, const struct k93_erase_ops *ops,
                      void *context, uint64_t budget_us, uint32_t row)
{
    struct erase_io io;
    if (!s || s->phase != K93_RESTORE_ERASE_READY) return 0;
    if (!ops || !ops->now || !ops->guard || !ops->read || !ops->write ||
        !ops->wait_status_irq || !budget_us || s->erase_submitted || s->samples)
        return reject(s);
    io.s = s;
    io.ops = ops;
    io.context = context;
    io.last = ops->now(context);
    if (budget_us > UINT64_MAX - io.last) return reject(s);
    io.deadline = io.last + budget_us;
    s->phase = K93_RESTORE_ERASE_STARTED;
    if (!wr(&io, 0x4000c, 0) || !wr(&io, 0x4000c, 1) ||
        !wr(&io, 0x40014, 0xd76a) || !wr(&io, 0x40018, row) ||
        !wr(&io, 0x40020, 2) || !phase(&io, 0xb))
        return reject(s);
    return finish_erase(&io);
}

int k93_scratch_erase(struct k93_scratch_restore *s, const struct k93_erase_ops *ops,
                      void *context, uint64_t budget_us)
{
    uint32_t row;
    if (!s || s->phase != K93_RESTORE_ERASE_READY)
        return 0;
    if (s->pages != K93_SCRATCH_SURVEY_PAGES ||
        !k93_ppn_encode_row(0, K93_SCRATCH_BLOCK, 0, 0, &row))
        return reject(s);
    return erase_row(s, ops, context, budget_us, row);
}
