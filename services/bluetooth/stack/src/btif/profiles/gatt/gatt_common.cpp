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

#include "btif/profiles/gatt/gatt.h"

#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <utility>

#include "att.h"
#include "btif/core/core_ble_scanner.h"
#include "btif/profiles/ble/ble.h"
#include "btif/profiles/profile_interfaces.h"
#include "log.h"

namespace {

const btgatt_callbacks_t *&GattCallbacks()
{
    static const btgatt_callbacks_t *callbacks = nullptr;
    return callbacks;
}

bt_status_t BtifGattInit(const btgatt_callbacks_t *callbacks)
{
    GattCallbacks() = callbacks;
    return BT_STATUS_SUCCESS;
}

void BtifGattCleanup()
{
    GattCallbacks() = nullptr;
}

constexpr uint8_t kLeRoleMaster = 0x00;

struct GattConnectionHub {
    std::mutex mutex;
    bluetooth::btif::gatt::GattLeConnectHandler clientConnected;
    bluetooth::btif::gatt::GattLeDisconnectHandler clientDisconnected;
    bluetooth::btif::gatt::GattLeConnectHandler serverConnected;
    bluetooth::btif::gatt::GattLeDisconnectHandler serverDisconnected;
    std::deque<std::pair<bluetooth::btif::gatt::GattProfileRole, BtAddr>> outgoing;
    std::map<uint16_t, bluetooth::btif::gatt::GattProfileRole> handleRoles;
    bool attRegistered = false;
};

GattConnectionHub &Hub()
{
    static GattConnectionHub hub;
    return hub;
}

using bluetooth::btif::gatt::GattProfileRole;

bool SameAddress(const BtAddr &left, const BtAddr &right)
{
    return memcmp(left.addr, right.addr, sizeof(left.addr)) == 0;
}

bool TakePendingOutgoingLocked(GattConnectionHub &hub, const BtAddr &peer, GattProfileRole &role)
{
    for (auto entry = hub.outgoing.begin(); entry != hub.outgoing.end(); ++entry) {
        if (SameAddress(entry->second, peer)) {
            role = entry->first;
            hub.outgoing.erase(entry);
            return true;
        }
    }
    return false;
}

const bluetooth::btif::gatt::GattLeConnectHandler &ConnectHandlerLocked(GattConnectionHub &hub, GattProfileRole role)
{
    return (role == GattProfileRole::CLIENT) ? hub.clientConnected : hub.serverConnected;
}

const bluetooth::btif::gatt::GattLeDisconnectHandler &DisconnectHandlerLocked(
    GattConnectionHub &hub, GattProfileRole role)
{
    return (role == GattProfileRole::CLIENT) ? hub.clientDisconnected : hub.serverDisconnected;
}

void OnLeConnected(uint16_t connectHandle, AttLeConnectCallback *data, void *context)
{
    (void)context;
    if (data == nullptr) {
        return;
    }

    bluetooth::btif::gatt::GattLeConnectHandler handler;
    {
        auto &hub = Hub();
        std::lock_guard<std::mutex> lock(hub.mutex);
        GattProfileRole role = GattProfileRole::SERVER;
        if (data->status == LE_CONNECT_SUCCESS) {
            if (data->role == kLeRoleMaster) {
                if (!TakePendingOutgoingLocked(hub, data->addr, role)) {
                    role = GattProfileRole::CLIENT;
                }
            } else {
                role = GattProfileRole::SERVER;
            }
            hub.handleRoles[connectHandle] = role;
        } else if (!TakePendingOutgoingLocked(hub, data->addr, role)) {
            // Nobody was waiting for this link, so there is no profile to fail.
            return;
        }
        handler = ConnectHandlerLocked(hub, role);
    }
    if (!handler) {
        return;
    }
    handler(connectHandle, data->status, data->role, data->addr);
}

void OnLeDisconnected(uint16_t connectHandle, AttLeDisconnectCallback *data, void *context)
{
    (void)context;
    if (data == nullptr) {
        return;
    }

    bluetooth::btif::gatt::GattLeDisconnectHandler handler;
    {
        auto &hub = Hub();
        std::lock_guard<std::mutex> lock(hub.mutex);
        auto role = hub.handleRoles.find(connectHandle);
        if (role == hub.handleRoles.end()) {
            return;
        }
        GattProfileRole profile = role->second;
        hub.handleRoles.erase(role);
        handler = DisconnectHandlerLocked(hub, profile);
    }
    if (!handler) {
        return;
    }
    handler(connectHandle, data->status, data->reason);
}

} // namespace

namespace bluetooth {
namespace btif {
namespace gatt {

void RegisterGattLeConnectionHandlers(
    GattProfileRole role, GattLeConnectHandler connected, GattLeDisconnectHandler disconnected)
{
    auto &hub = Hub();
    bool registerAtt = false;
    {
        std::lock_guard<std::mutex> lock(hub.mutex);
        if (role == GattProfileRole::CLIENT) {
            hub.clientConnected = std::move(connected);
            hub.clientDisconnected = std::move(disconnected);
        } else {
            hub.serverConnected = std::move(connected);
            hub.serverDisconnected = std::move(disconnected);
        }
        if (!hub.attRegistered) {
            hub.attRegistered = true;
            registerAtt = true;
        }
    }
    if (!registerAtt) {
        return;
    }

    AttConnectCallback callbacks = {};
    callbacks.attLEConnectCompleted = &OnLeConnected;
    callbacks.attLEDisconnectCompleted = &OnLeDisconnected;
    ATT_ConnectRegister(callbacks, nullptr);
}

void NoteGattOutgoingLeConnection(GattProfileRole role, const BtAddr &peer)
{
    auto &hub = Hub();
    std::lock_guard<std::mutex> lock(hub.mutex);
    hub.outgoing.emplace_back(role, peer);
}

void CancelGattOutgoingLeConnection(GattProfileRole role, const BtAddr &peer)
{
    auto &hub = Hub();
    std::lock_guard<std::mutex> lock(hub.mutex);
    for (auto entry = hub.outgoing.begin(); entry != hub.outgoing.end(); ++entry) {
        if (entry->first == role && SameAddress(entry->second, peer)) {
            hub.outgoing.erase(entry);
            return;
        }
    }
}

} // namespace gatt
} // namespace btif
} // namespace bluetooth

const btgatt_callbacks_t *BtifGetGattCallbacks()
{
    return GattCallbacks();
}

const btgatt_scanner_callbacks_t *BtifGetGattScannerCallbacks()
{
    if (GattCallbacks() == nullptr) {
        return nullptr;
    }
    return GattCallbacks()->scanner;
}

const void *ProfileInterfaces::GetGatt()
{
    static const btgatt_interface_t table = {
        sizeof(btgatt_interface_t),
        BtifGattInit,
        BtifGattCleanup,
        BtifGetGattClientInterface(),
        BtifGetGattServerInterface(),
        BtifGetBleScannerInstance(),
        BtifGetBleAdvertiserInstance(),
    };
    return &table;
}
