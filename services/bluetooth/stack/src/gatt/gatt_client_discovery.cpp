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

#include "gatt_def.h"
#include "log.h"

#include <algorithm>
#include <utility>

namespace OHOS {
namespace bluetooth {

namespace {
constexpr uint8_t BITS_PER_BYTE = 8;
constexpr size_t PRIMARY_SVC_INDEX_UUID = 2;
}

void GattClientDiscovery::ClearDiscoveryState(uint16_t connectHandle)
{
    {
        std::lock_guard<std::mutex> lock(discoveryMutex_);
        discoveryState_.erase(connectHandle);
    }
    /* Service Changed subscription state is per-connection too: a stale entry
     * would suppress re-subscription after reconnect (CCCD value is not kept). */
    std::lock_guard<std::mutex> scLock(serviceChangedMutex_);
    serviceChangedState_.erase(connectHandle);
}

void GattClientDiscovery::ClearDiscoveryContext(uint16_t connectHandle)
{
    std::lock_guard<std::mutex> lock(discoveryCtxMutex_);
    discoveryContexts_.erase(connectHandle);
}

/* Compute ATT_FindInformationRequest ranges for every characteristic whose
 * decl handle falls inside [svcStart..svcEnd] (the service range we asked
 * about for the current DISCOVER_CHARACTERISTICS round), and push
 * DISCOVER_DESC tasks to the FRONT of the per-conn deque so they are
 * dispatched before the next service's FIND_INCLUDED/DISCOVER_CHAR tasks.
 * Called both from the empty/paginated-last ATT_READ_BY_TYPE_RESPONSE_ID
 * path and from the ATT_ERROR_RESPONSE_ID err=0x0A path -- otherwise the
 * ATT_ERROR path silently drops the descriptor stage for the just-finished
 * service. */
void GattClientDiscovery::EnqueueCharDescriptors(uint16_t connectHandle, uint16_t svcStart, uint16_t svcEnd)
{
    struct PendingDesc {
        uint16_t start;
        uint16_t end;
    };
    std::vector<PendingDesc> pendingDescs;
    if (svcStart != 0 || svcEnd != 0) {
        std::lock_guard<std::mutex> lock(discoveryMutex_);
        auto it = discoveryState_.find(connectHandle);
        if (it == discoveryState_.end()) {
            return;
        }
        const auto &stRef = it->second;
        for (const auto &chr : stRef.characteristics) {
            uint16_t attrH, valueH;
            uint8_t properties;
            std::tie(attrH, properties, valueH, std::ignore) = chr;
            if (attrH < svcStart || attrH > svcEnd) {
                continue;
            }
            uint16_t dStart, dEnd;
            if (DescriptorRangeForChar(stRef, valueH, svcEnd, dStart, dEnd)) {
                pendingDescs.push_back({dStart, dEnd});
            }
        }
    }
    if (pendingDescs.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(discoveryCtxMutex_);
    auto it = discoveryContexts_.find(connectHandle);
    if (it == discoveryContexts_.end()) {
        return;
    }
    auto &ctx = it->second;
    for (auto rit = pendingDescs.rbegin(); rit != pendingDescs.rend(); ++rit) {
        ctx.tasks.push_front({DiscoveryTaskType::DISCOVER_DESC, rit->start, rit->end});
    }
}

/* After primary service discovery is fully done (all ATT_ReadByGroupType
 * responses drained, including via ATT_ERROR 0x0A), enqueue one
 * FIND_INCLUDED + one DISCOVER_CHAR task per primary service so the
 * per-service stage actually runs. Without this helper the
 * ATT_ERROR_RESPONSE_ID err=0x0A path for DISCOVER_PRIMARY would short-
 * circuit to search_complete_cb without ever scheduling the per-service
 * stages, which is what produced "services=8 chars=0 descs=0" before. */
void GattClientDiscovery::EnqueuePrimaryServiceTasks(uint16_t connectHandle)
{
    std::vector<std::tuple<uint16_t, uint16_t>> primaryRanges;
    {
        std::lock_guard<std::mutex> lock(discoveryMutex_);
        auto it = discoveryState_.find(connectHandle);
        if (it != discoveryState_.end()) {
            for (const auto &svc : it->second.primaryServices) {
                uint16_t start, end;
                std::tie(start, end, std::ignore) = svc;
                primaryRanges.emplace_back(start, end);
            }
        }
    }
    if (primaryRanges.empty()) {
        return;
    }
    size_t queuedTasks = 0;
    {
        std::lock_guard<std::mutex> lock(discoveryCtxMutex_);
        auto it = discoveryContexts_.find(connectHandle);
        if (it == discoveryContexts_.end()) {
            return;
        }
        auto &ctx = it->second;
        for (const auto &r : primaryRanges) {
            uint16_t start, end;
            std::tie(start, end) = r;
            if (!ctx.skipIncludedServices) {
                ctx.tasks.push_back({DiscoveryTaskType::FIND_INCLUDED, start, end});
                ++queuedTasks;
            }
            ctx.tasks.push_back({DiscoveryTaskType::DISCOVER_CHAR, start, end});
            ++queuedTasks;
        }
    }
    HILOGD("[DISCOVER_PRIMARY] conn=%{public}04x enqueued %{public}zu primary tasks (helper)",
        connectHandle, queuedTasks);
}

/* Compute the [startHandle..endHandle] range used for ATT_FindInformationRequest
 * when discovering descriptors of a characteristic whose value attribute is
 * at valueHandle. The descriptors sit between the value attribute and the
 * next characteristic's declaration (or the parent service end). Returns
 * false if no descriptors can exist (start > end). */
bool GattClientDiscovery::DescriptorRangeForChar(const ConnDiscoveryState& st,
                                                 uint16_t valueHandle, uint16_t serviceEndHandle,
                                                 uint16_t& outStart, uint16_t& outEnd)
{
    /* Start AFTER the char value attribute (which sits right after the char
     * declaration per Core Spec 5.x, GATT section). The previous
     * implementation used `attrHandle + 1`, which incorrectly included the
     * value attribute itself in the descriptor-discovery range. */
    outStart = static_cast<uint16_t>(valueHandle + 1);
    outEnd = serviceEndHandle;
    /* End BEFORE the next characteristic's declaration attribute. Iterate the
     * discovered characteristics and pick the smallest decl handle that is
     * greater than valueHandle and within [valueHandle+1..serviceEnd]. */
    uint16_t nextDecl = serviceEndHandle;
    for (const auto& chr : st.characteristics) {
        uint16_t h, vh;
        uint8_t properties;
        std::tie(h, properties, vh, std::ignore) = chr;
        if (h > valueHandle && h <= nextDecl) {
            nextDecl = static_cast<uint16_t>(h - 1);
        }
    }
    outEnd = nextDecl;
    return outStart <= outEnd;
}

/* Decode an ATT-encoded attribute UUID. `len` is the number of UUID bytes the
 * response actually carried: 2 for a 16-bit UUID, 16 for a 128-bit one, both
 * little-endian on the wire. Returns Uuid::kEmpty for any other length. */
::bluetooth::Uuid GattClientDiscovery::UuidFromAttValue(const uint8_t *value, size_t len)
{
    if (value == nullptr) {
        return ::bluetooth::Uuid::kEmpty;
    }
    if (len == ATT_UUID16_LEN) {
        return ::bluetooth::Uuid::From16Bit(static_cast<uint16_t>(value[0]) |
                                          (static_cast<uint16_t>(value[1]) << BITS_PER_BYTE));
    }
    if (len == ATT_UUID128_LEN) {
        return ::bluetooth::Uuid::From128BitLE(value);
    }
    HILOGW("unsupported att uuid length %{public}zu", len);
    return ::bluetooth::Uuid::kEmpty;
}

/* Handle an incoming Read By Group Type response and store the primary
 * service records into the per-conn discovery cache. */
void GattClientDiscovery::HandleReadByGroupTypeResponse(uint16_t connectHandle, AttEventData *data)
{
    AttReadGroupRes &rsp = data->attReadByGroupTypeResponse.readGroupResponse;
    /* rsp.length covers attHandle(2) + groupEndHandle(2) + UUID, so the service
     * UUID occupies (length - 4) bytes -- 2 or 16. Reading only the first two
     * bytes turns a 128-bit UUID into the little-endian tail of its last field
     * (e.g. 0000aaa0-...-aabbccddeeff would read as 0xEEFF). The length is
     * peer-controlled, so validate it before deriving the UUID size. */
    if (rsp.num == 0 || rsp.attributeData == nullptr ||
        rsp.length <= ATT_GROUP_ENTRY_HEADER_LEN) {
        return;
    }
    const size_t uuidLen = static_cast<size_t>(rsp.length) - ATT_GROUP_ENTRY_HEADER_LEN;
    if (uuidLen != ATT_UUID16_LEN && uuidLen != ATT_UUID128_LEN) {
        HILOGW("read by group: unsupported uuid length %{public}zu", uuidLen);
        return;
    }

    std::lock_guard<std::mutex> lock(discoveryMutex_);
    ConnDiscoveryState &st = discoveryState_[connectHandle];
    for (uint16_t i = 0; i < rsp.num; ++i) {
        const AttReadGoupAttributeData &attr = rsp.attributeData[i];
        if (attr.attributeValue == nullptr) {
            continue;
        }
        uint16_t start = attr.attHandle;
        uint16_t end = attr.groupEndHandle;
        ::bluetooth::Uuid uuid = UuidFromAttValue(attr.attributeValue, uuidLen);
        st.primaryServices.emplace_back(start, end, uuid);
        HILOGD("service [%{public}04x..%{public}04x] uuid=%{public}s", start, end, uuid.ToString().c_str());
    }
}

/* Handle an incoming Read By Type response. The discriminator is the UUID
 * type filter we used to issue the request: 0x2803 = characteristic
 * declaration, 0x2802 = included service, anything else = characteristic
 * value by uuid. */
/* Decode and store one Characteristic Declaration value. `valueLen` is the
 * declaration value length, already validated to hold a 2- or 16-byte UUID. */
void GattClientDiscovery::EmitCharacteristicDeclaration(ConnDiscoveryState &st,
                                                        const AttReadByTypeRspDataList &item,
                                                        size_t valueLen)
{
    if (item.attributeValue == nullptr) {
        return;
    }
    uint8_t properties = item.attributeValue[0];
    uint16_t valueHandle = static_cast<uint16_t>(item.attributeValue[1]) |
                           (static_cast<uint16_t>(item.attributeValue[2]) << BITS_PER_BYTE);
    ::bluetooth::Uuid uuid = UuidFromAttValue(item.attributeValue + ATT_CHAR_DECL_HEADER_LEN,
                                              valueLen - ATT_CHAR_DECL_HEADER_LEN);
    st.characteristics.emplace_back(item.attHandle.attHandle, properties, valueHandle, uuid);
    HILOGD("char decl [%{public}04x] props=%{public}02x valueHandle=%{public}04x uuid=%{public}s",
           item.attHandle.attHandle, properties, valueHandle, uuid.ToString().c_str());
}

void GattClientDiscovery::HandleReadByTypeResponse(uint16_t connectHandle, AttEventData *data,
                                                   uint16_t filterUuid16)
{
    AttReadByTypeRsp &rsp = data->attReadByTypeResponse.readHandleListNum;
    if (rsp.valueNum == 0 || rsp.valueList == nullptr ||
        rsp.len <= ATT_TYPE_ENTRY_HEADER_LEN) {
        return;
    }
    /* Characteristic Declaration: properties(1) + value handle(2) + uuid(2 or 16).
     * rsp.len also counts the attHandle(2) that precedes the value, so the
     * declaration value is (len - 2) bytes and the UUID is what remains after
     * the 3-byte properties/value-handle header. Validate the peer-controlled
     * length before decoding so a malformed response cannot cause OOB reads. */
    const size_t valueLen = static_cast<size_t>(rsp.len) - ATT_TYPE_ENTRY_HEADER_LEN;
    if (filterUuid16 == GATT_UUID_CHAR_DECLARE) {
        const size_t uuidLen = (valueLen > ATT_CHAR_DECL_HEADER_LEN)
                                   ? valueLen - ATT_CHAR_DECL_HEADER_LEN
                                   : 0;
        if (uuidLen != ATT_UUID16_LEN && uuidLen != ATT_UUID128_LEN) {
            HILOGW("read by type: unsupported char uuid length %{public}zu", uuidLen);
            return;
        }
    }

    std::lock_guard<std::mutex> lock(discoveryMutex_);
    ConnDiscoveryState &st = discoveryState_[connectHandle];
    for (uint16_t i = 0; i < rsp.valueNum; ++i) {
        const AttReadByTypeRspDataList &item = rsp.valueList[i];
        if (filterUuid16 == GATT_UUID_CHAR_DECLARE) {
            EmitCharacteristicDeclaration(st, item, valueLen);
        } else if (filterUuid16 == GATT_UUID_INCLUDE_SERVICE) {
            /* Included Service: include handle(2) + end group handle(2) + uuid(2 or 16). */
            if (rsp.len < ATT_GROUP_ENTRY_HEADER_LEN || item.attributeValue == nullptr) {
                continue;
            }
            HILOGD("included service skipped (not exposed)");
        } else {
            HILOGD("read by type: skipped (filter=%{public}04x)", filterUuid16);
        }
    }
}

/* Handle an incoming Find Information response: handle/UUID pairs from
 * characteristic descriptors. Returns the highest attribute handle the
 * response reported (0 if it carried none) so the caller can resume a
 * partially-answered descriptor scan. */
uint16_t GattClientDiscovery::HandleFindInfoResponse(uint16_t connectHandle, AttEventData *data)
{
    AttFindInformationRsp &rsp = data->attFindInformationResponse.findInforRsponse;
    if (rsp.pairNum == 0 || rsp.handleUuidPairs == nullptr) {
        return 0;
    }

    uint16_t lastHandle = 0;
    std::lock_guard<std::mutex> lock(discoveryMutex_);
    ConnDiscoveryState &st = discoveryState_[connectHandle];
    for (uint16_t i = 0; i < rsp.pairNum; ++i) {
        const AttHandleUuid &p = rsp.handleUuidPairs[i];
        uint16_t handle = p.attHandle;
        if (handle > lastHandle) {
            lastHandle = handle;
        }
        ::bluetooth::Uuid uuid = ::bluetooth::Uuid::kEmpty;
        if (p.uuid.type == BT_UUID_16) {
            uuid = ::bluetooth::Uuid::From16Bit(p.uuid.uuid16);
        } else if (p.uuid.type == BT_UUID_128) {
            /* uuid128 holds the bytes exactly as received, i.e. little-endian. */
            uuid = ::bluetooth::Uuid::From128BitLE(p.uuid.uuid128);
        } else {
            HILOGW("descriptor [%{public}04x] unsupported uuid type=%{public}u", handle, p.uuid.type);
            continue;
        }
        st.descriptors.emplace_back(handle, uuid, 0);
        HILOGD("descriptor [%{public}04x] uuid=%{public}s", handle, uuid.ToString().c_str());
    }
    return lastHandle;
}

/* Finish an in-flight discovery: drop its state, subscribe to Service Changed
 * on success and report completion. */
void GattClientDiscovery::FinishDiscovery(uint16_t connectHandle, int status)
{
    ClearDiscoveryContext(connectHandle);
    /* Only discovery-class pendings belong to this pipeline; framework
     * read/write/mtu requests in flight keep their pendings and complete
     * through their own response paths. */
    GattClientManager::GetInstance().DropPendingForOps(connectHandle,
        {GattOp::DISCOVER_PRIMARY, GattOp::DISCOVER_BY_UUID, GattOp::FIND_INCLUDED,
         GattOp::DISCOVER_CHARACTERISTICS, GattOp::DISCOVER_DESCRIPTORS});
    if (status == 0) {
        /* The peer database is complete: subscribe to Service Changed so a later change
         * on the peer side is reported to us (GATT 3/23, ATT 4/27). */
        SubscribeServiceChanged(connectHandle);
    } else {
        ResetServiceChangedState(connectHandle);
    }
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.search_complete_cb != nullptr) {
        callbacks.search_complete_cb(connectHandle, status);
    }
}

void GattClientDiscovery::OnDiscoverPrimaryResponse(uint16_t connectHandle, AttEventData *data)
{
    HandleReadByGroupTypeResponse(connectHandle, data);
    /* Pop the pending PRIMARY request. If the last stored primary's end handle
     * is below 0xFFFF the response may have been truncated by the L2CAP MTU;
     * issue a follow-up request with the next range instead of advancing the
     * pipeline. The pending queue holds one DISCOVER_PRIMARY entry per
     * outstanding request. */
    PendingClientRequest req = {};
    if (GattClientManager::GetInstance().PopPendingForOp(
        GattOp::DISCOVER_PRIMARY, GATT_INVALID_HANDLE_VALUE, connectHandle, req)) {
        uint16_t lastEnd = 0;
        {
            std::lock_guard<std::mutex> lock(discoveryMutex_);
            auto it = discoveryState_.find(connectHandle);
            if (it != discoveryState_.end() && !it->second.primaryServices.empty()) {
                lastEnd = std::get<1>(it->second.primaryServices.back());
            }
        }
        if (lastEnd != 0 && lastEnd < GATT_MAX_HANDLE) {
            /* More to discover. Issue another request. */
            AttHandleRange range = {static_cast<uint16_t>(lastEnd + 1), GATT_MAX_HANDLE};
            BtUuid uuid = {};
            uuid.type = BT_UUID_16;
            uuid.uuid16 = GATT_UUID_PRI_SERVICE;
            HILOGD("[DISCOVER_PRIMARY] conn=%{public}04x lastEnd=%{public}04x, continue [%{public}04x..%{public}04x]",
                connectHandle, lastEnd, range.startHandle, range.endHandle);
            ATT_ReadByGroupTypeRequest(connectHandle, range.startHandle, range.endHandle, &uuid);
            PendingClientRequest follow = {};
            follow.op = GattOp::DISCOVER_PRIMARY;
            follow.clientIf = GattClientManager::GetInstance().ClientIfForHandle(connectHandle);
            follow.connectHandle = connectHandle;
            follow.handle = GATT_INVALID_HANDLE_VALUE;
            GattClientManager::GetInstance().PushPending(std::move(follow));
            return;
        }
        /* No more primaries. For each primary service: enqueue FIND_INCLUDED
         * then DISCOVER_CHAR (matches the OHOS
         * ClientApplication::Discover::DiscoverNext ordering). */
        EnqueuePrimaryServiceTasks(connectHandle);
    }
    RunNextTask(connectHandle);
}

/* Handle a Find By Type Value response (0x06): the peer already filtered the
 * primary services by declaration UUID (Vol 3 Part F §3.4.3,3), so every
 * returned range carries the request filter. Paginate past the last reported
 * group end handle, then schedule the per-service stages of the matches. */
void GattClientDiscovery::OnDiscoverByUuidResponse(uint16_t connectHandle, AttEventData *data)
{
    PendingClientRequest req = {};
    if (!GattClientManager::GetInstance().PopPendingForOp(
        GattOp::DISCOVER_BY_UUID, GATT_INVALID_HANDLE_VALUE, connectHandle, req)) {
        HILOGW("[DISCOVER_BY_UUID] conn=%{public}04x no matching pending request", connectHandle);
        return;
    }
    ::bluetooth::Uuid filter = ::bluetooth::Uuid::kEmpty;
    if (req.uuid.type == BT_UUID_16) {
        filter = ::bluetooth::Uuid::From16Bit(req.uuid.uuid16);
    } else if (req.uuid.type == BT_UUID_128) {
        filter = ::bluetooth::Uuid::From128BitLE(req.uuid.uuid128);
    }
    AttFindByTypeValueRsp &rsp = data->attFindByTypeValueResponse.findByTypeValueResponse;
    uint16_t lastEnd = 0;
    if (rsp.listNum != 0 && rsp.handleInfoList != nullptr) {
        std::lock_guard<std::mutex> lock(discoveryMutex_);
        ConnDiscoveryState &st = discoveryState_[connectHandle];
        for (uint16_t i = 0; i < rsp.listNum; ++i) {
            const AttHandleInfo &info = rsp.handleInfoList[i];
            st.primaryServices.emplace_back(info.attHandle, info.groupEndHandle, filter);
            HILOGD("[DISCOVER_BY_UUID] service [%{public}04x..%{public}04x] uuid=%{public}s",
                info.attHandle, info.groupEndHandle, filter.ToString().c_str());
            if (info.groupEndHandle > lastEnd) {
                lastEnd = info.groupEndHandle;
            }
        }
    }
    if (lastEnd != 0 && lastEnd < GATT_MAX_HANDLE) {
        /* The response was MTU-truncated; the follow-up range either returns
         * more matches or ends with the 0x0A error path below. */
        SendFindByTypeValueTask(connectHandle, static_cast<uint16_t>(lastEnd + 1), filter);
        return;
    }
    EnqueuePrimaryServiceTasks(connectHandle);
    RunNextTask(connectHandle);
}

/* Re-issue a Read By Type request for the truncated remainder of a service
 * range. Records the parse of the current response first. */
void GattClientDiscovery::ContinueReadByTypePagination(uint16_t connectHandle, AttEventData *data,
                                                       const PendingClientRequest &req,
                                                       uint16_t lastAttrHandle, uint16_t svcEnd)
{
    uint16_t nextStart = static_cast<uint16_t>(lastAttrHandle + 1);
    BtUuid uuid = {};
    uuid.type = BT_UUID_16;
    uuid.uuid16 = (req.op == GattOp::FIND_INCLUDED)
                      ? GATT_UUID_INCLUDE_SERVICE
                      : GATT_UUID_CHAR_DECLARE;
    HILOGD("[PAGINATION] conn=%{public}04x op=%{public}s last=%{public}04x, continue [%{public}04x..%{public}04x]",
        connectHandle, req.op == GattOp::FIND_INCLUDED ? "INCLUDE" : "CHAR",
        lastAttrHandle, nextStart, svcEnd);
    if (req.op == GattOp::FIND_INCLUDED) {
        HandleReadByTypeResponse(connectHandle, data, GATT_UUID_INCLUDE_SERVICE);
    } else {
        HandleReadByTypeResponse(connectHandle, data, GATT_UUID_CHAR_DECLARE);
    }
    ATT_ReadByTypeRequest(connectHandle, nextStart, svcEnd, &uuid);
    PendingClientRequest follow = {};
    follow.op = req.op;
    follow.clientIf = req.clientIf;
    follow.connectHandle = connectHandle;
    follow.handle = GATT_INVALID_HANDLE_VALUE;
    GattClientManager::GetInstance().PushPending(std::move(follow));
}

/* Finish one Read By Type discovery stage: record the response and schedule
 * the next sub-task (included-service scans are parsed then discarded). */
void GattClientDiscovery::FinishReadByTypeStage(uint16_t connectHandle, AttEventData *data,
                                                const PendingClientRequest &req,
                                                uint16_t svcStart, uint16_t svcEnd)
{
    if (req.op == GattOp::FIND_INCLUDED) {
        /* INCLUDED_SERVICE entries are not exposed in the DB, so parse and
         * discard. */
        HandleReadByTypeResponse(connectHandle, data, GATT_UUID_INCLUDE_SERVICE);
        RunNextTask(connectHandle);
    } else {
        /* Store chars, then enqueue a DISCOVER_DESC task per char belonging to
         * the service whose range was recorded when the request was sent. We
         * MUST NOT iterate all services here -- doing so would issue duplicate
         * ATT_FindInformationRequest calls for earlier services' chars. */
        HandleReadByTypeResponse(connectHandle, data, GATT_UUID_CHAR_DECLARE);
        EnqueueCharDescriptors(connectHandle, svcStart, svcEnd);
        RunNextTask(connectHandle);
    }
}

void GattClientDiscovery::OnDiscoverReadByTypeResponse(uint16_t connectHandle, AttEventData *data)
{
    /* Pop the first pending Read-By-Type request. The ops issued with this
     * opcode are FIND_INCLUDED, DISCOVER_CHARACTERISTICS and the framework's
     * READ_CHARACTERISTIC_BY_UUID, dispatched below by the popped op. */
    PendingClientRequest req = {};
    if (!GattClientManager::GetInstance().PopFirstPending(connectHandle, req)) {
        HILOGW("ATT_READ_BY_TYPE_RESPONSE_ID conn=%{public}04x no pending, drop", connectHandle);
        return;
    }
    /* Read Using Characteristic UUID shares the Read By Type opcode: report the
     * first matching handle + value so the framework read completes (Part G, 4.8.2). */
    if (req.op == GattOp::READ_CHARACTERISTIC_BY_UUID) {
        AttReadByTypeRsp &rspUuid = data->attReadByTypeResponse.readHandleListNum;
        if (rspUuid.valueNum == 0 || rspUuid.valueList == nullptr ||
            rspUuid.len <= ATT_TYPE_ENTRY_HEADER_LEN) {
            GattClientManager::GetInstance().FireReadCharacteristic(
                connectHandle, ATT_INVALID_PDU, GATT_INVALID_HANDLE_VALUE, nullptr, 0);
            return;
        }
        uint16_t valueLen = static_cast<uint16_t>(rspUuid.len - ATT_TYPE_ENTRY_HEADER_LEN);
        GattClientManager::GetInstance().FireReadCharacteristic(connectHandle, 0,
            rspUuid.valueList[0].attHandle.attHandle, rspUuid.valueList[0].attributeValue, valueLen);
        return;
    }
    if (req.op != GattOp::FIND_INCLUDED && req.op != GattOp::DISCOVER_CHARACTERISTICS) {
        HILOGW("ATT_READ_BY_TYPE_RESPONSE_ID conn=%{public}04x unexpected op=%{public}u (drop)",
            connectHandle, static_cast<uint8_t>(req.op));
        /* Not ours -- leave it popped, advance the pipeline. */
        RunNextTask(connectHandle);
        return;
    }
    /* Pagination: pull the last handle from the response payload so we can
     * issue a continuation request when the L2CAP MTU truncated the response.
     * The service range we asked about is tracked in ConnDiscoveryContext. */
    AttReadByTypeRsp &rspRaw = data->attReadByTypeResponse.readHandleListNum;
    uint16_t lastAttrHandle = 0;
    bool anyEntries = (rspRaw.valueNum > 0 && rspRaw.valueList != nullptr);
    if (anyEntries) {
        lastAttrHandle = rspRaw.valueList[rspRaw.valueNum - 1].attHandle.attHandle;
    }
    uint16_t svcStart = 0;
    uint16_t svcEnd = 0;
    {
        std::lock_guard<std::mutex> lock(discoveryCtxMutex_);
        auto it = discoveryContexts_.find(connectHandle);
        if (it != discoveryContexts_.end()) {
            svcStart = it->second.currentServiceStart;
            svcEnd = it->second.currentServiceEnd;
        }
    }
    /* If we have entries and the last handle is below the service end, the
     * response was probably truncated; send a continuation. */
    if (anyEntries && lastAttrHandle < svcEnd) {
        ContinueReadByTypePagination(connectHandle, data, req, lastAttrHandle, svcEnd);
        return;
    }
    FinishReadByTypeStage(connectHandle, data, req, svcStart, svcEnd);
}

void GattClientDiscovery::OnDiscoverFindInfoResponse(uint16_t connectHandle, AttEventData *data)
{
    uint16_t lastHandle = HandleFindInfoResponse(connectHandle, data);
    PendingClientRequest req = {};
    bool hadPending = GattClientManager::GetInstance().PopPendingForOp(
        GattOp::DISCOVER_DESCRIPTORS, GATT_INVALID_HANDLE_VALUE, connectHandle, req);
    /* A Find Information Response carries pairs of a single UUID format only
     * and is capped by the MTU, so the peer answers just the first chunk of the
     * requested range whenever the format changes. Resume from lastHandle+1
     * while the range still has room; the peer terminates the loop with
     * ATT_ERROR 0x0A once nothing is left. */
    uint16_t descStart = 0;
    uint16_t descEnd = 0;
    {
        std::lock_guard<std::mutex> lock(discoveryCtxMutex_);
        auto it = discoveryContexts_.find(connectHandle);
        if (it != discoveryContexts_.end()) {
            descStart = it->second.currentDescStart;
            descEnd = it->second.currentDescEnd;
        }
    }
    if (hadPending && lastHandle != 0 && lastHandle >= descStart && lastHandle < descEnd) {
        uint16_t nextStart = static_cast<uint16_t>(lastHandle + 1);
        HILOGD("[DISCOVER_DESC] conn=%{public}04x partial up to %{public}04x, continue [%{public}04x..%{public}04x]",
            connectHandle, lastHandle, nextStart, descEnd);
        {
            std::lock_guard<std::mutex> lock(discoveryCtxMutex_);
            auto it = discoveryContexts_.find(connectHandle);
            if (it != discoveryContexts_.end()) {
                /* Advance the low bound so each round strictly progresses. */
                it->second.currentDescStart = nextStart;
            }
        }
        ATT_FindInformationRequest(connectHandle, nextStart, descEnd);
        PendingClientRequest follow = {};
        follow.op = GattOp::DISCOVER_DESCRIPTORS;
        follow.clientIf = GattClientManager::GetInstance().ClientIfForHandle(connectHandle);
        follow.connectHandle = connectHandle;
        follow.handle = GATT_INVALID_HANDLE_VALUE;
        GattClientManager::GetInstance().PushPending(std::move(follow));
        return;
    }
    RunNextTask(connectHandle);
}

/* Handle a discovery-op error response. err=0x0A (Attribute Not Found) is the
 * documented "no match" reply and ends a stage normally; any other code aborts
 * the whole pipeline. Returns true when `req` was a discovery op. */
bool GattClientDiscovery::HandleDiscoveryError(uint16_t connectHandle, const PendingClientRequest &req,
                                               uint8_t errorCode)
{
    if (req.op != GattOp::DISCOVER_PRIMARY &&
        req.op != GattOp::FIND_INCLUDED &&
        req.op != GattOp::DISCOVER_CHARACTERISTICS &&
        req.op != GattOp::DISCOVER_DESCRIPTORS &&
        req.op != GattOp::DISCOVER_BY_UUID) {
        return false;
    }
    if (errorCode != ATT_ATTRIBUTE_NOT_FOUND) {
        FinishDiscovery(connectHandle, errorCode);
        return true;
    }
    if (req.op == GattOp::DISCOVER_BY_UUID) {
        /* 0x0A ends the UUID scan: run the per-service stages of the matches
         * collected so far (possibly none). */
        EnqueuePrimaryServiceTasks(connectHandle);
        RunNextTask(connectHandle);
    } else if (req.op == GattOp::DISCOVER_PRIMARY) {
        /* Every earlier ATT_READ_BY_GROUP_TYPE_RESPONSE took the "still more"
         * branch and never enqueued the per-service tasks, so do it now. */
        EnqueuePrimaryServiceTasks(connectHandle);
        RunNextTask(connectHandle);
    } else if (req.op == GattOp::DISCOVER_CHARACTERISTICS) {
        /* Enqueue descriptor tasks for the chars already collected. */
        uint16_t svcStart = 0;
        uint16_t svcEnd = 0;
        {
            std::lock_guard<std::mutex> lock(discoveryCtxMutex_);
            auto it = discoveryContexts_.find(connectHandle);
            if (it != discoveryContexts_.end()) {
                svcStart = it->second.currentServiceStart;
                svcEnd = it->second.currentServiceEnd;
            }
        }
        EnqueueCharDescriptors(connectHandle, svcStart, svcEnd);
        RunNextTask(connectHandle);
    } else {
        RunNextTask(connectHandle);
    }
    return true;
}

/* Pop the next sub-task for a connection. On EMPTY the per-conn context is
 * erased and `searching` cleared. */
GattClientDiscovery::PopTaskResult GattClientDiscovery::PopNextDiscoveryTask(uint16_t connectHandle,
                                                                             DiscoveryTask &task)
{
    std::lock_guard<std::mutex> lock(discoveryCtxMutex_);
    auto it = discoveryContexts_.find(connectHandle);
    if (it == discoveryContexts_.end()) {
        return PopTaskResult::NO_CONTEXT;
    }
    if (it->second.tasks.empty()) {
        it->second.searching = false;
        discoveryContexts_.erase(it);
        return PopTaskResult::EMPTY;
    }
    task = it->second.tasks.front();
    it->second.tasks.pop_front();
    return PopTaskResult::HAVE_TASK;
}

/* Remember the service range of the in-flight Read By Type request so the
 * response handler only enqueues descriptor tasks for that service. */
void GattClientDiscovery::RecordServiceRange(uint16_t connectHandle, uint16_t start, uint16_t end)
{
    std::lock_guard<std::mutex> lock(discoveryCtxMutex_);
    auto it = discoveryContexts_.find(connectHandle);
    if (it != discoveryContexts_.end()) {
        it->second.currentServiceStart = start;
        it->second.currentServiceEnd = end;
    }
}

/* Remember the range of the in-flight Find Information request so the response
 * handler can resume a partially-answered descriptor scan. */
void GattClientDiscovery::RecordDescRange(uint16_t connectHandle, uint16_t start, uint16_t end)
{
    std::lock_guard<std::mutex> lock(discoveryCtxMutex_);
    auto it = discoveryContexts_.find(connectHandle);
    if (it != discoveryContexts_.end()) {
        it->second.currentDescStart = start;
        it->second.currentDescEnd = end;
    }
}

/* Issue a Read By Type discovery request (FIND_INCLUDED or DISCOVER_CHAR). */
void GattClientDiscovery::SendReadByTypeTask(uint16_t connectHandle, const DiscoveryTask &task,
                                             uint16_t uuid16, GattOp op)
{
    RecordServiceRange(connectHandle, task.startHandle, task.endHandle);
    BtUuid uuid = {};
    uuid.type = BT_UUID_16;
    uuid.uuid16 = uuid16;
    HILOGD("[DISCOVER_TASK] conn=%{public}04x uuid=%{public}04x [%{public}04x..%{public}04x]",
        connectHandle, uuid16, task.startHandle, task.endHandle);
    PendingClientRequest req = {};
    req.op = op;
    req.clientIf = GattClientManager::GetInstance().ClientIfForHandle(connectHandle);
    req.connectHandle = connectHandle;
    req.handle = GATT_INVALID_HANDLE_VALUE;
    GattClientManager::GetInstance().PushPending(std::move(req));
    ATT_ReadByTypeRequest(connectHandle, task.startHandle, task.endHandle, &uuid);
}

/* Issue a Find Information request for a characteristic's descriptor range. */
void GattClientDiscovery::SendFindInformationTask(uint16_t connectHandle, const DiscoveryTask &task)
{
    HILOGD("[DISCOVER_TASK] DISCOVER_DESC conn=%{public}04x [%{public}04x..%{public}04x]",
        connectHandle, task.startHandle, task.endHandle);
    RecordDescRange(connectHandle, task.startHandle, task.endHandle);
    ATT_FindInformationRequest(connectHandle, task.startHandle, task.endHandle);
    PendingClientRequest req = {};
    req.op = GattOp::DISCOVER_DESCRIPTORS;
    req.clientIf = GattClientManager::GetInstance().ClientIfForHandle(connectHandle);
    req.connectHandle = connectHandle;
    req.handle = GATT_INVALID_HANDLE_VALUE;
    GattClientManager::GetInstance().PushPending(std::move(req));
}

void GattClientDiscovery::DispatchDiscoveryTask(uint16_t connectHandle, const DiscoveryTask &task)
{
    switch (task.type) {
        case DiscoveryTaskType::FIND_INCLUDED:
            SendReadByTypeTask(connectHandle, task, GATT_UUID_INCLUDE_SERVICE,
                               GattOp::FIND_INCLUDED);
            break;
        case DiscoveryTaskType::DISCOVER_CHAR:
            SendReadByTypeTask(connectHandle, task, GATT_UUID_CHAR_DECLARE,
                               GattOp::DISCOVER_CHARACTERISTICS);
            break;
        case DiscoveryTaskType::DISCOVER_DESC:
            SendFindInformationTask(connectHandle, task);
            break;
        default:
            HILOGW("[DISCOVER_TASK] conn=%{public}04x unknown task type, abort", connectHandle);
            ClearDiscoveryContext(connectHandle);
            {
                const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
                if (callbacks.search_complete_cb != nullptr) {
                    callbacks.search_complete_cb(connectHandle, BT_STATUS_FAIL);
                }
            }
            break;
    }
}

/* Pop the next sub-task off the FIFO and dispatch the corresponding ATT
 * request. Called after each ATT discovery response completes (or when an
 * error aborts the pipeline). If the FIFO is empty, fire search_complete_cb
 * and clear the per-conn state. */
void GattClientDiscovery::RunNextTask(uint16_t connectHandle)
{
    DiscoveryTask task = {};
    PopTaskResult result = PopNextDiscoveryTask(connectHandle, task);
    if (result == PopTaskResult::NO_CONTEXT) {
        HILOGD("[DISCOVER_TASK] conn=%{public}04x context gone, stop", connectHandle);
        return;
    }
    if (result == PopTaskResult::EMPTY) {
        HILOGI("[DISCOVER_TASK] conn=%{public}04x queue drained -> search_complete_cb(0)", connectHandle);
        /* Route the success exit through FinishDiscovery so the Service
         * Changed subscription is armed on every normal completion. */
        FinishDiscovery(connectHandle, 0);
        return;
    }
    DispatchDiscoveryTask(connectHandle, task);
}

/* search_service(filter_uuid) cache probe: true when the peer database is
 * already discovered and holds the requested primary service. */
bool GattClientDiscovery::IsPrimaryServiceCached(uint16_t ch, const ::bluetooth::Uuid &uuid)
{
    std::lock_guard<std::mutex> lock(discoveryMutex_);
    auto it = discoveryState_.find(ch);
    if (it == discoveryState_.end()) {
        return false;
    }
    for (const auto &svc : it->second.primaryServices) {
        if (std::get<PRIMARY_SVC_INDEX_UUID>(svc) == uuid) {
            return true;
        }
    }
    return false;
}

/* Re-entrancy guard and per-conn state reset under a single lock: a
 * check-then-set split across two acquisitions would let two concurrent
 * callers both pass the guard. */
bool GattClientDiscovery::TryBeginSearch(uint16_t ch)
{
    std::lock_guard<std::mutex> lock(discoveryCtxMutex_);
    auto it = discoveryContexts_.find(ch);
    if (it != discoveryContexts_.end() && it->second.searching) {
        HILOGW("[DISCOVER_PRIMARY] conn=%{public}04x already searching, return BUSY", ch);
        return false;
    }
    discoveryContexts_[ch].tasks.clear();
    discoveryContexts_[ch].searching = true;
    return true;
}

void GattClientDiscovery::ResetSearchState(uint16_t ch)
{
    std::lock_guard<std::mutex> lock(discoveryMutex_);
    discoveryState_.erase(ch);
}

/* Issue an ATT Find By Type Value Request (0x06) for primary services whose
 * declaration UUID equals `uuid` in [startHandle..0xFFFF] (Vol 3 Part F
 * §3.4.3,3): the peer filters on air, so the local cache only ever holds
 * matching services. The filter UUID rides the pending request for the
 * MTU-truncation re-issue. */
void GattClientDiscovery::SendFindByTypeValueTask(uint16_t connectHandle, uint16_t startHandle,
                                                  const ::bluetooth::Uuid &uuid)
{
    BtUuid btUuid = {};
    std::vector<uint8_t> valueBytes;
    if (uuid.Is16Bit()) {
        btUuid.type = BT_UUID_16;
        btUuid.uuid16 = uuid.As16Bit();
        valueBytes.push_back(static_cast<uint8_t>(btUuid.uuid16 & 0xFF));
        valueBytes.push_back(static_cast<uint8_t>((btUuid.uuid16 >> BITS_PER_BYTE) & 0xFF));
    } else {
        btUuid.type = BT_UUID_128;
        const auto le = uuid.To128BitLE();
        for (size_t i = 0; i < ::bluetooth::Uuid::kNumBytes128; ++i) {
            btUuid.uuid128[i] = le[i];
        }
        valueBytes.assign(le.begin(), le.end());
    }
    Buffer *buf = GattClientManager::GetInstance().BuildBuffer(valueBytes);
    if (buf == nullptr) {
        HILOGE("[DISCOVER_BY_UUID] conn=%{public}04x NOMEM value buffer", connectHandle);
        FinishDiscovery(connectHandle, BT_STATUS_NOMEM);
        return;
    }
    AttFindByTypeValueReq attReq = {};
    attReq.handleRange = {startHandle, GATT_MAX_HANDLE};
    attReq.attType = GATT_UUID_PRI_SERVICE;
    PendingClientRequest pend = {};
    pend.op = GattOp::DISCOVER_BY_UUID;
    pend.clientIf = GattClientManager::GetInstance().ClientIfForHandle(connectHandle);
    pend.connectHandle = connectHandle;
    pend.handle = GATT_INVALID_HANDLE_VALUE;
    pend.uuid = btUuid;
    GattClientManager::GetInstance().PushPending(std::move(pend));
    HILOGI("[DISCOVER_BY_UUID] conn=%{public}04x [%{public}04x..%{public}04x] uuid=%{public}s",
        connectHandle, startHandle, GATT_MAX_HANDLE, uuid.ToString().c_str());
    ATT_FindByTypeValueRequest(connectHandle, &attReq, buf);
    BufferFree(buf);
}

bt_status_t GattClientDiscovery::SearchService(int connId, const ::bluetooth::Uuid *filterUuid)
{
    HILOGI("[DISCOVER_PRIMARY] enter connId=%{public}d filterUuid=%{public}s",
        connId, (filterUuid != nullptr) ? filterUuid->ToString().c_str() : "(null)");
    uint16_t ch = static_cast<uint16_t>(connId);

    /* search_service(filter_uuid) is a local cache query: if the peer
     * database has already been discovered, answer from the cache instead of
     * erasing it and issuing another full discovery. */
    if (filterUuid != nullptr && IsPrimaryServiceCached(ch, *filterUuid)) {
        const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
        if (callbacks.search_complete_cb != nullptr) {
            callbacks.search_complete_cb(connId, 0);
        }
        return BT_STATUS_SUCCESS;
    }

    if (!TryBeginSearch(ch)) {
        return BT_STATUS_BUSY;
    }
    ResetSearchState(ch);
    {
        std::lock_guard<std::mutex> lock(discoveryCtxMutex_);
        auto it = discoveryContexts_.find(ch);
        if (it != discoveryContexts_.end()) {
            /* Skip included-service tasks when filtered. */
            it->second.skipIncludedServices = (filterUuid != nullptr);
        }
    }

    if (filterUuid != nullptr) {
        /* Filtered search goes on air: the peer returns only primary services
         * whose declaration UUID matches (Vol 3 Part F §3.4.3,3). */
        SendFindByTypeValueTask(ch, GATT_MIN_HANDLE, *filterUuid);
        return BT_STATUS_SUCCESS;
    }

    AttHandleRange range = {GATT_MIN_HANDLE, GATT_MAX_HANDLE};
    BtUuid uuid = {};
    uuid.type = BT_UUID_16;
    uuid.uuid16 = GATT_UUID_PRI_SERVICE;

    HILOGI("[DISCOVER_PRIMARY] ATT_ReadByGroupTypeRequest [%{public}04x..%{public}04x] uuid=%{public}04x",
        range.startHandle, range.endHandle, uuid.uuid16);
    PendingClientRequest req = {};
    req.op = GattOp::DISCOVER_PRIMARY;
    req.clientIf = GattClientManager::GetInstance().ClientIfForHandle(ch);
    req.connectHandle = ch;
    req.handle = GATT_INVALID_HANDLE_VALUE;
    GattClientManager::GetInstance().PushPending(std::move(req));
    ATT_ReadByGroupTypeRequest(ch, range.startHandle, range.endHandle, &uuid);
    return BT_STATUS_SUCCESS;
}

/* Service Changed (Core Spec Vol 3, Part G, 7.1; ICS GATT 3/23, ATT 4/27): after a
 * successful discovery the client enables indications on the Service Changed
 * characteristic of the peer. When the peer then reports a change the cached database
 * range is dropped and the framework is notified so it can discover the new database
 * instead of using the stale handles. */

void GattClientDiscovery::FindServiceChangedHandles(uint16_t connectHandle, ServiceChangedState &state)
{
    std::lock_guard<std::mutex> lock(discoveryMutex_);
    auto it = discoveryState_.find(connectHandle);
    if (it == discoveryState_.end()) {
        return;
    }
    const ConnDiscoveryState &st = it->second;

    for (const auto &chr : st.characteristics) {
        uint16_t attrHandle = std::get<0>(chr);
        uint16_t valueHandle = std::get<2>(chr);
        const ::bluetooth::Uuid &uuid = std::get<3>(chr);
        if (!uuid.Is16Bit() || uuid.As16Bit() != GATT_UUID_GATT_SRV_CHGD) {
            continue;
        }

        state.valueHandle = valueHandle;
        state.cccdHandle = GATT_INVALID_HANDLE_VALUE;

        /* The Client Characteristic Configuration descriptor sits inside the descriptor
         * range that follows the characteristic value attribute. */
        uint16_t serviceEnd = GATT_MAX_HANDLE;
        for (const auto &svc : st.primaryServices) {
            if (std::get<0>(svc) <= attrHandle && attrHandle <= std::get<1>(svc)) {
                serviceEnd = std::get<1>(svc);
                break;
            }
        }
        uint16_t descStart = 0;
        uint16_t descEnd = 0;
        if (!DescriptorRangeForChar(st, valueHandle, serviceEnd, descStart, descEnd)) {
            return;
        }
        for (const auto &desc : st.descriptors) {
            uint16_t descHandle = std::get<0>(desc);
            const ::bluetooth::Uuid &descUuid = std::get<1>(desc);
            if (descHandle >= descStart && descHandle <= descEnd && descUuid.Is16Bit() &&
                descUuid.As16Bit() == GATT_UUID_CHAR_CLIENT_CONFIG) {
                state.cccdHandle = descHandle;
                break;
            }
        }
        return;
    }
}

void GattClientDiscovery::SubscribeServiceChanged(uint16_t connectHandle)
{
    ServiceChangedState found = {};
    FindServiceChangedHandles(connectHandle, found);
    if (found.valueHandle == GATT_INVALID_HANDLE_VALUE || found.cccdHandle == GATT_INVALID_HANDLE_VALUE) {
        HILOGD("[SVC_CHANGED] conn=%{public}04x no Service Changed characteristic", connectHandle);
        return;
    }

    {
        std::lock_guard<std::mutex> lock(serviceChangedMutex_);
        ServiceChangedState &cached = serviceChangedState_[connectHandle];
        cached.valueHandle = found.valueHandle;
        cached.cccdHandle = found.cccdHandle;
        if (cached.subscribed || cached.cccdWritePending) {
            return;
        }
        cached.cccdWritePending = true;
    }

    /* Client Characteristic Configuration: indications enabled (0x0002, little endian). */
    std::vector<uint8_t> value = {static_cast<uint8_t>(GATT_CHAR_CLIENT_CONFIG_INDICTION & 0xFF),
                                  static_cast<uint8_t>((GATT_CHAR_CLIENT_CONFIG_INDICTION >> 8) & 0xFF)};
    Buffer *buf = GattClientManager::GetInstance().BuildBuffer(value);
    if (buf == nullptr) {
        HILOGW("[SVC_CHANGED] conn=%{public}04x NOMEM", connectHandle);
        ResetServiceChangedState(connectHandle);
        return;
    }
    PendingClientRequest req = {};
    req.op = GattOp::WRITE_CCCD_INTERNAL;
    req.clientIf = GattClientManager::GetInstance().ClientIfForHandle(connectHandle);
    req.connectHandle = connectHandle;
    req.handle = found.cccdHandle;
    req.isDesc = true;
    GattClientManager::GetInstance().PushPending(std::move(req));
    ATT_WriteRequest(connectHandle, found.cccdHandle, buf);
    BufferFree(buf);
    HILOGI("[SVC_CHANGED] conn=%{public}04x write pending value=%{public}04x cccd=%{public}04x", connectHandle,
        found.valueHandle, found.cccdHandle);
}

void GattClientDiscovery::OnServiceChangedCccdWriteResult(uint16_t connectHandle, int status)
{
    if (status == 0) {
        std::lock_guard<std::mutex> lock(serviceChangedMutex_);
        auto it = serviceChangedState_.find(connectHandle);
        if (it != serviceChangedState_.end()) {
            it->second.subscribed = true;
            it->second.cccdWritePending = false;
        }
        return;
    }
    ResetServiceChangedState(connectHandle);
}

void GattClientDiscovery::ResetServiceChangedState(uint16_t connectHandle)
{
    std::lock_guard<std::mutex> lock(serviceChangedMutex_);
    serviceChangedState_.erase(connectHandle);
}

bool GattClientDiscovery::IsServiceChangedValueHandle(uint16_t connectHandle, uint16_t handle)
{
    std::lock_guard<std::mutex> lock(serviceChangedMutex_);
    auto it = serviceChangedState_.find(connectHandle);
    if (it == serviceChangedState_.end()) {
        return false;
    }
    return it->second.valueHandle == handle;
}

void GattClientDiscovery::InvalidateServiceRange(uint16_t connectHandle, uint16_t startHandle,
    uint16_t endHandle)
{
    {
        std::lock_guard<std::mutex> lock(discoveryMutex_);
        auto it = discoveryState_.find(connectHandle);
        if (it != discoveryState_.end()) {
            ConnDiscoveryState &st = it->second;
            std::vector<std::pair<uint16_t, uint16_t>> removed;
            st.primaryServices.erase(std::remove_if(st.primaryServices.begin(), st.primaryServices.end(),
                [&removed, startHandle, endHandle](const std::tuple<uint16_t, uint16_t, ::bluetooth::Uuid> &svc) {
                    uint16_t svcStart = std::get<0>(svc);
                    uint16_t svcEnd = std::get<1>(svc);
                    bool hit = !(svcEnd < startHandle || svcStart > endHandle);
                    if (hit) {
                        removed.push_back({svcStart, svcEnd});
                    }
                    return hit;
                }), st.primaryServices.end());
            auto inRemovedRange = [&removed](uint16_t handle) {
                return std::any_of(removed.begin(), removed.end(),
                    [handle](const std::pair<uint16_t, uint16_t> &range) {
                        return handle >= range.first && handle <= range.second;
                    });
            };
            st.characteristics.erase(std::remove_if(st.characteristics.begin(), st.characteristics.end(),
                [&inRemovedRange](const std::tuple<uint16_t, uint8_t, uint16_t, ::bluetooth::Uuid> &chr) {
                    return inRemovedRange(std::get<0>(chr));
                }), st.characteristics.end());
            st.descriptors.erase(std::remove_if(st.descriptors.begin(), st.descriptors.end(),
                [&inRemovedRange](const std::tuple<uint16_t, ::bluetooth::Uuid, uint16_t> &desc) {
                    return inRemovedRange(std::get<0>(desc));
                }), st.descriptors.end());
        }
    }
    /* The Service Changed handles may have moved with the new database layout, so the
     * subscription is re-established by the next successful discovery. */
    ResetServiceChangedState(connectHandle);
}

GattClientDiscovery &GattClientDiscovery::GetInstance()
{
    static GattClientDiscovery instance;
    return instance;
}

}  // namespace bluetooth
}  // namespace OHOS
