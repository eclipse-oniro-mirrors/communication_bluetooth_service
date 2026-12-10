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

#ifndef STACK_PROFILE_HID_DEVICE_BR_HID_DEVICE_H
#define STACK_PROFILE_HID_DEVICE_BR_HID_DEVICE_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "dispatcher.h"
#include "hardware/bluetooth.h"
#include "hardware/bt_hd.h"
#include "l2cap_def.h"
#include "packet.h"

namespace OHOS {
namespace bluetooth {

/**
 * @brief BR/EDR HID Device profile singleton: SDP record, L2CAP channels, HIDP.
 */
class BrHidDevice {
public:
    static BrHidDevice &GetInstance();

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
    BrHidDevice() = default;
    ~BrHidDevice() = default;
    BrHidDevice(const BrHidDevice &) = delete;
    BrHidDevice &operator=(const BrHidDevice &) = delete;

    void NotifyConnectionState(RawAddress *bdAddr, bthd_connection_state_t state);
    void RawToBtAddr(const RawAddress &raw, BtAddr *addr);
    void SendControlPdu(uint8_t header, const uint8_t *payload, uint8_t payloadLen);
    /* Returns nullptr when allocation fails. Dispatcher thread only. */
    Packet *BuildReportPdu(uint8_t reportTypeNibble, uint8_t id, const uint8_t *payload, uint16_t len) const;
    void HandleControlPdu(const uint8_t *data, uint16_t len);
    /* Control PDU handlers, one per HIDP transaction type. */
    void HandleGetReport(uint8_t reportType, const uint8_t *data, uint16_t len);
    void HandleSetReport(uint8_t reportType, const uint8_t *data, uint16_t len);
    void HandleGetProtocol();
    void HandleSetProtocol(uint8_t reportType, const uint8_t *data, uint16_t len);
    void HandleGetIdle();
    void HandleVcUnplug(uint8_t parameter);
    void HandleOutputData(const uint8_t *data, uint16_t len);
    /* RegisterApp steps: CoD, L2CAP services, SDP record, descriptor cache. Dispatcher only. */
    void SetClassOfDevice(const bthd_app_param_t *appParam);
    bt_status_t RegisterL2capServices();
    void DeregisterL2capServices();
    /* Dispatcher thread, or teardown after join. May block. */
    void ReleaseChannelsAndServices(uint16_t controlLcid, uint16_t interruptLcid);
    void CacheDescriptor(const bthd_app_param_t *appParam);
    bt_status_t RegisterSdpRecord(const bthd_app_param_t *appParam);
    /* SDP record builders, called by RegisterSdpRecord. */
    void AddServiceAndProtocolDescriptors();
    void AddBrowseGroupAndProfileDescriptors();
    void AddHidAttributes(const bthd_app_param_t *appParam);
    bt_status_t AddHidDescriptorList(const bthd_app_param_t *appParam);

    static void OnHdSendData(uint16_t lcid, int result);
    static void OnHidServiceRegistered(uint16_t lpsm, int result);
    static void OnConnectRspConfigReq(uint16_t lcid, int result);

    /* L2CAP stack callbacks. */
    static void OnRecvConnectionReq(
        uint16_t lcid, uint8_t id, const L2capConnectionInfo *info, uint16_t lpsm, void *ctx);
    static void OnRecvConnectionRsp(
        uint16_t lcid, const L2capConnectionInfo *info, uint16_t result, uint16_t status, void *ctx);
    static void OnRecvConfigReq(uint16_t lcid, uint8_t id, const L2capConfigInfo *cfg, void *ctx);
    static void OnRecvConfigRsp(uint16_t lcid, const L2capConfigInfo *cfg, uint16_t result, void *ctx);
    static void OnRecvDisconnectionReq(uint16_t lcid, uint8_t id, void *ctx);
    static void OnRecvDisconnectionRsp(uint16_t lcid, void *ctx);
    static void OnDisconnectAbnormal(uint16_t lcid, uint8_t reason, void *ctx);
    static void OnRecvData(uint16_t lcid, Packet *pkt, void *ctx);
    static void OnRemoteBusy(uint16_t lcid, uint8_t isBusy, void *ctx);

    /* Must match L2capService in l2cap_def.h; recvDisconnectionReq/remoteBusy cannot swap. */
    static constexpr L2capService deviceL2capCallback = {
        OnRecvConnectionReq,
        OnRecvConnectionRsp,
        OnRecvConfigReq,
        OnRecvConfigRsp,
        OnRecvDisconnectionReq,
        OnRecvDisconnectionRsp,
        OnDisconnectAbnormal,
        OnRecvData,
        OnRemoteBusy,
    };

    /* ---- Dispatcher: every state access happens on its thread ---- */
    /* Fire and forget: never block the L2CAP thread. */
    bool PostTask(const std::function<void()> &task);

    /* appParam is caller owned: copy it. */
    struct AppParamSnapshot {
        std::string name;
        std::string description;
        std::string provider;
        std::vector<uint8_t> descriptor;
        uint8_t subclass = 0;
    };
    static AppParamSnapshot MakeSnapshot(const bthd_app_param_t *appParam);

    /* Entry bodies (dispatcher thread). */
    bt_status_t RegisterAppTask(const AppParamSnapshot &snap);
    bt_status_t UnregisterAppTask();
    bt_status_t ConnectTask(const RawAddress &bdAddr);
    bt_status_t DisconnectTask();
    bt_status_t SendReportTask(
        bthd_report_type_t type, uint8_t id, uint16_t len, const std::vector<uint8_t> &payload);
    /* Runs on the Cleanup() caller's thread, after the dispatcher loop has been joined. */
    void CleanupTask();

    /* Stack callback bodies (dispatcher thread). */
    void HandleConnectionReq(uint16_t lcid, uint16_t lpsm, bool hasInfo, const L2capConnectionInfo &info);
    void HandleRecvData(uint16_t lcid, const std::vector<uint8_t> &data);
    void HandleChannelClosed(uint16_t lcid);

    /* Kept across Cleanup(): other threads read the pointer unlocked. */
    std::unique_ptr<utility::Dispatcher> dispatcher_;
    std::atomic<bool> ready_{false};   /* gates stack events during teardown */

    /* Dispatcher-owned state. */
    bthd_callbacks_t *callbacks_ = nullptr;   /* Init() .. Cleanup() */
    struct AppContext {
        bool registered = false;
        uint8_t protocolMode = 0;          /* 0 = boot */
        uint8_t deviceSubclass = 0;
        bool reportIdDeclared = false;     /* descriptor declares Report ID (0x85) */
        std::vector<uint8_t> descriptor;   /* used by GET_REPORT */
    };
    AppContext app_;                          /* RegisterApp() .. UnregisterApp() */
    struct Session {
        bthd_connection_state_t state = BTHD_CONN_STATE_DISCONNECTED;
        RawAddress peer = RawAddress::kEmpty;
        uint16_t controlLcid = 0;
        uint16_t interruptLcid = 0;
        uint16_t aclHandle = 0;            /* needed by Disconnect() to drop the ACL link */
    };
    Session session_;                         /* Connect() .. Disconnect() */
    bool servicesRegistered_ = false;
    uint32_t sdpHandle_ = 0;
};

}  // namespace bluetooth
}  // namespace OHOS

#endif  // STACK_PROFILE_HID_DEVICE_BR_HID_DEVICE_H
