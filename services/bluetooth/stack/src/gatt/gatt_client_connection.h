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

#ifndef BTSTACK_GATT_CLIENT_CONNECTION_H
#define BTSTACK_GATT_CLIENT_CONNECTION_H

#include <cstdint>

#include "att.h"

namespace OHOS {
namespace bluetooth {

class GattClientConnection {
public:
    static GattClientConnection &GetInstance();

    static void AttLeConnected(uint16_t connectHandle, AttLeConnectCallback *data, void *context);
    static void AttLeDisconnected(uint16_t connectHandle, AttLeDisconnectCallback *data, void *context);
    static void AttBredrConnected(uint16_t connectHandle, AttBredrConnectCallback *data, void *context);
    static void AttBredrDisconnected(uint16_t connectHandle, AttBredrDisconnectCallback *data, void *context);
    static void GapLeConnCallback(uint8_t status, const BtAddr *addr, uint16_t interval,
                                  uint16_t latency, uint16_t timeout, void *context);
    static void GapLePhyUpdateCallback(uint8_t status, const BtAddr *addr,
                                       uint8_t txPhy, uint8_t rxPhy, void *context);
    static void BtmReadRssiCallback(uint8_t status, const BtAddr *addr, int8_t rssi, void *context);

private:
    GattClientConnection() = default;
    GattClientConnection(const GattClientConnection &) = delete;
    GattClientConnection &operator=(const GattClientConnection &) = delete;

    void MapAndFireLeConnected(uint16_t connectHandle, uint8_t status, uint8_t role, const BtAddr *addr);
};

}  // namespace bluetooth
}  // namespace OHOS

#endif  // BTSTACK_GATT_CLIENT_CONNECTION_H
