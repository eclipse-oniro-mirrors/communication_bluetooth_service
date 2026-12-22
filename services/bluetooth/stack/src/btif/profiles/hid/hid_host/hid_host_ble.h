/*
 * Copyright (C) 2026 Huawei Device Co., Ltd.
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

#ifndef STACK_PROFILE_HID_HOST_BLE_H
#define STACK_PROFILE_HID_HOST_BLE_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "hardware/bt_gatt_client.h"
#include "hid_host_device.h"
#include "hid_host_uhid.h"

namespace OHOS {
namespace bluetooth {

/* GAP LE pair callback used by the encryption fallback. */
int HidHostBleRegisterPairCallback();
void HidHostBleDeregisterPairCallback();

class HidHostBleDevice {
public:
    explicit HidHostBleDevice(const BtAddr &addr);
    ~HidHostBleDevice();

    int Connect();
    int Disconnect();

    const BtAddr &GetAddr() const
    {
        return addr_;
    }
    const std::string &GetAddrString() const
    {
        return addrStr_;
    }
    /* Anonymized address used for logging (plaintext addresses must not be logged). */
    const std::string &GetAnonAddr() const
    {
        return anonAddr_;
    }
    HidHostUhid *GetUhid() const
    {
        return uhid_.get();
    }
    bool IsReady() const
    {
        return state_ == BleState::READY;
    }
    int GetClientIf() const
    {
        return clientIf_;
    }
    int GetConnId() const
    {
        return static_cast<int>(connId_);
    }
    bool IsIdle() const
    {
        return state_ == BleState::IDLE && connId_ == 0 && clientIf_ == 0;
    }

    struct ReportMapReport {
        uint8_t id = 0;
        uint16_t dataLen = 0;
    };
    /* Parse a HID report map into its input reports (report ID and payload length). */
    static std::vector<ReportMapReport> ParseReportMapEntries(const std::vector<uint8_t> &reportMap);

    struct ReportReferenceInfo {
        uint8_t id = 0;
        uint8_t type = 0;
        bool valid = false;
    };
    /* Parse a 0x2908 Report Reference descriptor value. */
    static ReportReferenceInfo ParseReportReference(const std::vector<uint8_t> &value);
    /* Resolve an input report reference against the parsed report map. */
    static bool ResolveInputReport(const ReportReferenceInfo &reference,
        const std::vector<ReportMapReport> &inputs, ReportMapReport &bound);

    void OnClientRegistered(int status, int clientIf);
    void OnOpen(int connId, int status);
    void OnSecurityResult(uint8_t result, int status);
    void OnPairComplete(uint8_t result);
    void OnClose(int connId, int status, int reason);
    void OnSearchComplete(int connId, int status);
    void OnGattDb(int connId, const std::vector<btgatt_db_element_t> &db);
    void OnReadCharacteristic(int connId, int status, uint16_t handle, const std::vector<uint8_t> &value);
    void OnReadDescriptor(int connId, int status, uint16_t handle, const std::vector<uint8_t> &value);
    void OnWriteCharacteristic(int connId, int status, uint16_t handle);
    void OnWriteDescriptor(int connId, int status, uint16_t handle);
    void OnNotify(int connId, uint16_t handle, const std::vector<uint8_t> &value);
    void OnRegisterForNotification(int connId, int registered, int status);

private:
    enum class BleState {
        IDLE,
        REGISTERING,
        CONNECTING,
        ENCRYPTING,
        DISCOVERING,
        READING_INFO,
        CONFIGURING,
        READY,
        DISCONNECTING,
    };

    struct NotifyReport {
        uint16_t valueHandle = 0;
        uint16_t cccdHandle = 0;
        uint16_t reportRefHandle = 0;
        /* Bound input report (filled when report map and handles match). */
        uint8_t id = 0;
        uint16_t dataLen = 0;
    };

    struct InputReportBits {
        uint8_t id = 0;
        uint32_t bits = 0;
    };

    struct HogpHandles {
        bool hasHidService = false;
        uint16_t hidInfo = 0;
        uint16_t reportMap = 0;
        uint16_t protocolMode = 0;
        uint16_t controlPoint = 0;
        uint16_t pnpId = 0;
        uint16_t inputReport = 0;
        uint16_t inputReportCccd = 0;
        std::vector<NotifyReport> notifyReports;
        std::vector<ReportMapReport> inputReports;
    };

    void ConnectGatt();
    void ReadPnpId();
    void ParsePnpId(int status, const std::vector<uint8_t> &value);
    void ApplyDefaultPnp(const char *reason);
    void DumpReportMap();
    void ParseReportMap();
    static void ApplyReportMapItem(uint8_t type, uint8_t tag, uint32_t value,
        uint8_t &reportId, uint32_t &reportSize, uint32_t &reportCount, std::vector<InputReportBits> &reports);
    NotifyReport *FindNotifyReport(uint16_t valueHandle);
    bool HasInputReportIdPrefix(const std::vector<uint8_t> &value) const;
    const ReportMapReport *FindUniqueInputReportByLength(size_t length) const;
    void BindInputReportsToHandles();
    void BindInputReportsFromReferences();
    void RequestNextReportReferenceRead();
    void FinishReportReferenceReads();
    void RequestLinkEncryption();
    void StartDiscovery();
    bool ParseHogpDatabase(const std::vector<btgatt_db_element_t> &db);
    void HandleHogpCharacteristic(const btgatt_db_element_t &element);
    void HandleHogpDescriptor(const btgatt_db_element_t &element, uint16_t ownerValueHandle);
    void ReadHidInfo();
    void ReadReportMap();
    void FinishReportMap();
    void WriteProtocolMode();
    void EnableInputReportNotification();
    bool IsNotifyReportHandle(uint16_t valueHandle) const;
    bool IsNotifyReportCccd(uint16_t cccdHandle) const;
    void OpenUhidAndNotify();
    void NotifyState(HidHostConnState state);
    void FailAndDisconnect(const char *reason);
    void FinalizeDisconnect();
    void ScheduleSessionCleanup();
    void CleanupLocal();
    void ReleaseClient();

    BtAddr addr_ {};
    std::string addrStr_;
    std::string anonAddr_;
    BleState state_ = BleState::IDLE;
    bool disconnectPending_ = false;
    /* Encryption failed and pairing started; wait for pair result before discovery. */
    bool pairFallbackPending_ = false;
    int clientIf_ = 0;
    uint16_t connId_ = 0;

    HogpHandles handles_ {};
    bool uhidReadyNotified_ = false;
    size_t pendingCccdWrites_ = 0;
    size_t failedCccdWrites_ = 0;
    bool reportRefReadActive_ = false;
    bool reportRefReadFailed_ = false;
    size_t reportRefReadIndex_ = 0;
    std::vector<uint8_t> reportMap_;
    uint8_t hidCountry_ = 0;
    uint16_t hidVersion_ = 0;
    PnpInformation pnpInf_ {};
    HidInformation hidInf_ {};
    std::unique_ptr<HidHostUhid> uhid_;

    HidHostBleDevice(const HidHostBleDevice &) = delete;
    HidHostBleDevice &operator=(const HidHostBleDevice &) = delete;
};

void HidHostBleReleaseGattInterpose();

}  // namespace bluetooth
}  // namespace OHOS

#endif  // STACK_PROFILE_HID_HOST_BLE_H
