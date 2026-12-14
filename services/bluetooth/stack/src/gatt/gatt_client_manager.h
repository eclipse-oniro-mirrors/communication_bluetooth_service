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

#ifndef BTSTACK_GATT_CLIENT_MANAGER_H
#define BTSTACK_GATT_CLIENT_MANAGER_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <initializer_list>
#include <vector>

#include "alarm.h"
#include "att.h"
#include "gatt/gatt_callback.h"
#include "btif/profiles/gatt/gatt_common.h"
#include "hardware/bluetooth.h"
#include "hardware/bt_common_types.h"
#include "types/raw_address.h"
#include "hardware/bt_gatt_client.h"
#include "hardware/bt_gatt_types.h"

namespace OHOS {
namespace bluetooth {

enum class GattOp : uint8_t {
    NONE, EXCHANGE_MTU, DISCOVER_PRIMARY, DISCOVER_BY_UUID, FIND_INCLUDED,
    DISCOVER_CHARACTERISTICS, DISCOVER_DESCRIPTORS, READ_CHARACTERISTIC,
    READ_CHARACTERISTIC_BY_UUID, READ_DESCRIPTOR, WRITE_CHARACTERISTIC,
    WRITE_CHARACTERISTIC_PREP, WRITE_DESCRIPTOR, EXECUTE_WRITE,
    WRITE_CCCD_INTERNAL,
};

struct ClientContext {
    int transport;
    RawAddress bdAddr;
    uint16_t connectHandle;
};

struct PendingClientRequest {
    GattOp op;
    int clientIf;
    uint16_t connectHandle;
    uint16_t handle;
    uint8_t opCode;
    uint32_t id = 0;
    bool isDesc = false;
    std::vector<uint8_t> value;
    BtUuid uuid = {};
    uint16_t sHandle = 0;
    uint16_t eHandle = 0;
    uint16_t offset = 0;
    uint8_t authReq = 0;
    uint8_t retryCount = 0;
    bool awaitingSecurity = false;
};

struct LongReadAccum {
    uint16_t handle = 0;
    std::vector<uint8_t> value;
};

class GattClientManager {
public:
    static GattClientManager &GetInstance();

    void RegisterAttClientCallbacks();
    void RegisterGapConnCallback();
    void RegisterBtmAclCallbacks();

    int ClientIfForHandle(uint16_t connectHandle);
    uint16_t LookupClientMtu(int clientIf);
    uint16_t LookupConnectionMtu(uint16_t connectHandle);
    bool MakeBtAddr(const RawAddress &bdAddr, BtAddr &addr);
    void FillConnectParams(int transport, AttConnect &connParam);

    int MapLeConnection(uint16_t connectHandle, const RawAddress &bda);
    int MapBredrConnection(uint16_t connectHandle, const RawAddress &bda, uint16_t mtu);
    void UnmapConnection(uint16_t connectHandle, int &clientIf, RawAddress &bda);
    void UpdateConnectionMtu(uint16_t connectHandle, uint16_t mtu);
    void EraseConnectionMtu(uint16_t connectHandle);
    uint16_t FindConnectionHandleByAddr(const RawAddress &bda);
    int FindClientIfByAddr(const RawAddress &bda, int transport);
    RawAddress GetBdAddrForClientIf(int clientIf);

    /* Client-context lifecycle helpers used by the public API bodies below.
     * Each method preserves the exact critical section of the original API
     * body. */
    int AllocateClientContext();
    bool ReleaseClientContext(int clientIf, uint16_t &connectHandle, RawAddress &bda, bool &stillInUse);
    bool AssignClientContext(int clientIf, const RawAddress &bdAddr, int transport);
    uint16_t ConnectHandleForClientIf(int clientIf);

    /* Public btgatt_client_interface_t API bodies (moved from the free
     * GattClient* functions in btif_gatt_client.cpp). */
    bt_status_t Register(const ::bluetooth::Uuid &uuid, bool eattSupport);
    bt_status_t Unregister(int clientIf);
    bt_status_t Connect(int clientIf, const RawAddress &bdAddr, bool isDirect, int transport,
                        bool opportunistic, int initiatingPhys);
    bt_status_t Disconnect(int clientIf, const RawAddress &bdAddr, int connId);
    bt_status_t ReadCharacteristic(int connId, uint16_t handle, int authReq);
    bt_status_t ReadUsingCharUuid(int connId, const ::bluetooth::Uuid &uuid,
                                  uint16_t sHandle, uint16_t eHandle, int authReq);
    bt_status_t WriteCharacteristic(int connId, uint16_t handle, int writeType, int authReq,
                                    std::vector<uint8_t> value);
    bt_status_t ReadDescriptor(int connId, uint16_t handle, int authReq);
    bt_status_t WriteDescriptor(int connId, uint16_t handle, int authReq, std::vector<uint8_t> value);
    /* Sends Execute Write Request; execute 0x01 commits, 0x00 cancels prepared writes. */
    bt_status_t ExecuteWrite(int connId, int execute);
    bt_status_t RegisterForNotification(int clientIf, const RawAddress &bdAddr, uint16_t handle);
    bt_status_t DeregisterForNotification(int clientIf, const RawAddress &bdAddr, uint16_t handle);
    bt_status_t ReadRemoteRssi(int clientIf, const RawAddress &bdAddr);
    bt_status_t ConfigureMtu(int connId, int mtu);
    bt_status_t ConnParameterUpdate(const RawAddress &bdAddr, int minInterval, int maxInterval,
                                    int latency, int timeout, uint16_t minCeLen, uint16_t maxCeLen);
    bt_status_t SetPreferredPhy(const RawAddress &bdAddr, uint8_t txPhy, uint8_t rxPhy,
                                uint16_t phyOptions);
    bt_status_t ReadPhy(const RawAddress &bdAddr, GattReadPhyCallback cb);
    static void GapLeReadPhyResultCallback(uint8_t status, const BtAddr *addr,
                                           uint8_t txPhy, uint8_t rxPhy, void *context);
    void ClearPendingReadPhy(const RawAddress &bda);

    uint32_t PushPending(PendingClientRequest req);
    bool PopPendingForOp(GattOp op, uint16_t handle, uint16_t connectHandle, PendingClientRequest &out);
    bool PopFirstPendingForOp(GattOp op, uint16_t connectHandle, PendingClientRequest &out);
    bool PopFirstPending(uint16_t connectHandle, PendingClientRequest &out);
    bool PopPendingById(uint16_t connectHandle, uint32_t id, PendingClientRequest &out);
    bool PopPendingByAttError(uint16_t connectHandle, uint8_t reqOpcode,
                              uint16_t attHandleInError, PendingClientRequest &out);
    bool PeekLastPendingForOp(GattOp op, uint16_t connectHandle, PendingClientRequest &out);
    void DropAllPending(uint16_t connectHandle);
    void DropPendingForOps(uint16_t connectHandle, std::initializer_list<GattOp> ops);

    bool TryDeferForSecurityRetry(uint16_t connectHandle, uint8_t reqOpcode,
                                  uint16_t attHandleInError, uint8_t errorCode);
    void HandleLeSecurityResult(uint32_t token, const BtAddr *addr, uint8_t result, uint8_t status);
    void ClearSecurityRetry(uint16_t connectHandle);
    void FirePendingError(const PendingClientRequest &req, int status);

    size_t AppendLongRead(uint16_t connectHandle, uint16_t handle,
                          const uint8_t *bytes, uint16_t len, size_t maxTotal);
    std::vector<uint8_t> TakeLongRead(uint16_t connectHandle, uint16_t handle);
    void ClearLongReads(uint16_t connectHandle);
    bool ContinueLongRead(uint16_t connectHandle, const PendingClientRequest &req,
                          uint16_t handle, const uint8_t *bytes, uint16_t len);
    Buffer *BuildBuffer(const std::vector<uint8_t> &value);
    /* Send one Prepare Write chunk of a segmented long write starting at offset;
     * returns the chunk size sent, 0 when the chunk could not be sent. */
    uint16_t SendPrepareWriteChunk(uint16_t connectHandle, uint16_t handle,
                                   const std::vector<uint8_t> &value, uint16_t offset);
    /* Long write path: enqueue a prepare/execute request and send the first
     * chunk. Caller gate: value does not fit one Write Request. */
    bt_status_t SendLongWrite(uint16_t connId, uint16_t handle,
                              const std::vector<uint8_t> &value, PendingClientRequest req);
    /* No-response write path: send ATT_WriteCommand; an empty value is a
     * legal zero-length write. */
    bt_status_t SendWriteNoRsp(uint16_t connId, uint16_t handle, const std::vector<uint8_t> &value);
    /* With-response write path: long values segment through SendLongWrite;
     * otherwise enqueue the request and send ATT_WriteRequest. */
    bt_status_t SendWriteWithRsp(uint16_t connId, uint16_t handle,
                                 const std::vector<uint8_t> &value, PendingClientRequest req);

    void NotifyFrameworkConnectFailure(int clientIf, const RawAddress &bda, int status);
    void FireReadCharacteristic(uint16_t connectHandle, int status, uint16_t handle,
                                const uint8_t *bytes, uint16_t len);
    void FireReadDescriptor(uint16_t connectHandle, int status, uint16_t handle,
                            const uint8_t *bytes, uint16_t len);
    void FireWriteCharacteristic(uint16_t connectHandle, int status, uint16_t handle,
                                 uint64_t timeStamp);
    void FireWriteDescriptor(uint16_t connectHandle, int status, uint16_t handle);
    void FireExecuteWrite(uint16_t connectHandle, int status);

private:
    GattClientManager() = default;
    GattClientManager(const GattClientManager &) = delete;
    GattClientManager &operator=(const GattClientManager &) = delete;

    uint8_t GattOpToAttOpcode(GattOp op);

    struct SecurityRetryContext {
        uint16_t connectHandle;
        uint32_t pendingId;
        uint32_t token;
        uint8_t errorCode;
        uint8_t targetStatus;
        PendingClientRequest request;
    };
    void StartSecurityRetry(uint32_t token);
    bool LoadSecurityRetryContext(uint32_t token, SecurityRetryContext &ctx);
    void EraseSecurityRetry(uint32_t token);
    void UpdateSecurityRetryTarget(uint32_t token, uint8_t targetStatus);
    void HandleSecurityRequestFailure(uint32_t token, const SecurityRetryContext &ctx, int ret);
    bool HasActiveSecurityRetry(uint16_t connectHandle, uint32_t excludingToken);
    void DrainDeferredSecurityRetries(uint16_t connectHandle, bool securitySucceeded);
    void FailRetryAndDrain(const SecurityRetryContext &ctx);
    bool ReplayPending(const SecurityRetryContext &ctx);
    void FailSecurityRetry(const SecurityRetryContext &ctx);

    bool RegisterPendingReadPhy(const RawAddress &bdAddr,
                                GattReadPhyCallback cb,
                                Alarm *alarm, RawAddress *bdaPtr);
    static void OnReadPhyTimeout(void *data);

    struct PendingReadPhy {
        GattReadPhyCallback cb;
        Alarm *alarm;
        RawAddress *bdaPtr;
    };
    static constexpr uint64_t readPhyTimeoutMs = 5000;
    static constexpr uint8_t readPhyTimeoutStatus = 0xEE;

    std::mutex pendingReadPhyMutex_;
    std::unordered_map<RawAddress, PendingReadPhy> pendingReadPhy_;

    std::mutex regMutex_;
    bool clientAttRegistered_ = false;
    bool gapLeConnRegistered_ = false;
    bool btmAclRegistered_ = false;

    std::mutex ctxMutex_;
    uint32_t nextClientIf_ = 1;
    std::unordered_map<int, ClientContext> clientContexts_;
    std::unordered_map<uint16_t, int> handleToClientIf_;
    std::unordered_map<uint16_t, uint16_t> connMtu_;

    std::mutex pendingMutex_;
    std::deque<PendingClientRequest> pendingRequests_;
    uint32_t nextPendingId_ = 1;

    std::mutex securityRetryMutex_;
    std::unordered_map<uint32_t, SecurityRetryContext> securityRetries_;
    std::unordered_map<uint16_t, std::vector<SecurityRetryContext>> deferredSecurityRetries_;
    uint32_t nextSecurityToken_ = 1;

    std::mutex longReadsMutex_;
    std::unordered_map<uint16_t, LongReadAccum> longReads_;
};

}  // namespace bluetooth
}  // namespace OHOS

#endif  // BTSTACK_GATT_CLIENT_MANAGER_H
