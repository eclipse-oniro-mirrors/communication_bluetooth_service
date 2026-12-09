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

#include "hfp_hf_sdp_server.h"

#include <functional>

#include "hfp_hf_data_connection.h"
#include "rfcomm.h"

namespace OHOS {
namespace bluetooth {
HfpHfSdpServer &HfpHfSdpServer::GetInstance()
{
    static HfpHfSdpServer instance;
    return instance;
}

int HfpHfSdpServer::CheckAndCleanup(int ret)
{
    if (ret != BT_SUCCESS) {
        LOG_ERROR("[HFP HF]%{public}s():ret[%{public}d]", __FUNCTION__, ret);
        (void)SDP_DestroyServiceRecord(sdpHandle_);
        sdpHandle_ = 0;
    }
    return ret;
}

int HfpHfSdpServer::RegisterSdpService(uint8_t scn)
{
    if (scn == 0) {
        LOG_ERROR("[HFP HF]%{public}s():Unavailable server channel number", __FUNCTION__);
        return HFP_HF_FAILURE;
    }

    sdpHandle_ = SDP_CreateServiceRecord();
    int ret = BT_SUCCESS;
    auto tryAdd = [this, &ret](std::function<int()> adder) -> bool {
        ret = CheckAndCleanup(adder());
        return (ret == BT_SUCCESS);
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

int HfpHfSdpServer::DeregisterSdpService()
{
    int ret = SDP_DeregisterServiceRecord(sdpHandle_);
    HFP_HF_RETURN_IF_FAIL(ret);

    ret = SDP_DestroyServiceRecord(sdpHandle_);
    HFP_HF_RETURN_IF_FAIL(ret);

    sdpHandle_ = 0;
    return ret;
}

int HfpHfSdpServer::AddServiceClassId() const
{
    // HFP 1.8 table 5.1: Hands-Free and Generic Audio only. This service
    // registers only HFP related Class IDs.
    BtUuid classId[HFP_HF_SERVER_CLASSID_NUM];
    classId[0].type = BT_UUID_16;
    classId[0].uuid16 = HFP_HF_UUID_SERVCLASS_HFP_HF;
    classId[1].type = BT_UUID_16;
    classId[1].uuid16 = HFP_HF_UUID_SERVCLASS_GENERIC_AUDIO;
    return SDP_AddServiceClassIdList(sdpHandle_, classId, HFP_HF_SERVER_CLASSID_NUM);
}

int HfpHfSdpServer::AddProtocol(uint8_t scn) const
{
    SdpProtocolDescriptor protocol[HFP_HF_SERVER_PROTOCOL_NUM];
    protocol[0].protocolUuid.type = BT_UUID_16;
    protocol[0].protocolUuid.uuid16 = UUID_PROTOCOL_L2CAP;
    protocol[0].parameterNumber = 0;
    protocol[1].protocolUuid.type = BT_UUID_16;
    protocol[1].protocolUuid.uuid16 = UUID_PROTOCOL_RFCOMM;
    protocol[1].parameterNumber = 1;
    protocol[1].parameter[0].type = SDP_TYPE_UINT_8;
    protocol[1].parameter[0].value = scn;
    return SDP_AddProtocolDescriptorList(sdpHandle_, protocol, HFP_HF_SERVER_PROTOCOL_NUM);
}

int HfpHfSdpServer::AddProfile() const
{
    // HFP 1.8 table 5.1: the Hands-Free profile descriptor only.
    SdpProfileDescriptor profile[HFP_HF_SERVER_PROFILE_NUM];
    profile[0].profileUuid.type = BT_UUID_16;
    profile[0].profileUuid.uuid16 = HFP_HF_UUID_SERVCLASS_HFP_HF;
    profile[0].versionNumber = HFP_HF_HFP_VERSION_18;
    return SDP_AddBluetoothProfileDescriptorList(sdpHandle_, profile, HFP_HF_SERVER_PROFILE_NUM);
}

int HfpHfSdpServer::AddServiceName() const
{
    return SDP_AddServiceName(sdpHandle_, SDP_ATTRIBUTE_PRIMARY_LANGUAGE_BASE,
        HFP_HF_SERVER_SERVICE_NAME, sizeof(HFP_HF_SERVER_SERVICE_NAME) - 1);
}

int HfpHfSdpServer::AddFeatures() const
{
    uint32_t features = HfpHfDataConnection::GetLocalFeatures();
    bool codecMSBC = (features & HFP_HF_FEATURES_CODEC_NEGOTIATION) ? true : false;
    features &= HFP_HF_FEATURES_SDP_SPEC;
    if (codecMSBC) {
        // Codec bit position is different in SDP (bit 5) and in BRSF (bit 7)
        features |= HFP_HF_AG_FEATURES_SUPPORT_WBS;
    }
    SdpAttribute featuresAttr;
    featuresAttr.attributeId = HFP_HF_SDP_ATTRIBUTE_SUPPORTED_FEATURES;
    featuresAttr.type = SDP_TYPE_UINT_16;
    featuresAttr.attributeValueLength = HFP_HF_SERVER_FEATURES_LENGTH;
    featuresAttr.attributeValue = &features;
    return AddAttribute(featuresAttr);
}

int HfpHfSdpServer::AddBrowseGroupList() const
{
    BtUuid browseGroupList[HFP_HF_SERVER_BROWSE_LIST_NUM];
    browseGroupList[0].type = BT_UUID_16;
    browseGroupList[0].uuid16 = SDP_PUBLIC_BROWSE_GROUP_ROOT_UUID;
    return SDP_AddBrowseGroupList(sdpHandle_, browseGroupList, HFP_HF_SERVER_BROWSE_LIST_NUM);
}

int HfpHfSdpServer::AddAttribute(SdpAttribute attribute) const
{
    return SDP_AddAttribute(
        sdpHandle_, attribute.attributeId, attribute.type, attribute.attributeValue, attribute.attributeValueLength);
}
}  // namespace bluetooth
}  // namespace OHOS