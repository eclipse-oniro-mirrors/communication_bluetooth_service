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

#ifndef BTIF_CORE_CORE_BLE_DISCOVERY_H
#define BTIF_CORE_CORE_BLE_DISCOVERY_H

#include <cstdint>

#include "btstack.h"
#include "types/raw_address.h"

// Stack-side BLE device discovery channel, independent of the BR inquiry
// path owned by CoreDiscoveryManager. The session lifecycle is held by the
// caller (interim: CoreDiscoveryManager orchestration; final: the bluetooth
// repo's dedicated BLE discovery entry).
class CoreBleDiscovery final {
public:
    // Idempotent. Start() arms the DISCOVERY scan caller (low-duty parameters,
    // duplicate filtering off so scan responses survive); Cancel() disarms it.
    static void Start();
    static void Cancel();
    static bool IsActive();

    // Sole entry for advertising reports, invoked by core_ble_scanner right
    // after DispatchToGattScanner. advType is the legacy report type and gates
    // the ADV+SCAN_RSP merge eligibility (ADV_IND / ADV_SCAN_IND / SCAN_RSP).
    static void HandleScanReport(
        uint8_t advType, const BtAddr *address, int8_t rssi, const uint8_t *advData, uint16_t advLen);

    // Publish HOGP/HID UUIDs for a newly bonded LE HID peer.
    static bool PublishBondedHidUuids(const RawAddress &address);

private:
    CoreBleDiscovery() = delete;
    ~CoreBleDiscovery() = delete;
};

#endif // BTIF_CORE_CORE_BLE_DISCOVERY_H
