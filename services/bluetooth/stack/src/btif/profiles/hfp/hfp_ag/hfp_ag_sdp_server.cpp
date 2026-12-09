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

#include "hfp_ag_sdp_server.h"

#include "hfp_ag_data_connection.h"
#include "hfp_ag_defines.h"
#include "common/raw_address.h"
#include "rfcomm.h"

namespace OHOS {
namespace bluetooth {
HfpAgSdpServer &HfpAgSdpServer::GetInstance()
{
    static HfpAgSdpServer instance;
    return instance;
}

int HfpAgSdpServer::CheckAndCleanup(int ret)
{
    if (ret == BT_ALREADY) {
        LOG_WARN("[HFP AG]%{public}s():ret[%{public}d]", __FUNCTION__, ret);
    }
    if (ret != BT_SUCCESS && ret != BT_ALREADY) {
        LOG_ERROR("[HFP AG]%{public}s():ret[%{public}d]", __FUNCTION__, ret);
        (void)SDP_DestroyServiceRecord(sdpHandle_);
        sdpHandle_ = 0;
    }
    return ret;
}

int HfpAgSdpServer::RegisterSdpService(uint8_t scn)
{
    if (scn == 0) {
        HILOGE("[HFP AG]%{public}s():Unavailable server channel number", __FUNCTION__);
        return HFP_AG_FAILURE;
    }

    sdpHandle_ = SDP_CreateServiceRecord();
    int ret = BT_SUCCESS;
    auto tryAdd = [this, &ret](std::function<int()> adder) -> bool {
        ret = CheckAndCleanup(adder());
        return (ret == BT_SUCCESS || ret == BT_ALREADY);
    };
    if (!tryAdd([this]() { return AddServiceClassId(); })) {
        return ret;
    }
    if (!tryAdd([this, scn]() { return AddProtocol(scn); })) {
        return ret;
    }
    if (!tryAdd([this]() { return AddProfile(); })) {
        return ret;
    }
    if (!tryAdd([this]() { return AddServiceName(); })) {
        return ret;
    }
    if (!tryAdd([this]() { return AddNetwork(); })) {
        return ret;
    }
    if (!tryAdd([this]() { return AddSupportedServices(); })) {
        return ret;
    }
    if (!tryAdd([this]() { return AddFeatures(); })) {
        return ret;
    }
    if (!tryAdd([this]() { return AddBrowseGroupList(); })) {
        return ret;
    }
    if (!tryAdd([this]() { return SDP_RegisterServiceRecord(sdpHandle_); })) {
        return ret;
    }

    return ret;
}

int HfpAgSdpServer::DeregisterSdpService()
{
    int ret = SDP_DeregisterServiceRecord(sdpHandle_);
    HFP_AG_RETURN_IF_FAIL(ret);

    ret = SDP_DestroyServiceRecord(sdpHandle_);
    HFP_AG_RETURN_IF_FAIL(ret);

    sdpHandle_ = 0;
    return ret;
}

int HfpAgSdpServer::AddServiceClassId() const
{
    BtUuid classId[HFP_AG_SERVER_CLASSID_NUM];
    classId[0].type = BT_UUID_16;
    classId[0].uuid16 = HFP_AG_UUID_SERVCLASS_HFP_AG;
    classId[1].type = BT_UUID_16;
    classId[1].uuid16 = HFP_AG_UUID_SERVCLASS_GENERIC_AUDIO;
    return SDP_AddServiceClassIdList(sdpHandle_, classId, HFP_AG_SERVER_CLASSID_NUM);
}

int HfpAgSdpServer::AddProtocol(uint8_t scn) const
{
    SdpProtocolDescriptor protocol[HFP_AG_SERVER_PROTOCOL_NUM];
    protocol[0].protocolUuid.type = BT_UUID_16;
    protocol[0].protocolUuid.uuid16 = UUID_PROTOCOL_L2CAP;
    protocol[0].parameterNumber = 0;
    protocol[1].protocolUuid.type = BT_UUID_16;
    protocol[1].protocolUuid.uuid16 = UUID_PROTOCOL_RFCOMM;
    protocol[1].parameterNumber = 1;
    protocol[1].parameter[0].type = SDP_TYPE_UINT_8;
    protocol[1].parameter[0].value = scn;
    return SDP_AddProtocolDescriptorList(sdpHandle_, protocol, HFP_AG_SERVER_PROTOCOL_NUM);
}

int HfpAgSdpServer::AddProfile() const
{
    // HFP 1.8 table 5.2: the profile descriptor of the AG record is the
    // Hands-Free profile (0x111E) with the HFP version, NOT the Audio Gateway
    // service class (0x111F). The service class list already carries 0x111F;
    // putting 0x111F here as well left the record without any 0x111E, so a
    // peer that identifies the AG by the Hands-Free profile/Supported Services
    // could not recognize this record as an Audio Gateway.
    SdpProfileDescriptor profile[HFP_AG_SERVER_PROFILE_NUM];
    profile[0].profileUuid.type = BT_UUID_16;
    profile[0].profileUuid.uuid16 = HFP_AG_UUID_SERVCLASS_HFP_HF;
    profile[0].versionNumber = HFP_AG_HFP_VERSION_18;
    return SDP_AddBluetoothProfileDescriptorList(sdpHandle_, profile, HFP_AG_SERVER_PROFILE_NUM);
}

int HfpAgSdpServer::AddServiceName() const
{
    return SDP_AddServiceName(sdpHandle_, SDP_ATTRIBUTE_PRIMARY_LANGUAGE_BASE,
        HFP_AG_SERVER_SERVICE_NAME, sizeof(HFP_AG_SERVER_SERVICE_NAME) - 1);
}

int HfpAgSdpServer::AddNetwork() const
{
    uint32_t features = HfpAgDataConnection::GetLocalFeatures();
    uint8_t networkValue = (features & HFP_AG_FEATURES_REJECT_CALL) ? 1 : 0;
    SdpAttribute network;
    network.attributeId = HFP_AG_SDP_ATTRIBUTE_DATA_STORES_OR_NETWORK;
    network.type = SDP_TYPE_UINT_8;
    network.attributeValueLength = HFP_AG_SERVER_NETWORK_LENGTH;
    network.attributeValue = &networkValue;
    return AddAttribute(network);
}

int HfpAgSdpServer::AddSupportedServices() const
{
    // Supported Services (0x0311) of the AG record: a sequence of UUIDs that
    // has to contain the Hands-Free UUID (0x111E). This is how the HF side
    // recognizes the Audio Gateway and picks the RFCOMM channel out of the
    // protocol descriptor list.
    // Target bytes on the wire:
    //   03 11 35 03 19 11 1E
    //   ^^^^^ attribute id 0x0311
    //        ^^^^^^^^ sequence (DE_TYPE_DES, 1 byte length)
    //                ^^^^^ UUID 0x111E (DE_TYPE_UUID, 2 bytes, big endian)
    // SDP_AddSequenceAttribute adds the outer "35 <len>" itself, so only the
    // inner element has to be built here (same pattern as BrHidDevice).
    uint8_t supportedServices[3] = {0x19, 0x11, 0x1E};
    return SDP_AddSequenceAttribute(sdpHandle_, HFP_AG_SDP_ATTRIBUTE_SUPPORTED_SERVICES,
        supportedServices, static_cast<uint16_t>(sizeof(supportedServices)));
}

int HfpAgSdpServer::AddFeatures() const
{
    uint32_t features = HfpAgDataConnection::GetLocalFeatures();
    bool codecMSBC = (features & HFP_AG_FEATURES_CODEC_NEGOTIATION) ? true : false;
    features &= HFP_AG_FEATURES_SDP_SPEC;
    if (codecMSBC) {
        // Codec bit position is different in SDP (bit 5) and in BRSF (bit 7)
        features |= HFP_AG_HF_FEATURES_SUPPORT_WBS;
    }
    uint16_t featuresValue = static_cast<uint16_t>(features);
    SdpAttribute featuresAttr;
    // The AG record carries its own BRSF bitmask in 0x0312 (Supported
    // Features). 0x0311 in this record is Supported Services, which is a UUID
    // sequence - publishing the bitmask there made the record unparsable for
    // an HF that looks the AG up by 0x0311.
    featuresAttr.attributeId = HFP_AG_SDP_ATTRIBUTE_AG_SUPPORTED_FEATURES;
    featuresAttr.type = SDP_TYPE_UINT_16;
    featuresAttr.attributeValueLength = HFP_AG_SERVER_FEATURES_LENGTH;
    featuresAttr.attributeValue = &featuresValue;
    return AddAttribute(featuresAttr);
}

int HfpAgSdpServer::AddBrowseGroupList() const
{
    BtUuid browseGroupList[HFP_AG_SERVER_BROWSE_LIST_NUM];
    browseGroupList[0].type = BT_UUID_16;
    browseGroupList[0].uuid16 = SDP_PUBLIC_BROWSE_GROUP_ROOT_UUID;
    return SDP_AddBrowseGroupList(sdpHandle_, browseGroupList, HFP_AG_SERVER_BROWSE_LIST_NUM);
}

int HfpAgSdpServer::AddAttribute(const SdpAttribute &attribute) const
{
    return SDP_AddAttribute(
        sdpHandle_, attribute.attributeId, attribute.type, attribute.attributeValue, attribute.attributeValueLength);
}
}  // namespace bluetooth
}  // namespace OHOS
