/* SPDX-License-Identifier: GPL-2.0-only */
/* The collector has staged complete copies at consecutive destinations.
 * The caller publishes the replacement directory only after all readbacks. */
static int append_gc_copies(u32 first, unsigned count, const u8 *records)
{
    unsigned slot = 0;
    while (slot < count) {
        const u8 *record = records + slot * K93_CHECKPOINT_RECORD_BYTES;
        if (READ_ONCE(pair_gc) && READ_ONCE(pair_program) && slot + 1 < count) {
            if (append_record_pair(first + slot, record, record + K93_CHECKPOINT_RECORD_BYTES,
                                   &paired_gc_copy_pages))
                return -EIO;
            slot += 2;
        } else {
            if (append_record(first + slot, record))
                return -EIO;
            ++slot;
        }
    }
    return 0;
}
