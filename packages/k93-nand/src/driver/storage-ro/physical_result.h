/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_STORAGE_PHYSICAL_RESULT_H
#define K93_STORAGE_PHYSICAL_RESULT_H
#include "../k93_pio.h"
enum k93_storage_physical_result {
 K93_STORAGE_READ_ERROR=-1,
 K93_STORAGE_READ_DATA=0,
 K93_STORAGE_READ_ERASED=1,
 K93_STORAGE_READ_RETIRED=2
};
/* Classification only: never releases module/controller ownership.
 * idle_verified must include the final ownership guard and zero host control
 * and CE. special_status_supported is a backend capability, not inferred from status.
 * DATA still requires upper-layer metadata/content validation. */
int k93_storage_classify_physical(const struct k93_pio *,const uint8_t *,size_t,
 int idle_verified,int special_status_supported);
#endif
