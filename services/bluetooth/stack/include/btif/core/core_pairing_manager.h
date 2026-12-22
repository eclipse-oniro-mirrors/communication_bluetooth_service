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

#ifndef BTIF_CORE_CORE_PAIRING_MANAGER_H
#define BTIF_CORE_CORE_PAIRING_MANAGER_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "btif/core/core_device_store.h"
#include "gap_if.h"
#include "gap_le_if.h"
#include "hardware/bluetooth.h"

struct BondKeyInfo {
    /* LE-only bond marker for keyType (bt_by GAP_LKEY_TYPE_LE_ONLY equivalent). */
    static constexpr uint8_t leOnlyKeyType = 0xFE;
    std::array<uint8_t, GAP_LINKKEY_SIZE> linkKey = {};
    uint8_t keyType = 0;
    /* LE identity material: persisted so a reboot can rebuild the resolving
     * list and recognise an RPA-rotating peer. */
    bool hasIdentity = false;
    std::array<uint8_t, GAP_IRK_SIZE> irk = {};
    std::array<uint8_t, RawAddress::kLength> identityAddr = {};
    uint8_t identityAddrType = 0;
    /* ACL-side peer address type (public/random) observed during pairing. The
     * FAL must be rebuilt with this type after reboot; without it an RPA peer
     * is re-added as public and the white-list entry never matches (OCR-21). */
    bool hasPeerAddressType = false;
    uint8_t peerAddressType = 0;
    /* Encryption parameters of the distributed peer LTK: the controller asks
     * for rand/ediv when the peer re-establishes encryption, so they must
     * survive the reboot together with the key. */
    bool hasEncParams = false;
    uint16_t ediv = 0;
    uint64_t rand = 0;
    /* Monotonic bond-completion order: the FAL replay feeds the most recently
     * bonded devices first, so an identity-rotating peer's live bond always
     * wins a capacity-limited slot. */
    uint32_t bondedSeq = 0;
    /* Whether the LTK came from an authenticated (MITM protected) pairing.
     * Drives the encryption-key answer key type so an authenticated bond is
     * not downgraded to unauthenticated (Core v6.0 Vol 3 Part H 2.3.1). */
    bool authenticated = false;
};

/* Three-state outcome of an entry bond attempt. The bool-shaped predecessor
 * could not distinguish "another device is pairing" from "this same device
 * already has an attempt in flight" - the two require opposite handling
 * (refuse vs acknowledge-without-re-arm). */
enum class BondAttemptStart {
    STARTED,
    BUSY_OTHER_KEY,
    SAME_KEY_IN_FLIGHT,
};

class CorePairingManager final {
public:
    struct State;

    CorePairingManager();
    ~CorePairingManager();
    static CorePairingManager &GetInstance();
    State &GetState();

    static int SetSecurityMode();
    static bool RegisterCallback();
    static void Cleanup();
    static void LoadStore();
    static size_t GetBondedDevices(RawAddress *devices, size_t maxDevices);
    static bool IsBonded(const RawAddress &address);
    static bool IsPairingInProgress();
    static void NotifyBondedDevices();
    static void RememberLeAddress(const RawAddress &address, uint8_t addressType);
    static void RememberBrAddress(const RawAddress &address);
    static void OnLeAclConnected(const RawAddress &address);
    static void OnLeAclDisconnected(const RawAddress &address);
    static void ClearPeerIoCapabilityForAddress(const RawAddress &address);
    /* Local LE pair-feature policy pushed by the adapter layer; the stack is
     * the sole pair-feature answerer and consumes it as one bundle.
     * ioCapability is a GAP_IO_* value; authReq is a GAP_LE_AUTH_REQ_* mask;
     * the key distribution fields are GAP_LE_KEY_DIST_* masks. */
    struct LePairFeaturePolicy {
        uint8_t ioCapability = 0;
        uint32_t authReq = 0;
        uint8_t initKeyDis = 0;
        uint8_t respKeyDis = 0;
    };
    static void SetLePairFeaturePolicy(const LePairFeaturePolicy &policy);
    /* Snapshot of LE IO capability fields for temporary override restore. */
    struct LeIoCapabilityState {
        uint8_t ioCapability = 0;
        bool valid = false;
        uint32_t generation = 0;
    };
    /* Override only the LE IO capability; returns the state after this write. */
    static LeIoCapabilityState SetLeIoCapability(uint8_t ioCapability);
    static LeIoCapabilityState GetLeIoCapabilityState();
    static void RestoreLeIoCapability(const LeIoCapabilityState &state);
    /* Per-device hook deciding whether Secure Connections is disabled for a peer
     * (compat list); null means SC is always allowed. */
    static void RegisterLeScDisableHook(bool (*hook)(const RawAddress &address));
    /* After BTM LE is enabled, replay persisted identities (IRK) into the BTM
     * layer so resolving list / FAL / identity merge become operational. */
    static void FeedBtmBondsOnEnable();
    static int CreateBond(const RawAddress *bdAddr, int transport);
    static int RemoveBond(const RawAddress *bdAddr);
    /* Bond-path helpers, lifted from the anonymous namespace so they can use
     * the private member helpers (NotifyBondState, IsLeAddress, ...). */
    static bool ReportBondedLeDevice(const RawAddress *bdAddr);
    /* Entry gate: refuses a concurrent different-device bond (BUSY_OTHER_KEY)
     * and acknowledges a same-device in-flight attempt without re-arming it
     * (SAME_KEY_IN_FLIGHT -> caller returns SUCCESS and does nothing else). */
    static BondAttemptStart TryBeginBondAttempt(const std::string &key, bool lePair);
    static void EnterBondingState(const RawAddress *bdAddr, int transport, bool lePair);
    static int QueueBrBondAuthentication(const RawAddress *bdAddr);
    static void EraseBondKeyState(const std::string &key, bool &leBond, uint8_t &addressType);
    static int QueueDeleteStoredLinkKey(const RawAddress *bdAddr);
    static int CorePairingCreateBond(const RawAddress *bdAddr, int transport);
    static int CorePairingRemoveBond(const RawAddress *bdAddr);
    /* GAP callback slot registration; each helper registers one table and
     * unwinds the earlier slots on failure (called under callbackMutex). */
    static bool RegisterAuthenticationSlot();
    static bool RegisterLePairSlot();
    static bool RegisterLeSecuritySlot();
    /* OnLePairFeatureReq helpers: policy snapshot + SC hook, and the MITM
     * unattainable-requirement rejection. */
    static void LoadLocalPairFeature(uint8_t &ioCapability, uint32_t &authReq,
        uint8_t &initKeyDis, uint8_t &respKeyDis, const BtAddr *addr);
    static bool RejectUnreachableMitm(const BtAddr *addr, uint32_t authReq, uint8_t ioCapability);
    /* Two-phase bond commit: key notification lands in pendingBondKeys, only a
     * successful pair/auth completion moves it into bondKeys. */
    static bool CommitPendingBond(const std::string &key, uint32_t generation = 0);
    static int CancelBond(const RawAddress *bdAddr);
    /* BT-off reset: clears the attempt slot state and reports FAIL/NONE to
     * stranded BONDING devices. Called from CoreBootstrapDisable before
     * BTM_Disable; never call while holding bondMutex. */
    static void ResetStateOnBtOff();
    static int PinReply(const RawAddress *bdAddr, uint8_t accept, uint8_t pinLen, bt_pin_code_t *pinCode);
    static int SspReply(const RawAddress *bdAddr, bt_ssp_variant_t variant, uint8_t accept, uint32_t passkey);

private:
    struct PeerIoInfo {
        uint8_t ioCapability = 0;
    };

    static bool IsLeAddress(const std::string &key);
    static void RememberTransport(const RawAddress &address, bool le, uint8_t addressType = 0);
    static uint8_t GetLeAddressType(const std::string &key);
    static BtAddr ToLeBtAddr(const RawAddress &address, const std::string &key);
    static void LoadPairedStore();
    static void UpdatePairedRecords(
        std::vector<bluetooth::btif::DeviceStoreRecord> &records, const std::set<std::string> &paired);
    static void SavePairedStore();
    static void RememberPairedAddress(const RawAddress &address);
    static void RemovePairedAddress(const RawAddress &address);
    static void LoadBondStore();
    static void AppendMissingBondRecords(
        std::vector<bluetooth::btif::DeviceStoreRecord> &records, const std::map<std::string, BondKeyInfo> &bonds);
    static void SaveBondStore();
    static bool NotifyBondState(bt_status_t status, const RawAddress &address, bt_bond_state_t state);
    static bool HasBondKey(const RawAddress &address);
    static std::string TakeRemovedName(const RawAddress &address);
    static void PublishBonded(const RawAddress &address);
    static void OnLeConnectTimeout(void *parameter);
    static void StartLeWatchdog(const RawAddress &address);
    static void CancelLeWatchdog(const std::string &key);
    static void CancelAllLeWatchdogs();
    static void StartLePairOnControl(const RawAddress &address);
    static void HandleLeConnectRequest(const RawAddress &address, const std::string &key, bool connected);
    static void RequestLePair(const RawAddress &address);
    static void StartBrAuthentication(const RawAddress &address);
    static void StartBrAuthenticationNow(const RawAddress &address);
    static void OnBrAuthDelay(void *parameter);
    static void StorePeerIoCapability(const BtAddr &address, uint8_t ioCapability);
    static bool GetPeerIoCapability(const BtAddr &address, PeerIoInfo &info);
    static void ClearPeerIoCapability(const RawAddress &address);
    static bool PeerSupportsDisplayAndConfirm(uint8_t ioCapability);

    static void OnLePairComplete(const BtAddr *addr, uint8_t result, uint8_t keyType, void *context);
    static void OnIOCapabilityResponse(const BtAddr *addr, uint8_t ioCapability, void *context);
    static void OnLePairFeatureReq(const BtAddr *addr, bool localPair, void *context);
    static void OnLePairFeatureInd(const BtAddr *addr, GapLePairFeature remoteFeature, void *context);
    static void OnLePairScUserConfirmReq(const BtAddr *addr, uint32_t number, void *context);
    static void OnLePairKeyNotify(const BtAddr *addr, LePairedKeys keys, void *context);
    static void OnIOCapabilityRequest(const BtAddr *addr, void *context);
    static void OnUserConfirmRequest(
        const BtAddr *addr, uint32_t number, int localMitmRequired, int remoteMitmRequired, void *context);
    static void OnUserPasskeyRequest(const BtAddr *addr, void *context);
    static void OnUserPasskeyNotification(const BtAddr *addr, uint32_t number, void *context);
    static void OnPinCodeRequest(const BtAddr *addr, void *context);
    static void OnLinkKeyRequest(const BtAddr *addr, void *context);
    static void OnLinkKeyNotification(
        const BtAddr *addr, const uint8_t linkKey[GAP_LINKKEY_SIZE], uint8_t keyType, void *context);
    static void OnAuthenticationComplete(const BtAddr *addr, uint8_t status, void *context);
    static void OnSimplePairComplete(const BtAddr *addr, uint8_t status, void *context);

private:
    CorePairingManager(const CorePairingManager &) = delete;
    CorePairingManager &operator=(const CorePairingManager &) = delete;
    std::unique_ptr<State> state_;
};

#endif // BTIF_CORE_CORE_PAIRING_MANAGER_H
