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

#ifndef LOG_TAG
#define LOG_TAG "bt_stack_hid_host"
#endif

#include "hid_host_device.h"

#include <cstring>

#include "btm.h"
#include "buffer.h"
#include "hid_host_profile.h"
#include "log.h"
#include "log_util.h"
#include "packet.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {

namespace {
/* HID profile PSM values (Bluetooth Assigned Numbers). */
constexpr uint16_t HID_CONTROL_PSM = 0x0011;
constexpr uint16_t HID_INTERRUPT_PSM = 0x0013;

/* "AA:BB:CC:DD:EE:FF" plus the terminator. */
constexpr uint16_t BT_ADDR_STR_BUF_LEN = 18;

constexpr uint16_t HID_HOST_MTU = 640;

constexpr int HID_HOST_SUCCESS = 0;

/* HID service class UUIDs. */
constexpr uint16_t HID_HOST_UUID_SERVCLASS_HID = 0x1124;
constexpr uint16_t HID_HOST_UUID_SERVCLASS_PNP = 0x1200;

/* Internal connection state; CONNECTED means both channels are configured. */
constexpr int HID_HOST_CONN_STATE_UNUSED = 0;
constexpr int HID_HOST_CONN_STATE_CONNECTING_CTRL = 1;
constexpr int HID_HOST_CONN_STATE_CONNECTING_INTR = 2;
constexpr int HID_HOST_CONN_STATE_CONFIG = 3;
constexpr int HID_HOST_CONN_STATE_CONNECTED = 4;
constexpr int HID_HOST_CONN_STATE_DISCONNECTING = 5;
constexpr int HID_HOST_CONN_STATE_SECURITY = 6;
constexpr int HID_HOST_CONN_STATE_SDP = 7;

/* Channel configuration flags: all four (0x1E) are required before the UHID stage. */
constexpr uint8_t HID_HOST_CONN_FLAGS_IS_ORIG = 0x01;
constexpr uint8_t HID_HOST_CONN_FLAGS_HIS_CTRL_CFG_DONE = 0x02;
constexpr uint8_t HID_HOST_CONN_FLAGS_MY_CTRL_CFG_DONE = 0x04;
constexpr uint8_t HID_HOST_CONN_FLAGS_HIS_INTR_CFG_DONE = 0x08;
constexpr uint8_t HID_HOST_CONN_FLAGS_MY_INTR_CFG_DONE = 0x10;
constexpr uint8_t HID_HOST_CONN_FLAGS_ALL_CONFIGURED = 0x1E;

/* HIDP header: transaction type in bits 4-7, parameter in bits 0-3. */
constexpr uint8_t HID_HOST_PDU_HEADER_LENGTH = 1;
constexpr uint8_t HID_HOST_SHIFT_OPERATION_4 = 4;

/* HIDP transaction types handled by the session. */
constexpr uint8_t HID_HOST_DATA_TYPE_HANDSHAKE = 0;
constexpr uint8_t HID_HOST_DATA_TYPE_CONTROL = 1;
constexpr uint8_t HID_HOST_DATA_TYPE_SET_PROTOCOL = 7;
constexpr uint8_t HID_HOST_DATA_TYPE_DATA = 10;
constexpr uint8_t HID_HOST_DATA_TYPE_DATAC = 11;

/* SDP attribute IDs of the PnP Information record (0x1200). */
constexpr uint16_t SDP_ATTRIBUTE_VENDOR_ID = 0x0201;
constexpr uint16_t SDP_ATTRIBUTE_PRODUCT_ID = 0x0202;
constexpr uint16_t SDP_ATTRIBUTE_VERSION = 0x0203;

/* SDP attribute IDs of the HID record (0x1124). */
constexpr uint16_t ATTR_ID_HID_DESCRIPTOR_LIST = 0x0206;
constexpr uint16_t ATTR_ID_HID_COUNTRY_CODE = 0x0203;

/* HID SDP search result. */
constexpr int HID_HOST_SDP_SUCCESS = 0;
constexpr int HID_HOST_SDP_FAILED = 1;

/* SDP query/parse helpers. */
constexpr uint16_t HID_HOST_CLASSID_NUM = 1;
constexpr int HID_HOST_ATTRIBUTE_LENGTH_UINT8 = 1;

/* SDP data element layout of the HID descriptor list (0x0206). */
constexpr uint8_t SDP_DE_TYPE_STRING = 4;
constexpr uint8_t HID_SDP_DESCRIPTOR_SIZE_BIT = 3;
constexpr uint8_t SDP_SIZE_MASK = 0x07;
constexpr uint8_t SDP_DE_SIZE_VAR_8 = 5;
constexpr uint8_t SDP_DE_SIZE_VAR_16 = 6;
constexpr uint8_t SDP_UINT8_LENGTH = 1;
constexpr uint8_t SDP_UINT16_LENGTH = 2;
/* Offset of the descriptor element header inside the 0x0206 attribute value. */
constexpr uint8_t DESCRIPTOR_LIST_SDP_OFFSET = 4;
constexpr uint8_t ONE_BYTE_OFFSET = 8;

constexpr uint16_t HCI_PAGE_TIMEOUT = 0x04;

/* SDP attribute range: all attributes of the record. */
constexpr uint16_t SDP_ATTRIBUTE_RANGE_START = 0x0000;
constexpr uint16_t SDP_ATTRIBUTE_RANGE_END = 0xFFFF;

/* SDP data element header (type/size byte) length. */
constexpr uint8_t SDP_DE_HEADER_LEN = 1;

/* L2CAP flush timeout meaning infinite retransmissions. */
constexpr uint16_t HID_HOST_L2CAP_FLUSH_TIMEOUT = 0xFFFF;

/* Nibble masks of the HIDP header byte. */
constexpr uint8_t HID_HOST_PDU_NIBBLE_MASK = 0x0F;

/* Sniff parameters: 48 slots (~60 ms) interval/latency, attempt 4, timeout 1. */
constexpr uint16_t HID_HOST_SNIFF_INTERVAL = 48;
constexpr uint16_t HID_HOST_SNIFF_ATTEMPT = 4;
constexpr uint16_t HID_HOST_SNIFF_TIMEOUT = 1;

/* Format a BT address as "AA:BB:CC:DD:EE:FF"; empty string on conversion failure. */
std::string BtAddrToString(const BtAddr &addr)
{
    char buf[BT_ADDR_STR_BUF_LEN] = {0};
    int ret = snprintf_s(buf, sizeof(buf), sizeof(buf) - 1, "%02X:%02X:%02X:%02X:%02X:%02X", addr.addr[0],
        addr.addr[1], addr.addr[2], addr.addr[3], addr.addr[4], addr.addr[5]);
    if (ret < 0) {
        return std::string();
    }
    return std::string(buf);
}

/* Read an SDP attribute value as a host-order number; false when unsupported. */
bool ReadSdpUint16Value(const SdpAttribute &attribute, uint16_t &number)
{
    auto *value = static_cast<uint8_t *>(attribute.attributeValue);
    if (value == nullptr) {
        return false;
    }
    if (attribute.attributeValueLength == SDP_UINT16_LENGTH) {
        /* The SDP layer already converted the value to host order, so it must be
         * read back as host order or the UHID ids are swapped. */
        return memcpy_s(&number, sizeof(number), value, sizeof(number)) == EOK;
    }
    if (attribute.attributeValueLength == SDP_UINT8_LENGTH) {
        number = value[0];
        return true;
    }
    return false;
}

/* Extract vendorId/productId/version from the PnP Information record (0x1200). */
void FillPnpInformation(const SdpService &service, PnpInformation &pnp)
{
    for (uint16_t i = 0; i < service.attributeNumber; i++) {
        const SdpAttribute &attribute = service.attribute[i];
        uint16_t number = 0;
        if (!ReadSdpUint16Value(attribute, number)) {
            continue;
        }
        if (attribute.attributeId == SDP_ATTRIBUTE_VENDOR_ID) {
            pnp.vendorId = number;
        } else if (attribute.attributeId == SDP_ATTRIBUTE_PRODUCT_ID) {
            pnp.productId = number;
        } else if (attribute.attributeId == SDP_ATTRIBUTE_VERSION) {
            pnp.version = number;
        }
    }
}
}  // namespace

HidHostDevice::HidHostDevice(const BtAddr &addr)
{
    addr_ = addr;
    addrStr_ = BtAddrToString(addr_);
    uhid_ = std::make_unique<HidHostUhid>(addrStr_);
}

HidHostDevice::~HidHostDevice()
{
    CleanupLocal();
}

bool HidHostDevice::IsSessionActive() const
{
    return (state_ != HID_HOST_CONN_STATE_UNUSED) || (ctrlLcid_ != 0) || (intrLcid_ != 0);
}

bool HidHostDevice::MatchesLcid(uint16_t lcid, bool *isControl) const
{
    if (lcid == 0) {
        return false;
    }
    if (lcid == ctrlLcid_) {
        if (isControl != nullptr) {
            *isControl = true;
        }
        return true;
    }
    if (lcid == intrLcid_) {
        if (isControl != nullptr) {
            *isControl = false;
        }
        return true;
    }
    return false;
}

void HidHostDevice::NotifyExternalState(HidHostConnState state)
{
    HidHostProfile::GetInstance().NotifyConnState(addr_, state);
}

void HidHostDevice::NotifyDisconnectedAndRecycle()
{
    /* Mark first: a Connect() re-entered from the callback below must not reuse this
     * terminal session. Queue the removal before reporting as well, so it runs ahead of
     * any task that re-entrant caller posts. */
    recycling_ = true;
    HidHostProfile::GetInstance().RemoveDeviceAsync(addrStr_, this);
    NotifyExternalState(HidHostConnState::DISCONNECTED);
}

void HidHostDevice::CleanupLocal()
{
    if (uhid_ != nullptr) {
        uhid_->Close();
        uhid_->Destroy();
    }
}

void HidHostDevice::ResetChannels()
{
    ctrlLcid_ = 0;
    intrLcid_ = 0;
    ctrlId_ = 0;
    connFlags_ = 0;
    state_ = HID_HOST_CONN_STATE_UNUSED;
    uhidOpened_ = false;
}

/* BT_SUCCESS only means the request was accepted; the result comes via NotifyExternalState(). */
int HidHostDevice::Connect()
{
    HILOGI("addr=%{public}s state=%{public}d", GetEncryptAddr(addrStr_).c_str(), state_);

    if (state_ == HID_HOST_CONN_STATE_CONNECTED) {
        NotifyExternalState(HidHostConnState::CONNECTED);
        return BT_SUCCESS;
    }
    if (state_ != HID_HOST_CONN_STATE_UNUSED) {
        HILOGE("state error state = %{public}d", state_);
        return BT_BAD_STATUS;
    }

    NotifyExternalState(HidHostConnState::CONNECTING);
    pnpInf_ = {};
    /* The descriptor comes from SDP only: drop the cached one for a fresh session. */
    hidInf_ = {};
    sdpDone_ = false;
    pnpDone_ = false;
    uhidOpened_ = false;
    /* The low-power keyboard only reports after the link enters sniff mode. */
    int policyRet = BTM_SetDefaultLinkPolicySettings(
        BTM_LINK_POLICY_ENABLE_ROLE_SWITCH | BTM_LINK_POLICY_ENABLE_SNIFF_MODE);
    HILOGI("set default link policy ret=%{public}d", policyRet);

    /* Only one ACL page path (GAP security → L2CAP). */
    state_ = HID_HOST_CONN_STATE_SDP;
    int ret = SendGapRequestSecurity(false, 0, 0);
    if (ret != BT_SUCCESS) {
        state_ = HID_HOST_CONN_STATE_UNUSED;
        sdpDone_ = false;
        NotifyDisconnectedAndRecycle();
        return ret;
    }
    return BT_SUCCESS;
}

int HidHostDevice::Disconnect()
{
    HILOGI("addr=%{public}s", GetEncryptAddr(addrStr_).c_str());

    if (state_ == HID_HOST_CONN_STATE_UNUSED) {
        CleanupLocal();
        NotifyDisconnectedAndRecycle();
        return BT_SUCCESS;
    }

    if ((ctrlLcid_ != 0) || (intrLcid_ != 0)) {
        state_ = HID_HOST_CONN_STATE_DISCONNECTING;
        if (intrLcid_ != 0) {
            L2CIF_DisconnectionReq(intrLcid_, nullptr);
        } else if (ctrlLcid_ != 0) {
            L2CIF_DisconnectionReq(ctrlLcid_, nullptr);
        }
        return BT_SUCCESS;
    }

    CleanupLocal();
    ResetChannels();
    NotifyDisconnectedAndRecycle();
    return BT_SUCCESS;
}

void HidHostDevice::ProceedAfterDescriptorReady()
{
    if (uhidOpened_) {
        return;
    }
    if (state_ == HID_HOST_CONN_STATE_CONNECTED ||
        ((connFlags_ & HID_HOST_CONN_FLAGS_ALL_CONFIGURED) == HID_HOST_CONN_FLAGS_ALL_CONFIGURED)) {
        OpenUhidAndNotify();
    }
}

int HidHostDevice::StartHidSdp()
{
    sdpUuid_.type = BT_UUID_16;
    sdpUuid_.uuid16 = HID_HOST_UUID_SERVCLASS_HID;
    SdpUuid sdpUUid;
    sdpUUid.uuidNum = HID_HOST_CLASSID_NUM;
    sdpUUid.uuid = &sdpUuid_;

    /* RANGE gets full HID attributes including DescriptorList sequence. */
    SdpAttributeIdList attributeIdList {};
    attributeIdList.type = SDP_TYPE_RANGE;
    attributeIdList.attributeIdRange.start = SDP_ATTRIBUTE_RANGE_START;
    attributeIdList.attributeIdRange.end = SDP_ATTRIBUTE_RANGE_END;

    int ret = SDP_ServiceSearchAttribute(&addr_, &sdpUUid, attributeIdList, this, SdpCallback);
    if (ret != BT_SUCCESS) {
        HILOGE("SDP_ServiceSearchAttribute failed ret=%{public}d", ret);
    }
    return ret;
}

/* PnP identity for UHID_CREATE, otherwise the kernel cannot identify the device. */
int HidHostDevice::StartPnpSdp()
{
    pnpUuid_.type = BT_UUID_16;
    pnpUuid_.uuid16 = HID_HOST_UUID_SERVCLASS_PNP;
    SdpUuid sdpUUid;
    sdpUUid.uuidNum = HID_HOST_CLASSID_NUM;
    sdpUUid.uuid = &pnpUuid_;

    SdpAttributeIdList attributeIdList {};
    attributeIdList.type = SDP_TYPE_RANGE;
    attributeIdList.attributeIdRange.start = SDP_ATTRIBUTE_RANGE_START;
    attributeIdList.attributeIdRange.end = SDP_ATTRIBUTE_RANGE_END;

    int ret = SDP_ServiceSearchAttribute(&addr_, &sdpUUid, attributeIdList, this, PnpSdpCallback);
    if (ret != BT_SUCCESS) {
        HILOGE("SDP_ServiceSearchAttribute(PnP) failed ret=%{public}d", ret);
    }
    return ret;
}

/* PnP is identity only: when parsing fails the ids stay 0 and the link continues. */
void HidHostDevice::PnpSdpCallback(const BtAddr *addr, const SdpService *serviceAry, uint16_t serviceNum, void *context)
{
    (void)addr;
    auto *device = static_cast<HidHostDevice *>(context);
    if (device == nullptr) {
        HILOGE("device is null");
        return;
    }

    PnpInformation pnp {};
    if (serviceNum > 0 && serviceAry != nullptr) {
        FillPnpInformation(serviceAry[0], pnp);
    }
    HILOGI("serviceNum=%{public}u vendorId=0x%{public}x productId=0x%{public}x "
        "version=0x%{public}x", serviceNum, pnp.vendorId, pnp.productId, pnp.version);

    bool posted = HidHostProfile::GetInstance().PostTask([device, pnp]() {
        if (HidHostProfile::GetInstance().FindByAddrString(device->GetAddrString()) != device) {
            return;
        }
        device->pnpInf_ = pnp;
        device->OnPnpComplete();
    });
    if (!posted) {
        /* Torn down: device may already be freed, log only. */
        HILOGE("post pnp result failed");
    }
}

void HidHostDevice::OnPnpComplete()
{
    pnpDone_ = true;
    HILOGI("done vendor=0x%{public}x product=0x%{public}x version=0x%{public}x state=%{public}d",
        pnpInf_.vendorId, pnpInf_.productId, pnpInf_.version, state_);
    if (state_ == HID_HOST_CONN_STATE_UNUSED || state_ == HID_HOST_CONN_STATE_DISCONNECTING) {
        HILOGI("ignore PnP result, session is not active");
        return;
    }
    /* Descriptor and PnP are ready: open UHID when the channels are configured. */
    ProceedAfterDescriptorReady();
}

/* Malformed records are skipped, not treated as a failure. */
uint8_t HidHostDevice::ExtractCountryCode(const SdpService &service)
{
    uint8_t countryCode = 0;
    for (uint16_t i = 0; i < service.attributeNumber; i++) {
        const SdpAttribute &attribute = service.attribute[i];
        if (attribute.attributeId != ATTR_ID_HID_COUNTRY_CODE ||
            attribute.attributeValueLength != HID_HOST_ATTRIBUTE_LENGTH_UINT8 ||
            attribute.attributeValue == nullptr) {
            continue;
        }
        countryCode = *static_cast<uint8_t *>(attribute.attributeValue);
    }
    return countryCode;
}

/* Returns HID_HOST_SDP_SUCCESS only when the descriptor was parsed. */
int HidHostDevice::ParseSdpResult(uint16_t serviceNum, const SdpService *serviceAry, HidSdpSnapshot &snapshot)
{
    if (serviceNum == 0 || serviceAry == nullptr) {
        return HID_HOST_SDP_FAILED;
    }
    ApplyHidSdpService(&serviceAry[0], snapshot);
    int result = HID_HOST_SDP_FAILED;
    if (ParseHidDescInfo(serviceAry, snapshot.descInfo)) {
        snapshot.countryCode = ExtractCountryCode(serviceAry[0]);
        snapshot.hasDescriptor = true;
        HILOGI("descLength=%{public}zu ctry=%{public}u", snapshot.descInfo.size(), snapshot.countryCode);
        result = HID_HOST_SDP_SUCCESS;
    }
    HILOGI("serviceNum=%{public}u seqAttr=%{public}u result=%{public}d", serviceNum,
        serviceAry[0].sequenceAttributeNumber, result);
    return result;
}

void HidHostDevice::SdpCallback(const BtAddr *addr, const SdpService *serviceAry, uint16_t serviceNum, void *context)
{
    (void)addr;
    auto *device = static_cast<HidHostDevice *>(context);
    if (device == nullptr) {
        HILOGE("device is null");
        return;
    }
    /* The SDP buffers are owned by the stack: copy the result before leaving this thread. */
    HidSdpSnapshot snapshot;
    int result = ParseSdpResult(serviceNum, serviceAry, snapshot);
    bool posted = HidHostProfile::GetInstance().PostTask([device, result, snapshot]() {
        if (HidHostProfile::GetInstance().FindByAddrString(device->GetAddrString()) == device) {
            device->ApplySdpSnapshot(snapshot, result);
        }
    });
    if (!posted) {
        /* device may already be freed here: log the result only. */
        HILOGE("post sdp result failed, result=%{public}d", result);
    }
}

void HidHostDevice::ApplyHidSdpService(const SdpService *service, HidSdpSnapshot &snapshot)
{
    if (service == nullptr) {
        return;
    }
    snapshot.serviceName = (service->serviceName != nullptr) ? service->serviceName : "";
    snapshot.serviceDescription = (service->serviceDescription != nullptr) ? service->serviceDescription : "";
    snapshot.providerName = (service->providerName != nullptr) ? service->providerName : "";
}

/* Runs on the profile dispatcher: the SDP derived session members are only written here. */
void HidHostDevice::ApplySdpSnapshot(const HidSdpSnapshot &snapshot, int result)
{
    hidInf_.serviceName = snapshot.serviceName;
    hidInf_.serviceDescription = snapshot.serviceDescription;
    hidInf_.providerName = snapshot.providerName;
    if (snapshot.hasDescriptor) {
        hidInf_.ctryCode = snapshot.countryCode;
        hidInf_.descInfo = snapshot.descInfo;
    }
    OnSdpComplete(result);
}

bool HidHostDevice::ParseHidDescInfo(const SdpService *serviceAry, std::vector<uint8_t> &descInfo)
{
    if (serviceAry == nullptr) {
        return false;
    }
    for (uint16_t i = 0; i < serviceAry[0].sequenceAttributeNumber; i++) {
        SdpSequenceAttribute attribute = serviceAry[0].sequenceAttribute[i];
        if (attribute.attributeValue == nullptr) {
            continue;
        }
        uint8_t headOffset = CheckAttributeValueLengthValid(attribute);
        if (headOffset == 0) {
            continue;
        }
        /* Bytes left from the descriptor element header to the end of the value. */
        uint16_t remain = static_cast<uint16_t>(attribute.attributeValueLength - headOffset);
        const uint8_t *element = attribute.attributeValue + headOffset;
        if (remain < static_cast<uint16_t>(SDP_DE_HEADER_LEN + SDP_UINT8_LENGTH)) {
            continue;
        }
        uint8_t type = element[0] >> HID_SDP_DESCRIPTOR_SIZE_BIT;
        uint8_t size = element[0] & SDP_SIZE_MASK;
        uint16_t descLength = 0;
        uint16_t dataOffset = 0;
        if ((type == SDP_DE_TYPE_STRING) && (size == SDP_DE_SIZE_VAR_8)) {
            descLength = element[SDP_DE_HEADER_LEN];
            dataOffset = SDP_DE_HEADER_LEN + SDP_UINT8_LENGTH;
        } else if ((type == SDP_DE_TYPE_STRING) && (size == SDP_DE_SIZE_VAR_16)) {
            if (remain < static_cast<uint16_t>(SDP_DE_HEADER_LEN + SDP_UINT16_LENGTH)) {
                continue;
            }
            descLength = static_cast<uint16_t>(
                (element[SDP_DE_HEADER_LEN] << ONE_BYTE_OFFSET) | element[SDP_DE_HEADER_LEN + SDP_UINT8_LENGTH]);
            dataOffset = SDP_DE_HEADER_LEN + SDP_UINT16_LENGTH;
        } else {
            HILOGE("error type or size!");
            return false;
        }
        if (descLength == 0) {
            return false;
        }
        /* The length is peer supplied, so it must stay inside the attribute value. */
        if (descLength > static_cast<uint16_t>(remain - dataOffset)) {
            return false;
        }
        descInfo.assign(element + dataOffset, element + dataOffset + descLength);
        return true;
    }
    return false;
}

uint8_t HidHostDevice::CheckAttributeValueLengthValid(SdpSequenceAttribute attribute)
{
    uint8_t offset = 0;
    if (attribute.attributeId != ATTR_ID_HID_DESCRIPTOR_LIST) {
        return offset;
    }
    if (attribute.attributeValue == nullptr) {
        HILOGE("attribute value is null!");
        return offset;
    }
    /* Read the element header only when the peer actually sent one. */
    if (attribute.attributeValueLength == 0) {
        HILOGE("attribute value is empty!");
        return 0;
    }
    if ((attribute.attributeValue[0] & SDP_SIZE_MASK) == SDP_DE_SIZE_VAR_8) {
        offset = DESCRIPTOR_LIST_SDP_OFFSET;
    } else if ((attribute.attributeValue[0] & SDP_SIZE_MASK) == SDP_DE_SIZE_VAR_16) {
        offset = DESCRIPTOR_LIST_SDP_OFFSET + 1;
    } else {
        HILOGE("first error size!");
        return 0;
    }
    /* The element header must be inside the value, otherwise the caller cannot read it. */
    if (attribute.attributeValueLength <= offset) {
        HILOGE("attribute length is error!");
        return 0;
    }
    return offset;
}

void HidHostDevice::OnSdpComplete(int result)
{
    HILOGI("result=%{public}d sdpDone=%{public}d state=%{public}d uhidOpened=%{public}d",
        result, sdpDone_, state_, uhidOpened_);
    if (result == HID_HOST_SDP_SUCCESS) {
        /* A late success must not start new queries on a torn down session. */
        if ((state_ == HID_HOST_CONN_STATE_UNUSED) || (state_ == HID_HOST_CONN_STATE_DISCONNECTING)) {
            HILOGW("sdp success on a torn down session, ignore");
            return;
        }
        sdpDone_ = true;
        HILOGI("got remote descriptor len=%{public}zu (UHID already up=%{public}d)",
            hidInf_.descInfo.size(), uhidOpened_);
        if (uhidOpened_) {
            /* The descriptor is fetched once per connection: this result is late. */
            HILOGW("descriptor arrived after UHID is up, ignore");
            return;
        }
        /* PnP failure does not block the link: the ids stay 0. */
        if (!pnpDone_) {
            if (StartPnpSdp() == BT_SUCCESS) {
                return; /* continues in PnpSdpCallback -> OnPnpComplete */
            }
            HILOGE("PnP query not started, continue with default ids");
            pnpDone_ = true; /* do not let TryOpenComplete wait for PnP forever */
        }
        /* Channels may be configured already (incoming path): open UHID now. */
        ProceedAfterDescriptorReady();
        return;
    }

    HILOGE("SDP failed, no HID descriptor available, disconnect");
    if (state_ != HID_HOST_CONN_STATE_CONNECTED || ctrlLcid_ == 0) {
        HILOGI("skip disconnect state=%{public}d ctrl=%{public}hu", state_, ctrlLcid_);
        return;
    }
    int ret = Disconnect();
    if (ret != BT_SUCCESS) {
        HILOGE("Disconnect failed ret=%{public}d", ret);
    }
}

void HidHostDevice::SendSetProtocol(uint8_t protocol)
{
    /* Only SET_PROTOCOL is sent; UHID OUTPUT/FEATURE/SET_REPORT are only logged. */
    if (ctrlLcid_ == 0) {
        HILOGE("no control channel");
        return;
    }
    Packet *packet = PacketMalloc(HID_HOST_PDU_HEADER_LENGTH, 0, 0);
    if (packet == nullptr) {
        HILOGE("PacketMalloc failed");
        return;
    }
    uint8_t *buf = static_cast<uint8_t *>(BufferPtr(PacketHead(packet)));
    buf[0] = static_cast<uint8_t>((HID_HOST_DATA_TYPE_SET_PROTOCOL << HID_HOST_SHIFT_OPERATION_4) |
        (protocol & HID_HOST_PDU_NIBBLE_MASK));
    int ret = L2CIF_SendData(ctrlLcid_, packet, nullptr);
    PacketFree(packet);
    HILOGI("protocol=%{public}u lcid=%{public}hu ret=%{public}d", protocol, ctrlLcid_,
        ret);
}

void HidHostDevice::OutgoingSecurityCallback(uint16_t result, GapServiceSecurityInfo security, void *context)
{
    (void)security;
    auto *device = static_cast<HidHostDevice *>(context);
    if (device == nullptr) {
        return;
    }
    bool posted = HidHostProfile::GetInstance().PostTask([device, result]() {
        if (HidHostProfile::GetInstance().FindByAddrString(device->GetAddrString()) == device) {
            device->OnOutgoingSecurityResult(result);
        }
    });
    if (!posted) {
        HILOGE("post outgoing security result failed, result=%{public}u", result);
    }
}

void HidHostDevice::IncomingSecurityCallback(uint16_t result, GapServiceSecurityInfo security, void *context)
{
    (void)security;
    auto *device = static_cast<HidHostDevice *>(context);
    if (device == nullptr) {
        return;
    }
    bool posted = HidHostProfile::GetInstance().PostTask([device, result]() {
        if (HidHostProfile::GetInstance().FindByAddrString(device->GetAddrString()) == device) {
            device->OnIncomingSecurityResult(result);
        }
    });
    if (!posted) {
        HILOGE("post incoming security result failed, result=%{public}u", result);
    }
}

void HidHostDevice::OnOutgoingSecurityResult(uint16_t result)
{
    HILOGI("result=%{public}u (0=ok,4=PAGE_TIMEOUT) state=%{public}d", result, state_);
    /* Ignore a late success on a torn down session. */
    if ((result == BT_SUCCESS) &&
        ((state_ == HID_HOST_CONN_STATE_UNUSED) || (state_ == HID_HOST_CONN_STATE_DISCONNECTING))) {
        HILOGW("stale security success ignored, state=%{public}d", state_);
        return;
    }
    connFlags_ = HID_HOST_CONN_FLAGS_IS_ORIG;
    if (result == BT_SUCCESS) {
        /* The default policy only affects later links, so apply it here too. */
        int lpRet = BTM_SetLinkPolicySettings(&addr_,
            BTM_LINK_POLICY_ENABLE_ROLE_SWITCH | BTM_LINK_POLICY_ENABLE_SNIFF_MODE);
        HILOGI("set link policy(per-link) ret=%{public}d", lpRet);
        StartCtrlConnect();
        return;
    } else if (result == HCI_PAGE_TIMEOUT) {
        HILOGE("PAGE_TIMEOUT, report DISCONNECTED without retry");
    } else {
        HILOGE("Request Security failed result=%{public}u, report DISCONNECTED", result);
    }
    state_ = HID_HOST_CONN_STATE_UNUSED;
    NotifyDisconnectedAndRecycle();
}

void HidHostDevice::OnIncomingSecurityResult(uint16_t result)
{
    HILOGI("result=%{public}u", result);
    if ((result == BT_SUCCESS) && (state_ == HID_HOST_CONN_STATE_SECURITY)) {
        state_ = HID_HOST_CONN_STATE_CONNECTING_INTR;
        L2CIF_ConnectRsp(ctrlLcid_, ctrlId_, L2CAP_CONNECTION_SUCCESSFUL, L2CAP_SUCCESS, nullptr);

        L2capConfigInfo l2capConfigInfo {};
        l2capConfigInfo.mtu = HID_HOST_MTU;
        l2capConfigInfo.flushTimeout = HID_HOST_L2CAP_FLUSH_TIMEOUT;
        if (L2CIF_ConfigReq(ctrlLcid_, &l2capConfigInfo, nullptr)) {
            HILOGE("L2CIF_ConfigReq failed.");
        }
        return;
    }
    if (result != BT_SUCCESS) {
        HILOGE("Request Security failed!");
        /* The peer is still waiting for the L2CAP response: answer before tearing down. */
        if (ctrlLcid_ != 0) {
            L2CIF_ConnectRsp(ctrlLcid_, ctrlId_, L2CAP_NO_RESOURCES_AVAILABLE, L2CAP_SUCCESS, nullptr);
        }
        /* ctrlLcid_/ctrlId_ were filled by the pending incoming request: reset them, or
         * FindByLcid() keeps routing later events to this dead session. */
        ResetChannels();
        NotifyDisconnectedAndRecycle();
    }
}

void HidHostDevice::StartCtrlConnect()
{
    HILOGI("start connect HID control");
    int ret = L2CIF_ConnectReq(&addr_, HID_CONTROL_PSM, HID_CONTROL_PSM, this, ConnectControlReqCallback);
    if (ret != BT_SUCCESS) {
        HILOGE("L2CIF_ConnectReq failed.");
        state_ = HID_HOST_CONN_STATE_UNUSED;
        NotifyDisconnectedAndRecycle();
        return;
    }
    state_ = HID_HOST_CONN_STATE_CONNECTING_CTRL;
}

int HidHostDevice::SendGapRequestSecurity(bool isIncoming, uint16_t lcid, uint8_t id)
{
    GapRequestSecurityParam param {};
    GapServiceSecurityInfo securityInfo {};
    param.context = this;
    if (isIncoming) {
        securityInfo = {INCOMING, HID_HOST, SEC_PROTOCOL_L2CAP, {.l2capPsm = HID_CONTROL_PSM}};
        param.callback = IncomingSecurityCallback;
        param.info = securityInfo;
        if (GAPIF_RequestSecurityAsync(&addr_, &param)) {
            HILOGE("GAPIF_RequestSecurityAsync INCOMING failed.");
            /* No security callback will come: reject the pending L2CAP request here. */
            L2CIF_ConnectRsp(lcid, id, L2CAP_NO_RESOURCES_AVAILABLE, L2CAP_SUCCESS, nullptr);
            return BT_BAD_STATUS;
        }
        ctrlLcid_ = lcid;
        ctrlId_ = id;
        state_ = HID_HOST_CONN_STATE_SECURITY;
    } else {
        securityInfo = {OUTGOING, HID_HOST, SEC_PROTOCOL_L2CAP, {.l2capPsm = HID_CONTROL_PSM}};
        param.callback = OutgoingSecurityCallback;
        param.info = securityInfo;
        if (GAPIF_RequestSecurityAsync(&addr_, &param)) {
            HILOGE("GAPIF_RequestSecurityAsync OUTGOING failed.");
            state_ = HID_HOST_CONN_STATE_UNUSED;
            NotifyDisconnectedAndRecycle();
            return BT_BAD_STATUS;
        }
    }
    return BT_SUCCESS;
}

void HidHostDevice::ConnectControlReqCallback(const BtAddr *addr, uint16_t lcid, int result, void *context)
{
    (void)addr;
    auto *device = static_cast<HidHostDevice *>(context);
    if (device == nullptr) {
        return;
    }
    /* L2CAP callbacks may run off the HID dispatcher; hop to avoid races with OnConnectionReq. */
    bool posted = HidHostProfile::GetInstance().PostTask([device, lcid, result]() {
        if (HidHostProfile::GetInstance().FindByAddrString(device->GetAddrString()) != device) {
            return;
        }
        if (result == BT_SUCCESS) {
            device->ctrlLcid_ = lcid;
            HILOGI("ConnectControlReqCallback ctrl lcid=%{public}hu", lcid);
        } else {
            HILOGE("ConnectControlReqCallback failed result=%{public}d", result);
            /* Reset, or the session stays in CONNECTING_CTRL. */
            device->ResetChannels();
            device->NotifyDisconnectedAndRecycle();
        }
    });
    if (!posted) {
        /* Nobody records this channel: release it. */
        HILOGE("post ctrl result failed lcid=%{public}hu result=%{public}d", lcid, result);
        if ((result == BT_SUCCESS) && (lcid != 0)) {
            L2CIF_DisconnectionReq(lcid, nullptr);
        }
    }
}

void HidHostDevice::ConnectInterruptReqCallback(const BtAddr *addr, uint16_t lcid, int result, void *context)
{
    (void)addr;
    auto *device = static_cast<HidHostDevice *>(context);
    if (device == nullptr) {
        return;
    }
    bool posted = HidHostProfile::GetInstance().PostTask([device, lcid, result]() {
        if (HidHostProfile::GetInstance().FindByAddrString(device->GetAddrString()) != device) {
            return;
        }
        if (result == BT_SUCCESS) {
            device->intrLcid_ = lcid;
            HILOGI("ConnectInterruptReqCallback intr lcid=%{public}hu", lcid);
        } else {
            HILOGE("ConnectInterruptReqCallback failed result=%{public}d", result);
            /* The control channel is already up: release it first, or it is orphaned. */
            if (device->ctrlLcid_ != 0) {
                L2CIF_DisconnectionReq(device->ctrlLcid_, nullptr);
            }
            device->ResetChannels();
            device->NotifyDisconnectedAndRecycle();
        }
    });
    if (!posted) {
        /* Nobody records this channel: release it. */
        HILOGE("post intr result failed lcid=%{public}hu result=%{public}d", lcid, result);
        if ((result == BT_SUCCESS) && (lcid != 0)) {
            L2CIF_DisconnectionReq(lcid, nullptr);
        }
    }
}

/* Peer initiated connect: accept only when this session owns no conflicting channel. */
bool HidHostDevice::AcceptIncomingConnection(uint16_t lpsm, uint16_t lcid) const
{
    if (lpsm == HID_INTERRUPT_PSM) {
        if (ctrlLcid_ == 0) {
            HILOGE("interrupt not accept, no control channel, lcid=%{public}hu", lcid);
            return false;
        }
        /* We are the originator: our own interrupt connect would collide with this one. */
        if ((connFlags_ & HID_HOST_CONN_FLAGS_IS_ORIG) && (intrLcid_ == 0)) {
            HILOGE("interrupt not accept, outbound connect in flight, lcid=%{public}hu", lcid);
            return false;
        }
        if (state_ != HID_HOST_CONN_STATE_CONNECTING_INTR && state_ != HID_HOST_CONN_STATE_CONFIG) {
            HILOGE("interrupt not accept, state=%{public}d", state_);
            return false;
        }
        return true;
    }
    /* Control PSM: only an idle session may accept, an outbound connect owns ctrlLcid_. */
    if (state_ != HID_HOST_CONN_STATE_UNUSED) {
        HILOGE("control not accept, state=%{public}d", state_);
        return false;
    }
    if ((ctrlLcid_ != 0) && (connFlags_ & HID_HOST_CONN_FLAGS_IS_ORIG)) {
        HILOGE("control not accept, outbound ctrlLcid=%{public}hu exists", ctrlLcid_);
        return false;
    }
    return true;
}

void HidHostDevice::OnConnectionReq(uint16_t lcid, uint8_t id, uint16_t lpsm)
{
    HILOGI("lcid=%{public}hu lpsm=0x%{public}x state=%{public}d", lcid, lpsm, state_);

    if (!AcceptIncomingConnection(lpsm, lcid)) {
        L2CIF_ConnectRsp(lcid, id, L2CAP_NO_RESOURCES_AVAILABLE, L2CAP_SUCCESS, nullptr);
        return;
    }

    HILOGI("accept incoming HID lcid=%{public}hu lpsm=0x%{public}x state=%{public}d", lcid, lpsm, state_);
    NotifyExternalState(HidHostConnState::CONNECTING);
    if (lpsm == HID_INTERRUPT_PSM) {
        state_ = HID_HOST_CONN_STATE_CONFIG;
        intrLcid_ = lcid;
        L2CIF_ConnectRsp(lcid, id, L2CAP_CONNECTION_SUCCESSFUL, L2CAP_SUCCESS, nullptr);

        L2capConfigInfo l2capConfigInfo {};
        l2capConfigInfo.mtu = HID_HOST_MTU;
        l2capConfigInfo.flushTimeout = HID_HOST_L2CAP_FLUSH_TIMEOUT;
        if (L2CIF_ConfigReq(lcid, &l2capConfigInfo, nullptr)) {
            HILOGE("L2CIF_ConfigReq failed.");
        }
        return;
    }
    connFlags_ = 0; /* not originator */
    /* Peer already got its reject: report the terminal state so the app leaves CONNECTING. */
    if (SendGapRequestSecurity(true, lcid, id) != BT_SUCCESS) {
        ResetChannels();
        NotifyDisconnectedAndRecycle();
    }
}

void HidHostDevice::OnConnectionRsp(uint16_t lcid, int result)
{
    HILOGI("lcid=%{public}hu result=%{public}d", lcid, result);
    if (result == L2CAP_CONNECTION_PENDING) {
        return;
    }
    if (result != BT_SUCCESS && result != L2CAP_CONNECTION_SUCCESSFUL) {
        HILOGE("connect rsp failed");
        if (lcid == ctrlLcid_) {
            ctrlLcid_ = 0;
        } else {
            intrLcid_ = 0;
        }
        Disconnect();
        return;
    }

    state_ = HID_HOST_CONN_STATE_CONFIG;
    L2capConfigInfo l2capConfigInfo {};
    l2capConfigInfo.mtu = HID_HOST_MTU;
    l2capConfigInfo.flushTimeout = HID_HOST_L2CAP_FLUSH_TIMEOUT;
    if (L2CIF_ConfigReq(lcid, &l2capConfigInfo, nullptr)) {
        HILOGE("L2CIF_ConfigReq failed.");
    }
}

void HidHostDevice::OnConfigReq(uint16_t lcid, uint8_t id, L2capConfigInfo cfg)
{
    HILOGI("lcid=%{public}hu", lcid);

    /* HID runs in basic mode only: reject ERTM so the peer falls back. */
    if (cfg.rfc.mode == L2CAP_ENHANCED_RETRANSMISSION_MODE) {
        L2capConfigInfo l2capConfigInfo {};
        l2capConfigInfo.mtu = HID_HOST_MTU;
        l2capConfigInfo.flushTimeout = HID_HOST_L2CAP_FLUSH_TIMEOUT;
        L2CIF_ConfigRsp(lcid, id, &l2capConfigInfo, L2CAP_UNACCEPTABLE_PARAMETERS, nullptr);
        return;
    }

    if (L2CIF_ConfigRsp(lcid, id, &cfg, L2CAP_SUCCESS, nullptr)) {
        HILOGE("L2CIF_ConfigRsp failed.");
    }

    /* Once both directions are configured the interrupt channel is opened. */
    if (lcid == ctrlLcid_) {
        connFlags_ |= HID_HOST_CONN_FLAGS_HIS_CTRL_CFG_DONE;
        if ((connFlags_ & HID_HOST_CONN_FLAGS_MY_CTRL_CFG_DONE) && (connFlags_ & HID_HOST_CONN_FLAGS_IS_ORIG)) {
            int ret = L2CIF_ConnectReq(&addr_, HID_INTERRUPT_PSM, HID_INTERRUPT_PSM, this, ConnectInterruptReqCallback);
            if (ret != BT_SUCCESS) {
                HILOGE("L2CIF_ConnectReq interrupt failed.");
                Disconnect();
                return;
            }
            state_ = HID_HOST_CONN_STATE_CONNECTING_INTR;
        }
    } else {
        connFlags_ |= HID_HOST_CONN_FLAGS_HIS_INTR_CFG_DONE;
        if ((connFlags_ & HID_HOST_CONN_FLAGS_ALL_CONFIGURED) == HID_HOST_CONN_FLAGS_ALL_CONFIGURED) {
            TryOpenComplete();
        }
    }
}

void HidHostDevice::OnConfigRsp(uint16_t lcid, L2capConfigInfo cfg, uint16_t result)
{
    (void)cfg;
    HILOGI("lcid=%{public}hu result=%{public}u", lcid, result);
    if (result != L2CAP_SUCCESS) {
        HILOGE("config rsp failed");
        Disconnect();
        return;
    }
    /* Symmetric to the control channel: all four flags gate the UHID stage. */
    if (lcid == ctrlLcid_) {
        connFlags_ |= HID_HOST_CONN_FLAGS_MY_CTRL_CFG_DONE;
        if ((connFlags_ & HID_HOST_CONN_FLAGS_HIS_CTRL_CFG_DONE) && (connFlags_ & HID_HOST_CONN_FLAGS_IS_ORIG)) {
            int ret = L2CIF_ConnectReq(&addr_, HID_INTERRUPT_PSM, HID_INTERRUPT_PSM, this, ConnectInterruptReqCallback);
            if (ret != BT_SUCCESS) {
                HILOGE("L2CIF_ConnectReq interrupt failed.");
                Disconnect();
                return;
            }
            state_ = HID_HOST_CONN_STATE_CONNECTING_INTR;
        }
    } else {
        connFlags_ |= HID_HOST_CONN_FLAGS_MY_INTR_CFG_DONE;
        if ((connFlags_ & HID_HOST_CONN_FLAGS_ALL_CONFIGURED) == HID_HOST_CONN_FLAGS_ALL_CONFIGURED) {
            TryOpenComplete();
        }
    }
}

void HidHostDevice::OpenUhidAndNotify()
{
    HILOGI("open UHID for %{public}s descLen=%{public}zu", GetEncryptAddr(addrStr_).c_str(),
        hidInf_.descInfo.size());
    /* The descriptor comes from SDP only: without it there is nothing to expose. */
    if (!sdpDone_ || hidInf_.descInfo.empty()) {
        HILOGE("no HID descriptor from SDP, disconnect");
        Disconnect();
        return;
    }
    state_ = HID_HOST_CONN_STATE_CONNECTED;
    if (uhid_ == nullptr) {
        uhid_ = std::make_unique<HidHostUhid>(addrStr_);
    }
    if (uhid_->Open() != HID_HOST_SUCCESS) {
        HILOGE("UHID open failed");
        Disconnect();
        return;
    }
    const char *cachedName = hidInf_.serviceName.empty() ? "Bluetooth HID" : hidInf_.serviceName.c_str();
    if (uhid_->SendHidInfo(cachedName, pnpInf_, hidInf_) != HID_HOST_SUCCESS) {
        HILOGE("SendHidInfo failed");
        Disconnect();
        return;
    }
    uhidOpened_ = true;
    /* CONNECTED was already reported by TryOpenComplete(). */

    /* The low-power keyboard only reports in sniff; a first 0x24 failure is tolerated. */
    BtmSniffParam sniffParam = { HID_HOST_SNIFF_INTERVAL, HID_HOST_SNIFF_INTERVAL,
        HID_HOST_SNIFF_ATTEMPT, HID_HOST_SNIFF_TIMEOUT };
    int sniffRet = BTM_EnterSniffMode(&addr_, &sniffParam);
    HILOGI("enter sniff ret=%{public}d", sniffRet);
}

void HidHostDevice::TryOpenComplete()
{
    HILOGI("for %{public}s sdpDone=%{public}d", GetEncryptAddr(addrStr_).c_str(), sdpDone_);
    state_ = HID_HOST_CONN_STATE_CONNECTED;
    NotifyExternalState(HidHostConnState::CONNECTED);
    if (!sdpDone_) {
        /* Both paths need the real descriptor before a UHID device can be created. */
        int ret = StartHidSdp();
        if (ret != BT_SUCCESS) {
            Disconnect();
        }
        return;
    }
    if (!pnpDone_) {
        /* Wait for OnPnpComplete, otherwise UHID gets vendor/product 0. */
        HILOGI("sdpDone but PnP pending, wait");
        return;
    }
    OpenUhidAndNotify();
}

/* Reply first; cleanup only when both channels are closed. */
void HidHostDevice::OnDisconnectionReq(uint16_t lcid, uint8_t id)
{
    HILOGI("lcid=%{public}hu", lcid);
    L2CIF_DisconnectionRsp(lcid, id, nullptr);
    state_ = HID_HOST_CONN_STATE_DISCONNECTING;

    if (lcid == ctrlLcid_) {
        ctrlLcid_ = 0;
    } else {
        intrLcid_ = 0;
    }

    if ((ctrlLcid_ == 0) && (intrLcid_ == 0)) {
        CleanupLocal();
        ResetChannels();
        NotifyDisconnectedAndRecycle();
    }
}

/* Disconnect() drops interrupt first, so its response usually arrives first. */
void HidHostDevice::OnDisconnectionRsp(uint16_t lcid)
{
    HILOGI("lcid=%{public}hu", lcid);
    if (lcid == ctrlLcid_) {
        ctrlLcid_ = 0;
    } else {
        intrLcid_ = 0;
        if (ctrlLcid_ != 0) {
            L2CIF_DisconnectionReq(ctrlLcid_, nullptr);
        }
    }

    if ((ctrlLcid_ == 0) && (intrLcid_ == 0)) {
        CleanupLocal();
        ResetChannels();
        NotifyDisconnectedAndRecycle();
    }
}

/* Each channel is reported separately: tear down the other one first. */
void HidHostDevice::OnDisconnectAbnormal(uint16_t lcid, uint8_t reason)
{
    HILOGI("lcid=%{public}hu reason=%{public}u", lcid, reason);
    if (lcid == ctrlLcid_) {
        ctrlLcid_ = 0;
    } else {
        intrLcid_ = 0;
    }

    if ((ctrlLcid_ == 0) && (intrLcid_ == 0)) {
        CleanupLocal();
        ResetChannels();
        NotifyDisconnectedAndRecycle();
    } else {
        Disconnect();
    }
}

uint8_t HidHostDevice::GetPduType(uint8_t header)
{
    return static_cast<uint8_t>((header >> HID_HOST_SHIFT_OPERATION_4) & HID_HOST_PDU_NIBBLE_MASK);
}

uint8_t HidHostDevice::GetPduParam(uint8_t header)
{
    return static_cast<uint8_t>(header & HID_HOST_PDU_NIBBLE_MASK);
}

void HidHostDevice::OnRecvData(uint16_t lcid, const std::vector<uint8_t> &data)
{
    if (data.empty()) {
        return;
    }
    /* Only DATA/DATAC on the interrupt channel are INPUT reports. */
    bool isControl = (lcid == ctrlLcid_);
    uint8_t type = GetPduType(data[0]);
    switch (type) {
        case HID_HOST_DATA_TYPE_HANDSHAKE:
            HILOGI("HANDSHAKE param=%{public}u", GetPduParam(data[0]));
            break;
        case HID_HOST_DATA_TYPE_CONTROL:
            HILOGI("CONTROL");
            break;
        case HID_HOST_DATA_TYPE_DATA:
        case HID_HOST_DATA_TYPE_DATAC:
            if (!isControl && uhid_ != nullptr && data.size() > HID_HOST_PDU_HEADER_LENGTH) {
                HandleInputReport(data.data() + HID_HOST_PDU_HEADER_LENGTH,
                    static_cast<uint16_t>(data.size() - HID_HOST_PDU_HEADER_LENGTH));
            } else {
                HILOGI("CTRL_DATA len=%{public}zu", data.size());
            }
            break;
        default:
            HILOGI("other type=%{public}u", type);
            break;
    }
}

/* Inject into UHID; never log the payload, it is user input. */
void HidHostDevice::HandleInputReport(const uint8_t *payload, uint16_t len)
{
    int inj = uhid_->SendData(payload, len);
    if (inj != HID_HOST_SUCCESS) {
        HILOGE("UHID_INJECT fail inj=%{public}d len=%{public}u", inj, len);
    }
}

}  // namespace bluetooth
}  // namespace OHOS
