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

#ifndef LOG_TAG
#define LOG_TAG "btif_gatt_client"
#endif

#include "btif/common/bt_log_addr.h"
#include "gatt_client_connection.h"

#include "att.h"
#include "btif/profiles/gatt/gatt_common.h"
#include "btif/profiles/gatt/gatt_internal.h"
#include "gatt_client_discovery.h"
#include "gatt_client_manager.h"
#include "log.h"

namespace OHOS {
namespace bluetooth {

GattClientConnection &GattClientConnection::GetInstance()
{
    static GattClientConnection instance;
    return instance;
}

void GattClientConnection::MapAndFireLeConnected(uint16_t connectHandle, uint8_t status,
                                                 uint8_t role, const BtAddr *addr)
{
    RawAddress bda(addr->addr);
    int clientIf = GattClientManager::GetInstance().MapLeConnection(connectHandle, bda);
    btif_storage_set_remote_addr_type(bda, static_cast<tBLE_ADDR_TYPE>(addr->type));
    (void)role;
    if (clientIf != 0) {
        HILOGI("[CONN_CB] LE conn=%{public}04x clientIf=%{public}d addr=%{public}s status=%{public}u -> open_cb",
            connectHandle, clientIf, BtLogAnonAddr(bda.ToString()).c_str(), status);
    } else {
        HILOGW("[CONN_CB] LE conn=%{public}04x addr=%{public}s status=%{public}u "
               "NO MATCHING clientIf (search by addr failed)",
            connectHandle, BtLogAnonAddr(bda.ToString()).c_str(), status);
    }
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.open_cb != nullptr && clientIf != 0) {
        int cbStatus = (status == LE_CONNECT_SUCCESS) ? 0 : status;
        callbacks.open_cb(connectHandle, cbStatus, clientIf, bda);
    } else if (status != 0) {
        GattClientManager::GetInstance().NotifyFrameworkConnectFailure(clientIf, bda, status);
    }
}

void GattClientConnection::AttLeConnected(uint16_t connectHandle, AttLeConnectCallback *data, void *)
{
    if (data == nullptr) {
        return;
    }
    HILOGI("GattClientAttLeConnected conn=%{public}04x status=%{public}u role=%{public}u",
           connectHandle, data->status, data->role);
    GetInstance().MapAndFireLeConnected(connectHandle, data->status, data->role, &data->addr);
}

void GattClientConnection::AttLeDisconnected(uint16_t connectHandle, AttLeDisconnectCallback *data, void *)
{
    if (data == nullptr) {
        return;
    }
    int clientIf = 0;
    RawAddress bda {};
    GattClientManager::GetInstance().UnmapConnection(connectHandle, clientIf, bda);
    GattClientManager::GetInstance().DropAllPending(connectHandle);
    GattClientManager::GetInstance().ClearSecurityRetry(connectHandle);
    GattClientDiscovery::GetInstance().ClearDiscoveryState(connectHandle);
    GattClientDiscovery::GetInstance().ClearDiscoveryContext(connectHandle);
    GattClientManager::GetInstance().ClearLongReads(connectHandle);
    if (!bda.IsEmpty()) {
        GattClientManager::GetInstance().ClearPendingReadPhy(bda);
    }
    HILOGI("[DISCONN_CB] LE conn=%{public}04x reason=%{public}u clientIf=%{public}d addr=%{public}s -> close_cb",
           connectHandle, data->reason, clientIf, BtLogAnonAddr(bda.ToString()).c_str());
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.close_cb != nullptr && clientIf != 0) {
        int cbStatus = (data->status == LE_DISCONNECT_SUCCESS) ? 0 : data->status;
        callbacks.close_cb(connectHandle, cbStatus, clientIf, bda, data->reason);
    }
}

void GattClientConnection::AttBredrConnected(uint16_t connectHandle, AttBredrConnectCallback *data, void *)
{
    if (data == nullptr) {
        return;
    }
    RawAddress bda(data->addr.addr);
    int clientIf = GattClientManager::GetInstance().MapBredrConnection(connectHandle, bda, data->mtu);
    HILOGI("[CONN_CB] BR/EDR conn=%{public}04x status=%{public}u mtu=%{public}u "
           "clientIf=%{public}d addr=%{public}s -> open_cb",
           connectHandle, data->status, data->mtu, clientIf, BtLogAnonAddr(bda.ToString()).c_str());
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.open_cb != nullptr && clientIf != 0) {
        int cbStatus = (data->status == BREDR_CONNECT_SUCCESS) ? 0 : data->status;
        callbacks.open_cb(connectHandle, cbStatus, clientIf, bda);
    } else if (data->status != 0) {
        GattClientManager::GetInstance().NotifyFrameworkConnectFailure(clientIf, bda, data->status);
    }
}

void GattClientConnection::AttBredrDisconnected(uint16_t connectHandle, AttBredrDisconnectCallback *data, void *)
{
    if (data == nullptr) {
        return;
    }
    int clientIf = 0;
    RawAddress bda {};
    GattClientManager::GetInstance().UnmapConnection(connectHandle, clientIf, bda);
    GattClientManager::GetInstance().DropAllPending(connectHandle);
    GattClientManager::GetInstance().ClearSecurityRetry(connectHandle);
    GattClientDiscovery::GetInstance().ClearDiscoveryState(connectHandle);
    GattClientDiscovery::GetInstance().ClearDiscoveryContext(connectHandle);
    GattClientManager::GetInstance().ClearLongReads(connectHandle);
    if (!bda.IsEmpty()) {
        GattClientManager::GetInstance().ClearPendingReadPhy(bda);
    }
    HILOGI("[DISCONN_CB] BR/EDR conn=%{public}04x reason=%{public}u clientIf=%{public}d addr=%{public}s -> close_cb",
           connectHandle, data->reason, clientIf, BtLogAnonAddr(bda.ToString()).c_str());
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.close_cb != nullptr && clientIf != 0) {
        callbacks.close_cb(connectHandle, 0, clientIf, bda, data->reason);
    }
}

void GattClientConnection::GapLeConnCallback(uint8_t status, const BtAddr *addr,
                                             uint16_t interval, uint16_t latency,
                                             uint16_t timeout, void *context)
{
    (void)context;
    if (addr == nullptr) {
        return;
    }
    HILOGI("GattClientGapLeConnCallback status=%{public}u interval=%{public}u latency=%{public}u timeout=%{public}u",
           status, interval, latency, timeout);
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.conn_updated_cb != nullptr) {
        /* connId unknown here: we look up the handle by address. Resolve under
         * the lock, then invoke the callback with the lock released. */
        RawAddress bda(addr->addr);
        uint16_t connId = GattClientManager::GetInstance().FindConnectionHandleByAddr(bda);
        if (connId != 0) {
            callbacks.conn_updated_cb(connId, interval, latency, timeout, status);
        }
    }
}

void GattClientConnection::GapLePhyUpdateCallback(uint8_t status, const BtAddr *addr,
                                                  uint8_t txPhy, uint8_t rxPhy, void *context)
{
    (void)context;
    if (addr == nullptr) {
        return;
    }
    HILOGI("GattClientGapLePhyUpdateCallback status=%{public}u tx=%{public}u rx=%{public}u", status, txPhy, rxPhy);
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.phy_updated_cb != nullptr) {
        RawAddress bda(addr->addr);
        uint16_t connId = GattClientManager::GetInstance().FindConnectionHandleByAddr(bda);
        /* Drop events whose address maps to no live connection: reporting
         * connId=0 to the framework would be a phantom PHY update. */
        if (connId == 0) {
            return;
        }
        callbacks.phy_updated_cb(connId, txPhy, rxPhy, status);
    }
}

void GattClientConnection::BtmReadRssiCallback(uint8_t status, const BtAddr *addr,
                                               int8_t rssi, void *context)
{
    (void)context;
    if (addr == nullptr) {
        return;
    }
    RawAddress bda(addr->addr);
    int clientIf = GattClientManager::GetInstance().FindClientIfByAddr(bda, BT_TRANSPORT_LE);
    HILOGI("GattClientBtmReadRssiCallback status=%{public}u rssi=%{public}d clientIf=%{public}d",
           status, rssi, clientIf);
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.read_remote_rssi_cb != nullptr && clientIf != 0) {
        callbacks.read_remote_rssi_cb(clientIf, bda, rssi, status);
    }
}

}  // namespace bluetooth
}  // namespace OHOS
