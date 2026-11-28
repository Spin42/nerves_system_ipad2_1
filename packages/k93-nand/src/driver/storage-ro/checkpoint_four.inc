/* SPDX-License-Identifier: GPL-2.0-only */
static bool checkpoint_four;
module_param(checkpoint_four, bool, 0644);
MODULE_PARM_DESC(checkpoint_four, "Pipeline four independent checkpoint body records and verify before advancing");
static unsigned checkpoint_four_pages;
module_param(checkpoint_four_pages, uint, 0444);
static u8 four_readback[4][NW_PAYLOAD];

/* A positive return requests the established pair path before any I/O.
 * All scratch and both controllers belong to the volume mutex holder. */
static int append_record_four(u32 token, const u8 *const records[4])
{
    struct nw_location loc[4];
    struct pending_read reads[4];
    u64 start;
    int rc;
    for (unsigned i = 0; i < 4; ++i) {
        if (linux_destination(token + i, &loc[i]))
            return -EIO;
        reads[i].loc.bank = loc[i].bank;
        reads[i].loc.block = loc[i].block;
        reads[i].page = loc[i].page;
        reads[i].main = four_readback[i];
        reads[i].meta = four_readback[i] + NW_MAIN;
    }
    if (!k93_four_bank_run(loc))
        return 1;
    for (unsigned i = 0; i < 4; ++i)
        if (consume_blank(token + i, &loc[i]))
            return -EIO;
    start = ktime_get_ns();
    if (k93_linux_program_four(loc, records))
        return -EIO;
    account_io(&program_time, start);
    program_time.calls += 3;
    rc = read_physical_run(reads, 4, K93_STORAGE_READ_DATA);
    if (rc)
        return rc < 0 ? rc : -EIO;
    for (unsigned i = 0; i < 4; ++i)
        if (memcmp(four_readback[i], records[i], NW_PAYLOAD))
            return -EIO;
    return 0;
}

static int write_checkpoint_records(u32 first, const u8 records[10][NW_PAYLOAD], bool pair_body)
{
    unsigned i = 0;
    while (i < 10) {
        if (pair_body && (i == 1 || i == 5) && READ_ONCE(checkpoint_four) && READ_ONCE(pair_read)) {
            const u8 *body[4] = {records[i], records[i+1], records[i+2], records[i+3]};
            int rc = append_record_four(first + i, body);
            if (rc < 0)
                return rc;
            if (!rc) {
                checkpoint_four_pages += 4;
                i += 4;
                continue;
            }
        }
        if (pair_body && i && i + 2 < 10) {
            if (append_record_pair(first + i, records[i], records[i + 1], &paired_checkpoint_pages))
                return -EIO;
            i += 2;
        } else {
            if (append_record(first + i, records[i]))
                return -EIO;
            ++i;
        }
    }
    return 0;
}
