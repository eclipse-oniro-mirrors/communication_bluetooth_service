/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef CORE_BLE_SCAN_FILTER_H
#define CORE_BLE_SCAN_FILTER_H

#include <cstdint>
#include <vector>

#include "hardware/ble_scanner.h"
#include "hardware/bt_common_types.h"
#include "types/raw_address.h"

namespace bluetooth {
namespace core {

/* Callback aliases mirroring BleScannerInterface's member types: the scanner
 * stubs delegate straight through, so the engine shares the signatures. */
using FilterParamSetupCallback = BleScannerInterface::FilterParamSetupCallback;
using FilterConfigCallback = BleScannerInterface::FilterConfigCallback;
using EnableCallback = BleScannerInterface::EnableCallback;
using Callback = BleScannerInterface::Callback;

/* Scan-filter dispatch (dual-path APCF / host soft filter); all state is held
 * in the .cpp. The vendor capability probe picks the path: controller
 * filtering (APCF, vendor HCI 0xFD57) when supported, host soft filter
 * otherwise. The APCF command encoding and the host matching rules live in
 * core_ble_scan_filter_internal.cpp. Restores the bt_by-era machine in the
 * core-scanner architecture; the reserved DISCOVERY all-match entry is
 * governed by the scanner's own DISCOVERY caller demand (the dm-era observer
 * died with the dm layer).
 *
 * Threading: all dispatch state is guarded by one internal mutex. The report
 * path (GAP thread) only takes short snapshots; the dispatch never takes the
 * scanner state mutex, so lock order is always scanner-mutex -> dispatch-mutex
 * or dispatch-mutex alone. */

/* action/filtIndex are validated as int before narrowing to the HCI uint8_t
 * fields so out-of-range inputs (-1, 258, ...) cannot wrap into index 2. */
void CoreApcfScanFilterParamSetup(uint8_t clientIf, int action, int filtIndex,
    const btgatt_filt_param_setup_t *filtParam, FilterParamSetupCallback callback);
void CoreApcfScanFilterAdd(int filterIndex, std::vector<ApcfCommand> filters, FilterConfigCallback callback);
void CoreApcfScanFilterClear(int filtIndex, FilterConfigCallback callback);
void CoreApcfScanFilterEnable(bool enable, EnableCallback callback);

/* Report-path gate: APCF path forwards everything (the controller
 * pre-filtered); soft path applies the host filter snapshot. */
bool CoreApcfPassScanFilter(const RawAddress &bda, uint8_t reportAddrType,
    const uint8_t *advData, size_t advLen, int8_t rssi);

bool CoreApcfIsPathSelected();

/* Discovery demand governance: the scanner calls this whenever the DISCOVERY
 * caller toggles (replacement for the dm-era demand observer). */
void CoreApcfOnDiscoveryDemandChanged(bool demandHeld);

/* Resolves the filter path (vendor caps probe); idempotent. The scanner
 * calls this from the filter entry points and on DISCOVERY demand changes. */
void CoreApcfEnsureVendorCallbackRegistered();

/* Batch scan entry points (vendor HCI 0xFD56 state machine). */
void CoreApcfBatchscanConfigStorage(int clientIf, int batchScanFullMax, int batchScanTruncMax,
    int batchScanNotifyThreshold, Callback callback);
void CoreApcfBatchscanEnable(int scanMode, int scanInterval, int scanWindow, int addrType,
    int discardRule, Callback callback);
void CoreApcfBatchscanDisable(Callback callback);
void CoreApcfBatchscanReadReports(int clientIf, int scanMode);

#ifdef BT_STACK_TEST
void CoreApcfResetForTest();
#endif

}  // namespace core
}  // namespace bluetooth

#endif /* CORE_BLE_SCAN_FILTER_ENGINE_H */
