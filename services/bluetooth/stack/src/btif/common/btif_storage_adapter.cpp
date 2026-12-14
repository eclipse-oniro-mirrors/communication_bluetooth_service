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

// btif_storage interface adapter: tracks the BLE address type of peer devices
// (recorded at LE scan/connect time) so the framework can query it. Restores
// the pre-restructure adapter/btif_storage_adapter.cpp; the btif_entry stubs
// of btif_get_address_type / btif_storage_get_remote_addr_type are removed in
// favour of these implementations.

#include "btif/profiles/gatt/gatt_common.h"

#include <map>
#include <mutex>

#include "btif/common/bt_log_addr.h"
#include "log.h"

namespace {

/* Peer BLE device address type registry, keyed by device address. Populated by
 * btif_storage_set_remote_addr_type() when an LE connection is established (the
 * GATT client/server connect paths; scan-time population is a future extension),
 * and queried by btif_get_address_type()/btif_storage_get_remote_addr_type().
 * Storing the controller-reported type at connect time lets a later GATT client
 * connect reuse the correct public/random type instead of guessing from the
 * address MSB bits. */
std::mutex g_addrTypeMutex;
std::map<RawAddress, tBLE_ADDR_TYPE> g_peerAddrTypes;

}  // namespace

extern "C" {
bool btif_get_address_type(const RawAddress& bda, tBLE_ADDR_TYPE* p_addr_type)
{
    if (p_addr_type == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_addrTypeMutex);
    auto it = g_peerAddrTypes.find(bda);
    if (it == g_peerAddrTypes.end()) {
        HILOGW("btif_get_address_type: address %{public}s not found", BtLogAnonAddr(bda.ToString()).c_str());
        return false;
    }
    *p_addr_type = it->second;
    return true;
}

bt_status_t btif_storage_get_remote_addr_type(const RawAddress* remote_bd_addr,
                                              tBLE_ADDR_TYPE* addr_type)
{
    if (remote_bd_addr == nullptr || addr_type == nullptr) {
        return BT_STATUS_FAIL;
    }
    std::lock_guard<std::mutex> lock(g_addrTypeMutex);
    auto it = g_peerAddrTypes.find(*remote_bd_addr);
    if (it == g_peerAddrTypes.end()) {
        HILOGW("btif_storage_get_remote_addr_type: address %{public}s not found",
            BtLogAnonAddr(remote_bd_addr->ToString()).c_str());
        return BT_STATUS_FAIL;
    }
    *addr_type = it->second;
    return BT_STATUS_SUCCESS;
}

void btif_storage_set_remote_addr_type(const RawAddress& bda, tBLE_ADDR_TYPE addr_type)
{
    std::lock_guard<std::mutex> lock(g_addrTypeMutex);
    g_peerAddrTypes[bda] = addr_type;
    HILOGI("btif_storage_set_remote_addr_type: %{public}s type=%{public}u",
        BtLogAnonAddr(bda.ToString()).c_str(), static_cast<unsigned>(addr_type));
}

void BtifStorageClearRemoteAddrType(void)
{
    std::lock_guard<std::mutex> lock(g_addrTypeMutex);
    g_peerAddrTypes.clear();
    HILOGI("BtifStorageClearRemoteAddrType: registry cleared");
}

void BtifStorageEraseRemoteAddrType(const RawAddress& bda)
{
    std::lock_guard<std::mutex> lock(g_addrTypeMutex);
    g_peerAddrTypes.erase(bda);
}

}  // extern "C"
