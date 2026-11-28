// SPDX-License-Identifier: GPL-2.0-only
/* Separate module so the System reader contains no NAND program operation. */
#define K93_LINUX_NAND
#include "adapter.c"
#include "linux_erase_io.inc"
