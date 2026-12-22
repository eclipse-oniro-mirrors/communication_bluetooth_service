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

#ifndef STACK_PROFILE_HID_DEVICE_BLE_HID_DEVICE_H
#define STACK_PROFILE_HID_DEVICE_BLE_HID_DEVICE_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <vector>

#include "dispatcher.h"
#include "hardware/bluetooth.h"
#include "hardware/bt_common_types.h"
#include "hardware/bt_gatt_server.h"
#include "hardware/bt_hd.h"
#include "types/raw_address.h"

namespace OHOS {
namespace bluetooth {

/* BLE HID Device (HOGP device role) singleton.
 * State is dispatcher-thread only; foreign GATT events chain to the framework.
 * HOGP attributes use plain permissions (no link encryption) pending GATT permission bridge support. */
class BleHidDevice {
public:
    static BleHidDevice &GetInstance();

    bt_status_t Init(bthd_callbacks_t *callbacks);
    void Cleanup();
    bt_status_t RegisterApp(bthd_app_param_t *appParam, bthd_qos_param_t *inQos, bthd_qos_param_t *outQos);
    bt_status_t UnregisterApp();
    bt_status_t Connect(RawAddress *bdAddr);
    bt_status_t Disconnect();
    bt_status_t SendReport(bthd_report_type_t type, uint8_t id, uint16_t len, uint8_t *pData);
    bt_status_t ReportError(uint8_t error);
    bt_status_t VirtualCableUnplug();

private:
    BleHidDevice() = default;
    ~BleHidDevice() = default;

    const btgatt_server_interface_t *GetGattServer();
    void NotifyConnectionState(RawAddress *bdAddr, bthd_connection_state_t state);
    static uint16_t FindHandleByUuid(const std::vector<btgatt_db_element_t> &service, uint16_t uuid16);
    bt_status_t AddHidService();
    static btgatt_db_element_t MakeElement(uint16_t &id, uint16_t uuid16,
        bt_gatt_db_attribute_type_t type, uint8_t properties, uint16_t permissions);
    static void AddHidDefinitionElements(std::vector<btgatt_db_element_t> &service, uint16_t &id);
    static void AddHidInfoElements(std::vector<btgatt_db_element_t> &service, uint16_t &id);
    static void AddBatteryElements(std::vector<btgatt_db_element_t> &service, uint16_t &id);
    static uint16_t SubclassToAppearance(uint8_t subclass);
    size_t BuildHidAdvData(uint8_t *advData) const;
    void StartHidLeAdvertising();
    void StopHidLeAdvertising();
    void StartHidLeLegacyAdvertising();
    void StartHidLeExtendedAdvertising();

    /* GATT attribute value / report helpers (dispatcher thread only). */
    void BuildStaticValues(const std::vector<btgatt_db_element_t> &service);
    uint8_t GetReportIdForHandle(uint16_t handle) const;
    uint16_t GetInitialInputReportLength() const;
    void SendReadResponse(int connId, int transId, int attrHandle, int offset, bool isLong);

    /* Static GATT callbacks: route foreign events, post own events. */
    static const btgatt_server_callbacks_t &GetServerCallbacks();
    static void RegisterServerCb(int status, int serverIf, const ::bluetooth::Uuid &appUuid);
    static void ConnectionCb(int connId, int serverIf, int connected, const RawAddress &bda, int reason);
    static void ServiceAddedCb(int status, int serverIf, std::vector<btgatt_db_element_t> service);
    static void ServiceStoppedCb(int status, int serverIf, int srvcHandle);
    static void ServiceDeletedCb(int status, int serverIf, int srvcHandle);
    static void RequestReadCharacteristicCb(
        int connId, int transId, const RawAddress &bda, int attrHandle, int offset, bool isLong);
    static void RequestReadDescriptorCb(
        int connId, int transId, const RawAddress &bda, int attrHandle, int offset, bool isLong);
    static void RequestWriteCharacteristicCb(int connId, int transId, const RawAddress &bda, int attrHandle,
        int offset, bool needRsp, bool isPrep, std::vector<uint8_t> value);
    static void RequestWriteDescriptorCb(int connId, int transId, const RawAddress &bda, int attrHandle,
        int offset, bool needRsp, bool isPrep, std::vector<uint8_t> value);
    static void RequestExecWriteCb(int connId, int transId, const RawAddress &bda, int execWrite);
    static void ResponseConfirmationCb(int status, int handle);
    static void IndicationSentCb(int connId, int status);
    static void CongestionCb(int connId, bool congested);
    static void MtuChangedCb(int connId, int mtu);
    static void PhyUpdatedCb(int connId, uint8_t txPhy, uint8_t rxPhy, uint8_t status);
    static void ConnUpdatedCb(int connId, uint16_t interval, uint16_t latency, uint16_t timeout, uint8_t status);

    btgatt_server_callbacks_t GetPrevServerCallbacks() const;

    /* ---- Dispatcher: all state access happens on its thread -------- */
    /* Fire and forget. */
    bool PostTask(const std::function<void()> &task);

    /* appParam is caller owned: copy it before posting. */
    struct AppParamSnapshot {
        uint8_t subclass = 0;
        std::vector<uint8_t> descriptor;
    };
    static AppParamSnapshot MakeAppSnapshot(const bthd_app_param_t *appParam);

    /* Entry bodies (dispatcher thread). */
    bt_status_t RegisterAppTask(const AppParamSnapshot &snap);
    bt_status_t UnregisterAppTask();
    void DisconnectActiveSession(int serverIf);
    void RejectConnection(const RawAddress &bda, int connId);
    void ResetHidGattState();
    bt_status_t DeleteHidService(int serverIf, uint16_t serviceHandle);
    bt_status_t ConnectTask(const RawAddress &bdAddr);
    bt_status_t DisconnectTask();
    bt_status_t SendReportTask(
        bthd_report_type_t type, uint8_t id, uint16_t len, const std::vector<uint8_t> &payload);
    /* Runs on the Cleanup() caller's thread, after the dispatcher loop has been joined. */
    void CleanupTask();

    /* GATT callback bodies (dispatcher thread). */
    void HandleRegisterServer(int status, int serverIf);
    void HandleConnection(int connId, int serverIf, int connected, const RawAddress &bda, int reason,
        bool ownerMatched = false);
    void HandleServiceAdded(int status, int serverIf, const std::vector<btgatt_db_element_t> &service);
    void HandleReadCharacteristic(int connId, int transId, const RawAddress &bda,
        int attrHandle, int offset, bool isLong);
    void HandleReadDescriptor(int connId, int transId, const RawAddress &bda,
        int attrHandle, int offset, bool isLong);
    void HandleWriteCharacteristic(int connId, int transId, const RawAddress &bda, int attrHandle,
        int offset, bool needRsp, bool isPrep, std::vector<uint8_t> value);
    void HandleWriteDescriptor(int connId, int transId, const RawAddress &bda, int attrHandle,
        int offset, bool needRsp, bool isPrep, std::vector<uint8_t> value);
    bool ApplyCccdWrite(int attrHandle, const std::vector<uint8_t> &value, bool &invalid, uint16_t &reportLen);
    void HandleCccdWrite(int connId, int attrHandle, const std::vector<uint8_t> &value, bool &invalid);
    void SendDescriptorWriteRsp(int connId, int transId, int attrHandle, bool needRsp, bool cccdInvalid);
    void HandleMtuChanged(int connId, int mtu);

    /* ---- Dispatcher / routing state (kept across Cleanup) ----------- */
    std::unique_ptr<utility::Dispatcher> dispatcher_;
    std::atomic<bool> ready_{false};  /* gates tasks and stack events */
    /* True only while Init() is calling register_server (stack thread callback). */
    std::atomic<bool> registering_{false};
    /* Published for stack-thread filtering before the dispatcher task runs. */
    std::atomic<int> ownerServerIf_{-1};
    std::atomic<int> ownerConnId_{0};
    /* Stack-thread readable mirror of app_.registered. */
    std::atomic<bool> registered_{false};
    /* Framework callbacks chained for non-HID events. */
    btgatt_server_callbacks_t prevCallbacks_ {};

    /* ---- Business state (dispatcher thread only) ------------------------ */

    /* HID application lifecycle and protocol state. */
    struct AppContext {
        bthd_callbacks_t *callbacks = nullptr;  /* Init() .. Cleanup() */
        bool initialized = false;               /* Init() .. Cleanup() */
        bool registered = false;                /* RegisterApp() .. UnregisterApp() */
        uint8_t subclass = 0;
        uint8_t protocolMode = 1;               /* HIDS: Report Protocol is the initial mode. */
        bool suspended = false;                 /* HID Control Point 0x00 Suspend */
        std::vector<uint8_t> descriptor;        /* report map descriptor */
    };
    AppContext app_;

    /* GATT connection session: Connect()/incoming connection .. Disconnect(). */
    struct Session {
        int serverIf = -1;
        int connId = 0;
        bthd_connection_state_t state = BTHD_CONN_STATE_DISCONNECTED;
        RawAddress peer = RawAddress::kEmpty;
        uint16_t mtu = 23;
        uint16_t reportCccdValue = 0;  /* Input Report CCCD (bit0 notify, bit1 indicate) */
    };
    Session session_;

    /* Attribute handles of the registered HID / Battery services. */
    struct GattHandles {
        uint16_t service = 0;
        uint16_t reportMap = 0;
        uint16_t reportInput = 0;
        uint16_t reportOutput = 0;
        uint16_t hidInfo = 0;
        uint16_t hidCtrlPt = 0;
        uint16_t protocolMode = 0;
        uint16_t batteryLevel = 0;
        uint16_t reportCccd = 0;
    };

    /* GATT database content served on read. */
    struct GattDatabase {
        GattHandles handles;
        /* handle -> value, served on read requests. */
        std::map<uint16_t, std::vector<uint8_t>> staticValues;
        /* Report value handle -> Report ID from the Report Reference descriptors. */
        std::map<uint16_t, uint8_t> reportIdByHandle;
        /* CCCD descriptor handles (Input Report CCCD, Battery CCCD, ...). */
        std::set<uint16_t> cccdHandles;
    };
    GattDatabase gatt_;

    BleHidDevice(const BleHidDevice &) = delete;
    BleHidDevice &operator=(const BleHidDevice &) = delete;
};

}  // namespace bluetooth
}  // namespace OHOS
#endif  // STACK_PROFILE_HID_DEVICE_BLE_HID_DEVICE_H
