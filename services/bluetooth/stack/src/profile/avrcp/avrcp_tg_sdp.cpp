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
#define LOG_TAG "avrcp_tg_sdp"
#endif

#include "avrcp_tg_sdp.h"

#include <string>

#include "avctp.h"
#include "btstack.h"
#include "gap_if.h"
#include "log.h"
#include "sdp.h"
#include "securec.h"

namespace bluetooth {
namespace avrcp {
namespace tg {
namespace {
constexpr uint16_t AVRCP_TG_SERVICE_CLASS = 0x110C;
constexpr uint16_t AVRCP_TG_PROFILE_UUID = 0x110E;
constexpr uint16_t AVRCP_TG_PROFILE_VERSION_1_6 = 0x0106;
constexpr uint16_t AVRCP_TG_SUPPORTED_FEATURES_ATTR = 0x0311;
constexpr uint16_t AVRCP_SUPF_TG_IMAGE = 0x0100;

constexpr uint32_t NO_SDP_HANDLE = 0xFFFFFFFF;
constexpr int REGISTER_FAILED = -1;

constexpr size_t PROTOCOL_DESCRIPTOR_COUNT = 2;
constexpr size_t ADDITIONAL_DESCRIPTOR_COUNT = 2;
constexpr uint16_t ADDITIONAL_DESCRIPTOR_BASE_COUNT = 1;
constexpr int SHIFT_8 = 8;
constexpr size_t VERSION_TEXT_LEN = 160;

uint32_t g_tgSdpHandle = NO_SDP_HANDLE;
uint16_t g_tgImagePsm = 0;

uint8_t AddServiceClassIdList(uint32_t handle)
{
    BtUuid classIdList[1];
    classIdList[0].type = BT_UUID_16;
    classIdList[0].uuid16 = AVRCP_TG_SERVICE_CLASS;
    return SDP_AddServiceClassIdList(handle, classIdList, 1);
}

uint8_t AddProtocolDescriptorList(uint32_t handle)
{
    SdpProtocolDescriptor dscList[PROTOCOL_DESCRIPTOR_COUNT];
    dscList[0].protocolUuid.type = BT_UUID_16;
    dscList[0].protocolUuid.uuid16 = UUID_PROTOCOL_L2CAP;
    dscList[0].parameter[0].type = SDP_TYPE_UINT_16;
    dscList[0].parameter[0].value = AVCT_PSM;
    dscList[0].parameterNumber = 1;
    dscList[1].protocolUuid.type = BT_UUID_16;
    dscList[1].protocolUuid.uuid16 = UUID_PROTOCOL_AVCTP;
    dscList[1].parameter[0].type = SDP_TYPE_UINT_16;
    dscList[1].parameter[0].value = AVCT_REV_1_4;
    dscList[1].parameterNumber = 1;
    return SDP_AddProtocolDescriptorList(handle, dscList, PROTOCOL_DESCRIPTOR_COUNT);
}

uint8_t AddAdditionalProtocolDescriptorList(uint32_t handle, uint32_t features, uint16_t imagePsm)
{
    SdpAdditionalProtocolDescriptor addlDsc[ADDITIONAL_DESCRIPTOR_COUNT] = {};
    addlDsc[0].protocolDescriptorNumber = PROTOCOL_DESCRIPTOR_COUNT;
    addlDsc[0].parameter[0].parameter[0].type = SDP_TYPE_UINT_16;
    addlDsc[0].parameter[0].parameter[0].value = AVCT_BR_PSM;
    addlDsc[0].parameter[0].parameterNumber = 1;
    addlDsc[0].parameter[0].protocolUuid.type = BT_UUID_16;
    addlDsc[0].parameter[0].protocolUuid.uuid16 = UUID_PROTOCOL_L2CAP;
    addlDsc[0].parameter[1].parameter[0].type = SDP_TYPE_UINT_16;
    addlDsc[0].parameter[1].parameter[0].value = AVCT_REV_1_4;
    addlDsc[0].parameter[1].parameterNumber = 1;
    addlDsc[0].parameter[1].protocolUuid.type = BT_UUID_16;
    addlDsc[0].parameter[1].protocolUuid.uuid16 = UUID_PROTOCOL_AVCTP;

    uint16_t addlCount = ADDITIONAL_DESCRIPTOR_BASE_COUNT;
    if ((features & AVRCP_SUPF_TG_IMAGE) != 0 && imagePsm > 0) {
        addlDsc[1].protocolDescriptorNumber = PROTOCOL_DESCRIPTOR_COUNT;
        addlDsc[1].parameter[0].parameter[0].type = SDP_TYPE_UINT_16;
        addlDsc[1].parameter[0].parameter[0].value = imagePsm;
        addlDsc[1].parameter[0].parameterNumber = 1;
        addlDsc[1].parameter[0].protocolUuid.type = BT_UUID_16;
        addlDsc[1].parameter[0].protocolUuid.uuid16 = UUID_PROTOCOL_L2CAP;
        addlDsc[1].parameter[1].protocolUuid.type = BT_UUID_16;
        addlDsc[1].parameter[1].protocolUuid.uuid16 = UUID_PROTOCOL_OBEX;
        addlDsc[1].parameter[1].parameterNumber = 0;
        addlCount = ADDITIONAL_DESCRIPTOR_COUNT;
    }
    return SDP_AddAdditionalProtocolDescriptorList(handle, addlDsc, addlCount);
}

uint8_t AddProfileDescriptorList(uint32_t handle)
{
    SdpProfileDescriptor profileDsc = {};
    profileDsc.versionNumber = AVRCP_TG_PROFILE_VERSION_1_6;
    profileDsc.profileUuid.type = BT_UUID_16;
    profileDsc.profileUuid.uuid16 = AVRCP_TG_PROFILE_UUID;
    return SDP_AddBluetoothProfileDescriptorList(handle, &profileDsc, 1);
}

uint8_t AddSupportedFeatures(uint32_t handle, uint16_t supportedFeatures)
{
    uint16_t features = supportedFeatures;
    return SDP_AddAttribute(handle, AVRCP_TG_SUPPORTED_FEATURES_ATTR, SDP_TYPE_UINT_16, &features, 1);
}

uint8_t AddServiceNameAndBrowseGroup(uint32_t handle)
{
    std::string serviceName = "AV Remote Control Target";
    uint8_t result = SDP_AddServiceName(
        handle, SDP_ATTRIBUTE_PRIMARY_LANGUAGE_BASE, serviceName.c_str(), serviceName.size());

    BtUuid browseGroupList[1];
    browseGroupList[0].type = BT_UUID_16;
    browseGroupList[0].uuid16 = SDP_PUBLIC_BROWSE_GROUP_ROOT_UUID;
    result |= SDP_AddBrowseGroupList(handle, browseGroupList, 1);
    return result;
}

void LogAdvertisedRevisions(uint16_t supportedFeatures, uint16_t imagePsm)
{
    char verText[VERSION_TEXT_LEN] = {0};
    int written = snprintf_s(verText, sizeof(verText), sizeof(verText) - 1,
        "AVRCP profile[0x%04x=%u.%u] AVCTP[0x%04x=%u.%u] features[0x%x] imagePsm[%u]",
        static_cast<unsigned>(AVRCP_TG_PROFILE_VERSION_1_6),
        static_cast<unsigned>(AVRCP_TG_PROFILE_VERSION_1_6) >> SHIFT_8,
        static_cast<unsigned>(AVRCP_TG_PROFILE_VERSION_1_6) & 0xFFU,
        static_cast<unsigned>(AVCT_REV_1_4),
        static_cast<unsigned>(AVCT_REV_1_4) >> SHIFT_8,
        static_cast<unsigned>(AVCT_REV_1_4) & 0xFFU,
        static_cast<unsigned>(supportedFeatures), static_cast<unsigned>(imagePsm));
    if (written < 0) {
        HILOGE("compose advertised revision text failed");
        return;
    }
    HILOGI("[btif_avrcp_tg_sdp]%{public}s advertised revisions: %{public}s", __func__, verText);
}
}  // namespace

int RegisterServiceSecurity(void)
{
    uint8_t result = BT_SUCCESS;
    GapServiceSecurityInfo avctInfo = {INCOMING, AVRCP_TG, SEC_PROTOCOL_L2CAP, {AVCT_PSM}};
    result |= GAPIF_RegisterServiceSecurity(nullptr, &avctInfo,
        GAP_SEC_IN_AUTHENTICATION | GAP_SEC_OUT_AUTHENTICATION);
    avctInfo.direction = OUTGOING;
    result |= GAPIF_RegisterServiceSecurity(nullptr, &avctInfo,
        GAP_SEC_IN_AUTHENTICATION | GAP_SEC_OUT_AUTHENTICATION);

    GapServiceSecurityInfo brInfo = {INCOMING, AVRCP_TG_BROWSING, SEC_PROTOCOL_L2CAP, {AVCT_BR_PSM}};
    result |= GAPIF_RegisterServiceSecurity(nullptr, &brInfo,
        GAP_SEC_IN_AUTHENTICATION | GAP_SEC_OUT_AUTHENTICATION);
    brInfo.direction = OUTGOING;
    result |= GAPIF_RegisterServiceSecurity(nullptr, &brInfo,
        GAP_SEC_IN_AUTHENTICATION | GAP_SEC_OUT_AUTHENTICATION);

    return (result == BT_SUCCESS) ? BT_SUCCESS : REGISTER_FAILED;
}

void UnregisterServiceSecurity(void)
{
    GapServiceSecurityInfo avctInfo = {INCOMING, AVRCP_TG, SEC_PROTOCOL_L2CAP, {AVCT_PSM}};
    GAPIF_DeregisterServiceSecurity(nullptr, &avctInfo);
    avctInfo.direction = OUTGOING;
    GAPIF_DeregisterServiceSecurity(nullptr, &avctInfo);

    GapServiceSecurityInfo brInfo = {INCOMING, AVRCP_TG_BROWSING, SEC_PROTOCOL_L2CAP, {AVCT_BR_PSM}};
    GAPIF_DeregisterServiceSecurity(nullptr, &brInfo);
    brInfo.direction = OUTGOING;
    GAPIF_DeregisterServiceSecurity(nullptr, &brInfo);
}

int RegisterTgSdpRecord(uint32_t features, uint16_t imagePsm)
{
    if (g_tgSdpHandle != NO_SDP_HANDLE && g_tgImagePsm == imagePsm) {
        HILOGI("AVRCP TG sdp record already registered, imagePsm: %{public}u", imagePsm);
        return BT_SUCCESS;
    }
    const bool rebuild = (g_tgSdpHandle != NO_SDP_HANDLE);
    if (rebuild) {
        HILOGI("rebuild AVRCP TG sdp record, imagePsm: %{public}u -> %{public}u", g_tgImagePsm, imagePsm);
    }
    uint32_t handle = SDP_CreateServiceRecord();
    if (handle == 0) {
        HILOGE("create AVRCP TG sdp record failed, keep the existing record");
        return REGISTER_FAILED;
    }

    const uint16_t supportedFeatures = static_cast<uint16_t>(features & 0xFFFF);
    uint8_t result = BT_SUCCESS;
    result |= AddServiceClassIdList(handle);
    result |= AddProtocolDescriptorList(handle);
    result |= AddAdditionalProtocolDescriptorList(handle, features, imagePsm);
    result |= AddProfileDescriptorList(handle);
    result |= AddSupportedFeatures(handle, supportedFeatures);
    result |= AddServiceNameAndBrowseGroup(handle);

    result |= SDP_RegisterServiceRecord(handle);
    if (result != BT_SUCCESS) {
        HILOGE("register AVRCP TG sdp record failed, result: %{public}d", result);
        SDP_DeregisterServiceRecord(handle);
        SDP_DestroyServiceRecord(handle);
        return REGISTER_FAILED;
    }
    if (rebuild) {
        SDP_DeregisterServiceRecord(g_tgSdpHandle);
        SDP_DestroyServiceRecord(g_tgSdpHandle);
    }
    g_tgSdpHandle = handle;
    g_tgImagePsm = imagePsm;
    LogAdvertisedRevisions(supportedFeatures, imagePsm);
    HILOGI("AVRCP TG sdp record registered, features: 0x%{public}x, imagePsm: %{public}u",
        supportedFeatures, imagePsm);
    return BT_SUCCESS;
}

void UnregisterTgSdpRecord(void)
{
    if (g_tgSdpHandle == NO_SDP_HANDLE) {
        return;
    }
    SDP_DeregisterServiceRecord(g_tgSdpHandle);
    SDP_DestroyServiceRecord(g_tgSdpHandle);
    g_tgSdpHandle = NO_SDP_HANDLE;
    g_tgImagePsm = 0;
}

}  // namespace tg
}  // namespace avrcp
}  // namespace bluetooth
