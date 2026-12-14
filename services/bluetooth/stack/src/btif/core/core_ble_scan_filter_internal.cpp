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

#include "btif/core/core_ble_scan_filter_internal.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <string>

#include "securec.h"
#include "hardware/bluetooth.h"
#include "hci/hci_le_vendor_packets.h"
#include "log.h"
#include "smp/smp.h"
#include "types/bluetooth/uuid.h"

namespace bluetooth {
namespace core {

/* Service-layer ApcfCommand::type codes (hardware/bt_common_types.h). */
constexpr uint8_t APCF_CMD_TYPE_BROADCASTER_ADDRESS = 0;
constexpr uint8_t APCF_CMD_TYPE_SERVICE_UUID = 2;
constexpr uint8_t APCF_CMD_TYPE_SERVICE_SOLICITATION_UUID = 3;
constexpr uint8_t APCF_CMD_TYPE_LOCAL_NAME = 4;
constexpr uint8_t APCF_CMD_TYPE_MANUFACTURER_DATA = 5;
constexpr uint8_t APCF_CMD_TYPE_SERVICE_DATA = 6;

/* SET_FILTERING_PARAMETERS working buffer (vendor packet max). */
constexpr size_t SET_FILTERING_PARAM_BUF_LEN = 32;

/* APCF per-command payload header: Action(1) || Filter Index(1) || Data Len(1). */
constexpr size_t APCF_FILTER_HDR_LEN = 3;

}  // namespace core
namespace soft_filter {

/* Typed constants use UPPER_SNAKE_CASE (not kCamelCase / #define). */
/* BTM_BLE adv filter type codes (same values as ble_scan_filter.cpp). */
constexpr uint8_t BTM_BLE_PF_ADDR_FILTER = 0;
constexpr uint8_t BTM_BLE_PF_SRVC_DATA = 1;
constexpr uint8_t BTM_BLE_PF_SRVC_UUID = 2;
constexpr uint8_t BTM_BLE_PF_SRVC_SOL_UUID = 3;
constexpr uint8_t BTM_BLE_PF_LOCAL_NAME = 4;
constexpr uint8_t BTM_BLE_PF_MANU_DATA = 5;
constexpr uint8_t BTM_BLE_PF_SRVC_DATA_PATTERN = 6;

/* HCI LE random address: resolvable private when two MSBits of MSB are 01. */
constexpr uint8_t BLE_ADDR_TYPE_RANDOM = 0x01;
constexpr uint8_t RPA_MSB_MASK = 0xC0;
constexpr uint8_t RPA_MSB_PATTERN = 0x40;
constexpr size_t BD_ADDR_MSB_INDEX = 5;
/* Bound soft-filter RPA resolve cache; drop-all on overflow (RPA rotates). */
constexpr size_t RPA_RESOLVE_CACHE_MAX = 32;

/* BLE ADV (Advertising Data) Type (Core Spec Supplement / Assigned Numbers). */
constexpr uint8_t ADV_TYPE_INCOMPLETE_LIST_UUID16 = 0x02;
constexpr uint8_t ADV_TYPE_COMPLETE_LIST_UUID16 = 0x03;
constexpr uint8_t ADV_TYPE_INCOMPLETE_LIST_UUID32 = 0x04;
constexpr uint8_t ADV_TYPE_COMPLETE_LIST_UUID32 = 0x05;
constexpr uint8_t ADV_TYPE_INCOMPLETE_LIST_UUID128 = 0x06;
constexpr uint8_t ADV_TYPE_COMPLETE_LIST_UUID128 = 0x07;
constexpr uint8_t ADV_TYPE_SHORTENED_LOCAL_NAME = 0x08;
constexpr uint8_t ADV_TYPE_COMPLETE_LOCAL_NAME = 0x09;
constexpr uint8_t ADV_TYPE_SOLICITATION_UUID16 = 0x14;
constexpr uint8_t ADV_TYPE_SOLICITATION_UUID128 = 0x15;
constexpr uint8_t ADV_TYPE_SERVICE_DATA_UUID16 = 0x16;
constexpr uint8_t ADV_TYPE_SOLICITATION_UUID32 = 0x1F;
constexpr uint8_t ADV_TYPE_SERVICE_DATA_UUID32 = 0x20;
constexpr uint8_t ADV_TYPE_SERVICE_DATA_UUID128 = 0x21;
constexpr uint8_t ADV_TYPE_MANUFACTURER_SPECIFIC = 0xFF;

/* ADV field layout inside an advertising data buffer: Len(1) || AD Type(1) || Data. */
constexpr size_t ADV_FIELD_LEN_BYTES = 1;
constexpr size_t ADV_FIELD_TYPE_OFF = 1;
constexpr size_t ADV_FIELD_TYPE_LEN = 1;
constexpr size_t ADV_FIELD_HEADER_LEN = 2;

constexpr uint8_t UUID_MASK_BYTE_ALL_ONES = 0xFF;
constexpr size_t ADV_LOCAL_NAME_BUF_LEN = 64;
constexpr size_t UUID16_BYTE_LEN = 2;
constexpr size_t UUID32_BYTE_LEN = 4;
constexpr size_t UUID128_BYTE_LEN = 16;
constexpr size_t MANU_DATA_COMPANY_ID_LEN = 2;

}  // namespace soft_filter
namespace {

constexpr uint8_t UINT8_LOW_BYTE_MASK = 0xFF;
constexpr size_t BYTE_BIT_WIDTH = 8;

void AppendLe16(std::vector<uint8_t> &out, uint16_t value)
{
    for (size_t i = 0; i < sizeof(value); i++) {
        out.push_back(static_cast<uint8_t>((value >> (BYTE_BIT_WIDTH * i)) & UINT8_LOW_BYTE_MASK));
    }
}

void AppendLe32(std::vector<uint8_t> &out, uint32_t value)
{
    for (size_t i = 0; i < sizeof(value); i++) {
        out.push_back(static_cast<uint8_t>((value >> (BYTE_BIT_WIDTH * i)) & UINT8_LOW_BYTE_MASK));
    }
}

uint16_t ReadLe16(const uint8_t *p)
{
    uint16_t value = 0;
    for (size_t i = 0; i < sizeof(value); i++) {
        value |= static_cast<uint16_t>(p[i]) << (BYTE_BIT_WIDTH * i);
    }
    return value;
}

uint32_t ReadLe32(const uint8_t *p)
{
    uint32_t value = 0;
    for (size_t i = 0; i < sizeof(value); i++) {
        value |= static_cast<uint32_t>(p[i]) << (BYTE_BIT_WIDTH * i);
    }
    return value;
}

}  // namespace
namespace core {

/* APCF concrete implementation: encode service-layer filter conditions as
 * vendor HCI 0xFD57 command payloads. Stateless; the dispatch file owns the
 * operation queue, the shared state and the completion governance. */
std::vector<uint8_t> BuildSetFilteringParameters(uint8_t action, uint8_t filterIndex,
    const btgatt_filt_param_setup_t *filtParam)
{
    std::vector<uint8_t> buf(SET_FILTERING_PARAM_BUF_LEN, 0);
    uint8_t len = HciLeAdvFilterBuildSetFilteringParameters(
        buf.data(), buf.size(), action, filterIndex,
        filtParam != nullptr ? filtParam->feat_seln : 0,
        filtParam != nullptr ? filtParam->list_logic_type : 0,
        filtParam != nullptr ? filtParam->filt_logic_type : 0,
        filtParam != nullptr ? static_cast<uint8_t>(filtParam->rssi_high_thres) : 0,
        filtParam != nullptr ? filtParam->dely_mode : 0,
        filtParam != nullptr ? filtParam->found_timeout : 0,
        filtParam != nullptr ? filtParam->found_timeout_cnt : 0,
        filtParam != nullptr ? static_cast<uint8_t>(filtParam->rssi_low_thres) : 0,
        filtParam != nullptr ? filtParam->lost_timeout : 0,
        filtParam != nullptr ? filtParam->num_of_tracking_entries : 0);
    buf.resize(len);
    return buf;
}

namespace {

/* Shortest little-endian encoding of a UUID (16/32/128 bit by representation). */
std::vector<uint8_t> EncodeUuidShortest(const bluetooth::Uuid &uuid)
{
    std::vector<uint8_t> data;
    size_t uuidLen = uuid.GetShortestRepresentationSize();
    if (uuidLen == bluetooth::Uuid::kNumBytes16) {
        AppendLe16(data, uuid.As16Bit());
    } else if (uuidLen == bluetooth::Uuid::kNumBytes32) {
        AppendLe32(data, uuid.As32Bit());
    } else {
        auto u = uuid.To128BitLE();
        data.assign(u.begin(), u.end());
    }
    return data;
}

/* UUID filter data: shortest UUID encoding, then the mask encoding (or 0xFF fill). */
std::vector<uint8_t> EncodeUuidFilterData(const bluetooth::Uuid &uuid, const bluetooth::Uuid &mask)
{
    std::vector<uint8_t> data = EncodeUuidShortest(uuid);
    if (!mask.IsEmpty()) {
        std::vector<uint8_t> maskData = EncodeUuidShortest(mask);
        data.insert(data.end(), maskData.begin(), maskData.end());
    } else {
        data.insert(data.end(), uuid.GetShortestRepresentationSize(),
            soft_filter::UUID_MASK_BYTE_ALL_ONES);
    }
    return data;
}

bool BuildBroadcasterAddressCmd(const ApcfCommand &f, uint8_t filterIndex, ApcfHciCmd &out)
{
    constexpr size_t broadAddrCmdBufLen = 10;
    std::vector<uint8_t> buf(broadAddrCmdBufLen);
    uint8_t len = HciLeAdvFilterBuildBroadcasterAddress(buf.data(), buf.size(),
        LE_ADV_FILTER_ACTION_ADD, filterIndex, f.address.address);
    if (len == 0) {
        return false;
    }
    buf.resize(len);
    out.subcode = LE_ADV_FILTER_SUBCODE_BROADCASTER_ADDRESS;
    out.param = std::move(buf);
    return true;
}

bool BuildServiceUuidCmd(const ApcfCommand &f, uint8_t filterIndex, ApcfHciCmd &out)
{
    bool solicitation = (f.type == APCF_CMD_TYPE_SERVICE_SOLICITATION_UUID);
    out.subcode = solicitation ? LE_ADV_FILTER_SUBCODE_SERVICE_SOL_UUID
                               : LE_ADV_FILTER_SUBCODE_SERVICE_UUID;
    std::vector<uint8_t> uuidData = EncodeUuidFilterData(f.uuid, f.uuid_mask);
    if (uuidData.empty()) {
        HILOGE("BuildServiceUuidCmd: empty UUID filter type %{public}u", f.type);
        return false;
    }
    if (uuidData.size() > static_cast<size_t>(UINT8_MAX - APCF_FILTER_HDR_LEN)) {
        HILOGE("BuildServiceUuidCmd: UUID filter data too long %{public}zu", uuidData.size());
        return false;
    }
    std::vector<uint8_t> buf(APCF_FILTER_HDR_LEN + uuidData.size());
    uint8_t len;
    if (solicitation) {
        len = HciLeAdvFilterBuildServiceSolicitationUuid(buf.data(), buf.size(),
            LE_ADV_FILTER_ACTION_ADD, filterIndex, uuidData.data(),
            static_cast<uint8_t>(uuidData.size()));
    } else {
        len = HciLeAdvFilterBuildServiceUuid(buf.data(), buf.size(),
            LE_ADV_FILTER_ACTION_ADD, filterIndex, uuidData.data(),
            static_cast<uint8_t>(uuidData.size()));
    }
    if (len == 0) {
        return false;
    }
    buf.resize(len);
    out.param = std::move(buf);
    return true;
}

bool BuildLocalNameCmd(const ApcfCommand &f, uint8_t filterIndex, ApcfHciCmd &out)
{
    if (f.name.size() > static_cast<size_t>(UINT8_MAX - APCF_FILTER_HDR_LEN)) {
        HILOGE("BuildLocalNameCmd: local name too long %{public}zu", f.name.size());
        return false;
    }
    std::vector<uint8_t> buf(APCF_FILTER_HDR_LEN + f.name.size());
    uint8_t len = HciLeAdvFilterBuildLocalName(buf.data(), buf.size(),
        LE_ADV_FILTER_ACTION_ADD, filterIndex, f.name.data(),
        static_cast<uint8_t>(f.name.size()));
    if (len == 0) {
        return false;
    }
    buf.resize(len);
    out.subcode = LE_ADV_FILTER_SUBCODE_LOCAL_NAME;
    out.param = std::move(buf);
    return true;
}

bool BuildManufacturerDataCmd(const ApcfCommand &f, uint8_t filterIndex, ApcfHciCmd &out)
{
    /* Header: APCF header + Company ID(2) + Company ID Mask(2). */
    constexpr size_t manuDataHdrLen = APCF_FILTER_HDR_LEN + 2 * sizeof(uint16_t);
    if (f.data.size() != f.data_mask.size() ||
        manuDataHdrLen + f.data.size() + f.data_mask.size() > UINT8_MAX) {
        HILOGE("BuildManufacturerDataCmd: manufacturer data/mask length invalid");
        return false;
    }
    std::vector<uint8_t> buf(manuDataHdrLen + f.data.size() + f.data_mask.size());
    uint8_t len = HciLeAdvFilterBuildManufacturerData(buf.data(), buf.size(),
        LE_ADV_FILTER_ACTION_ADD, filterIndex, f.company, f.company_mask,
        f.data.data(), static_cast<uint8_t>(f.data.size()),
        f.data_mask.data(), static_cast<uint8_t>(f.data_mask.size()));
    if (len == 0) {
        return false;
    }
    buf.resize(len);
    out.subcode = LE_ADV_FILTER_SUBCODE_MANUFACTURER_DATA;
    out.param = std::move(buf);
    return true;
}

bool BuildServiceDataCmd(const ApcfCommand &f, uint8_t filterIndex, ApcfHciCmd &out)
{
    if (f.data.size() != f.data_mask.size() ||
        APCF_FILTER_HDR_LEN + f.data.size() + f.data_mask.size() > UINT8_MAX) {
        HILOGE("BuildServiceDataCmd: service data/mask length invalid");
        return false;
    }
    std::vector<uint8_t> buf(APCF_FILTER_HDR_LEN + f.data.size() + f.data_mask.size());
    uint8_t len = HciLeAdvFilterBuildServiceData(buf.data(), buf.size(),
        LE_ADV_FILTER_ACTION_ADD, filterIndex, f.data.data(),
        static_cast<uint8_t>(f.data.size()), f.data_mask.data(),
        static_cast<uint8_t>(f.data_mask.size()));
    if (len == 0) {
        return false;
    }
    buf.resize(len);
    out.subcode = LE_ADV_FILTER_SUBCODE_SERVICE_DATA;
    out.param = std::move(buf);
    return true;
}

}  // namespace

bool AppendApcfCommandToOperation(ApcfPendingOperation &op, const ApcfCommand &f)
{
    ApcfHciCmd cmd;
    bool ok = false;
    switch (f.type) {
        case APCF_CMD_TYPE_BROADCASTER_ADDRESS:
            ok = BuildBroadcasterAddressCmd(f, op.filterIndex, cmd);
            break;
        case APCF_CMD_TYPE_SERVICE_UUID:
        case APCF_CMD_TYPE_SERVICE_SOLICITATION_UUID:
            ok = BuildServiceUuidCmd(f, op.filterIndex, cmd);
            break;
        case APCF_CMD_TYPE_LOCAL_NAME:
            ok = BuildLocalNameCmd(f, op.filterIndex, cmd);
            break;
        case APCF_CMD_TYPE_MANUFACTURER_DATA:
            ok = BuildManufacturerDataCmd(f, op.filterIndex, cmd);
            break;
        case APCF_CMD_TYPE_SERVICE_DATA:
            ok = BuildServiceDataCmd(f, op.filterIndex, cmd);
            break;
        default:
            HILOGW("AppendApcfCommandToOperation: unsupported filter type %{public}u", f.type);
            return false;
    }
    if (!ok) {
        HILOGW("AppendApcfCommandToOperation: build failed type %{public}u", f.type);
        return false;
    }
    op.cmds.push_back(std::move(cmd));
    return true;
}

}  // namespace core
namespace soft_filter {

/* Host soft-filter (no APCF), matching the service-layer ScanFilter rules:
 * - deviceId/address: full MAC equals (not prefix); optional IRK resolves RPA
 * - name: full Local Name equals (not contains)
 * - serviceUuid: full UUID equals (optional mask); ADV may list many UUIDs —
 *   match if any one equals the filter UUID
 * - rssi: IMMEDIATE / BATCHED apply rssi_high_thres
 *   (ON_FOUND / FENCE is rejected: no host soft Found/Lost engine)
 * Conditions within one filterIndex are AND; different filterIndices are OR. */

bool IrkIsPresent(const std::array<uint8_t, IRK_BYTE_LEN> &irk)
{
    return std::any_of(irk.begin(), irk.end(), [](uint8_t b) { return b != 0; });
}

bool IsResolvablePrivateAddress(uint8_t reportAddrType, const RawAddress &bda)
{
    if (reportAddrType != BLE_ADDR_TYPE_RANDOM) {
        return false;
    }
    uint8_t msb = bda.address[BD_ADDR_MSB_INDEX];
    return (msb & RPA_MSB_MASK) == RPA_MSB_PATTERN;
}

struct RpaResolveCacheEntry {
    std::array<uint8_t, RawAddress::kLength> rpa {};
    std::array<uint8_t, IRK_BYTE_LEN> irk {};
    bool resolved = false;
};

std::mutex g_rpaResolveCacheLock;
std::vector<RpaResolveCacheEntry> g_rpaResolveCache;

void ClearRpaResolveCacheLocked()
{
    g_rpaResolveCache.clear();
}

void ClearRpaResolveCache()
{
    std::lock_guard<std::mutex> lock(g_rpaResolveCacheLock);
    ClearRpaResolveCacheLocked();
}

bool ResolveRpaWithCache(const RawAddress &bda, const std::array<uint8_t, IRK_BYTE_LEN> &irk)
{
    {
        std::lock_guard<std::mutex> lock(g_rpaResolveCacheLock);
        for (const auto &entry : g_rpaResolveCache) {
            if (entry.irk == irk &&
                std::memcmp(entry.rpa.data(), bda.address, RawAddress::kLength) == 0) {
                return entry.resolved;
            }
        }
    }

    bool resolved = (SMP_ResolveRPA(bda.address, irk.data()) == SMP_RESOLVE_RPA_RESULT_YES);

    {
        std::lock_guard<std::mutex> lock(g_rpaResolveCacheLock);
        if (g_rpaResolveCache.size() >= RPA_RESOLVE_CACHE_MAX) {
            ClearRpaResolveCacheLocked();
        }
        RpaResolveCacheEntry entry;
        if (memcpy_s(entry.rpa.data(), entry.rpa.size(), bda.address, RawAddress::kLength) != EOK) {
            return resolved;
        }
        entry.irk = irk;
        entry.resolved = resolved;
        g_rpaResolveCache.push_back(entry);
    }
    return resolved;
}

/* Address matching rules:
 * - identity equality requires addr_type OK (or ALL)
 * - RPA + IRK resolve does not re-check addr_type (privacy path; host resolve /
 *   resolving-list style matching, not SF_ADDR type-only cases) */
bool MatchAddrWithOptionalIrk(const ApcfCommand &cmd, const RawAddress &bda, uint8_t reportAddrType)
{
    if (cmd.address.IsEmpty() && !IrkIsPresent(cmd.irk)) {
        return true;
    }
    bool typeOk = (cmd.addr_type == SOFT_FILTER_ADDR_TYPE_ALL) || (cmd.addr_type == reportAddrType);
    if (!cmd.address.IsEmpty() && cmd.address == bda && typeOk) {
        return true;
    }
    if (IrkIsPresent(cmd.irk) && IsResolvablePrivateAddress(reportAddrType, bda) &&
        ResolveRpaWithCache(bda, cmd.irk)) {
        return true;
    }
    return false;
}

bool ExtractAdvLocalName(const uint8_t *data, size_t len, char *out, size_t outLen)
{
    if (out == nullptr || outLen == 0) {
        return false;
    }
    out[0] = '\0';
    if (data == nullptr || len == 0) {
        return false;
    }
    size_t i = 0;
    while (i + ADV_FIELD_TYPE_OFF < len) {
        uint8_t fieldLen = data[i];
        if (fieldLen == 0 || (i + fieldLen) >= len) {
            break;
        }
        uint8_t adType = data[i + ADV_FIELD_TYPE_OFF];
        if ((adType == ADV_TYPE_SHORTENED_LOCAL_NAME || adType == ADV_TYPE_COMPLETE_LOCAL_NAME) &&
            fieldLen >= ADV_FIELD_TYPE_LEN) {
            size_t nameLen = static_cast<size_t>(fieldLen - ADV_FIELD_TYPE_LEN);
            if (nameLen >= outLen) {
                nameLen = outLen - 1;
            }
            if (memcpy_s(out, outLen, data + i + ADV_FIELD_HEADER_LEN, nameLen) != EOK) {
                out[0] = '\0';
                return false;
            }
            out[nameLen] = '\0';
            return true;
        }
        i += static_cast<size_t>(fieldLen) + ADV_FIELD_LEN_BYTES;
    }
    return false;
}

bool UuidMatchesWithMask(const bluetooth::Uuid &want, const bluetooth::Uuid &mask,
    const bluetooth::Uuid &got)
{
    const auto &w = want.To128BitBE();
    const auto &m = mask.To128BitBE();
    const auto &g = got.To128BitBE();
    bool maskAllOnes = true;
    for (size_t i = 0; i < bluetooth::Uuid::kNumBytes128; i++) {
        if (m[i] != UUID_MASK_BYTE_ALL_ONES) {
            maskAllOnes = false;
        }
        if ((w[i] & m[i]) != (g[i] & m[i])) {
            return false;
        }
    }
    if (mask.IsEmpty() || maskAllOnes) {
        return want == got;
    }
    return true;
}

void CollectUuid16List(const uint8_t *val, size_t vlen, std::vector<bluetooth::Uuid> &out)
{
    for (size_t off = 0; off + UUID16_BYTE_LEN <= vlen; off += UUID16_BYTE_LEN) {
        out.push_back(bluetooth::Uuid::From16Bit(ReadLe16(val + off)));
    }
}

void CollectUuid32List(const uint8_t *val, size_t vlen, std::vector<bluetooth::Uuid> &out)
{
    for (size_t off = 0; off + UUID32_BYTE_LEN <= vlen; off += UUID32_BYTE_LEN) {
        out.push_back(bluetooth::Uuid::From32Bit(ReadLe32(val + off)));
    }
}

void CollectUuid128List(const uint8_t *val, size_t vlen, std::vector<bluetooth::Uuid> &out)
{
    for (size_t off = 0; off + UUID128_BYTE_LEN <= vlen; off += UUID128_BYTE_LEN) {
        out.push_back(bluetooth::Uuid::From128BitLE(val + off));
    }
}

void CollectAdvServiceUuids(const uint8_t *data, size_t len, std::vector<bluetooth::Uuid> &out)
{
    if (data == nullptr || len == 0) {
        return;
    }
    size_t i = 0;
    while (i + ADV_FIELD_TYPE_OFF < len) {
        uint8_t fieldLen = data[i];
        if (fieldLen == 0 || (i + fieldLen) >= len) {
            break;
        }
        uint8_t adType = data[i + ADV_FIELD_TYPE_OFF];
        const uint8_t *val = data + i + ADV_FIELD_HEADER_LEN;
        size_t vlen = static_cast<size_t>(fieldLen - ADV_FIELD_TYPE_LEN);
        if ((adType == ADV_TYPE_INCOMPLETE_LIST_UUID16 || adType == ADV_TYPE_COMPLETE_LIST_UUID16) &&
            vlen >= UUID16_BYTE_LEN) {
            CollectUuid16List(val, vlen, out);
        } else if (adType == ADV_TYPE_INCOMPLETE_LIST_UUID32 ||
                   adType == ADV_TYPE_COMPLETE_LIST_UUID32) {
            if (vlen >= UUID32_BYTE_LEN) {
                CollectUuid32List(val, vlen, out);
            }
        } else if ((adType == ADV_TYPE_INCOMPLETE_LIST_UUID128 ||
            adType == ADV_TYPE_COMPLETE_LIST_UUID128) && vlen >= UUID128_BYTE_LEN) {
            CollectUuid128List(val, vlen, out);
        }
        i += static_cast<size_t>(fieldLen) + ADV_FIELD_LEN_BYTES;
    }
}

void CollectAdvSolicitationUuids(const uint8_t *data, size_t len, std::vector<bluetooth::Uuid> &out)
{
    if (data == nullptr || len == 0) {
        return;
    }
    size_t i = 0;
    while (i + ADV_FIELD_TYPE_OFF < len) {
        uint8_t fieldLen = data[i];
        if (fieldLen == 0 || (i + fieldLen) >= len) {
            break;
        }
        uint8_t adType = data[i + ADV_FIELD_TYPE_OFF];
        const uint8_t *val = data + i + ADV_FIELD_HEADER_LEN;
        size_t vlen = static_cast<size_t>(fieldLen - ADV_FIELD_TYPE_LEN);
        if (adType == ADV_TYPE_SOLICITATION_UUID16 && vlen >= UUID16_BYTE_LEN) {
            CollectUuid16List(val, vlen, out);
        } else if (adType == ADV_TYPE_SOLICITATION_UUID32 && vlen >= UUID32_BYTE_LEN) {
            CollectUuid32List(val, vlen, out);
        } else if (adType == ADV_TYPE_SOLICITATION_UUID128 && vlen >= UUID128_BYTE_LEN) {
            CollectUuid128List(val, vlen, out);
        }
        i += static_cast<size_t>(fieldLen) + ADV_FIELD_LEN_BYTES;
    }
}

bool MatchPartialData(const std::vector<uint8_t> &want, const std::vector<uint8_t> &mask,
    const uint8_t *got, size_t gotLen)
{
    if (want.empty()) {
        return got != nullptr && gotLen > 0;
    }
    if (got == nullptr || gotLen < want.size()) {
        return false;
    }
    for (size_t i = 0; i < want.size(); i++) {
        uint8_t m = (i < mask.size()) ? mask[i] : UUID_MASK_BYTE_ALL_ONES;
        if ((want[i] & m) != (got[i] & m)) {
            return false;
        }
    }
    return true;
}

size_t GetServiceDataUuidByteLen(uint8_t adType)
{
    if (adType == ADV_TYPE_SERVICE_DATA_UUID16) {
        return UUID16_BYTE_LEN;
    }
    if (adType == ADV_TYPE_SERVICE_DATA_UUID32) {
        return UUID32_BYTE_LEN;
    }
    if (adType == ADV_TYPE_SERVICE_DATA_UUID128) {
        return UUID128_BYTE_LEN;
    }
    return 0;
}

bool MatchServiceDataPattern(const std::vector<uint8_t> &want, const std::vector<uint8_t> &mask,
    const uint8_t *advData, size_t advLen)
{
    if (want.empty()) {
        return true;
    }
    if (advData == nullptr || advLen == 0) {
        return false;
    }
    size_t i = 0;
    while (i + ADV_FIELD_TYPE_OFF < advLen) {
        uint8_t fieldLen = advData[i];
        if (fieldLen == 0 || (i + fieldLen) >= advLen) {
            break;
        }
        uint8_t adType = advData[i + ADV_FIELD_TYPE_OFF];
        size_t uuidLen = GetServiceDataUuidByteLen(adType);
        if (uuidLen > 0) {
            const uint8_t *val = advData + i + ADV_FIELD_HEADER_LEN;
            size_t vlen = static_cast<size_t>(fieldLen - ADV_FIELD_TYPE_LEN);
            /* Pass1: full Value prefix (UUID || data; the app may include the UUID). */
            if (MatchPartialData(want, mask, val, vlen)) {
                return true;
            }
            /* Pass2: payload only after UUID (the filter may omit the UUID). */
            if (vlen > uuidLen && MatchPartialData(want, mask, val + uuidLen, vlen - uuidLen)) {
                return true;
            }
        }
        i += static_cast<size_t>(fieldLen) + ADV_FIELD_LEN_BYTES;
    }
    return false;
}

bool FindManufData(const uint8_t *data, size_t len, uint16_t company, const uint8_t **out,
    size_t *outLen)
{
    if (out == nullptr || outLen == nullptr) {
        return false;
    }
    *out = nullptr;
    *outLen = 0;
    if (data == nullptr || len == 0) {
        return false;
    }
    size_t i = 0;
    while (i + ADV_FIELD_TYPE_OFF < len) {
        uint8_t fieldLen = data[i];
        if (fieldLen == 0 || (i + fieldLen) >= len) {
            break;
        }
        uint8_t adType = data[i + ADV_FIELD_TYPE_OFF];
        if (adType == ADV_TYPE_MANUFACTURER_SPECIFIC &&
            fieldLen >= ADV_FIELD_TYPE_LEN + MANU_DATA_COMPANY_ID_LEN) {
            uint16_t id = ReadLe16(data + i + ADV_FIELD_HEADER_LEN);
            if (id == company) {
                *out = data + i + ADV_FIELD_HEADER_LEN + MANU_DATA_COMPANY_ID_LEN;
                *outLen = static_cast<size_t>(fieldLen) - ADV_FIELD_TYPE_LEN - MANU_DATA_COMPANY_ID_LEN;
                return true;
            }
        }
        i += static_cast<size_t>(fieldLen) + ADV_FIELD_LEN_BYTES;
    }
    return false;
}

bool MatchLocalNameCmd(const ApcfCommand &cmd, const uint8_t *advData, size_t advLen)
{
    if (cmd.name.empty()) {
        return true;
    }
    char advName[ADV_LOCAL_NAME_BUF_LEN] = {0};
    if (!ExtractAdvLocalName(advData, advLen, advName, sizeof(advName))) {
        return false;
    }
    std::string want(reinterpret_cast<const char *>(cmd.name.data()), cmd.name.size());
    return want == advName;
}

bool MatchServiceUuidCmd(const ApcfCommand &cmd, const uint8_t *advData, size_t advLen)
{
    if (cmd.uuid.IsEmpty()) {
        return true;
    }
    std::vector<bluetooth::Uuid> uuids;
    CollectAdvServiceUuids(advData, advLen, uuids);
    for (const auto &u : uuids) {
        if (UuidMatchesWithMask(cmd.uuid, cmd.uuid_mask, u)) {
            return true;
        }
    }
    return false;
}

bool MatchSolicitationUuidCmd(const ApcfCommand &cmd, const uint8_t *advData, size_t advLen)
{
    if (cmd.uuid.IsEmpty()) {
        return true;
    }
    std::vector<bluetooth::Uuid> uuids;
    CollectAdvSolicitationUuids(advData, advLen, uuids);
    for (const auto &u : uuids) {
        if (UuidMatchesWithMask(cmd.uuid, cmd.uuid_mask, u)) {
            return true;
        }
    }
    return false;
}

bool MatchManufacturerDataCmd(const ApcfCommand &cmd, const uint8_t *advData, size_t advLen)
{
    const uint8_t *payload = nullptr;
    size_t payloadLen = 0;
    if (!FindManufData(advData, advLen, cmd.company, &payload, &payloadLen)) {
        return false;
    }
    return MatchPartialData(cmd.data, cmd.data_mask, payload, payloadLen);
}

bool MatchOneApcfCommand(const ApcfCommand &cmd, const RawAddress &bda, uint8_t reportAddrType,
    const uint8_t *advData, size_t advLen)
{
    switch (cmd.type) {
        case BTM_BLE_PF_ADDR_FILTER:
            return MatchAddrWithOptionalIrk(cmd, bda, reportAddrType);
        case BTM_BLE_PF_LOCAL_NAME:
            return MatchLocalNameCmd(cmd, advData, advLen);
        case BTM_BLE_PF_SRVC_UUID:
            return MatchServiceUuidCmd(cmd, advData, advLen);
        case BTM_BLE_PF_SRVC_SOL_UUID:
            return MatchSolicitationUuidCmd(cmd, advData, advLen);
        case BTM_BLE_PF_MANU_DATA:
            return MatchManufacturerDataCmd(cmd, advData, advLen);
        case BTM_BLE_PF_SRVC_DATA:
            /* Host has no APCF service-data-change engine; ignore (do not reject). */
            HILOGD("BTM_BLE_PF_SRVC_DATA: host soft-filter has no change engine, ignore");
            return true;
        case BTM_BLE_PF_SRVC_DATA_PATTERN:
            return MatchServiceDataPattern(cmd.data, cmd.data_mask, advData, advLen);
        default:
            return true;
    }
}

bool MatchFilterCommands(const std::vector<ApcfCommand> &cmds, const RawAddress &bda,
    uint8_t reportAddrType, const uint8_t *advData, size_t advLen)
{
    if (cmds.empty()) {
        return true;
    }
    for (const auto &cmd : cmds) {
        if (!MatchOneApcfCommand(cmd, bda, reportAddrType, advData, advLen)) {
            return false;
        }
    }
    return true;
}

/* IMMEDIATE / BATCHED apply rssi_high_thres; ON_FOUND ignores it.
 * BATCHED has no hardware batch queue here; the service layer treats it as a
 * duty-cycle mode, so soft filtering behaves the same as IMMEDIATE. */
bool PassRssiHighThres(int8_t rssi, const btgatt_filt_param_setup_t &param)
{
    if (param.dely_mode == DELIVERY_MODE_ON_FOUND) {
        return true;
    }
    /* Stored as uint8_t; service wrote signed dBm via static_cast<uint8_t>. */
    return rssi >= static_cast<int8_t>(param.rssi_high_thres);
}

bool PassHostSoftFilterSnapshot(bool filterEnabled,
    const std::map<int, std::vector<ApcfCommand>> &hostFilters,
    const std::map<int, btgatt_filt_param_setup_t> &hostFiltParams, const RawAddress &bda,
    uint8_t reportAddrType, const uint8_t *advData, size_t advLen, int8_t rssi)
{
    if (!filterEnabled || (hostFilters.empty() && hostFiltParams.empty())) {
        return true;
    }
    std::set<int> indices;
    for (const auto &entry : hostFilters) {
        indices.insert(entry.first);
    }
    for (const auto &entry : hostFiltParams) {
        indices.insert(entry.first);
    }
    bool anyConfigured = false;
    for (int idx : indices) {
        auto filterIt = hostFilters.find(idx);
        auto paramIt = hostFiltParams.find(idx);
        bool hasContent = (filterIt != hostFilters.end() && !filterIt->second.empty());
        bool hasParam = (paramIt != hostFiltParams.end());
        if (!hasContent && !hasParam) {
            continue;
        }
        anyConfigured = true;
        /* Content (if any) AND rssi_high_thres (if param stored); empty content
         * with only ParamSetup is RSSI-only (or default -128 = no effective cut). */
        if (hasContent &&
            !MatchFilterCommands(filterIt->second, bda, reportAddrType, advData, advLen)) {
            continue;
        }
        if (hasParam && !PassRssiHighThres(rssi, paramIt->second)) {
            continue;
        }
        return true;
    }
    return !anyConfigured;
}

uint8_t ApplyScanFilterParamAction(uint8_t action, uint8_t filtIndex,
    const btgatt_filt_param_setup_t *filtParam,
    std::map<int, std::vector<ApcfCommand>> &hostFilters,
    std::map<int, btgatt_filt_param_setup_t> &hostFiltParams,
    std::set<uint8_t> &filterIndices, bool &filtersMutated)
{
    filtersMutated = false;
    if (action == FILTER_ACTION_ADD && filtParam != nullptr &&
        filtParam->dely_mode == DELIVERY_MODE_ON_FOUND) {
        return BT_STATUS_UNSUPPORTED;
    }
    if (action == FILTER_ACTION_ADD && filtIndex == FILTER_INDEX_ALL) {
        return BT_STATUS_UNSUPPORTED;
    }
    if (action == FILTER_ACTION_CLEAR ||
        (action == FILTER_ACTION_DELETE && filtIndex == FILTER_INDEX_ALL)) {
        hostFiltParams.clear();
        hostFilters.clear();
        filterIndices.clear();
        filtersMutated = true;
        return BT_STATUS_SUCCESS;
    }
    if (action == FILTER_ACTION_DELETE) {
        int idx = static_cast<int>(filtIndex);
        hostFiltParams.erase(idx);
        hostFilters.erase(idx);
        filterIndices.erase(filtIndex);
        filtersMutated = true;
        return BT_STATUS_SUCCESS;
    }
    if (action == FILTER_ACTION_ADD) {
        filterIndices.insert(filtIndex);
        if (filtParam != nullptr) {
            hostFiltParams[static_cast<int>(filtIndex)] = *filtParam;
        }
        return BT_STATUS_SUCCESS;
    }
    return BT_STATUS_FAIL;
}

uint8_t ApplyScanFilterAdd(int filterIndex, std::vector<ApcfCommand> filters,
    std::map<int, std::vector<ApcfCommand>> &hostFilters, std::set<uint8_t> &filterIndices)
{
    if (filterIndex == static_cast<int>(FILTER_INDEX_ALL)) {
        return BT_STATUS_FAIL;
    }
    /* Empty filter content is allowed: the entry matches all reports (RSSI gate only). */
    filterIndices.insert(static_cast<uint8_t>(filterIndex));
    hostFilters[filterIndex] = std::move(filters);
    return BT_STATUS_SUCCESS;
}

void ApplyScanFilterClear(int filtIndex,
    std::map<int, std::vector<ApcfCommand>> &hostFilters,
    std::map<int, btgatt_filt_param_setup_t> &hostFiltParams,
    std::set<uint8_t> &filterIndices)
{
    if (filtIndex == static_cast<int>(FILTER_INDEX_ALL)) {
        filterIndices.clear();
        hostFilters.clear();
        hostFiltParams.clear();
        return;
    }
    filterIndices.erase(static_cast<uint8_t>(filtIndex));
    hostFilters.erase(filtIndex);
    hostFiltParams.erase(filtIndex);
}

}  // namespace soft_filter
}  // namespace bluetooth
