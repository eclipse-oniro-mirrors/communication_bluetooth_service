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
#define LOG_TAG "gatt_server_manager"
#endif

#include "btif/common/bt_log_addr.h"
#include "gatt_server_read_phy.h"

#include <algorithm>
#include <utility>

#include "btif/profiles/gatt/gatt_internal.h"
#include "gatt_server_manager.h"
#include "log.h"

namespace OHOS {
namespace bluetooth {

namespace {

/* Cancel and delete a pending alarm, then release the address key it owned. */
void CancelDeleteAlarmAndAddr(Alarm *alarm, RawAddress *bdaPtr)
{
    if (alarm != nullptr) {
        AlarmCancel(alarm);
        AlarmDelete(alarm);
    }
    delete bdaPtr;
}

}  // namespace

/* Tear down the caller's own pending entry after a synchronous command
 * failure: match and remove only the caller's entry by bdaPtr (a concurrent
 * waiter for the same address stays queued), and release alarm/address only
 * when the entry was actually removed - a timeout that already won removed
 * and released it (see OnServerReadPhyTimeout), freeing again corrupts.
 * Returns false only in that timeout-won case, where the timeout callback
 * has already reported the failure, so the caller must not report it again. */
bool GattServerManager::TeardownOwnPendingServerReadPhy(
    const RawAddress &bdAddr, Alarm *alarm, RawAddress *bdaPtr)
{
    bool removed = false;
    {
        std::lock_guard<std::mutex> lock(pendingServerReadPhyMutex_);
        auto it = pendingServerReadPhy_.find(bdAddr);
        if (it == pendingServerReadPhy_.end()) {
            return false; // timeout won and took the last entry: nothing of ours
        }
        auto &queue = it->second;
        auto entry = std::find_if(queue.begin(), queue.end(),
            [bdaPtr](const PendingServerReadPhy &item) { return item.bdaPtr == bdaPtr; });
        if (entry == queue.end()) {
            return false; // timeout won: our entry is gone, resources already freed
        }
        queue.erase(entry);
        if (queue.empty()) {
            pendingServerReadPhy_.erase(it);
        }
        removed = true;
    }
    if (removed) {
        CancelDeleteAlarmAndAddr(alarm, bdaPtr);
    }
    return true;
}

bool GattServerManager::RegisterPendingServerReadPhy(const RawAddress &bdAddr,
    GattReadPhyCallback cb, Alarm *alarm, RawAddress *bdaPtr, bool *firstForAddr)
{
    bool armFailed = false;
    {
        std::lock_guard<std::mutex> lock(pendingServerReadPhyMutex_);
        auto &queue = pendingServerReadPhy_[bdAddr];
        if (firstForAddr != nullptr) {
            *firstForAddr = queue.empty();
        }
        PendingServerReadPhy entry;
        entry.cb = cb;
        entry.alarm = alarm;
        entry.bdaPtr = bdaPtr;
        queue.push_back(std::move(entry));
        if (AlarmSet(alarm, serverReadPhyTimeoutMs, OnServerReadPhyTimeout, bdaPtr) != 0) {
            HILOGE("[SRV_READ_PHY] AlarmSet failed, framework will report failure");
            queue.pop_back();
            if (queue.empty()) {
                pendingServerReadPhy_.erase(bdAddr);
            }
            armFailed = true;
        }
    }
    if (armFailed) {
        /* AlarmDelete must not run under the mutex (see OnServerReadPhyTimeout). */
        AlarmDelete(alarm);
        delete bdaPtr;
        return false;
    }
    return true;
}

void GattServerManager::GapLeReadPhyResultCallback(uint8_t status, const BtAddr *addr,
    uint8_t txPhy, uint8_t rxPhy, void *context)
{
    (void)context;
    if (addr == nullptr) {
        return;
    }
    RawAddress bda(addr->addr);
    GattServerManager &self = GetInstance();
    std::vector<PendingServerReadPhy> done;
    {
        std::lock_guard<std::mutex> lock(self.pendingServerReadPhyMutex_);
        auto it = self.pendingServerReadPhy_.find(bda);
        if (it != self.pendingServerReadPhy_.end()) {
            done = std::move(it->second);
            self.pendingServerReadPhy_.erase(it);
        }
    }
    if (done.empty()) {
        HILOGW("[SRV_READ_PHY] GAP result for %{public}s but no entry (timeout won?)",
            bda.ToString().c_str());
        return;
    }
    HILOGI("[SRV_READ_PHY] GAP result addr=%{public}s status=%{public}u tx=%{public}u rx=%{public}u "
           "entries=%{public}zu",
        BtLogAnonAddr(bda.ToString()).c_str(), status, txPhy, rxPhy, done.size());
    /* HCI command completes arrive in issue order, so the one completion fans
     * out to every entry queued under this address. */
    for (auto &entry : done) {
        CancelDeleteAlarmAndAddr(entry.alarm, entry.bdaPtr);
        if (entry.cb) {
            entry.cb(txPhy, rxPhy, status);
        }
    }
}

void GattServerManager::OnServerReadPhyTimeout(void *data)
{
    if (data == nullptr) {
        return;
    }
    GattReadPhyCallback cb;
    RawAddress bda;
    GattServerManager &self = GetInstance();
    Alarm *alarm = nullptr;
    RawAddress *owned = nullptr;
    bool fired = false;
    {
        std::lock_guard<std::mutex> lock(self.pendingServerReadPhyMutex_);
        for (auto it = self.pendingServerReadPhy_.begin(); it != self.pendingServerReadPhy_.end(); ++it) {
            auto &queue = it->second;
            auto entry = std::find_if(queue.begin(), queue.end(),
                [data](const PendingServerReadPhy &item) { return item.bdaPtr == static_cast<RawAddress *>(data); });
            if (entry == queue.end()) {
                continue;
            }
            /* A timeout removes only its own entry: the address may hold other
             * waiters, and a late completion must not re-report this one. */
            bda = it->first;
            cb = std::move(entry->cb);
            alarm = entry->alarm;
            owned = entry->bdaPtr;
            queue.erase(entry);
            if (queue.empty()) {
                self.pendingServerReadPhy_.erase(it);
            }
            fired = true;
            break;
        }
    }
    HILOGW("[SRV_READ_PHY] timeout addr=%{public}s fired=%{public}d",
        fired ? BtLogAnonAddr(bda.ToString()).c_str() : "(unknown)", fired);
    if (fired) {
        if (alarm != nullptr) {
            AlarmDelete(alarm);
        }
        delete owned;
        if (cb) {
            cb(0, 0, serverReadPhyTimeoutStatus);
        }
    }
}

void GattServerManager::ClearPendingServerReadPhy(const RawAddress &bda)
{
    std::vector<PendingServerReadPhy> dropped;
    {
        std::lock_guard<std::mutex> lock(pendingServerReadPhyMutex_);
        auto it = pendingServerReadPhy_.find(bda);
        if (it == pendingServerReadPhy_.end()) {
            return;
        }
        dropped = std::move(it->second);
        pendingServerReadPhy_.erase(it);
    }
    for (auto &entry : dropped) {
        CancelDeleteAlarmAndAddr(entry.alarm, entry.bdaPtr);
    }
}

void GattServerManager::GapLePhyUpdateComplete(uint8_t status, const BtAddr *addr,
    uint8_t txPhy, uint8_t rxPhy, void *context)
{
    (void)context;
    if (addr == nullptr) {
        return;
    }
    uint16_t connId = GattServerManager::GetInstance().FindConnectionHandleByAddr(addr);
    HILOGI("[SRV_PHY_UPDATE] connId=%{public}u status=%{public}u tx=%{public}u rx=%{public}u",
        connId, status, txPhy, rxPhy);
    const btgatt_server_callbacks_t callbacks = BtifGetGattServerCallbacksSnapshot();
    if (callbacks.phy_updated_cb != nullptr) {
        callbacks.phy_updated_cb(connId, txPhy, rxPhy, status);
    }
}

}  // namespace bluetooth
}  // namespace OHOS
