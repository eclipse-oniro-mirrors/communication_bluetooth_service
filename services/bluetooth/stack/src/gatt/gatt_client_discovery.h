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

#ifndef BTSTACK_GATT_CLIENT_DISCOVERY_H
#define BTSTACK_GATT_CLIENT_DISCOVERY_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "att.h"
#include "gatt_client_manager.h"

namespace OHOS {
namespace bluetooth {

class GattClientDiscovery {
public:
    static GattClientDiscovery &GetInstance();

    void ClearDiscoveryState(uint16_t connectHandle);
    void ClearDiscoveryContext(uint16_t connectHandle);
    void OnDiscoverPrimaryResponse(uint16_t connectHandle, AttEventData *data);
    void OnDiscoverByUuidResponse(uint16_t connectHandle, AttEventData *data);
    void OnDiscoverReadByTypeResponse(uint16_t connectHandle, AttEventData *data);
    void OnDiscoverFindInfoResponse(uint16_t connectHandle, AttEventData *data);
    bool HandleDiscoveryError(uint16_t connectHandle, const PendingClientRequest &req, uint8_t errorCode);
    void FinishDiscovery(uint16_t connectHandle, int status);
    void RunNextTask(uint16_t connectHandle);

    bt_status_t SearchService(int connId, const ::bluetooth::Uuid *filterUuid);
    bt_status_t GetGattDb(int connId);

    /* Service Changed support (Core Spec Vol 3, Part G, 7.1; ICS GATT 3/23 and
     * ATT 4/27): the client subscribes to the Service Changed characteristic once the
     * peer database has been discovered, and refreshes the cached database when the
     * peer reports a change instead of using the stale handles. */
    bool IsServiceChangedValueHandle(uint16_t connectHandle, uint16_t handle);
    void InvalidateServiceRange(uint16_t connectHandle, uint16_t startHandle, uint16_t endHandle);
    void OnServiceChangedCccdWriteResult(uint16_t connectHandle, int status);

private:
    GattClientDiscovery() = default;
    GattClientDiscovery(const GattClientDiscovery &) = delete;
    GattClientDiscovery &operator=(const GattClientDiscovery &) = delete;

    /* A single sub-task in the per-conn discovery pipeline. PRIMARY service
     * discovery produces N of them (one FIND_INCLUDED + one DISCOVER_CHAR per
     * primary service; one DISCOVER_DESC per characteristic). RunNextTask()
     * drains the FIFO and issues the corresponding ATT request. */
    enum class DiscoveryTaskType : uint8_t {
        FIND_INCLUDED,     /* ATT_ReadByTypeRequest([start..end], uuid=0x2802) */
        DISCOVER_CHAR,     /* ATT_ReadByTypeRequest([start..end], uuid=0x2803) */
        DISCOVER_DESC,     /* ATT_FindInformationRequest([start..end]) */
    };

    struct DiscoveryTask {
        DiscoveryTaskType type;
        uint16_t startHandle;
        uint16_t endHandle;
    };

    /* Per-connection DB cache used by GetGattDb to assemble a
     * btgatt_db_element_t array from the records the stack reports in response
     * to our ATT discovery requests. We store raw AttReadGoupAttributeData-like
     * tuples because the stack does not produce btgatt_db_element_t directly.
     * UUIDs are kept as full 128-bit ::bluetooth::Uuid: narrowing them to uint16_t
     * here would silently corrupt every vendor (non Bluetooth-Base) UUID.
     * Tuple element order: primaryServices (start, end, uuid);
     * characteristics (attr handle, properties, value handle, uuid);
     * descriptors (attr handle, uuid, perms). */
    struct ConnDiscoveryState {
        std::vector<std::tuple<uint16_t, uint16_t, ::bluetooth::Uuid>> primaryServices;
        std::vector<std::tuple<uint16_t, uint8_t, uint16_t, ::bluetooth::Uuid>> characteristics;
        std::vector<std::tuple<uint16_t, ::bluetooth::Uuid, uint16_t>> descriptors;
    };

    /* Per-connection discovery state machine. Owns the FIFO of remaining
     * sub-tasks and the searching flag (used to gate re-entrant
     * search_service() calls). Cleared on disconnect or completion.
     *
     * currentServiceStart/End track the [start..end] range of the
     * DISCOVER_CHARACTERISTICS request currently in flight (if any). They are
     * set in RunNextTask before sending the request and read in the
     * ATT_READ_BY_TYPE_RESPONSE_ID handler so we only enqueue DISCOVER_DESC
     * tasks for the chars that belong to the just-discovered service -- not
     * for chars of every service already processed. Without this, chars in
     * earlier services would have ATT_FindInformationRequest issued once per
     * subsequent DISCOVER_CHARACTERISTICS response, multiplying work and
     * descriptors. */
    struct ConnDiscoveryContext {
        std::deque<DiscoveryTask> tasks;
        bool searching = false;
        bool skipIncludedServices = false;
        uint16_t currentServiceStart = 0;
        uint16_t currentServiceEnd = 0;
        /* [start..end] of the DISCOVER_DESC (ATT_FindInformationRequest)
         * currently in flight. A Find Information Response carries handle/UUID
         * pairs of a single UUID format only (Core Spec Vol 3 Part F 3.4.3,2)
         * and is capped by the MTU, so the peer stops early whenever the format
         * changes or the packet fills up. These let the response handler resume
         * from lastHandle+1 instead of silently dropping the remainder. */
        uint16_t currentDescStart = 0;
        uint16_t currentDescEnd = 0;
    };

    /* Result of pulling the next discovery sub-task. */
    enum class PopTaskResult : uint8_t {
        NO_CONTEXT,
        EMPTY,
        HAVE_TASK,
    };

    void EnqueueCharDescriptors(uint16_t connectHandle, uint16_t svcStart, uint16_t svcEnd);
    void EnqueuePrimaryServiceTasks(uint16_t connectHandle);
    bool DescriptorRangeForChar(const ConnDiscoveryState &st, uint16_t valueHandle,
                                uint16_t serviceEndHandle, uint16_t &outStart, uint16_t &outEnd);
    ::bluetooth::Uuid UuidFromAttValue(const uint8_t *value, size_t len);
    void HandleReadByGroupTypeResponse(uint16_t connectHandle, AttEventData *data);
    void EmitCharacteristicDeclaration(ConnDiscoveryState &st,
                                       const AttReadByTypeRspDataList &item, size_t valueLen);
    void HandleReadByTypeResponse(uint16_t connectHandle, AttEventData *data, uint16_t filterUuid16);
    uint16_t HandleFindInfoResponse(uint16_t connectHandle, AttEventData *data);
    void ContinueReadByTypePagination(uint16_t connectHandle, AttEventData *data,
                                      const PendingClientRequest &req,
                                      uint16_t lastAttrHandle, uint16_t svcEnd);
    void FinishReadByTypeStage(uint16_t connectHandle, AttEventData *data,
                               const PendingClientRequest &req,
                               uint16_t svcStart, uint16_t svcEnd);
    PopTaskResult PopNextDiscoveryTask(uint16_t connectHandle, DiscoveryTask &task);
    /* search_service helpers: cache probe, re-entrancy guard and state reset. */
    bool IsPrimaryServiceCached(uint16_t connectHandle, const ::bluetooth::Uuid &uuid);
    bool TryBeginSearch(uint16_t connectHandle);
    void ResetSearchState(uint16_t connectHandle);
    /* Issue an ATT Find By Type Value Request (0x06) for primary services
     * matching `uuid` in [startHandle..0xFFFF]; the peer filters on air. */
    void SendFindByTypeValueTask(uint16_t connectHandle, uint16_t startHandle,
                                 const ::bluetooth::Uuid &uuid);
    void RecordServiceRange(uint16_t connectHandle, uint16_t start, uint16_t end);
    void RecordDescRange(uint16_t connectHandle, uint16_t start, uint16_t end);
    void SendReadByTypeTask(uint16_t connectHandle, const DiscoveryTask &task,
                            uint16_t uuid16, GattOp op);
    void SendFindInformationTask(uint16_t connectHandle, const DiscoveryTask &task);
    void DispatchDiscoveryTask(uint16_t connectHandle, const DiscoveryTask &task);

    /* Per-connection state of the Service Changed subscription. */
    struct ServiceChangedState {
        uint16_t valueHandle = GATT_INVALID_HANDLE_VALUE;
        uint16_t cccdHandle = GATT_INVALID_HANDLE_VALUE;
        bool subscribed = false;
        bool cccdWritePending = false;
    };

    /* Locate the Service Changed characteristic and its Client Characteristic
     * Configuration descriptor in the cached peer database of this connection. */
    void FindServiceChangedHandles(uint16_t connectHandle, ServiceChangedState &state);
    /* Enable indications on the Service Changed characteristic (once per connection). */
    void SubscribeServiceChanged(uint16_t connectHandle);
    void ResetServiceChangedState(uint16_t connectHandle);

    /* Implemented in gatt_client_db.cpp (second translation unit of this class). */
    void EmitDbElement(std::vector<btgatt_db_element_t> &db, uint16_t handle, uint16_t valueHandle,
                       const ::bluetooth::Uuid &uuid, uint8_t properties, uint16_t permissions,
                       bt_gatt_db_attribute_type_t type);
    void EmitPrimaryService(std::vector<btgatt_db_element_t> &db, uint16_t start, uint16_t end,
                            const ::bluetooth::Uuid &uuid);
    void EmitServiceChars(std::vector<btgatt_db_element_t> &db, const ConnDiscoveryState &st,
                          uint16_t svcStart, uint16_t svcEnd, size_t &charCount, size_t &descCount);
    void BuildGattDb(const ConnDiscoveryState &st, std::vector<btgatt_db_element_t> &db,
                     size_t &primaryCount, size_t &charCount, size_t &descCount,
                     const ::bluetooth::Uuid *filterUuid = nullptr);

    std::mutex discoveryMutex_;
    std::unordered_map<uint16_t, ConnDiscoveryState> discoveryState_;
    std::mutex discoveryCtxMutex_;
    std::unordered_map<uint16_t, ConnDiscoveryContext> discoveryContexts_;
    std::mutex serviceChangedMutex_;
    std::unordered_map<uint16_t, ServiceChangedState> serviceChangedState_;
};

}  // namespace bluetooth
}  // namespace OHOS

#endif  // BTSTACK_GATT_CLIENT_DISCOVERY_H
