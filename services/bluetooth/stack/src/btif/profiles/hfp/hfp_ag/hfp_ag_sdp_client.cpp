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

#include "hfp_ag_sdp_client.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "hfp_ag_profile_event_sender.h"
#include "common/raw_address.h"
#include "hfp_addr_util.h"
#include "securec.h"


namespace OHOS {
namespace bluetooth {

namespace {

/**
 * @brief 把 SDP 里的 UUID 格式化为可读字符串。
 *
 * 蓝牙 profile 的服务类与 Profile 描述符绝大多数是 16 位 UUID，32 位与
 * 128 位也一并处理，避免日志里丢失信息。
 */
std::string SdpUuidToString(const BtUuid &uuid)
{
    constexpr size_t sdpUuidStringBufSize = 16;
    char buf[sdpUuidStringBufSize] {0};
    if (uuid.type == BT_UUID_16) {
        (void)snprintf_s(buf, sizeof(buf), sizeof(buf) - 1, "0x%04X", uuid.uuid16);
    } else if (uuid.type == BT_UUID_32) {
        (void)snprintf_s(buf, sizeof(buf), sizeof(buf) - 1, "0x%08X", uuid.uuid32);
    } else {
        (void)snprintf_s(buf, sizeof(buf), sizeof(buf) - 1, "uuid128");
    }
    return std::string(buf);
}
}  // namespace

std::map<std::string, HfpAgRemoteSdpServiceArray> HfpAgSdpClient::remoteSdpServiceArrays_;
std::recursive_mutex HfpAgSdpClient::hfpSdpMutex_;

HfpAgSdpClient::~HfpAgSdpClient()
{
    std::lock_guard<std::recursive_mutex> lk(hfpSdpMutex_);
    auto it = remoteSdpServiceArrays_.find(NormalizeAddrKey(currentAddr_));
    if (it != remoteSdpServiceArrays_.end()) {
        DeleteSdpServiceArray(it->second);
        remoteSdpServiceArrays_.erase(it);
    }
}

void HfpAgSdpClient::SdpCallback(const BtAddr *addr, const SdpService *serviceAry, uint16_t serviceNum, void *context)
{
    std::string address = HfpAddrToStr(*addr);
    if (serviceNum > 0) {
        CopySdpServiceArray(address, serviceAry, serviceNum);
    }
    int msgWhat = (serviceNum > 0) ? HFP_AG_SDP_DISCOVERY_RESULT_SUCCESS : HFP_AG_SDP_DISCOVERY_RESULT_FAIL;
    HfpAgProfileEventSender::GetInstance().ProcessSdpDiscoveryResult(address, msgWhat);
}

int HfpAgSdpClient::DoDiscovery(const std::string &remoteAddr, int role)
{
    BtAddr address;
    if (!HfpStrToAddr(remoteAddr, address)) {
        LOG_ERROR("[HFP AG]%{public}s():Invalid address", __FUNCTION__);
        return HFP_AG_FAILURE;
    }

    BtUuid classid[HFP_AG_CLIENT_CLASSID_NUM];
    classid[0].type = BT_UUID_16;
    classid[0].uuid16 = HFP_AG_UUID_SERVCLASS_HFP_HF;
    SdpUuid sdpUUid;
    sdpUUid.uuidNum = HFP_AG_CLIENT_CLASSID_NUM;
    sdpUUid.uuid = &classid[0];

    SdpAttributeIdList attributeIdList;
    attributeIdList.type = SDP_TYPE_LIST;
    if (HFP_AG_INITIATOR == role) {
        attributeIdList.attributeIdList.attributeIdNumber = HFP_AG_CLIENT_INITIATOR_ATTR_NUM;
        attributeIdList.attributeIdList.attributeId[SERVICE_CLASS_ID_LIST_INDEX] =
            SDP_ATTRIBUTE_SERVICE_CLASS_ID_LIST;
        attributeIdList.attributeIdList.attributeId[PROTOCOL_DESCRIPTOR_LIST_INDEX] =
            SDP_ATTRIBUTE_PROTOCOL_DESCRIPTOR_LIST;
        attributeIdList.attributeIdList.attributeId[INITIATOR_PROFILE_DESCRIPTOR_LIST_INDEX] =
            SDP_ATTRIBUTE_BLUETOOTH_PROFILE_DESCRIPTOR_LIST;
        attributeIdList.attributeIdList.attributeId[INITIATOR_SUPPORTED_FEATURES_INDEX] =
            HFP_AG_SDP_ATTRIBUTE_SUPPORTED_FEATURES;
    } else {
        attributeIdList.attributeIdList.attributeIdNumber = HFP_AG_CLIENT_ACCEPTOR_ATTR_NUM;
        attributeIdList.attributeIdList.attributeId[SERVICE_CLASS_ID_LIST_INDEX] =
            SDP_ATTRIBUTE_SERVICE_CLASS_ID_LIST;
        attributeIdList.attributeIdList.attributeId[ACCEPTER_PROFILE_DESCRIPTOR_LIST_INDEX] =
            SDP_ATTRIBUTE_BLUETOOTH_PROFILE_DESCRIPTOR_LIST;
        attributeIdList.attributeIdList.attributeId[ACCEPTER_SUPPORTED_FEATURES_INDEX] =
            HFP_AG_SDP_ATTRIBUTE_SUPPORTED_FEATURES;
    }

    int ret = SDP_ServiceSearchAttribute(&address, &sdpUUid, attributeIdList, this, &HfpAgSdpClient::SdpCallback);
    HFP_AG_RETURN_IF_FAIL(ret);
    currentAddr_ = remoteAddr;
    return ret;
}

static void LogSdpServiceRecords(const std::vector<HfpAgRemoteSdpService> &services)
{
    for (uint16_t recordNum = 0; recordNum < services.size(); recordNum++) {
        const auto &record = services[recordNum];
        std::string classIds;
        for (const auto &classId : record.classIds) {
            classIds += (classIds.empty() ? "" : ",") + SdpUuidToString(classId);
        }
        std::string profileDescriptors;
        for (const auto &profileDescriptor : record.profileDescriptors) {
            char version[8] {0};
            (void)snprintf_s(version, sizeof(version), sizeof(version) - 1, "0x%04X", profileDescriptor.versionNumber);
            profileDescriptors += (profileDescriptors.empty() ? "" : ",") +
                SdpUuidToString(profileDescriptor.profileUuid) + "/" + version;
        }
        HILOGI("[HFP AG]FindAttributes: record[%{public}d] classIds[%{public}s] "
            "profileDescriptors[%{public}s]", recordNum, classIds.c_str(), profileDescriptors.c_str());
    }
}

bool HfpAgSdpClient::FindAttributes(const std::string &remoteAddr, int role)
{
    std::lock_guard<std::recursive_mutex> lk(hfpSdpMutex_);
    auto it = remoteSdpServiceArrays_.find(NormalizeAddrKey(remoteAddr));
    if (it == remoteSdpServiceArrays_.end()) {
        LOG_ERROR("[HFP AG]%{public}s():Not found the attributes", __FUNCTION__);
        return false;
    }

    HfpAgRemoteSdpInfo info;
    uint16_t num = 0;
    LogSdpServiceRecords(it->second.services);

    if (HFP_AG_INITIATOR == role) {
        if (!LoopAllProtocolRfcomm(num, it->second, info.remoteServerChannelNumber)) {
            LOG_ERROR("[HFP AG]%{public}s():Not found peer rfcomm scn", __FUNCTION__);
            return false;
        }
    }

    if (!FindClassId(it->second.services[num].classIds)) {
        LOG_INFO("[HFP AG]%{public}s():remote don`t support hfp hf.", __FUNCTION__);
        return false;
    }

    if (!FindProfileVersion(it->second.services[num].profileDescriptors, info.remoteVersion)) {
        info.remoteVersion = HFP_AG_HFP_VERSION_11;
        LOG_INFO("[HFP AG]%{public}s():Not found peer HFP version, using default version[1.1]", __FUNCTION__);
    }

    if (!FindProfileFeatures(it->second.services[num].attributes, info.remoteFeatures)) {
        info.remoteFeatures = HFP_AG_HF_FEATURES_NONE;
        LOG_INFO("[HFP AG]%{public}s():Not found peer HFP features, using default features", __FUNCTION__);
    }
    if (info.remoteFeatures & HFP_AG_HF_FEATURES_SUPPORT_WBS) {
        info.remoteCodec = HFP_AG_CODEC_MSBC;
    } else {
        info.remoteCodec = HFP_AG_CODEC_CVSD;
    }

    remoteSdpInfo_ = info;
    HILOGI("[HFP AG]FindAttributes remoteSdpInfo_ = [%{public}d,%{public}d,%{public}d,%{public}d]",
        info.remoteServerChannelNumber, info.remoteVersion, info.remoteFeatures, info.remoteCodec);
    DeleteSdpServiceArray(it->second);
    remoteSdpServiceArrays_.erase(it);
    return true;
}

HfpAgRemoteSdpInfo HfpAgSdpClient::GetRemoteSdpInfo() const
{
    return remoteSdpInfo_;
}

void HfpAgSdpClient::CopySdpServiceArray(
    const std::string &remoteAddr, const SdpService *serviceAry, uint16_t serviceNum)
{
    std::lock_guard<std::recursive_mutex> lk(hfpSdpMutex_);
    HfpAgRemoteSdpServiceArray array;
    CollectSdpServices(array, serviceAry, serviceNum);
    remoteSdpServiceArrays_.insert_or_assign(NormalizeAddrKey(remoteAddr), array);
}

void HfpAgSdpClient::AppendSdpServiceArray(
    const std::string &remoteAddr, const SdpService *serviceAry, uint16_t serviceNum)
{
    std::lock_guard<std::recursive_mutex> lk(hfpSdpMutex_);
    HfpAgRemoteSdpServiceArray &array = remoteSdpServiceArrays_[NormalizeAddrKey(remoteAddr)];
    CollectSdpServices(array, serviceAry, serviceNum);
    HILOGI("[HFP AG]AppendSdpServiceArray, got %{public}d, merged total %{public}zu",
        serviceNum, array.services.size());
}

void HfpAgSdpClient::CollectSdpServices(
    HfpAgRemoteSdpServiceArray &array, const SdpService *serviceAry, uint16_t serviceNum)
{
    for (uint16_t n = 0; n < serviceNum; n++) {
        HfpAgRemoteSdpService service;
        for (uint16_t i = 0; i < serviceAry[n].classIdNumber; i++) {
            BtUuid classId = serviceAry[n].classId[i];
            service.classIds.push_back(classId);
        }
        for (uint16_t i = 0; i < serviceAry[n].descriptorNumber; i++) {
            SdpProtocolDescriptor descriptor = serviceAry[n].descriptor[i];
            service.descriptors.push_back(descriptor);
        }
        for (uint16_t j = 0; j < serviceAry[n].profileDescriptorNumber; j++) {
            SdpProfileDescriptor profileDescriptor = serviceAry[n].profileDescriptor[j];
            service.profileDescriptors.push_back(profileDescriptor);
        }
        for (uint16_t k = 0; k < serviceAry[n].attributeNumber; k++) {
            HfpAgSdpAttribute attribute;
            attribute.attributeId = serviceAry[n].attribute[k].attributeId;
            attribute.type = serviceAry[n].attribute[k].type;
            uint16_t length = serviceAry[n].attribute[k].attributeValueLength;
            if (length == ATTRIBUTE_LENGTH_UINT16) {
                attribute.attributeValue = *static_cast<uint16_t*>(serviceAry[n].attribute[k].attributeValue);
            } else if (length == ATTRIBUTE_LENGTH_UINT8) {
                attribute.attributeValue = *static_cast<uint8_t*>(serviceAry[n].attribute[k].attributeValue);
            } else {
                LOG_ERROR("[HFP AG]%{public}s():Error attribute(n[%hu] k[%hu]) length[%hu]",
                    __FUNCTION__, n, k, length);
            }
            service.attributes.push_back(attribute);
        }
        array.services.push_back(service);
    }
}

void HfpAgSdpClient::DeleteSdpServiceArray(HfpAgRemoteSdpServiceArray &array)
{
    if (array.services.capacity() == 0) {
        return;
    }

    for (uint16_t n = 0; n < array.services.size(); n++) {
        if (array.services[n].descriptors.capacity() != 0) {
            std::vector<SdpProtocolDescriptor>().swap(array.services[n].descriptors);
        }
        if (array.services[n].profileDescriptors.capacity() != 0) {
            std::vector<SdpProfileDescriptor>().swap(array.services[n].profileDescriptors);
        }
        if (array.services[n].attributes.capacity() != 0) {
            std::vector<HfpAgSdpAttribute>().swap(array.services[n].attributes);
        }
    }
    std::vector<HfpAgRemoteSdpService>().swap(array.services);
}

bool HfpAgSdpClient::LoopAllProtocolRfcomm(uint16_t &loopNum,
                                           const HfpAgRemoteSdpServiceArray &array,
                                           uint8_t &scn) const
{
    uint16_t serviceNum = array.services.size();
    for (uint16_t num = 0; num < serviceNum; num++) {
        if (FindProtocolRfcomm(array.services[num].descriptors, scn)) {
            loopNum = num;
            return true;
        }
    }
    return false;
}

bool HfpAgSdpClient::FindProtocolRfcomm(const std::vector<SdpProtocolDescriptor> &protocols, uint8_t &scn)
{
    uint16_t num = 0;
    while (num < protocols.size()) {
        if ((protocols[num].protocolUuid.uuid16 == UUID_PROTOCOL_RFCOMM) &&
            (protocols[num].parameter[0].type == SDP_TYPE_UINT_8)) {
            scn = static_cast<uint8_t>(protocols[num].parameter[0].value);
            LOG_INFO("[HFP AG]%{public}s():Found rfcomm scn is [%hhu]", __FUNCTION__, scn);
            return true;
        }
        num++;
    }
    return false;
}

bool HfpAgSdpClient::FindProfileVersion(const std::vector<SdpProfileDescriptor> &profiles, uint16_t &version)
{
    uint16_t num = 0;
    while (num < profiles.size()) {
        if (profiles[num].profileUuid.uuid16 == HFP_AG_UUID_SERVCLASS_HFP_HF) {
            version = profiles[num].versionNumber;
            LOG_DEBUG("[HFP AG]%{public}s():Found profile version is [%hu]", __FUNCTION__, version);
            return true;
        }
        num++;
    }
    return false;
}

bool HfpAgSdpClient::FindProfileFeatures(const std::vector<HfpAgSdpAttribute> &attributes, uint16_t &features)
{
    uint16_t num = 0;
    while (num < attributes.size()) {
        if (attributes[num].attributeId == HFP_AG_SDP_ATTRIBUTE_SUPPORTED_FEATURES) {
            features = HFP_AG_HF_FEATURES_BRSF_MASK & attributes[num].attributeValue;
            LOG_INFO("[HFP AG]%{public}s():Found profile features are [%hu]", __FUNCTION__, features);
            return true;
        }
        num++;
    }
    return false;
}

bool HfpAgSdpClient::FindClassId(const std::vector<BtUuid> &classIds)
{
    uint16_t num = 0;
    while (num < classIds.size()) {
        if (classIds[num].uuid16 == HFP_AG_UUID_SERVCLASS_HFP_HF) {
            return true;
        }
        num++;
    }
    return false;
}
}  // namespace bluetooth
}  // namespace OHOS

