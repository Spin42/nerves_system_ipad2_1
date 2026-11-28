/* SPDX-License-Identifier: GPL-2.0-only */
/* An isolated bit in a fully received 0x49 record disqualifies the target.
 * One independent serial reread records whether the observation repeats.
 * Neither outcome grants blank evidence for this page. */
/* Caller has selected erased-page capture and holds the volume mutex. */
/* Off: trust the block's erase verification and each program's readback. */
static bool blank_check = true;
module_param(blank_check, bool, 0644);
static bool capture_index_rejection;
static u32 rejected_index_token;

static void confirm_rejected_blank(u32 token)
{
    int confirmation = read_token(token, observed_record, observed_record + 8192);
    pr_err("k93-linux-nand: rejected blank target token=%u block=%u slot=%u independent_read=%d\n",
           token, token / 1024, token % 1024, confirmation);
    if (capture_index_rejection && confirmation == -EBADMSG)
        rejected_index_token = token;
}

static int read_blank(u32 token)
{
    bool previous_scan = checkpoint_scan, previous_probe = probing_blank;
    int rc;
    checkpoint_scan = true;
    probing_blank = true;
    rc = read_token(token, observed_record, observed_record + 8192);
    if (rc == -EBADMSG)
        confirm_rejected_blank(token);
    probing_blank = previous_probe;
    checkpoint_scan = previous_scan;
    return rc == K93_STORAGE_READ_ERASED ? 0 : -EIO;
}
