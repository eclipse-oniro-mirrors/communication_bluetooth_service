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
#define LOG_TAG "bt_stack_hid_device"
#endif

#include "BrHidDevice.h"

#include <array>
#include <cstdlib>
#include <cstring>

#include "securec.h"

#include "btm.h"
#include "gap_if.h"
#include "l2cap_if.h"
#include "log.h"
#include "log_util.h"
#include "packet.h"
#include "sdp.h"

namespace OHOS {
namespace bluetooth {
namespace {

/* HID profile PSM values (Bluetooth Assigned Numbers). */
constexpr uint16_t HID_DEV_CONTROL_PSM = 0x0011;     /* HID Control channel */
constexpr uint16_t HID_DEV_INTERRUPT_PSM = 0x0013;   /* HID Interrupt channel */

/* L2CAP parameters: the default MTU 672 fits any HID report. */
constexpr uint16_t HID_DEV_L2CAP_MTU = 672;
constexpr uint16_t HID_DEV_L2CAP_FLUSH_TIMEOUT_INFINITE = 0xFFFF;
constexpr uint8_t HID_DEV_L2CAP_FCS_16BIT = 0x01;
constexpr uint16_t HID_DEV_L2CAP_SUCCESS = 0x0000;

/* HID service class UUID (Bluetooth Assigned Numbers). */
constexpr uint16_t HID_DEV_SERVICE_UUID = 0x1124;

/* HIDP opcode in the upper nibble of the header byte. */
constexpr uint8_t HID_DEV_PDU_HANDSHAKE = 0x00;
constexpr uint8_t HID_DEV_PDU_CONTROL = 0x10;
constexpr uint8_t HID_DEV_PDU_GET_REPORT = 0x40;
constexpr uint8_t HID_DEV_PDU_SET_REPORT = 0x50;
constexpr uint8_t HID_DEV_PDU_GET_PROTOCOL = 0x60;
constexpr uint8_t HID_DEV_PDU_SET_PROTOCOL = 0x70;
constexpr uint8_t HID_DEV_PDU_GET_IDLE = 0x80;
constexpr uint8_t HID_DEV_PDU_SET_IDLE = 0x90;
constexpr uint8_t HID_DEV_PDU_DATA = 0xA0;
constexpr uint8_t HID_DEV_PDU_DATC = 0xB0;

/* Header byte layout: opcode in bits 4-7, report type in bits 0-3. */
constexpr uint8_t HID_DEV_PDU_OPCODE_MASK = 0xF0;
constexpr uint8_t HID_DEV_PDU_REPORT_TYPE_MASK = 0x0F;
constexpr uint8_t HID_DEV_PDU_HEADER_LEN = 1;

/* HIDP handshake result codes (payload of a HANDSHAKE PDU). */
constexpr uint8_t HID_DEV_HS_SUCCESS = 0x00;
constexpr uint8_t HID_DEV_HS_ERR_UNSUPPORTED_REQUEST = 0x03;
constexpr uint8_t HID_DEV_HS_PAYLOAD_LEN = 1;

/* HIDP protocol mode. */
constexpr uint8_t HID_DEV_PROTOCOL_BOOT = 0x00;
constexpr uint8_t HID_DEV_PROTOCOL_REPORT = 0x01;

/* HID device subclass (SDP attribute 0x0202, top two bits). */
constexpr uint8_t HID_DEV_SUBCLASS_KEYBOARD = 0x40;
constexpr uint8_t HID_DEV_SUBCLASS_POINTING = 0x80;
constexpr uint8_t HID_DEV_SUBCLASS_COMBO = 0xC0;

/* Report type nibble of the PDU header (lower 4 bits). */
constexpr uint8_t HID_DEV_REPORT_TYPE_OTHER = 0x00;
constexpr uint8_t HID_DEV_REPORT_TYPE_INPUT = 0x01;
constexpr uint8_t HID_DEV_REPORT_TYPE_OUTPUT = 0x02;
constexpr uint8_t HID_DEV_REPORT_TYPE_FEATURE = 0x03;

/* Class of device presented to the remote host. */
constexpr uint32_t HID_DEV_COD_KEYBOARD = 0x0540;
constexpr uint32_t HID_DEV_COD_POINTING = 0x0580;
constexpr uint32_t HID_DEV_COD_COMBO = 0x05C0;

/* Boot mode report sizes: mouse = buttons + X + Y, keyboard = 8 bytes. */
constexpr uint16_t HID_DEV_BOOT_MOUSE_REPORT_LEN = 3;
constexpr uint16_t HID_DEV_BOOT_KEYBOARD_REPORT_LEN = 8;

/* HID report descriptor item layout (HID 1.11, 6.2.2). */
constexpr uint8_t HID_DEV_ITEM_LONG_MASK = 0xFC;
constexpr uint8_t HID_DEV_ITEM_LONG_PREFIX = 0xFC;
constexpr uint8_t HID_DEV_ITEM_LONG_HEADER_LEN = 3;
constexpr uint8_t HID_DEV_ITEM_GLOBAL_REPORT_ID = 0x84;  /* 0x85 with size bits */
constexpr uint8_t HID_DEV_ITEM_SIZE_MASK = 0x03;
constexpr uint8_t HID_DEV_ITEM_SIZE_4BYTES = 0x03;
constexpr uint8_t HID_DEV_ITEM_4BYTE_DATA_LEN = 4;

/* SDP record values. */
constexpr uint16_t HID_DEV_UUID_PROTOCOL_L2CAP = 0x0100;
constexpr uint16_t HID_DEV_UUID_PROTOCOL_HIDP = 0x0011;
constexpr uint16_t HID_DEV_UUID_BROWSE_GROUP_PUBLIC_ROOT = 0x1002;
constexpr uint16_t HID_DEV_PROFILE_VERSION_1_0 = 0x0100;
constexpr uint16_t HID_DEV_RELEASE_NUMBER = 0x0100;
constexpr uint16_t HID_DEV_PARSER_VERSION = 0x0111;
constexpr uint16_t HID_DEV_SDP_LANGUAGE_EN = 0x656E;
constexpr uint16_t HID_DEV_SDP_ENCODING_UTF8 = 0x006A;
constexpr uint16_t HID_DEV_UUID_NUM = 1;
constexpr uint16_t HID_DEV_PROTOCOL_DESC_NUM = 2;

/* HID record SDP attribute IDs. */
constexpr uint16_t HID_DEV_ATTR_RELNUM = 0x0200;
constexpr uint16_t HID_DEV_ATTR_PARSER_VERSION = 0x0201;
constexpr uint16_t HID_DEV_ATTR_DEVICE_SUBCLASS = 0x0202;
constexpr uint16_t HID_DEV_ATTR_COUNTRY_CODE = 0x0203;
constexpr uint16_t HID_DEV_ATTR_HID_DESCRIPTOR_LIST = 0x0206;

/* SDP data element headers used to build the HIDDescriptorList (0x0206). */
constexpr uint8_t HID_DEV_SDP_DE_SEQUENCE_8 = 0x35;
constexpr uint8_t HID_DEV_SDP_DE_UINT8 = 0x08;
constexpr uint8_t HID_DEV_SDP_DE_STRING_8 = 0x25;
constexpr uint8_t HID_DEV_SDP_DESCRIPTOR_TYPE_REPORT = 0x22;
/* 08 22 25 <len> */
constexpr uint16_t HID_DEV_SDP_HID_DESC_HEADER_LEN = 4;
constexpr uint16_t HID_DEV_REPORT_DESC_MAX_LEN = 0xFF;
constexpr uint16_t HID_DEV_SDP_HID_DESC_BUF_SIZE = 512;

/* HCI disconnect reason: remote user terminated the connection. */
constexpr uint8_t HID_DEV_HCI_ERR_PEER_USER = 0x13;

/* A Report ID byte travels in the DATA PDU only when the descriptor declares one. */
bool HidDescHasReportId(const uint8_t *desc, uint16_t len)
{
    if (desc == nullptr) {
        return false;
    }
    uint16_t offset = 0;
    while (offset < len) {
        uint8_t item = desc[offset];
        if ((item & HID_DEV_ITEM_LONG_MASK) == HID_DEV_ITEM_LONG_PREFIX) {
            if (offset + 1 >= len) {
                break;
            }
            offset = static_cast<uint16_t>(offset + HID_DEV_ITEM_LONG_HEADER_LEN + desc[offset + 1]);
            continue;
        }
        if ((item & HID_DEV_ITEM_LONG_MASK) == HID_DEV_ITEM_GLOBAL_REPORT_ID) {
            return true;
        }
        uint8_t dataSize = item & HID_DEV_ITEM_SIZE_MASK;
        offset = static_cast<uint16_t>(
            offset + 1 + ((dataSize == HID_DEV_ITEM_SIZE_4BYTES) ? HID_DEV_ITEM_4BYTE_DATA_LEN : dataSize));
    }
    return false;
}

/* Every early return after record creation must go through it. */
bt_status_t DestroySdpRecordAndFail(uint32_t &handle, const char *reason)
{
    HILOGE("HID Dev RegisterSdpRecord failed: %{public}s (handle=%{public}u), destroy it", reason, handle);
    (void)SDP_DeregisterServiceRecord(handle);
    (void)SDP_DestroyServiceRecord(handle);
    handle = 0;
    return BT_STATUS_FAIL;
}

/* ---- HIDP header decoding ---- */

uint8_t HidPduTransaction(const uint8_t *data)
{
    return data[0] & HID_DEV_PDU_OPCODE_MASK;
}

/* Report type, or the HID_CONTROL parameter (same bits). */
uint8_t HidPduReportType(const uint8_t *data)
{
    return data[0] & HID_DEV_PDU_REPORT_TYPE_MASK;
}

uint16_t HidPduBodyLen(uint16_t len)
{
    return (len > HID_DEV_PDU_HEADER_LEN) ? static_cast<uint16_t>(len - HID_DEV_PDU_HEADER_LEN) : 0;
}

uint8_t HidPduReportId(const uint8_t *data, uint16_t len)
{
    return (len > HID_DEV_PDU_HEADER_LEN) ? data[HID_DEV_PDU_HEADER_LEN] : 0;
}

/* Only valid when HidPduBodyLen(len) > 0. */
uint8_t *HidPduBody(const uint8_t *data)
{
    return const_cast<uint8_t *>(data + HID_DEV_PDU_HEADER_LEN);
}

uint8_t HidDevReportTypeNibble(bthd_report_type_t type)
{
    switch (type) {
        case BTHD_REPORT_TYPE_INPUT:
        case BTHD_REPORT_TYPE_INTRDATA:
            return HID_DEV_REPORT_TYPE_INPUT;
        case BTHD_REPORT_TYPE_OUTPUT:
            return HID_DEV_REPORT_TYPE_OUTPUT;
        case BTHD_REPORT_TYPE_FEATURE:
            return HID_DEV_REPORT_TYPE_FEATURE;
        default:
            return HID_DEV_REPORT_TYPE_OTHER;
    }
}

/* Only pure pointing devices use the 3-byte boot mouse report. */
uint16_t HidDevBootReportLen(uint32_t deviceSubclass)
{
    bool isPointing = ((deviceSubclass & HID_DEV_SUBCLASS_POINTING) != 0) &&
        ((deviceSubclass & HID_DEV_SUBCLASS_KEYBOARD) == 0);
    return isPointing ? HID_DEV_BOOT_MOUSE_REPORT_LEN : HID_DEV_BOOT_KEYBOARD_REPORT_LEN;
}

}  // namespace

BrHidDevice &BrHidDevice::GetInstance()
{
    static BrHidDevice instance;
    return instance;
}

bool BrHidDevice::PostTask(const std::function<void()> &task)
{
    HILOGD("post task");
    if (dispatcher_ == nullptr || !ready_.load()) {
        HILOGE("dispatcher is not running, task dropped");
        return false;
    }
    if (!dispatcher_->PostTask(task)) {
        HILOGE("post task failed, task dropped");
        return false;
    }
    return true;
}

void BrHidDevice::NotifyConnectionState(RawAddress *bdAddr, bthd_connection_state_t state)
{
    HILOGI("HID Dev NotifyConnectionState state=%{public}d", state);
    if (callbacks_ != nullptr && callbacks_->connection_state_cb != nullptr) {
        callbacks_->connection_state_cb(bdAddr, state);
    }
}

void BrHidDevice::RawToBtAddr(const RawAddress &raw, BtAddr *addr)
{
    int ret = memcpy_s(addr->addr, sizeof(addr->addr), raw.address, RawAddress::kLength);
    if (ret != EOK) {
        HILOGE("HID Dev RawToBtAddr copy failed, ret=%{public}d", ret);
    }
    addr->type = 0; /* public */
}

void BrHidDevice::OnHdSendData(uint16_t lcid, int result)
{
    HILOGI("HID Dev OnHdSendData lcid=%{public}u result=%{public}d", lcid, result);
    if (result != 0) {
        HILOGE("HID Dev send data failed result=%{public}d lcid=%{public}u", result, lcid);
        /* bthd_callbacks_t has no send-complete slot, so failures are only logged. */
    }
}

/* The real result arrives here; non-zero means the PSM is already taken. */
void BrHidDevice::OnHidServiceRegistered(uint16_t lpsm, int result)
{
    HILOGI("HID Dev L2CAP register psm=0x%{public}x result=%{public}d", lpsm, result);
}

void BrHidDevice::SendControlPdu(uint8_t header, const uint8_t *payload, uint8_t payloadLen)
{
    uint16_t lcid = session_.controlLcid;
    if (lcid == 0) {
        HILOGE("HID Dev SendControlPdu no control channel");
        return;
    }
    Packet *pkt = PacketMalloc(0, 0, static_cast<uint32_t>(payloadLen) + HID_DEV_PDU_HEADER_LEN);
    if (pkt == nullptr) {
        HILOGE("HID Dev SendControlPdu PacketMalloc failed");
        return;
    }
    (void)PacketPayloadWrite(pkt, &header, 0, HID_DEV_PDU_HEADER_LEN);
    if (payload != nullptr && payloadLen > 0) {
        (void)PacketPayloadWrite(pkt, payload, HID_DEV_PDU_HEADER_LEN, payloadLen);
    }
    if (L2CIF_SendData(lcid, pkt, OnHdSendData) != 0) {
        HILOGE("HID Dev SendControlPdu L2CIF_SendData failed");
    }
    PacketFree(pkt);
}

void BrHidDevice::HandleControlPdu(const uint8_t *data, uint16_t len)
{
    if (data == nullptr || len < HID_DEV_PDU_HEADER_LEN) {
        HILOGE("HID Dev HandleControlPdu invalid data");
        return;
    }
    uint8_t opcode = HidPduTransaction(data);
    uint8_t reportType = HidPduReportType(data);
    HILOGI("HID Dev HandleControlPdu opcode=0x%{public}x reportType=0x%{public}x len=%{public}u",
        opcode, reportType, len);

    switch (opcode) {
        case HID_DEV_PDU_GET_REPORT:
            HandleGetReport(reportType, data, len);
            break;
        case HID_DEV_PDU_SET_REPORT:
            HandleSetReport(reportType, data, len);
            break;
        case HID_DEV_PDU_GET_PROTOCOL:
            HandleGetProtocol();
            break;
        case HID_DEV_PDU_SET_PROTOCOL:
            HandleSetProtocol(reportType, data, len);
            break;
        case HID_DEV_PDU_GET_IDLE:
            HandleGetIdle();
            break;
        case HID_DEV_PDU_SET_IDLE:
            /* Deprecated by the spec but still sent by boot keyboards. */
            HILOGI("HID Dev SET_IDLE received, replying SUCCESS");
            SendControlPdu(HID_DEV_PDU_HANDSHAKE, &HID_DEV_HS_SUCCESS, HID_DEV_HS_PAYLOAD_LEN);
            break;
        case HID_DEV_PDU_CONTROL:
            HandleVcUnplug(reportType);
            break;
        case HID_DEV_PDU_DATA:
        case HID_DEV_PDU_DATC:
            HandleOutputData(data, len);
            break;
        case HID_DEV_PDU_HANDSHAKE:
            /* Ack or error from the Host: nothing to do. */
            break;
        default:
            /* Without it the Host stalls on this and all later transactions. */
            HILOGI("HID Dev HandleControlPdu unhandled opcode=0x%{public}x, reply unsupported", opcode);
            SendControlPdu(HID_DEV_PDU_HANDSHAKE, &HID_DEV_HS_ERR_UNSUPPORTED_REQUEST, HID_DEV_HS_PAYLOAD_LEN);
            break;
    }
}

/* HIDP 7.4.1 allows exactly one reply: never send DATA and HANDSHAKE. */
void BrHidDevice::HandleGetReport(uint8_t reportType, const uint8_t *data, uint16_t len)
{
    std::vector<uint8_t> desc = app_.descriptor;
    bthd_get_report_callback getCb = (callbacks_ != nullptr) ? callbacks_->get_report_cb : nullptr;
    if (reportType == HID_DEV_REPORT_TYPE_OTHER && !desc.empty()) {
        SendControlPdu(HID_DEV_PDU_DATA | HID_DEV_REPORT_TYPE_OTHER, desc.data(),
            static_cast<uint8_t>(desc.size()));
        return;
    }
    if (getCb == nullptr) {
        SendControlPdu(HID_DEV_PDU_HANDSHAKE, &HID_DEV_HS_ERR_UNSUPPORTED_REQUEST, HID_DEV_HS_PAYLOAD_LEN);
        return;
    }
    getCb(reportType, HidPduReportId(data, len), HidPduBodyLen(len));
}

/* Ack after the callback so the Host does not time out. */
void BrHidDevice::HandleSetReport(uint8_t reportType, const uint8_t *data, uint16_t len)
{
    bthd_set_report_callback setCb = (callbacks_ != nullptr) ? callbacks_->set_report_cb : nullptr;
    if (setCb != nullptr) {
        setCb(reportType, HidPduReportId(data, len), HidPduBodyLen(len), HidPduBody(data));
    }
    SendControlPdu(HID_DEV_PDU_HANDSHAKE, &HID_DEV_HS_SUCCESS, HID_DEV_HS_PAYLOAD_LEN);
}

/* Reply the current mode: 0 = Boot, 1 = Report. */
void BrHidDevice::HandleGetProtocol()
{
    uint8_t mode = app_.protocolMode;
    SendControlPdu(HID_DEV_PDU_DATA | HID_DEV_REPORT_TYPE_OTHER, &mode, HID_DEV_HS_PAYLOAD_LEN);
}

/* Mode rides in the header nibble (0x70/0x71); boot keyboards may use the data byte. */
void BrHidDevice::HandleSetProtocol(uint8_t reportType, const uint8_t *data, uint16_t len)
{
    bthd_set_protocol_callback setCb = (callbacks_ != nullptr) ? callbacks_->set_protocol_cb : nullptr;
    app_.protocolMode = (reportType == HID_DEV_REPORT_TYPE_OTHER) ? HID_DEV_PROTOCOL_BOOT : HID_DEV_PROTOCOL_REPORT;
    if (len > HID_DEV_PDU_HEADER_LEN && reportType == HID_DEV_REPORT_TYPE_OTHER) {
        app_.protocolMode = (data[HID_DEV_PDU_HEADER_LEN] != 0) ? HID_DEV_PROTOCOL_REPORT : HID_DEV_PROTOCOL_BOOT;
    }
    uint8_t mode = app_.protocolMode;
    if (setCb != nullptr) {
        setCb(mode);
    }
    SendControlPdu(HID_DEV_PDU_HANDSHAKE, &HID_DEV_HS_SUCCESS, HID_DEV_HS_PAYLOAD_LEN);
}

/* Idle rate is always 0. */
void BrHidDevice::HandleGetIdle()
{
    uint8_t idleRate = 0;
    SendControlPdu(HID_DEV_PDU_DATA | HID_DEV_REPORT_TYPE_OTHER, &idleRate, HID_DEV_HS_PAYLOAD_LEN);
}

/* Ack first, then notify, otherwise the Host waits for a timeout. */
void BrHidDevice::HandleVcUnplug(uint8_t parameter)
{
    HILOGI("HID Dev HID_CONTROL parameter=0x%{public}x", parameter);
    SendControlPdu(HID_DEV_PDU_HANDSHAKE, &HID_DEV_HS_SUCCESS, HID_DEV_HS_PAYLOAD_LEN);
    bthd_vc_unplug_callback cb = (callbacks_ != nullptr) ? callbacks_->vc_unplug_cb : nullptr;
    if (cb != nullptr) {
        cb();
    }
}

/* Host output/interrupt data on the control channel. */
void BrHidDevice::HandleOutputData(const uint8_t *data, uint16_t len)
{
    bthd_intr_data_callback cb = (callbacks_ != nullptr) ? callbacks_->intr_data_cb : nullptr;
    if (cb == nullptr) {
        return;
    }
    cb(HidPduReportId(data, len), HidPduBodyLen(len), HidPduBody(data));
}

/* Without our Configure Request the Host may never open the interrupt channel. */
void BrHidDevice::OnConnectRspConfigReq(uint16_t lcid, int result)
{
    HILOGI("HID Dev OnConnectRspConfigReq lcid=%{public}u result=%{public}d", lcid, result);
    if (result != 0) {
        HILOGE("HID Dev ConnectRsp failed, skip ConfigReq result=%{public}d", result);
        return;
    }

    L2capConfigInfo config {};
    config.mtu = HID_DEV_L2CAP_MTU;
    config.flushTimeout = HID_DEV_L2CAP_FLUSH_TIMEOUT_INFINITE;
    config.fcs = HID_DEV_L2CAP_FCS_16BIT;
    L2CIF_ConfigReq(lcid, &config, nullptr);
    HILOGI("HID Dev ConfigReq sent lcid=%{public}u mtu=%{public}u", lcid, config.mtu);
}

void BrHidDevice::OnRecvConnectionReq(
    uint16_t lcid, uint8_t id, const L2capConnectionInfo *info, uint16_t lpsm, void *ctx)
{
    (void)ctx;
    BrHidDevice &self = GetInstance();
    HILOGI("HID Dev OnRecvConnectionReq lcid=%{public}u lpsm=0x%{public}x", lcid, lpsm);

    /* info only lives for this call: copy it before posting. */
    L2capConnectionInfo connInfo = {};
    bool hasInfo = (info != nullptr);
    if (hasInfo) {
        connInfo = *info;
    }
    /* Post before answering: an accepted channel with no task would leak. */
    if (!self.PostTask([&self, lcid, lpsm, hasInfo, connInfo]() {
            self.HandleConnectionReq(lcid, lpsm, hasInfo, connInfo);
        })) {
        HILOGE("HID Dev reject connection lcid=%{public}u: dispatcher stopped", lcid);
        L2CIF_ConnectRsp(lcid, id, L2CAP_NO_RESOURCES_AVAILABLE, HID_DEV_L2CAP_SUCCESS, nullptr);
        return;
    }
    L2CIF_ConnectRsp(lcid, id, HID_DEV_L2CAP_SUCCESS, HID_DEV_L2CAP_SUCCESS, OnConnectRspConfigReq);
}

void BrHidDevice::HandleConnectionReq(uint16_t lcid, uint16_t lpsm, bool hasInfo, const L2capConnectionInfo &info)
{
    /* One channel per PSM: release the duplicate, never overwrite. */
    if (((lpsm == HID_DEV_CONTROL_PSM) && (session_.controlLcid != 0)) ||
        ((lpsm == HID_DEV_INTERRUPT_PSM) && (session_.interruptLcid != 0))) {
        HILOGE("HID Dev duplicate channel lcid=%{public}u psm=0x%{public}x", lcid, lpsm);
        L2CIF_DisconnectionReq(lcid, nullptr);
        return;
    }
    bool newSession = (session_.controlLcid == 0) && (session_.interruptLcid == 0);
    RawAddress reqPeer {};
    if (hasInfo) {
        reqPeer.FromOctets(info.addr.addr);
    }
    /* One session per peer: a second host must not mix its channels into this one.
     * The recorded peer stays empty when the first channel carried no info, so the
     * comparison only applies once a peer is actually known. */
    if (!newSession && hasInfo && !session_.peer.IsEmpty() && (reqPeer != session_.peer)) {
        HILOGE("HID Dev channel from another peer lcid=%{public}u psm=0x%{public}x", lcid, lpsm);
        L2CIF_DisconnectionReq(lcid, nullptr);
        return;
    }
    /* The first channel owns the peer record. */
    if (newSession && hasInfo) {
        session_.peer = reqPeer;
        session_.aclHandle = info.handle;
        HILOGI("HID Dev peer=%{public}s", GetEncryptAddr(session_.peer.ToStringForLogging()).c_str());
    }
    bthd_connection_state_t notifyState = BTHD_CONN_STATE_CONNECTING;
    bool needNotify = false;
    if (lpsm == HID_DEV_CONTROL_PSM) {
        session_.controlLcid = lcid;
        needNotify = true;
        /* Control may arrive after interrupt (PSM interleaving). */
        notifyState = (session_.interruptLcid != 0) ? BTHD_CONN_STATE_CONNECTED : BTHD_CONN_STATE_CONNECTING;
    } else if (lpsm == HID_DEV_INTERRUPT_PSM) {
        session_.interruptLcid = lcid;
        if (session_.controlLcid != 0) {
            needNotify = true;
            notifyState = BTHD_CONN_STATE_CONNECTED;
        }
    }
    if (needNotify) {
        session_.state = notifyState;
        RawAddress peer = session_.peer;
        NotifyConnectionState(&peer, notifyState);
    }
}

void BrHidDevice::OnRecvConfigReq(uint16_t lcid, uint8_t id, const L2capConfigInfo *cfg, void *ctx)
{
    (void)ctx;
    HILOGI("HID Dev OnRecvConfigReq BEGIN lcid=%{public}u id=%{public}u",
           lcid, id);

    if (cfg != nullptr) {
        HILOGI("HID Dev Config mtu=%{public}u, flushTimeout=%{public}u, fcs=%{public}u",
            cfg->mtu, cfg->flushTimeout, cfg->fcs);
        HILOGI("HID Dev Config mode=%{public}u, maxTransmit=%{public}u, txWindowSize=%{public}u, "
               "rxWindowSize=%{public}u, retransmissionTimeout=%{public}u, monitorTimeout=%{public}u, mps=%{public}u",
            cfg->rfc.mode, cfg->rfc.maxTransmit, cfg->rfc.txWindowSize, cfg->rfc.rxWindowSize,
            cfg->rfc.retransmissionTimeout, cfg->rfc.monitorTimeout, cfg->rfc.mps);
    }

    int ret = L2CIF_ConfigRsp(lcid, id, cfg, HID_DEV_L2CAP_SUCCESS, nullptr);
    HILOGI("HID Dev OnRecvConfigReq ConfigRsp ret=%{public}d lcid=%{public}u",
        ret, lcid);
}

void BrHidDevice::OnRecvData(uint16_t lcid, Packet *pkt, void *ctx)
{
    HILOGI("HID Dev OnRecvData lcid=%{public}u", lcid);
    (void)ctx;
    if (pkt == nullptr) {
        return;
    }
    BrHidDevice &self = GetInstance();

    Buffer *buf = PacketContinuousPayload(pkt);
    uint16_t len = static_cast<uint16_t>(PacketPayloadSize(pkt));
    if (buf == nullptr || len == 0) {
        HILOGE("HID Dev OnRecvData empty payload, drop it");
        return;
    }
    /* L2CAP frees pkt right after this callback: copy the payload before posting. */
    uint8_t *data = static_cast<uint8_t *>(BufferPtr(buf));
    std::vector<uint8_t> payload(data, data + len);
    if (!self.PostTask([&self, lcid, payload]() {
            self.HandleRecvData(lcid, payload);
        })) {
        HILOGE("HID Dev drop data lcid=%{public}u: dispatcher stopped", lcid);
    }
}

void BrHidDevice::HandleRecvData(uint16_t lcid, const std::vector<uint8_t> &data)
{
    uint16_t len = static_cast<uint16_t>(data.size());
    if (lcid == session_.controlLcid) {
        HandleControlPdu(data.data(), len);
        return;
    }
    /* Data on the interrupt channel from the Host. */
    bthd_intr_data_callback intrCb = (callbacks_ != nullptr) ? callbacks_->intr_data_cb : nullptr;
    if (lcid == session_.interruptLcid && intrCb != nullptr) {
        intrCb(HidPduReportId(data.data(), len), HidPduBodyLen(len), HidPduBody(data.data()));
    }
}

void BrHidDevice::OnRecvDisconnectionReq(uint16_t lcid, uint8_t id, void *ctx)
{
    (void)ctx;
    BrHidDevice &self = GetInstance();
    HILOGI("HID Dev OnRecvDisconnectionReq lcid=%{public}u", lcid);
    L2CIF_DisconnectionRsp(lcid, id, nullptr);
    /* Peer is released; a dropped task only leaves a stale lcid. */
    if (!self.PostTask([&self, lcid]() {
            self.HandleChannelClosed(lcid);
        })) {
        HILOGE("HID Dev channel close not tracked lcid=%{public}u: dispatcher stopped", lcid);
    }
}

void BrHidDevice::OnDisconnectAbnormal(uint16_t lcid, uint8_t reason, void *ctx)
{
    (void)ctx;
    (void)reason;
    BrHidDevice &self = GetInstance();
    HILOGI("HID Dev OnDisconnectAbnormal lcid=%{public}u", lcid);
    if (!self.PostTask([&self, lcid]() {
            self.HandleChannelClosed(lcid);
        })) {
        HILOGE("HID Dev abnormal close not tracked lcid=%{public}u: dispatcher stopped", lcid);
    }
}

void BrHidDevice::HandleChannelClosed(uint16_t lcid)
{
    if (lcid == session_.controlLcid) {
        session_.controlLcid = 0;
    }
    if (lcid == session_.interruptLcid) {
        session_.interruptLcid = 0;
    }
    RawAddress peer = session_.peer;
    /* Both channels gone: drop the whole session. */
    if (session_.controlLcid == 0 && session_.interruptLcid == 0 &&
        session_.state != BTHD_CONN_STATE_DISCONNECTED) {
        session_ = Session{};
        NotifyConnectionState(&peer, BTHD_CONN_STATE_DISCONNECTED);
    }
}

void BrHidDevice::OnRecvConnectionRsp(
    uint16_t lcid, const L2capConnectionInfo *info, uint16_t result, uint16_t status, void *ctx)
{
    (void)info;
    (void)result;
    (void)status;
    (void)ctx;
    HILOGI("HID Dev OnRecvConnectionRsp lcid=%{public}u", lcid);
}

void BrHidDevice::OnRecvConfigRsp(uint16_t lcid, const L2capConfigInfo *cfg, uint16_t result, void *ctx)
{
    (void)cfg;
    (void)result;
    (void)ctx;
    HILOGI("HID Dev OnRecvConfigRsp lcid=%{public}u", lcid);
}

void BrHidDevice::OnRecvDisconnectionRsp(uint16_t lcid, void *ctx)
{
    (void)ctx;
    BrHidDevice &self = GetInstance();
    HILOGI("HID Dev OnRecvDisconnectionRsp lcid=%{public}u", lcid);
    /* The channel is gone on both sides: track it, or a stale lcid keeps the session
     * looking busy and the next connect looks like a duplicate. */
    if (!self.PostTask([&self, lcid]() {
            self.HandleChannelClosed(lcid);
        })) {
        HILOGE("HID Dev disconnect rsp not tracked lcid=%{public}u: dispatcher stopped", lcid);
    }
}

void BrHidDevice::OnRemoteBusy(uint16_t lcid, uint8_t isBusy, void *ctx)
{
    (void)isBusy;
    (void)ctx;
    HILOGI("HID Dev OnRemoteBusy lcid=%{public}u", lcid);
}

/* ---- SDP service record registration ----------------------------------- */

/* 0x0001 ServiceClassIDList + 0x0004 ProtocolDescriptorList. */
void BrHidDevice::AddServiceAndProtocolDescriptors()
{
    BtUuid classId = {};
    classId.type = BT_UUID_16;
    classId.uuid16 = HID_DEV_SERVICE_UUID;
    (void)SDP_AddServiceClassIdList(sdpHandle_, &classId, HID_DEV_UUID_NUM);

    BtUuid l2capUuid = {};
    l2capUuid.type = BT_UUID_16;
    l2capUuid.uuid16 = HID_DEV_UUID_PROTOCOL_L2CAP;

    BtUuid hidpUuid = {};
    hidpUuid.type = BT_UUID_16;
    hidpUuid.uuid16 = HID_DEV_UUID_PROTOCOL_HIDP;

    SdpProtocolDescriptor protocolDesc[HID_DEV_PROTOCOL_DESC_NUM] = {};

    protocolDesc[0].protocolUuid = l2capUuid;
    protocolDesc[0].parameterNumber = 1;
    protocolDesc[0].parameter[0].type = SDP_TYPE_UINT_16;
    protocolDesc[0].parameter[0].value = HID_DEV_CONTROL_PSM;

    protocolDesc[1].protocolUuid = hidpUuid;
    protocolDesc[1].parameterNumber = 0;

    (void)SDP_AddProtocolDescriptorList(sdpHandle_, protocolDesc, HID_DEV_PROTOCOL_DESC_NUM);
}

/* 0x0005, 0x0006, 0x0009 and 0x000D descriptors. */
void BrHidDevice::AddBrowseGroupAndProfileDescriptors()
{
    BtUuid browseUuid = {};
    browseUuid.type = BT_UUID_16;
    browseUuid.uuid16 = HID_DEV_UUID_BROWSE_GROUP_PUBLIC_ROOT;

    (void)SDP_AddBrowseGroupList(sdpHandle_, &browseUuid, HID_DEV_UUID_NUM);

    SdpLanguageBaseAttributeId languageBaseAttr = {};
    languageBaseAttr.languageIdentifier = HID_DEV_SDP_LANGUAGE_EN;
    languageBaseAttr.characterEncodingIdentifier = HID_DEV_SDP_ENCODING_UTF8;
    languageBaseAttr.baseAttributeId = SDP_ATTRIBUTE_PRIMARY_LANGUAGE_BASE;
    (void)SDP_AddLanguageBaseAttributeIdList(sdpHandle_, &languageBaseAttr, HID_DEV_UUID_NUM);

    SdpProfileDescriptor hidProfileDescriptor[1] = {};

    hidProfileDescriptor[0].profileUuid.type = BT_UUID_16;
    hidProfileDescriptor[0].profileUuid.uuid16 = HID_DEV_SERVICE_UUID;
    hidProfileDescriptor[0].versionNumber = HID_DEV_PROFILE_VERSION_1_0;

    (void)SDP_AddBluetoothProfileDescriptorList(sdpHandle_, hidProfileDescriptor, HID_DEV_UUID_NUM);

    /* Without it the Host opens only the control channel. */
    SdpAdditionalProtocolDescriptor interruptDesc = {};
    interruptDesc.protocolDescriptorNumber = HID_DEV_PROTOCOL_DESC_NUM;
    interruptDesc.parameter[0].protocolUuid.type = BT_UUID_16;
    interruptDesc.parameter[0].protocolUuid.uuid16 = HID_DEV_UUID_PROTOCOL_L2CAP;
    interruptDesc.parameter[0].parameterNumber = 1;
    interruptDesc.parameter[0].parameter[0].type = SDP_TYPE_UINT_16;
    interruptDesc.parameter[0].parameter[0].value = HID_DEV_INTERRUPT_PSM;
    interruptDesc.parameter[1].protocolUuid.type = BT_UUID_16;
    interruptDesc.parameter[1].protocolUuid.uuid16 = HID_DEV_UUID_PROTOCOL_HIDP;
    interruptDesc.parameter[1].parameterNumber = 0;
    (void)SDP_AddAdditionalProtocolDescriptorList(sdpHandle_, &interruptDesc, HID_DEV_UUID_NUM);
}

/* 0x0200-0x0203 attributes and 0x0100-0x0102 names. */
void BrHidDevice::AddHidAttributes(const bthd_app_param_t *appParam)
{
    if (appParam == nullptr) {
        HILOGE("HID Dev AddHidAttributes appParam is null");
        return;
    }
    uint16_t releaseNumber = HID_DEV_RELEASE_NUMBER;
    SDP_AddAttribute(sdpHandle_, HID_DEV_ATTR_RELNUM, SDP_TYPE_UINT_16, &releaseNumber, sizeof(releaseNumber));

    uint16_t parserVersion = HID_DEV_PARSER_VERSION;
    SDP_AddAttribute(sdpHandle_, HID_DEV_ATTR_PARSER_VERSION, SDP_TYPE_UINT_16, &parserVersion,
        sizeof(parserVersion));

    uint8_t subclass = appParam->subclass;
    SDP_AddAttribute(sdpHandle_, HID_DEV_ATTR_DEVICE_SUBCLASS, SDP_TYPE_UINT_8, &subclass, sizeof(subclass));

    uint8_t countryCode = 0;
    SDP_AddAttribute(sdpHandle_, HID_DEV_ATTR_COUNTRY_CODE, SDP_TYPE_UINT_8, &countryCode, sizeof(countryCode));

    if (appParam->name != nullptr && appParam->name[0] != '\0') {
        (void)SDP_AddServiceName(sdpHandle_, SDP_ATTRIBUTE_PRIMARY_LANGUAGE_BASE,
            appParam->name, static_cast<uint16_t>(std::strlen(appParam->name)));
    }
    if (appParam->description != nullptr && appParam->description[0] != '\0') {
        (void)SDP_AddServiceDescription(sdpHandle_, SDP_ATTRIBUTE_PRIMARY_LANGUAGE_BASE,
            appParam->description, static_cast<uint16_t>(std::strlen(appParam->description)));
    }
    if (appParam->provider != nullptr && appParam->provider[0] != '\0') {
        (void)SDP_AddProviderName(sdpHandle_, SDP_ATTRIBUTE_PRIMARY_LANGUAGE_BASE,
            appParam->provider, static_cast<uint16_t>(std::strlen(appParam->provider)));
    }
}

/* 0x0206 HIDDescriptorList, built from the upper layer's report descriptor. */
bt_status_t BrHidDevice::AddHidDescriptorList(const bthd_app_param_t *appParam)
{
    if (appParam->desc_list == nullptr || appParam->desc_list_len <= 0) {
        return DestroySdpRecordAndFail(sdpHandle_, "no report descriptor provided");
    }
    const uint8_t *reportDesc = appParam->desc_list;
    uint16_t reportLen = static_cast<uint16_t>(appParam->desc_list_len);

    /* The 8-bit length encoding caps the descriptor at 255 bytes. */
    if (reportLen > HID_DEV_REPORT_DESC_MAX_LEN) {
        return DestroySdpRecordAndFail(sdpHandle_, "report descriptor too long (>255)");
    }

    /* SDP_AddSequenceAttribute emits the outer element; only the inner one is built. */
    uint16_t innerLen = HID_DEV_SDP_HID_DESC_HEADER_LEN + reportLen;
    if (innerLen > HID_DEV_REPORT_DESC_MAX_LEN) {
        return DestroySdpRecordAndFail(sdpHandle_, "HID descriptor sequence too long");
    }

    std::array<uint8_t, HID_DEV_SDP_HID_DESC_BUF_SIZE> hidDesc{};
    uint16_t pos = 0;

    hidDesc[pos++] = HID_DEV_SDP_DE_SEQUENCE_8;
    hidDesc[pos++] = static_cast<uint8_t>(innerLen);

    hidDesc[pos++] = HID_DEV_SDP_DE_UINT8;
    hidDesc[pos++] = HID_DEV_SDP_DESCRIPTOR_TYPE_REPORT;

    hidDesc[pos++] = HID_DEV_SDP_DE_STRING_8;
    hidDesc[pos++] = static_cast<uint8_t>(reportLen);

    if (memcpy_s(hidDesc.data() + pos, hidDesc.size() - pos, reportDesc, reportLen) != EOK) {
        return DestroySdpRecordAndFail(sdpHandle_, "copy report descriptor failed");
    }
    pos += reportLen;

    if (SDP_AddSequenceAttribute(sdpHandle_, HID_DEV_ATTR_HID_DESCRIPTOR_LIST, hidDesc.data(), pos) != BT_SUCCESS) {
        return DestroySdpRecordAndFail(sdpHandle_, "HIDDescriptorList 0x0206 failed");
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t BrHidDevice::RegisterSdpRecord(const bthd_app_param_t *appParam)
{
    HILOGI("HID Dev RegisterSdpRecord enter appParam=%{public}p", appParam);
    if (appParam == nullptr) {
        HILOGE("HID Dev RegisterSdpRecord appParam is nullptr");
        return BT_STATUS_FAIL;
    }
    sdpHandle_ = SDP_CreateServiceRecord();
    if (sdpHandle_ == 0) {
        HILOGE("HID Dev RegisterSdpRecord SDP_CreateServiceRecord failed");
        return BT_STATUS_FAIL;
    }

    AddServiceAndProtocolDescriptors();
    AddBrowseGroupAndProfileDescriptors();
    AddHidAttributes(appParam);

    if (AddHidDescriptorList(appParam) != BT_STATUS_SUCCESS) {
        return BT_STATUS_FAIL;
    }

    if (SDP_RegisterServiceRecord(sdpHandle_) != BT_SUCCESS) {
        return DestroySdpRecordAndFail(sdpHandle_, "SDP_RegisterServiceRecord failed");
    }

    HILOGI("HID Dev SDP record registered, handle=%{public}u", sdpHandle_);
    return BT_STATUS_SUCCESS;
}

bt_status_t BrHidDevice::Init(bthd_callbacks_t *callbacks)
{
    HILOGI("BRHdInit enter");
    if (callbacks == nullptr) {
        HILOGE("BRHdInit invalid callbacks");
        return BT_STATUS_PARM_INVALID;
    }
    if (dispatcher_ == nullptr) {
        dispatcher_ = std::make_unique<utility::Dispatcher>("hid_device-dispatcher");
    }
    dispatcher_->Initialize();
    if (!dispatcher_->PostTaskAndWait([this, callbacks]() {
            callbacks_ = callbacks;
            ready_ = true;
        })) {
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

void BrHidDevice::Cleanup()
{
    HILOGI("BRHdCleanup enter");
    ready_ = false;
    /* Stop it first: inflight tasks touch the state below. */
    if (dispatcher_ != nullptr) {
        dispatcher_->Uninitialize();
    }
    /* After the join: blocking stack calls are safe, nothing else touches the state. */
    CleanupTask();
    HILOGI("BRHdCleanup done");
}

void BrHidDevice::CleanupTask()
{
    uint16_t controlLcid = session_.controlLcid;
    uint16_t interruptLcid = session_.interruptLcid;
    callbacks_ = nullptr;
    /* Otherwise a later RegisterApp is rejected as already registered. */
    app_ = AppContext{};
    session_ = Session{};
    ReleaseChannelsAndServices(controlLcid, interruptLcid);
}

/* HID subclass bits map to CoD 0x0540 / 0x0580 / 0x05C0. */
void BrHidDevice::SetClassOfDevice(const bthd_app_param_t *appParam)
{
    uint32_t cod = HID_DEV_COD_POINTING;
    if (appParam != nullptr) {
        switch (appParam->subclass) {
            case HID_DEV_SUBCLASS_KEYBOARD:
                cod = HID_DEV_COD_KEYBOARD;
                break;
            case HID_DEV_SUBCLASS_POINTING:
                cod = HID_DEV_COD_POINTING;
                break;
            case HID_DEV_SUBCLASS_COMBO:
                cod = HID_DEV_COD_COMBO;
                break;
            default:
                cod = HID_DEV_COD_POINTING;
                break;
        }
    }
    HILOGI("HID Dev set CoD=0x%{public}x subclass=0x%{public}x", cod,
        appParam != nullptr ? appParam->subclass : 0);
    if (GAPIF_SetClassOfDevice(cod) != BT_SUCCESS) {
        HILOGE("HID Dev set class of device failed");
    }
}

bt_status_t BrHidDevice::RegisterL2capServices()
{
    if (L2CIF_RegisterService(HID_DEV_CONTROL_PSM, &deviceL2capCallback, nullptr, OnHidServiceRegistered) != 0) {
        HILOGE("BRHdRegisterApp register control channel failed");
        return BT_STATUS_FAIL;
    }
    if (L2CIF_RegisterService(HID_DEV_INTERRUPT_PSM, &deviceL2capCallback, nullptr, OnHidServiceRegistered) != 0) {
        /* Otherwise the PSM stays taken and HID Device silently stops working. */
        HILOGE("BRHdRegisterApp register interrupt channel failed, rollback control psm");
        (void)L2CIF_DeregisterService(HID_DEV_CONTROL_PSM, nullptr);
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

void BrHidDevice::DeregisterL2capServices()
{
    (void)L2CIF_DeregisterService(HID_DEV_CONTROL_PSM, nullptr);
    (void)L2CIF_DeregisterService(HID_DEV_INTERRUPT_PSM, nullptr);
}

/* Closes both channels, then drops the L2CAP services and the SDP record. */
void BrHidDevice::ReleaseChannelsAndServices(uint16_t controlLcid, uint16_t interruptLcid)
{
    bool deregisterServices = servicesRegistered_;
    servicesRegistered_ = false;
    uint32_t sdpHandle = sdpHandle_;
    sdpHandle_ = 0;
    /* Blocking stack calls: dispatcher thread, or teardown after join. */
    if (controlLcid != 0) {
        L2CIF_DisconnectionReq(controlLcid, nullptr);
    }
    if (interruptLcid != 0) {
        L2CIF_DisconnectionReq(interruptLcid, nullptr);
    }
    if (deregisterServices) {
        DeregisterL2capServices();
    }
    if (sdpHandle != 0) {
        (void)SDP_DeregisterServiceRecord(sdpHandle);
        (void)SDP_DestroyServiceRecord(sdpHandle);
    }
}

/* Needed to answer descriptor-type GET_REPORT. */
void BrHidDevice::CacheDescriptor(const bthd_app_param_t *appParam)
{
    app_.descriptor.clear();
    app_.reportIdDeclared = false;
    if (appParam != nullptr && appParam->desc_list != nullptr && appParam->desc_list_len > 0) {
        app_.descriptor.assign(appParam->desc_list, appParam->desc_list + appParam->desc_list_len);
        app_.reportIdDeclared = HidDescHasReportId(app_.descriptor.data(),
            static_cast<uint16_t>(app_.descriptor.size()));
    }
    HILOGI("BRHdRegisterApp descLen=%{public}u reportIdDeclared=%{public}d",
        static_cast<uint32_t>(app_.descriptor.size()), static_cast<int>(app_.reportIdDeclared));
}

BrHidDevice::AppParamSnapshot BrHidDevice::MakeSnapshot(const bthd_app_param_t *appParam)
{
    AppParamSnapshot snap;
    if (appParam == nullptr) {
        return snap;
    }
    snap.subclass = appParam->subclass;
    if (appParam->name != nullptr) {
        snap.name = appParam->name;
    }
    if (appParam->description != nullptr) {
        snap.description = appParam->description;
    }
    if (appParam->provider != nullptr) {
        snap.provider = appParam->provider;
    }
    if (appParam->desc_list != nullptr && appParam->desc_list_len > 0) {
        snap.descriptor.assign(appParam->desc_list, appParam->desc_list + appParam->desc_list_len);
    }
    return snap;
}

bt_status_t BrHidDevice::RegisterApp(bthd_app_param_t *appParam, bthd_qos_param_t *inQos, bthd_qos_param_t *outQos)
{
    (void)inQos;
    (void)outQos;
    AppParamSnapshot snap = MakeSnapshot(appParam);
    bt_status_t ret = BT_STATUS_FAIL;
    if (dispatcher_ == nullptr || !dispatcher_->PostTaskAndWait([this, &snap, &ret]() {
            ret = RegisterAppTask(snap);
        })) {
        return BT_STATUS_NOT_READY;
    }
    return ret;
}

bt_status_t BrHidDevice::RegisterAppTask(const AppParamSnapshot &snap)
{
    if (app_.registered) {
        HILOGE("BRHdRegisterApp already registered");
        return BT_STATUS_BUSY;
    }
    if (callbacks_ == nullptr) {
        HILOGE("BRHdRegisterApp not initialized");
        return BT_STATUS_NOT_READY;
    }
    bthd_application_state_callback appCb = callbacks_->application_state_cb;
    /* Rebuild the caller parameter from the snapshot. */
    bthd_app_param_t appParam = {};
    appParam.subclass = snap.subclass;
    appParam.desc_list = snap.descriptor.empty() ? nullptr : const_cast<uint8_t *>(snap.descriptor.data());
    appParam.desc_list_len = static_cast<int>(snap.descriptor.size());
    appParam.name = snap.name.empty() ? nullptr : snap.name.c_str();
    appParam.description = snap.description.empty() ? nullptr : snap.description.c_str();
    appParam.provider = snap.provider.empty() ? nullptr : snap.provider.c_str();

    SetClassOfDevice(&appParam);
    if (RegisterL2capServices() != BT_STATUS_SUCCESS) {
        return BT_STATUS_FAIL;
    }
    servicesRegistered_ = true;
    /* Roll back L2CAP too, or the upper layer sees success without a record. */
    if (RegisterSdpRecord(&appParam) != BT_STATUS_SUCCESS) {
        HILOGE("BRHdRegisterApp register SDP record failed, rollback L2CAP services");
        DeregisterL2capServices();
        servicesRegistered_ = false;
        return BT_STATUS_FAIL;
    }
    app_.registered = true;
    session_.state = BTHD_CONN_STATE_DISCONNECTED;
    app_.deviceSubclass = snap.subclass;
    app_.protocolMode = HID_DEV_PROTOCOL_REPORT; /* reset to Report mode on (re)registration */
    CacheDescriptor(&appParam);
    if (appCb != nullptr) {
        appCb(nullptr, BTHD_APP_STATE_REGISTERED);
    }
    HILOGI("BRHdRegisterApp success subclass=0x%{public}x", app_.deviceSubclass);
    return BT_STATUS_SUCCESS;
}

bt_status_t BrHidDevice::UnregisterApp()
{
    HILOGI("BRHdUnregisterApp enter");
    bt_status_t ret = BT_STATUS_FAIL;
    if (dispatcher_ == nullptr || !dispatcher_->PostTaskAndWait([this, &ret]() {
            ret = UnregisterAppTask();
        })) {
        return BT_STATUS_NOT_READY;
    }
    return ret;
}

bt_status_t BrHidDevice::UnregisterAppTask()
{
    if (!app_.registered) {
        return BT_STATUS_NOT_READY;
    }
    /* Tear-down does not trigger OnRecvDisconnectionReq, so the state is reported here. */
    RawAddress peer = session_.peer;
    bool notifyDisconnected = (session_.state != BTHD_CONN_STATE_DISCONNECTED);
    uint16_t controlLcid = session_.controlLcid;
    uint16_t interruptLcid = session_.interruptLcid;
    bthd_application_state_callback appCb =
        (callbacks_ != nullptr) ? callbacks_->application_state_cb : nullptr;
    app_ = AppContext{};
    session_ = Session{};
    ReleaseChannelsAndServices(controlLcid, interruptLcid);
    if (notifyDisconnected) {
        NotifyConnectionState(&peer, BTHD_CONN_STATE_DISCONNECTED);
    }
    if (appCb != nullptr) {
        appCb(nullptr, BTHD_APP_STATE_NOT_REGISTERED);
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t BrHidDevice::Connect(RawAddress *bdAddr)
{
    HILOGI("BRHdConnect enter");
    if (bdAddr == nullptr) {
        HILOGE("BRHdConnect invalid bdAddr");
        return BT_STATUS_PARM_INVALID;
    }
    RawAddress peer = *bdAddr;
    bt_status_t ret = BT_STATUS_FAIL;
    if (dispatcher_ == nullptr || !dispatcher_->PostTaskAndWait([this, &peer, &ret]() {
            ret = ConnectTask(peer);
        })) {
        return BT_STATUS_NOT_READY;
    }
    return ret;
}

bt_status_t BrHidDevice::ConnectTask(const RawAddress &bdAddr)
{
    /* Reject a connect that races UnregisterApp. */
    if (!app_.registered) {
        HILOGE("BRHdConnect not registered");
        return BT_STATUS_NOT_READY;
    }
    /* One session at a time: overwriting orphans the previous channels. */
    if ((session_.state != BTHD_CONN_STATE_DISCONNECTED) ||
        (session_.controlLcid != 0) || (session_.interruptLcid != 0)) {
        HILOGE("BRHdConnect busy, state=%{public}d ctrl=%{public}u intr=%{public}u",
            session_.state, session_.controlLcid, session_.interruptLcid);
        return BT_STATUS_BUSY;
    }
    RawAddress peer = bdAddr;
    session_.peer = peer;
    session_.state = BTHD_CONN_STATE_CONNECTING;
    NotifyConnectionState(&peer, BTHD_CONN_STATE_CONNECTING);

    /* The Host opens both channels once the ACL link is up. */
    BtAddr addr = {};
    RawToBtAddr(bdAddr, &addr);
    if (BTM_AclConnect(&addr) != 0) {
        HILOGE("BRHdConnect BTM_AclConnect failed");
        /* Report the terminal state. */
        session_ = Session{};
        NotifyConnectionState(&peer, BTHD_CONN_STATE_DISCONNECTED);
        return BT_STATUS_FAIL;
    }
    HILOGI("BRHdConnect ACL connect initiated");
    return BT_STATUS_SUCCESS;
}

bt_status_t BrHidDevice::Disconnect()
{
    HILOGI("BRHdDisconnect enter");
    /* Fire-and-forget, but a dropped task is a failure. */
    if (!PostTask([this]() {
            (void)DisconnectTask();
        })) {
        HILOGE("BRHdDisconnect task dropped: dispatcher stopped");
        return BT_STATUS_NOT_READY;
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t BrHidDevice::DisconnectTask()
{
    uint16_t controlLcid = session_.controlLcid;
    uint16_t interruptLcid = session_.interruptLcid;
    uint16_t aclHandle = session_.aclHandle;
    RawAddress peer = session_.peer;
    /* Idle session: nothing to report. */
    bool hasSession = (controlLcid != 0) || (interruptLcid != 0) || (aclHandle != 0) ||
        (session_.state != BTHD_CONN_STATE_DISCONNECTED);
    session_ = Session{};
    if (controlLcid != 0) {
        L2CIF_DisconnectionReq(controlLcid, nullptr);
    }
    if (interruptLcid != 0) {
        L2CIF_DisconnectionReq(interruptLcid, nullptr);
    }
    if (aclHandle != 0) {
        (void)BTM_AclDisconnect(aclHandle, HID_DEV_HCI_ERR_PEER_USER);
    }
    if (hasSession) {
        NotifyConnectionState(&peer, BTHD_CONN_STATE_DISCONNECTED);
    }
    return BT_STATUS_SUCCESS;
}

/* DATA PDU: [header 0xA0|type][report id?][payload]. Boot mode drops the id and
 * truncates the payload to the fixed boot size. */
Packet *BrHidDevice::BuildReportPdu(uint8_t reportTypeNibble, uint8_t id, const uint8_t *payload, uint16_t len) const
{
    /* The id byte depends on the descriptor, not on id != 0. */
    bool addReportId = (app_.protocolMode == HID_DEV_PROTOCOL_REPORT) && app_.reportIdDeclared && (id != 0);
    uint32_t dataOffset = HID_DEV_PDU_HEADER_LEN;
    if (app_.protocolMode == HID_DEV_PROTOCOL_BOOT) {
        uint16_t bootLen = HidDevBootReportLen(app_.deviceSubclass);
        len = (len > bootLen) ? bootLen : len;
    } else if (addReportId) {
        dataOffset += 1;
    }

    Packet *pkt = PacketMalloc(0, 0, static_cast<uint32_t>(len) + dataOffset);
    if (pkt == nullptr) {
        return nullptr;
    }
    uint8_t header = HID_DEV_PDU_DATA | reportTypeNibble;
    (void)PacketPayloadWrite(pkt, &header, 0, HID_DEV_PDU_HEADER_LEN);
    if (dataOffset > HID_DEV_PDU_HEADER_LEN) {
        (void)PacketPayloadWrite(pkt, &id, HID_DEV_PDU_HEADER_LEN, 1);
    }
    if (len > 0 && payload != nullptr) {
        (void)PacketPayloadWrite(pkt, payload, dataOffset, len);
    }
    return pkt;
}

bt_status_t BrHidDevice::SendReport(bthd_report_type_t type, uint8_t id, uint16_t len, uint8_t *pData)
{
    HILOGI("BRHdSendReport type=%{public}d id=%{public}u len=%{public}u", type, id, len);
    /* pData is caller owned: copy it before returning. */
    std::vector<uint8_t> payload;
    if (pData != nullptr && len > 0) {
        payload.assign(pData, pData + len);
    }
    bt_status_t ret = BT_STATUS_FAIL;
    if (dispatcher_ == nullptr || !dispatcher_->PostTaskAndWait([this, type, id, len, payload, &ret]() {
            ret = SendReportTask(type, id, len, payload);
        })) {
        return BT_STATUS_NOT_READY;
    }
    return ret;
}

bt_status_t BrHidDevice::SendReportTask(
    bthd_report_type_t type, uint8_t id, uint16_t len, const std::vector<uint8_t> &payload)
{
    if (session_.interruptLcid == 0) {
        HILOGE("BRHdSendReport no interrupt channel");
        return BT_STATUS_NOT_READY;
    }
    if (payload.empty() && len > 0) {
        HILOGE("BRHdSendReport invalid pData");
        return BT_STATUS_PARM_INVALID;
    }
    /* The PDU layout depends on the cached protocol mode and descriptor. */
    Packet *pkt = BuildReportPdu(HidDevReportTypeNibble(type), id,
        payload.empty() ? nullptr : payload.data(), len);
    if (pkt == nullptr) {
        HILOGE("BRHdSendReport PacketMalloc failed");
        return BT_STATUS_NOMEM;
    }
    if (L2CIF_SendData(session_.interruptLcid, pkt, OnHdSendData) != 0) {
        HILOGE("BRHdSendReport L2CIF_SendData failed");
        PacketFree(pkt);
        return BT_STATUS_FAIL;
    }
    PacketFree(pkt);
    return BT_STATUS_SUCCESS;
}

bt_status_t BrHidDevice::ReportError(uint8_t error)
{
    HILOGI("BRHdReportError error=0x%{public}x", error);
    if (!PostTask([this, error]() {
            /* Error code rides in the HANDSHAKE payload. */
            SendControlPdu(HID_DEV_PDU_HANDSHAKE, &error, HID_DEV_HS_PAYLOAD_LEN);
        })) {
        HILOGE("BRHdReportError task dropped: dispatcher stopped");
        return BT_STATUS_NOT_READY;
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t BrHidDevice::VirtualCableUnplug()
{
    HILOGI("BRHdVirtualCableUnplug enter");
    if (!PostTask([this]() {
            /* The HANDSHAKE always needs its 1-byte result code. */
            SendControlPdu(HID_DEV_PDU_HANDSHAKE, &HID_DEV_HS_SUCCESS, HID_DEV_HS_PAYLOAD_LEN);
            (void)DisconnectTask();
        })) {
        HILOGE("BRHdVirtualCableUnplug task dropped: dispatcher stopped");
        return BT_STATUS_NOT_READY;
    }
    return BT_STATUS_SUCCESS;
}

}  // namespace bluetooth
}  // namespace OHOS
