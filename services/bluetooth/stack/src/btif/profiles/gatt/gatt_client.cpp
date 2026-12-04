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

#include "btif/profiles/gatt/gatt_internal.h"
#include "gatt/gatt_client_discovery.h"
#include "gatt/gatt_client_manager.h"
#include "hardware/bt_gatt_client.h"
#include "log.h"

#include <utility>
#include <vector>

using OHOS::bluetooth::GattClientDiscovery;
using OHOS::bluetooth::GattClientManager;

namespace {

static bt_status_t BtifGattClientRegisterClient(const bluetooth::Uuid& uuid, bool eatt_support)
{
    return GattClientManager::GetInstance().Register(uuid, eatt_support);
}

static bt_status_t BtifGattClientUnregisterClient(int client_if)
{
    return GattClientManager::GetInstance().Unregister(client_if);
}

static bt_status_t BtifGattClientConnect(int client_if, const RawAddress& bd_addr, bool is_direct, int transport,
    bool opportunistic, int initiating_phys)
{
    return GattClientManager::GetInstance().Connect(
        client_if, bd_addr, is_direct, transport, opportunistic, initiating_phys);
}

static bt_status_t BtifGattClientDisconnect(int client_if, const RawAddress& bd_addr, int conn_id)
{
    return GattClientManager::GetInstance().Disconnect(client_if, bd_addr, conn_id);
}

static bt_status_t BtifGattClientRefresh(int client_if, const RawAddress& bd_addr)
{
    (void)client_if;
    (void)bd_addr;
    return BT_STATUS_UNSUPPORTED;
}

static bt_status_t BtifGattClientSearchService(int conn_id, const bluetooth::Uuid* filter_uuid)
{
    return GattClientDiscovery::GetInstance().SearchService(conn_id, filter_uuid);
}

static void BtifGattClientBtifGattcDiscoverServiceByUuid(int connId, const bluetooth::Uuid& uuid)
{
    (void)connId;
    (void)uuid;
}

static bt_status_t BtifGattClientReadCharacteristic(int conn_id, uint16_t handle, int auth_req)
{
    return GattClientManager::GetInstance().ReadCharacteristic(conn_id, handle, auth_req);
}

static bt_status_t BtifGattClientReadUsingCharacteristicUuid(int conn_id, const bluetooth::Uuid& uuid,
    uint16_t s_handle, uint16_t e_handle, int auth_req)
{
    return GattClientManager::GetInstance().ReadUsingCharUuid(conn_id, uuid, s_handle, e_handle, auth_req);
}

static bt_status_t BtifGattClientWriteCharacteristic(int conn_id, uint16_t handle, int write_type, int auth_req,
    std::vector<uint8_t> value)
{
    return GattClientManager::GetInstance().WriteCharacteristic(conn_id, handle, write_type, auth_req,
        std::move(value));
}

static bt_status_t BtifGattClientReadDescriptor(int conn_id, uint16_t handle, int auth_req)
{
    return GattClientManager::GetInstance().ReadDescriptor(conn_id, handle, auth_req);
}

static bt_status_t BtifGattClientWriteDescriptor(int conn_id, uint16_t handle, int auth_req,
    std::vector<uint8_t> value)
{
    return GattClientManager::GetInstance().WriteDescriptor(conn_id, handle, auth_req, std::move(value));
}

static bt_status_t BtifGattClientExecuteWrite(int conn_id, int execute)
{
    return GattClientManager::GetInstance().ExecuteWrite(conn_id, execute);
}

static bt_status_t BtifGattClientRegisterForNotification(int client_if, const RawAddress& bd_addr, uint16_t handle)
{
    return GattClientManager::GetInstance().RegisterForNotification(client_if, bd_addr, handle);
}

static bt_status_t BtifGattClientDeregisterForNotification(int client_if, const RawAddress& bd_addr, uint16_t handle)
{
    return GattClientManager::GetInstance().DeregisterForNotification(client_if, bd_addr, handle);
}

static bt_status_t BtifGattClientReadRemoteRssi(int client_if, const RawAddress& bd_addr)
{
    return GattClientManager::GetInstance().ReadRemoteRssi(client_if, bd_addr);
}

static int BtifGattClientGetDeviceType(const RawAddress& bd_addr)
{
    (void)bd_addr;
    return 0;
}

static bt_status_t BtifGattClientConfigureMtu(int conn_id, int mtu)
{
    return GattClientManager::GetInstance().ConfigureMtu(conn_id, mtu);
}

static bt_status_t BtifGattClientConnParameterUpdate(const RawAddress& bd_addr, int min_interval, int max_interval,
    int latency, int timeout, uint16_t min_ce_len, uint16_t max_ce_len)
{
    return GattClientManager::GetInstance().ConnParameterUpdate(
        bd_addr, min_interval, max_interval, latency, timeout, min_ce_len, max_ce_len);
}

static bt_status_t BtifGattClientSetPreferredPhy(const RawAddress& bd_addr, uint8_t tx_phy, uint8_t rx_phy,
    uint16_t phy_options)
{
    return GattClientManager::GetInstance().SetPreferredPhy(bd_addr, tx_phy, rx_phy, phy_options);
}

static bt_status_t BtifGattClientReadPhy(const RawAddress& bd_addr,
    // Must match btgatt_client_interface_t::read_phy in
    // stack_interface/include/hardware/bt_gatt_client.h (std::function),
    // same type as the GattReadPhyCallback used internally.
    std::function<void(uint8_t tx_phy, uint8_t rx_phy, uint8_t status)> callback)
{
    return GattClientManager::GetInstance().ReadPhy(bd_addr, callback);
}

static bt_status_t BtifGattClientTestCommand(int command, const btgatt_test_params_t& params)
{
    (void)command;
    (void)params;
    return BT_STATUS_UNSUPPORTED;
}

static bt_status_t BtifGattClientGetGattDb(int conn_id)
{
    return GattClientDiscovery::GetInstance().GetGattDb(conn_id);
}

static bt_status_t BtifGattClientRegisterConnStateCb()
{
    return BT_STATUS_SUCCESS;
}

static bt_status_t BtifGattClientDeregisterConnStateCb()
{
    return BT_STATUS_SUCCESS;
}

} // namespace

/* Idempotent setup hook called by BtifGattInit (gatt_common.cpp) before the
 * framework issues the first GattClientRegister. Registers ATT/GAP/BTM callbacks. */
void BtifGattClientEnable()
{
    GattClientManager::GetInstance().RegisterAttClientCallbacks();
    GattClientManager::GetInstance().RegisterGapConnCallback();
    GattClientManager::GetInstance().RegisterBtmAclCallbacks();
    HILOGI("BtifGattClientEnable: ready");
}

const btgatt_client_interface_t *BtifGetGattClientInterface()
{
    static const btgatt_client_interface_t table = {
        BtifGattClientRegisterClient,
        BtifGattClientUnregisterClient,
        BtifGattClientConnect,
        BtifGattClientDisconnect,
        BtifGattClientRefresh,
        BtifGattClientSearchService,
        BtifGattClientBtifGattcDiscoverServiceByUuid,
        BtifGattClientReadCharacteristic,
        BtifGattClientReadUsingCharacteristicUuid,
        BtifGattClientWriteCharacteristic,
        BtifGattClientReadDescriptor,
        BtifGattClientWriteDescriptor,
        BtifGattClientExecuteWrite,
        BtifGattClientRegisterForNotification,
        BtifGattClientDeregisterForNotification,
        BtifGattClientReadRemoteRssi,
        BtifGattClientGetDeviceType,
        BtifGattClientConfigureMtu,
        BtifGattClientConnParameterUpdate,
        BtifGattClientSetPreferredPhy,
        BtifGattClientReadPhy,
        BtifGattClientTestCommand,
        BtifGattClientGetGattDb,
        BtifGattClientRegisterConnStateCb,
        BtifGattClientDeregisterConnStateCb,
    };
    return &table;
}
