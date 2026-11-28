/* SPDX-License-Identifier: GPL-2.0-only */
#include "k93_scratch_sequencer.h"

/* Diagnostic users sample ownership before every word. A dedicated volume
 * driver holding both controllers can sample this passive SRAM in groups. */
#ifndef K93_SEQ_GUARD_WORDS
#define K93_SEQ_GUARD_WORDS 1
#endif

/* K93 IOP 13G36, 0x8eb4, bus 0 and 171 MHz; words 2, 7 and 22 contain
 * the patched delay counts. All subscripts in this module are bounded. */
static const uint32_t expected[K93_SEQ_WORDS] = {
    0x08000077u, 0x0800007du, 0x0e000011u, 0x0a004040u,
    0x0cff0000u, 0x0d000000u, 0x08000079u, 0x0e000011u,
    0x0a004040u, 0x0cff0000u, 0x0d000000u, 0x10040020u,
    0x10040018u, 0x1004001cu, 0x10040014u, 0x0f040010u,
    0x0000000bu, 0x12040044u, 0x0000000bu, 0x0000000bu,
    0x0f040044u, 0x0000000bu, 0x0e00000au, 0x10040018u,
    0x10040014u, 0x0f040010u, 0x00000009u, 0x12040044u,
    0x00000009u, 0x00000009u, 0x0f040044u, 0x00000009u,
    0x0f040014u, 0x000000b0u, 0x10040018u, 0x0f040020u,
    0x00000002u, 0x0f040010u, 0x00000009u, 0x12040044u,
    0x00000009u, 0x00000009u, 0x0f040044u, 0x00000009u,
};

enum k93_seq_result k93_seq_observe(struct k93_seq_observation *s, uint32_t khz,
                                    const struct k93_seq_ops *ops, void *arg)
{
    unsigned i;

    if (!s)
        return K93_SEQ_INVALID;
    *s = (struct k93_seq_observation){0};
    if (khz != K93_SEQ_CLOCK_KHZ || !ops || !ops->held || !ops->read32)
        return K93_SEQ_INVALID;
    if (ops->held(arg) != 1)
        return K93_SEQ_OWNER_LOST;
    if (ops->read32(arg, K93_SEQ_CONTROL, &s->initial_control) != 1)
        return K93_SEQ_IO_ERROR;
    /* 0x32f0..0x330c is the native admission to the sequencer dump. */
    if (!(s->initial_control & 0x1000))
        return K93_SEQ_UNAVAILABLE;
    for (i = 0; i < K93_SEQ_WORDS; ++i) {
        if (i % K93_SEQ_GUARD_WORDS == 0 && ops->held(arg) != 1)
            return K93_SEQ_OWNER_LOST;
        if (ops->read32(arg, K93_SEQ_FIRST + 4 * i, &s->words[i]) != 1)
            return K93_SEQ_IO_ERROR;
        ++s->words_read;
        if (s->words[i] != expected[i])
            s->mismatch_mask |= (uint64_t)1 << i;
    }
    if (ops->held(arg) != 1)
        return K93_SEQ_OWNER_LOST;
    if (ops->read32(arg, K93_SEQ_CONTROL, &s->final_control) != 1)
        return K93_SEQ_IO_ERROR;
    if (ops->held(arg) != 1)
        return K93_SEQ_OWNER_LOST;
    if (s->initial_control != s->final_control)
        return K93_SEQ_UNAVAILABLE;
    return s->mismatch_mask ? K93_SEQ_MISMATCH : K93_SEQ_MATCH;
}

enum k93_seq_result k93_seq_install(struct k93_seq_observation *s,
    uint32_t khz, const struct k93_seq_ops *ops,
    int (*store32)(void *, uint32_t, uint32_t), void *arg, unsigned *attempted)
{
    enum k93_seq_result result;
    unsigned i;

    if (!attempted)
        return K93_SEQ_INVALID;
    *attempted = 0;
    if (!store32)
        return K93_SEQ_INVALID;
    result = k93_seq_observe(s, khz, ops, arg);
    if (result != K93_SEQ_MISMATCH)
        return result;
    for (i = 0; i < K93_SEQ_WORDS; ++i) {
        if (ops->held(arg) != 1)
            return K93_SEQ_OWNER_LOST;
        ++*attempted;
        if (store32(arg, K93_SEQ_FIRST + 4 * i, expected[i]) != 1)
            return K93_SEQ_IO_ERROR;
    }
    return k93_seq_observe(s, khz, ops, arg);
}
