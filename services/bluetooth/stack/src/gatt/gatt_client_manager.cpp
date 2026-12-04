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

#include "gatt_client_manager.h"

#include "att.h"
#include "btif/common/bt_log_addr.h"
#include "btif/profiles/gatt/gatt_internal.h"
#include "btm.h"
#include "gap_le_if.h"
#include "gatt_client_connection.h"
#include "gatt_client_discovery.h"
#include "gatt_client_events.h"
#include "log.h"
#include "securec.h"

#include <algorithm>
#include <new>
#include <utility>

namespace OHOS {
namespace bluetooth {

namespace {

bool MatchesAttErrorResponse(const PendingClientRequest &req, uint16_t connectHandle,
    uint8_t reqOpcode, uint16_t attHandleInError)
{
    if (req.connectHandle != connectHandle || req.opCode != reqOpcode || req.awaitingSecurity) {
        return false;
    }
    if (reqOpcode == READ_REQUEST || reqOpcode == WRITE_REQUEST || reqOpcode == READ_BLOB_REQUEST) {
        return req.handle == attHandleInError;
    }
    return true;
}

bool ShouldDropPending(const PendingClientRequest &req, uint16_t connectHandle,
    std::initializer_list<GattOp> ops)
{
    if (req.connectHandle != connectHandle) {
        return false;
    }
    for (GattOp op : ops) {
        if (req.op == op) {
            return true;
        }
    }
    return false;
}

}  // namespace

/* ===================== ATT Client registration ===================== */

/* Register ATT client data + connection + send-data callbacks. Idempotent. */
void GattClientManager::RegisterAttClientCallbacks()
{
    std::lock_guard<std::mutex> lock(regMutex_);
    if (clientAttRegistered_) {
        return;
    }
    AttConnectCallback connectBack = {};
    connectBack.attLEConnectCompleted = GattClientConnection::AttLeConnected;
    connectBack.attLEDisconnectCompleted = GattClientConnection::AttLeDisconnected;
    connectBack.attBREDRConnectCompleted = GattClientConnection::AttBredrConnected;
    connectBack.attBREDRDisconnectCompleted = GattClientConnection::AttBredrDisconnected;
    ATT_ConnectRegister(connectBack, nullptr);
    ATT_ClientDataRegister(GattClientEvents::AttCallback, nullptr);
    ATT_ClientSendDataRegister(GattClientEvents::AttSendDataCallback, nullptr);
    clientAttRegistered_ = true;
    HILOGI("RegisterAttClientCallbacks: ATT client callbacks registered");
}

/* Register the GAP link-layer callback for connection-update / PHY events. */
void GattClientManager::RegisterGapConnCallback()
{
    std::lock_guard<std::mutex> lock(regMutex_);
    if (gapLeConnRegistered_) {
        return;
    }
    /* GAPIF_RegisterLeConnCallback currently copies the struct contents in
     * GAP_RegisterLeConnCallback (gap_le_conn.c:104), so a stack-local 'cb'
     * is technically safe today. However, defensive storage avoids a
     * use-after-stack bug if the GAP registration path ever changes to
     * store the pointer instead. */
    static GapLeConnCallback gapLeConnCb = {};
    gapLeConnCb.leConnectionUpdateComplete = GattClientConnection::GapLeConnCallback;
    gapLeConnCb.lePhyUpdateComplete = GattClientConnection::GapLePhyUpdateCallback;
    gapLeConnCb.leReadPhyResult = GapLeReadPhyResultCallback;
    int ret = GAPIF_RegisterLeConnCallback(&gapLeConnCb, nullptr);
    if (ret == BT_SUCCESS) {
        gapLeConnRegistered_ = true;
        HILOGI("RegisterGapConnCallback registered");
    } else {
        HILOGE("RegisterGapConnCallback failed ret=%{public}d", ret);
    }
}

/* Register BTM ACL callbacks for RSSI completion. */
void GattClientManager::RegisterBtmAclCallbacks()
{
    std::lock_guard<std::mutex> lock(regMutex_);
    if (btmAclRegistered_) {
        return;
    }
    /* BTM_RegisterAclCallbacks only stores the pointer to the struct (see
     * btm_acl.c:117 block->callbacks = callbacks); it does NOT copy. The struct
     * must therefore live for the program's lifetime. Using a stack-local 'cb'
     * here would leave a dangling pointer in the ACL callback list, and any
     * subsequent function call reusing that stack slot would corrupt the
     * uninitialised callback function pointers (e.g. leConnectionComplete),
     * leading to BTM crashing with SEGV_ACCERR when iterating the list. */
    static BtmAclCallbacks btmAclCb = {};
    btmAclCb.readRssiComplete = GattClientConnection::BtmReadRssiCallback;
    int ret = BTM_RegisterAclCallbacks(&btmAclCb, nullptr);
    if (ret == BT_SUCCESS) {
        btmAclRegistered_ = true;
        HILOGI("RegisterBtmAclCallbacks registered");
    } else {
        HILOGE("RegisterBtmAclCallbacks failed ret=%{public}d", ret);
    }
}

/* Append bytes to the per-connection long-read accumulator. `maxTotal` == 0
 * means "no cap" (Read Blob continuation). Returns the accumulated size after
 * the append, or 0 when the append was rejected because it would exceed
 * maxTotal. All accesses to longReads_ go through longReadsMutex_. */
size_t GattClientManager::AppendLongRead(uint16_t connectHandle, uint16_t handle,
                                         const uint8_t *bytes, uint16_t len, size_t maxTotal)
{
    std::lock_guard<std::mutex> lock(longReadsMutex_);
    auto it = longReads_.find(connectHandle);
    const size_t current = (it != longReads_.end()) ? it->second.value.size() : 0;
    if (bytes == nullptr || len == 0) {
        return current;
    }
    size_t copyLen = len;
    if (maxTotal != 0) {
        if (current >= maxTotal) {
            return current;
        }
        copyLen = std::min(copyLen, maxTotal - current);
    }
    LongReadAccum &lr = longReads_[connectHandle];
    if (lr.value.empty()) {
        lr.handle = handle;
    }
    lr.value.insert(lr.value.end(), bytes, bytes + copyLen);
    return lr.value.size();
}

/* Move the accumulated long-read value for connectHandle out of the map and
 * erase the entry. Returns an empty vector when nothing (or a different
 * handle) was accumulated. Always erases so a stale entry cannot leak. */
std::vector<uint8_t> GattClientManager::TakeLongRead(uint16_t connectHandle, uint16_t handle)
{
    std::lock_guard<std::mutex> lock(longReadsMutex_);
    std::vector<uint8_t> value;
    auto it = longReads_.find(connectHandle);
    if (it == longReads_.end()) {
        return value;
    }
    if (it->second.handle == handle) {
        value = std::move(it->second.value);
    }
    longReads_.erase(it);
    return value;
}

/* Drop any accumulated long-read state for a connection (on disconnect). */
void GattClientManager::ClearLongReads(uint16_t connectHandle)
{
    std::lock_guard<std::mutex> lock(longReadsMutex_);
    longReads_.erase(connectHandle);
}

/* Build a Buffer* from a std::vector for ATT_* write calls. Returns nullptr
 * on empty input or malloc failure. Caller is responsible for BufferFree. */
Buffer *GattClientManager::BuildBuffer(const std::vector<uint8_t> &value)
{
    if (value.empty()) {
        return nullptr;
    }
    Buffer *buf = BufferMalloc(static_cast<uint32_t>(value.size()));
    if (buf == nullptr) {
        return nullptr;
    }
    if (memcpy_s(BufferPtr(buf), value.size(), value.data(), value.size()) != EOK) {
        BufferFree(buf);
        return nullptr;
    }
    return buf;
}

/* Map a GattOp to a stable ATT opcode byte. Used by ATT_ErrorResponse so the
 * peer can correlate the error with its own pending request. */
uint8_t GattClientManager::GattOpToAttOpcode(GattOp op)
{
    switch (op) {
        case GattOp::EXCHANGE_MTU:
            return EXCHANGE_MTU_REQUEST;
        case GattOp::DISCOVER_PRIMARY:
            return READ_BY_GROUP_TYPE_REQUEST;
        case GattOp::DISCOVER_BY_UUID:
            return FIND_BY_TYPE_VALUE_REQUEST;
        case GattOp::FIND_INCLUDED:
        case GattOp::DISCOVER_CHARACTERISTICS:
        case GattOp::READ_CHARACTERISTIC_BY_UUID:
            return READ_BY_TYPE_REQUEST;
        case GattOp::DISCOVER_DESCRIPTORS:
            return FIND_INFORMATION_REQUEST;
        case GattOp::READ_CHARACTERISTIC:
        case GattOp::READ_DESCRIPTOR:
            return READ_REQUEST;
        case GattOp::WRITE_CHARACTERISTIC:
        case GattOp::WRITE_DESCRIPTOR:
        case GattOp::WRITE_CCCD_INTERNAL:
            return WRITE_REQUEST;
        case GattOp::WRITE_CHARACTERISTIC_PREP:
            return PREPARE_WRITE_REQUEST;
        case GattOp::EXECUTE_WRITE:
            return EXECUTE_WRITE_REQUEST;
        default:
            return 0;
    }
}

uint16_t GattClientManager::LookupClientMtu(int clientIf)
{
    std::lock_guard<std::mutex> lock(ctxMutex_);
    auto it = clientContexts_.find(clientIf);
    if (it == clientContexts_.end()) {
        return GATT_DEFAULT_MTU;
    }
    uint16_t h = it->second.connectHandle;
    auto m = connMtu_.find(h);
    if (m != connMtu_.end()) {
        return m->second;
    }
    return GATT_DEFAULT_MTU;
}

int GattClientManager::ClientIfForHandle(uint16_t connectHandle)
{
    std::lock_guard<std::mutex> lock(ctxMutex_);
    auto it = handleToClientIf_.find(connectHandle);
    return it != handleToClientIf_.end() ? it->second : 0;
}

uint32_t GattClientManager::PushPending(PendingClientRequest req)
{
    std::lock_guard<std::mutex> lock(pendingMutex_);
    if (req.opCode == 0) {
        req.opCode = GattOpToAttOpcode(req.op);
    }
    if (req.id == 0) {
        req.id = nextPendingId_++;
        if (nextPendingId_ == 0) {
            nextPendingId_ = 1;
        }
    }
    pendingRequests_.push_back(std::move(req));
    HILOGD("[PENDING] push id=%{public}u op=0x%{public}02x handle=%{public}04x conn=%{public}04x "
           "clientIf=%{public}d depth=%{public}zu",
        pendingRequests_.back().id, pendingRequests_.back().opCode, pendingRequests_.back().handle,
        pendingRequests_.back().connectHandle, pendingRequests_.back().clientIf,
        pendingRequests_.size());
    return pendingRequests_.back().id;
}

bool GattClientManager::PopPendingById(uint16_t connectHandle, uint32_t id, PendingClientRequest &out)
{
    std::lock_guard<std::mutex> lock(pendingMutex_);
    for (auto it = pendingRequests_.begin(); it != pendingRequests_.end(); ++it) {
        if (it->connectHandle != connectHandle || it->id != id) {
            continue;
        }
        out = *it;
        pendingRequests_.erase(it);
        return true;
    }
    return false;
}

bool GattClientManager::PopPendingByAttError(uint16_t connectHandle, uint8_t reqOpcode,
    uint16_t attHandleInError, PendingClientRequest &out)
{
    std::lock_guard<std::mutex> lock(pendingMutex_);
    for (auto it = pendingRequests_.begin(); it != pendingRequests_.end(); ++it) {
        if (!MatchesAttErrorResponse(*it, connectHandle, reqOpcode, attHandleInError)) {
            continue;
        }
        out = *it;
        pendingRequests_.erase(it);
        return true;
    }
    return false;
}

bool GattClientManager::PeekLastPendingForOp(GattOp op, uint16_t connectHandle, PendingClientRequest &out)
{
    std::lock_guard<std::mutex> lock(pendingMutex_);
    for (auto it = pendingRequests_.rbegin(); it != pendingRequests_.rend(); ++it) {
        if (it->connectHandle != connectHandle || it->op != op) {
            continue;
        }
        out = *it;
        return true;
    }
    return false;
}

/* Find the next pending request that matches op/handle/connectHandle. Some
 * operations (NOTIFICATION, WRITE_NO_RESPONSE) are not enqueued, so they
 * simply skip this. */
bool GattClientManager::PopPendingForOp(GattOp op, uint16_t handle, uint16_t connectHandle,
                                        PendingClientRequest &out)
{
    std::lock_guard<std::mutex> lock(pendingMutex_);
    for (auto it = pendingRequests_.begin(); it != pendingRequests_.end(); ++it) {
        const auto &r = *it;
        if (r.connectHandle != connectHandle) {
            continue;
        }
        if (r.op != op) {
            continue;
        }
        if (r.handle != handle && r.op != GattOp::EXCHANGE_MTU &&
            r.op != GattOp::DISCOVER_PRIMARY &&
            r.op != GattOp::DISCOVER_CHARACTERISTICS &&
            r.op != GattOp::WRITE_CHARACTERISTIC_PREP &&
            r.op != GattOp::EXECUTE_WRITE) {
            continue;
        }
        out = r;
        pendingRequests_.erase(it);
        HILOGD("[PENDING] pop op=0x%{public}02x handle=%{public}04x conn=%{public}04x clientIf=%{public}d "
               "depth=%{public}zu",
            out.opCode, out.handle, out.connectHandle, out.clientIf, pendingRequests_.size());
        return true;
    }
    return false;
}

bool GattClientManager::PopFirstPendingForOp(GattOp op, uint16_t connectHandle, PendingClientRequest &out)
{
    std::lock_guard<std::mutex> lock(pendingMutex_);
    for (auto it = pendingRequests_.begin(); it != pendingRequests_.end(); ++it) {
        if (it->connectHandle != connectHandle || it->op != op) {
            continue;
        }
        out = *it;
        pendingRequests_.erase(it);
        HILOGD("[PENDING] pop op=0x%{public}02x handle=%{public}04x conn=%{public}04x clientIf=%{public}d "
               "depth=%{public}zu",
            out.opCode, out.handle, out.connectHandle, out.clientIf, pendingRequests_.size());
        return true;
    }
    return false;
}

bool GattClientManager::PopFirstPending(uint16_t connectHandle, PendingClientRequest &out)
{
    std::lock_guard<std::mutex> lock(pendingMutex_);
    for (auto it = pendingRequests_.begin(); it != pendingRequests_.end(); ++it) {
        if (it->connectHandle != connectHandle) {
            continue;
        }
        out = *it;
        pendingRequests_.erase(it);
        HILOGD("[PENDING] pop (any) op=0x%{public}02x handle=%{public}04x conn=%{public}04x "
               "clientIf=%{public}d depth=%{public}zu",
            out.opCode, out.handle, out.connectHandle, out.clientIf, pendingRequests_.size());
        return true;
    }
    return false;
}

void GattClientManager::DropAllPending(uint16_t connectHandle)
{
    std::lock_guard<std::mutex> lock(pendingMutex_);
    auto it = pendingRequests_.begin();
    while (it != pendingRequests_.end()) {
        if (it->connectHandle == connectHandle) {
            it = pendingRequests_.erase(it);
        } else {
            ++it;
        }
    }
}

void GattClientManager::DropPendingForOps(uint16_t connectHandle, std::initializer_list<GattOp> ops)
{
    std::lock_guard<std::mutex> lock(pendingMutex_);
    auto it = pendingRequests_.begin();
    while (it != pendingRequests_.end()) {
        if (ShouldDropPending(*it, connectHandle, ops)) {
            it = pendingRequests_.erase(it);
        } else {
            ++it;
        }
    }
}

void GattClientManager::NotifyFrameworkConnectFailure(int clientIf, const RawAddress &bda, int status)
{
    /* A failed open reports through open_cb only; firing close_cb for a
     * connection that never opened double-reports to the framework. */
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.open_cb != nullptr) {
        callbacks.open_cb(0, status, clientIf, bda);
    }
}

/* Build a read result and hand it to the framework. `bytes` may be nullptr for
 * error/timeout paths. Clamps to GATT_MAX_ATTR_LEN and checks memcpy_s. */
void GattClientManager::FireReadCharacteristic(uint16_t connectHandle, int status, uint16_t handle,
                                               const uint8_t *bytes, uint16_t len)
{
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.read_characteristic_cb == nullptr) {
        return;
    }
    btgatt_read_params_t p = {};
    p.handle = handle;
    p.value_type = 0;
    p.status = static_cast<uint8_t>(status);
    uint16_t copyLen = (len <= GATT_MAX_ATTR_LEN) ? len : GATT_MAX_ATTR_LEN;
    p.value.len = copyLen;
    if (bytes != nullptr && copyLen > 0 &&
        memcpy_s(p.value.value, GATT_MAX_ATTR_LEN, bytes, copyLen) != EOK) {
        HILOGE("[READ_CB] characteristic copy failed len=%{public}u", copyLen);
        return;
    }
    callbacks.read_characteristic_cb(connectHandle, status, &p);
}

void GattClientManager::FireReadDescriptor(uint16_t connectHandle, int status, uint16_t handle,
                                           const uint8_t *bytes, uint16_t len)
{
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.read_descriptor_cb == nullptr) {
        return;
    }
    btgatt_read_params_t p = {};
    p.handle = handle;
    p.value_type = 0;
    p.status = static_cast<uint8_t>(status);
    uint16_t copyLen = (len <= GATT_MAX_ATTR_LEN) ? len : GATT_MAX_ATTR_LEN;
    p.value.len = copyLen;
    if (bytes != nullptr && copyLen > 0 &&
        memcpy_s(p.value.value, GATT_MAX_ATTR_LEN, bytes, copyLen) != EOK) {
        HILOGE("[READ_CB] descriptor copy failed len=%{public}u", copyLen);
        return;
    }
    callbacks.read_descriptor_cb(connectHandle, status, p);
}

void GattClientManager::FireWriteCharacteristic(uint16_t connectHandle, int status, uint16_t handle,
                                                uint64_t timeStamp)
{
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.write_characteristic_cb == nullptr) {
        return;
    }
    btgatt_rsp_params_t rsp = {};
    rsp.timeStamp = timeStamp;
    callbacks.write_characteristic_cb(connectHandle, status, handle, rsp);
}

void GattClientManager::FireWriteDescriptor(uint16_t connectHandle, int status, uint16_t handle)
{
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.write_descriptor_cb != nullptr) {
        callbacks.write_descriptor_cb(connectHandle, status, handle);
    }
}

void GattClientManager::FireExecuteWrite(uint16_t connectHandle, int status)
{
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.execute_write_cb != nullptr) {
        callbacks.execute_write_cb(connectHandle, status);
    }
}

namespace {

bool IsSecurityErrorCode(uint8_t errorCode)
{
    return errorCode == ATT_INSUFFICIENT_ENCRYPTION || errorCode == ATT_INSUFFICIENT_AUTHENTICATION;
}

bool IsDiscoveryOp(GattOp op)
{
    switch (op) {
        case GattOp::DISCOVER_PRIMARY:
        case GattOp::DISCOVER_BY_UUID:
        case GattOp::FIND_INCLUDED:
        case GattOp::DISCOVER_CHARACTERISTICS:
        case GattOp::DISCOVER_DESCRIPTORS:
            return true;
        default:
            return false;
    }
}

bool ComputeSecurityTarget(uint8_t errorCode, GAP_LeSecurityStatus current, GAP_LeSecurityStatus &target)
{
    if (errorCode == ATT_INSUFFICIENT_ENCRYPTION) {
        if (current >= GAP_LE_UNAUTHENTICATED_ENCRYPTION) {
            return false;
        }
        target = GAP_LE_UNAUTHENTICATED_ENCRYPTION;
        return true;
    }
    if (errorCode == ATT_INSUFFICIENT_AUTHENTICATION) {
        if (current == GAP_LE_NO_ENCRYPTION) {
            target = GAP_LE_UNAUTHENTICATED_ENCRYPTION;
        } else if (current == GAP_LE_UNAUTHENTICATED_ENCRYPTION) {
            target = GAP_LE_AUTHENTICATED_ENCRYPTION;
        } else {
            return false;
        }
        return true;
    }
    return false;
}

void *ContextFromToken(uint32_t token)
{
    return reinterpret_cast<void *>(static_cast<uintptr_t>(token));
}

uint32_t TokenFromContext(void *context)
{
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(context));
}

void OnLeSecurityResult(const BtAddr *addr, uint8_t result, GAP_LeSecurityStatus status, void *context)
{
    (void)addr;
    GattClientManager::GetInstance().HandleLeSecurityResult(
        TokenFromContext(context), addr, result, static_cast<uint8_t>(status));
}

}  // namespace

bool GattClientManager::TryDeferForSecurityRetry(
    uint16_t connectHandle, uint8_t reqOpcode, uint16_t attHandleInError, uint8_t errorCode)
{
    if (!IsSecurityErrorCode(errorCode)) {
        return false;
    }

    uint32_t token = 0;
    uint32_t pendingId = 0;
    {
        std::lock_guard<std::mutex> secLock(securityRetryMutex_);
        std::lock_guard<std::mutex> pendLock(pendingMutex_);
        auto it = std::find_if(pendingRequests_.begin(), pendingRequests_.end(),
            [connectHandle, reqOpcode, attHandleInError](const PendingClientRequest &req) {
                /* EXECUTE_WRITE carries no flag to replay with; let its error
                 * dispatch directly instead of a doomed security cycle. */
                return MatchesAttErrorResponse(req, connectHandle, reqOpcode, attHandleInError) &&
                       req.retryCount == 0 && !IsDiscoveryOp(req.op) && req.op != GattOp::WRITE_CCCD_INTERNAL &&
                       req.op != GattOp::EXECUTE_WRITE;
            });
        if (it == pendingRequests_.end()) {
            return false;
        }
        PendingClientRequest req = *it;
        pendingRequests_.erase(it);
        req.retryCount++;
        req.awaitingSecurity = false;
        token = nextSecurityToken_++;
        if (token == 0) {
            token = nextSecurityToken_++;
        }
        pendingId = req.id;
        SecurityRetryContext ctx = {};
        ctx.connectHandle = connectHandle;
        ctx.pendingId = pendingId;
        ctx.token = token;
        ctx.errorCode = errorCode;
        ctx.request = req;
        securityRetries_[token] = ctx;
    }
    HILOGI("[SEC_RETRY] defer conn=%{public}04x opcode=0x%{public}02x err=0x%{public}02x "
           "id=%{public}u token=%{public}u",
        connectHandle, reqOpcode, errorCode, pendingId, token);
    StartSecurityRetry(token);
    return true;
}

bool GattClientManager::LoadSecurityRetryContext(uint32_t token, SecurityRetryContext &ctx)
{
    std::lock_guard<std::mutex> lock(securityRetryMutex_);
    auto it = securityRetries_.find(token);
    if (it == securityRetries_.end()) {
        return false;
    }
    ctx = it->second;
    return true;
}

void GattClientManager::EraseSecurityRetry(uint32_t token)
{
    std::lock_guard<std::mutex> lock(securityRetryMutex_);
    securityRetries_.erase(token);
}

void GattClientManager::UpdateSecurityRetryTarget(uint32_t token, uint8_t targetStatus)
{
    std::lock_guard<std::mutex> lock(securityRetryMutex_);
    auto it = securityRetries_.find(token);
    if (it != securityRetries_.end()) {
        it->second.targetStatus = targetStatus;
    }
}

void GattClientManager::HandleSecurityRequestFailure(uint32_t token, const SecurityRetryContext &ctx, int ret)
{
    // Design debt (P2): align -EBUSY semantics for security flows owned outside GATT.
    // The low-cost compromise below only coalesces GATT-originated retries. A third
    // GapLeSecurityCallback slot is still needed to observe encryptionComplete from
    // BleSecurity/other owners and replay after those external flows finish.
    if (ret == GAP_ERR_INVAL_STATE && HasActiveSecurityRetry(ctx.connectHandle, token)) {
        HILOGI("[SEC_RETRY] busy, coalesce conn=%{public}04x token=%{public}u", ctx.connectHandle, token);
        std::lock_guard<std::mutex> lock(securityRetryMutex_);
        securityRetries_.erase(token);
        deferredSecurityRetries_[ctx.connectHandle].push_back(ctx);
        return;
    }
    SecurityRetryContext failed = {};
    bool stillPending = false;
    {
        std::lock_guard<std::mutex> lock(securityRetryMutex_);
        auto it = securityRetries_.find(token);
        if (it != securityRetries_.end() && it->second.token == token) {
            failed = it->second;
            securityRetries_.erase(it);
            stillPending = true;
        }
    }
    if (stillPending) {
        HILOGW("[SEC_RETRY] LeRequestSecurity failed conn=%{public}04x ret=%{public}d", ctx.connectHandle, ret);
        FailRetryAndDrain(failed);
    }
}

void GattClientManager::StartSecurityRetry(uint32_t token)
{
    SecurityRetryContext ctx = {};
    if (!LoadSecurityRetryContext(token, ctx)) {
        return;
    }

    BtAddr localAddr = {};
    BtAddr peerAddr = {};
    if (BTM_GetLeConnectionAddress(ctx.connectHandle, &localAddr, &peerAddr) != BT_SUCCESS) {
        HILOGW("[SEC_RETRY] resolve addr failed conn=%{public}04x", ctx.connectHandle);
        EraseSecurityRetry(token);
        FailRetryAndDrain(ctx);
        return;
    }

    GAP_LeSecurityStatus current = GAP_LE_NO_ENCRYPTION;
    uint8_t keySize = 0;
    GAP_LeSecurityStatus target = GAP_LE_NO_ENCRYPTION;
    bool needUpgrade = (GAPIF_LeGetSecurityStatus(&peerAddr, &current, &keySize) == BT_SUCCESS) &&
                       ComputeSecurityTarget(ctx.errorCode, current, target);
    if (!needUpgrade) {
        HILOGW("[SEC_RETRY] security already sufficient or unsupported conn=%{public}04x err=0x%{public}02x",
            ctx.connectHandle, ctx.errorCode);
        EraseSecurityRetry(token);
        FailRetryAndDrain(ctx);
        return;
    }
    ctx.targetStatus = static_cast<uint8_t>(target);
    UpdateSecurityRetryTarget(token, ctx.targetStatus);

    int ret = GAPIF_LeRequestSecurity(&peerAddr, target, OnLeSecurityResult, ContextFromToken(token));
    if (ret != BT_SUCCESS) {
        HandleSecurityRequestFailure(token, ctx, ret);
    }
}

bool GattClientManager::HasActiveSecurityRetry(uint16_t connectHandle, uint32_t excludingToken)
{
    std::lock_guard<std::mutex> lock(securityRetryMutex_);
    for (const auto &item : securityRetries_) {
        if (item.second.connectHandle == connectHandle && item.first != excludingToken) {
            return true;
        }
    }
    return false;
}

void GattClientManager::FailRetryAndDrain(const SecurityRetryContext &ctx)
{
    FailSecurityRetry(ctx);
    DrainDeferredSecurityRetries(ctx.connectHandle, false);
}

void GattClientManager::DrainDeferredSecurityRetries(uint16_t connectHandle, bool securitySucceeded)
{
    std::vector<SecurityRetryContext> deferred;
    {
        std::lock_guard<std::mutex> lock(securityRetryMutex_);
        auto it = deferredSecurityRetries_.find(connectHandle);
        if (it == deferredSecurityRetries_.end()) {
            return;
        }
        deferred = std::move(it->second);
        deferredSecurityRetries_.erase(it);
    }

    for (auto &ctx : deferred) {
        if (!securitySucceeded) {
            FailSecurityRetry(ctx);
            continue;
        }
        BtAddr localAddr = {};
        BtAddr peerAddr = {};
        if (BTM_GetLeConnectionAddress(connectHandle, &localAddr, &peerAddr) != BT_SUCCESS) {
            FailSecurityRetry(ctx);
            continue;
        }
        GAP_LeSecurityStatus current = GAP_LE_NO_ENCRYPTION;
        uint8_t keySize = 0;
        if (GAPIF_LeGetSecurityStatus(&peerAddr, &current, &keySize) != BT_SUCCESS) {
            FailSecurityRetry(ctx);
            continue;
        }
        if (current >= static_cast<GAP_LeSecurityStatus>(ctx.targetStatus)) {
            ReplayPending(ctx);
            continue;
        }
        GAP_LeSecurityStatus target = GAP_LE_NO_ENCRYPTION;
        if (!ComputeSecurityTarget(ctx.errorCode, current, target)) {
            FailSecurityRetry(ctx);
            continue;
        }
        ctx.targetStatus = static_cast<uint8_t>(target);
        {
            std::lock_guard<std::mutex> lock(securityRetryMutex_);
            securityRetries_[ctx.token] = ctx;
        }
        StartSecurityRetry(ctx.token);
    }
}

void GattClientManager::HandleLeSecurityResult(uint32_t token, const BtAddr *addr, uint8_t result, uint8_t status)
{
    (void)addr;
    SecurityRetryContext ctx = {};
    {
        std::lock_guard<std::mutex> lock(securityRetryMutex_);
        auto it = securityRetries_.find(token);
        if (it == securityRetries_.end() || it->second.token != token) {
            return;
        }
        ctx = it->second;
        securityRetries_.erase(it);
    }
    if (result != GAP_STATUS_SUCCESS || status < ctx.targetStatus) {
        HILOGW("[SEC_RETRY] security failed conn=%{public}04x result=%{public}u status=%{public}u",
            ctx.connectHandle, result, status);
        FailRetryAndDrain(ctx);
        return;
    }
    ReplayPending(ctx);
    DrainDeferredSecurityRetries(ctx.connectHandle, true);
}

bool GattClientManager::ReplayPending(const SecurityRetryContext &ctx)
{
    PendingClientRequest req = ctx.request;
    req.id = ctx.pendingId;
    req.awaitingSecurity = false;
    PushPending(req);

    bool ok = true;
    if (req.opCode == READ_BLOB_REQUEST) {
        ok = (ATT_TryReadBlobRequest(ctx.connectHandle, req.handle, req.offset) == BT_SUCCESS);
    } else {
        switch (req.op) {
            case GattOp::READ_CHARACTERISTIC:
            case GattOp::READ_DESCRIPTOR:
                ok = (ATT_TryReadRequest(ctx.connectHandle, req.handle) == BT_SUCCESS);
                break;
            case GattOp::READ_CHARACTERISTIC_BY_UUID:
                ok = (ATT_TryReadByTypeRequest(ctx.connectHandle, req.sHandle, req.eHandle, &req.uuid) == BT_SUCCESS);
                break;
            case GattOp::WRITE_CHARACTERISTIC:
            case GattOp::WRITE_DESCRIPTOR: {
                /* Same zero-length rule as the live-entry paths (S10): an empty
                 * value is a legal zero-length write, not a build failure. */
                Buffer *buf = req.value.empty() ? BufferMalloc(0) : BuildBuffer(req.value);
                if (buf == nullptr) {
                    ok = false;
                    break;
                }
                ok = (ATT_TryWriteRequest(ctx.connectHandle, req.handle, buf) == BT_SUCCESS);
                BufferFree(buf);
                break;
            }
            /* A security-deferred long-write chunk re-sends at the confirmed
             * offset carried by the pending request. */
            case GattOp::WRITE_CHARACTERISTIC_PREP:
                ok = (SendPrepareWriteChunk(ctx.connectHandle, req.handle, req.value, req.offset) != 0);
                break;
            default:
                ok = false;
                break;
        }
    }
    if (!ok) {
        HILOGW("[SEC_RETRY] replay failed op=%{public}u id=%{public}u", static_cast<uint8_t>(req.op), req.id);
        PendingClientRequest dropped = {};
        PopPendingById(ctx.connectHandle, req.id, dropped);
        FirePendingError(req, ctx.errorCode);
    }
    return ok;
}

void GattClientManager::FailSecurityRetry(const SecurityRetryContext &ctx)
{
    if (ctx.request.op != GattOp::NONE) {
        FirePendingError(ctx.request, ctx.errorCode);
    }
}

void GattClientManager::ClearSecurityRetry(uint16_t connectHandle)
{
    std::lock_guard<std::mutex> lock(securityRetryMutex_);
    for (auto it = securityRetries_.begin(); it != securityRetries_.end();) {
        if (it->second.connectHandle == connectHandle) {
            it = securityRetries_.erase(it);
        } else {
            ++it;
        }
    }
    deferredSecurityRetries_.erase(connectHandle);
}

void GattClientManager::FirePendingError(const PendingClientRequest &req, int status)
{
    uint16_t handle = req.handle;
    if (req.op == GattOp::READ_CHARACTERISTIC_BY_UUID) {
        FireReadCharacteristic(req.connectHandle, status, handle, nullptr, 0);
    } else if (req.op == GattOp::READ_CHARACTERISTIC) {
        ClearLongReads(req.connectHandle);
        FireReadCharacteristic(req.connectHandle, status, handle, nullptr, 0);
    } else if (req.op == GattOp::READ_DESCRIPTOR) {
        ClearLongReads(req.connectHandle);
        FireReadDescriptor(req.connectHandle, status, handle, nullptr, 0);
    } else if (req.op == GattOp::WRITE_CHARACTERISTIC) {
        FireWriteCharacteristic(req.connectHandle, status, handle, 0);
    } else if (req.op == GattOp::WRITE_CHARACTERISTIC_PREP) {
        /* A long-write chunk failed mid-segmentation: fail the whole write. */
        FireWriteCharacteristic(req.connectHandle, status, handle, 0);
    } else if (req.op == GattOp::WRITE_DESCRIPTOR) {
        FireWriteDescriptor(req.connectHandle, status, handle);
    } else if (req.op == GattOp::EXECUTE_WRITE) {
        /* A real handle marks an Execute Write auto-chained by a long write:
         * its failure completes the write callback, not execute_write_cb. */
        if (req.handle != GATT_INVALID_HANDLE_VALUE) {
            FireWriteCharacteristic(req.connectHandle, status, req.handle, 0);
        } else {
            FireExecuteWrite(req.connectHandle, status);
        }
    } else if (req.op == GattOp::EXCHANGE_MTU) {
        const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
        if (callbacks.configure_mtu_cb != nullptr) {
            callbacks.configure_mtu_cb(req.connectHandle, status, LookupClientMtu(req.clientIf));
        }
    }
}

uint16_t GattClientManager::LookupConnectionMtu(uint16_t connectHandle)
{
    std::lock_guard<std::mutex> lock(ctxMutex_);
    auto it = connMtu_.find(connectHandle);
    return (it != connMtu_.end()) ? it->second : GATT_DEFAULT_MTU;
}

/* Continue a long read with a Read Blob at the current offset. Returns false
 * when the append was rejected (nothing sent). */
bool GattClientManager::ContinueLongRead(uint16_t connectHandle, const PendingClientRequest &req,
                                         uint16_t handle, const uint8_t *bytes, uint16_t len)
{
    size_t newSize = AppendLongRead(connectHandle, handle, bytes, len, GATT_MAX_ATTR_LEN);
    if (newSize == 0) {
        return false;
    }
    uint16_t offset = static_cast<uint16_t>(newSize);
    HILOGI("[READ_RSP] long-read continue blob handle=%{public}04x offset=%{public}u", handle, offset);
    PendingClientRequest cont = req;
    cont.handle = handle;
    cont.opCode = READ_BLOB_REQUEST;
    cont.offset = offset;
    cont.retryCount = 0;
    cont.awaitingSecurity = false;
    PushPending(std::move(cont));
    ATT_ReadBlobRequest(connectHandle, handle, offset);
    return true;
}

/* Delegates to shared GattMakeBtAddr (Server Connect / Phy use the same path). */
bool GattClientManager::MakeBtAddr(const RawAddress &bdAddr, BtAddr &addr)
{
    return GattMakeBtAddr(bdAddr, addr, nullptr);
}

void GattClientManager::FillConnectParams(int transport, AttConnect &connParam)
{
    if (transport == BT_TRANSPORT_LE) {
        connParam.leConnParaVar.connIntervalMin = LE_CONN_INTERVAL_MIN;
        connParam.leConnParaVar.connIntervalMax = LE_CONN_INTERVAL_MAX;
        connParam.leConnParaVar.connLatency = LE_CONN_LATENCY_DEFAULT;
        connParam.leConnParaVar.supervisionTimeout = LE_CONN_SUPERVISION_TIMEOUT;
        HILOGI("[CONNECT] LE params: int=[%{public}04x..%{public}04x] lat=%{public}u supTo=%{public}04x",
            connParam.leConnParaVar.connIntervalMin, connParam.leConnParaVar.connIntervalMax,
            connParam.leConnParaVar.connLatency, connParam.leConnParaVar.supervisionTimeout);
    } else {
        connParam.bredrConnParaVar.mtu = GATT_BREDR_DEFAULT_MTU;
        connParam.bredrConnParaVar.mode = 0;
        connParam.bredrConnParaVar.flushTimeout = BREDR_FLUSH_TIMEOUT;
        HILOGI("[CONNECT] BR/EDR params: mtu=%{public}u mode=%{public}u flushTo=%{public}04x",
            connParam.bredrConnParaVar.mtu, connParam.bredrConnParaVar.mode,
            connParam.bredrConnParaVar.flushTimeout);
    }
}

int GattClientManager::MapLeConnection(uint16_t connectHandle, const RawAddress &bda)
{
    int clientIf = 0;
    std::lock_guard<std::mutex> lock(ctxMutex_);
    for (auto &kv : clientContexts_) {
        if (kv.second.bdAddr == bda && kv.second.transport == BT_TRANSPORT_LE &&
            kv.second.connectHandle == 0) {
            kv.second.connectHandle = connectHandle;
            handleToClientIf_[connectHandle] = kv.first;
            clientIf = kv.first;
            break;
        }
    }
    return clientIf;
}

int GattClientManager::MapBredrConnection(uint16_t connectHandle, const RawAddress &bda, uint16_t mtu)
{
    int clientIf = 0;
    {
        std::lock_guard<std::mutex> lock(ctxMutex_);
        for (auto &kv : clientContexts_) {
            if (kv.second.bdAddr == bda && kv.second.transport == BT_TRANSPORT_BR_EDR &&
                kv.second.connectHandle == 0) {
                kv.second.connectHandle = connectHandle;
                handleToClientIf_[connectHandle] = kv.first;
                clientIf = kv.first;
                break;
            }
        }
    }
    {
        std::lock_guard<std::mutex> lock(ctxMutex_);
        connMtu_[connectHandle] = mtu > 0 ? mtu : GATT_DEFAULT_MTU;
    }
    return clientIf;
}

void GattClientManager::UnmapConnection(uint16_t connectHandle, int &clientIf, RawAddress &bda)
{
    std::lock_guard<std::mutex> lock(ctxMutex_);
    auto it = handleToClientIf_.find(connectHandle);
    if (it != handleToClientIf_.end()) {
        clientIf = it->second;
        auto cit = clientContexts_.find(clientIf);
        if (cit != clientContexts_.end()) {
            /* A stale disconnect of a reused handle must not clear the client's
             * current mapping: only unmap when this handle is still the live one. */
            if (cit->second.connectHandle != connectHandle) {
                clientIf = 0;
            } else {
                bda = cit->second.bdAddr;
                cit->second.connectHandle = 0;
            }
        }
        handleToClientIf_.erase(it);
    }
    connMtu_.erase(connectHandle);
}

void GattClientManager::UpdateConnectionMtu(uint16_t connectHandle, uint16_t mtu)
{
    std::lock_guard<std::mutex> lock(ctxMutex_);
    connMtu_[connectHandle] = mtu;
}

void GattClientManager::EraseConnectionMtu(uint16_t connectHandle)
{
    std::lock_guard<std::mutex> lock(ctxMutex_);
    connMtu_.erase(connectHandle);
}

uint16_t GattClientManager::FindConnectionHandleByAddr(const RawAddress &bda)
{
    uint16_t connId = 0;
    std::lock_guard<std::mutex> lock(ctxMutex_);
    for (auto &kv : handleToClientIf_) {
        auto cit = clientContexts_.find(kv.second);
        if (cit != clientContexts_.end() && cit->second.bdAddr == bda) {
            connId = kv.first;
            break;
        }
    }
    return connId;
}

int GattClientManager::FindClientIfByAddr(const RawAddress &bda, int transport)
{
    int clientIf = 0;
    std::lock_guard<std::mutex> lock(ctxMutex_);
    for (auto &kv : clientContexts_) {
        if (kv.second.bdAddr == bda && kv.second.transport == transport) {
            clientIf = kv.first;
            break;
        }
    }
    return clientIf;
}

RawAddress GattClientManager::GetBdAddrForClientIf(int clientIf)
{
    std::lock_guard<std::mutex> lock(ctxMutex_);
    auto it = clientContexts_.find(clientIf);
    if (it != clientContexts_.end()) {
        return it->second.bdAddr;
    }
    return RawAddress{};
}

/* Client interface id ceiling: wraps to 1 and skips ids still registered, so a
 * long-lived process cannot overwrite a live client after wrap-around. */
constexpr uint32_t GATT_CLIENT_IF_MAX = 0xF8;

int GattClientManager::AllocateClientContext()
{
    std::lock_guard<std::mutex> lock(ctxMutex_);
    /* Bounded probe: with every slot live the unbounded loop would spin here
     * forever holding ctxMutex_; give up after one full sweep instead. */
    uint32_t probe = 0;
    uint32_t clientIf = nextClientIf_++;
    if (nextClientIf_ > GATT_CLIENT_IF_MAX) {
        nextClientIf_ = 1;
    }
    while (clientContexts_.find(static_cast<int>(clientIf)) != clientContexts_.end()) {
        if (++probe >= GATT_CLIENT_IF_MAX) {
            HILOGE("[ALLOC] clientIf exhausted");
            return 0;
        }
        clientIf = nextClientIf_++;
        if (nextClientIf_ > GATT_CLIENT_IF_MAX) {
            nextClientIf_ = 1;
        }
    }
    ClientContext ctx = {};
    ctx.connectHandle = 0;
    clientContexts_[static_cast<int>(clientIf)] = std::move(ctx);
    return static_cast<int>(clientIf);
}

bool GattClientManager::ReleaseClientContext(int clientIf, uint16_t &connectHandle,
                                             RawAddress &bda, bool &stillInUse)
{
    std::lock_guard<std::mutex> lock(ctxMutex_);
    auto it = clientContexts_.find(clientIf);
    if (it == clientContexts_.end()) {
        return false;
    }
    connectHandle = it->second.connectHandle;
    bda = it->second.bdAddr;
    clientContexts_.erase(it);
    if (connectHandle != 0) {
        for (const auto &kv : clientContexts_) {
            if (kv.second.connectHandle == connectHandle) {
                stillInUse = true;
                break;
            }
        }
        if (!stillInUse) {
            handleToClientIf_.erase(connectHandle);
        }
    }
    return true;
}

bool GattClientManager::AssignClientContext(int clientIf, const RawAddress &bdAddr, int transport)
{
    std::lock_guard<std::mutex> lock(ctxMutex_);
    auto it = clientContexts_.find(clientIf);
    if (it == clientContexts_.end()) {
        HILOGE("[CONNECT] unknown clientIf=%{public}d (was Register called?)", clientIf);
        return false;
    }
    HILOGI("[CONNECT] previous connHandle=%{public}04x, reset to 0", it->second.connectHandle);
    it->second.bdAddr = bdAddr;
    it->second.transport = transport;
    it->second.connectHandle = 0;
    return true;
}

uint16_t GattClientManager::ConnectHandleForClientIf(int clientIf)
{
    std::lock_guard<std::mutex> lock(ctxMutex_);
    auto it = clientContexts_.find(clientIf);
    if (it != clientContexts_.end()) {
        return it->second.connectHandle;
    }
    return 0;
}

/* ===================== Public btgatt_client_interface_t ===================== */

bt_status_t GattClientManager::Register(const ::bluetooth::Uuid &uuid, bool eattSupport)
{
    if (eattSupport) {
        HILOGW("[REGISTER] EATT not supported (BT5.0), rejecting");
        return BT_STATUS_UNSUPPORTED;
    }
    HILOGI("[REGISTER] enter uuid=%{public}s eatt=%{public}d",
        uuid.ToString().c_str(), eattSupport);
    const btgatt_client_callbacks_t gate = BtifGetGattClientCallbacksSnapshot();
    if (gate.register_client_cb == nullptr) {
        HILOGE("[REGISTER] client callbacks not registered");
        return BT_STATUS_UNHANDLED;
    }
    RegisterAttClientCallbacks();
    RegisterGapConnCallback();
    RegisterBtmAclCallbacks();
    int clientIf = AllocateClientContext();
    if (clientIf == 0) {
        /* Id space exhausted: report the failure instead of registering id 0. */
        const btgatt_client_callbacks_t failCallbacks = BtifGetGattClientCallbacksSnapshot();
        if (failCallbacks.register_client_cb != nullptr) {
            failCallbacks.register_client_cb(BT_STATUS_FAIL, 0, uuid);
        }
        return BT_STATUS_FAIL;
    }
    HILOGI("[REGISTER] assigned clientIf=%{public}d, fire register_client_cb", clientIf);
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.register_client_cb != nullptr) {
        callbacks.register_client_cb(0, clientIf, uuid);
    }
    HILOGI("[REGISTER] exit success clientIf=%{public}d", clientIf);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::Unregister(int clientIf)
{
    HILOGI("[UNREGISTER] enter clientIf=%{public}d", clientIf);
    uint16_t connectHandle = 0;
    RawAddress bda;
    bool stillInUse = false;
    if (!ReleaseClientContext(clientIf, connectHandle, bda, stillInUse)) {
        HILOGW("[UNREGISTER] clientIf=%{public}d not found", clientIf);
        return BT_STATUS_SUCCESS;
    }
    HILOGI("[UNREGISTER] clientIf=%{public}d connHandle=%{public}04x stillInUse=%{public}d",
        clientIf, connectHandle, stillInUse);
    if (connectHandle != 0 && !stillInUse) {
        ATT_DisconnectReq(connectHandle);
        DropAllPending(connectHandle);
        ClearLongReads(connectHandle);
        GattClientDiscovery::GetInstance().ClearDiscoveryState(connectHandle);
        GattClientDiscovery::GetInstance().ClearDiscoveryContext(connectHandle);
        EraseConnectionMtu(connectHandle);
        if (!bda.IsEmpty()) {
            ClearPendingReadPhy(bda);
        }
    }
    HILOGI("[UNREGISTER] exit clientIf=%{public}d", clientIf);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::Connect(int clientIf, const RawAddress &bdAddr,
                                       bool isDirect, int transport, bool opportunistic,
                                       int initiatingPhys)
{
    (void)opportunistic;
    (void)initiatingPhys;
    const char *transportStr = (transport == BT_TRANSPORT_LE) ? "LE" :
                                (transport == BT_TRANSPORT_BR_EDR) ? "BR/EDR" : "INVALID";
    HILOGI("[CONNECT] enter clientIf=%{public}d addr=%{public}s transport=%{public}s(%{public}d) direct=%{public}d",
        clientIf, BtLogAnonAddr(bdAddr.ToString()).c_str(), transportStr, transport, isDirect);

    if (transport != BT_TRANSPORT_LE && transport != BT_TRANSPORT_BR_EDR) {
        HILOGW("[CONNECT] bad transport=%{public}d", transport);
        return BT_STATUS_PARM_INVALID;
    }

    RegisterAttClientCallbacks();
    RegisterGapConnCallback();

    if (!AssignClientContext(clientIf, bdAddr, transport)) {
        return BT_STATUS_PARM_INVALID;
    }

    AttConnect connParam = {};
    FillConnectParams(transport, connParam);

    BtAddr addr = {};
    if (!MakeBtAddr(bdAddr, addr)) {
        HILOGE("[CONNECT] failed to copy device address");
        return BT_STATUS_PARM_INVALID;
    }
    HILOGI("[CONNECT] ATT_ConnectReq transport=%{public}d addrType=%{public}u -> wait AttLeConnect callback",
        transport, addr.type);
    ATT_ConnectReq(static_cast<uint8_t>(transport), &connParam, &addr, nullptr);
    HILOGI("[CONNECT] ATT_ConnectReq returned, pending AttLeConnect...");
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::Disconnect(int clientIf, const RawAddress &bdAddr, int connId)
{
    (void)bdAddr;
    HILOGI("[DISCONNECT] enter clientIf=%{public}d connId=%{public}d",
        clientIf, connId);
    uint16_t connectHandle = static_cast<uint16_t>(connId);
    if (connectHandle == 0) {
        connectHandle = ConnectHandleForClientIf(clientIf);
    }
    if (connectHandle != 0) {
        HILOGI("[DISCONNECT] ATT_DisconnectReq connHandle=%{public}04x", connectHandle);
        ATT_DisconnectReq(connectHandle);
        return BT_STATUS_SUCCESS;
    }
    HILOGW("[DISCONNECT] no active conn for clientIf=%{public}d", clientIf);
    return BT_STATUS_FAIL;
}

bt_status_t GattClientManager::ReadCharacteristic(int connId, uint16_t handle, int authReq)
{
    HILOGI("[READ_CHAR] enter connId=%{public}d handle=%{public}04x authReq=%{public}d",
        connId, handle, authReq);
    PendingClientRequest req = {};
    req.op = GattOp::READ_CHARACTERISTIC;
    req.clientIf = ClientIfForHandle(static_cast<uint16_t>(connId));
    req.connectHandle = static_cast<uint16_t>(connId);
    req.handle = handle;
    req.authReq = static_cast<uint8_t>(authReq);
    PushPending(std::move(req));
    ATT_ReadRequest(static_cast<uint16_t>(connId), handle);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::ReadUsingCharUuid(int connId, const ::bluetooth::Uuid &uuid,
                                                 uint16_t sHandle, uint16_t eHandle, int authReq)
{
    HILOGI("[READ_BY_UUID] enter connId=%{public}d uuid=%{public}s range=[%{public}04x..%{public}04x]",
        connId, uuid.ToString().c_str(), sHandle, eHandle);
    BtUuid btUuid = {};
    if (uuid.Is16Bit()) {
        btUuid.type = BT_UUID_16;
        btUuid.uuid16 = uuid.As16Bit();
        HILOGD("[READ_BY_UUID] ATT_ReadByTypeRequest uuid16=%{public}04x", btUuid.uuid16);
    } else {
        btUuid.type = BT_UUID_128;
        /* ATT carries 128-bit UUIDs least-significant byte first and the stack
         * copies uuid128 verbatim onto the wire, so convert to little-endian. */
        const auto le = uuid.To128BitLE();
        for (size_t i = 0; i < ::bluetooth::Uuid::kNumBytes128; ++i) {
            btUuid.uuid128[i] = le[i];
        }
        HILOGD("[READ_BY_UUID] ATT_ReadByTypeRequest uuid128");
    }
    PendingClientRequest req = {};
    req.op = GattOp::READ_CHARACTERISTIC_BY_UUID;
    req.clientIf = ClientIfForHandle(static_cast<uint16_t>(connId));
    req.connectHandle = static_cast<uint16_t>(connId);
    req.handle = GATT_INVALID_HANDLE_VALUE;
    req.uuid = btUuid;
    req.sHandle = sHandle;
    req.eHandle = eHandle;
    req.authReq = static_cast<uint8_t>(authReq);
    PushPending(std::move(req));
    ATT_ReadByTypeRequest(static_cast<uint16_t>(connId), sHandle, eHandle, &btUuid);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::SendLongWrite(uint16_t connId, uint16_t handle,
                                             const std::vector<uint8_t> &value, PendingClientRequest req)
{
    /* Ceiling is GATT_MAX_ATTR_LEN (600 octets): the spec cap is 512 (Core
     * v6.0 Vol 3 Part F §3.2.9); the constant keeps historical headroom. */
    if (value.size() > GATT_MAX_ATTR_LEN) {
        HILOGW("[WRITE_CHAR] value len=%{public}zu exceeds the attribute limit %{public}d",
            value.size(), GATT_MAX_ATTR_LEN);
        return BT_STATUS_PARM_INVALID;
    }
    req.op = GattOp::WRITE_CHARACTERISTIC_PREP;
    const uint32_t pendingId = PushPending(req);
    HILOGD("[WRITE_CHAR] long write: prepare/execute segmentation len=%{public}zu", value.size());
    if (SendPrepareWriteChunk(connId, handle, value, 0) == 0) {
        /* First chunk could not be sent: roll the pending entry back so
         * a later response cannot pop it as a stale queue head. */
        PendingClientRequest orphan;
        PopPendingById(connId, pendingId, orphan);
        FireWriteCharacteristic(connId, ATT_UNLIKELY_ERROR, handle, 0);
        return BT_STATUS_NOMEM;
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::WriteCharacteristic(int connId, uint16_t handle, int writeType, int authReq,
                                                   std::vector<uint8_t> value)
{
    /* writeType is the bluedroid value defined in
     * stack/include/adapter/stack/include/gatt_api.h:
     *   GATT_WRITE_NO_RSP = 1, GATT_WRITE = 2, GATT_WRITE_PREPARE = 3
     * (local aliases GATT_WRITE_TYPE_* in gatt_common.h). */
    const char *typeStr = (writeType == GATT_WRITE_TYPE_NO_RSP) ? "NO_RSP" :
                          (writeType == GATT_WRITE_TYPE_WITH_RSP) ? "WRITE" : "OTHER";
    HILOGI("[WRITE_CHAR] enter connId=%{public}d handle=%{public}04x writeType=%{public}s(%{public}d) len=%{public}zu",
        connId, handle, typeStr, writeType, value.size());
    if (writeType != GATT_WRITE_TYPE_NO_RSP && writeType != GATT_WRITE_TYPE_WITH_RSP) {
        /* Only the two bluedroid write types are defined (gatt_api.h); an explicit
         * PREPARE type has no Execute Write consumer in this stack. */
        HILOGW("[WRITE_CHAR] unsupported writeType=%{public}d", writeType);
        return BT_STATUS_PARM_INVALID;
    }
    PendingClientRequest req = {};
    req.clientIf = ClientIfForHandle(static_cast<uint16_t>(connId));
    req.connectHandle = static_cast<uint16_t>(connId);
    req.handle = handle;
    req.value = value;
    req.authReq = static_cast<uint8_t>(authReq);
    if (writeType == GATT_WRITE_TYPE_NO_RSP) {
        return SendWriteNoRsp(static_cast<uint16_t>(connId), handle, value);
    }
    return SendWriteWithRsp(static_cast<uint16_t>(connId), handle, value, req);
}

bt_status_t GattClientManager::SendWriteNoRsp(uint16_t connId, uint16_t handle,
                                              const std::vector<uint8_t> &value)
{
    /* Mirror the with-response ceiling (GATT_MAX_ATTR_LEN): an over-limit
     * value would be dropped by the peer on the no-response path with no
     * error coming back. */
    if (value.size() > GATT_MAX_ATTR_LEN) {
        HILOGW("[WRITE_CHAR] value len=%{public}zu exceeds the attribute limit %{public}d",
            value.size(), GATT_MAX_ATTR_LEN);
        return BT_STATUS_PARM_INVALID;
    }
    /* An empty value is a legal zero-length write: BufferMalloc(0) yields a
     * valid zero-size buffer that flows to a bare opcode+handle PDU. */
    Buffer *buf = value.empty() ? BufferMalloc(0) : BuildBuffer(value);
    if (buf == nullptr) {
        HILOGW("[WRITE_CHAR] NOMEM connId=%{public}d handle=%{public}04x", connId, handle);
        return BT_STATUS_NOMEM;
    }
    HILOGD("[WRITE_CHAR] ATT_WriteCommand (no-rsp)");
    ATT_WriteCommand(connId, handle, buf);
    BufferFree(buf);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::SendWriteWithRsp(uint16_t connId, uint16_t handle,
                                                const std::vector<uint8_t> &value, PendingClientRequest req)
{
    uint16_t mtu = LookupConnectionMtu(connId);
    /* Long write: a value longer than one Write Request is segmented into
     * Prepare Write chunks closed by an Execute Write (Core v6.0 Vol 3
     * Part F §3.4.6,1, §3.4.6,3). */
    if (mtu > ATT_PREPARE_WRITE_HEADER_LEN &&
        value.size() > static_cast<size_t>(mtu) - ATT_WRITE_REQUEST_HEADER_LEN) {
        return SendLongWrite(connId, handle, value, req);
    }
    Buffer *buf = value.empty() ? BufferMalloc(0) : BuildBuffer(value);
    if (buf == nullptr) {
        HILOGW("[WRITE_CHAR] NOMEM connId=%{public}d handle=%{public}04x", connId, handle);
        return BT_STATUS_NOMEM;
    }
    /* GATT_WRITE_TYPE_WITH_RSP (0x02): send ATT_WriteRequest and wait for the
     * ATT_WRITE_RESPONSE, which completes the framework write callback. */
    req.op = GattOp::WRITE_CHARACTERISTIC;
    PushPending(req);
    HILOGD("[WRITE_CHAR] ATT_WriteRequest enqueued, wait WRITE_RESPONSE");
    ATT_WriteRequest(connId, handle, buf);
    BufferFree(buf);
    return BT_STATUS_SUCCESS;
}

/* Send one Prepare Write chunk of a segmented long write starting at offset;
 * returns the chunk size sent, 0 when the chunk could not be sent. */
uint16_t GattClientManager::SendPrepareWriteChunk(uint16_t connectHandle, uint16_t handle,
                                                  const std::vector<uint8_t> &value, uint16_t offset)
{
    uint16_t mtu = LookupConnectionMtu(connectHandle);
    uint16_t chunkCap = mtu - ATT_PREPARE_WRITE_HEADER_LEN;
    uint16_t chunkLen = static_cast<uint16_t>(
        std::min(static_cast<size_t>(chunkCap), value.size() - offset));
    Buffer *buf = BuildBuffer(std::vector<uint8_t>(value.begin() + offset, value.begin() + offset + chunkLen));
    if (buf == nullptr) {
        HILOGW("[WRITE_CHAR] long write chunk NOMEM offset=%{public}u", offset);
        return 0;
    }
    AttReadBlobReqPrepareWriteValue obj = {handle, offset};
    ATT_PrepareWriteRequest(connectHandle, obj, buf);
    BufferFree(buf);
    return chunkLen;
}

bt_status_t GattClientManager::ExecuteWrite(int connId, int execute)
{
    HILOGI("[EXEC_WRITE] enter connId=%{public}d execute=%{public}d", connId, execute);
    PendingClientRequest req = {};
    req.op = GattOp::EXECUTE_WRITE;
    req.clientIf = ClientIfForHandle(static_cast<uint16_t>(connId));
    req.connectHandle = static_cast<uint16_t>(connId);
    req.handle = GATT_INVALID_HANDLE_VALUE;
    PushPending(std::move(req));
    /* Core v6.0 Vol 3 Part F §3.4.6,3: 0x01 writes all prepared values, 0x00 cancels. */
    ATT_ExecuteWriteRequest(static_cast<uint16_t>(connId), execute ? 0x01 : 0x00);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::ReadDescriptor(int connId, uint16_t handle, int authReq)
{
    HILOGI("[READ_DESC] enter connId=%{public}d handle=%{public}04x", connId, handle);
    PendingClientRequest req = {};
    req.op = GattOp::READ_DESCRIPTOR;
    req.clientIf = ClientIfForHandle(static_cast<uint16_t>(connId));
    req.connectHandle = static_cast<uint16_t>(connId);
    req.handle = handle;
    req.authReq = static_cast<uint8_t>(authReq);
    PushPending(std::move(req));
    ATT_ReadRequest(static_cast<uint16_t>(connId), handle);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::WriteDescriptor(int connId, uint16_t handle, int authReq,
                                               std::vector<uint8_t> value)
{
    HILOGI("[WRITE_DESC] enter connId=%{public}d handle=%{public}04x len=%{public}zu",
        connId, handle, value.size());
    /* Same ceiling as characteristic writes; over-limit is rejected, never sent. */
    if (value.size() > GATT_MAX_ATTR_LEN) {
        HILOGW("[WRITE_DESC] value len=%{public}zu exceeds the attribute limit %{public}d",
            value.size(), GATT_MAX_ATTR_LEN);
        return BT_STATUS_PARM_INVALID;
    }
    Buffer *buf = value.empty() ? BufferMalloc(0) : BuildBuffer(value);
    if (buf == nullptr) {
        HILOGW("[WRITE_DESC] NOMEM");
        return BT_STATUS_NOMEM;
    }
    PendingClientRequest req = {};
    req.op = GattOp::WRITE_DESCRIPTOR;
    req.clientIf = ClientIfForHandle(static_cast<uint16_t>(connId));
    req.connectHandle = static_cast<uint16_t>(connId);
    req.handle = handle;
    req.value = value;
    req.authReq = static_cast<uint8_t>(authReq);
    PushPending(req);
    ATT_WriteRequest(static_cast<uint16_t>(connId), handle, buf);
    BufferFree(buf);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::RegisterForNotification(int clientIf, const RawAddress &bdAddr, uint16_t handle)
{
    (void)bdAddr;
    HILOGI("[NOTIFY_REG] enter clientIf=%{public}d charHandle=%{public}04x", clientIf, handle);
    uint16_t connectHandle = ConnectHandleForClientIf(clientIf);
    if (connectHandle == 0) {
        HILOGW("[NOTIFY_REG] clientIf=%{public}d not connected", clientIf);
        return BT_STATUS_FAIL;
    }
    /* Per bluedroid HAL semantics, register_for_notification only performs local
     * bookkeeping; the CCCD descriptor (0x2902) write is the responsibility of
     * the upper layer (bluetooth/frameworks/inner/src/bluetooth_gatt_client.cpp
     * SetNotifyCharacteristicInner -> WriteDescriptor). We must NOT emit an
     * ATT_WriteRequest here: doing so causes a double write (this stub + the
     * framework), and for indicate-only characteristics the stub hard-coded
     * 0x0001 (notify) which the peer may legitimately reject. */
    HILOGI("[NOTIFY_REG] local registration only, no ATT traffic (CCCD write handled by framework)");
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.register_for_notification_cb != nullptr) {
        callbacks.register_for_notification_cb(connectHandle, 1, BT_STATUS_SUCCESS, handle);
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::DeregisterForNotification(int clientIf, const RawAddress &bdAddr, uint16_t handle)
{
    (void)bdAddr;
    HILOGI("[NOTIFY_DEREG] enter clientIf=%{public}d charHandle=%{public}04x", clientIf, handle);
    uint16_t connectHandle = ConnectHandleForClientIf(clientIf);
    if (connectHandle == 0) {
        HILOGW("[NOTIFY_DEREG] clientIf=%{public}d not connected", clientIf);
        return BT_STATUS_FAIL;
    }
    /* Per bluedroid HAL semantics, deregister_for_notification only performs
     * local bookkeeping; the CCCD descriptor (0x2902) write of 0x0000 is the
     * responsibility of the upper layer (bluetooth/frameworks/inner/src/
     * bluetooth_gatt_client.cpp SetNotifyCharacteristicInner -> WriteDescriptor).
     * Mirror GattClientRegisterForNotification: no ATT traffic, fire the
     * register_for_notification_cb with registered=0. */
    HILOGI("[NOTIFY_DEREG] local deregistration only, no ATT traffic (CCCD clear handled by framework)");
    const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
    if (callbacks.register_for_notification_cb != nullptr) {
        callbacks.register_for_notification_cb(connectHandle, 0, BT_STATUS_SUCCESS, handle);
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::ReadRemoteRssi(int clientIf, const RawAddress &bdAddr)
{
    (void)clientIf;
    HILOGI("[READ_RSSI] enter clientIf=%{public}d addr=%{public}s",
        clientIf, BtLogAnonAddr(bdAddr.ToString()).c_str());
    RegisterBtmAclCallbacks();
    BtAddr addr = {};
    if (!MakeBtAddr(bdAddr, addr)) {
        HILOGE("failed to copy device address");
        return BT_STATUS_FAIL;
    }
    int ret = BTM_ReadRssi(&addr);
    if (ret != BT_SUCCESS) {
        HILOGW("[READ_RSSI] BTM_ReadRssi failed ret=%{public}d", ret);
        const btgatt_client_callbacks_t callbacks = BtifGetGattClientCallbacksSnapshot();
        if (callbacks.read_remote_rssi_cb != nullptr) {
            callbacks.read_remote_rssi_cb(clientIf, bdAddr, 0, ret);
        }
        return BT_STATUS_FAIL;
    }
    HILOGD("[READ_RSSI] BTM_ReadRssi ok, wait GattClientBtmReadRssiCallback");
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::ConfigureMtu(int connId, int mtu)
{
    HILOGI("[MTU_EXCHANGE] enter connId=%{public}d requested_mtu=%{public}d",
        connId, mtu);
    uint16_t sendMtu = static_cast<uint16_t>(mtu);
    if (sendMtu < GATT_DEFAULT_MTU) {
        sendMtu = GATT_DEFAULT_MTU;
    }
    if (sendMtu > GATT_MAX_LE_MTU) {
        sendMtu = GATT_MAX_LE_MTU;
    }
    HILOGI("[MTU_EXCHANGE] ATT_ExchangeMTURequest sendMtu=%{public}u", sendMtu);
    PendingClientRequest req = {};
    req.op = GattOp::EXCHANGE_MTU;
    req.clientIf = ClientIfForHandle(static_cast<uint16_t>(connId));
    req.connectHandle = static_cast<uint16_t>(connId);
    req.handle = GATT_INVALID_HANDLE_VALUE;
    PushPending(std::move(req));
    ATT_ExchangeMTURequest(static_cast<uint16_t>(connId), sendMtu);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClientManager::ConnParameterUpdate(const RawAddress &bdAddr,
                                                   int minInterval, int maxInterval,
                                                   int latency, int timeout,
                                                   uint16_t minCeLen, uint16_t maxCeLen)
{
    HILOGI("[CONN_PARAM] addr=%{public}s int=[%{public}d..%{public}d] lat=%{public}d timeout=%{public}d",
        BtLogAnonAddr(bdAddr.ToString()).c_str(), minInterval, maxInterval, latency, timeout);
    BtAddr addr = {};
    if (!MakeBtAddr(bdAddr, addr)) {
        HILOGE("[CONN_PARAM] failed to copy device address");
        return BT_STATUS_FAIL;
    }
    GapLeConnectionParameter param = {
        static_cast<uint16_t>(minInterval), static_cast<uint16_t>(maxInterval),
        static_cast<uint16_t>(latency), static_cast<uint16_t>(timeout),
        minCeLen, maxCeLen
    };
    int rc = GAPIF_LeConnParamUpdate(&addr, &param);
    HILOGI("[CONN_PARAM] GAPIF_LeConnParamUpdate ret=%{public}d -> wait leConnectionUpdateComplete", rc);
    return (rc == BT_SUCCESS) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

bt_status_t GattClientManager::SetPreferredPhy(const RawAddress &bdAddr, uint8_t txPhy,
                                               uint8_t rxPhy, uint16_t phyOptions)
{
    HILOGI("[SET_PHY] addr=%{public}s tx=%{public}u rx=%{public}u phyOptions=%{public}u",
        BtLogAnonAddr(bdAddr.ToString()).c_str(), txPhy, rxPhy, phyOptions);
    BtAddr addr = {};
    /* Must resolve the same public/random type that GattClientConnect passed to
     * ATT_ConnectReq: GAP_LeSetPhy looks the device up with GapAddrCompare,
     * which rejects a type mismatch (GAP_ERR_INVAL_STATE / -1001). */
    if (!MakeBtAddr(bdAddr, addr)) {
        HILOGE("failed to copy device address");
        return BT_STATUS_FAIL;
    }
    RegisterGapConnCallback();
    int rc = GAPIF_LeSetPhy(&addr, GAP_LE_ALL_PHY_USE_REQUESTED, txPhy, rxPhy, phyOptions);
    HILOGI("[SET_PHY] GAPIF_LeSetPhy ret=%{public}d", rc);
    return (rc == BT_SUCCESS) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

GattClientManager &GattClientManager::GetInstance()
{
    static GattClientManager instance;
    return instance;
}

/* GAP invokes this from the GAP work queue when the LE_Read_PHY_Complete
 * event arrives. Whoever erases the pending entry first owns the alarm and
 * bdaPtr cleanup — both must happen under the same mutex acquisition to
 * guarantee at-most-once delivery. The alarm callback racing with us will
 * block on the mutex and, when unblocked, find an empty map and return. */
void GattClientManager::GapLeReadPhyResultCallback(uint8_t status, const BtAddr *addr,
                                                   uint8_t txPhy, uint8_t rxPhy, void *context)
{
    (void)context;
    if (addr == nullptr) {
        return;
    }
    RawAddress bda(addr->addr);
    GattClientManager &self = GetInstance();
    GattReadPhyCallback cb;
    Alarm *alarm = nullptr;
    RawAddress *bdaPtr = nullptr;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(self.pendingReadPhyMutex_);
        auto it = self.pendingReadPhy_.find(bda);
        if (it != self.pendingReadPhy_.end()) {
            cb = std::move(it->second.cb);
            alarm = it->second.alarm;
            bdaPtr = it->second.bdaPtr;
            self.pendingReadPhy_.erase(it);
            found = true;
        }
    }
    if (found) {
        /* AlarmDelete takes the alarm reactor's item lock, which the timeout
         * callback holds while it waits for pendingReadPhyMutex_. Calling it
         * here (under the mutex) would deadlock the two threads, so clean up
         * only after releasing the mutex. */
        if (alarm != nullptr) {
            AlarmCancel(alarm);
            AlarmDelete(alarm);
        }
        delete bdaPtr;
        HILOGI("[READ_PHY] GAP result addr=%{public}s status=%{public}u tx=%{public}u rx=%{public}u",
            BtLogAnonAddr(bda.ToString()).c_str(), status, txPhy, rxPhy);
        if (cb) {
            cb(txPhy, rxPhy, status);
        }
    } else {
        HILOGW("[READ_PHY] GAP result for %{public}s but no entry (timeout won?)",
            BtLogAnonAddr(bda.ToString()).c_str());
    }
}

/* Watchdog for GattClientManager ReadPhy. Runs on the alarm thread if the
 * controller never produces LE_Read_PHY_Complete. `data` is the heap-allocated
 * RawAddress attached to the alarm, used only as an identity token: the entry
 * is located by comparing bdaPtr values under the lock, never by dereferencing
 * `data`, so a concurrent GAP handler that already erased and is freeing the
 * address cannot cause a use-after-free. Whoever erases the entry first owns
 * the bdaPtr/alarm cleanup and performs it after releasing the mutex. Calling
 * AlarmDelete from the timer callback is safe: ReactorUnregister defers the
 * reactor item and the recursive item lock allows the re-entrant call. */
void GattClientManager::OnReadPhyTimeout(void *data)
{
    if (data == nullptr) {
        return;
    }
    GattReadPhyCallback cb;
    RawAddress bda;
    GattClientManager &self = GetInstance();
    Alarm *alarm = nullptr;
    RawAddress *owned = nullptr;
    bool fired = false;
    {
        std::lock_guard<std::mutex> lock(self.pendingReadPhyMutex_);
        /* Identify our entry by pointer identity, never by dereferencing `data`:
         * a concurrent GAP result handler may already have erased the entry and
         * be waiting (on the reactor barrier) to free the address. */
        for (auto it = self.pendingReadPhy_.begin(); it != self.pendingReadPhy_.end(); ++it) {
            if (it->second.bdaPtr != static_cast<RawAddress *>(data)) {
                continue;
            }
            bda = it->first;
            cb = std::move(it->second.cb);
            alarm = it->second.alarm;
            owned = it->second.bdaPtr;
            self.pendingReadPhy_.erase(it);
            fired = true;
            break;
        }
        /* else: GAP handler already erased and owns bdaPtr. Do not double-free. */
    }
    HILOGW("[READ_PHY] timeout addr=%{public}s fired=%{public}d",
        fired ? BtLogAnonAddr(bda.ToString()).c_str() : "(unknown)", fired);
    if (fired) {
        /* Clean up after releasing the mutex: AlarmDelete takes the reactor item
         * lock held by this callback, and a concurrent GAP handler waiting for
         * the mutex would deadlock. */
        if (alarm != nullptr) {
            AlarmDelete(alarm);
        }
        delete owned;
        if (cb) {
            cb(0, 0, readPhyTimeoutStatus);
        }
    }
}

/* Drop a pending ReadPhy entry for a device and release its alarm/address
 * allocation. Used when the link goes down so the entry cannot leak; the
 * callback is intentionally not invoked (the connection is gone). */
void GattClientManager::ClearPendingReadPhy(const RawAddress &bda)
{
    Alarm *alarm = nullptr;
    RawAddress *bdaPtr = nullptr;
    {
        std::lock_guard<std::mutex> lock(pendingReadPhyMutex_);
        auto it = pendingReadPhy_.find(bda);
        if (it == pendingReadPhy_.end()) {
            return;
        }
        alarm = it->second.alarm;
        bdaPtr = it->second.bdaPtr;
        pendingReadPhy_.erase(it);
    }
    /* See OnReadPhyTimeout: AlarmDelete must not run under the mutex. */
    if (alarm != nullptr) {
        AlarmCancel(alarm);
        AlarmDelete(alarm);
    }
    delete bdaPtr;
}

/* Insert (or replace) the pending ReadPhy entry and arm its watchdog. Returns
 * false when the alarm could not be armed; on failure the entry is removed and
 * alarm/bdaPtr are freed. */
bool GattClientManager::RegisterPendingReadPhy(const RawAddress &bdAddr,
                                               GattReadPhyCallback cb,
                                               Alarm *alarm, RawAddress *bdaPtr)
{
    Alarm *staleAlarm = nullptr;
    RawAddress *staleBda = nullptr;
    bool armFailed = false;
    {
        std::lock_guard<std::mutex> lock(pendingReadPhyMutex_);
        auto it = pendingReadPhy_.find(bdAddr);
        if (it != pendingReadPhy_.end()) {
            HILOGW("[READ_PHY] replacing stale pending entry for %{public}s",
                BtLogAnonAddr(bdAddr.ToString()).c_str());
            staleAlarm = it->second.alarm;
            staleBda = it->second.bdaPtr;
            /* Cancel while holding the lock so the stale watchdog cannot fire
             * against the freshly installed entry. */
            if (staleAlarm != nullptr) {
                AlarmCancel(staleAlarm);
            }
            it->second.cb = cb;
            it->second.alarm = alarm;
            it->second.bdaPtr = bdaPtr;
        } else {
            PendingReadPhy entry;
            entry.cb = cb;
            entry.alarm = alarm;
            entry.bdaPtr = bdaPtr;
            pendingReadPhy_.emplace(bdAddr, std::move(entry));
        }
        /* Arm the watchdog while holding the lock so a concurrent GAP event
         * handler cannot take ownership before the alarm is set. AlarmSet only
         * takes the alarm's own mutex, which the timeout callback releases
         * before acquiring pendingReadPhyMutex_, so it cannot deadlock. */
        if (AlarmSet(alarm, readPhyTimeoutMs, OnReadPhyTimeout, bdaPtr) != 0) {
            HILOGE("[READ_PHY] AlarmSet failed, framework will report failure");
            pendingReadPhy_.erase(bdAddr);
            armFailed = true;
        }
    }
    /* AlarmDelete must not run under the mutex (see OnReadPhyTimeout). */
    if (staleAlarm != nullptr) {
        AlarmDelete(staleAlarm);
        delete staleBda;
    }
    if (armFailed) {
        AlarmDelete(alarm);
        delete bdaPtr;
        return false;
    }
    return true;
}

bt_status_t GattClientManager::ReadPhy(
    const RawAddress &bdAddr,
    GattReadPhyCallback cb)
{
    HILOGI("[READ_PHY] enter addr=%{public}s", BtLogAnonAddr(bdAddr.ToString()).c_str());
    BtAddr addr = {};
    /* Same address type as GattClientConnect: GAP_LeReadPhy uses GapAddrCompare,
     * which rejects a public/random mismatch (GAP_ERR_INVAL_STATE / -1001). */
    if (!MakeBtAddr(bdAddr, addr)) {
        HILOGE("failed to copy device address");
        return BT_STATUS_FAIL;
    }
    RegisterGapConnCallback();

    if (!cb) {
        HILOGW("[READ_PHY] no cb, dropping async completion");
        return BT_STATUS_SUCCESS;
    }

    Alarm *alarm = AlarmCreate("gattRdPhy", false);
    if (alarm == nullptr) {
        HILOGE("[READ_PHY] AlarmCreate failed, framework will report failure");
        return BT_STATUS_FAIL;
    }

    RawAddress *bdaPtr = new (std::nothrow) RawAddress(bdAddr);
    if (bdaPtr == nullptr) {
        HILOGE("[READ_PHY] alloc addr failed, framework will report failure");
        AlarmDelete(alarm);
        return BT_STATUS_FAIL;
    }

    /* Register the pending entry before issuing GAP so a fast completion
     * cannot arrive ahead of the registration and be dropped as unknown. */
    if (!RegisterPendingReadPhy(bdAddr, cb, alarm, bdaPtr)) {
        return BT_STATUS_FAIL;
    }
    int rc = GAPIF_LeReadPhy(&addr);
    if (rc != BT_SUCCESS) {
        /* Do NOT invoke cb here. The framework's ReadPhy() at the application
         * layer detects the FAIL return and calls OnBlePhyRead(0, 0,
         * GATT_FAILURE) itself. Invoking cb here too would deliver a second
         * (inconsistent) callback to the user. */
        HILOGE("[READ_PHY] GAPIF_LeReadPhy ret=%{public}d, framework will report failure", rc);
        ClearPendingReadPhy(bdAddr);
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

}  // namespace bluetooth
}  // namespace OHOS
