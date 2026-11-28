/* SPDX-License-Identifier: GPL-2.0-only */
int k93_linux_program_four(const struct nw_location where[4], const u8 *const records[4])
{
    unsigned issued = 0, finished = 0;
    if (!where || !records || !transport_free() || !k93_four_bank_run(where))
        return -EINVAL;
    for (unsigned i = 0; i < 4; ++i)
        if (!records[i])
            return -EINVAL;
    while (finished < 4) {
        while (issued < 4 && issued - finished < 2) {
            const struct nw_location *next = &where[issued];
            begin_page(next, records[issued]);
            if (lanes[next->bus].program.result != K93_SCRATCH_RUNNING) {
                end_page(next);
                /* An uncertain handoff pins both owners. Only retire the
                 * previously submitted peer if this bus was released. */
                if (!lanes[next->bus].buffers.retained && finished < issued)
                    end_page(&where[finished]);
                return -EIO;
            }
            ++issued;
        }
        if (end_page(&where[finished])) {
            if (!lanes[where[finished].bus].buffers.retained && finished + 1 < issued)
                end_page(&where[finished + 1]);
            return -EIO;
        }
        ++finished;
    }
    return transport_free() ? 0 : -EIO;
}
