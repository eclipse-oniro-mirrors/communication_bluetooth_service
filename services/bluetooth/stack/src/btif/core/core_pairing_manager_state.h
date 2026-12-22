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

#ifndef BTSTACK_CORE_PAIRING_MANAGER_STATE_H
#define BTSTACK_CORE_PAIRING_MANAGER_STATE_H

/** @file core_pairing_manager_state.h
 *  @brief CorePairingManager::State definition and its file-local helper types. */

/* CorePairingManager::State definition and its file-local helper types,
 * shared by core_pairing_manager.cpp and core_pairing_manager_register.cpp
 * (the State body must be visible in any TU that touches GetState() members).
 * The class declaration and BondKeyInfo/PeerIoInfo live in
 * core_pairing_manager.h. The alarm wrapper types are named identically to
 * the per-TU anonymous-namespace copies elsewhere in btif core; only these
 * two TUs include this header, so the external-linkage copy collides with
 * none of them. */

#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "alarm.h"
#include "btif/core/core_pairing_manager.h"

/* Current pairing attempt ownership (address + transport + state).
 * Late key/auth callbacks are accepted only when their address and transport
 * still match this context; a cancel clears it so stale callbacks are dropped
 * without touching the pending/committed bond state. */
struct PairAttemptContext {
    std::string addressKey;
    uint8_t transport = BT_TRANSPORT_BR_EDR;
    bool active = false;
};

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

struct LeConnectWatchdog {
    RawAddress address;
    AlarmPtr alarm;
};

/* LE security upcalls defined in core_pairing_manager.cpp and referenced by
 * the registration TU (core_pairing_manager_register.cpp) when wiring the
 * GAP security callback table. */
void OnLeEncryptionComplete(uint8_t status, const BtAddr *addr, void *context);
void OnLeLocalEncryptionKeyReq(const BtAddr *addr, uint64_t rand, uint16_t ediv, void *context);
void OnLeRemoteEncryptionKeyReq(const BtAddr *addr, void *context);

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
    /* Two-phase bond commit: key notification lands in pendingBondKeys, only a
     * successful pair/auth completion moves it into bondKeys. A failed or
     * cancelled attempt must never overwrite an existing bond (OCR-03/23). */
    std::map<std::string, BondKeyInfo> pendingBondKeys;
    /* Generation of the in-flight pairing attempt per address. Callbacks from
     * a previous attempt are ignored so a late success cannot resurrect a
     * cancelled/retried pairing. */
    std::map<std::string, uint32_t> attemptGeneration;
    std::map<std::string, uint32_t> committedGeneration;
    std::map<std::string, uint8_t> bondTransport;
    PairAttemptContext currentAttempt;
    uint32_t nextAuthGeneration = 1;
    /* Configured by the adapter layer and consumed when GAP asks for LE pair
     * features. Until configured, keep the historical NoIO default. */
    uint8_t localIoCapability = GAP_IO_NOINPUTNOOUTPUT;
    bool localIoCapabilityValid = false;
    /* Bumped on every LE policy write to detect external changes. */
    uint32_t localIoPolicyGeneration = 0;
    uint32_t requestedAuthReq = GAP_LE_AUTH_REQ_BONDING | GAP_LE_AUTH_REQ_BIT_SC;
    /* Key distribution pushed with the pair-feature policy (GAP_LE_KEY_DIST_*). */
    uint8_t pairInitKeyDis = GAP_LE_KEY_DIST_ENC_KEY | GAP_LE_KEY_DIST_ID_KEY;
    uint8_t pairRespKeyDis = GAP_LE_KEY_DIST_ENC_KEY | GAP_LE_KEY_DIST_ID_KEY;
    /* Per-device SC-disable verdict owned by the adapter layer; null = always allow. */
    bool (*leScDisableHook)(const RawAddress &address) = nullptr;
    std::set<std::string> pairedAddresses;
    std::map<std::string, bt_bond_state_t> bondStates;
    std::map<std::string, PeerIoInfo> peerIoCapabilities;
    bool authCallbackRegistered = false;
    std::atomic<bool> bondStoreLoaded{false};
    std::atomic<bool> pairedStoreLoaded{false};
    std::mutex storeLoadMutex;
    GapAuthenticationCallback authCallbacks = {};
    GapLePairCallback lePairCallbacks = {};
    GapLeSecurityCallback leSecurityCallbacks = {};
    std::set<std::string> leAddresses;
    std::map<std::string, uint8_t> leAddressTypes;
    std::set<std::string> brAddresses;
    std::set<std::string> pendingLePairs;
    std::set<std::string> leAclConnected;
    std::map<std::string, std::shared_ptr<LeConnectWatchdog>> leWatchdogs;
    std::map<std::string, std::string> removedNames;
    /* Next bondedSeq to hand out at bond completion; reloaded as
     * max(persisted seq) + 1 so the order survives reboots. */
    uint32_t nextBondedSeq = 1;
    std::mutex brAuthMutex;
    AlarmPtr brAuthAlarm;
    RawAddress pendingBrAuthAddress;
    bool hasPendingBrAuth = false;
};

#endif  // BTSTACK_CORE_PAIRING_MANAGER_STATE_H
