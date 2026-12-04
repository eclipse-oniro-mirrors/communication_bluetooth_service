/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef CORE_BLE_SCANNER_CIF_H
#define CORE_BLE_SCANNER_CIF_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bounded scan inhibit for connect preparation (the dm-era
 * bt_dm_le_scan_inhibit restored in the core scanner, 7885): pauses the BLE
 * scan for durationMs so a dedicated create-connection posts without a
 * scan-enable collision; the scan re-evaluates and resumes itself when the
 * inhibit expires. C-safe entry for the lower (stack) layers. */
void BtifInhibitBleScan(uint32_t durationMs);

#ifdef __cplusplus
}
#endif

#endif // CORE_BLE_SCANNER_CIF_H
