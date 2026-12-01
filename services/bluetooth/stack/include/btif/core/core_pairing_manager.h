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
    static int CreateBond(const RawAddress *bdAddr, int transport);
    static int RemoveBond(const RawAddress *bdAddr);
    static int CancelBond(const RawAddress *bdAddr);
    static int PinReply(const RawAddress *bdAddr, uint8_t accept, uint8_t pinLen, bt_pin_code_t *pinCode);
    static int SspReply(const RawAddress *bdAddr, bt_ssp_variant_t variant, uint8_t accept, uint32_t passkey);

private:
    struct BondKeyInfo {
        std::array<uint8_t, GAP_LINKKEY_SIZE> linkKey = {};
        uint8_t keyType = 0;
    };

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
    static void UpdateExistingBondRecords(
        std::vector<bluetooth::btif::DeviceStoreRecord> &records, const std::map<std::string, BondKeyInfo> &bonds);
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
