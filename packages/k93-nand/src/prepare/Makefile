# SPDX-License-Identifier: GPL-2.0-only
# One-shot steps that take the flash controller over from the state iBoot
# leaves it in. k93-prepare loads them in order and checks each result.
obj-m := k93_fmi_stop.o k93_cdma_abort5.o k93_cdma_abort_rest.o
obj-m += k93_iop_clock_off.o k93_cdma_pause5.o k93_cdma_pause_rest.o
