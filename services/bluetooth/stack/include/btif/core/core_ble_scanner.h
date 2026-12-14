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

#ifndef BTIF_CORE_CORE_BLE_SCANNER_H
#define BTIF_CORE_CORE_BLE_SCANNER_H

#include <cstdint>
#include <memory>

#include "hardware/ble_scanner.h"
#include "types/raw_address.h"

enum class BtifBleScanCaller : uint8_t {
    GATT = 1,
    DISCOVERY = 0x02,
    FRAMEWORK = 0x04,
};

BleScannerInterface *BtifGetBleScannerInstance();
void BtifSetBleScanCallerActive(BtifBleScanCaller caller, bool active);
/* Discovery scan parameters (max interval, low duty, duplicate filtering off
 * so scan responses survive for the ADV+SCAN_RSP merge). */
void BtifSetBleDiscoveryParam(uint16_t interval, uint16_t window);
void BtifBleScanRecover();

// GATT owns the callback registration; core scanner consumes the active
// provider without depending on the profiles/gatt header.
const btgatt_scanner_callbacks_t *BtifGetGattScannerCallbacks();
// Acquire a callback table lease before invoking a scanner callback. Cleanup
// waits for all leases to be released before returning.
const btgatt_scanner_callbacks_t *BtifAcquireGattScannerCallbacks();
void BtifReleaseGattScannerCallbacks();


class CoreBleScanner final {
public:
    struct State;

    CoreBleScanner();
    ~CoreBleScanner();
    static CoreBleScanner &GetInstance();
    State &GetState();

    BleScannerInterface *GetInterface();
    void SetCallerActive(BtifBleScanCaller caller, bool active);
    void Recover();

#ifdef BT_STACK_TEST
    /* Test hook: clear the extended-scan fallback lock. It is sticky across
     * sessions and recover by design, so tests reset it explicitly. */
    static void ResetExtOnlyForTest();
#endif

private:
    CoreBleScanner(const CoreBleScanner &) = delete;
    CoreBleScanner &operator=(const CoreBleScanner &) = delete;
    std::unique_ptr<State> state_;
};

#endif // BTIF_CORE_CORE_BLE_SCANNER_H
