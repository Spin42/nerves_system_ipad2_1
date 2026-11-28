/* SPDX-License-Identifier: GPL-2.0-only */
/* Register admission and fresh IRQ handshake shared with the bounded FS erase.
 * ROW is supplied only by the including module's approved block selector.
 * The scratch and reserved-volume paths always use bus zero. */
#ifndef K93_ERASE_BUS
#define K93_ERASE_BUS 0
#endif
static int control_owned(void)
{
    return ready && fmi == windows[K93_ERASE_BUS] && control_guard == 6 + 2 * K93_ERASE_BUS &&
        ce_guard == control_guard + 1 &&
        !expected_control && !failed && ownership(NULL, &state);
}

static int erase_guard(void *p, const struct k93_scratch_restore *s)
{
    return attempted && control_owned();
}

static int status_read(void *p, u32 reg, u32 *value)
{
    if (!control_owned() || (reg != 0xc && reg != 0x40044))
        return 0;
    *value = readl(fmi + reg);
    return 1;
}

static int status_write(void *p, u32 reg, u32 val)
{
    if (!control_owned())
        return 0;
    if (!((reg == 0x40010 && val == 0) || (reg == 0x40040 && val == 0) || (reg == 0x10 && val == 0) ||
          (reg == 0x40044 && val == 0x31ffff) || (reg == 0xc && (val == 0xf || val == 0x100 || val == 0x10f))))
        return 0;
    writel(val, fmi + reg);
    return 1;
}

static const struct status_port port = { status_read, status_write, now };

static int erase_read(void *p, u32 reg, u32 *value)
{
    if (reg != 0x40008 && reg != 0x40044 && reg != 0x40048)
        return 0;
    last_reg = reg;
    last_value = *value = readl(fmi + reg);
    return 1;
}

static int erase_write(void *p, u32 reg, u32 val)
{
    if (recovery_attempted && (reg == 0x40018 || reg == 0x40020 ||
            (reg == 0x40014 && val == 0xd76a) || (reg == 0x40010 && val == 0xb)))
        return 0;
    switch (reg) {
    case 0x4000c: if (val > 1) return 0; break;
    case 0x40014: if (val != 0xd76a && val != 0x79 && val != 0x7d77 && val != 0x77) return 0; break;
    case 0x40018: if (val != ROW) return 0; break;
    case 0x40020: if (val != 2) return 0; break;
    case 0x40010:
        if (val != 0 && val != 0xb && val != 1 && val != 3 && val != 0x50) return 0;
        if ((val == 0xb || val == 1 || val == 3) && (readl(fmi + 0x40044) & val)) return 0;
        if (val == 0x50 && !status_arm(&cycle, &port, NULL)) return 0;
        break;
    case 0x40044: if (val != 1 && val != 3 && val != 0xb && val != 0x31ffff) return 0; break;
    case 0x40040: if (val != 0 && val != 0x20) return 0; break;
    case 0x10:
        if (val != 0 && val != 0x100) return 0;
        if (val == 0x100 && !status_baseline(&cycle, &port, NULL)) return 0;
        break;
    case 0xc: if (val != 0xf) return 0; break;
    case 0x40008: if (val != 0x22020) return 0; break;
    case 0x4004c: if (val != 0x4040) return 0; break;
    case 0x40024: if (val != 0) return 0; break;
    default: return 0;
    }
    last_reg = reg;
    last_value = val;
    if (reg == 0x40010 && val == 0xb)
        erase_trigger = true;
    writel(val, fmi + reg);
    if (reg == 0x40044 && val == 0xb)
        erase_accepted = true;
    /* Stop status matching before acknowledging the aggregate. While 0x50
     * is armed the same source can immediately reassert the status latch. */
    if (reg == 0x40010 && val == 0 && !status_ack(&cycle, &port, NULL))
        return 0;
    if (reg == 0x4000c)
        expected_ce = val;
    return 1;
}

static int wait_irq(void *p, u64 limit)
{
    return status_wait(&cycle, &port, NULL, limit);
}
static const struct k93_erase_ops erase_ops = { now, erase_guard, erase_read, erase_write, wait_irq };

