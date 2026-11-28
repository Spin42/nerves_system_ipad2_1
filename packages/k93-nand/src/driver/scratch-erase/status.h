/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_ERASE_STATUS_H
#define K93_ERASE_STATUS_H
#include "../k93_scratch_erase.h"

struct status_cycle {
    unsigned submitted, captured, acknowledged;
    uint32_t last_irq, before_clear, after_clear, events_before, events_after;
    unsigned baselines, low_samples;
};

struct status_port {
    int (*read)(void *, uint32_t reg, uint32_t *value);
    int (*write)(void *, uint32_t reg, uint32_t value);
    uint64_t (*now)(void *);
};

/* Clear the subordinate cause before the aggregate. The low read is the
 * barrier between two requests, including the PIO survey and the first one. */
static inline int status_low(struct status_cycle *s, const struct status_port *p, void *ctx)
{
    uint64_t start = p->now(ctx);
    unsigned poll;
    for (poll = 0; poll < 10000 && p->now(ctx) - start < 10000; poll++) {
        if (!p->read(ctx, 0x40044, &s->events_after) || !p->read(ctx, 0xc, &s->after_clear))
            return 0;
        if (!(s->after_clear & 0x100) && !(s->events_after & 0x20)) {
            s->low_samples++;
            return 1;
        }
    }
    return 0;
}

static inline int status_baseline(struct status_cycle *s, const struct status_port *p, void *ctx)
{
    if (s->captured != s->acknowledged || s->submitted != s->acknowledged ||
        !p->read(ctx, 0xc, &s->before_clear) || !p->read(ctx, 0x40044, &s->events_before))
        return 0;
    /* 0x4090 plus the observed Linux PIO clear_events aggregate W1C. */
    if (!p->write(ctx, 0x40040, 0) || !p->write(ctx, 0x10, 0) ||
        !p->write(ctx, 0x40010, 0) || !p->write(ctx, 0x40044, 0x31ffff) || !p->write(ctx, 0xc, 0x10f) ||
        !status_low(s, p, ctx))
        return 0;
    s->baselines++;
    return 1;
}

/* A separate observed low and rising latched bit for each native status
 * request. Old observations cannot satisfy the second request. */
static inline int status_arm(struct status_cycle *s, const struct status_port *p, void *ctx)
{
    if (s->submitted != s->acknowledged || s->submitted >= 2 ||
        !status_low(s, p, ctx))
        return 0;
    s->submitted++;
    return 1;
}

static inline int status_wait(struct status_cycle *s, const struct status_port *p,
                              void *ctx, uint64_t deadline)
{
    unsigned poll;
    if (s->submitted != s->captured + 1 || s->captured != s->acknowledged)
        return 0;
    for (poll = 0; poll < 100000 && p->now(ctx) < deadline; poll++) {
        if (!p->read(ctx, 0xc, &s->last_irq))
            return 0;
        if (s->last_irq & 0x100) {
            s->captured++;
            /* 020076P idle IRQ handler 0x4090, observed before status sample. */
            return p->write(ctx, 0x40040, 0) && p->write(ctx, 0x10, 0) &&
                p->write(ctx, 0x40044, 0x31ffff) && p->write(ctx, 0xc, 0xf);
        }
    }
    return 0;
}

/* The read PIO transport acknowledges bit 0x100 after sampling 0x40048.
 * Verify it deasserted before another status request can begin. */
static inline int status_ack(struct status_cycle *s, const struct status_port *p, void *ctx)
{
    if (s->captured != s->acknowledged + 1 || s->captured != s->submitted ||
        !p->write(ctx, 0x40044, 0x31ffff) || !p->write(ctx, 0xc, 0x100) || !status_low(s, p, ctx))
        return 0;
    s->acknowledged++;
    return 1;
}
#endif
