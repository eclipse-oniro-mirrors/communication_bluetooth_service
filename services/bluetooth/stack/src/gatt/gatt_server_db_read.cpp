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
#define LOG_TAG "gatt_server_db_read"
#endif

#include "att.h"

#include <cstdint>
#include <new>
#include <vector>

#include "gatt_server_db_read.h"

#include "gatt_server_manager.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {

/* ATT field sizes (Core v5.2 Vol3 Part F); local copies per the stack's
 * per-file constant convention (gatt_server_manager.cpp keeps its own set). */
constexpr size_t UUID16_BYTE_LEN = 2;
constexpr size_t UUID128_BYTE_LEN = 16;
constexpr uint8_t BITS_PER_BYTE = 8;
constexpr uint8_t ATT_HANDLE_BYTE_LEN = 2;
constexpr uint8_t ATT_CHAR_DECL_PROP_BYTE_LEN = 1;
constexpr uint8_t ATT_CHAR_DECL_VALUE_HANDLE_BYTE_LEN = 2;
constexpr uint8_t ATT_CHAR_DECL_UUID_OFFSET =
    ATT_CHAR_DECL_PROP_BYTE_LEN + ATT_CHAR_DECL_VALUE_HANDLE_BYTE_LEN;

/* Fill a declaration value that is just a UUID in little-endian order (service
 * and descriptor declarations). valueLen must be UUID16_BYTE_LEN or
 * UUID128_BYTE_LEN; returns false on an invalid length or a copy failure. */
bool FillUuidDeclValue(const ::bluetooth::Uuid &uuid, uint16_t valueLen, uint8_t *out)
{
    if (valueLen != UUID16_BYTE_LEN && valueLen != UUID128_BYTE_LEN) {
        return false;
    }
    if (valueLen == UUID128_BYTE_LEN) {
        auto u128 = uuid.To128BitLE();
        return memcpy_s(out, valueLen, u128.data(), UUID128_BYTE_LEN) == EOK;
    }
    uint16_t u16 = uuid.As16Bit();
    out[0] = static_cast<uint8_t>(u16 & 0xFF);
    out[1] = static_cast<uint8_t>((u16 >> BITS_PER_BYTE) & 0xFF);
    return true;
}

/* Fill one characteristic declaration value: properties, value handle and
 * characteristic UUID, all little-endian. valueLen must match has128. */
static bool FillCharacteristicDeclValue(const GattServerAttribute &a, uint16_t valueLen,
    bool has128, uint8_t *out)
{
    const uint16_t expect = static_cast<uint16_t>(ATT_CHAR_DECL_PROP_BYTE_LEN +
        ATT_HANDLE_BYTE_LEN + (has128 ? UUID128_BYTE_LEN : UUID16_BYTE_LEN));
    if (valueLen != expect) {
        return false;
    }
    uint16_t valueHandle = (a.valueHandle != 0) ? a.valueHandle : a.handle;
    out[0] = a.properties;
    out[ATT_CHAR_DECL_PROP_BYTE_LEN] = static_cast<uint8_t>(valueHandle & 0xFF);
    out[ATT_CHAR_DECL_PROP_BYTE_LEN + 1] = static_cast<uint8_t>((valueHandle >> BITS_PER_BYTE) & 0xFF);
    if (has128) {
        auto u128 = a.uuid.To128BitLE();
        return memcpy_s(out + ATT_CHAR_DECL_UUID_OFFSET,
            valueLen - ATT_CHAR_DECL_UUID_OFFSET, u128.data(), UUID128_BYTE_LEN) == EOK;
    }
    uint16_t cu = a.uuid.As16Bit();
    out[ATT_CHAR_DECL_UUID_OFFSET] = static_cast<uint8_t>(cu & 0xFF);
    out[ATT_CHAR_DECL_UUID_OFFSET + 1] = static_cast<uint8_t>((cu >> BITS_PER_BYTE) & 0xFF);
    return true;
}

/* True when a 128-bit-UUID characteristic or descriptor declaration of an
 * enabled service sits in the handle range. */
static bool HasWideAttributeInRange(const std::vector<GattServerService> &services,
    uint16_t startH, uint16_t endH)
{
    for (auto &s : services) {
        if (!s.enabled) {
            continue;
        }
        for (auto &a : s.attributes) {
            if (a.handle >= startH && a.handle <= endH &&
                (a.type == BTGATT_DB_CHARACTERISTIC || a.type == BTGATT_DB_DESCRIPTOR) &&
                !a.uuid.Is16Bit()) {
                return true;
            }
        }
    }
    return false;
}

/* Build one characteristic-declaration response item. Skip paths before the
 * allocation leave nothing to release; a fill failure releases its own
 * allocation, so the caller only pushes the item on a true return. */
static bool BuildCharacteristicDeclItem(const GattServerAttribute &a, uint16_t startH, uint16_t endH,
    uint16_t valueLen, bool has128, AttReadByTypeRspDataList &item)
{
    if (a.type != BTGATT_DB_CHARACTERISTIC || a.properties == 0 ||
        a.handle < startH || a.handle > endH) {
        return false;
    }
    item.attHandle.attHandle = a.handle;
    if (valueLen != ATT_CHAR_DECL_PROP_BYTE_LEN + ATT_HANDLE_BYTE_LEN + UUID16_BYTE_LEN &&
        valueLen != ATT_CHAR_DECL_PROP_BYTE_LEN + ATT_HANDLE_BYTE_LEN + UUID128_BYTE_LEN) {
        return false;
    }
    item.attributeValue = new (std::nothrow) uint8_t[valueLen > 0 ? valueLen : 1];
    if (item.attributeValue == nullptr) {
        return false;
    }
    if (!FillCharacteristicDeclValue(a, valueLen, has128, item.attributeValue)) {
        delete[] item.attributeValue;
        item.attributeValue = nullptr;
        return false;
    }
    return true;
}

void GattServerManager::ReadCharacteristicDeclarations(uint16_t startH, uint16_t endH,
    std::vector<AttReadByTypeRspDataList> &results, uint16_t &valueLen)
{
    bool has128 = HasWideAttributeInRange(services_, startH, endH);
    valueLen = has128 ? static_cast<uint16_t>(ATT_CHAR_DECL_PROP_BYTE_LEN +
        ATT_HANDLE_BYTE_LEN + UUID128_BYTE_LEN)
                      : static_cast<uint16_t>(ATT_CHAR_DECL_PROP_BYTE_LEN +
        ATT_HANDLE_BYTE_LEN + UUID16_BYTE_LEN);
    for (auto &s : services_) {
        if (!s.enabled) {
            continue;
        }
        for (auto &a : s.attributes) {
            AttReadByTypeRspDataList item = {};
            if (BuildCharacteristicDeclItem(a, startH, endH, valueLen, has128, item)) {
                results.push_back(item);
            }
        }
    }
}

/* True when a 128-bit-UUID descriptor declaration sits in the handle range. */
static bool HasWideDescriptorInRange(const std::vector<GattServerService> &services,
    uint16_t startH, uint16_t endH)
{
    for (auto &s : services) {
        /* Same gate as the item loop below and HasWideAttributeInRange: a stopped
         * service's descriptor must not distort the response width pre-scan. */
        if (!s.enabled) {
            continue;
        }
        for (auto &a : s.attributes) {
            if (a.handle >= startH && a.handle <= endH &&
                a.type == BTGATT_DB_DESCRIPTOR && !a.uuid.Is16Bit()) {
                return true;
            }
        }
    }
    return false;
}

/* Descriptor match rule for Read By Type: the attribute type must be a
 * descriptor in range and the UUID must equal the requested one. (0x2803 is
 * the Characteristic Declaration UUID and dispatches to the characteristic
 * path - never here.) */
static bool IsDescriptorInReadRange(const GattServerAttribute &a, uint16_t startH, uint16_t endH,
    uint16_t reqUuid)
{
    if (a.type != BTGATT_DB_DESCRIPTOR || a.handle < startH || a.handle > endH) {
        return false;
    }
    return a.uuid.Is16Bit() && a.uuid.As16Bit() == reqUuid;
}

void GattServerManager::ReadDescriptorDeclarations(uint16_t startH, uint16_t endH,
    uint16_t reqUuid, std::vector<AttReadByTypeRspDataList> &results, uint16_t &valueLen)
{
    bool has128 = HasWideDescriptorInRange(services_, startH, endH);
    valueLen = has128 ? static_cast<uint16_t>(UUID128_BYTE_LEN)
                      : static_cast<uint16_t>(UUID16_BYTE_LEN);
    for (auto &s : services_) {
        if (!s.enabled) {
            continue;
        }
        for (auto &a : s.attributes) {
            if (!IsDescriptorInReadRange(a, startH, endH, reqUuid)) {
                continue;
            }
            AttReadByTypeRspDataList item = {};
            item.attHandle.attHandle = a.handle;
            /* valueLen was fixed to 2 or 16 above; no re-validation needed. */
            item.attributeValue = new (std::nothrow) uint8_t[valueLen > 0 ? valueLen : 1];
            if (item.attributeValue == nullptr) {
                continue;
            }
            if (!FillUuidDeclValue(a.uuid, valueLen, item.attributeValue)) {
                delete[] item.attributeValue;
                continue;
            }
            results.push_back(item);
        }
    }
}

}  // namespace bluetooth
}  // namespace OHOS
