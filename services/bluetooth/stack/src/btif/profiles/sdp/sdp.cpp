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

#include "btif/profiles/sdp/sdp.h"

#include <cstring>
#include <memory>
#include <atomic>
#include <vector>

#include "btif/common/btif_constants.h"
#include "btif/common/btif_util.h"
#include "btstack.h"
#include "include/sdp.h"
#include "btif/profiles/profile_interfaces.h"
#include "log.h"
#include "securec.h"

namespace {

class SdpCallbacks final {
public:
    static btsdp_callbacks_t *Get() { return callbacks.load(); }
    static void Set(btsdp_callbacks_t *value) { callbacks.store(value); }

private:
    inline static std::atomic<btsdp_callbacks_t *> callbacks { nullptr };
};

struct SdpSearchContext {
    RawAddress address;
    bluetooth::Uuid uuid;
};

BtAddr ToBtAddr(const RawAddress &address)
{
    BtAddr result = {};
    if (memcpy_s(result.addr, sizeof(result.addr), address.address, RawAddress::kLength) != EOK) {
        HILOGE("convert raw address failed");
        return BtAddr{};
    }
    result.type = BT_PUBLIC_DEVICE_ADDRESS;
    return result;
}

BtUuid ToBtUuid(const bluetooth::Uuid &uuid)
{
    BtUuid result = {};
    size_t size = uuid.GetShortestRepresentationSize();
    if (size == bluetooth::Uuid::kNumBytes16) {
        result.type = BT_UUID_16;
        result.uuid16 = uuid.As16Bit();
    } else if (size == bluetooth::Uuid::kNumBytes32) {
        result.type = BT_UUID_32;
        result.uuid32 = uuid.As32Bit();
    } else {
        result.type = BT_UUID_128;
        const auto bytes = uuid.To128BitBE();
        if (memcpy_s(result.uuid128, sizeof(result.uuid128), bytes.data(), sizeof(result.uuid128)) != EOK) {
            HILOGE("convert uuid128 failed");
            return BtUuid{};
        }
    }
    return result;
}

void FillProtocolInfo(const SdpService &service, bluetooth_sdp_record &record)
{
    record.hdr.rfcomm_channel_number = bluetooth::btif::kSdpUnknownChannel;
    record.hdr.l2cap_psm = bluetooth::btif::kSdpUnknownChannel;
    record.hdr.profile_version = 0;

    if (service.descriptor != nullptr) {
        for (uint16_t index = 0; index < service.descriptorNumber; index++) {
            const SdpProtocolDescriptor &descriptor = service.descriptor[index];
            if (descriptor.protocolUuid.type != BT_UUID_16 || descriptor.parameterNumber == 0) {
                continue;
            }
            if (descriptor.protocolUuid.uuid16 == bluetooth::btif::kSdpRfcommProtocolUuid) {
                record.hdr.rfcomm_channel_number = static_cast<int32_t>(descriptor.parameter[0].value);
            } else if (descriptor.protocolUuid.uuid16 == bluetooth::btif::kSdpL2capProtocolUuid) {
                record.hdr.l2cap_psm = static_cast<int32_t>(descriptor.parameter[0].value);
            }
        }
    }

    if (service.profileDescriptor != nullptr && service.profileDescriptorNumber > 0) {
        record.hdr.profile_version = static_cast<int32_t>(service.profileDescriptor[0].versionNumber);
    }
}

constexpr uint16_t K_SDP_UUID_MAP_MAS = 0x1132;
constexpr uint16_t K_SDP_UUID_MAP_MNS = 0x1133;
constexpr uint16_t K_SDP_UUID_PBAP_PSE = 0x112F;
constexpr uint16_t K_SDP_UUID_OPP_SERVER = 0x1105;
constexpr uint16_t K_SDP_ATTRIBUTE_SUPPORTED_REPOSITORIES = 0x0314;
constexpr uint32_t K_SDP_DEFAULT_SUPPORTED_REPOSITORIES = 0x01;

bluetooth_sdp_types GetRecordTypeByUuid(const bluetooth::Uuid &uuid)
{
    if (uuid == bluetooth::Uuid::From16Bit(K_SDP_UUID_MAP_MAS)) {
        return SDP_TYPE_MAP_MAS;
    }
    if (uuid == bluetooth::Uuid::From16Bit(K_SDP_UUID_MAP_MNS)) {
        return SDP_TYPE_MAP_MNS;
    }
    if (uuid == bluetooth::Uuid::From16Bit(K_SDP_UUID_PBAP_PSE)) {
        return SDP_TYPE_PBAP_PSE;
    }
    if (uuid == bluetooth::Uuid::From16Bit(K_SDP_UUID_OPP_SERVER)) {
        return SDP_TYPE_OPP_SERVER;
    }
    return SDP_TYPE_RAW;
}

const SdpAttribute *FindUintAttribute(const SdpService &service, uint16_t attributeId)
{
    if (service.attribute == nullptr) {
        return nullptr;
    }
    for (uint16_t index = 0; index < service.attributeNumber; index++) {
        const SdpAttribute &attribute = service.attribute[index];
        if (attribute.attributeId != attributeId || attribute.attributeValue == nullptr) {
            continue;
        }
        if (attribute.type == SDP_TYPE_UINT_8 || attribute.type == SDP_TYPE_UINT_16 ||
            attribute.type == SDP_TYPE_UINT_32) {
            return &attribute;
        }
    }
    return nullptr;
}

uint32_t ReadUintAttribute(const SdpAttribute &attribute)
{
    uint32_t value = 0;
    switch (attribute.type) {
        case SDP_TYPE_UINT_8:
            if (attribute.attributeValueLength >= sizeof(uint8_t)) {
                value = *static_cast<const uint8_t *>(attribute.attributeValue);
            }
            break;
        case SDP_TYPE_UINT_16:
            if (attribute.attributeValueLength >= sizeof(uint16_t)) {
                uint16_t data = 0;
                (void)memcpy_s(&data, sizeof(data), attribute.attributeValue, sizeof(data));
                value = data;
            }
            break;
        case SDP_TYPE_UINT_32:
            if (attribute.attributeValueLength >= sizeof(uint32_t)) {
                uint32_t data = 0;
                (void)memcpy_s(&data, sizeof(data), attribute.attributeValue, sizeof(data));
                value = data;
            }
            break;
        default:
            break;
    }
    return value;
}

void FillPbapPseInfo(const SdpService &service, bluetooth_sdp_record &record)
{
    uint32_t repositories = 0;
    const SdpAttribute *attribute = FindUintAttribute(service, K_SDP_ATTRIBUTE_SUPPORTED_REPOSITORIES);
    if (attribute != nullptr) {
        repositories = ReadUintAttribute(*attribute);
    }
    if (repositories == 0 || repositories > 0xFF) {
        HILOGW("%{public}s: peer record has no valid SupportedRepositories, use default 0x%{public}02x",
            __FUNCTION__, K_SDP_DEFAULT_SUPPORTED_REPOSITORIES);
        repositories = K_SDP_DEFAULT_SUPPORTED_REPOSITORIES;
    }
    record.pse.supported_repositories = repositories;
}

void OnSdpSearchAttribute(const BtAddr *addr, const SdpService *serviceArray, uint16_t serviceNum, void *context)
{
    std::unique_ptr<SdpSearchContext> searchContext(static_cast<SdpSearchContext *>(context));
    if (searchContext == nullptr || addr == nullptr) {
        return;
    }

    std::vector<bluetooth_sdp_record> records;
    bt_status_t status = BT_STATUS_SUCCESS;
    if (serviceArray == nullptr || serviceNum == 0) {
        status = BT_STATUS_FAIL;
        records.resize(1);
    } else {
        records.resize(serviceNum);
        for (uint16_t index = 0; index < serviceNum; index++) {
            const SdpService &service = serviceArray[index];
            bluetooth_sdp_record &record = records[index];
            record.hdr.type = GetRecordTypeByUuid(searchContext->uuid);
            record.hdr.uuid = searchContext->uuid;
            record.hdr.service_name = service.serviceName;
            record.hdr.service_name_length = service.serviceName == nullptr ?
                0 : static_cast<uint32_t>(std::strlen(service.serviceName));
            FillProtocolInfo(service, record);
            if (record.hdr.type == SDP_TYPE_PBAP_PSE) {
                FillPbapPseInfo(service, record);
            }
        }
    }

    HILOGI("SDP search complete addr=%{public}s services=%{public}d status=%{public}d",
        bluetooth::btif::GetEncryptAddrCStr(searchContext->address.ToString()), serviceNum, status);
    if (SdpCallbacks::Get() != nullptr && SdpCallbacks::Get()->sdp_search_cb != nullptr) {
        SdpCallbacks::Get()->sdp_search_cb(status, searchContext->address, searchContext->uuid,
            static_cast<int>(records.size()), records.data());
    }
}

bt_status_t BtifSdpInit(btsdp_callbacks_t *callbacks)
{
    if (callbacks == nullptr) {
        HILOGE("SDP init with null callbacks");
        return BT_STATUS_PARM_INVALID;
    }
    SdpCallbacks::Set(callbacks);
    HILOGI("SDP callbacks registered");
    return BT_STATUS_SUCCESS;
}

bt_status_t BtifSdpDeinit()
{
    SdpCallbacks::Set(nullptr);
    HILOGI("SDP callbacks unregistered");
    return BT_STATUS_SUCCESS;
}

bt_status_t BtifSdpSdpSearch(RawAddress *bdAddr, const bluetooth::Uuid &uuid)
{
    if (bdAddr == nullptr || SdpCallbacks::Get() == nullptr) {
        HILOGE("SDP search invalid state addr=%{public}d callback=%{public}d",
            bdAddr != nullptr ? 1 : 0, SdpCallbacks::Get() != nullptr ? 1 : 0);
        return BT_STATUS_PARM_INVALID;
    }

    BtAddr addr = ToBtAddr(*bdAddr);
    BtUuid stackUuid = ToBtUuid(uuid);
    SdpUuid uuidArray = {};
    uuidArray.uuidNum = 1;
    uuidArray.uuid = &stackUuid;

    SdpAttributeIdList attributeIdList = {};
    attributeIdList.type = SDP_TYPE_RANGE;
    attributeIdList.attributeIdRange.start = 0;
    attributeIdList.attributeIdRange.end = bluetooth::btif::kSdpAttributeRangeEnd;

    auto context = std::make_unique<SdpSearchContext>();
    context->address = *bdAddr;
    context->uuid = uuid;

    int result = SDP_ServiceSearchAttribute(&addr, &uuidArray, attributeIdList, context.get(),
        OnSdpSearchAttribute);
    if (result != BT_SUCCESS) {
        HILOGE("SDP search request failed addr=%{public}s result=%{public}d",
            bluetooth::btif::GetEncryptAddrCStr(bdAddr->ToString()), result);
        return BT_STATUS_FAIL;
    }
    (void)context.release();
    HILOGI("SDP search request sent addr=%{public}s uuid=%{public}s",
        bluetooth::btif::GetEncryptAddrCStr(bdAddr->ToString()), uuid.ToString().c_str());
    return BT_STATUS_SUCCESS;
}

int AddOppFormats(uint32_t handle, const bluetooth_sdp_ops_record &ops)
{
    const uint8_t defaultFormats[] = {
        0x08, 0x01,    // vCard 2.1
        0x08, 0x02,    // vCard 3.0
        0x08, 0x03,    // vCal 1.0
        0x08, 0x04,    // iCal 2.0
        0x08, 0xFF,    // any type of object
    };
    const uint8_t *list = ops.supported_formats_list;
    uint16_t listLen = static_cast<uint16_t>(ops.supported_formats_list_len);
    if (listLen == 0) {
        list = defaultFormats;
        listLen = sizeof(defaultFormats);
    }
    if (listLen > SDP_OPP_SUPPORTED_FORMATS_MAX_LENGTH) {
        HILOGE("%{public}s: supported_formats_list_len %{public}u out of range", __FUNCTION__, listLen);
        return BT_STATUS_PARM_INVALID;
    }
    return SDP_AddSequenceAttribute(handle, 0x0303, list, listLen);
}

bt_status_t AddProfileSpecificAttributes(uint32_t handle, const bluetooth_sdp_record *record)
{
    if (record == nullptr) {
        HILOGE("AddProfileSpecificAttributes record is null");
        return BT_STATUS_PARM_INVALID;
    }
    int ret = BT_SUCCESS;
    switch (record->hdr.type) {
        case SDP_TYPE_MAP_MAS: {
            uint8_t masId = static_cast<uint8_t>(record->mas.mas_instance_id);
            ret = SDP_AddAttribute(handle, 0x0315, SDP_TYPE_UINT_8, &masId, sizeof(masId));
            if (ret != BT_SUCCESS) {
                break;
            }

            uint8_t msgTypes = static_cast<uint8_t>(record->mas.supported_message_types);
            ret = SDP_AddAttribute(handle, 0x0316, SDP_TYPE_UINT_8, &msgTypes, sizeof(msgTypes));
            if (ret != BT_SUCCESS) {
                break;
            }

            uint32_t features = record->mas.supported_features;
            ret = SDP_AddAttribute(handle, 0x0317, SDP_TYPE_UINT_32, &features, sizeof(features));
            break;
        }
        case SDP_TYPE_MAP_MNS: {
            uint32_t features = record->mns.supported_features;
            ret = SDP_AddAttribute(handle, 0x0317, SDP_TYPE_UINT_32, &features, sizeof(features));
            break;
        }
        case SDP_TYPE_PBAP_PSE: {
            uint8_t repos = static_cast<uint8_t>(record->pse.supported_repositories);
            ret = SDP_AddAttribute(handle, 0x0314, SDP_TYPE_UINT_8, &repos, sizeof(repos));
            if (ret != BT_SUCCESS) {
                break;
            }

            uint32_t features = record->pse.supported_features;
            ret = SDP_AddAttribute(handle, 0x0317, SDP_TYPE_UINT_32, &features, sizeof(features));
            break;
        }
        case SDP_TYPE_OPP_SERVER: {
            ret = AddOppFormats(handle, record->ops);
            break;
        }
        default:
            break;
    }
    if (ret != BT_SUCCESS) {
        HILOGE("AddProfileSpecificAttributes failed ret=%{public}d type=%{public}d", ret, record->hdr.type);
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

bool ClassIdForType(bluetooth_sdp_types type, uint16_t &uuid16)
{
    switch (type) {
        case SDP_TYPE_OPP_SERVER:
            uuid16 = 0x1105;    // Object Push
            return true;
        case SDP_TYPE_MAP_MAS:
            uuid16 = 0x1132;    // Message Access Server
            return true;
        case SDP_TYPE_MAP_MNS:
            uuid16 = 0x1133;    // Message Notification Server
            return true;
        case SDP_TYPE_PBAP_PSE:
            uuid16 = 0x112F;    // Phonebook Access - PSE
            return true;
        case SDP_TYPE_PBAP_PCE:
            uuid16 = 0x112E;    // Phonebook Access - PCE
            return true;
        default:
            return false;
    }
}

int AddClassAndName(uint32_t handle, const bluetooth_sdp_hdr_overlay &hdr)
{
    BtUuid classId = {};
    uint16_t typeUuid16 = 0;
    if (hdr.uuid.IsEmpty() && ClassIdForType(hdr.type, typeUuid16)) {
        classId.type = BT_UUID_16;
        classId.uuid16 = typeUuid16;
    } else {
        if (hdr.uuid.IsEmpty()) {
            HILOGW("%{public}s: hdr.uuid is empty for record type %{public}d",
                __FUNCTION__, static_cast<int>(hdr.type));
        }
        classId = ToBtUuid(hdr.uuid);
    }
    int ret = SDP_AddServiceClassIdList(handle, &classId, 1);
    if (ret != BT_SUCCESS) {
        return ret;
    }
    if (hdr.service_name != nullptr && hdr.service_name_length > 0) {
        ret = SDP_AddServiceName(handle, SDP_ATTRIBUTE_PRIMARY_LANGUAGE_BASE, hdr.service_name,
            static_cast<uint16_t>(hdr.service_name_length));
    }
    return ret;
}

int AddRfcommProtocol(uint32_t handle, int32_t channel, int32_t l2capPsm, bool includeObex)
{
    // GOEP profiles (PBAP/MAP/OPP): L2CAP -> RFCOMM(scn) -> OBEX
    SdpProtocolDescriptor protocol[3] = {};
    uint16_t count = 0;
    protocol[count].protocolUuid.type = BT_UUID_16;
    protocol[count].protocolUuid.uuid16 = UUID_PROTOCOL_L2CAP;
    if (l2capPsm > 0) {
        protocol[count].parameterNumber = 1;
        protocol[count].parameter[0].type = SDP_TYPE_UINT_16;
        protocol[count].parameter[0].value = static_cast<uint32_t>(l2capPsm);
    } else {
        protocol[count].parameterNumber = 0;
    }
    count++;
    if (channel >= 0) {
        protocol[count].protocolUuid.type = BT_UUID_16;
        protocol[count].protocolUuid.uuid16 = UUID_PROTOCOL_RFCOMM;
        protocol[count].parameterNumber = 1;
        protocol[count].parameter[0].type = SDP_TYPE_UINT_8;
        protocol[count].parameter[0].value = static_cast<uint32_t>(channel);
        count++;
    }
    if (includeObex) {
        protocol[count].protocolUuid.type = BT_UUID_16;
        protocol[count].protocolUuid.uuid16 = UUID_PROTOCOL_OBEX;
        protocol[count].parameterNumber = 0;
        count++;
    }
    return SDP_AddProtocolDescriptorList(handle, protocol, count);
}

int AddBrowseRoot(uint32_t handle)
{
    BtUuid browse = {};
    browse.type = BT_UUID_16;
    browse.uuid16 = SDP_PUBLIC_BROWSE_GROUP_ROOT_UUID;
    return SDP_AddBrowseGroupList(handle, &browse, 1);
}

int AddProfileDescriptor(uint32_t handle, const bluetooth_sdp_record *record, int32_t profileVersion)
{
    const bluetooth_sdp_hdr_overlay &hdr = record->hdr;
    if (profileVersion <= 0) {
        return BT_SUCCESS;
    }
    SdpProfileDescriptor profile = {};
    if (hdr.type == SDP_TYPE_PBAP_PSE || hdr.type == SDP_TYPE_PBAP_PCE) {
        profile.profileUuid.type = BT_UUID_16;
        profile.profileUuid.uuid16 = 0x1130;
    } else if (hdr.uuid.IsEmpty()) {
        uint16_t typeUuid16 = 0;
        if (!ClassIdForType(hdr.type, typeUuid16)) {
            HILOGW("%{public}s: no class id for record type %{public}d", __FUNCTION__,
                static_cast<int>(hdr.type));
            return BT_SUCCESS;
        }
        profile.profileUuid.type = BT_UUID_16;
        profile.profileUuid.uuid16 = typeUuid16;
    } else {
        profile.profileUuid = ToBtUuid(hdr.uuid);
    }
    profile.versionNumber = static_cast<uint16_t>(profileVersion);
    return SDP_AddBluetoothProfileDescriptorList(handle, &profile, 1);
}

bt_status_t RegisterRecord(uint32_t handle, int *recordHandle)
{
    int ret = SDP_RegisterServiceRecord(handle);
    if (ret != BT_SUCCESS) {
        HILOGE("%{public}s: register service record failed %{public}d", __FUNCTION__, ret);
        (void)SDP_DestroyServiceRecord(handle);
        return BT_STATUS_FAIL;
    }
    *recordHandle = static_cast<int>(handle);
    return BT_STATUS_SUCCESS;
}

bt_status_t AddPceRecord(uint32_t handle, bluetooth_sdp_record *record, const bluetooth_sdp_hdr_overlay &hdr,
    int *recordHandle)
{
    if (AddProfileDescriptor(handle, record, hdr.profile_version) != BT_SUCCESS) {
        (void)SDP_DestroyServiceRecord(handle);
        return BT_STATUS_FAIL;
    }
    if (AddBrowseRoot(handle) != BT_SUCCESS) {
        (void)SDP_DestroyServiceRecord(handle);
        return BT_STATUS_FAIL;
    }
    return RegisterRecord(handle, recordHandle);
}

bt_status_t CreateSdpRecord(bluetooth_sdp_record *record, int *recordHandle)
{
    if (record == nullptr || recordHandle == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    uint32_t handle = SDP_CreateServiceRecord();
    if (handle == 0) {
        HILOGE("%{public}s: create service record failed", __FUNCTION__);
        return BT_STATUS_FAIL;
    }

    const bluetooth_sdp_hdr_overlay &hdr = record->hdr;
    if (AddClassAndName(handle, hdr) != BT_SUCCESS) {
        (void)SDP_DestroyServiceRecord(handle);
        return BT_STATUS_FAIL;
    }
    if (hdr.type == SDP_TYPE_PBAP_PCE) {
        return AddPceRecord(handle, record, hdr, recordHandle);
    }

    const bool includeObex = (hdr.type == SDP_TYPE_PBAP_PSE || hdr.type == SDP_TYPE_MAP_MAS ||
        hdr.type == SDP_TYPE_MAP_MNS || hdr.type == SDP_TYPE_OPP_SERVER);
    if (AddRfcommProtocol(handle, hdr.rfcomm_channel_number, hdr.l2cap_psm, includeObex) != BT_SUCCESS) {
        (void)SDP_DestroyServiceRecord(handle);
        return BT_STATUS_FAIL;
    }
    (void)AddProfileDescriptor(handle, record, hdr.profile_version);
    (void)AddBrowseRoot(handle);
    if (AddProfileSpecificAttributes(handle, record) != BT_SUCCESS) {
        (void)SDP_DestroyServiceRecord(handle);
        return BT_STATUS_FAIL;
    }
    if (RegisterRecord(handle, recordHandle) != BT_STATUS_SUCCESS) {
        return BT_STATUS_FAIL;
    }
    HILOGI("%{public}s: record created type=%{public}d handle=%{public}u",
        __FUNCTION__, static_cast<int>(hdr.type), handle);
    return BT_STATUS_SUCCESS;
}

bt_status_t RemoveSdpRecord(int sdpHandle)
{
    if (sdpHandle <= 0) {
        return BT_STATUS_PARM_INVALID;
    }
    uint32_t handle = static_cast<uint32_t>(sdpHandle);
    (void)SDP_DeregisterServiceRecord(handle);
    int ret = SDP_DestroyServiceRecord(handle);
    return (ret == BT_SUCCESS) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

bt_status_t BtifSdpCreateSdpRecord(bluetooth_sdp_record *record, int *recordHandle)
{
    return CreateSdpRecord(record, recordHandle);
}

bt_status_t BtifSdpRemoveSdpRecord(int sdpHandle)
{
    return RemoveSdpRecord(sdpHandle);
}

} // namespace

namespace bluetooth {
namespace btif {
namespace sdp {

bool GetClassIdForType(bluetooth_sdp_types type, uint16_t &uuid16)
{
    return ClassIdForType(type, uuid16);
}

}  // namespace sdp
}  // namespace btif
}  // namespace bluetooth

const void *ProfileInterfaces::GetSdp()
{
    static const btsdp_interface_t table = {
        sizeof(btsdp_interface_t),
        BtifSdpInit,
        BtifSdpDeinit,
        BtifSdpSdpSearch,
        BtifSdpCreateSdpRecord,
        BtifSdpRemoveSdpRecord,
    };
    return &table;
}
