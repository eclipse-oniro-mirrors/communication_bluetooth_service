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
#include "btif/core/core_pairing_manager_state.h"
#include "btif/profiles/gatt/gatt_common.h"

#include <fcntl.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <algorithm>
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
#include "btif/common/bt_log_addr.h"
#include "btif/core/core_ble_discovery.h"
#include "btif/core/core_callbacks.h"
#include "btif/core/core_device_store.h"
#include "btif/core/core_discovery_manager.h"
#include "btif/core/core_sdp_discovery.h"
#include "btif/core/core_util.h"
#include "btm.h"
#include "gap/gap_def.h"
#include "gap_le_if.h"
#include "hci/cmd/hci_cmd.h"
#include "hci/hci_def_controller_baseband_cmd.h"
#include "hci/hci_error.h"
#include "log.h"
#include "securec.h"
/* gap/gap_def.h maps LE_KEY_TYPE_* onto SMP_AUTH_FLAG_*: pull the smp constants
 * in explicitly instead of relying on a transitive include. */
#include "smp/smp.h"

namespace {

/* BondKeyInfo moved to core_pairing_manager.h (shared with the class). */

constexpr uint64_t BTIF_LE_CONNECT_TIMEOUT_MS = 8000;
constexpr uint64_t K_BR_AUTH_DELAY_MS = bluetooth::btif::kLeConnectStartDelayUs / 1000;

AlarmPtr MakeAlarm(const char *name)
{
    return AlarmPtr(AlarmCreate(name, false), AlarmDeleter());
}

/* Assemble one BTM LE paired-device entry from bond-store identity material.
 * Shared by the enable-time replay and the within-session pair-complete feed
 * so both build the identical device record. */
bool BuildBtmLePairedDevice(const uint8_t *addr, uint8_t addrType, const uint8_t *irk, size_t irkLen,
    const uint8_t *identityAddr, uint8_t identityAddrType, BtmLePairedDevice &device)
{
    device = {};
    if (memcpy_s(device.addr.addr, sizeof(device.addr.addr), addr, RawAddress::kLength) != EOK) {
        return false;
    }
    device.addr.type = addrType;
    if (memcpy_s(device.remoteIdentityResolvingKey.key, sizeof(device.remoteIdentityResolvingKey.key), irk,
            irkLen) != EOK ||
        memcpy_s(device.remoteIdentityAddress.addr, sizeof(device.remoteIdentityAddress.addr), identityAddr,
            RawAddress::kLength) != EOK) {
        return false;
    }
    device.remoteIdentityAddress.type = identityAddrType;
    return true;
}

void FillDeviceName(const RawAddress &address, bt_bdname_t &bdName)
{
    std::string deviceName;
    if (!::CoreDeviceStore::GetName(address, deviceName) || deviceName.empty()) {
        return;
    }
    size_t length = deviceName.size();
    if (length >= sizeof(bdName.name)) {
        length = sizeof(bdName.name) - 1;
    }
    if (memcpy_s(bdName.name, sizeof(bdName.name), deviceName.data(), length) != EOK) {
        return;
    }
    bdName.name[length] = '\0';
}

}  // namespace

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
    auto &state = ::CorePairingManager::GetInstance().GetState();
    if (state.pairedStoreLoaded.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> loadLock(state.storeLoadMutex);
    if (state.pairedStoreLoaded.load(std::memory_order_relaxed)) {
        return;
    }

    auto records = ::CoreDeviceStore::Snapshot();
    int count = 0;
    {
        std::lock_guard<std::mutex> lock(state.bondMutex);
        for (const auto &record : records) {
            if (record.paired) {
                state.pairedAddresses.insert(
                    std::string(reinterpret_cast<const char *>(record.address.data()), RawAddress::kLength));
                count++;
            }
        }
    }
    state.pairedStoreLoaded.store(true, std::memory_order_release);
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

/* Convert one persisted device-store record into a BondKeyInfo; returns false
 * when a key copy fails (the caller skips that record). */
static bool BuildBondKeyInfoFromRecord(const bluetooth::btif::DeviceStoreRecord &record, BondKeyInfo &info)
{
    if (memcpy_s(info.linkKey.data(), info.linkKey.size(), record.linkKey.data(), record.linkKey.size()) != EOK) {
        HILOGE("load bond store link key failed");
        return false;
    }
    info.keyType = record.keyType;
    info.hasIdentity = record.hasIdentity;
    if (record.hasIdentity) {
        if (memcpy_s(info.irk.data(), info.irk.size(), record.irk.data(), record.irk.size()) != EOK ||
            memcpy_s(info.identityAddr.data(), info.identityAddr.size(), record.identityAddr.data(),
                record.identityAddr.size()) != EOK) {
            HILOGE("load bond store identity failed");
            return false;
        }
        info.identityAddrType = record.identityAddrType;
    }
    if (record.addressType != 0) {
        info.hasPeerAddressType = true;
        info.peerAddressType = record.addressType;
    } else if (record.hasIdentity &&
               std::equal(record.address.begin(), record.address.end(), record.identityAddr.begin())) {
        /* Legacy store: identity equals the ACL address, reuse its type. */
        info.hasPeerAddressType = true;
        info.peerAddressType = record.identityAddrType;
        HILOGI("migrate legacy bond address type from identity type=%{public}d", record.identityAddrType);
    }
    info.hasEncParams = record.hasEncParams;
    info.ediv = record.ediv;
    info.rand = record.rand;
    info.bondedSeq = record.bondedSeq;
    info.authenticated = record.authenticated;
    return true;
}

void CorePairingManager::LoadBondStore()
{
    auto &state = ::CorePairingManager::GetInstance().GetState();
    if (state.bondStoreLoaded.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> loadLock(state.storeLoadMutex);
    if (state.bondStoreLoaded.load(std::memory_order_relaxed)) {
        return;
    }

    auto records = ::CoreDeviceStore::Snapshot();
    int count = 0;
    {
        std::lock_guard<std::mutex> lock(state.bondMutex);
        for (const auto &record : records) {
            if (!record.hasBond) {
                continue;
            }
            std::string key(reinterpret_cast<const char *>(record.address.data()), RawAddress::kLength);
            BondKeyInfo info;
            if (!BuildBondKeyInfoFromRecord(record, info)) {
                continue;
            }
            state.bondKeys[key] = info;
            if (record.bondedSeq >= state.nextBondedSeq) {
                state.nextBondedSeq = record.bondedSeq + 1;
            }
            count++;
        }
    }
    state.bondStoreLoaded.store(true, std::memory_order_release);
    HILOGI("bond store loaded count=%{public}d source=unified", count);
}

/* Same-session feed: a fresh bond must reach the BTM resolving list/FAL
 * immediately, not only after the next enable replay. Identity material that
 * was never distributed (hasIdentity false) leaves BTM without an entry. */
void FeedBtmBondOnPairComplete(const std::string &key)
{
    BtmLePairedDevice device;
    {
        auto &state = ::CorePairingManager::GetInstance().GetState();
        std::lock_guard<std::mutex> lock(state.bondMutex);
        if (key.size() != RawAddress::kLength) {
            return;
        }
        auto iter = state.bondKeys.find(key);
        if (iter == state.bondKeys.end() || !iter->second.hasIdentity) {
            return;
        }
        const BondKeyInfo &info = iter->second;
        uint8_t addrType = info.hasPeerAddressType ? info.peerAddressType : 0;
        if (!BuildBtmLePairedDevice(reinterpret_cast<const uint8_t *>(key.data()), addrType, info.irk.data(),
            info.irk.size(), info.identityAddr.data(), info.identityAddrType, device)) {
            return;
        }
    }
    BTM_AddLePairedDevice(&device);
    HILOGI("btm identity fed on pair complete");
}

/* Replay persisted LE identities into the BTM layer once the controller is
 * up: wakes the identity-keyed merge, the resolving list and the FAL paths
 * that all depended on a feed this store never had. */
void CorePairingManager::FeedBtmBondsOnEnable()
{
    LoadBondStore();
    auto records = ::CoreDeviceStore::Snapshot();
    /* MRU-first feed: the FAL capacity can drop the tail of the replay (board
     * capacity 3), and for an identity-rotating peer the most recently bonded
     * device is the one that can still be live - an overflow must sacrifice
     * the oldest bond, never the newest. Same shape as the peer stacks keeping
     * an explicit recency counter per device (MetadataDatabase
     * sCurrentConnectionNumber). Records without a seq (pre-upgrade files)
     * all compare equal and keep their stored order via the stable sort. */
    std::stable_sort(records.begin(), records.end(),
        [](const DeviceStoreRecord &a, const DeviceStoreRecord &b) { return a.bondedSeq > b.bondedSeq; });
    /* Records sharing one identity (re-bonded after an RPA rotation) must feed
     * only the newest bond: the merge in BTM_AddLePairedDevice overwrites the
     * paired block in feed order, so a stale duplicate would win last. The
     * dedup key must match the merge key exactly: BTM pairs records by the six
     * address bytes only (IsSameBtAddr), so folding the address type in here
     * would let same-address different-type stale records bypass the guard. */
    std::set<std::string> fedIdentities;
    int count = 0;
    for (const auto &record : records) {
        if (!record.hasBond || !record.hasIdentity) {
            continue;
        }
        std::string identityKey(reinterpret_cast<const char *>(record.identityAddr.data()), RawAddress::kLength);
        if (!fedIdentities.insert(identityKey).second) {
            continue;
        }
        BtmLePairedDevice device;
        if (!BuildBtmLePairedDevice(record.address.data(), record.addressType, record.irk.data(),
            record.irk.size(), record.identityAddr.data(), record.identityAddrType, device)) {
            continue;
        }
        BTM_AddLePairedDevice(&device);
        count++;
    }
    HILOGI("btm identity feed count=%{public}d of %{public}zu records", count, records.size());
}

namespace {

void UpdateExistingBondRecords(
    std::vector<bluetooth::btif::DeviceStoreRecord> &records, const std::map<std::string, BondKeyInfo> &bonds)
{
    for (auto &record : records) {
        std::string key(reinterpret_cast<const char *>(record.address.data()), RawAddress::kLength);
        auto iter = bonds.find(key);
        if (iter == bonds.end()) {
            record.hasBond = false;
            record.keyType = 0;
            record.linkKey.fill(0);
            record.authenticated = false;
            continue;
        }
        record.hasBond = true;
        record.keyType = iter->second.keyType;
        record.transport = (iter->second.keyType == BondKeyInfo::leOnlyKeyType) ?
            BT_TRANSPORT_LE : BT_TRANSPORT_BR_EDR;
        if (memcpy_s(record.linkKey.data(), record.linkKey.size(), iter->second.linkKey.data(),
            iter->second.linkKey.size()) != EOK) {
            HILOGE("copy stored link key failed");
            continue;
        }
        record.hasIdentity = iter->second.hasIdentity;
        if (iter->second.hasIdentity) {
            if (memcpy_s(record.irk.data(), record.irk.size(), iter->second.irk.data(), iter->second.irk.size()) !=
                EOK ||
                memcpy_s(record.identityAddr.data(), record.identityAddr.size(), iter->second.identityAddr.data(),
                    iter->second.identityAddr.size()) != EOK) {
                HILOGE("copy stored identity failed");
                continue;
            }
            record.identityAddrType = iter->second.identityAddrType;
        }
        if (iter->second.hasPeerAddressType) {
            record.addressType = iter->second.peerAddressType;
        }
        record.hasEncParams = iter->second.hasEncParams;
        record.ediv = iter->second.ediv;
        record.rand = iter->second.rand;
        record.bondedSeq = iter->second.bondedSeq;
        record.authenticated = iter->second.authenticated;
    }
}

} // namespace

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
        record.transport = (entry.second.keyType == BondKeyInfo::leOnlyKeyType) ?
            BT_TRANSPORT_LE : BT_TRANSPORT_BR_EDR;
        if (memcpy_s(record.linkKey.data(), record.linkKey.size(), entry.second.linkKey.data(),
            entry.second.linkKey.size()) != EOK) {
            HILOGE("copy bond store link key failed");
            continue;
        }
        record.hasIdentity = entry.second.hasIdentity;
        if (entry.second.hasIdentity) {
            if (memcpy_s(record.irk.data(), record.irk.size(), entry.second.irk.data(), entry.second.irk.size()) !=
                EOK ||
                memcpy_s(record.identityAddr.data(), record.identityAddr.size(), entry.second.identityAddr.data(),
                    entry.second.identityAddr.size()) != EOK) {
                HILOGE("copy bond store identity failed");
                continue;
            }
            record.identityAddrType = entry.second.identityAddrType;
        }
        if (entry.second.hasPeerAddressType) {
            record.addressType = entry.second.peerAddressType;
        }
        record.hasEncParams = entry.second.hasEncParams;
        record.ediv = entry.second.ediv;
        record.rand = entry.second.rand;
        record.bondedSeq = entry.second.bondedSeq;
        record.authenticated = entry.second.authenticated;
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
    HILOGD("save bond store, bond keys=%{public}zu", bonds.size());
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

/* Field-level merge of freshly distributed keys into an existing bond. A
 * re-pair may distribute only LTK or only IRK; fields not present in `update`
 * must be preserved. */
BondKeyInfo MergeBondKeys(const BondKeyInfo &base, const BondKeyInfo &update)
{
    BondKeyInfo merged = base;
    if (update.keyType != 0 || update.hasEncParams) {
        merged.linkKey = update.linkKey;
        merged.keyType = update.keyType;
        merged.authenticated = update.authenticated;
    }
    if (update.hasEncParams) {
        merged.hasEncParams = true;
        merged.ediv = update.ediv;
        merged.rand = update.rand;
    }
    if (update.hasIdentity) {
        merged.hasIdentity = true;
        merged.irk = update.irk;
        merged.identityAddr = update.identityAddr;
        merged.identityAddrType = update.identityAddrType;
    }
    if (update.hasPeerAddressType) {
        merged.hasPeerAddressType = true;
        merged.peerAddressType = update.peerAddressType;
    }
    return merged;
}

/* Only a successful pair/auth completion reaches here. Merge only the fields
 * this attempt actually distributed into the committed bond and persist
 * outside the lock. Every successful commit takes a fresh recency slot so a
 * re-pair moves the device to the MRU front (D-08). A generation of 0 means
 * "not tied to a specific attempt" (incoming pairing without CreateBond). */
bool CorePairingManager::CommitPendingBond(const std::string &key, uint32_t generation)
{
    auto &state = ::CorePairingManager::GetInstance().GetState();
    bool committed = false;
    {
        std::lock_guard<std::mutex> lock(state.bondMutex);
        auto iter = state.pendingBondKeys.find(key);
        auto attempt = state.attemptGeneration.find(key);
        bool stale = (generation != 0 &&
                      (attempt == state.attemptGeneration.end() || attempt->second != generation));
        if (!stale && iter != state.pendingBondKeys.end()) {
            BondKeyInfo info;
            auto existing = state.bondKeys.find(key);
            if (existing != state.bondKeys.end()) {
                info = MergeBondKeys(existing->second, iter->second);
            } else {
                info = iter->second;
            }
            /* Always refresh recency, including re-pairs. */
            info.bondedSeq = state.nextBondedSeq++;
            state.bondKeys[key] = std::move(info);
            state.pendingBondKeys.erase(iter);
            if (attempt != state.attemptGeneration.end()) {
                state.committedGeneration[key] = attempt->second;
            }
            committed = true;
        }
        /* Only the matching attempt may clear its generation. */
        if (!stale || generation == 0) {
            state.attemptGeneration.erase(key);
            if (state.currentAttempt.active && state.currentAttempt.addressKey == key) {
                state.currentAttempt = PairAttemptContext();
            }
        }
    }
    if (committed) {
        SaveBondStore();
    }
    return committed;
}

/* Failure/cancel must drop only the attempt's uncommitted keys; any previously
 * bonded key material stays intact. Only a matching generation may clear the
 * current attempt, so a stale failure cannot abort a newer retry (D-06). */
void AbortPairingAttempt(const std::string &key, uint32_t generation = 0)
{
    auto &state = ::CorePairingManager::GetInstance().GetState();
    std::lock_guard<std::mutex> lock(state.bondMutex);
    state.pendingBondKeys.erase(key);
    auto attempt = state.attemptGeneration.find(key);
    if (generation == 0 || attempt == state.attemptGeneration.end() || attempt->second == generation) {
        state.attemptGeneration.erase(key);
    }
    if (state.currentAttempt.active && state.currentAttempt.addressKey == key) {
        state.currentAttempt = PairAttemptContext();
    }
}

/* Ownership of an async key/auth callback relative to the recorded attempts.
 * INCOMING: the key has no attempt record, or only an already-committed
 *           historical record -- a remote-initiated pairing (or re-pairing),
 *           which must still be committed/reported (generation 0 is valid for
 *           it), even while an attempt on another device is in flight.
 * STALE   : the key has an attempt record but it is not the active one (a
 *           different address/transport is active, or the attempt is already
 *           finished) -- this callback is late and must be ignored.
 * MATCH   : belongs to the active attempt; `generation` carries its id. */
enum class AttemptOwnership { INCOMING, STALE, MATCH };

AttemptOwnership ClassifyAttempt(const std::string &key, uint8_t transport, uint32_t &generation)
{
    auto &state = ::CorePairingManager::GetInstance().GetState();
    std::lock_guard<std::mutex> lock(state.bondMutex);
    generation = 0;
    auto attempt = state.attemptGeneration.find(key);
    if (attempt == state.attemptGeneration.end()) {
        return AttemptOwnership::INCOMING;
    }
    generation = attempt->second;
    if (!state.currentAttempt.active) {
        /* An incoming pairing commits through the link-key path and leaves its
         * synthesized record behind; a later remote-initiated re-pairing must
         * still be accepted, never vetoed by the stale record.
         * Bluetooth Spec Vol 3, Part C, 5.1.4: "The remote device may initiate
         * security during or after link establishment." */
        auto committed = state.committedGeneration.find(key);
        if (committed != state.committedGeneration.end() && committed->second == generation) {
            generation = 0;
            return AttemptOwnership::INCOMING;
        }
        return AttemptOwnership::STALE;
    }
    if (state.currentAttempt.addressKey != key || state.currentAttempt.transport != transport) {
        return AttemptOwnership::STALE;
    }
    return AttemptOwnership::MATCH;
}

/* A link key delivered in this attempt already published BONDED; a late
 * non-success Authentication Complete must not flip it back to NONE. */
bool IsAttemptCommitted(const std::string &key)
{
    auto &state = ::CorePairingManager::GetInstance().GetState();
    std::lock_guard<std::mutex> lock(state.bondMutex);
    auto attempt = state.attemptGeneration.find(key);
    if (attempt == state.attemptGeneration.end()) {
        return false;
    }
    auto committed = state.committedGeneration.find(key);
    return committed != state.committedGeneration.end() && committed->second == attempt->second;
}

/* True once any bond was committed for this key. A failure completion arriving
 * after the commit only reports the authentication outcome; it must not abort
 * the committed bond nor publish a BOND_STATE_NONE for an already bonded peer.
 * Bluetooth Spec Vol 4, Part E, 7.7.6: "The HCI_Authentication_Complete event
 * occurs when authentication has been completed for the specified connection." */
bool HasCommittedBond(const std::string &key)
{
    auto &state = ::CorePairingManager::GetInstance().GetState();
    std::lock_guard<std::mutex> lock(state.bondMutex);
    return state.committedGeneration.find(key) != state.committedGeneration.end();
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
    bool isLeAddress = IsLeAddress(CoreUtil::AddressKey(address));
    if (isLeAddress) {
        /* Publish HOGP UUIDs before BONDED so Settings sees the HID profile. */
        ::CoreBleDiscovery::PublishBondedHidUuids(address);
    }
    if (!NotifyBondState(BT_STATUS_SUCCESS, address, BT_BOND_STATE_BONDED)) {
        return;
    }
    // SDP_ServiceSearchAttribute blocks waiting for the SDP task. Keep it off
    // the GAP task, and only run it once when BONDED is published. LE devices
    // do not publish BR/EDR SDP profiles.
    if (isLeAddress) {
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
    /* High-frequency path: a timed-out attempt must give its slot back. */
    AbortPairingAttempt(key);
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
        /* Return the attempt slot: without this the busy gate in
         * TryBeginBondAttempt refuses every later bond until BT off/on. */
        AbortPairingAttempt(key);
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
        AbortPairingAttempt(key);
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
        AbortPairingAttempt(key);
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
        AbortPairingAttempt(CoreUtil::AddressKey(address));
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
    }
}

void CorePairingManager::StartBrAuthenticationNow(const RawAddress &address)
{
    if (!::CoreDiscoveryManager::IsPairingMode()) {
        // Report failure so the service does not stay in BONDING forever.
        HILOGW("BR authentication skipped: pairing mode not set");
        AbortPairingAttempt(CoreUtil::AddressKey(address));
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
        return;
    }
    BtAddr btAddr = CoreUtil::ToBtAddr(address);
    int result = GAPIF_AuthenticationReq(&btAddr);
    HILOGI("create BR bond request result=%{public}d", result);
    if (result != BT_SUCCESS && result != BT_ALREADY) {
        AbortPairingAttempt(CoreUtil::AddressKey(address));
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
    uint32_t generation = 0;
    AttemptOwnership ownership = ClassifyAttempt(key, BT_TRANSPORT_LE, generation);
    if (ownership == AttemptOwnership::STALE) {
        HILOGW("LE pair complete for stale attempt, ignore");
        return;
    }
    /* INCOMING and MATCH both proceed: incoming pairing has generation 0 and
     * must still commit; MATCH uses its real generation for the two-phase gate. */
    if (result == BT_SUCCESS) {
        {
            /* Persist authentication verdict for encryption-key answers. */
            auto &state = ::CorePairingManager::GetInstance().GetState();
            std::lock_guard<std::mutex> lock(state.bondMutex);
            auto iter = state.pendingBondKeys.find(key);
            if (iter != state.pendingBondKeys.end()) {
                iter->second.authenticated = (keyType == LE_KEY_TYPE_AUTHENTICATION);
            }
        }
        if (CommitPendingBond(key, generation)) {
            FeedBtmBondOnPairComplete(key);
        }
        PublishBonded(address);
    } else {
        /* A failure completion landing after the bond was committed is late;
         * it must not abort the committed bond nor publish BOND_STATE_NONE. */
        if (ownership == AttemptOwnership::INCOMING && HasCommittedBond(key)) {
            HILOGW("LE pair complete failure after committed bond, ignore");
            return;
        }
        AbortPairingAttempt(key, generation);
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

/* Snapshot the local pair-feature policy pushed via SetLePairFeaturePolicy,
 * then apply the per-device SC hook. The defaults keep the historical NoIO
 * behaviour until the adapter layer configures a policy. */
void CorePairingManager::LoadLocalPairFeature(uint8_t &ioCapability, uint32_t &authReq,
    uint8_t &initKeyDis, uint8_t &respKeyDis, const BtAddr *addr)
{
    bool (*scDisableHook)(const RawAddress &) = nullptr;
    {
        auto &state = ::CorePairingManager::GetInstance().GetState();
        std::lock_guard<std::mutex> lock(state.bondMutex);
        if (state.localIoCapabilityValid) {
            ioCapability = state.localIoCapability;
            authReq = state.requestedAuthReq;
            initKeyDis = state.pairInitKeyDis;
            respKeyDis = state.pairRespKeyDis;
        }
        scDisableHook = state.leScDisableHook;
    }
    if (scDisableHook != nullptr && scDisableHook(CoreUtil::ToRawAddress(*addr))) {
        authReq &= ~static_cast<uint32_t>(GAP_LE_AUTH_REQ_BIT_SC);
    }
}

/* MITM with NoIO and no OOB data would be advertised as an unattainable
 * requirement: abort instead of downgrading it silently. Cancel is posted
 * outside the GAP callback to avoid re-entering the SMP state machine. */
bool CorePairingManager::RejectUnreachableMitm(const BtAddr *addr, uint32_t authReq, uint8_t ioCapability)
{
    /* NoIO has no MITM path at all: OOB data is not supported by this stack
     * (the legacy oobDataFlag leg was a dead condition - the flag was
     * hardcoded NOT_PRESENT), so MITM requested with NoIO can never be
     * satisfied and the pair is rejected up front. */
    if ((authReq & GAP_LE_AUTH_REQ_BIT_MITM) == 0 || ioCapability != GAP_IO_NOINPUTNOOUTPUT) {
        return false;
    }
    HILOGW("reject LE pair: MITM requested with NoIO and no OOB");
    RawAddress rejectAddress = CoreUtil::ToRawAddress(*addr);
    (void)bluetooth::btif::TaskScheduler::Post(
        bluetooth::btif::BtifTaskLane::CONTROL, [rejectAddress]() {
            BtAddr reject = CoreUtil::ToBtAddr(rejectAddress);
            (void)GAPIF_LeCancelPair(&reject);
            NotifyBondState(BT_STATUS_FAIL, rejectAddress, BT_BOND_STATE_NONE);
        });
    return true;
}

void CorePairingManager::OnLePairFeatureReq(const BtAddr *addr, bool localPair, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)localPair;
    (void)context;
    if (addr == nullptr) {
        return;
    }
    /* Supply the local feature set so GAP can send the Pairing Request/Response.
     * This callback is the sole pair-feature answerer. */
    uint8_t ioCapability = GAP_IO_NOINPUTNOOUTPUT;
    uint32_t authReq = GAP_LE_AUTH_REQ_BONDING | GAP_LE_AUTH_REQ_BIT_SC;
    uint8_t initKeyDis = GAP_LE_KEY_DIST_ENC_KEY | GAP_LE_KEY_DIST_ID_KEY;
    uint8_t respKeyDis = GAP_LE_KEY_DIST_ENC_KEY | GAP_LE_KEY_DIST_ID_KEY;
    LoadLocalPairFeature(ioCapability, authReq, initKeyDis, respKeyDis, addr);
    if (RejectUnreachableMitm(addr, authReq, ioCapability)) {
        return;
    }
    uint8_t oobDataFlag = GAP_LE_OOB_DATA_NOT_PRESENT;
    if (ioCapability == GAP_IO_NOINPUTNOOUTPUT && oobDataFlag == GAP_LE_OOB_DATA_NOT_PRESENT) {
        authReq &= ~static_cast<uint32_t>(GAP_LE_AUTH_REQ_BIT_MITM);
    }
    GapLePairFeature feature = {};
    feature.ioCapability = ioCapability;
    feature.oobDataFlag = oobDataFlag;
    feature.authReq = static_cast<uint8_t>(authReq);
    feature.maxEncKeySize = GAP_ENC_KEY_MAX_SIZE;
    feature.initKeyDis = initKeyDis;
    feature.respKeyDis = respKeyDis;
    (void)GAPIF_LePairFeatureRsp(addr, feature);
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
        FillDeviceName(address, name);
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
    HILOGW("reject LE numeric comparison: no SSP request handler registered addr=%{public}s",
        bluetooth::btif::GetEncryptAddrCStr(address.ToString()));
    (void)GAPIF_LePairScUserConfirmRsp(addr, 0);
}

// Merge the notified LTK/IRK material into the pending bond record. Returns
// false when a key copy fails; fields already written stay as-is on failure.
static bool FillNotifiedBondKeys(const LePairedKeys &keys, BondKeyInfo &info)
{
    bool valid = true;
    if (keys.remoteEncKey != nullptr) {
        if (memcpy_s(info.linkKey.data(), info.linkKey.size(), keys.remoteEncKey->ltk, GAP_LTK_SIZE) != EOK) {
            HILOGE("store notified ltk failed");
            valid = false;
        } else {
            info.keyType = BondKeyInfo::leOnlyKeyType;
            info.rand = keys.remoteEncKey->rand;
            info.ediv = keys.remoteEncKey->ediv;
            info.hasEncParams = true;
        }
    }
    if (valid && keys.remoteIdKey != nullptr) {
        if (memcpy_s(info.irk.data(), info.irk.size(), keys.remoteIdKey->irk, GAP_IRK_SIZE) != EOK ||
            memcpy_s(info.identityAddr.data(), info.identityAddr.size(), keys.remoteIdKey->identityAddr.addr,
                RawAddress::kLength) != EOK) {
            HILOGE("store notified identity failed");
            valid = false;
        } else {
            info.identityAddrType = keys.remoteIdKey->identityAddr.type;
            info.hasIdentity = true;
        }
    }
    return valid;
}

void CorePairingManager::OnLePairKeyNotify(const BtAddr *addr, LePairedKeys keys, void *context)
{
    PairingCallbackGuard guard;
    if (!guard) {
        return;
    }
    (void)context;
    if (addr == nullptr) {
        return;
    }
    HILOGI("LE pair key notified addr=%{public}s",
        bluetooth::btif::GetEncryptAddrCStr(CoreUtil::ToRawAddress(*addr).ToString()));
    /* Keep the peer LTK and identity material so an RPA-rotating peer stays
     * recognisable after reboot; keys stay pending until OnLePairComplete(). */
    if (keys.remoteEncKey == nullptr && keys.remoteIdKey == nullptr) {
        return;
    }
    RawAddress address = CoreUtil::ToRawAddress(*addr);
    std::string key = CoreUtil::AddressKey(address);
    bool stored = false;
    {
        auto &state = ::CorePairingManager::GetInstance().GetState();
        std::lock_guard<std::mutex> lock(state.bondMutex);
        BondKeyInfo info;
        auto iter = state.pendingBondKeys.find(key);
        if (iter != state.pendingBondKeys.end()) {
            info = iter->second;
        }
        if (FillNotifiedBondKeys(keys, info)) {
            info.hasPeerAddressType = true;
            info.peerAddressType = addr->type;
            state.pendingBondKeys[key] = std::move(info);
            stored = true;
        }
    }
    if (stored) {
        HILOGI("LE pair key pending addr=%{public}s",
            bluetooth::btif::GetEncryptAddrCStr(address.ToString()));
    }
}

void OnLeEncryptionComplete(uint8_t status, const BtAddr *addr, void *context)
{
    (void)context;
    const char *anonAddr = addr == nullptr ? "null" : BtLogAnonAddr(CoreUtil::ToRawAddress(*addr).ToString()).c_str();
    if (status == 0) {
        HILOGI("LE encryption complete status=0x%{public}02x addr=%{public}s", status, anonAddr);
    } else {
        HILOGE("LE encryption complete status=0x%{public}02x addr=%{public}s", status, anonAddr);
    }
}

/* Answer a local encryption key (LTK) request on the slave side. With Secure
 * Connections both sides derive the same LTK and the peer-distributed copy is
 * already persisted (see OnLePairKeyNotify), so a zero rand/EDIV (SC) request
 * is served from the bond store; only a legacy (non-zero rand/EDIV) request
 * stays declined until the local ENC_KEY is persisted. */
/* Bluetooth Spec Vol 3, Part H, 2.4.4: with LE Secure Connections both EDiv
 * and Rand are set to zero. */
void OnLeLocalEncryptionKeyReq(const BtAddr *addr, uint64_t rand, uint16_t ediv, void *context)
{
    (void)context;
    if (addr == nullptr) {
        return;
    }
    RawAddress address = CoreUtil::ToRawAddress(*addr);
    if (rand == 0 && ediv == 0) {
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
        LeEncKey encKey = {};
        uint8_t accept = GAP_NOT_ACCEPT;
        uint8_t keyType = LE_KEY_TYPE_UNAUTHENTICATION;
        if (found && info.hasEncParams) {
            if (memcpy_s(encKey.ltk, sizeof(encKey.ltk), info.linkKey.data(), info.linkKey.size()) == EOK) {
                encKey.rand = info.rand;
                encKey.ediv = info.ediv;
                encKey.keySize = info.linkKey.size();
                accept = GAP_ACCEPT;
                keyType = info.authenticated ? LE_KEY_TYPE_AUTHENTICATION : LE_KEY_TYPE_UNAUTHENTICATION;
            }
        }
        HILOGI("LE local enc key req addr=%{public}s accept=%{public}u",
            BtLogAnonAddr(address.ToString()).c_str(), accept);
        (void)GAPIF_LeLocalEncryptionKeyRsp(addr, accept, encKey, keyType);
        return;
    }
    HILOGI("LE local enc key req declined (legacy local key not stored) addr=%{public}s",
        BtLogAnonAddr(address.ToString()).c_str());
    (void)GAPIF_LeLocalEncryptionKeyRsp(addr, GAP_NOT_ACCEPT, {}, LE_KEY_TYPE_UNAUTHENTICATION);
}

/* Answer the peer-LTK lookup from the persisted bond store. Without a
 * registered handler the gap layer declines every request, so a rebooted
 * stack could never re-establish encryption with a bonded peer. */
void OnLeRemoteEncryptionKeyReq(const BtAddr *addr, void *context)
{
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
    LeEncKey encKey = {};
    uint8_t accept = GAP_NOT_ACCEPT;
    uint8_t keyType = LE_KEY_TYPE_UNAUTHENTICATION;
    if (found && info.hasEncParams) {
        if (memcpy_s(encKey.ltk, sizeof(encKey.ltk), info.linkKey.data(), info.linkKey.size()) == EOK) {
            encKey.rand = info.rand;
            encKey.ediv = info.ediv;
            encKey.keySize = info.linkKey.size();
            accept = GAP_ACCEPT;
            /* keyType is the gap auth-flag domain: report the pairing's real
             * authentication verdict so an authenticated bond is not downgraded. */
            keyType = info.authenticated ? LE_KEY_TYPE_AUTHENTICATION : LE_KEY_TYPE_UNAUTHENTICATION;
        }
    }
    HILOGI("LE remote enc key req addr=%{public}s accept=%{public}u",
        BtLogAnonAddr(address.ToString()).c_str(), accept);
    (void)GAPIF_LeRemoteEncryptionKeyRsp(addr, accept, encKey, keyType);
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
        FillDeviceName(address, name);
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
        FillDeviceName(address, name);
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
        FillDeviceName(address, name);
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
        FillDeviceName(address, name);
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
    std::string key = CoreUtil::AddressKey(address);
    uint32_t classificationGeneration = 0;
    if (ClassifyAttempt(key, BT_TRANSPORT_BR_EDR, classificationGeneration) == AttemptOwnership::STALE) {
        /* A link key from a cancelled/other-device attempt must not overwrite
         * the committed bond of the current attempt (D-06). */
        HILOGW("link key notification for stale attempt, ignore");
        return;
    }
    {
        auto &state = ::CorePairingManager::GetInstance().GetState();
        std::lock_guard<std::mutex> lock(state.bondMutex);
        auto &info = state.bondKeys[key];
        if (info.bondedSeq == 0) {
            info.bondedSeq = state.nextBondedSeq++;
        }
        if (memcpy_s(info.linkKey.data(), info.linkKey.size(), linkKey, GAP_LINKKEY_SIZE) != EOK) {
            HILOGE("store notified link key failed");
            return;
        }
        info.keyType = keyType;
        if (state.attemptGeneration.find(key) == state.attemptGeneration.end()) {
            uint32_t generation = state.nextAuthGeneration++;
            state.attemptGeneration[key] = generation;
            state.bondTransport[key] = BT_TRANSPORT_BR_EDR;
        }
        state.committedGeneration[key] = state.attemptGeneration[key];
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
    std::string key = CoreUtil::AddressKey(address);
    HILOGI("pair authentication complete status=0x%{public}02x", status);
    /* Transport comes from the recorded bond attempt, never from the sticky
     * leAddresses set: a dual-mode peer paired over LE first keeps its LE mark
     * there and would otherwise misclassify a later BR/EDR auth complete. */
    uint8_t transport = BT_TRANSPORT_BR_EDR;
    {
        auto &state = ::CorePairingManager::GetInstance().GetState();
        std::lock_guard<std::mutex> lock(state.bondMutex);
        auto iter = state.bondTransport.find(key);
        if (iter != state.bondTransport.end()) {
            transport = iter->second;
        }
    }
    uint32_t generation = 0;
    AttemptOwnership ownership = ClassifyAttempt(key, transport, generation);
    if (ownership == AttemptOwnership::STALE) {
        HILOGW("auth complete for stale attempt, ignore");
        return;
    }
    if (status == HCI_SUCCESS) {
        (void)CommitPendingBond(key, generation);
        PublishBonded(address);
        return;
    }
    /* Only a link key delivered in this generation may suppress the failure
     * report (OCR-23). INCOMING (generation 0) keeps the original failure
     * reporting so remote-initiated pairing failures are not swallowed --
     * unless a bond was already committed for this key, in which case the
     * failure completion is late and the committed bond must stand. */
    if ((ownership == AttemptOwnership::MATCH && IsAttemptCommitted(key)) ||
        (ownership == AttemptOwnership::INCOMING && HasCommittedBond(key))) {
        HILOGI("ignore late auth failure after link key published");
    } else {
        AbortPairingAttempt(key, generation);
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
    if (status != HCI_SUCCESS && !IsAttemptCommitted(CoreUtil::AddressKey(address))) {
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
    }
    ClearPeerIoCapability(address);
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

/* Same-device in-flight predicate: the key is waiting for its LE pair start
 * or is already reported BONDING. Caller must hold bondMutex. */
static bool SameKeyInFlight(const CorePairingManager::State &state, const std::string &key)
{
    if (state.pendingLePairs.find(key) != state.pendingLePairs.end()) {
        return true;
    }
    auto it = state.bondStates.find(key);
    return it != state.bondStates.end() && it->second == BT_BOND_STATE_BONDING;
}

/* IsPairingInProgress minus the given key (a same-key in-flight attempt is
 * handled by the SAME_KEY_IN_FLIGHT path, not as busy). Caller must hold
 * bondMutex - bondMutex is non-recursive, so this Locked variant never
 * self-locks. */
static bool IsPairingInProgressExceptLocked(const std::string &key)
{
    auto &state = ::CorePairingManager::GetInstance().GetState();
    for (const auto &entry : state.pendingLePairs) {
        if (entry != key) {
            return true;
        }
    }
    for (const auto &entry : state.bondStates) {
        if (entry.first != key && entry.second == BT_BOND_STATE_BONDING) {
            return true;
        }
    }
    return false;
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
    HILOGE("LE ACL connected addr=%{public}s", BtLogAnonAddr(address.ToString()).c_str());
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
        AbortPairingAttempt(key);
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
    }
}

void CorePairingManager::OnLeAclDisconnected(const RawAddress &address)
{
    HILOGE("LE ACL disconnected addr=%{public}s", BtLogAnonAddr(address.ToString()).c_str());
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
    return CorePairingCreateBond(bdAddr, transport);
}

/* BT-off reset (BlueZ adapter_stop-style explicit teardown): stranded BONDING
 * states would permanently refuse every later bond through the busy gate in
 * TryBeginBondAttempt, and a stranded generation makes a post-reboot inbound
 * re-pair of the same key classify as STALE. */
void CorePairingManager::ResetStateOnBtOff()
{
    std::vector<std::string> stranded;
    {
        std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
        for (const auto &entry : ::CorePairingManager::GetInstance().GetState().bondStates) {
            if (entry.second == BT_BOND_STATE_BONDING) {
                stranded.push_back(entry.first);
            }
        }
        ::CorePairingManager::GetInstance().GetState().pendingLePairs.clear();
        ::CorePairingManager::GetInstance().GetState().attemptGeneration.clear();
        ::CorePairingManager::GetInstance().GetState().currentAttempt = PairAttemptContext();
    }
    /* NotifyBondState writes NONE itself and dedups a same-state report, so it
     * must run outside the lock and must not be preceded by pre-setting NONE. */
    for (const auto &key : stranded) {
        if (key.size() != RawAddress::kLength) {
            continue;
        }
        RawAddress address = {};
        if (memcpy_s(address.address, sizeof(address.address), key.data(), RawAddress::kLength) != EOK) {
            continue;
        }
        NotifyBondState(BT_STATUS_FAIL, address, BT_BOND_STATE_NONE);
    }
}

/* Already-bonded LE device: a fresh pair would only restart SMP and the peer may
 * mint a new identity; report bonded asynchronously so the service layer arms
 * its paired-state connect chain before the report lands. */
bool CorePairingManager::ReportBondedLeDevice(const RawAddress *bdAddr)
{
    BtAddr btAddr = CoreUtil::ToBtAddr(*bdAddr);
    if (!BtmIsLeBondedDevice(&btAddr)) {
        return false;
    }
    HILOGI("create bond on bonded LE device, report bonded async addr=%{public}s",
        BtLogAnonAddr(bdAddr->ToString()).c_str());
    RawAddress reportAddress = *bdAddr;
    if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CONTROL,
        [reportAddress]() {
            NotifyBondState(BT_STATUS_SUCCESS, reportAddress, BT_BOND_STATE_BONDED);
        })) {
        NotifyBondState(BT_STATUS_SUCCESS, *bdAddr, BT_BOND_STATE_BONDED);
    }
    return true;
}

// Start a fresh generation before any GAP callback can fire so late events
// from an earlier attempt cannot commit into this bond. The entry gate is
// inside this single locked scope (CreateBond runs on the IPC caller thread;
// a separate check-then-set would be TOCTOU). A concurrent different-device
// bond is refused with BUSY_OTHER_KEY; a same-device in-flight attempt is
// acknowledged with SAME_KEY_IN_FLIGHT - re-arming would erase the keys the
// in-flight attempt already collected and let a late failure event of attempt
// A tear down attempt B by A's generation.
BondAttemptStart CorePairingManager::TryBeginBondAttempt(const std::string &key, bool lePair)
{
    auto &state = ::CorePairingManager::GetInstance().GetState();
    std::lock_guard<std::mutex> lock(state.bondMutex);
    if (SameKeyInFlight(state, key)) {
        return BondAttemptStart::SAME_KEY_IN_FLIGHT;
    }
    if (IsPairingInProgressExceptLocked(key)) {
        return BondAttemptStart::BUSY_OTHER_KEY;
    }
    uint32_t generation = state.nextAuthGeneration++;
    state.attemptGeneration[key] = generation;
    uint8_t bondTransport = lePair ? BT_TRANSPORT_LE : BT_TRANSPORT_BR_EDR;
    state.bondTransport[key] = bondTransport;
    state.currentAttempt = {key, bondTransport, true};
    state.pendingBondKeys.erase(key);
    return BondAttemptStart::STARTED;
}

/* Pairing and Inquiry cannot reliably coexist: Create_Connection is rejected
 * with 0x0C while Inquiry is active, so stop discovery before pairing. */
void CorePairingManager::EnterBondingState(const RawAddress *bdAddr, int transport, bool lePair)
{
    ::CoreDiscoveryManager::SetPairingMode(true);
    ::CoreDiscoveryManager::Stop();
    int bondModeResult = GAPIF_SetBondableMode(1);
    HILOGI("create bond set bondable ret=%{public}d transport=%{public}d le=%{public}d",
        bondModeResult, transport, lePair ? 1 : 0);
    /* GAPIF_SetBondableMode covers BR/EDR only; without the LE bond mode the
     * pair feature reply strips the bonding bit and no LTK is stored. */
    (void)GAPIF_LeSetBondMode(GAP_BONDABLE_MODE);
    NotifyBondState(BT_STATUS_SUCCESS, *bdAddr, BT_BOND_STATE_BONDING);
}

int CorePairingManager::QueueBrBondAuthentication(const RawAddress *bdAddr)
{
    RawAddress pairAddress = *bdAddr;
    if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CONTROL, [pairAddress]() {
            StartBrAuthentication(pairAddress);
        })) {
        HILOGW("drop BR bond request: control lane unavailable");
        AbortPairingAttempt(CoreUtil::AddressKey(*bdAddr));
        NotifyBondState(BT_STATUS_FAIL, *bdAddr, BT_BOND_STATE_NONE);
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

int CorePairingManager::RemoveBond(const RawAddress *bdAddr)
{
    return CorePairingRemoveBond(bdAddr);
}
// Drop all in-memory bond state for the address; runs under bondMutex.
void CorePairingManager::EraseBondKeyState(const std::string &key, bool &leBond, uint8_t &addressType)
{
    auto &state = ::CorePairingManager::GetInstance().GetState();
    std::lock_guard<std::mutex> lock(state.bondMutex);
    auto iter = state.bondKeys.find(key);
    if (iter != state.bondKeys.end()) {
        leBond = iter->second.keyType == BondKeyInfo::leOnlyKeyType || iter->second.hasIdentity;
        if (iter->second.hasPeerAddressType) {
            addressType = iter->second.peerAddressType;
        }
    } else {
        leBond = state.leAddresses.find(key) != state.leAddresses.end();
    }
    auto typeIter = state.leAddressTypes.find(key);
    if (typeIter != state.leAddressTypes.end() &&
        (iter == state.bondKeys.end() || !iter->second.hasPeerAddressType)) {
        addressType = typeIter->second;
    }
    state.bondKeys.erase(key);
    state.pendingBondKeys.erase(key);
    state.bondStates.erase(key);
    state.attemptGeneration.erase(key);
    state.committedGeneration.erase(key);
    state.bondTransport.erase(key);
}

int CorePairingManager::QueueDeleteStoredLinkKey(const RawAddress *bdAddr)
{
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

int CorePairingManager::CorePairingCreateBond(const RawAddress *bdAddr, int transport)
{
    if (bdAddr == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    std::string key = CoreUtil::AddressKey(*bdAddr);
    bool lePair = transport == BT_TRANSPORT_LE || ((transport <= 0) && IsLeAddress(key));
    if (lePair && ReportBondedLeDevice(bdAddr)) {
        return BT_STATUS_SUCCESS;
    }
    BondAttemptStart started = TryBeginBondAttempt(key, lePair);
    if (started == BondAttemptStart::BUSY_OTHER_KEY) {
        HILOGW("create bond rejected: another pairing in progress");
        return BT_STATUS_BUSY;
    }
    if (started == BondAttemptStart::SAME_KEY_IN_FLIGHT) {
        /* Pure "already started" acknowledgement: the in-flight attempt's own
         * event stream already reports BONDING and the final result to this
         * address, so nothing is re-armed and nothing is re-notified. */
        return BT_STATUS_SUCCESS;
    }
    EnterBondingState(bdAddr, transport, lePair);
    if (lePair) {
        RequestLePair(*bdAddr);
        return BT_STATUS_SUCCESS;
    }
    return QueueBrBondAuthentication(bdAddr);
}


int CorePairingManager::CorePairingRemoveBond(const RawAddress *bdAddr)
{
    if (bdAddr == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    std::string key = CoreUtil::AddressKey(*bdAddr);
    bool leBond = false;
    uint8_t addressType = BT_PUBLIC_DEVICE_ADDRESS;
    /* Controller-side resolving/FAL state is cleared on this path too; BTM
     * removal is idempotent and must run after bondMutex is released. */
    EraseBondKeyState(key, leBond, addressType);
    if (leBond) {
        BtAddr btAddr = CoreUtil::ToBtAddr(*bdAddr);
        btAddr.type = addressType;
        BTM_RemoveLePairedDevice(&btAddr);
    }
    /* The peer address type registry exists for post-bond GATT connects; it
     * must not outlive the bond it was populated from. */
    BtifStorageEraseRemoteAddrType(*bdAddr);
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
    return QueueDeleteStoredLinkKey(bdAddr);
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
    AbortPairingAttempt(key);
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

void CorePairingManager::RegisterLeScDisableHook(bool (*hook)(const RawAddress &address))
{
    auto &state = GetInstance().GetState();
    std::lock_guard<std::mutex> lock(state.bondMutex);
    state.leScDisableHook = hook;
}

void CorePairingManager::SetLePairFeaturePolicy(const LePairFeaturePolicy &policy)
{
    auto &state = GetInstance().GetState();
    std::lock_guard<std::mutex> lock(state.bondMutex);
    state.localIoCapability = policy.ioCapability;
    state.requestedAuthReq = policy.authReq;
    state.pairInitKeyDis = policy.initKeyDis;
    state.pairRespKeyDis = policy.respKeyDis;
    state.localIoCapabilityValid = true;
    state.localIoPolicyGeneration++;
    HILOGI("set LE pair-feature policy io=%{public}d authReq=0x%{public}x",
        policy.ioCapability, policy.authReq);
}

CorePairingManager::LeIoCapabilityState CorePairingManager::SetLeIoCapability(uint8_t ioCapability)
{
    auto &state = GetInstance().GetState();
    std::lock_guard<std::mutex> lock(state.bondMutex);
    state.localIoCapability = ioCapability;
    state.localIoCapabilityValid = true;
    state.localIoPolicyGeneration++;
    LeIoCapabilityState out {};
    out.ioCapability = state.localIoCapability;
    out.valid = state.localIoCapabilityValid;
    out.generation = state.localIoPolicyGeneration;
    HILOGI("set LE io capability=%{public}u", ioCapability);
    return out;
}

CorePairingManager::LeIoCapabilityState CorePairingManager::GetLeIoCapabilityState()
{
    auto &state = GetInstance().GetState();
    std::lock_guard<std::mutex> lock(state.bondMutex);
    LeIoCapabilityState out {};
    out.ioCapability = state.localIoCapability;
    out.valid = state.localIoCapabilityValid;
    out.generation = state.localIoPolicyGeneration;
    return out;
}

void CorePairingManager::RestoreLeIoCapability(const LeIoCapabilityState &state)
{
    auto &localState = GetInstance().GetState();
    std::lock_guard<std::mutex> lock(localState.bondMutex);
    localState.localIoCapability = state.ioCapability;
    localState.localIoCapabilityValid = state.valid;
    localState.localIoPolicyGeneration++;
    HILOGI("restore LE io capability valid=%{public}d", state.valid ? 1 : 0);
}
