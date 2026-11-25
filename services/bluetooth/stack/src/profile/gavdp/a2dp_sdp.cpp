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

#include "a2dp_sdp.h"

#include "log.h"

namespace OHOS {
namespace bluetooth {
namespace {
const int ATTR_NUMBER2 = 2;
const int ATTR_NUMBER1 = 1;
constexpr uint8_t BYTE_SHIFT = 8;
constexpr uint8_t BYTE_MASK = 0xFF;

int AddServiceClassIdList(uint32_t sdpHandle, uint8_t role)
{
    BtUuid classIdList[A2DP_SERVICE_CLASS_ID_LIST_NUMBER];
    classIdList[0].type = BT_UUID_16;
    if (role == A2DP_ROLE_SOURCE) {
        classIdList[0].uuid16 = A2DP_SERVICE_CLASS_UUID;
    } else {
        classIdList[0].uuid16 = A2DP_SINK_SERVICE_CLASS_UUID;
    }
    int rtnSts = SDP_AddServiceClassIdList(sdpHandle, classIdList, A2DP_SERVICE_CLASS_ID_LIST_NUMBER);
    if (rtnSts != BT_SUCCESS) {
        LOG_WARN("[A2dpSdpManager]%{public}s SDP_AddServiceClassIdList[result:%{public}d]\n", __func__, rtnSts);
        return rtnSts;
    }
    LOG_INFO("[A2dpSdpManager]%{public}s serviceClass[0x%{public}x] role[%u]", __func__, classIdList[0].uuid16, role);
    return rtnSts;
}

int AddProtocolDescriptorList(uint32_t sdpHandle)
{
    SdpProtocolDescriptor dscList[A2DP_PROTOCOL_DESCRIPTOR_LIST_NUMBER];
    dscList[0].parameter[0].type = SDP_TYPE_UINT_16;
    dscList[0].parameter[0].value = A2DP_PROTOCOL_UUID_AVDTP;
    dscList[0].parameterNumber = 1;
    dscList[0].protocolUuid.type = BT_UUID_16;
    dscList[0].protocolUuid.uuid16 = A2DP_PROTOCOL_UUID_L2CAP;
    dscList[ATTR_NUMBER1].parameter[0].type = SDP_TYPE_UINT_16;

    dscList[ATTR_NUMBER1].parameter[0].value = AVDTP_PROFILE_REV_1_3;
    dscList[ATTR_NUMBER1].parameterNumber = ATTR_NUMBER1;
    dscList[ATTR_NUMBER1].protocolUuid.type = BT_UUID_16;
    dscList[ATTR_NUMBER1].protocolUuid.uuid16 = A2DP_PROTOCOL_UUID_AVDTP;
    int rtnSts = SDP_AddProtocolDescriptorList(sdpHandle, dscList, A2DP_PROTOCOL_DESCRIPTOR_LIST_NUMBER);
    if (rtnSts != BT_SUCCESS) {
        LOG_WARN("[A2dpSdpManager]%{public}s SDP_AddProtocolDescriptorList[result:%{public}d]\n", __func__, rtnSts);
    }
    return rtnSts;
}

int AddBluetoothProfileDescriptorList(uint32_t sdpHandle)
{
    SdpProfileDescriptor profileDsc;
    profileDsc.versionNumber = A2DP_PROFILE_REV_1_4;
    profileDsc.profileUuid.type = BT_UUID_16;
    profileDsc.profileUuid.uuid16 = A2DP_PROFILE_UUID;
    int rtnSts = SDP_AddBluetoothProfileDescriptorList(sdpHandle, &profileDsc,
        A2DP_BLUETOOTH_PROFILE_DESCRIPTOR_LIST_NUMBER);
    if (rtnSts != BT_SUCCESS) {
        LOG_WARN("[A2dpSdpManager]%{public}s SDP_AddBluetoothProfileDescriptorList[result:%{public}d]\n", __func__,
                 rtnSts);
    }
    return rtnSts;
}

void LogAdvertisedRevisions(uint8_t role)
{
    const uint16_t a2dpRev = static_cast<uint16_t>(A2DP_PROFILE_REV_1_4);
    const uint16_t avdtpRev = static_cast<uint16_t>(AVDTP_PROFILE_REV_1_3);
    LOG_INFO("[A2dpSdpManager]%{public}s advertised revisions: A2DP profile[0x%{public}x=%{public}u.%{public}u]"
        " AVDTP[0x%{public}x=%{public}u.%{public}u] role[%u]",
        __func__, a2dpRev, a2dpRev >> BYTE_SHIFT, a2dpRev & BYTE_MASK,
        avdtpRev, avdtpRev >> BYTE_SHIFT, avdtpRev & BYTE_MASK, role);
}
} // namespace

void A2dpSdpManager::SetProfileRole(uint8_t role)
{
    role_ = role;
}

int A2dpSdpManager::RegisterService()
{
    LOG_INFO("[A2dpSdpManager]%{public}s role[%u]\n", __func__, role_);
    sdpHandle_ = SDP_CreateServiceRecord();

    LOG_INFO("[A2dpSdpManager]%{public}s sdpHandle[%u] role[%u]", __func__, sdpHandle_, role_);

    int rtnSts = AddServiceClassIdList(sdpHandle_, role_);
    if (rtnSts != BT_SUCCESS) {
        (void)SDP_DestroyServiceRecord(sdpHandle_);
        sdpHandle_ = 0;
        return rtnSts;
    }

    rtnSts = AddProtocolDescriptorList(sdpHandle_);
    if (rtnSts != BT_SUCCESS) {
        (void)SDP_DestroyServiceRecord(sdpHandle_);
        sdpHandle_ = 0;
        return rtnSts;
    }

    rtnSts = AddBluetoothProfileDescriptorList(sdpHandle_);
    if (rtnSts != BT_SUCCESS) {
        (void)SDP_DestroyServiceRecord(sdpHandle_);
        sdpHandle_ = 0;
        return rtnSts;
    }

    LogAdvertisedRevisions(role_);

    rtnSts = SDP_RegisterServiceRecord(sdpHandle_);
    LOG_INFO("[A2dpSdpManager]%{public}s register record result[%{public}d] role[%u]",
        __func__, rtnSts, role_);
    if (rtnSts != BT_SUCCESS) {
        LOG_WARN("[A2dpSdpManager]%{public}s SDP_RegisterServiceRecord[result:%{public}d]\n", __func__, rtnSts);
        (void)SDP_DestroyServiceRecord(sdpHandle_);
        sdpHandle_ = 0;
    }
    return rtnSts;
}

int A2dpSdpManager::UnregisterService(void)
{
    LOG_INFO("[A2dpSdpManager]%{public}s\n", __func__);
    if (sdpHandle_ == 0) {
        return BT_SUCCESS;
    }

    int rtnSts = SDP_DeregisterServiceRecord(sdpHandle_);
    if (rtnSts != BT_SUCCESS) {
        LOG_WARN("[A2dpSdpManager]%{public}s SDP_DeregisterServiceRecord[result:%{public}d]\n", __func__, rtnSts);
        return rtnSts;
    }

    rtnSts = SDP_DestroyServiceRecord(sdpHandle_);
    if (rtnSts != BT_SUCCESS) {
        LOG_WARN("[A2dpSdpManager]%{public}s SDP_DestroyServiceRecord[result:%{public}d]\n", __func__, rtnSts);
        sdpHandle_ = 0;
        return rtnSts;
    }
    sdpHandle_ = 0;

    return rtnSts;
}

int A2dpSdpManager::FindSnkService(const BtAddr &addr, void *a2dpInstance,
                                   void (*callback)(const BtAddr *addr, const SdpService *serviceArray,
                                                    uint16_t serviceNum, void *context)) const
{
    LOG_INFO("[A2dpSdpManager]%{public}s\n", __func__);
    void *context = a2dpInstance;
    BtUuid classid[A2DP_SERVICE_CLASS_ID_LIST_NUMBER];

    classid[0].type = BT_UUID_16;
    if (role_ == A2DP_ROLE_SOURCE) {
        classid[0].uuid16 = A2DP_SINK_SERVICE_CLASS_UUID;
    } else {
        classid[0].uuid16 = A2DP_SERVICE_CLASS_UUID;
    }

    SdpUuid sdpUUid;
    sdpUUid.uuidNum = A2DP_SERVICE_CLASS_ID_LIST_NUMBER;
    sdpUUid.uuid = &classid[0];

    SdpAttributeIdList attributeIdList;
    attributeIdList.type = SDP_TYPE_LIST;

    attributeIdList.attributeIdList.attributeIdNumber = A2DP_SDP_ATTRIBUTE_NUM;
    attributeIdList.attributeIdList.attributeId[0] = SDP_ATTRIBUTE_SERVICE_CLASS_ID_LIST;
    attributeIdList.attributeIdList.attributeId[ATTR_NUMBER1] = SDP_ATTRIBUTE_PROTOCOL_DESCRIPTOR_LIST;
    attributeIdList.attributeIdList.attributeId[ATTR_NUMBER2] = SDP_ATTRIBUTE_BLUETOOTH_PROFILE_DESCRIPTOR_LIST;

    return SDP_ServiceSearchAttribute(&addr, &sdpUUid, attributeIdList, context, callback);
}
} // namespace bluetooth
} // namespace OHOS
