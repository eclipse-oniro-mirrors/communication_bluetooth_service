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

#include "btif/core/core_pairing_manager.h"

#include <fcntl.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <condition_variable>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "alarm.h"
#include "btif/common/btif_constants.h"
#include "btif/common/btif_task_scheduler.h"
#include "btif/common/btif_util.h"
#include "btif/core/core_callbacks.h"
#include "btif/core/core_device_store.h"
#include "btif/core/core_discovery_manager.h"
#include "btif/core/core_sdp_discovery.h"
#include "btif/core/core_util.h"
#include "btm.h"
#include "gap_le_if.h"
#include "hci/cmd/hci_cmd.h"
#include "hci/hci_def_controller_baseband_cmd.h"
#include "hci/hci_error.h"
#include "log.h"
#include "securec.h"

namespace {

constexpr uint64_t BTIF_LE_CONNECT_TIMEOUT_MS = 8000;
constexpr uint64_t K_BR_AUTH_DELAY_MS = bluetooth::btif::kLeConnectStartDelayUs / 1000;
constexpr uint32_t K_CALLBACK_CLEANUP_WAIT_MS = 2000;

struct AlarmDeleter {
    void operator()(Alarm *alarm) const
    {
        if (alarm != nullptr) {
            AlarmCancel(alarm);
            AlarmDelete(alarm);
        }
    }
};

using AlarmPtr = std::shared_ptr<Alarm>;

AlarmPtr MakeAlarm(const char *name)
{
    return AlarmPtr(AlarmCreate(name, false), AlarmDeleter());
}

struct LeConnectWatchdog {
    RawAddress address;
    AlarmPtr alarm;
};


}  // namespace

struct CorePairingManager::State {
    std::mutex bondMutex;
    std::mutex peerIoMutex;
    // Serializes GAP callback-table registration and cleanup. The GAP
    // deregister calls are the barrier against new callback registrations.
    std::mutex callbackMutex;
    std::atomic<bool> callbacksAllowed{false};
    std::atomic<int> callbacksInFlight{0};
    std::mutex callbackWaitMutex;
    std::condition_variable callbackDone;
    std::map<std::string, BondKeyInfo> bondKeys;
    std::set<std::string> pairedAddresses;
    std::map<std::string, bt_bond_state_t> bondStates;
    std::map<std::string, PeerIoInfo> peerIoCapabilities;
    bool authCallbackRegistered = false;
    bool bondStoreLoaded = false;
    bool pairedStoreLoaded = false;
    GapAuthenticationCallback authCallbacks = {};
    GapLePairCallback lePairCallbacks = {};
    std::set<std::string> leAddresses;
    std::map<std::string, uint8_t> leAddressTypes;
    std::set<std::string> brAddresses;
    std::set<std::string> pendingLePairs;
    std::set<std::string> leAclConnected;
    std::map<std::string, std::shared_ptr<LeConnectWatchdog>> leWatchdogs;
    std::map<std::string, std::string> removedNames;
    std::mutex brAuthMutex;
    AlarmPtr brAuthAlarm;
    RawAddress pendingBrAuthAddress;
    bool hasPendingBrAuth = false;
};

namespace {

// Keeps a GAP callback alive until Cleanup() has observed it. Cleanup first
// clears callbacksAllowed, then waits for callbacksInFlight to reach zero.
class PairingCallbackGuard {
public:
    PairingCallbackGuard()
    {
        auto &state = ::CorePairingManager::GetInstance().GetState();
        if (!state.callbacksAllowed.load(std::memory_order_acquire)) {
            return;
        }
        state.callbacksInFlight.fetch_add(1, std::memory_order_acq_rel);
        // Close the race where Cleanup flips the flag between the first load
        // and the increment.
        if (!state.callbacksAllowed.load(std::memory_order_acquire)) {
            Release();
            return;
        }
        entered_ = true;
    }

    ~PairingCallbackGuard()
    {
        if (entered_) {
            Release();
        }
    }

    explicit operator bool() const
    {
        return entered_;
    }

private:
    void Release()
    {
        auto &state = ::CorePairingManager::GetInstance().GetState();
        if (state.callbacksInFlight.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            state.callbackDone.notify_all();
        }
    }

    bool entered_ = false;
};

} // namespace

CorePairingManager::CorePairingManager() : state_(std::make_unique<State>())
{
}

CorePairingManager::~CorePairingManager() = default;

CorePairingManager &::CorePairingManager::GetInstance()
{
    static CorePairingManager instance;
    return instance;
}

CorePairingManager::State &CorePairingManager::GetState()
{
    return *state_;
}

bool CorePairingManager::IsLeAddress(const std::string &key)
{
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
    return ::CorePairingManager::GetInstance().GetState().leAddresses.find(key) !=
           ::CorePairingManager::GetInstance().GetState().leAddresses.end();
}

void CorePairingManager::RememberTransport(const RawAddress &address, bool le, uint8_t addressType)
{
    std::string key = CoreUtil::AddressKey(address);
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
    if (le) {
        if (::CorePairingManager::GetInstance().GetState().brAddresses.find(key) ==
            ::CorePairingManager::GetInstance().GetState().brAddresses.end()) {
            ::CorePairingManager::GetInstance().GetState().leAddresses.insert(key);
            ::CorePairingManager::GetInstance().GetState().leAddressTypes[key] = addressType;
        }
        return;
    }
    ::CorePairingManager::GetInstance().GetState().brAddresses.insert(key);
    ::CorePairingManager::GetInstance().GetState().leAddresses.erase(key);
    ::CorePairingManager::GetInstance().GetState().leAddressTypes.erase(key);
}

uint8_t CorePairingManager::GetLeAddressType(const std::string &key)
{
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
    auto iter = ::CorePairingManager::GetInstance().GetState().leAddressTypes.find(key);
    if (iter == ::CorePairingManager::GetInstance().GetState().leAddressTypes.end()) {
        return BT_PUBLIC_DEVICE_ADDRESS;
    }
    return iter->second;
}

BtAddr CorePairingManager::ToLeBtAddr(const RawAddress &address, const std::string &key)
{
    BtAddr result = CoreUtil::ToBtAddr(address);
    result.type = GetLeAddressType(key);
    return result;
}

void CorePairingManager::LoadPairedStore()
{
    if (::CorePairingManager::GetInstance().GetState().pairedStoreLoaded) {
        return;
    }
    ::CorePairingManager::GetInstance().GetState().pairedStoreLoaded = true;

    auto records = ::CoreDeviceStore::Snapshot();
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
    int count = 0;
    for (const auto &record : records) {
        if (record.paired) {
            ::CorePairingManager::GetInstance().GetState().pairedAddresses.insert(
                std::string(reinterpret_cast<const char *>(record.address.data()), RawAddress::kLength));
            count++;
        }
    }
    HILOGI("paired address store loaded count=%{public}d", count);
}

void CorePairingManager::UpdatePairedRecords(
    std::vector<bluetooth::btif::DeviceStoreRecord> &records, const std::set<std::string> &paired)
{
    std::set<std::string> existing;
    for (auto &record : records) {
        std::string key(reinterpret_cast<const char *>(record.address.data()), RawAddress::kLength);
        existing.insert(key);
        record.paired = paired.find(key) != paired.end();
    }
    for (const auto &key : paired) {
        if (existing.find(key) == existing.end() && key.size() == RawAddress::kLength) {
            bluetooth::btif::DeviceStoreRecord record;
            if (memcpy_s(record.address.data(), record.address.size(), key.data(), RawAddress::kLength) != EOK) {
                HILOGE("copy paired store address failed");
                continue;
            }
            record.paired = true;
            records.push_back(record);
        }
    }
}

void CorePairingManager::SavePairedStore()
{
    std::set<std::string> paired;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        paired = ::CorePairingManager::GetInstance().GetState().pairedAddresses;
    }

    (void)::CoreDeviceStore::Update([paired](std::vector<bluetooth::btif::DeviceStoreRecord> &records) {
        UpdatePairedRecords(records, paired);
    });
}

void CorePairingManager::RememberPairedAddress(const RawAddress &address)
{
    LoadPairedStore();
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        std::string key(reinterpret_cast<const char *>(address.address), RawAddress::kLength);
        changed = ::CorePairingManager::GetInstance().GetState().pairedAddresses.insert(key).second;
    }
    // Persist even when the address was already in memory. A previous save may
    // have failed or been interrupted, and a stale empty file must be repaired.
    (void)changed;
    SavePairedStore();
}

void CorePairingManager::RemovePairedAddress(const RawAddress &address)
{
    LoadPairedStore();
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        std::string key(reinterpret_cast<const char *>(address.address), RawAddress::kLength);
        changed = ::CorePairingManager::GetInstance().GetState().pairedAddresses.erase(key) > 0;
    }
    if (changed) {
        SavePairedStore();
    }
}

void CorePairingManager::LoadBondStore()
{
    if (::CorePairingManager::GetInstance().GetState().bondStoreLoaded) {
        return;
    }
    ::CorePairingManager::GetInstance().GetState().bondStoreLoaded = true;
    auto records = ::CoreDeviceStore::Snapshot();
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
    int count = 0;
    for (const auto &record : records) {
        if (!record.hasBond) {
            continue;
        }
        std::string key(reinterpret_cast<const char *>(record.address.data()), RawAddress::kLength);
        BondKeyInfo info;
        if (memcpy_s(info.linkKey.data(), info.linkKey.size(), record.linkKey.data(), record.linkKey.size()) != EOK) {
            HILOGE("load bond store link key failed");
            continue;
        }
        info.keyType = record.keyType;
        ::CorePairingManager::GetInstance().GetState().bondKeys[key] = info;
        count++;
    }
    HILOGI("bond store loaded count=%{public}d source=unified", count);
}

void CorePairingManager::UpdateExistingBondRecords(
    std::vector<bluetooth::btif::DeviceStoreRecord> &records, const std::map<std::string, BondKeyInfo> &bonds)
{
    for (auto &record : records) {
        std::string key(reinterpret_cast<const char *>(record.address.data()), RawAddress::kLength);
        auto iter = bonds.find(key);
        if (iter == bonds.end()) {
            record.hasBond = false;
            record.keyType = 0;
            record.linkKey.fill(0);
            continue;
        }
        record.hasBond = true;
        record.keyType = iter->second.keyType;
        if (memcpy_s(record.linkKey.data(), record.linkKey.size(), iter->second.linkKey.data(),
            iter->second.linkKey.size()) != EOK) {
            HILOGE("copy stored link key failed");
            continue;
        }
    }
}

void CorePairingManager::AppendMissingBondRecords(
    std::vector<bluetooth::btif::DeviceStoreRecord> &records, const std::map<std::string, BondKeyInfo> &bonds)
{
    std::set<std::string> existing;
    for (const auto &record : records) {
        existing.insert(std::string(reinterpret_cast<const char *>(record.address.data()), RawAddress::kLength));
    }
    for (const auto &entry : bonds) {
        if (existing.find(entry.first) != existing.end() || entry.first.size() != RawAddress::kLength) {
            continue;
        }
        bluetooth::btif::DeviceStoreRecord record;
        if (memcpy_s(record.address.data(), record.address.size(), entry.first.data(), RawAddress::kLength) != EOK) {
            HILOGE("copy bond store address failed");
            continue;
        }
        record.hasBond = true;
        record.keyType = entry.second.keyType;
        if (memcpy_s(record.linkKey.data(), record.linkKey.size(), entry.second.linkKey.data(),
            entry.second.linkKey.size()) != EOK) {
            HILOGE("copy bond store link key failed");
            continue;
        }
        records.push_back(record);
    }
}

void CorePairingManager::SaveBondStore()
{
    std::map<std::string, BondKeyInfo> bonds;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        bonds = ::CorePairingManager::GetInstance().GetState().bondKeys;
    }
    (void)::CoreDeviceStore::Update([bonds](std::vector<bluetooth::btif::DeviceStoreRecord> &records) {
        UpdateExistingBondRecords(records, bonds);
        AppendMissingBondRecords(records, bonds);
    });
}

bool CorePairingManager::NotifyBondState(bt_status_t status, const RawAddress &address, bt_bond_state_t state)
{
    if (state == BT_BOND_STATE_BONDED || state == BT_BOND_STATE_NONE) {
        ::CoreDiscoveryManager::SetPairingMode(false);
    }
    std::string key = CoreUtil::AddressKey(address);
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        auto iter = ::CorePairingManager::GetInstance().GetState().bondStates.find(key);
        if (iter != ::CorePairingManager::GetInstance().GetState().bondStates.end() && iter->second == state) {
            return false;
        }
        ::CorePairingManager::GetInstance().GetState().bondStates[key] = state;
    }
    RawAddress callbackAddress = address;
    if (!bluetooth::btif::TaskScheduler::Post(
        bluetooth::btif::BtifTaskLane::CALLBACK,
        [status, callbackAddress, state]() {
            RawAddress reportAddress = callbackAddress;
            CoreCallbackRegistry::NotifyBondState(status, &reportAddress, state);
        })) {
        HILOGW("drop bond state callback: callback lane unavailable");
        return false;
    }
    return true;
}

bool CorePairingManager::HasBondKey(const RawAddress &address)
{
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
    return ::CorePairingManager::GetInstance().GetState().bondKeys.find(CoreUtil::AddressKey(address)) !=
           ::CorePairingManager::GetInstance().GetState().bondKeys.end();
}

std::string CorePairingManager::TakeRemovedName(const RawAddress &address)
{
    std::string key = CoreUtil::AddressKey(address);
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
    auto iter = ::CorePairingManager::GetInstance().GetState().removedNames.find(key);
    if (iter == ::CorePairingManager::GetInstance().GetState().removedNames.end()) {
        return {};
    }
    std::string name = iter->second;
    ::CorePairingManager::GetInstance().GetState().removedNames.erase(iter);
    return name;
}

void CorePairingManager::PublishBonded(const RawAddress &address)
{
    RememberPairedAddress(address);
    std::string removedName = TakeRemovedName(address);
    if (!removedName.empty()) {
        std::string currentName;
        if (!::CoreDeviceStore::GetName(address, currentName) || currentName.empty()) {
            ::CoreDeviceStore::RememberName(
                address, reinterpret_cast<const uint8_t *>(removedName.data()), removedName.size());
        }
    }
    std::string name;
    if (!::CoreDeviceStore::GetName(address, name) || name.empty()) {
        ::CoreDiscoveryManager::RequestRemoteName(address);
    }
    if (!NotifyBondState(BT_STATUS_SUCCESS, address, BT_BOND_STATE_BONDED)) {
        return;
    }
    // SDP_ServiceSearchAttribute blocks waiting for the SDP task. Keep it off
    // the GAP task, and only run it once when BONDED is published. LE devices
    // do not publish BR/EDR SDP profiles.
    if (IsLeAddress(CoreUtil::AddressKey(address))) {
        return;
    }
    RawAddress sdpAddress = address;
    if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CONTROL, [sdpAddress]() {
            ::CoreSdpDiscovery::OnBonded(sdpAddress);
        })) {
        HILOGW("drop bonded SDP query: control lane unavailable");
    }
}

void CorePairingManager::OnLeConnectTimeout(void *parameter)
{
    LeConnectWatchdog *watchdog = static_cast<LeConnectWatchdog *>(parameter);
    if (watchdog == nullptr) {
        return;
    }

    std::shared_ptr<LeConnectWatchdog> holder;
    std::string key;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        // Compare pointer identity only: the entry may already be removed and freed.
        for (auto iter = ::CorePairingManager::GetInstance().GetState().leWatchdogs.begin();
             iter != ::CorePairingManager::GetInstance().GetState().leWatchdogs.end(); ++iter) {
            if (iter->second.get() == watchdog) {
                key = iter->first;
                holder = std::move(iter->second);
                ::CorePairingManager::GetInstance().GetState().leWatchdogs.erase(iter);
                break;
            }
        }
        if (holder == nullptr) {
            return;
        }
        ::CorePairingManager::GetInstance().GetState().pendingLePairs.erase(key);
    }
    HILOGW("LE ACL connect timeout addr=%{public}s", bluetooth::btif::GetEncryptAddrCStr(holder->address.ToString()));
    NotifyBondState(BT_STATUS_FAIL, holder->address, BT_BOND_STATE_NONE);
}

void CorePairingManager::StartLeWatchdog(const RawAddress &address)
{
    auto watchdog = std::make_shared<LeConnectWatchdog>();
    watchdog->address = address;
    watchdog->alarm = MakeAlarm("leConnect");
    if (watchdog->alarm == nullptr) {
        HILOGE("create LE connect watchdog failed");
        return;
    }

    std::string key = CoreUtil::AddressKey(address);
    LeConnectWatchdog *rawWatchdog = watchdog.get();
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        ::CorePairingManager::GetInstance().GetState().leWatchdogs[key] = watchdog;
    }

    // Keep a local reference while arming. CancelLeWatchdog may remove the map
    // entry concurrently; the local shared_ptr keeps rawWatchdog alive until
    // AlarmSet has completed.
    if (AlarmSet(rawWatchdog->alarm.get(), BTIF_LE_CONNECT_TIMEOUT_MS, OnLeConnectTimeout, rawWatchdog) != 0) {
        HILOGE("arm LE connect watchdog failed");
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        auto iter = ::CorePairingManager::GetInstance().GetState().leWatchdogs.find(key);
        if (iter != ::CorePairingManager::GetInstance().GetState().leWatchdogs.end() && iter->second == watchdog) {
            ::CorePairingManager::GetInstance().GetState().leWatchdogs.erase(iter);
        }
    }
}

void CorePairingManager::CancelLeWatchdog(const std::string &key)
{
    std::shared_ptr<LeConnectWatchdog> holder;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        auto iter = ::CorePairingManager::GetInstance().GetState().leWatchdogs.find(key);
        if (iter == ::CorePairingManager::GetInstance().GetState().leWatchdogs.end()) {
            return;
        }
        holder = std::move(iter->second);
        ::CorePairingManager::GetInstance().GetState().leWatchdogs.erase(iter);
    }
    // AlarmCancel/AlarmDelete run in the holder destructor after bondMutex is
    // released, so the alarm thread cannot re-enter this lock.
}

void CorePairingManager::CancelAllLeWatchdogs()
{
    std::map<std::string, std::shared_ptr<LeConnectWatchdog>> oldWatchdogs;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        oldWatchdogs.swap(::CorePairingManager::GetInstance().GetState().leWatchdogs);
    }
    // See CancelLeWatchdog: release alarm objects outside the shared lock.
}

void CorePairingManager::StartLePairOnControl(const RawAddress &address)
{
    std::string key = CoreUtil::AddressKey(address);
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        if (::CorePairingManager::GetInstance().GetState().pendingLePairs.find(key) ==
            ::CorePairingManager::GetInstance().GetState().pendingLePairs.end()) {
            return;
        }
    }
    BtAddr btAddr = ToLeBtAddr(address, key);
    int result = GAPIF_LePair(&btAddr);
    HILOGI("create LE bond result=%{public}d", result);
    if (result != BT_SUCCESS && result != BT_ALREADY) {
        CancelLeWatchdog(key);
        {
            std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
            ::CorePairingManager::GetInstance().GetState().pendingLePairs.erase(key);
        }
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
    }
}

void CorePairingManager::HandleLeConnectRequest(const RawAddress &address, const std::string &key, bool connected)
{
    if (connected) {
        CancelLeWatchdog(key);
        StartLePairOnControl(address);
        return;
    }
    StartLeWatchdog(address);
    BtAddr btAddr = ToLeBtAddr(address, key);
    int result = BTM_LeConnect(&btAddr);
    HILOGI("create LE ACL result=%{public}d", result);
    if (result != BT_SUCCESS && result != BT_ALREADY) {
        CancelLeWatchdog(key);
        {
            std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
            ::CorePairingManager::GetInstance().GetState().pendingLePairs.erase(key);
        }
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
    }
}

void CorePairingManager::RequestLePair(const RawAddress &address)
{
    std::string key = CoreUtil::AddressKey(address);
    bool connected = false;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        ::CorePairingManager::GetInstance().GetState().pendingLePairs.insert(key);
        connected = ::CorePairingManager::GetInstance().GetState().leAclConnected.find(key) !=
                    ::CorePairingManager::GetInstance().GetState().leAclConnected.end();
    }

    auto task = std::bind(HandleLeConnectRequest, address, key, connected);
    if (!bluetooth::btif::TaskScheduler::Post(
        bluetooth::btif::BtifTaskLane::CONTROL, task)) {
        HILOGW("drop LE bond request: control lane unavailable");
        CancelLeWatchdog(key);
        {
            std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
            ::CorePairingManager::GetInstance().GetState().pendingLePairs.erase(key);
        }
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
    }
}

void CorePairingManager::StartBrAuthentication(const RawAddress &address)
{
    // Give the controller time to leave Inquiry/Scanning after CancelBtDiscovery.
    // Creating an ACL while Inquiry is still active is rejected with 0x0C
    // Command Disallowed.
    AlarmPtr alarm;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().brAuthMutex);
        ::CorePairingManager::GetInstance().GetState().pendingBrAuthAddress = address;
        ::CorePairingManager::GetInstance().GetState().hasPendingBrAuth = true;
        if (::CorePairingManager::GetInstance().GetState().brAuthAlarm == nullptr) {
            ::CorePairingManager::GetInstance().GetState().brAuthAlarm = MakeAlarm("brAuthDelay");
        }
        alarm = ::CorePairingManager::GetInstance().GetState().brAuthAlarm;
    }
    if (alarm == nullptr) {
        HILOGE("create BR authentication delay alarm failed");
        StartBrAuthenticationNow(address);
        return;
    }
    AlarmCancel(alarm.get());
    if (AlarmSet(alarm.get(), K_BR_AUTH_DELAY_MS, OnBrAuthDelay, nullptr) != 0) {
        HILOGE("arm BR authentication delay alarm failed");
        StartBrAuthenticationNow(address);
    }
}

void CorePairingManager::OnBrAuthDelay(void *parameter)
{
    (void)parameter;
    RawAddress address;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().brAuthMutex);
        if (!::CorePairingManager::GetInstance().GetState().hasPendingBrAuth) {
            return;
        }
        address = ::CorePairingManager::GetInstance().GetState().pendingBrAuthAddress;
        ::CorePairingManager::GetInstance().GetState().hasPendingBrAuth = false;
    }
    if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CONTROL,
        [address]() { CorePairingManager::StartBrAuthenticationNow(address); })) {
        HILOGW("drop delayed BR authentication: control lane unavailable");
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
    }
}

void CorePairingManager::StartBrAuthenticationNow(const RawAddress &address)
{
    if (!::CoreDiscoveryManager::IsPairingMode()) {
        // Report failure so the service does not stay in BONDING forever.
        HILOGW("BR authentication skipped: pairing mode not set");
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
        return;
    }
    BtAddr btAddr = CoreUtil::ToBtAddr(address);
    int result = GAPIF_AuthenticationReq(&btAddr);
    HILOGI("create BR bond request result=%{public}d", result);
    if (result != BT_SUCCESS && result != BT_ALREADY) {
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
    }
}

void CorePairingManager::OnLePairComplete(const BtAddr *addr, uint8_t result, uint8_t keyType, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    RawAddress address = CoreUtil::ToRawAddress(*addr);
    std::string key = CoreUtil::AddressKey(address);
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        ::CorePairingManager::GetInstance().GetState().pendingLePairs.erase(key);
    }
    HILOGI("LE pair complete result=0x%{public}02x keyType=%{public}d", result, keyType);
    if (result == BT_SUCCESS) {
        PublishBonded(address);
    } else {
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
    }
    ClearPeerIoCapability(address);
}

void CorePairingManager::StorePeerIoCapability(const BtAddr &address, uint8_t ioCapability)
{
    std::string key = CoreUtil::AddressKey(CoreUtil::ToRawAddress(address));
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().peerIoMutex);
    ::CorePairingManager::GetInstance().GetState().peerIoCapabilities[key] = {ioCapability};
}

bool CorePairingManager::GetPeerIoCapability(const BtAddr &address, PeerIoInfo &info)
{
    std::string key = CoreUtil::AddressKey(CoreUtil::ToRawAddress(address));
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().peerIoMutex);
    auto iter = ::CorePairingManager::GetInstance().GetState().peerIoCapabilities.find(key);
    if (iter == ::CorePairingManager::GetInstance().GetState().peerIoCapabilities.end()) {
        return false;
    }
    info = iter->second;
    return true;
}

void CorePairingManager::ClearPeerIoCapability(const RawAddress &address)
{
    std::string key = CoreUtil::AddressKey(address);
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().peerIoMutex);
    ::CorePairingManager::GetInstance().GetState().peerIoCapabilities.erase(key);
}

void CorePairingManager::ClearPeerIoCapabilityForAddress(const RawAddress &address)
{
    ClearPeerIoCapability(address);
}

bool CorePairingManager::PeerSupportsDisplayAndConfirm(uint8_t ioCapability)
{
    // DisplayYesNo and KeyboardDisplay can take part in numeric comparison.
    return ioCapability == 0x01 || ioCapability == 0x04;
}

void CorePairingManager::OnIOCapabilityResponse(const BtAddr *addr, uint8_t ioCapability, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    StorePeerIoCapability(*addr, ioCapability);
    HILOGI("peer io capability=%{public}u addr=%{public}s",
        ioCapability, bluetooth::btif::GetEncryptAddrCStr(CoreUtil::ToRawAddress(*addr).ToString()));
}

void CorePairingManager::OnLePairFeatureReq(const BtAddr *addr, bool localPair, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    GapLePairFeature feature = {};
    feature.ioCapability = bluetooth::btif::kLeIoCapability;
    feature.oobDataFlag = GAP_OOB_DATA_NOT_PRESENT;
    feature.authReq = bluetooth::btif::kLeAuthReq;
    feature.maxEncKeySize = bluetooth::btif::kLeMaxEncKeySize;
    feature.initKeyDis = bluetooth::btif::kLeInitKeyDis;
    feature.respKeyDis = bluetooth::btif::kLeRespKeyDis;
    int ret = GAPIF_LePairFeatureRsp(addr, feature);
    HILOGI("LE pair feature req localPair=%{public}d ret=%{public}d", localPair ? 1 : 0, ret);
}

void CorePairingManager::OnLePairFeatureInd(const BtAddr *addr, GapLePairFeature remoteFeature, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    StorePeerIoCapability(*addr, remoteFeature.ioCapability);
    HILOGI("LE peer io capability=%{public}u authReq=0x%{public}02x",
        remoteFeature.ioCapability, remoteFeature.authReq);
}

void CorePairingManager::OnLePairScUserConfirmReq(const BtAddr *addr, uint32_t number, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    RawAddress address = CoreUtil::ToRawAddress(*addr);
    NotifyBondState(BT_STATUS_SUCCESS, address, BT_BOND_STATE_BONDING);
    if (CoreCallbackRegistry::HasSspRequest()) {
        PeerIoInfo peerInfo;
        // Only numeric comparison reaches this callback (JUST_WORK is auto-answered in
        // gap_le_sec.c), so the confirmation is always numeric; the cache is for the warning only.
        if (GetPeerIoCapability(*addr, peerInfo) && !PeerSupportsDisplayAndConfirm(peerInfo.ioCapability)) {
            HILOGW("peer io capability 0x%{public}02x disagrees with numeric comparison, keep confirmation"
                " addr=%{public}s",
                peerInfo.ioCapability, bluetooth::btif::GetEncryptAddrCStr(CoreUtil::ToRawAddress(*addr).ToString()));
        }
        uint8_t variant = BT_SSP_VARIANT_PASSKEY_CONFIRMATION;
        uint32_t reportNumber = number;
        bt_bdname_t name = {};
        if (!bluetooth::btif::TaskScheduler::Post(
            bluetooth::btif::BtifTaskLane::CALLBACK, [address, name, variant, reportNumber]() {
                RawAddress reportAddress = address;
                bt_bdname_t reportName = name;
                CoreCallbackRegistry::NotifySspRequest(
                    &reportAddress, &reportName, 0, static_cast<bt_ssp_variant_t>(variant), reportNumber);
            })) {
            HILOGW("drop LE confirm request: callback lane unavailable");
            (void)GAPIF_LePairScUserConfirmRsp(addr, 0);
            return;
        }
        return;
    }
    (void)GAPIF_LePairScUserConfirmRsp(addr, 1);
}

void CorePairingManager::OnLePairKeyNotify(const BtAddr *addr, LePairedKeys keys, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)keys;
    (void)context;
    if (addr != nullptr) {
        HILOGI("LE pair key notified addr=%{public}s",
            bluetooth::btif::GetEncryptAddrCStr(CoreUtil::ToRawAddress(*addr).ToString()));
    }
}

void CorePairingManager::OnIOCapabilityRequest(const BtAddr *addr, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    // authReq is the MITM bit only. GAP adds the bonding bits internally,
    // so passing a full Authentication Requirements value produces 0x12.
    int ret = GAPIF_IOCapabilityRsp(
        addr, 1, static_cast<uint8_t>(bluetooth::btif::kBrIoCapability), GAP_OOB_DATA_NOT_PRESENT,
        static_cast<uint8_t>(bluetooth::btif::kBrAuthReq));
    HILOGI("pair IO capability rsp ret=%{public}d", ret);
}

void CorePairingManager::OnUserConfirmRequest(
    const BtAddr *addr, uint32_t number, int localMitmRequired, int remoteMitmRequired, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    bool hasCallback = CoreCallbackRegistry::HasSspRequest();
    HILOGI(
        "pair user confirm req number=%{public}u localMitm=%{public}d remoteMitm=%{public}d cb=%{public}d", number,
        localMitmRequired, remoteMitmRequired, hasCallback ? 1 : 0);
    // Incoming pairing does not pass through CorePairingCreateBond, so the
    // service layer has not seen BONDING yet. Report it before the dialog,
    // otherwise SetDevicePairingConfirmation rejects with "not in pairing state".
    ::CoreDiscoveryManager::SetPairingMode(true);
    NotifyBondState(BT_STATUS_SUCCESS, CoreUtil::ToRawAddress(*addr), BT_BOND_STATE_BONDING);
    if (hasCallback) {
        RawAddress address = CoreUtil::ToRawAddress(*addr);
        PeerIoInfo peerInfo;
        bool known = GetPeerIoCapability(*addr, peerInfo);
        bool showNumber = !known || PeerSupportsDisplayAndConfirm(peerInfo.ioCapability);
        uint8_t variant = showNumber ? BT_SSP_VARIANT_PASSKEY_CONFIRMATION : BT_SSP_VARIANT_CONSENT;
        uint32_t reportNumber = showNumber ? number : 0;
        bt_bdname_t name = {};
        if (!bluetooth::btif::TaskScheduler::Post(
            bluetooth::btif::BtifTaskLane::CALLBACK, [address, name, variant, reportNumber]() {
                RawAddress reportAddress = address;
                bt_bdname_t reportName = name;
                CoreCallbackRegistry::NotifySspRequest(
                    &reportAddress, &reportName, 0, static_cast<bt_ssp_variant_t>(variant), reportNumber);
            })) {
            HILOGW("drop ssp confirm request: callback lane unavailable");
            (void)GAPIF_UserConfirmRsp(addr, 0);
            return;
        }
        return;
    }
    (void)GAPIF_UserConfirmRsp(addr, 0);
}

void CorePairingManager::OnUserPasskeyRequest(const BtAddr *addr, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    ::CoreDiscoveryManager::SetPairingMode(true);
    NotifyBondState(BT_STATUS_SUCCESS, CoreUtil::ToRawAddress(*addr), BT_BOND_STATE_BONDING);
    if (CoreCallbackRegistry::HasSspRequest()) {
        RawAddress address = CoreUtil::ToRawAddress(*addr);
        bt_bdname_t name = {};
        if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CALLBACK, [address, name]() {
                RawAddress reportAddress = address;
                bt_bdname_t reportName = name;
                CoreCallbackRegistry::NotifySspRequest(&reportAddress, &reportName, 0, BT_SSP_VARIANT_PASSKEY_ENTRY, 0);
            })) {
            HILOGW("drop ssp passkey request: callback lane unavailable");
            (void)GAPIF_UserPasskeyRsp(addr, 0, 0);
            return;
        }
        return;
    }
    (void)GAPIF_UserPasskeyRsp(addr, 0, 0);
}

void CorePairingManager::OnUserPasskeyNotification(const BtAddr *addr, uint32_t number, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    if (CoreCallbackRegistry::HasSspRequest()) {
        RawAddress address = CoreUtil::ToRawAddress(*addr);
        bt_bdname_t name = {};
        if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CALLBACK, [address, name, number]() {
                RawAddress reportAddress = address;
                bt_bdname_t reportName = name;
                CoreCallbackRegistry::NotifySspRequest(
                    &reportAddress, &reportName, 0, BT_SSP_VARIANT_PASSKEY_NOTIFICATION, number);
            })) {
            HILOGW("drop ssp passkey notification: callback lane unavailable");
        }
    }
}

void CorePairingManager::OnPinCodeRequest(const BtAddr *addr, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    ::CoreDiscoveryManager::SetPairingMode(true);
    NotifyBondState(BT_STATUS_SUCCESS, CoreUtil::ToRawAddress(*addr), BT_BOND_STATE_BONDING);
    if (CoreCallbackRegistry::HasPinRequest()) {
        RawAddress address = CoreUtil::ToRawAddress(*addr);
        bt_bdname_t name = {};
        if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CALLBACK, [address, name]() {
                RawAddress reportAddress = address;
                bt_bdname_t reportName = name;
                CoreCallbackRegistry::NotifyPinRequest(&reportAddress, &reportName, 0, false);
            })) {
            HILOGW("drop pin request: callback lane unavailable");
            (void)GAPIF_PinCodeRsp(addr, 0, nullptr, 0);
            return;
        }
        return;
    }
    (void)GAPIF_PinCodeRsp(addr, 0, nullptr, 0);
}

void CorePairingManager::OnLinkKeyRequest(const BtAddr *addr, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    RawAddress address = CoreUtil::ToRawAddress(*addr);
    BondKeyInfo info;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        auto iter = ::CorePairingManager::GetInstance().GetState().bondKeys.find(CoreUtil::AddressKey(address));
        if (iter != ::CorePairingManager::GetInstance().GetState().bondKeys.end()) {
            info = iter->second;
            found = true;
        }
    }
    std::array<uint8_t, GAP_LINKKEY_SIZE> emptyKey = {};
    int ret = found ? GAPIF_LinkKeyRsp(addr, 1, info.linkKey.data(), info.keyType)
                    : GAPIF_LinkKeyRsp(addr, 0, emptyKey.data(), 0);
    HILOGI("pair link key rsp found=%{public}d ret=%{public}d", found ? 1 : 0, ret);
}

void CorePairingManager::OnLinkKeyNotification(
    const BtAddr *addr, const uint8_t linkKey[GAP_LINKKEY_SIZE], uint8_t keyType, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    RawAddress address = CoreUtil::ToRawAddress(*addr);
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        auto &info = ::CorePairingManager::GetInstance().GetState().bondKeys[CoreUtil::AddressKey(address)];
        if (memcpy_s(info.linkKey.data(), info.linkKey.size(), linkKey, GAP_LINKKEY_SIZE) != EOK) {
            HILOGE("store notified link key failed");
            return;
        }
        info.keyType = keyType;
    }
    SaveBondStore();
    HILOGI("pair link key stored type=%{public}d", keyType);
    // The controller may report a non-success Authentication Complete after
    // distribution when the link key was already delivered. A stored link key
    // is the definitive bonding result and must be published here, otherwise
    // the board stays in BONDING while the peer already shows paired.
    PublishBonded(address);
}

void CorePairingManager::OnAuthenticationComplete(const BtAddr *addr, uint8_t status, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    RawAddress address = CoreUtil::ToRawAddress(*addr);
    HILOGI("pair authentication complete status=0x%{public}02x", status);
    if (status == HCI_SUCCESS || HasBondKey(address)) {
        PublishBonded(address);
    } else {
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
    }
    ClearPeerIoCapability(address);
}

void CorePairingManager::OnSimplePairComplete(const BtAddr *addr, uint8_t status, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    RawAddress address = CoreUtil::ToRawAddress(*addr);
    // Simple Pairing Complete only means the SSP stage finished. Link key
    // notification and authentication complete follow; publishing BONDED here
    // makes the board look paired while the phone is still pairing.
    HILOGI("pair simple complete status=0x%{public}02x, wait for authentication", status);
    if (status != HCI_SUCCESS && !HasBondKey(address)) {
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
    }
    ClearPeerIoCapability(address);
}

bool CorePairingManager::RegisterCallback()
{
    std::lock_guard<std::mutex> callbackLock(::CorePairingManager::GetInstance().GetState().callbackMutex);
    if (::CorePairingManager::GetInstance().GetState().authCallbackRegistered) {
        return true;
    }
    ::CorePairingManager::GetInstance().GetState().authCallbacks = {};
    ::CorePairingManager::GetInstance().GetState().authCallbacks.userConfirmReq = OnUserConfirmRequest;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.userPasskeyReq = OnUserPasskeyRequest;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.userPasskeyNotification = OnUserPasskeyNotification;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.pinCodeReq = OnPinCodeRequest;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.linkKeyReq = OnLinkKeyRequest;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.linkKeyNotification = OnLinkKeyNotification;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.simplePairComplete = OnSimplePairComplete;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.IOCapabilityReq = OnIOCapabilityRequest;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.IOCapabilityRsp = OnIOCapabilityResponse;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.authenticationComplete = OnAuthenticationComplete;
    int ret =
        GAPIF_RegisterAuthenticationCallback(&::CorePairingManager::GetInstance().GetState().authCallbacks, nullptr);
    if (ret != BT_SUCCESS) {
        HILOGE("register authentication callback failed ret=%{public}d", ret);
        return false;
    }
    ::CorePairingManager::GetInstance().GetState().lePairCallbacks = {};
    ::CorePairingManager::GetInstance().GetState().lePairCallbacks.lePairFeatureReq = OnLePairFeatureReq;
    ::CorePairingManager::GetInstance().GetState().lePairCallbacks.lePairFeatureInd = OnLePairFeatureInd;
    ::CorePairingManager::GetInstance().GetState().lePairCallbacks.lePairScUserConfirmReq = OnLePairScUserConfirmReq;
    ::CorePairingManager::GetInstance().GetState().lePairCallbacks.lePairComplete = OnLePairComplete;
    ::CorePairingManager::GetInstance().GetState().lePairCallbacks.lePairKeyNotify = OnLePairKeyNotify;
    ret = GAPIF_RegisterLePairCallback(&::CorePairingManager::GetInstance().GetState().lePairCallbacks, nullptr);
    if (ret != BT_SUCCESS) {
        HILOGE("register LE pair callback failed ret=%{public}d", ret);
        (void)GAPIF_DeregisterAuthenticationCallback();
        return false;
    }
    ::CorePairingManager::GetInstance().GetState().authCallbackRegistered = true;
    ::CorePairingManager::GetInstance().GetState().callbacksAllowed.store(true, std::memory_order_release);
    LoadPairedStore();
    LoadBondStore();
    return true;
}

int CorePairingManager::SetSecurityMode()
{
    int result = GAPIF_SetSecurityMode(static_cast<GAP_SecurityMode>(bluetooth::btif::kBrSecurityMode));
    HILOGI("set BR security mode=%{public}d ret=%{public}d", bluetooth::btif::kBrSecurityMode, result);
    return result;
}

void CorePairingManager::LoadStore()
{
    LoadPairedStore();
    LoadBondStore();
}

void CorePairingManager::Cleanup()
{
    bool needDeregister = false;
    {
        std::lock_guard<std::mutex> callbackLock(::CorePairingManager::GetInstance().GetState().callbackMutex);
        ::CorePairingManager::GetInstance().GetState().callbacksAllowed.store(false, std::memory_order_release);
        needDeregister = ::CorePairingManager::GetInstance().GetState().authCallbackRegistered;
        ::CorePairingManager::GetInstance().GetState().authCallbackRegistered = false;
    }
    // Deregister outside callbackMutex: the GAPIF calls wait on the GAP task.
    if (needDeregister) {
        (void)GAPIF_DeregisterLePairCallback();
        (void)GAPIF_DeregisterAuthenticationCallback();
    }
    {
        std::unique_lock<std::mutex> waitLock(::CorePairingManager::GetInstance().GetState().callbackWaitMutex);
        if (!::CorePairingManager::GetInstance().GetState().callbackDone.wait_for(
            waitLock, std::chrono::milliseconds(K_CALLBACK_CLEANUP_WAIT_MS), []() {
                return ::CorePairingManager::GetInstance().GetState().callbacksInFlight.load() == 0;
            })) {
            HILOGW("pairing callback cleanup timeout, continue with non-callback cleanup");
        }
    }
    ::CoreDiscoveryManager::SetPairingMode(false);
    CancelAllLeWatchdogs();
    {
        AlarmPtr pendingAlarm;
        {
            std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().brAuthMutex);
            ::CorePairingManager::GetInstance().GetState().hasPendingBrAuth = false;
            pendingAlarm = std::move(::CorePairingManager::GetInstance().GetState().brAuthAlarm);
        }
    }
    // Persist the current in-memory bond state before the process exits. The
    // stores are only saved when they were actually loaded, so an early cleanup
    // cannot overwrite a valid file with an empty map.
    if (::CorePairingManager::GetInstance().GetState().pairedStoreLoaded) {
        SavePairedStore();
    }
    if (::CorePairingManager::GetInstance().GetState().bondStoreLoaded) {
        SaveBondStore();
    }
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
    ::CorePairingManager::GetInstance().GetState().bondKeys.clear();
    ::CorePairingManager::GetInstance().GetState().pairedAddresses.clear();
    ::CorePairingManager::GetInstance().GetState().bondStates.clear();
    ::CorePairingManager::GetInstance().GetState().bondStoreLoaded = false;
    ::CorePairingManager::GetInstance().GetState().pairedStoreLoaded = false;
}

bool CorePairingManager::IsBonded(const RawAddress &address)
{
    LoadPairedStore();
    LoadBondStore();
    std::string key = CoreUtil::AddressKey(address);
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
    return ::CorePairingManager::GetInstance().GetState().pairedAddresses.find(key) !=
               ::CorePairingManager::GetInstance().GetState().pairedAddresses.end() ||
           ::CorePairingManager::GetInstance().GetState().bondKeys.find(key) !=
               ::CorePairingManager::GetInstance().GetState().bondKeys.end();
}

bool CorePairingManager::IsPairingInProgress()
{
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
    if (!::CorePairingManager::GetInstance().GetState().pendingLePairs.empty()) {
        return true;
    }
    for (const auto &entry : ::CorePairingManager::GetInstance().GetState().bondStates) {
        if (entry.second == BT_BOND_STATE_BONDING) {
            return true;
        }
    }
    return false;
}

void CorePairingManager::RememberLeAddress(const RawAddress &address, uint8_t addressType)
{
    RememberTransport(address, true, addressType);
}

void CorePairingManager::RememberBrAddress(const RawAddress &address)
{
    RememberTransport(address, false);
}

void CorePairingManager::OnLeAclConnected(const RawAddress &address)
{
    std::string key = CoreUtil::AddressKey(address);
    bool pending = false;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        ::CorePairingManager::GetInstance().GetState().leAclConnected.insert(key);
        pending = ::CorePairingManager::GetInstance().GetState().pendingLePairs.find(key) !=
                  ::CorePairingManager::GetInstance().GetState().pendingLePairs.end();
    }
    CancelLeWatchdog(key);
    if (!pending) {
        return;
    }
    // This callback runs on the GAP task. GAPIF_LePair blocks on the GAP task,
    // so calling it here returns BT_BAD_STATUS (-1001) and drops the pairing
    // even though the peer later completes SMP encryption. Continue on CONTROL.
    if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CONTROL, [address]() {
            StartLePairOnControl(address);
        })) {
        HILOGW("drop LE pair after ACL: control lane unavailable");
        {
            std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
            ::CorePairingManager::GetInstance().GetState().pendingLePairs.erase(key);
        }
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
    }
}

void CorePairingManager::OnLeAclDisconnected(const RawAddress &address)
{
    std::string key = CoreUtil::AddressKey(address);
    CancelLeWatchdog(key);
    ClearPeerIoCapability(address);
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
    ::CorePairingManager::GetInstance().GetState().leAclConnected.erase(key);
    ::CorePairingManager::GetInstance().GetState().pendingLePairs.erase(key);
}

size_t CorePairingManager::GetBondedDevices(RawAddress *devices, size_t maxDevices)
{
    if (devices == nullptr || maxDevices == 0) {
        return 0;
    }
    LoadPairedStore();
    std::set<std::string> addresses;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        for (const auto &entry : ::CorePairingManager::GetInstance().GetState().bondKeys) {
            addresses.insert(entry.first);
        }
        addresses.insert(
            ::CorePairingManager::GetInstance().GetState().pairedAddresses.begin(),
            ::CorePairingManager::GetInstance().GetState().pairedAddresses.end());
    }

    size_t count = 0;
    for (const auto &entry : addresses) {
        if (count >= maxDevices) {
            break;
        }
        if (entry.size() != RawAddress::kLength) {
            continue;
        }
        if (memcpy_s(devices[count].address, sizeof(devices[count].address), entry.data(), RawAddress::kLength) !=
            EOK) {
            HILOGE("fill bonded device address failed");
            continue;
        }
        count++;
    }
    return count;
}

void CorePairingManager::NotifyBondedDevices()
{
    LoadPairedStore();
    std::set<std::string> addresses;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        for (const auto &entry : ::CorePairingManager::GetInstance().GetState().bondKeys) {
            addresses.insert(entry.first);
        }
        addresses.insert(
            ::CorePairingManager::GetInstance().GetState().pairedAddresses.begin(),
            ::CorePairingManager::GetInstance().GetState().pairedAddresses.end());
    }

    std::vector<RawAddress> devices;
    for (const auto &entry : addresses) {
        if (entry.size() != RawAddress::kLength) {
            continue;
        }
        RawAddress address;
        if (memcpy_s(address.address, sizeof(address.address), entry.data(), RawAddress::kLength) != EOK) {
            HILOGE("fill notify bonded device address failed");
            continue;
        }
        devices.push_back(address);
    }
    for (const auto &address : devices) {
        NotifyBondState(BT_STATUS_SUCCESS, address, BT_BOND_STATE_BONDED);
    }
    HILOGI("notified bonded devices count=%{public}d", static_cast<int>(devices.size()));
}

int CorePairingManager::CreateBond(const RawAddress *bdAddr, int transport)
{
    if (bdAddr == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    std::string key = CoreUtil::AddressKey(*bdAddr);
    bool lePair = transport == BT_TRANSPORT_LE || ((transport <= 0) && IsLeAddress(key));

    // Pairing and Inquiry cannot reliably coexist on all controllers:
    // Create_Connection is rejected with 0x0C while Inquiry is still active.
    // Stop discovery, hold the discovery lock, then start authentication after
    // the controller has had time to leave Inquiry.
    ::CoreDiscoveryManager::SetPairingMode(true);
    ::CoreDiscoveryManager::Stop();

    int bondModeResult = GAPIF_SetBondableMode(1);
    HILOGI(
        "create bond set bondable ret=%{public}d transport=%{public}d le=%{public}d", bondModeResult, transport,
        lePair ? 1 : 0);
    NotifyBondState(BT_STATUS_SUCCESS, *bdAddr, BT_BOND_STATE_BONDING);

    if (lePair) {
        RequestLePair(*bdAddr);
        return BT_STATUS_SUCCESS;
    }

    RawAddress pairAddress = *bdAddr;
    if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CONTROL, [pairAddress]() {
            StartBrAuthentication(pairAddress);
        })) {
        HILOGW("drop BR bond request: control lane unavailable");
        NotifyBondState(BT_STATUS_FAIL, *bdAddr, BT_BOND_STATE_NONE);
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

int CorePairingManager::RemoveBond(const RawAddress *bdAddr)
{
    if (bdAddr == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    std::string key = CoreUtil::AddressKey(*bdAddr);
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        ::CorePairingManager::GetInstance().GetState().bondKeys.erase(key);
        ::CorePairingManager::GetInstance().GetState().bondStates.erase(key);
    }
    SaveBondStore();
    RemovePairedAddress(*bdAddr);
    ::CoreSdpDiscovery::OnUnpaired(*bdAddr);

    std::string removedName;
    if (::CoreDeviceStore::GetName(*bdAddr, removedName) && !removedName.empty()) {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        ::CorePairingManager::GetInstance().GetState().removedNames[CoreUtil::AddressKey(*bdAddr)] = removedName;
    }
    ::CoreDeviceStore::ForgetName(*bdAddr);

    std::array<uint8_t, bluetooth::btif::BTIF_DEVICE_ADDRESS_SIZE> storeAddress = {};
    if (memcpy_s(storeAddress.data(), storeAddress.size(), bdAddr->address, RawAddress::kLength) != EOK) {
        HILOGE("copy remove bond address failed");
        return BT_STATUS_FAIL;
    }
    ::CoreDeviceStore::Remove(storeAddress);

    HciDeleteStoredLinkKeyParam param = {};
    if (memcpy_s(param.bdAddr.raw, sizeof(param.bdAddr.raw), bdAddr->address, BD_ADDR_LENGTH) != EOK) {
        HILOGE("fill delete stored link key param failed");
        return BT_STATUS_PARM_INVALID;
    }
    param.deleteAllFlag = 0;
    HciCmd *cmd = HciAllocCmd(HCI_DELETE_STORED_LINK_KEY, &param, sizeof(param));
    if (cmd != nullptr) {
        (void)HciSendCmd(cmd);
    } else {
        HILOGE("remove bond: allocate delete stored link key command failed");
    }
    HILOGI("remove bond request");
    NotifyBondState(BT_STATUS_SUCCESS, *bdAddr, BT_BOND_STATE_NONE);
    return BT_STATUS_SUCCESS;
}

int CorePairingManager::CancelBond(const RawAddress *bdAddr)
{
    if (bdAddr == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    BtAddr address = CoreUtil::ToBtAddr(*bdAddr);
    std::string key = CoreUtil::AddressKey(*bdAddr);
    CancelLeWatchdog(key);
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        ::CorePairingManager::GetInstance().GetState().pendingLePairs.erase(key);
    }
    ::CoreDiscoveryManager::SetPairingMode(false);
    (void)GAPIF_CancelAuthenticationReq(&address);
    HILOGI("cancel bond request");
    NotifyBondState(BT_STATUS_SUCCESS, *bdAddr, BT_BOND_STATE_NONE);
    return BT_STATUS_SUCCESS;
}

int CorePairingManager::PinReply(const RawAddress *bdAddr, uint8_t accept, uint8_t pinLen, bt_pin_code_t *pinCode)
{
    if (bdAddr == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    BtAddr address = CoreUtil::ToBtAddr(*bdAddr);
    const uint8_t *code = (pinCode != nullptr) ? pinCode->pin : nullptr;
    int result = GAPIF_PinCodeRsp(&address, accept, code, pinLen);
    HILOGI("pin reply accept=%{public}d len=%{public}d ret=%{public}d", accept, pinLen, result);
    return result == BT_SUCCESS ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

int CorePairingManager::SspReply(const RawAddress *bdAddr, bt_ssp_variant_t variant, uint8_t accept, uint32_t passkey)
{
    if (bdAddr == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    BtAddr address = CoreUtil::ToBtAddr(*bdAddr);
    bool lePair = IsLeAddress(CoreUtil::AddressKey(*bdAddr));
    int result = BT_SUCCESS;
    switch (variant) {
        case BT_SSP_VARIANT_PASSKEY_CONFIRMATION:
        case BT_SSP_VARIANT_CONSENT:
            result = lePair ? GAPIF_LePairScUserConfirmRsp(&address, accept) : GAPIF_UserConfirmRsp(&address, accept);
            break;
        case BT_SSP_VARIANT_PASSKEY_ENTRY:
            result = lePair ? GAPIF_LePairPassKeyRsp(&address, accept, passkey)
                            : GAPIF_UserPasskeyRsp(&address, accept, passkey);
            break;
        case BT_SSP_VARIANT_PASSKEY_NOTIFICATION:
            result = BT_SUCCESS;
            break;
        default:
            result = BT_OPERATION_FAILED;
            break;
    }
    HILOGI("ssp reply variant=%{public}d accept=%{public}d ret=%{public}d", static_cast<int>(variant), accept, result);
    return result == BT_SUCCESS ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}
