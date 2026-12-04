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

#include "gatt_client_events.h"

#include "btif/profiles/gatt/gatt_internal.h"
#include "gatt_client_discovery.h"
#include "gatt_client_manager.h"
#include "log.h"
#include "securec.h"

#include <algorithm>
#include <array>
#include <ctime>
#include <utility>

namespace OHOS {
namespace bluetooth {

constexpr uint8_t BITS_PER_BYTE = 8;
constexpr size_t GATT_OP_COUNT = 14;

GattClientEvents &GattClientEvents::GetInstance()
{
    static GattClientEvents instance;
    return instance;
}

/* ===================== ATT data callback ===================== */

/* The ATT data callback. Receives responses the peer returned to a request we
 * issued, and forwards them to the framework callbacks after matching them
 * against the pending queue. */
/* Events dispatched with eventData == NULL and the payload in `buffer`. */
bool GattClientEvents::IsBufferOnlyEvent(uint16_t event)
{
    switch (event) {
        case ATT_READ_RESPONSE_ID:
        case ATT_READ_BLOB_RESPONSE_ID:
        case ATT_READ_MULTIPLE_RESPONSE_ID:
        case ATT_WRITE_RESPONSE_ID:
        case ATT_EXECUTE_WRITE_RESPONSE_ID:
        case ATT_TRANSACTION_TIME_OUT_ID:
            return true;
        default:
            return false;
    }
}

/* Discovery/MTU/error events, dispatched with a non-null AttEventData. */
bool GattClientEvents::IsDiscoveryEvent(uint16_t event)
{
    switch (event) {
        case ATT_EXCHANGE_MTU_RESPONSE_ID:
        case ATT_READ_BY_GROUP_TYPE_RESPONSE_ID:
        case ATT_FIND_BY_TYPE_VALUE_RESPONSE_ID:
        case ATT_READ_BY_TYPE_RESPONSE_ID:
        case ATT_FIND_INFORMATION_RESPONSE_ID:
        case ATT_ERROR_RESPONSE_ID:
            return true;
        default:
            return false;
    }
}

/* ===================== per-event ATT handlers ===================== */

/* Fold in any accumulated long-read value and report the final read to the
 * framework; the empty-accumulator case passes the single payload through. */
static void DeliverReadValue(uint16_t connectHandle, uint16_t handle, bool isDesc,
    const uint8_t *bytes, uint16_t len)
{
    std::vector<uint8_t> value = GattClientManager::GetInstance().TakeLongRead(connectHandle, handle);
    if (!value.empty() && bytes != nullptr && len > 0) {
        value.insert(value.end(), bytes, bytes + len);
    }
    if (isDesc) {
        if (!value.empty()) {
            GattClientManager::GetInstance().FireReadDescriptor(connectHandle, 0, handle, value.data(),
                static_cast<uint16_t>(value.size()));
        } else {
            GattClientManager::GetInstance().FireReadDescriptor(connectHandle, 0, handle, bytes, len);
        }
        return;
    }
    if (!value.empty()) {
        GattClientManager::GetInstance().FireReadCharacteristic(connectHandle, 0, handle, value.data(),
            static_cast<uint16_t>(value.size()));
    } else {
        GattClientManager::GetInstance().FireReadCharacteristic(connectHandle, 0, handle, bytes, len);
    }
}

void GattClientEvents::OnExchangeMtuResponse(uint16_t connectHandle, AttEventData *data)
{
    uint16_t mtu = data->attExchangeMtuResponse.mtuSize;
    if (mtu > GATT_MAX_LE_MTU) {
        mtu = GATT_MAX_LE_MTU;
    }
    if (mtu < GATT_DEFAULT_MTU) {
        mtu = GATT_DEFAULT_MTU;
    }
    GattClientManager::GetInstance().UpdateConnectionMtu(connectHandle, mtu);
    HILOGI("[MTU_CB] conn=%{public}04x mtu=%{public}u", connectHandle, mtu);
    PendingClientRequest req = {};
    if (GattClientManager::GetInstance().PopPendingForOp(
        GattOp::EXCHANGE_MTU, GATT_INVALID_HANDLE_VALUE, connectHandle, req)) {
        const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
        if (callbacks.configure_mtu_cb != nullptr) {
            callbacks.configure_mtu_cb(connectHandle, 0, mtu);
        }
    } else {
        HILOGW("[MTU_CB] no matching EXCHANGE_MTU pending for conn=%{public}04x", connectHandle);
    }
}

void GattClientEvents::OnReadResponse(uint16_t connectHandle, Buffer *buffer)
{
    /* PDU has value only -- pair it with the in-flight request at the queue head. */
    uint16_t len = (buffer != nullptr) ? BufferGetSize(buffer) : 0;
    const uint8_t *bytes = (buffer != nullptr)
                               ? static_cast<const uint8_t *>(BufferPtr(buffer))
                               : nullptr;
    PendingClientRequest req = {};
    if (!GattClientManager::GetInstance().PopFirstPending(connectHandle, req) ||
        (req.op != GattOp::READ_CHARACTERISTIC && req.op != GattOp::READ_DESCRIPTOR)) {
        HILOGW("ATT_READ_RESPONSE_ID: no matching pending request");
        return;
    }
    const bool isChar = req.op == GattOp::READ_CHARACTERISTIC;
    const bool isDesc = !isChar;
    uint16_t handle = req.handle;
    HILOGI("[READ_RSP] conn=%{public}04x handle=%{public}04x len=%{public}u isChar=%{public}d",
        connectHandle, handle, len, isChar ? 1 : 0);

    uint16_t mtu = GattClientManager::GetInstance().LookupConnectionMtu(connectHandle);
    uint16_t maxPayload = (mtu > 1) ? static_cast<uint16_t>(mtu - 1) : GATT_DEFAULT_PAYLOAD;

    /* Full ATT payload on a char or desc value => continue with Read Blob
     * (Core v6.0 Vol 3 Part F §3.4.4,5: the remainder is read by offset). */
    if (len >= maxPayload && len > 0 &&
        GattClientManager::GetInstance().ContinueLongRead(connectHandle, req, handle, bytes, len)) {
        return;
    }
    DeliverReadValue(connectHandle, handle, isDesc, bytes, len);
}

void GattClientEvents::OnReadBlobResponse(uint16_t connectHandle, Buffer *buffer)
{
    uint16_t len = (buffer != nullptr) ? BufferGetSize(buffer) : 0;
    const uint8_t *bytes = (buffer != nullptr)
                               ? static_cast<const uint8_t *>(BufferPtr(buffer))
                               : nullptr;
    PendingClientRequest req = {};
    if (!GattClientManager::GetInstance().PopFirstPending(connectHandle, req) ||
        (req.op != GattOp::READ_CHARACTERISTIC && req.op != GattOp::READ_DESCRIPTOR)) {
        HILOGW("[READ_BLOB_RSP] no pending conn=%{public}04x len=%{public}u", connectHandle, len);
        return;
    }
    uint16_t handle = req.handle;
    const bool isDesc = req.isDesc || req.op == GattOp::READ_DESCRIPTOR;
    HILOGI("[READ_BLOB_RSP] conn=%{public}04x handle=%{public}04x len=%{public}u desc=%{public}d",
        connectHandle, handle, len, isDesc ? 1 : 0);

    uint16_t mtu = GattClientManager::GetInstance().LookupConnectionMtu(connectHandle);
    uint16_t maxPayload = (mtu > 1) ? static_cast<uint16_t>(mtu - 1) : GATT_DEFAULT_PAYLOAD;
    /* Cap the accumulator at the upper-layer ABI limit. A full ATT payload
     * (len == mtu-1) means more data may follow; a short one is the last page. */
    size_t newSize = GattClientManager::GetInstance().AppendLongRead(
        connectHandle, handle, bytes, len, GATT_MAX_ATTR_LEN);
    if (len >= maxPayload && len > 0 && newSize > 0 && newSize < GATT_MAX_ATTR_LEN) {
        uint16_t offset = static_cast<uint16_t>(newSize);
        HILOGI("[READ_BLOB_RSP] continue offset=%{public}u", offset);
        PendingClientRequest cont = req;
        cont.op = isDesc ? GattOp::READ_DESCRIPTOR : GattOp::READ_CHARACTERISTIC;
        cont.isDesc = isDesc;
        cont.opCode = READ_BLOB_REQUEST;
        cont.offset = offset;
        cont.retryCount = 0;
        cont.awaitingSecurity = false;
        GattClientManager::GetInstance().PushPending(std::move(cont));
        ATT_ReadBlobRequest(connectHandle, handle, offset);
        return;
    }
    /* Always take the accumulator (even without a consumer) so it cannot leak. */
    std::vector<uint8_t> value = GattClientManager::GetInstance().TakeLongRead(connectHandle, handle);
    if (isDesc) {
        GattClientManager::GetInstance().FireReadDescriptor(connectHandle, 0, handle, value.data(),
            static_cast<uint16_t>(value.size()));
    } else {
        GattClientManager::GetInstance().FireReadCharacteristic(connectHandle, 0, handle, value.data(),
            static_cast<uint16_t>(value.size()));
    }
}

void GattClientEvents::OnReadMultipleResponse(uint16_t connectHandle, Buffer *buffer)
{
    HILOGD("ATT_READ_MULTIPLE_RESPONSE_ID conn=%{public}04x", connectHandle);
    uint16_t len = (buffer != nullptr) ? BufferGetSize(buffer) : 0;
    const uint8_t *bytes = (buffer != nullptr)
                               ? static_cast<const uint8_t *>(BufferPtr(buffer))
                               : nullptr;
    GattClientManager::GetInstance().FireReadCharacteristic(connectHandle, 0, 0, bytes, len);
}

void GattClientEvents::OnWriteResponse(uint16_t connectHandle)
{
    PendingClientRequest req = {};
    if (!GattClientManager::GetInstance().PopFirstPending(connectHandle, req)) {
        HILOGW("ATT_WRITE_RESPONSE_ID: no matching pending request");
        return;
    }
    if (req.op == GattOp::WRITE_CCCD_INTERNAL) {
        /* Internal CCCD write: consumed by the discovery layer, never reported
         * to the framework callbacks. */
        GattClientDiscovery::GetInstance().OnServiceChangedCccdWriteResult(connectHandle, 0);
        return;
    }
    uint16_t handle = req.handle;
    HILOGD("ATT_WRITE_RESPONSE_ID conn=%{public}04x handle=%{public}04x", connectHandle, handle);
    if (req.op == GattOp::WRITE_CHARACTERISTIC) {
        const time_t now = time(nullptr);
        GattClientManager::GetInstance().FireWriteCharacteristic(
            connectHandle, 0, handle, static_cast<uint64_t>(now == static_cast<time_t>(-1) ? 0 : now));
    } else if (req.op == GattOp::WRITE_DESCRIPTOR) {
        GattClientManager::GetInstance().FireWriteDescriptor(connectHandle, 0, handle);
    } else if (req.op != GattOp::WRITE_CHARACTERISTIC_PREP) {
        HILOGW("ATT_WRITE_RESPONSE_ID: head op=%{public}u not a write (drop)", static_cast<uint8_t>(req.op));
    }
}

void GattClientEvents::OnPrepareWriteResponse(uint16_t connectHandle)
{
    HILOGD("ATT_PREPARE_WRITE_RESPONSE_ID conn=%{public}04x", connectHandle);
    PendingClientRequest req = {};
    if (!GattClientManager::GetInstance().PopPendingForOp(
        GattOp::WRITE_CHARACTERISTIC_PREP, GATT_INVALID_HANDLE_VALUE, connectHandle, req)) {
        HILOGW("ATT_PREPARE_WRITE_RESPONSE_ID: no matching pending request");
        return;
    }
    if (!req.value.empty()) {
        /* Segmented long write: req.value holds the full value, req.offset the
         * bytes acknowledged so far. Send the next chunk, or Execute Write
         * once the last chunk is acknowledged (Vol 3 Part F §3.4.6,1). */
        uint16_t mtu = GattClientManager::GetInstance().LookupConnectionMtu(connectHandle);
        uint16_t chunkLen = static_cast<uint16_t>(std::min(
            static_cast<size_t>(mtu - ATT_PREPARE_WRITE_HEADER_LEN),
            req.value.size() - req.offset));
        uint16_t nextOffset = static_cast<uint16_t>(req.offset + chunkLen);
        if (nextOffset < req.value.size()) {
            PendingClientRequest cont = req;
            cont.offset = nextOffset;
            cont.retryCount = 0;
            cont.awaitingSecurity = false;
            const uint32_t pendingId = GattClientManager::GetInstance().PushPending(std::move(cont));
            if (GattClientManager::GetInstance().SendPrepareWriteChunk(
                connectHandle, req.handle, req.value, nextOffset) == 0) {
                /* Mid-chain chunk could not be built: roll the continuation back
                 * and report, same contract as the first-chunk failure path. */
                PendingClientRequest orphan;
                GattClientManager::GetInstance().PopPendingById(connectHandle, pendingId, orphan);
                GattClientManager::GetInstance().FireWriteCharacteristic(
                    connectHandle, ATT_UNLIKELY_ERROR, req.handle, 0);
            }
            return;
        }
        PendingClientRequest execReq = {};
        execReq.op = GattOp::EXECUTE_WRITE;
        execReq.clientIf = req.clientIf;
        execReq.connectHandle = connectHandle;
        /* A real handle marks an Execute Write auto-chained by a long write:
         * its response completes the write_characteristic callback. */
        execReq.handle = req.handle;
        GattClientManager::GetInstance().PushPending(std::move(execReq));
        ATT_ExecuteWriteRequest(connectHandle, 0x01);
        return;
    }
    const time_t now = time(nullptr);
    GattClientManager::GetInstance().FireWriteCharacteristic(
        connectHandle, 0, req.handle, static_cast<uint64_t>(now == static_cast<time_t>(-1) ? 0 : now));
}

void GattClientEvents::OnExecuteWriteResponse(uint16_t connectHandle)
{
    HILOGD("ATT_EXECUTE_WRITE_RESPONSE_ID conn=%{public}04x", connectHandle);
    PendingClientRequest req = {};
    if (GattClientManager::GetInstance().PopPendingForOp(
        GattOp::EXECUTE_WRITE, GATT_INVALID_HANDLE_VALUE, connectHandle, req)) {
        if (req.handle != GATT_INVALID_HANDLE_VALUE) {
            /* Execute Write chained by a segmented long write completes the
             * write callback of the original characteristic handle. */
            const time_t now = time(nullptr);
            GattClientManager::GetInstance().FireWriteCharacteristic(
                connectHandle, 0, req.handle, static_cast<uint64_t>(now == static_cast<time_t>(-1) ? 0 : now));
        } else {
            GattClientManager::GetInstance().FireExecuteWrite(connectHandle, 0);
        }
    }
}

void GattClientEvents::OnNotification(uint16_t connectHandle, AttEventData *data,
                                      Buffer *buffer, int clientIf)
{
    uint16_t handle = data->attNotification.attHandle;
    uint16_t len = (buffer != nullptr) ? BufferGetSize(buffer) : 0;
    const uint8_t *bytes = (buffer != nullptr)
                               ? static_cast<const uint8_t *>(BufferPtr(buffer))
                               : nullptr;
    HILOGD("[NOTIFY_CB] conn=%{public}04x handle=%{public}04x len=%{public}u clientIf=%{public}d",
           connectHandle, handle, len, clientIf);
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.notify_cb == nullptr) {
        HILOGW("[NOTIFY_CB] no notify_cb");
        return;
    }
    btgatt_notify_params_t p = {};
    p.handle = handle;
    p.is_notify = 1;
    uint16_t copyLen = (len <= GATT_MAX_ATTR_LEN) ? len : GATT_MAX_ATTR_LEN;
    p.len = copyLen;
    if (bytes != nullptr && copyLen > 0 &&
        memcpy_s(p.value, GATT_MAX_ATTR_LEN, bytes, copyLen) != EOK) {
        HILOGE("[NOTIFY_CB] copy failed len=%{public}u", copyLen);
        return;
    }
    if (clientIf != 0) {
        p.bda = GattClientManager::GetInstance().GetBdAddrForClientIf(clientIf);
    }
    callbacks.notify_cb(connectHandle, p);
    HILOGD("[NOTIFY_CB] notify_cb fired");
}

/* Service Changed indication (Core Spec Vol 3, Part G, 7.1): the value carries the
 * [start handle, end handle] range of the modified services, two 16-bit little endian
 * fields. The cached database range is dropped and the framework is told about it so it
 * discovers the new database instead of using stale handles (ICS GATT 3/23, ATT 4/27). */
static void HandleServiceChangedIndication(uint16_t connectHandle, const uint8_t *bytes, uint16_t len)
{
    if (bytes == nullptr || len < SERVICE_CHANGED_VALUE_LEN) {
        HILOGW("[SVC_CHANGED] conn=%{public}04x invalid value len=%{public}u", connectHandle, len);
        return;
    }
    uint16_t startHandle = static_cast<uint16_t>(bytes[0] | (bytes[1] << BITS_PER_BYTE));
    uint16_t endHandle = static_cast<uint16_t>(bytes[2] | (bytes[3] << BITS_PER_BYTE));
    HILOGI("[SVC_CHANGED] conn=%{public}04x range=[%{public}04x..%{public}04x]", connectHandle,
        startHandle, endHandle);
    GattClientDiscovery::GetInstance().InvalidateServiceRange(connectHandle, startHandle, endHandle);

    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.services_removed_cb != nullptr) {
        callbacks.services_removed_cb(connectHandle, startHandle, endHandle);
    }
    if (callbacks.service_changed_cb != nullptr) {
        callbacks.service_changed_cb(connectHandle);
    }
}

void GattClientEvents::OnIndication(uint16_t connectHandle, AttEventData *data,
                                    Buffer *buffer, int clientIf)
{
    uint16_t handle = data->attIndication.attHandle;
    uint16_t len = (buffer != nullptr) ? BufferGetSize(buffer) : 0;
    const uint8_t *bytes = (buffer != nullptr)
                               ? static_cast<const uint8_t *>(BufferPtr(buffer))
                               : nullptr;
    HILOGD("[INDICATE_CB] conn=%{public}04x handle=%{public}04x len=%{public}u clientIf=%{public}d",
           connectHandle, handle, len, clientIf);
    /* Per Core Spec, the client MUST send Handle Value Confirmation. */
    ATT_HandleValueConfirmation(connectHandle);
    if (GattClientDiscovery::GetInstance().IsServiceChangedValueHandle(connectHandle, handle)) {
        HandleServiceChangedIndication(connectHandle, bytes, len);
    }
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.notify_cb == nullptr) {
        return;
    }
    btgatt_notify_params_t p = {};
    p.handle = handle;
    p.is_notify = 0;
    uint16_t copyLen = (len <= GATT_MAX_ATTR_LEN) ? len : GATT_MAX_ATTR_LEN;
    p.len = copyLen;
    if (bytes != nullptr && copyLen > 0 &&
        memcpy_s(p.value, GATT_MAX_ATTR_LEN, bytes, copyLen) != EOK) {
        HILOGE("[INDICATE_CB] copy failed len=%{public}u", copyLen);
        return;
    }
    if (clientIf != 0) {
        p.bda = GattClientManager::GetInstance().GetBdAddrForClientIf(clientIf);
    }
    callbacks.notify_cb(connectHandle, p);
}

void GattClientEvents::OnTransactionTimeout(uint16_t connectHandle)
{
    HILOGW("ATT_TRANSACTION_TIME_OUT_ID conn=%{public}04x", connectHandle);
    PendingClientRequest req = {};
    if (!GattClientManager::GetInstance().PopFirstPending(connectHandle, req)) {
        return;
    }
    int status = ATT_TRANSACTION_TIME_OUT_ID;
    if (req.op == GattOp::WRITE_CCCD_INTERNAL) {
        GattClientDiscovery::GetInstance().OnServiceChangedCccdWriteResult(connectHandle, status);
        return;
    }
    /* Discovery sub-task timeouts abort the whole pipeline. */
    if (req.op == GattOp::DISCOVER_PRIMARY ||
        req.op == GattOp::FIND_INCLUDED ||
        req.op == GattOp::DISCOVER_CHARACTERISTICS ||
        req.op == GattOp::DISCOVER_DESCRIPTORS ||
        req.op == GattOp::DISCOVER_BY_UUID) {
        GattClientDiscovery::GetInstance().FinishDiscovery(connectHandle, status);
        return;
    }
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (req.op == GattOp::EXCHANGE_MTU && callbacks.configure_mtu_cb != nullptr) {
        const int clientMtu = GattClientManager::GetInstance().LookupClientMtu(req.clientIf);
        callbacks.configure_mtu_cb(connectHandle, status, clientMtu);
    } else if (req.op == GattOp::READ_CHARACTERISTIC_BY_UUID) {
        GattClientManager::GetInstance().FireReadCharacteristic(connectHandle, status, req.handle, nullptr, 0);
    } else if (req.op == GattOp::READ_CHARACTERISTIC) {
        /* A timeout mid-long-read leaves partial bytes in the accumulator;
         * drop them so a later read on the same handle is not corrupted. */
        GattClientManager::GetInstance().ClearLongReads(connectHandle);
        GattClientManager::GetInstance().FireReadCharacteristic(connectHandle, status, req.handle, nullptr, 0);
    } else if (req.op == GattOp::READ_DESCRIPTOR) {
        /* Same per-handle accumulator as characteristic long reads; a failure
         * mid-blob must not leave partial bytes for the next read on the handle. */
        GattClientManager::GetInstance().ClearLongReads(connectHandle);
        GattClientManager::GetInstance().FireReadDescriptor(connectHandle, status, req.handle, nullptr, 0);
    } else if (req.op == GattOp::WRITE_CHARACTERISTIC) {
        GattClientManager::GetInstance().FireWriteCharacteristic(connectHandle, status, req.handle, 0);
    } else if (req.op == GattOp::WRITE_CHARACTERISTIC_PREP) {
        /* A long-write chunk timed out mid-segmentation: fail the whole write. */
        GattClientManager::GetInstance().FireWriteCharacteristic(connectHandle, status, req.handle, 0);
    } else if (req.op == GattOp::WRITE_DESCRIPTOR) {
        GattClientManager::GetInstance().FireWriteDescriptor(connectHandle, status, req.handle);
    } else if (req.op == GattOp::EXECUTE_WRITE) {
        /* Same long-write dispatch as FirePendingError: a real handle means an
         * auto-chained Execute Write completes the write callback. */
        if (req.handle != GATT_INVALID_HANDLE_VALUE) {
            GattClientManager::GetInstance().FireWriteCharacteristic(connectHandle, status, req.handle, 0);
        } else {
            GattClientManager::GetInstance().FireExecuteWrite(connectHandle, status);
        }
    }
}

void GattClientEvents::OnErrorResponse(uint16_t connectHandle, AttEventData *data)
{
    AttError *err = &data->attErrorResponse;
    HILOGW("ATT_ERROR_RESPONSE_ID conn=%{public}04x opcode=%{public}02x handle=%{public}04x err=%{public}02x",
        connectHandle, err->reqOpcode, err->attHandleInError, err->errorCode);
    if (GattClientManager::GetInstance().TryDeferForSecurityRetry(
        connectHandle, err->reqOpcode, err->attHandleInError, err->errorCode)) {
        return;
    }
    PendingClientRequest req = {};
    if (!GattClientManager::GetInstance().PopPendingByAttError(
        connectHandle, err->reqOpcode, err->attHandleInError, req)) {
        return;
    }
    int status = err->errorCode;
    if (err->reqOpcode == READ_BLOB_REQUEST &&
        (err->errorCode == ATT_INVALID_OFFSET || err->errorCode == ATT_ATTRIBUTE_NOT_LONG)) {
        /* Core v6.0 Vol 3 Part F §3.4.4,5 note: Invalid Offset also terminates a
         * variable-length long read; Attribute Not Long may answer a first blob. */
        std::vector<uint8_t> value =
            GattClientManager::GetInstance().TakeLongRead(connectHandle, req.handle);
        if (!value.empty()) {
            uint16_t valueLen = static_cast<uint16_t>(value.size());
            if (req.op == GattOp::READ_DESCRIPTOR) {
                GattClientManager::GetInstance().FireReadDescriptor(
                    connectHandle, 0, req.handle, value.data(), valueLen);
            } else {
                GattClientManager::GetInstance().FireReadCharacteristic(
                    connectHandle, 0, req.handle, value.data(), valueLen);
            }
            return;
        }
    }
    if (req.op == GattOp::WRITE_CCCD_INTERNAL) {
        GattClientDiscovery::GetInstance().OnServiceChangedCccdWriteResult(connectHandle, status);
        return;
    }
    if (GattClientDiscovery::GetInstance().HandleDiscoveryError(connectHandle, req, err->errorCode)) {
        return;
    }
    GattClientManager::GetInstance().FirePendingError(req, status);
}

void GattClientEvents::DispatchDiscoveryEvent(uint16_t connectHandle, uint16_t event, AttEventData *data)
{
    switch (event) {
        case ATT_EXCHANGE_MTU_RESPONSE_ID:
            OnExchangeMtuResponse(connectHandle, data);
            break;
        case ATT_READ_BY_GROUP_TYPE_RESPONSE_ID:
            GattClientDiscovery::GetInstance().OnDiscoverPrimaryResponse(connectHandle, data);
            break;
        case ATT_FIND_BY_TYPE_VALUE_RESPONSE_ID:
            GattClientDiscovery::GetInstance().OnDiscoverByUuidResponse(connectHandle, data);
            break;
        case ATT_READ_BY_TYPE_RESPONSE_ID:
            GattClientDiscovery::GetInstance().OnDiscoverReadByTypeResponse(connectHandle, data);
            break;
        case ATT_FIND_INFORMATION_RESPONSE_ID:
            GattClientDiscovery::GetInstance().OnDiscoverFindInfoResponse(connectHandle, data);
            break;
        case ATT_ERROR_RESPONSE_ID:
            OnErrorResponse(connectHandle, data);
            break;
        default:
            HILOGD("DispatchDiscoveryEvent: unhandled event=%{public}04x", event);
            break;
    }
}

void GattClientEvents::DispatchIoEvent(uint16_t connectHandle, uint16_t event, Buffer *buffer,
                                       AttEventData *data, int clientIf)
{
    switch (event) {
        case ATT_READ_RESPONSE_ID:
            OnReadResponse(connectHandle, buffer);
            break;
        case ATT_READ_BLOB_RESPONSE_ID:
            OnReadBlobResponse(connectHandle, buffer);
            break;
        case ATT_READ_MULTIPLE_RESPONSE_ID:
            OnReadMultipleResponse(connectHandle, buffer);
            break;
        case ATT_WRITE_RESPONSE_ID:
            OnWriteResponse(connectHandle);
            break;
        case ATT_PREPARE_WRITE_RESPONSE_ID:
            OnPrepareWriteResponse(connectHandle);
            break;
        case ATT_EXECUTE_WRITE_RESPONSE_ID:
            OnExecuteWriteResponse(connectHandle);
            break;
        case ATT_HANDLE_VALUE_NOTIFICATION_ID:
            OnNotification(connectHandle, data, buffer, clientIf);
            break;
        case ATT_HANDLE_VALUE_INDICATION_ID:
            OnIndication(connectHandle, data, buffer, clientIf);
            break;
        case ATT_TRANSACTION_TIME_OUT_ID:
            OnTransactionTimeout(connectHandle);
            break;
        default:
            HILOGD("DispatchIoEvent: unhandled event=%{public}04x", event);
            break;
    }
}

void GattClientEvents::AttCallback(uint16_t connectHandle, uint16_t event,
                                   void *eventData, Buffer *buffer, void *context)
{
    (void)context;
    int clientIf = GattClientManager::GetInstance().ClientIfForHandle(connectHandle);
    AttEventData *data = static_cast<AttEventData *>(eventData);
    if (data == nullptr && !IsBufferOnlyEvent(event)) {
        HILOGW("[ATT_CB] event=%{public}04x conn=%{public}04x eventData=null (drop)", event, connectHandle);
        return;
    }
    if (IsDiscoveryEvent(event)) {
        GetInstance().DispatchDiscoveryEvent(connectHandle, event, data);
    } else {
        GetInstance().DispatchIoEvent(connectHandle, event, buffer, data, clientIf);
    }
}

/* ===================== ATT send-data callback ===================== */

namespace {

const std::array<GattOp, GATT_OP_COUNT> SEND_FAIL_OPS = {
    GattOp::WRITE_CCCD_INTERNAL, GattOp::WRITE_CHARACTERISTIC, GattOp::WRITE_DESCRIPTOR,
    GattOp::EXECUTE_WRITE, GattOp::READ_CHARACTERISTIC, GattOp::READ_DESCRIPTOR,
    GattOp::READ_CHARACTERISTIC_BY_UUID, GattOp::EXCHANGE_MTU,
    GattOp::DISCOVER_PRIMARY, GattOp::DISCOVER_BY_UUID, GattOp::FIND_INCLUDED,
    GattOp::DISCOVER_CHARACTERISTICS, GattOp::DISCOVER_DESCRIPTORS, GattOp::WRITE_CHARACTERISTIC_PREP,
};

/* Pops the most recent pending request matching any known op. */
bool FindSendFailRequest(uint16_t connectHandle, PendingClientRequest &req)
{
    for (GattOp op : SEND_FAIL_OPS) {
        if (GattClientManager::GetInstance().PeekLastPendingForOp(op, connectHandle, req)) {
            GattClientManager::GetInstance().PopPendingById(connectHandle, req.id, req);
            return true;
        }
    }
    return false;
}

/* Routes a send failure of an internal op (CCCD write or discovery) to discovery. */
bool HandleInternalSendFail(uint16_t connectHandle, int result, const PendingClientRequest &req)
{
    if (req.op == GattOp::WRITE_CCCD_INTERNAL) {
        GattClientDiscovery::GetInstance().OnServiceChangedCccdWriteResult(connectHandle, result);
        return true;
    }
    if (req.op == GattOp::DISCOVER_PRIMARY || req.op == GattOp::DISCOVER_BY_UUID ||
        req.op == GattOp::FIND_INCLUDED || req.op == GattOp::DISCOVER_CHARACTERISTICS ||
        req.op == GattOp::DISCOVER_DESCRIPTORS) {
        GattClientDiscovery::GetInstance().FinishDiscovery(connectHandle, result);
        return true;
    }
    return false;
}

/* Reports a send failure of a framework-facing op to the registered callbacks. */
void FireSendFailToFramework(uint16_t connectHandle, int result, const PendingClientRequest &req)
{
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    switch (req.op) {
        case GattOp::WRITE_CHARACTERISTIC:
            GattClientManager::GetInstance().FireWriteCharacteristic(connectHandle, result, req.handle, 0);
            break;
        case GattOp::WRITE_CHARACTERISTIC_PREP:
            /* A long write has no framework op of its own: the failure completes
             * the write callback of the original characteristic handle. */
            GattClientManager::GetInstance().FireWriteCharacteristic(connectHandle, result, req.handle, 0);
            break;
        case GattOp::WRITE_DESCRIPTOR:
            GattClientManager::GetInstance().FireWriteDescriptor(connectHandle, result, req.handle);
            break;
        case GattOp::EXECUTE_WRITE:
            /* Same rule as FirePendingError: a real handle marks an Execute
             * Write auto-chained by a long write, completing the write callback. */
            if (req.handle != GATT_INVALID_HANDLE_VALUE) {
                GattClientManager::GetInstance().FireWriteCharacteristic(connectHandle, result, req.handle, 0);
            } else {
                GattClientManager::GetInstance().FireExecuteWrite(connectHandle, result);
            }
            break;
        case GattOp::READ_CHARACTERISTIC:
            GattClientManager::GetInstance().ClearLongReads(connectHandle);
            GattClientManager::GetInstance().FireReadCharacteristic(connectHandle, result, req.handle, nullptr, 0);
            break;
        case GattOp::READ_CHARACTERISTIC_BY_UUID:
            GattClientManager::GetInstance().FireReadCharacteristic(connectHandle, result, req.handle, nullptr, 0);
            break;
        case GattOp::READ_DESCRIPTOR:
            GattClientManager::GetInstance().ClearLongReads(connectHandle);
            GattClientManager::GetInstance().FireReadDescriptor(connectHandle, result, req.handle, nullptr, 0);
            break;
        case GattOp::EXCHANGE_MTU: {
            const int clientMtu = GattClientManager::GetInstance().LookupClientMtu(req.clientIf);
            if (callbacks.configure_mtu_cb != nullptr) {
                callbacks.configure_mtu_cb(connectHandle, result, clientMtu);
            }
            break;
        }
        default:
            break;
    }
}

}  // namespace

/* Called by the stack when an ATT request could not be sent (resource
 * shortage, bad parameter, ...). We pop the head request and surface the
 * failure to the framework. */
void GattClientEvents::AttSendDataCallback(uint16_t connectHandle, int result, void *context)
{
    (void)context;
    if (result == 0) {
        return;
    }
    HILOGW("[SEND_FAIL] GattClientAttSendDataCallback conn=%{public}04x result=%{public}d", connectHandle, result);
    PendingClientRequest req = {};
    if (!FindSendFailRequest(connectHandle, req)) {
        HILOGW("[SEND_FAIL] no pending request for conn=%{public}04x", connectHandle);
        return;
    }
    if (HandleInternalSendFail(connectHandle, result, req)) {
        return;
    }
    FireSendFailToFramework(connectHandle, result, req);
}

}  // namespace bluetooth
}  // namespace OHOS
