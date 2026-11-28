/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_READ_BUS_ORDER_H
#define K93_READ_BUS_ORDER_H

/* Each populated slot appears once, in FIFO order within its bus. The return
 * value is the length of the alternating prefix suitable for read_physical_run. */
static unsigned order_read_slots(const u8 *lane0, unsigned n0, const u8 *lane1,
                                 unsigned n1, u8 *order)
{
    const u8 *lanes[] = {lane0, lane1};
    unsigned sizes[] = {n0, n1}, used[] = {0, 0};
    unsigned bus = n1 > n0, n = 0, paired = 0;
    if (n0 && n1) {
        while (used[bus] < sizes[bus]) {
            order[n++] = lanes[bus][used[bus]++];
            bus ^= 1;
        }
        paired = n;
    }
    for (bus = 0; bus < 2; ++bus)
        while (used[bus] < sizes[bus])
            order[n++] = lanes[bus][used[bus]++];
    return paired;
}
#endif
