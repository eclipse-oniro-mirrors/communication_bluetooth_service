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

#ifndef STACK_PROFILE_HID_HOST_DEVICE_H
#define STACK_PROFILE_HID_HOST_DEVICE_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "gap_if.h"
#include "hid_host_uhid.h"
#include "l2cap_if.h"
#include "packet.h"
#include "sdp.h"

namespace OHOS {
namespace bluetooth {

/* Connection state reported to the framework; values match bthh_connection_state_t. */
enum class HidHostConnState : int {
    DISCONNECTED = 0x00,
    CONNECTING = 0x01,
    CONNECTED = 0x02,
    DISCONNECTING = 0x03,
};

/**
 * @brief Per-device BR HID Host session: GAP -> L2CAP -> SDP -> UHID.
 *
 * The descriptor comes from SDP only; all members are touched by the profile thread.
 */
class HidHostDevice {
public:
    explicit HidHostDevice(const BtAddr &addr);
    ~HidHostDevice();

    const BtAddr &GetAddr() const
    {
        return addr_;
    }
    const std::string &GetAddrString() const
    {
        return addrStr_;
    }
    uint16_t GetControlLcid() const
    {
        return ctrlLcid_;
    }
    uint16_t GetInterruptLcid() const
    {
        return intrLcid_;
    }
    HidHostUhid *GetUhid() const
    {
        return uhid_.get();
    }

    int Connect();
    int Disconnect();

    void OnSdpComplete(int result);
    void OnOutgoingSecurityResult(uint16_t result);
    void OnIncomingSecurityResult(uint16_t result);

    /* L2CAP callbacks [1-9]. */
    void OnConnectionReq(uint16_t lcid, uint8_t id, uint16_t lpsm);
    void OnConnectionRsp(uint16_t lcid, int result);
    void OnConfigReq(uint16_t lcid, uint8_t id, L2capConfigInfo cfg);
    void OnConfigRsp(uint16_t lcid, L2capConfigInfo cfg, uint16_t result);
    void OnDisconnectionReq(uint16_t lcid, uint8_t id);
    void OnDisconnectionRsp(uint16_t lcid);
    void OnDisconnectAbnormal(uint16_t lcid, uint8_t reason);
    void OnRecvData(uint16_t lcid, const std::vector<uint8_t> &data);

    void SetControlLcid(uint16_t lcid)
    {
        ctrlLcid_ = lcid;
    }
    void SetInterruptLcid(uint16_t lcid)
    {
        intrLcid_ = lcid;
    }

    bool MatchesLcid(uint16_t lcid, bool *isControl) const;
    /* True while the session holds a state or a channel; a rejected one stays inactive. */
    bool IsSessionActive() const;
    /* True once the session reported its terminal state and its removal is queued. */
    bool IsRecycling() const
    {
        return recycling_;
    }

private:
    /* Plain-value copy of the SDP result. The SDP buffers belong to the stack and are
     * only valid inside the callback, so the parse result is copied here and applied
     * later on the profile dispatcher. */
    struct HidSdpSnapshot {
        std::string serviceName;
        std::string serviceDescription;
        std::string providerName;
        std::vector<uint8_t> descInfo;
        uint8_t countryCode = 0;
        bool hasDescriptor = false;
    };

    int StartHidSdp();
    /* Query the PnP Information record (0x1200) for the UHID identity. */
    int StartPnpSdp();
    void OnPnpComplete();
    /* Runs on the SDP (stack) thread and must not touch any session state. */
    static int ParseSdpResult(uint16_t serviceNum, const SdpService *serviceAry, HidSdpSnapshot &snapshot);
    static uint8_t ExtractCountryCode(const SdpService &service);
    static bool ParseHidDescInfo(const SdpService *serviceAry, std::vector<uint8_t> &descInfo);
    static uint8_t CheckAttributeValueLengthValid(SdpSequenceAttribute attribute);
    static void ApplyHidSdpService(const SdpService *serviceAry, HidSdpSnapshot &snapshot);
    /* Runs on the profile dispatcher: the only place that writes the SDP derived members. */
    void ApplySdpSnapshot(const HidSdpSnapshot &snapshot, int result);
    /* Descriptor is available: open UHID if the channels are configured already. */
    void ProceedAfterDescriptorReady();

    int SendGapRequestSecurity(bool isIncoming, uint16_t lcid, uint8_t id);
    /* Accept rule for one incoming connect request on the given PSM. */
    bool AcceptIncomingConnection(uint16_t lpsm, uint16_t lcid) const;
    void StartCtrlConnect();
    void TryOpenComplete();
    void OpenUhidAndNotify();
    void SendSetProtocol(uint8_t protocol);
    /* Log and inject one INPUT report received on the interrupt channel. */
    void HandleInputReport(const uint8_t *payload, uint16_t len);
    void NotifyExternalState(HidHostConnState state);
    /* Report the terminal state, then hand the session entry back to the profile. */
    void NotifyDisconnectedAndRecycle();
    void CleanupLocal();
    void ResetChannels();

    static void SdpCallback(const BtAddr *addr, const SdpService *serviceAry, uint16_t serviceNum, void *context);
    static void PnpSdpCallback(const BtAddr *addr, const SdpService *serviceAry, uint16_t serviceNum, void *context);
    static void OutgoingSecurityCallback(uint16_t result, GapServiceSecurityInfo security, void *context);
    static void IncomingSecurityCallback(uint16_t result, GapServiceSecurityInfo security, void *context);
    /* L2CAP connect callbacks. */
    static void ConnectControlReqCallback(const BtAddr *addr, uint16_t lcid, int result, void *context);
    static void ConnectInterruptReqCallback(const BtAddr *addr, uint16_t lcid, int result, void *context);

    static uint8_t GetPduType(uint8_t header);
    static uint8_t GetPduParam(uint8_t header);

    BtAddr addr_ {};
    std::string addrStr_;
    /* HID_HOST_CONN_STATE_* value; CONNECTED means both channels are configured. */
    int state_ = 0;
    /* Control channel (PSM 0x11): sends SET_PROTOCOL/GET_REPORT PDUs. */
    uint16_t ctrlLcid_ = 0;
    uint8_t ctrlId_ = 0;
    /* Interrupt channel (PSM 0x13): carries INPUT reports from the peer. */
    uint16_t intrLcid_ = 0;
    /* HID_HOST_CONN_FLAGS_* bitmap; all four config flags (0x1E) are required. */
    uint8_t connFlags_ = 0;

    PnpInformation pnpInf_ {};
    HidInformation hidInf_ {};
    /* A real report descriptor was received from SDP. */
    bool sdpDone_ = false;
    /* PnP (0x1200) query finished, either success or failure. */
    bool pnpDone_ = false;
    /* UHID created and CONNECTED already reported. */
    bool uhidOpened_ = false;
    /* Terminal state reported, removal queued: the entry must not be reused. */
    bool recycling_ = false;
    /* Keep UUID storage alive for SDP (API retains BtUuid*). */
    BtUuid sdpUuid_ {};
    BtUuid pnpUuid_ {};

    std::unique_ptr<HidHostUhid> uhid_;

    HidHostDevice(const HidHostDevice &) = delete;
    HidHostDevice &operator=(const HidHostDevice &) = delete;
};

}  // namespace bluetooth
}  // namespace OHOS

#endif  // STACK_PROFILE_HID_HOST_DEVICE_H
