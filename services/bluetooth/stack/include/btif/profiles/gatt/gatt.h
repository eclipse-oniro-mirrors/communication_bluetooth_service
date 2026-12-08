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

#ifndef BTIF_PROFILES_GATT_GATT_H
#define BTIF_PROFILES_GATT_GATT_H

#include <cstdint>
#include <functional>

#include "types/raw_address.h"

#include "hardware/bluetooth.h"
#include "hardware/bt_gatt.h"

#include "att.h"

const btgatt_client_interface_t *BtifGetGattClientInterface();
const btgatt_server_interface_t *BtifGetGattServerInterface();
const btgatt_callbacks_t *BtifGetGattCallbacks();

namespace bluetooth {
namespace btif {
namespace gatt {

// ATT exposes a single LE connection callback slot, so the GATT client and the
// GATT server register their handlers here and the hub forwards every event to
// the profile that owns the connection: outgoing (master) links belong to the
// profile that requested them, incoming (slave) links belong to the server.
enum class GattProfileRole {
    CLIENT,
    SERVER,
};

using GattLeConnectHandler =
    std::function<void(uint16_t connectHandle, uint8_t status, uint8_t role, const BtAddr &peer)>;
using GattLeDisconnectHandler = std::function<void(uint16_t connectHandle, uint8_t status, uint8_t reason)>;

void RegisterGattLeConnectionHandlers(
    GattProfileRole role, GattLeConnectHandler connected, GattLeDisconnectHandler disconnected);

// Must be called before issuing an outgoing connection so that the completion
// event is routed back to the profile that initiated it.
void NoteGattOutgoingLeConnection(GattProfileRole role, const BtAddr &peer);

// Drops the routed-to profile marker when the initiator aborts the connection
// attempt, so a later completion for the same address cannot be misattributed.
void CancelGattOutgoingLeConnection(GattProfileRole role, const BtAddr &peer);

} // namespace gatt
} // namespace btif
} // namespace bluetooth

#endif // BTIF_PROFILES_GATT_GATT_H
