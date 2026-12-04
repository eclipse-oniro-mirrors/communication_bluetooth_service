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
#include "gatt/gatt_server_manager.h"
#include "hardware/bt_gatt_server.h"
#include "log.h"

#include <utility>
#include <vector>

using OHOS::bluetooth::GattServerManager;

namespace {

static bt_status_t BtifGattServerRegisterServer(const bluetooth::Uuid& uuid, bool eatt_support)
{
    return GattServerManager::GetInstance().Register(uuid, eatt_support);
}

static bt_status_t BtifGattServerUnregisterServer(int server_if)
{
    return GattServerManager::GetInstance().Unregister(server_if);
}

static bt_status_t BtifGattServerConnect(int server_if, const RawAddress& bd_addr, bool is_direct, int transport)
{
    return GattServerManager::GetInstance().Connect(server_if, bd_addr, is_direct, transport);
}

static bt_status_t BtifGattServerDisconnect(int server_if, const RawAddress& bd_addr, int conn_id)
{
    return GattServerManager::GetInstance().Disconnect(server_if, bd_addr, conn_id);
}

static bt_status_t BtifGattServerAddService(int server_if, std::vector<btgatt_db_element_t> service)
{
    return GattServerManager::GetInstance().AddService(server_if, std::move(service));
}

static bt_status_t BtifGattServerStopService(int server_if, int service_handle)
{
    return GattServerManager::GetInstance().StopService(server_if, service_handle);
}

static bt_status_t BtifGattServerDeleteService(int server_if, int service_handle)
{
    return GattServerManager::GetInstance().DeleteService(server_if, service_handle);
}

static bt_status_t BtifGattServerSendIndication(int server_if, int attribute_handle, int conn_id, int confirm,
    std::vector<uint8_t> value)
{
    return GattServerManager::GetInstance().SendIndication(server_if, attribute_handle, conn_id, confirm,
        std::move(value));
}

static bt_status_t BtifGattServerSendResponse(int conn_id, int trans_id, int status,
    const btgatt_response_t& response)
{
    return GattServerManager::GetInstance().SendResponse(conn_id, trans_id, status, response);
}

static bt_status_t BtifGattServerSetPreferredPhy(const RawAddress& bd_addr, uint8_t tx_phy, uint8_t rx_phy,
    uint16_t phy_options)
{
    return GattServerManager::GetInstance().SetPreferredPhy(bd_addr, tx_phy, rx_phy, phy_options);
}

static bt_status_t BtifGattServerReadPhy(const RawAddress& bd_addr,
    // Must match btgatt_server_interface_t::read_phy in
    // stack_interface/include/hardware/bt_gatt_server.h (std::function).
    std::function<void(uint8_t tx_phy, uint8_t rx_phy, uint8_t status)> callback)
{
    return GattServerManager::GetInstance().ReadPhy(bd_addr, callback);
}

} // namespace

/* Proactive GATT server setup, called by BtifGattInit (gatt_common.cpp). */
void BtifGattServerEnable()
{
    GattServerManager::GetInstance().Enable();
}

const btgatt_server_interface_t *BtifGetGattServerInterface()
{
    static const btgatt_server_interface_t table = {
        BtifGattServerRegisterServer,
        BtifGattServerUnregisterServer,
        BtifGattServerConnect,
        BtifGattServerDisconnect,
        BtifGattServerAddService,
        BtifGattServerStopService,
        BtifGattServerDeleteService,
        BtifGattServerSendIndication,
        BtifGattServerSendResponse,
        BtifGattServerSetPreferredPhy,
        BtifGattServerReadPhy,
    };
    return &table;
}
