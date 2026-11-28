/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_LINUX_PROGRAM_H
#define K93_LINUX_PROGRAM_H
#include "../native-write/packet.h"
int k93_linux_hw_open(void);
int k93_linux_receive(unsigned bank, unsigned block, unsigned page, u8 *main, u8 *meta);
void k93_linux_hw_close(void);
void __iomem *k93_linux_register(unsigned address);
/* Successful programs, sampled by the caller under its volume mutex. */
struct k93_program_times {
    u64 setup_ns, status_ns, finish_ns;
};
extern struct k93_program_times k93_program_times;
enum k93_scratch_result k93_submit_page(struct k93_scratch_program *,
    const struct nw_location *, const struct k93_scratch_buffers *, const struct k93_scratch_ops *);
enum k93_scratch_result k93_finish_page(struct k93_scratch_program *,
    const struct nw_location *, const struct k93_scratch_ops *);
int k93_linux_program_pair(const struct nw_location where[2], const u8 *first, const u8 *second);
/* One page per physical bank, alternating buses. The caller verifies all
 * four records before issuing another program to any of these banks. */
static inline int k93_four_bank_run(const struct nw_location where[4])
{
    unsigned seen = 0;
    for (unsigned i = 0; i < 4; ++i) {
        if (!nw_destination_valid(&where[i]) || (seen & (1u << where[i].bank)) ||
            (i && where[i].bus == where[i - 1].bus))
            return 0;
        seen |= 1u << where[i].bank;
    }
    return 1;
}
int k93_linux_program_four(const struct nw_location where[4], const u8 *const records[4]);
int k93_linux_program(const struct nw_location *where, const u8 *record);
/* One physical lane of a qualified inactive native checkpoint block.
 * Caller serializes erases with reads and programs, and verifies all lanes. */
int k93_linux_erase(const struct nw_location *where);
#endif
