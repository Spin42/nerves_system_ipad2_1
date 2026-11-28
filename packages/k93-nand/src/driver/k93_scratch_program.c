/* SPDX-License-Identifier: GPL-2.0-only */
#include "k93_scratch_program.h"
#include "k93_row.h"
#include "journal-write/record.h"

/* Physical addresses match installed K93 IOP 13G36, helper 0x99a8. */
#define FMI 0x31200000u
#define CONTROL (FMI + 4)
#define INSTRUCTION (FMI + 0xc0000)
#define OPERAND (FMI + 0xc0014)
#define IRQ (FMI + 0xc0020)
#define CDMA 0x37000000u
#define POLL_LIMIT 100000u

struct transport {
    struct k93_scratch_program *state;
    const struct k93_scratch_ops *ops;
    void *arg;
    unsigned bus, hardware_handoff;
};

/* The sequencer observer uses bus-zero physical addresses. DMA plans already
 * carry the hardware address and channel number for the selected controller. */
static uint32_t physical(struct transport *t, uint32_t address)
{
    if (address >= FMI && address < FMI + 0x100000)
        return address + t->bus * 0x100000;
    return address;
}

static int fail(struct transport *t, enum k93_scratch_result result)
{
    t->state->result = result;
    return 0;
}

static int time_left(struct transport *t)
{
    uint64_t now = t->ops->now_us(t->arg);

    if (now < t->state->last_time || now >= t->state->deadline)
        return fail(t, K93_SCRATCH_TIMEOUT);
    t->state->last_time = now;
    return 1;
}

static int held(struct transport *t)
{
    if (!time_left(t))
        return 0;
    if (t->ops->held(t->arg, t->state) != 1)
        return fail(t, K93_SCRATCH_LOST_OWNER);
    return time_left(t);
}

static int store(struct transport *t, uint32_t address, uint32_t value)
{
    struct k93_scratch_program *s = t->state;

    if (!held(t))
        return 0;
    s->last_address = physical(t, address);
    s->last_value = value;
    s->mmio_attempted = 1;
    if (address == INSTRUCTION && value == 0x08000017)
        s->confirm_attempted = 1;
    if (t->ops->write32(t->arg, physical(t, address), value) != 1)
        return fail(t, K93_SCRATCH_IO_ERROR);
    return time_left(t);
}

static int sequencer_read(void *arg, uint32_t address, uint32_t *value)
{
    struct transport *t = arg;
    t->state->last_address = physical(t, address);
    if (t->ops->read32(t->arg, physical(t, address), value) != 1)
        return fail(t, K93_SCRATCH_IO_ERROR);
    t->state->last_value = *value;
    return time_left(t);
}

static int sequencer_held(void *arg)
{
    return held(arg);
}

static int load(struct transport *t, uint32_t address, uint32_t *value)
{
    return held(t) && sequencer_read(t, address, value);
}

static int verify_macros(struct transport *t)
{
    const struct k93_seq_ops ops = {sequencer_held, sequencer_read};
    struct k93_scratch_program *s = t->state;

    s->sequencer_result = k93_seq_observe(&s->sequencer, K93_SCRATCH_CLOCK_KHZ, &ops, t);
    if (s->sequencer_result == K93_SEQ_MATCH)
        return 1;
    if (s->result == K93_SCRATCH_RUNNING)
        fail(t, K93_SCRATCH_MACROS_UNVERIFIED);
    return 0;
}

static int verify_tx_registers(struct transport *t, unsigned slot)
{
    const struct k93_dma_write *writes = t->state->dma[slot].writes;
    uint32_t observed;
    unsigned i;

    for (i = 2; i <= 5; ++i) {
        uint32_t expected = i == 3 ? k93_tx_fifo_readback(slot) + t->bus * 0x100000 : writes[i].value;
        if (!load(t, writes[i].address, &observed))
            return 0;
        if (observed != expected)
            return fail(t, K93_SCRATCH_DMA_ERROR);
    }
    if (!load(t, writes[1].address, &observed))
        return 0;
    return observed == 0x20000 || fail(t, K93_SCRATCH_DMA_ERROR);
}

static int start_dma(struct transport *t)
{
    unsigned channel, step;

    for (channel = 0; channel < 2; ++channel) {
        const struct k93_dma_plan *plan = &t->state->dma[channel];
        t->state->dma_attempted |= 1u << channel;
        for (step = 0; step < sizeof(plan->writes) / sizeof(plan->writes[0]); ++step) {
            if (step == 6 && !verify_tx_registers(t, channel))
                return 0;
            if (!store(t, plan->writes[step].address, plan->writes[step].value))
                return 0;
        }
    }
    return 1;
}

static int close_dma_clock(struct transport *t, unsigned slot, uint32_t base)
{
    struct k93_scratch_program *s = t->state;
    unsigned sample, poll;

    if (t->hardware_handoff) {
        /* The native completion handler acknowledges the event and gates the
         * clock. Linux retains ownership for descriptor restoration, so request
         * STOP after observing completion and ACK, as in the physical RX path. */
        if (!store(t, base, 2))
            return 0;
        for (poll = 0; poll < POLL_LIMIT; ++poll) {
            if (!load(t, base, &s->dma_csr[slot]) ||
                !load(t, base + 12, &s->dma_remaining[slot]))
                return 0;
            if (s->dma_csr[slot] & 0x140000)
                return fail(t, K93_SCRATCH_DMA_ERROR);
            if (!(s->dma_csr[slot] & 0x80000) &&
                k93_dma_stopped_snapshot(s->dma_csr[slot], s->dma_remaining[slot]))
                break;
        }
        if (poll == POLL_LIMIT)
            return fail(t, K93_SCRATCH_TIMEOUT);
    }
    /* Check twice while the channel registers are still clocked. Keep the
     * clock and mappings held if the hardware cannot confirm a clean stop. */
    for (sample = 0; sample < 2; ++sample) {
        if (!load(t, base, &s->dma_csr[slot]) ||
            !load(t, base + 12, &s->dma_remaining[slot]))
            return 0;
        if ((s->dma_csr[slot] & 0x80000) ||
            !k93_dma_stopped_snapshot(s->dma_csr[slot], s->dma_remaining[slot]))
            return fail(t, K93_SCRATCH_DMA_ERROR);
    }
    s->dma_stopped |= 1u << slot;
    return store(t, CDMA + 8, 1u << (5 + 2 * t->bus + slot));
}

static int complete_dma(struct transport *t, unsigned slot)
{
    uint32_t channel = 5 + 2 * t->bus + slot, base = CDMA + 0x1000 * channel;
    struct k93_scratch_program *s = t->state;
    unsigned poll;

    for (poll = 0; poll < POLL_LIMIT; ++poll) {
        enum k93_dma_event event;
        if (!load(t, base, &s->dma_csr[slot]) ||
            !load(t, base + 12, &s->dma_remaining[slot]))
            return 0;
        /* The ISR at 0xd1e4 uses the same CSR bits in both directions.
         * Also require zero hardware residue for each one-segment mapping. */
        event = k93_dma_receive_event(s->dma_csr[slot], s->dma_remaining[slot]);
        if (event == K93_DMA_FAULT || event == K93_DMA_PARTIAL)
            return fail(t, K93_SCRATCH_DMA_ERROR);
        if (event == K93_DMA_EVENT_COMPLETE) {
            if (!store(t, base, 0x80000))
                return 0;
            s->dma_completed |= 1u << slot;
            return close_dma_clock(t, slot, base);
        }
    }
    return fail(t, K93_SCRATCH_TIMEOUT);
}

/* Check W1C before NAND submission, then again after the completion ACK. */
static int irq_clear(struct transport *t)
{
    uint32_t irq;
    if (!t->hardware_handoff)
        return 1;
    if (!load(t, IRQ, &irq))
        return 0;
    t->state->irq = irq;
    return !(irq & 0x81) || fail(t, K93_SCRATCH_IRQ_FAULT);
}

static int complete_fmi(struct transport *t)
{
    struct k93_scratch_program *s = t->state;
    uint32_t value;
    unsigned poll;

    for (poll = 0; poll < POLL_LIMIT; ++poll) {
        if (!load(t, IRQ, &s->irq))
            return 0;
        if (s->irq & 0x80)
            return fail(t, K93_SCRATCH_IRQ_FAULT);
        if (s->irq & 1) {
            if (!store(t, IRQ, 1) || !irq_clear(t) || !load(t, FMI + 0x40048, &value))
                return 0;
            s->raw_status = (uint8_t)value;
            s->status_valid = 1;
            /* 0x62 was physically observed on the first K93 SLC journal
             * program. 0x99a8 returns success for both 0x40 and 0x62, and the
             * synchronous host result is zero. Preserve the actual byte. */
            if (s->raw_status != 0x40 && !(t->hardware_handoff && s->raw_status == 0x62))
                return fail(t, K93_SCRATCH_STATUS_ERROR);
            return load(t, CONTROL, &value) && store(t, CONTROL, value | 0x100) &&
                   store(t, INSTRUCTION, 0x09000000);
        }
    }
    return fail(t, K93_SCRATCH_TIMEOUT);
}

static enum k93_scratch_result submit_program(struct k93_scratch_program *s,
    unsigned bus, unsigned row, unsigned hardware_handoff,
    const struct k93_scratch_buffers *buffers, uint64_t budget_us,
    const struct k93_scratch_ops *ops, void *opaque)
{
    struct transport t = {s, ops, opaque, bus, hardware_handoff};

    if (!s)
        return K93_SCRATCH_REJECTED;
    if (s->result != K93_SCRATCH_FRESH)
        return s->result;
    s->result = K93_SCRATCH_REJECTED;
    if (!ops || !ops->now_us || !ops->prepare || !ops->held || !ops->read32 ||
        !ops->write32 || !buffers || !budget_us ||
        !k93_dma_plan_program(s->dma, bus, buffers->main, buffers->metadata,
                              buffers->main_desc, buffers->metadata_desc))
        return s->result;
    s->row = row;
    s->last_time = ops->now_us(opaque);
    if (budget_us > ~(uint64_t)0 - s->last_time)
        return s->result;
    s->deadline = s->last_time + budget_us;
    s->result = K93_SCRATCH_RUNNING;
    if (!held(&t))
        return s->result;
    if (ops->prepare(opaque, buffers, s->dma) != 1) {
        s->result = K93_SCRATCH_REJECTED;
        return s->result;
    }
    /* 0x2738 loads the kHz field from the host message. 0x99a8 scales this
     * by 1000. The K93 PPN initializer 0x8008 supplies configuration 5. */
    if (!store(&t, CONTROL, 6) || !store(&t, FMI + 0xc002c, K93_SCRATCH_CLOCK_KHZ * 1000u) ||
        !store(&t, CONTROL, 0x100) || !store(&t, IRQ, 0xffffffff) || !irq_clear(&t) ||
        !store(&t, FMI, 5) || !store(&t, FMI + 0x34, 0x20840008) ||
        !store(&t, FMI + 0x40020, 2) || !store(&t, CONTROL, 0x1104) ||
        !verify_macros(&t) || !irq_clear(&t) || !start_dma(&t))
        return s->result;
    if (!store(&t, INSTRUCTION, 0x09000001) || !store(&t, OPERAND, s->row) ||
        !store(&t, OPERAND, 0x8a) || !store(&t, INSTRUCTION, 0x11001709) ||
        !store(&t, INSTRUCTION, 0x0b000000) || !store(&t, INSTRUCTION, 0x08000017) ||
        !store(&t, INSTRUCTION, 0x11000605))
        return s->result;
    return K93_SCRATCH_RUNNING;
}

static enum k93_scratch_result finish_program(struct k93_scratch_program *s,
    unsigned bus, unsigned row, unsigned hardware_handoff,
    const struct k93_scratch_ops *ops, void *opaque)
{
    struct transport t = {s, ops, opaque, bus, hardware_handoff};
    if (!s || !ops || !ops->now_us || !ops->held || !ops->read32 || !ops->write32)
        return K93_SCRATCH_REJECTED;
    if (s->result != K93_SCRATCH_RUNNING)
        return s->result;
    if (s->row != row || !s->confirm_attempted || s->dma_attempted != 3 ||
        s->last_address != physical(&t, INSTRUCTION) || s->last_value != 0x11000605)
        return K93_SCRATCH_REJECTED;
    if (complete_fmi(&t) && complete_dma(&t, 0) && complete_dma(&t, 1) && held(&t))
        s->result = K93_SCRATCH_COMPLETED_UNVERIFIED;
    return s->result;
}

static enum k93_scratch_result program_once(struct k93_scratch_program *s,
    unsigned bus, unsigned row, unsigned hardware_handoff,
    const struct k93_scratch_buffers *buffers, uint64_t budget_us,
    const struct k93_scratch_ops *ops, void *opaque)
{
    enum k93_scratch_result result;
    if (s && s->result != K93_SCRATCH_FRESH)
        return s->result;
    result = submit_program(s, bus, row, hardware_handoff,
                            buffers, budget_us, ops, opaque);
    if (result == K93_SCRATCH_RUNNING)
        return finish_program(s, bus, row, hardware_handoff, ops, opaque);
    return result;
}

enum k93_scratch_result k93_scratch_program_once(struct k93_scratch_program *s,
    const struct k93_scratch_buffers *buffers, uint64_t budget_us,
    const struct k93_scratch_ops *ops, void *opaque)
{
    uint32_t row;
    if (!k93_ppn_encode_row(0, K93_SCRATCH_BLOCK, 0, 0, &row))
        return K93_SCRATCH_REJECTED;
    return program_once(s, 0, row, s && s->hardware_handoff, buffers, budget_us, ops, opaque);
}

enum k93_scratch_result k93_journal_program_once(struct k93_scratch_program *s,
    unsigned generation, unsigned index, const struct k93_scratch_buffers *buffers, uint64_t budget_us,
    const struct k93_scratch_ops *ops, void *opaque)
{
    struct k93_journal_target target;
    if (!k93_journal_target(generation, index, &target)) {
        if (s && s->result == K93_SCRATCH_FRESH)
            s->result = K93_SCRATCH_REJECTED;
        return s ? s->result : K93_SCRATCH_REJECTED;
    }
    return program_once(s, target.bus, target.row, 1, buffers, budget_us, ops, opaque);
}
