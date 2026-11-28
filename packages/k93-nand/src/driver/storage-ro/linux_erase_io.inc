/* SPDX-License-Identifier: GPL-2.0-only */
/* Uses the same PIO controller windows, register guards, fault latch and
 * serialization as the read path. The bus selects the controller; the row
 * carries the CAU and physical block selected by the current VFL map. */
#include "linux_erase.h"
#include "../scratch-erase/status.h"

static const bool recovery_attempted;
static bool ready, attempted, erase_trigger, erase_accepted;
static unsigned last_reg, last_value, erase_bus;
static u32 erase_row_address;
static struct status_cycle cycle;
#define ROW erase_row_address
#define K93_ERASE_BUS erase_bus
#include "../scratch-erase/ports.h"
#undef K93_ERASE_BUS
#undef ROW

int k93_linux_erase(const struct nw_location *where)
{
    struct k93_scratch_restore transaction = { .phase = K93_RESTORE_ERASE_READY };
    struct status_cycle admission = {};

    if (!k93_linux_erase_location(where) || !linux_partition ||
        !context_ready || context_recovery || failed || controller_retained)
        return -EINVAL;
    erase_bus = where->bus;
    erase_row_address = where->row;
    fmi = windows[erase_bus];
    control_guard = 6 + 2 * erase_bus;
    ce_guard = control_guard + 1;
    expected_control = expected_ce = 0;
    ready = true;
    if (!control_owned() || readl(fmi + 0x40008) != 0x22020) {
        ready = false;
        return -EBUSY;
    }
    memset(&cycle, 0, sizeof(cycle));
    erase_trigger = erase_accepted = false;
    attempted = true;
    __module_get(THIS_MODULE);
    if (!status_baseline(&admission, &port, NULL) || (readl(fmi + 0x40044) & 0xb) ||
        !k93_linux_emit_erase(where, &transaction, &erase_ops, NULL) ||
        cycle.acknowledged != 2 || !erase_trigger || !erase_accepted ||
        expected_ce || !control_owned()) {
        failed = controller_retained = true;
        pr_err("k93-linux-nand: erase retained bank=%u block=%u row=%#x submitted=%u accepted=%u ack=%u wait=%02x final=%02x reg=%x/%x\n",
               where->bank, where->block, where->row, erase_trigger, erase_accepted,
               cycle.acknowledged, transaction.wait_status, transaction.operation_status,
               last_reg, last_value);
        return -EIO;
    }
    ready = attempted = false;
    module_put(THIS_MODULE);
    if (k93_scratch_erase_terminal(transaction.wait_status, transaction.operation_status)
           != K93_ERASE_NO_MEDIA_ERROR) {
        failed = true;
        return -EIO;
    }
    return 0;
}
