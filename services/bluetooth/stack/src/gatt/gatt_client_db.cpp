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
#define LOG_TAG "btif_gatt_client"
#endif

#include "gatt_client_discovery.h"
#include "btif/profiles/gatt/gatt_internal.h"

#include "log.h"

#include <algorithm>

namespace OHOS {
namespace bluetooth {

namespace {
/* Tuple field index of the service UUID inside ConnDiscoveryState::primaryServices. */
constexpr size_t PRIMARY_SVC_INDEX_UUID = 2;
}

/* Helper: build a btgatt_db_element_t and append it to db.
 *
 * For BTGATT_DB_CHARACTERISTIC the service layer reads `attribute_handle`
 * as the characteristic VALUE handle (this codebase has no separate
 * value_handle field on btgatt_db_element_t -- see bt_common_types.h).
 * We therefore set attribute_handle = valueHandle for characteristics
 * and ignore the char declaration's handle for the wire-level element.
 * For DESCRIPTOR, attribute_handle is the descriptor's own handle. */
void GattClientDiscovery::EmitDbElement(std::vector<btgatt_db_element_t> &db,
                                        uint16_t handle, uint16_t valueHandle,
                                        const ::bluetooth::Uuid &uuid,
                                        uint8_t properties, uint16_t permissions,
                                        bt_gatt_db_attribute_type_t type)
{
    btgatt_db_element_t elem = {};
    elem.uuid = uuid;
    elem.type = type;
    elem.properties = properties;
    elem.permissions = permissions;
    if (type == BTGATT_DB_PRIMARY_SERVICE || type == BTGATT_DB_SECONDARY_SERVICE) {
        elem.attribute_handle = handle;
        elem.start_handle = handle;
        /* end_handle is set by the caller via EmitPrimaryService below since
         * it requires information from the read-by-group-type response. */
    } else if (type == BTGATT_DB_CHARACTERISTIC) {
        /* Service layer treats `attribute_handle` as the value handle. */
        elem.attribute_handle = valueHandle;
        elem.properties = properties;
    } else {
        elem.attribute_handle = handle;
    }
    db.push_back(elem);
}

/* Emit a primary/secondary service entry with both start_handle and end_handle
 * populated (from the Read By Group Type response). */
void GattClientDiscovery::EmitPrimaryService(std::vector<btgatt_db_element_t> &db,
                                             uint16_t start, uint16_t end, const ::bluetooth::Uuid &uuid)
{
    btgatt_db_element_t elem = {};
    elem.uuid = uuid;
    elem.type = BTGATT_DB_PRIMARY_SERVICE;
    elem.properties = 0;
    elem.permissions = 0;
    elem.attribute_handle = start;
    elem.start_handle = start;
    elem.end_handle = end;
    db.push_back(elem);
}

/* Emit the characteristics (and their descriptors) of one service, in
 * char-grouped order so the service-layer's svc.back().characteristics_.back()
 * attribution matches reality. Descriptors are matched to their owning
 * characteristic by handle: a descriptor at handle D belongs to the
 * characteristic whose [valueHandle, nextDecl-1] range covers D (or
 * [valueHandle, serviceEnd] for the last char in a service). */
void GattClientDiscovery::EmitServiceChars(std::vector<btgatt_db_element_t> &db, const ConnDiscoveryState &st,
                                           uint16_t svcStart, uint16_t svcEnd,
                                           size_t &charCount, size_t &descCount)
{
    struct Chr {
        uint16_t attrHandle;
        uint16_t valueHandle;
        uint8_t properties;
        ::bluetooth::Uuid charUuid;
    };
    std::vector<Chr> chars;
    for (const auto &chr : st.characteristics) {
        uint16_t attrHandle = std::get<0>(chr);
        uint8_t properties = std::get<1>(chr);
        uint16_t valueHandle = std::get<2>(chr);
        if (attrHandle >= svcStart && attrHandle <= svcEnd) {
            chars.push_back({attrHandle, valueHandle, properties, std::get<3>(chr)});
        }
    }
    std::sort(chars.begin(), chars.end(),
        [](const Chr &a, const Chr &b) { return a.attrHandle < b.attrHandle; });

    for (size_t i = 0; i < chars.size(); ++i) {
        const Chr &c = chars[i];
        EmitDbElement(db, c.attrHandle, c.valueHandle, c.charUuid,
                      c.properties, 0, BTGATT_DB_CHARACTERISTIC);
        charCount++;

        /* Descriptor range: (valueHandle, nextDecl-1] or [valueHandle+1,
         * serviceEnd] for the last char. */
        uint16_t descLo = static_cast<uint16_t>(c.valueHandle + 1);
        uint16_t descHi = (i + 1 < chars.size())
                              ? static_cast<uint16_t>(chars[i + 1].attrHandle - 1)
                              : svcEnd;
        if (descLo > descHi) {
            continue;
        }
        for (const auto &desc : st.descriptors) {
            uint16_t attrHandle = std::get<0>(desc);
            uint16_t perms = std::get<2>(desc);
            if (attrHandle >= descLo && attrHandle <= descHi) {
                EmitDbElement(db, attrHandle, 0, std::get<1>(desc),
                              0, perms, BTGATT_DB_DESCRIPTOR);
                descCount++;
            }
        }
    }
}

void GattClientDiscovery::BuildGattDb(const ConnDiscoveryState &st, std::vector<btgatt_db_element_t> &db,
                                      size_t &primaryCount, size_t &charCount, size_t &descCount,
                                      const ::bluetooth::Uuid *filterUuid)
{
    for (const auto &svc : st.primaryServices) {
        if (filterUuid != nullptr && std::get<PRIMARY_SVC_INDEX_UUID>(svc) != *filterUuid) {
            continue;
        }
        uint16_t svcStart = std::get<0>(svc);
        uint16_t svcEnd = std::get<1>(svc);
        EmitPrimaryService(db, svcStart, svcEnd, std::get<PRIMARY_SVC_INDEX_UUID>(svc));
        primaryCount++;
        EmitServiceChars(db, st, svcStart, svcEnd, charCount, descCount);
    }
}

bt_status_t GattClientDiscovery::GetGattDb(int connId)
{
    HILOGI("[GET_GATT_DB] enter connId=%{public}d", connId);
    uint16_t connectHandle = static_cast<uint16_t>(connId);
    ConnDiscoveryState snapshot;
    bool haveState = false;
    {
        std::lock_guard<std::mutex> lock(discoveryMutex_);
        auto it = discoveryState_.find(connectHandle);
        if (it != discoveryState_.end()) {
            snapshot = it->second;
            haveState = true;
        } else {
            HILOGW("[GET_GATT_DB] conn=%{public}04x no discovery cache (search_service first)", connectHandle);
        }
    }
    /* Build outside the lock: only the map lookup/copy needs discoveryMutex_. */
    std::vector<btgatt_db_element_t> db;
    size_t primaryCount = 0;
    size_t charCount = 0;
    size_t descCount = 0;
    if (haveState) {
        BuildGattDb(snapshot, db, primaryCount, charCount, descCount);
    }
    HILOGI("[GET_GATT_DB] build db: services=%{public}zu chars=%{public}zu descs=%{public}zu total=%{public}zu",
        primaryCount, charCount, descCount, db.size());
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.get_gatt_db_cb != nullptr) {
        callbacks.get_gatt_db_cb(connId, db.data(), static_cast<int>(db.size()));
    }
    return BT_STATUS_SUCCESS;
}

}  // namespace bluetooth
}  // namespace OHOS
