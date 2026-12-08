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

#include "btif/profiles/gatt/gatt.h"

#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

#include "att.h"
#include "btif/common/btif_constants.h"
#include "btif/common/btif_task_scheduler.h"
#include "btif/core/core_pairing_manager.h"
#include "btif/core/core_util.h"
#include "btif/profiles/ble/ble.h"
#include "btm.h"
#include "buffer.h"
#include "btstack.h"
#include "gap_le_if.h"
#include "log.h"
#include "securec.h"

namespace {

using bluetooth::Uuid;
using bluetooth::btif::gatt::GattProfileRole;

constexpr int kFirstClientIf = 1;
constexpr int kMaxClientIf = 0xFF;
constexpr uint16_t kMinHandle = 0x0001;
constexpr uint16_t kMaxHandle = 0xFFFF;
constexpr uint16_t kDefaultMtu = 23;
constexpr uint16_t kMaxMtu = 0x0200;
constexpr size_t kMaxAttributeLength = BTGATT_MAX_ATTR_LEN;
constexpr uint16_t kUuidPrimaryService = 0x2800;
constexpr uint16_t kUuidSecondaryService = 0x2801;
constexpr uint16_t kUuidCharacteristic = 0x2803;
constexpr uint8_t kFormatHandleUuid128 = 0x02;
constexpr uint8_t kWriteTypeNoResponse = 1;
constexpr int kConnectionFailureStatus = 0x85;

const btgatt_client_callbacks_t *ClientCallbacks()
{
    const btgatt_callbacks_t *callbacks = BtifGetGattCallbacks();
    return (callbacks == nullptr) ? nullptr : callbacks->client;
}

// Run on the callback lane; fall back to inline execution only when the queue is
// saturated, otherwise a registration or an ATT event would be dropped.
void Dispatch(const std::function<void()> &task)
{
    if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CALLBACK, task)) {
        task();
    }
}

uint16_t Le16(const uint8_t *data)
{
    return static_cast<uint16_t>(data[0]) | (static_cast<uint16_t>(data[1]) << 8);
}

void PutLe16(uint8_t *data, uint16_t value)
{
    data[0] = static_cast<uint8_t>(value & 0xFF);
    data[1] = static_cast<uint8_t>(value >> 8);
}

void PutLe32(uint8_t *data, uint32_t value)
{
    data[0] = static_cast<uint8_t>(value & 0xFF);
    data[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
    data[2] = static_cast<uint8_t>((value >> 16) & 0xFF);
    data[3] = static_cast<uint8_t>((value >> 24) & 0xFF);
}

uint32_t Le32(const uint8_t *data)
{
    return static_cast<uint32_t>(data[0]) | (static_cast<uint32_t>(data[1]) << 8) |
        (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 24);
}

Uuid UuidFromBytes(const uint8_t *data, size_t size)
{
    if (data == nullptr) {
        return Uuid::kEmpty;
    }
    if (size == Uuid::kNumBytes16) {
        return Uuid::From16Bit(Le16(data));
    }
    if (size == Uuid::kNumBytes32) {
        return Uuid::From32Bit(Le32(data));
    }
    if (size == Uuid::kNumBytes128) {
        return Uuid::From128BitLE(data);
    }
    return Uuid::kEmpty;
}

void UuidToBtUuid(const Uuid &uuid, BtUuid &out)
{
    out = BtUuid();
    if (uuid.Is16Bit()) {
        out.type = BT_UUID_16;
        out.uuid16 = uuid.As16Bit();
        return;
    }
    if (uuid.GetShortestRepresentationSize() == Uuid::kNumBytes32) {
        out.type = BT_UUID_32;
        out.uuid32 = uuid.As32Bit();
        return;
    }
    out.type = BT_UUID_128;
    const Uuid::UUID128Bit bytes = uuid.To128BitLE();
    (void)memcpy_s(out.uuid128, sizeof(out.uuid128), bytes.data(), bytes.size());
}

std::vector<uint8_t> CopyBuffer(const Buffer *buffer)
{
    if (buffer == nullptr) {
        return {};
    }
    const uint32_t size = BufferGetSize(buffer);
    if (size == 0) {
        return {};
    }
    const auto *data = static_cast<const uint8_t *>(BufferPtr(buffer));
    if (data == nullptr) {
        return {};
    }
    return std::vector<uint8_t>(data, data + size);
}

// BufferMalloc(0) returns NULL, so an empty value needs a resized one-byte buffer.
Buffer *MakeBuffer(const uint8_t *data, size_t size)
{
    if (size == 0) {
        Buffer *buffer = BufferMalloc(1);
        if (buffer == nullptr) {
            return nullptr;
        }
        return BufferResize(buffer, 0, 0);
    }
    Buffer *buffer = BufferMalloc(static_cast<uint32_t>(size));
    if (buffer == nullptr) {
        return nullptr;
    }
    if (memcpy_s(BufferPtr(buffer), BufferGetSize(buffer), data, size) != EOK) {
        BufferFree(buffer);
        return nullptr;
    }
    return buffer;
}

// A server packs as many entries as fit into one PDU; when the reply is this
// close to the MTU limit another entry may remain and one more request is made.
bool LikelyFull(uint16_t mtu, size_t count, size_t entryLength)
{
    if (entryLength == 0) {
        return false;
    }
    return (2 + (count + 1) * entryLength) > mtu;
}

struct DbDescriptor {
    uint16_t handle = 0;
    Uuid uuid;
};

struct DbCharacteristic {
    uint16_t declarationHandle = 0;
    uint16_t valueHandle = 0;
    uint8_t properties = 0;
    Uuid uuid;
    std::vector<DbDescriptor> descriptors;
};

struct DbService {
    uint16_t startHandle = 0;
    uint16_t endHandle = 0;
    bool isPrimary = true;
    Uuid uuid;
    std::vector<DbCharacteristic> characteristics;
};

enum class PendingKind {
    READ_CHAR,
    READ_BLOB_CHAR,
    READ_DESC,
    READ_BLOB_DESC,
    READ_BY_TYPE_UUID,
    WRITE_CHAR,
    WRITE_DESC,
    PREPARE_CHAR,
    PREPARE_DESC,
    EXECUTE_CHAR,
    EXECUTE_DESC,
    EXECUTE_WRITE,
    EXECUTE_SILENT,
    MTU,
    DISCOVER_PRIMARY,
    DISCOVER_SECONDARY,
    DISCOVER_CHAR,
    DISCOVER_DESC,
};

struct PendingRequest {
    PendingKind kind = PendingKind::READ_CHAR;
    uint16_t handle = 0;
    uint32_t offset = 0;
    uint16_t lastChunk = 0;
    std::vector<uint8_t> value;
};

struct AttributeEntry {
    uint16_t handle = 0;
    uint16_t groupEndHandle = 0;
    std::vector<uint8_t> value;
};

struct ClientEvent {
    uint16_t connId = 0;
    uint16_t id = 0;
    uint8_t errorCode = 0;
    uint8_t requestOpcode = 0;
    uint16_t attHandle = 0;
    uint16_t mtu = 0;
    uint8_t format = 0;
    uint8_t elementLength = 0;
    std::vector<uint8_t> value;
    std::vector<AttributeEntry> entries;
};

enum class DiscoveryPhase {
    NONE,
    PRIMARY,
    SECONDARY,
    CHARACTERISTIC,
    DESCRIPTOR,
    DONE,
};

struct PendingConnect {
    int clientIf = 0;
    RawAddress address {};
};

struct ConnectionRecord {
    RawAddress address {};
    int clientIf = 0;
    uint16_t mtu = kDefaultMtu;
    uint16_t requestedMtu = 0;
    std::vector<DbService> db;
    std::vector<btgatt_db_element_t> halDb;
    std::deque<PendingRequest> pending;
    DiscoveryPhase phase = DiscoveryPhase::NONE;
    uint16_t cursor = kMinHandle;
    uint16_t discoverEnd = kMaxHandle;
    size_t serviceIndex = 0;
    size_t charIndex = 0;
    std::vector<uint8_t> readValue;
    uint16_t readHandle = 0;
    std::map<uint16_t, bool> notifications;
};

class GattClient {
public:
    bt_status_t RegisterClient(const Uuid &uuid, bool eattSupport);
    bt_status_t UnregisterClient(int clientIf);
    bt_status_t Connect(int clientIf, const RawAddress &address, bool isDirect, int transport, bool opportunistic,
        int initiatingPhy);
    bt_status_t Disconnect(int clientIf, const RawAddress &address, int connId);
    bt_status_t Refresh(int clientIf, const RawAddress &address);
    bt_status_t SearchService(int connId, const Uuid *filter);
    bt_status_t DiscoverServiceByUuid(int connId, const Uuid &uuid);
    bt_status_t ReadCharacteristic(int connId, uint16_t handle, int authReq);
    bt_status_t ReadUsingCharacteristicUuid(int connId, const Uuid &uuid, uint16_t startHandle, uint16_t endHandle,
        int authReq);
    bt_status_t WriteCharacteristic(int connId, uint16_t handle, int writeType, int authReq,
        const std::vector<uint8_t> &value);
    bt_status_t ReadDescriptor(int connId, uint16_t handle, int authReq);
    bt_status_t WriteDescriptor(int connId, uint16_t handle, int authReq, const std::vector<uint8_t> &value);
    bt_status_t ExecuteWrite(int connId, int execute);
    bt_status_t RegisterForNotification(int clientIf, const RawAddress &address, uint16_t handle);
    bt_status_t DeregisterForNotification(int clientIf, const RawAddress &address, uint16_t handle);
    bt_status_t ReadRemoteRssi(int clientIf, const RawAddress &address);
    bt_status_t ConfigureMtu(int connId, int mtu);
    bt_status_t ConnParameterUpdate(const RawAddress &address, int minInterval, int maxInterval, int latency,
        int timeout, uint16_t minCeLen, uint16_t maxCeLen);
    bt_status_t SetPreferredPhy(const RawAddress &address, uint8_t txPhy, uint8_t rxPhy, uint16_t phyOptions);
    bt_status_t ReadPhy(const RawAddress &address, std::function<void(uint8_t, uint8_t, uint8_t)> callback);
    bt_status_t GetGattDb(int connId);

    void OnLeConnected(uint16_t connectHandle, uint8_t status, uint8_t role, const BtAddr &peer);
    void OnLeDisconnected(uint16_t connectHandle, uint8_t status, uint8_t reason);

private:
    static void ClientDataCallback(uint16_t connectHandle, uint16_t event, void *eventData, Buffer *buffer,
        void *context);
    static void ClientSendDataCallback(uint16_t connectHandle, int result, void *context);
    static void ReadRssiComplete(uint8_t status, const BtAddr *addr, int8_t rssi, void *context);
    static void LeConnectionUpdateComplete(uint8_t status, const BtAddr *addr, uint16_t interval, uint16_t latency,
        uint16_t timeout, void *context);
    static void LePhyUpdateComplete(uint8_t status, const BtAddr *addr, uint8_t txPhy, uint8_t rxPhy, void *context);
    static void LeReadPhyResult(uint8_t status, const BtAddr *addr, uint8_t txPhy, uint8_t rxPhy, void *context);

    void EnsureInitializedLocked();
    void HandleLeConnected(uint16_t connectHandle, uint8_t status, const RawAddress &address);
    void HandleLeDisconnected(uint16_t connectHandle, uint8_t status, uint8_t reason);
    void HandleEvent(const ClientEvent &event);
    void HandleMtuResponse(uint16_t connId, uint16_t serverMtu);
    void HandleErrorResponse(const ClientEvent &event);
    void HandleGroupResponse(const ClientEvent &event);
    void HandleReadByTypeResponse(const ClientEvent &event);
    void HandleFindInformationResponse(const ClientEvent &event);
    void HandleReadResponse(const ClientEvent &event);
    void HandleWriteResponse(uint16_t connId);
    void HandlePrepareResponse(uint16_t connId);
    void HandleExecuteResponse(uint16_t connId);
    void HandleNotification(const ClientEvent &event, bool isNotification);
    void HandleTimeout(uint16_t connId);
    void HandleSendFailure(uint16_t connId);

    void FailPendingRequest(uint16_t connId, const PendingRequest &request, uint8_t status);
    void AbortDiscovery(uint16_t connId, uint8_t status);
    void AdvanceDiscoveryAfterEmpty(uint16_t connId, PendingKind kind);
    void StartDiscoveryLocked(uint16_t connId, ConnectionRecord &record);
    void RequestGroupLocked(uint16_t connId, ConnectionRecord &record, bool primary);
    void StartCharacteristicsLocked(uint16_t connId, ConnectionRecord &record);
    void RequestNextServiceCharacteristicsLocked(uint16_t connId, ConnectionRecord &record);
    void RequestNextDescriptorsLocked(uint16_t connId, ConnectionRecord &record);
    void FinishDiscoveryLocked(uint16_t connId, ConnectionRecord &record, uint8_t status);
    void SendPrepareChunkLocked(uint16_t connId, ConnectionRecord &record, PendingRequest &request);
    void QueueSilentExecute(uint16_t connId);
    void QueueSilentExecuteLocked(uint16_t connId);
    void CompleteRead(uint16_t connId, bool descriptor, uint8_t status, bool useAccumulated);
    void BuildHalDbLocked(ConnectionRecord &record);

    void DeliverOpen(uint16_t connId, int status, int clientIf, const RawAddress &address);
    void DeliverCancelOpen(int status, int clientIf, const RawAddress &address);
    void DeliverClose(uint16_t connId, int status, int clientIf, const RawAddress &address, int reason);
    void DeliverSearchComplete(uint16_t connId, int status);
    void DeliverRead(uint16_t connId, int status, uint16_t handle, bool descriptor, const std::vector<uint8_t> &value);
    void DeliverWriteCharacteristic(uint16_t connId, int status, uint16_t handle);
    void DeliverWriteDescriptor(uint16_t connId, int status, uint16_t handle);
    void DeliverExecuteWrite(uint16_t connId, int status);
    void DeliverNotification(uint16_t connId, const RawAddress &address, uint16_t handle,
        const std::vector<uint8_t> &value, bool isNotification);
    void DeliverMtu(uint16_t connId, int status, int mtu);
    void DeliverRssi(int clientIf, const RawAddress &address, int rssi, int status);
    void DeliverConnUpdated(uint16_t connId, uint16_t interval, uint16_t latency, uint16_t timeout, int status);
    void DeliverPhyUpdated(uint16_t connId, uint8_t txPhy, uint8_t rxPhy, int status);

    std::mutex mutex_;
    bool initialized_ = false;
    int nextClientIf_ = kFirstClientIf;
    std::map<int, Uuid> clients_;
    std::deque<PendingConnect> pendingConnects_;
    std::map<uint16_t, ConnectionRecord> connections_;
    std::map<uint16_t, std::vector<btgatt_db_element_t>> halDbCache_;
    std::map<RawAddress, int> rssiPending_;
    std::map<RawAddress, std::function<void(uint8_t, uint8_t, uint8_t)>> phyReadPending_;
};

GattClient &GetGattClient()
{
    static GattClient client;
    return client;
}

void GattClient::EnsureInitializedLocked()
{
    if (initialized_) {
        return;
    }
    initialized_ = true;

    ATT_ClientDataRegister(&GattClient::ClientDataCallback, this);
    ATT_ClientSendDataRegister(&GattClient::ClientSendDataCallback, this);

    // The ATT connection callback slot is shared with the GATT server; the hub
    // routes each LE link back to the profile that owns it.
    bluetooth::btif::gatt::RegisterGattLeConnectionHandlers(GattProfileRole::CLIENT,
        [this](uint16_t connectHandle, uint8_t status, uint8_t role, const BtAddr &peer) {
            (void)role;
            OnLeConnected(connectHandle, status, role, peer);
        },
        [this](uint16_t connectHandle, uint8_t status, uint8_t reason) {
            OnLeDisconnected(connectHandle, status, reason);
        });

    static const BtmAclCallbacks aclCallbacks = []() {
        BtmAclCallbacks callbacks = {};
        callbacks.readRssiComplete = &GattClient::ReadRssiComplete;
        return callbacks;
    }();
    (void)BTM_RegisterAclCallbacks(&aclCallbacks, this);

    static const GapLeConnCallback leConnCallbacks = []() {
        GapLeConnCallback callbacks = {};
        callbacks.leConnectionUpdateComplete = &GattClient::LeConnectionUpdateComplete;
        callbacks.lePhyUpdateComplete = &GattClient::LePhyUpdateComplete;
        callbacks.leReadPhyResult = &GattClient::LeReadPhyResult;
        return callbacks;
    }();
    (void)GAPIF_RegisterLeConnCallback(&leConnCallbacks, this);
}

bt_status_t GattClient::RegisterClient(const Uuid &uuid, bool eattSupport)
{
    (void)eattSupport;
    int clientIf = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        EnsureInitializedLocked();
        if (nextClientIf_ > kMaxClientIf) {
            HILOGE("%{public}s: no client interface left", __func__);
            return BT_STATUS_NOMEM;
        }
        clientIf = nextClientIf_++;
        clients_[clientIf] = uuid;
    }
    HILOGI("%{public}s: clientIf: %{public}d", __func__, clientIf);
    Dispatch([clientIf, uuid]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->register_client_cb != nullptr) {
            callbacks->register_client_cb(0, clientIf, uuid);
        }
    });
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::UnregisterClient(int clientIf)
{
    std::vector<uint16_t> handles;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto client = clients_.find(clientIf);
        if (client == clients_.end()) {
            return BT_STATUS_FAIL;
        }
        clients_.erase(client);
        for (const auto &entry : connections_) {
            if (entry.second.clientIf == clientIf) {
                handles.push_back(entry.first);
            }
        }
    }
    for (uint16_t handle : handles) {
        ATT_DisconnectReq(handle);
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::Connect(int clientIf, const RawAddress &address, bool isDirect, int transport,
    bool opportunistic, int initiatingPhy)
{
    (void)isDirect;
    (void)opportunistic;
    (void)initiatingPhy;
    if (transport != GATT_TRANSPORT_LE && transport != GATT_TRANSPORT_AUTO) {
        HILOGE("%{public}s: unsupported transport: %{public}d", __func__, transport);
        return BT_STATUS_UNSUPPORTED;
    }

    BtAddr peer = CoreUtil::ToBtAddr(address);
    peer.type = CorePairingManager::GetLeAddressType(address);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        EnsureInitializedLocked();
        if (clients_.find(clientIf) == clients_.end()) {
            HILOGE("%{public}s: unknown clientIf: %{public}d", __func__, clientIf);
            return BT_STATUS_FAIL;
        }
        for (const auto &pending : pendingConnects_) {
            if (pending.address == address) {
                HILOGW("%{public}s: connect already pending", __func__);
                return BT_STATUS_BUSY;
            }
        }
        for (const auto &connected : connections_) {
            if (connected.second.address == address) {
                HILOGW("%{public}s: already connected", __func__);
                return BT_STATUS_BUSY;
            }
        }
        PendingConnect pending;
        pending.clientIf = clientIf;
        pending.address = address;
        pendingConnects_.push_back(pending);
    }

    bluetooth::btif::gatt::NoteGattOutgoingLeConnection(GattProfileRole::CLIENT, peer);
    // This Controller does not initiate while a link-layer job still holds it:
    // the create comes back accepted and is silently dropped. Advertising is
    // suspended and the link layer given time to reach standby before the create
    // is issued; the advertiser restores the sets on disconnect or on its own
    // fallback timer.
    BtifBleAdvertiserSuspendForConnect();
    usleep(bluetooth::btif::kLeConnectStartDelayUs);
    AttConnect parameters = {};
    parameters.leConnParaVar.connIntervalMin = 0x0018;
    parameters.leConnParaVar.connIntervalMax = 0x0028;
    parameters.leConnParaVar.connLatency = 0;
    parameters.leConnParaVar.supervisionTimeout = 0x01F4;
    ATT_ConnectReq(BT_TRANSPORT_LE, &parameters, &peer, nullptr);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::Disconnect(int clientIf, const RawAddress &address, int connId)
{
    uint16_t handle = 0;
    bool found = false;
    bool pendingCancelled = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (connId > 0) {
            auto connection = connections_.find(static_cast<uint16_t>(connId));
            if (connection != connections_.end() && connection->second.address == address) {
                handle = connection->first;
                found = true;
            }
        }
        if (!found) {
            for (const auto &entry : connections_) {
                if (entry.second.address == address && entry.second.clientIf == clientIf) {
                    handle = entry.first;
                    found = true;
                    break;
                }
            }
        }
        if (!found) {
            for (auto pending = pendingConnects_.begin(); pending != pendingConnects_.end(); ++pending) {
                if (pending->address == address && pending->clientIf == clientIf) {
                    pendingConnects_.erase(pending);
                    pendingCancelled = true;
                    break;
                }
            }
        }
    }
    if (found) {
        ATT_DisconnectReq(handle);
        return BT_STATUS_SUCCESS;
    }
    if (!pendingCancelled) {
        return BT_STATUS_FAIL;
    }

    BtAddr peer = CoreUtil::ToBtAddr(address);
    peer.type = CorePairingManager::GetLeAddressType(address);
    bluetooth::btif::gatt::CancelGattOutgoingLeConnection(GattProfileRole::CLIENT, peer);
    (void)ATT_LeConnectCancel(&peer);
    BtifBleAdvertiserResumeAdvertising();
    DeliverCancelOpen(0, clientIf, address);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::Refresh(int clientIf, const RawAddress &address)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &entry : connections_) {
        if (entry.second.address == address && entry.second.clientIf == clientIf) {
            entry.second.db.clear();
            entry.second.halDb.clear();
            entry.second.phase = DiscoveryPhase::NONE;
            return BT_STATUS_SUCCESS;
        }
    }
    return BT_STATUS_FAIL;
}

bt_status_t GattClient::SearchService(int connId, const Uuid *filter)
{
    (void)filter;
    std::lock_guard<std::mutex> lock(mutex_);
    auto connection = connections_.find(static_cast<uint16_t>(connId));
    if (connection == connections_.end()) {
        HILOGE("%{public}s: unknown connId: %{public}d", __func__, connId);
        return BT_STATUS_FAIL;
    }
    ConnectionRecord &record = connection->second;
    if (record.phase != DiscoveryPhase::NONE && record.phase != DiscoveryPhase::DONE) {
        HILOGW("%{public}s: discovery already running on connId: %{public}d", __func__, connId);
        return BT_STATUS_BUSY;
    }
    HILOGI("%{public}s: connId: %{public}d", __func__, connId);
    StartDiscoveryLocked(static_cast<uint16_t>(connId), record);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::DiscoverServiceByUuid(int connId, const Uuid &uuid)
{
    return SearchService(connId, &uuid);
}

bt_status_t GattClient::ReadCharacteristic(int connId, uint16_t handle, int authReq)
{
    (void)authReq;
    std::lock_guard<std::mutex> lock(mutex_);
    auto connection = connections_.find(static_cast<uint16_t>(connId));
    if (connection == connections_.end()) {
        return BT_STATUS_FAIL;
    }
    ConnectionRecord &record = connection->second;
    record.readValue.clear();
    record.readHandle = handle;
    PendingRequest request;
    request.kind = PendingKind::READ_CHAR;
    request.handle = handle;
    record.pending.push_back(request);
    ATT_ReadRequest(static_cast<uint16_t>(connId), handle);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::ReadUsingCharacteristicUuid(int connId, const Uuid &uuid, uint16_t startHandle,
    uint16_t endHandle, int authReq)
{
    (void)authReq;
    std::lock_guard<std::mutex> lock(mutex_);
    auto connection = connections_.find(static_cast<uint16_t>(connId));
    if (connection == connections_.end()) {
        return BT_STATUS_FAIL;
    }
    if (startHandle == 0 || startHandle > endHandle) {
        return BT_STATUS_PARM_INVALID;
    }
    PendingRequest request;
    request.kind = PendingKind::READ_BY_TYPE_UUID;
    request.handle = startHandle;
    connection->second.pending.push_back(request);
    BtUuid type = {};
    UuidToBtUuid(uuid, type);
    ATT_ReadByTypeRequest(static_cast<uint16_t>(connId), startHandle, endHandle, &type);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::WriteCharacteristic(int connId, uint16_t handle, int writeType, int authReq,
    const std::vector<uint8_t> &value)
{
    (void)authReq;
    if (value.size() > 0xFFFF) {
        return BT_STATUS_PARM_INVALID;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto connection = connections_.find(static_cast<uint16_t>(connId));
    if (connection == connections_.end()) {
        return BT_STATUS_FAIL;
    }
    ConnectionRecord &record = connection->second;
    const size_t limit = (record.mtu > 3) ? static_cast<size_t>(record.mtu - 3) : 0;
    if (writeType == kWriteTypeNoResponse && value.size() <= limit) {
        Buffer *buffer = MakeBuffer(value.data(), value.size());
        if (buffer == nullptr) {
            return BT_STATUS_NOMEM;
        }
        ATT_WriteCommand(static_cast<uint16_t>(connId), handle, buffer);
        BufferFree(buffer);
        DeliverWriteCharacteristic(static_cast<uint16_t>(connId), 0, handle);
        return BT_STATUS_SUCCESS;
    }

    PendingRequest request;
    request.kind = PendingKind::WRITE_CHAR;
    request.handle = handle;
    if (value.size() <= limit) {
        Buffer *buffer = MakeBuffer(value.data(), value.size());
        if (buffer == nullptr) {
            return BT_STATUS_NOMEM;
        }
        record.pending.push_back(request);
        ATT_WriteRequest(static_cast<uint16_t>(connId), handle, buffer);
        BufferFree(buffer);
        return BT_STATUS_SUCCESS;
    }

    if (record.mtu <= 5) {
        return BT_STATUS_FAIL;
    }
    request.kind = PendingKind::PREPARE_CHAR;
    request.value = value;
    record.pending.push_back(request);
    SendPrepareChunkLocked(static_cast<uint16_t>(connId), record, record.pending.back());
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::ReadDescriptor(int connId, uint16_t handle, int authReq)
{
    (void)authReq;
    std::lock_guard<std::mutex> lock(mutex_);
    auto connection = connections_.find(static_cast<uint16_t>(connId));
    if (connection == connections_.end()) {
        return BT_STATUS_FAIL;
    }
    ConnectionRecord &record = connection->second;
    record.readValue.clear();
    record.readHandle = handle;
    PendingRequest request;
    request.kind = PendingKind::READ_DESC;
    request.handle = handle;
    record.pending.push_back(request);
    ATT_ReadRequest(static_cast<uint16_t>(connId), handle);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::WriteDescriptor(int connId, uint16_t handle, int authReq, const std::vector<uint8_t> &value)
{
    (void)authReq;
    if (value.size() > 0xFFFF) {
        return BT_STATUS_PARM_INVALID;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto connection = connections_.find(static_cast<uint16_t>(connId));
    if (connection == connections_.end()) {
        return BT_STATUS_FAIL;
    }
    ConnectionRecord &record = connection->second;
    const size_t limit = (record.mtu > 3) ? static_cast<size_t>(record.mtu - 3) : 0;
    PendingRequest request;
    request.kind = PendingKind::WRITE_DESC;
    request.handle = handle;
    if (value.size() <= limit) {
        Buffer *buffer = MakeBuffer(value.data(), value.size());
        if (buffer == nullptr) {
            return BT_STATUS_NOMEM;
        }
        record.pending.push_back(request);
        ATT_WriteRequest(static_cast<uint16_t>(connId), handle, buffer);
        BufferFree(buffer);
        return BT_STATUS_SUCCESS;
    }

    if (record.mtu <= 5) {
        return BT_STATUS_FAIL;
    }
    request.kind = PendingKind::PREPARE_DESC;
    request.value = value;
    record.pending.push_back(request);
    SendPrepareChunkLocked(static_cast<uint16_t>(connId), record, record.pending.back());
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::ExecuteWrite(int connId, int execute)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto connection = connections_.find(static_cast<uint16_t>(connId));
    if (connection == connections_.end()) {
        return BT_STATUS_FAIL;
    }
    PendingRequest request;
    request.kind = PendingKind::EXECUTE_WRITE;
    connection->second.pending.push_back(request);
    ATT_ExecuteWriteRequest(static_cast<uint16_t>(connId), (execute != 0) ? 1 : 0);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::RegisterForNotification(int clientIf, const RawAddress &address, uint16_t handle)
{
    uint16_t connId = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto &entry : connections_) {
            if (entry.second.address == address && entry.second.clientIf == clientIf) {
                entry.second.notifications[handle] = true;
                connId = entry.first;
                break;
            }
        }
    }
    Dispatch([connId, handle]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->register_for_notification_cb != nullptr) {
            callbacks->register_for_notification_cb(
                static_cast<int>(connId), (connId != 0) ? 1 : 0, 0, handle);
        }
    });
    return (connId != 0) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

bt_status_t GattClient::DeregisterForNotification(int clientIf, const RawAddress &address, uint16_t handle)
{
    uint16_t connId = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto &entry : connections_) {
            if (entry.second.address == address && entry.second.clientIf == clientIf) {
                entry.second.notifications.erase(handle);
                connId = entry.first;
                break;
            }
        }
    }
    Dispatch([connId, handle]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->register_for_notification_cb != nullptr) {
            callbacks->register_for_notification_cb(static_cast<int>(connId), 0, 0, handle);
        }
    });
    return (connId != 0) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

bt_status_t GattClient::ReadRemoteRssi(int clientIf, const RawAddress &address)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        EnsureInitializedLocked();
        if (clients_.find(clientIf) == clients_.end()) {
            return BT_STATUS_FAIL;
        }
        rssiPending_[address] = clientIf;
    }
    BtAddr peer = CoreUtil::ToBtAddr(address);
    peer.type = CorePairingManager::GetLeAddressType(address);
    int result = BTM_ReadRssi(&peer);
    if (result != BT_SUCCESS) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            rssiPending_.erase(address);
        }
        DeliverRssi(clientIf, address, 0, kConnectionFailureStatus);
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::ConfigureMtu(int connId, int mtu)
{
    if (mtu < static_cast<int>(kDefaultMtu) || mtu > static_cast<int>(kMaxMtu)) {
        HILOGE("%{public}s: invalid mtu: %{public}d", __func__, mtu);
        return BT_STATUS_PARM_INVALID;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto connection = connections_.find(static_cast<uint16_t>(connId));
    if (connection == connections_.end()) {
        return BT_STATUS_FAIL;
    }
    PendingRequest request;
    request.kind = PendingKind::MTU;
    connection->second.pending.push_back(request);
    connection->second.requestedMtu = static_cast<uint16_t>(mtu);
    ATT_ExchangeMTURequest(static_cast<uint16_t>(connId), static_cast<uint16_t>(mtu));
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::ConnParameterUpdate(const RawAddress &address, int minInterval, int maxInterval, int latency,
    int timeout, uint16_t minCeLen, uint16_t maxCeLen)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        EnsureInitializedLocked();
    }
    BtAddr peer = CoreUtil::ToBtAddr(address);
    peer.type = CorePairingManager::GetLeAddressType(address);
    GapLeConnectionParameter parameter = {};
    parameter.connIntervalMin = static_cast<uint16_t>(minInterval);
    parameter.connIntervalMax = static_cast<uint16_t>(maxInterval);
    parameter.connLatency = static_cast<uint16_t>(latency);
    parameter.timeout = static_cast<uint16_t>(timeout);
    parameter.minCeLen = minCeLen;
    parameter.maxCeLen = maxCeLen;
    int result = GAPIF_LeConnParamUpdate(&peer, &parameter);
    if (result != BT_SUCCESS) {
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::SetPreferredPhy(const RawAddress &address, uint8_t txPhy, uint8_t rxPhy,
    uint16_t phyOptions)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        EnsureInitializedLocked();
    }
    BtAddr peer = CoreUtil::ToBtAddr(address);
    peer.type = CorePairingManager::GetLeAddressType(address);
    int result = GAPIF_LeSetPhy(&peer, 0, txPhy, rxPhy, phyOptions);
    if (result != BT_SUCCESS) {
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::ReadPhy(const RawAddress &address, std::function<void(uint8_t, uint8_t, uint8_t)> callback)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        EnsureInitializedLocked();
        phyReadPending_[address] = std::move(callback);
    }
    BtAddr peer = CoreUtil::ToBtAddr(address);
    peer.type = CorePairingManager::GetLeAddressType(address);
    int result = GAPIF_LeReadPhy(&peer);
    if (result != BT_SUCCESS) {
        std::function<void(uint8_t, uint8_t, uint8_t)> pending;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = phyReadPending_.find(address);
            if (it != phyReadPending_.end()) {
                pending = std::move(it->second);
                phyReadPending_.erase(it);
            }
        }
        if (pending) {
            Dispatch([pending]() { pending(0, 0, kConnectionFailureStatus); });
        }
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t GattClient::GetGattDb(int connId)
{
    const btgatt_db_element_t *elements = nullptr;
    int count = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto connection = connections_.find(static_cast<uint16_t>(connId));
        if (connection == connections_.end()) {
            return BT_STATUS_FAIL;
        }
        BuildHalDbLocked(connection->second);
        // The upper layer keeps this pointer while it hands the database over to
        // its own thread, so the storage must outlive the callback invocation.
        std::vector<btgatt_db_element_t> &cache = halDbCache_[static_cast<uint16_t>(connId)];
        cache = connection->second.halDb;
        elements = cache.data();
        count = static_cast<int>(cache.size());
    }
    const auto *callbacks = ClientCallbacks();
    if (callbacks != nullptr && callbacks->get_gatt_db_cb != nullptr) {
        callbacks->get_gatt_db_cb(connId, elements, count);
    }
    return BT_STATUS_SUCCESS;
}

void GattClient::OnLeConnected(uint16_t connectHandle, uint8_t status, uint8_t role, const BtAddr &peer)
{
    (void)role;
    const RawAddress address = CoreUtil::ToRawAddress(peer);
    Dispatch([this, connectHandle, status, address]() { HandleLeConnected(connectHandle, status, address); });
}

void GattClient::OnLeDisconnected(uint16_t connectHandle, uint8_t status, uint8_t reason)
{
    Dispatch([this, connectHandle, status, reason]() { HandleLeDisconnected(connectHandle, status, reason); });
}

void GattClient::HandleLeConnected(uint16_t connectHandle, uint8_t status, const RawAddress &address)
{
    PendingConnect pending;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = pendingConnects_.begin(); it != pendingConnects_.end(); ++it) {
            if (it->address == address) {
                pending = *it;
                pendingConnects_.erase(it);
                found = true;
                break;
            }
        }
    }
    if (!found) {
        HILOGW("%{public}s: unexpected LE link on connId: %{public}d", __func__, static_cast<int>(connectHandle));
        if (status == LE_CONNECT_SUCCESS) {
            ATT_DisconnectReq(connectHandle);
        }
        return;
    }
    if (status != LE_CONNECT_SUCCESS) {
        HILOGE("%{public}s: connect failed on connId: %{public}d, status: %{public}d", __func__,
            static_cast<int>(connectHandle), static_cast<int>(status));
        BtifBleAdvertiserResumeAdvertising();
        DeliverOpen(connectHandle, kConnectionFailureStatus, pending.clientIf, address);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ConnectionRecord &record = connections_[connectHandle];
        record = ConnectionRecord();
        record.address = address;
        record.clientIf = pending.clientIf;
    }
    BtifBleAdvertiserOnLeLinkUp();
    HILOGI("%{public}s: connId: %{public}d, address: %{public}s", __func__, static_cast<int>(connectHandle),
        address.ToLogString().c_str());
    DeliverOpen(connectHandle, 0, pending.clientIf, address);
}

void GattClient::HandleLeDisconnected(uint16_t connectHandle, uint8_t status, uint8_t reason)
{
    (void)status;
    int clientIf = 0;
    RawAddress address {};
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto connection = connections_.find(connectHandle);
        if (connection != connections_.end()) {
            clientIf = connection->second.clientIf;
            address = connection->second.address;
            connections_.erase(connection);
            found = true;
        }
    }
    if (!found) {
        return;
    }
    const int disconnectReason = static_cast<int>(reason);
    HILOGI("%{public}s: connId: %{public}d, address: %{public}s, reason: %{public}d", __func__,
        static_cast<int>(connectHandle), address.ToLogString().c_str(), disconnectReason);
    DeliverClose(connectHandle, 0, clientIf, address, disconnectReason);
}

void GattClient::ClientDataCallback(uint16_t connectHandle, uint16_t event, void *eventData, Buffer *buffer,
    void *context)
{
    auto *client = static_cast<GattClient *>(context);
    if (client == nullptr) {
        return;
    }

    ClientEvent copy;
    copy.connId = connectHandle;
    copy.id = event;
    switch (event) {
        case ATT_ERROR_RESPONSE_ID: {
            auto *error = static_cast<AttError *>(eventData);
            if (error != nullptr) {
                copy.requestOpcode = error->reqOpcode;
                copy.attHandle = error->attHandleInError;
                copy.errorCode = error->errorCode;
            }
            break;
        }
        case ATT_EXCHANGE_MTU_RESPONSE_ID: {
            auto *mtu = static_cast<AttExchangeMTUType *>(eventData);
            if (mtu != nullptr) {
                copy.mtu = mtu->mtuSize;
            }
            break;
        }
        case ATT_FIND_INFORMATION_RESPONSE_ID: {
            auto *find = static_cast<AttFind *>(eventData);
            if (find != nullptr) {
                const AttFindInformationRsp &response = find->findInforRsponse;
                copy.format = response.format;
                for (uint16_t i = 0; i < response.pairNum; ++i) {
                    AttributeEntry entry;
                    entry.handle = response.handleUuidPairs[i].attHandle;
                    const BtUuid &uuid = response.handleUuidPairs[i].uuid;
                    if (uuid.type == BT_UUID_16) {
                        entry.value.resize(Uuid::kNumBytes16);
                        PutLe16(entry.value.data(), uuid.uuid16);
                    } else if (uuid.type == BT_UUID_32) {
                        entry.value.resize(Uuid::kNumBytes32);
                        PutLe32(entry.value.data(), uuid.uuid32);
                    } else if (uuid.type == BT_UUID_128) {
                        entry.value.assign(uuid.uuid128, uuid.uuid128 + Uuid::kNumBytes128);
                    }
                    copy.entries.push_back(std::move(entry));
                }
            }
            break;
        }
        case ATT_READ_BY_TYPE_RESPONSE_ID: {
            auto *read = static_cast<AttRead *>(eventData);
            if (read != nullptr) {
                const AttReadByTypeRsp &response = read->readHandleListNum;
                copy.elementLength = response.len;
                for (uint16_t i = 0; i < response.valueNum; ++i) {
                    AttributeEntry entry;
                    entry.handle = response.valueList[i].attHandle.attHandle;
                    if (response.len > 2 && response.valueList[i].attributeValue != nullptr) {
                        entry.value.assign(response.valueList[i].attributeValue,
                            response.valueList[i].attributeValue + (response.len - 2));
                    }
                    copy.entries.push_back(std::move(entry));
                }
            }
            break;
        }
        case ATT_READ_BY_GROUP_TYPE_RESPONSE_ID: {
            auto *read = static_cast<AttRead *>(eventData);
            if (read != nullptr) {
                const AttReadGroupRes &response = read->readGroupResponse;
                copy.elementLength = response.length;
                for (uint16_t i = 0; i < response.num; ++i) {
                    AttributeEntry entry;
                    entry.handle = response.attributeData[i].attHandle;
                    entry.groupEndHandle = response.attributeData[i].groupEndHandle;
                    if (response.length > 4 && response.attributeData[i].attributeValue != nullptr) {
                        entry.value.assign(response.attributeData[i].attributeValue,
                            response.attributeData[i].attributeValue + (response.length - 4));
                    }
                    copy.entries.push_back(std::move(entry));
                }
            }
            break;
        }
        case ATT_HANDLE_VALUE_NOTIFICATION_ID:
        case ATT_HANDLE_VALUE_INDICATION_ID: {
            auto *value = static_cast<AttHandleValue *>(eventData);
            if (value != nullptr) {
                copy.attHandle = value->attHandle;
            }
            copy.value = CopyBuffer(buffer);
            if (event == ATT_HANDLE_VALUE_INDICATION_ID) {
                ATT_HandleValueConfirmation(connectHandle);
            }
            break;
        }
        case ATT_READ_RESPONSE_ID:
        case ATT_READ_BLOB_RESPONSE_ID:
            copy.value = CopyBuffer(buffer);
            break;
        default:
            break;
    }

    Dispatch([client, copy]() { client->HandleEvent(copy); });
}

void GattClient::ClientSendDataCallback(uint16_t connectHandle, int result, void *context)
{
    auto *client = static_cast<GattClient *>(context);
    if (client == nullptr || result == BT_SUCCESS) {
        return;
    }
    Dispatch([client, connectHandle]() { client->HandleSendFailure(connectHandle); });
}

void GattClient::ReadRssiComplete(uint8_t status, const BtAddr *addr, int8_t rssi, void *context)
{
    auto *client = static_cast<GattClient *>(context);
    if (client == nullptr || addr == nullptr) {
        return;
    }
    const RawAddress address = CoreUtil::ToRawAddress(*addr);
    int clientIf = 0;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(client->mutex_);
        auto it = client->rssiPending_.find(address);
        if (it != client->rssiPending_.end()) {
            clientIf = it->second;
            client->rssiPending_.erase(it);
            found = true;
        }
    }
    if (!found) {
        return;
    }
    client->DeliverRssi(clientIf, address, rssi, status);
}

void GattClient::LeConnectionUpdateComplete(uint8_t status, const BtAddr *addr, uint16_t interval, uint16_t latency,
    uint16_t timeout, void *context)
{
    auto *client = static_cast<GattClient *>(context);
    if (client == nullptr || addr == nullptr) {
        return;
    }
    const RawAddress address = CoreUtil::ToRawAddress(*addr);
    uint16_t connId = 0;
    {
        std::lock_guard<std::mutex> lock(client->mutex_);
        for (const auto &entry : client->connections_) {
            if (entry.second.address == address) {
                connId = entry.first;
                break;
            }
        }
    }
    if (connId == 0) {
        return;
    }
    client->DeliverConnUpdated(connId, interval, latency, timeout, status);
}

void GattClient::LePhyUpdateComplete(uint8_t status, const BtAddr *addr, uint8_t txPhy, uint8_t rxPhy, void *context)
{
    auto *client = static_cast<GattClient *>(context);
    if (client == nullptr || addr == nullptr) {
        return;
    }
    const RawAddress address = CoreUtil::ToRawAddress(*addr);
    uint16_t connId = 0;
    {
        std::lock_guard<std::mutex> lock(client->mutex_);
        for (const auto &entry : client->connections_) {
            if (entry.second.address == address) {
                connId = entry.first;
                break;
            }
        }
    }
    if (connId == 0) {
        return;
    }
    client->DeliverPhyUpdated(connId, txPhy, rxPhy, status);
}

void GattClient::LeReadPhyResult(uint8_t status, const BtAddr *addr, uint8_t txPhy, uint8_t rxPhy, void *context)
{
    auto *client = static_cast<GattClient *>(context);
    if (client == nullptr || addr == nullptr) {
        return;
    }
    const RawAddress address = CoreUtil::ToRawAddress(*addr);
    std::function<void(uint8_t, uint8_t, uint8_t)> pending;
    {
        std::lock_guard<std::mutex> lock(client->mutex_);
        auto it = client->phyReadPending_.find(address);
        if (it != client->phyReadPending_.end()) {
            pending = std::move(it->second);
            client->phyReadPending_.erase(it);
        }
    }
    if (!pending) {
        return;
    }
    Dispatch([pending, txPhy, rxPhy, status]() { pending(txPhy, rxPhy, status); });
}

void GattClient::HandleEvent(const ClientEvent &event)
{
    switch (event.id) {
        case ATT_ERROR_RESPONSE_ID:
            HandleErrorResponse(event);
            break;
        case ATT_EXCHANGE_MTU_RESPONSE_ID:
            HandleMtuResponse(event.connId, event.mtu);
            break;
        case ATT_READ_BY_GROUP_TYPE_RESPONSE_ID:
            HandleGroupResponse(event);
            break;
        case ATT_READ_BY_TYPE_RESPONSE_ID:
            HandleReadByTypeResponse(event);
            break;
        case ATT_FIND_INFORMATION_RESPONSE_ID:
            HandleFindInformationResponse(event);
            break;
        case ATT_READ_RESPONSE_ID:
        case ATT_READ_BLOB_RESPONSE_ID:
            HandleReadResponse(event);
            break;
        case ATT_WRITE_RESPONSE_ID:
            HandleWriteResponse(event.connId);
            break;
        case ATT_PREPARE_WRITE_RESPONSE_ID:
            HandlePrepareResponse(event.connId);
            break;
        case ATT_EXECUTE_WRITE_RESPONSE_ID:
            HandleExecuteResponse(event.connId);
            break;
        case ATT_HANDLE_VALUE_NOTIFICATION_ID:
            HandleNotification(event, true);
            break;
        case ATT_HANDLE_VALUE_INDICATION_ID:
            HandleNotification(event, false);
            break;
        case ATT_TRANSACTION_TIME_OUT_ID:
            HandleTimeout(event.connId);
            break;
        default:
            break;
    }
}

void GattClient::HandleMtuResponse(uint16_t connId, uint16_t serverMtu)
{
    int status = 0;
    int mtu = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto connection = connections_.find(connId);
        if (connection == connections_.end() || connection->second.pending.empty() ||
            connection->second.pending.front().kind != PendingKind::MTU) {
            return;
        }
        ConnectionRecord &record = connection->second;
        record.pending.pop_front();
        record.mtu = std::min(record.requestedMtu, serverMtu);
        mtu = record.mtu;
    }
    HILOGI("%{public}s: connId: %{public}d, mtu: %{public}d", __func__, static_cast<int>(connId), mtu);
    DeliverMtu(connId, status, mtu);
}

void GattClient::HandleErrorResponse(const ClientEvent &event)
{
    PendingRequest request;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto connection = connections_.find(event.connId);
        if (connection == connections_.end() || connection->second.pending.empty()) {
            return;
        }
        request = connection->second.pending.front();
        connection->second.pending.pop_front();
        found = true;
    }
    if (!found) {
        return;
    }

    HILOGW("%{public}s: connId: %{public}d, opcode: %{public}u, handle: %{public}u, error: %{public}u", __func__,
        static_cast<int>(event.connId), event.requestOpcode, event.attHandle, event.errorCode);
    switch (request.kind) {
        case PendingKind::DISCOVER_PRIMARY:
        case PendingKind::DISCOVER_SECONDARY:
        case PendingKind::DISCOVER_CHAR:
        case PendingKind::DISCOVER_DESC:
            if (event.errorCode == ATT_ATTRIBUTE_NOT_FOUND) {
                AdvanceDiscoveryAfterEmpty(event.connId, request.kind);
            } else {
                AbortDiscovery(event.connId, event.errorCode);
            }
            return;
        case PendingKind::READ_CHAR:
        case PendingKind::READ_BLOB_CHAR:
            if (request.kind == PendingKind::READ_BLOB_CHAR && event.errorCode == ATT_INVALID_OFFSET) {
                CompleteRead(event.connId, false, 0, true);
            } else {
                CompleteRead(event.connId, false, event.errorCode, false);
            }
            return;
        case PendingKind::READ_DESC:
        case PendingKind::READ_BLOB_DESC:
            if (request.kind == PendingKind::READ_BLOB_DESC && event.errorCode == ATT_INVALID_OFFSET) {
                CompleteRead(event.connId, true, 0, true);
            } else {
                CompleteRead(event.connId, true, event.errorCode, false);
            }
            return;
        case PendingKind::READ_BY_TYPE_UUID:
            DeliverRead(event.connId, event.errorCode, request.handle, false, {});
            return;
        case PendingKind::MTU:
            DeliverMtu(event.connId, (event.errorCode != 0) ? event.errorCode : kConnectionFailureStatus, 0);
            return;
        default:
            FailPendingRequest(event.connId, request, event.errorCode);
            return;
    }
}

void GattClient::HandleGroupResponse(const ClientEvent &event)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto connection = connections_.find(event.connId);
    if (connection == connections_.end() || connection->second.pending.empty()) {
        return;
    }
    ConnectionRecord &record = connection->second;
    const bool primary = (record.pending.front().kind == PendingKind::DISCOVER_PRIMARY);
    if (!primary && record.pending.front().kind != PendingKind::DISCOVER_SECONDARY) {
        return;
    }
    record.pending.pop_front();

    uint16_t lastEndHandle = 0;
    for (const auto &entry : event.entries) {
        DbService service;
        service.startHandle = entry.handle;
        service.endHandle = entry.groupEndHandle;
        service.isPrimary = primary;
        service.uuid = UuidFromBytes(entry.value.data(), entry.value.size());
        record.db.push_back(std::move(service));
        lastEndHandle = entry.groupEndHandle;
    }

    const bool full = !event.entries.empty() && LikelyFull(record.mtu, event.entries.size(), event.elementLength);
    const uint32_t next = static_cast<uint32_t>(lastEndHandle) + 1;
    if (full && next <= kMaxHandle) {
        record.cursor = static_cast<uint16_t>(next);
        RequestGroupLocked(event.connId, record, primary);
        return;
    }
    if (primary) {
        record.cursor = kMinHandle;
        RequestGroupLocked(event.connId, record, false);
        return;
    }
    StartCharacteristicsLocked(event.connId, record);
}

void GattClient::HandleReadByTypeResponse(const ClientEvent &event)
{
    bool readValue = false;
    bool readFound = false;
    uint16_t readHandle = 0;
    std::vector<uint8_t> value;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto connection = connections_.find(event.connId);
        if (connection == connections_.end() || connection->second.pending.empty()) {
            return;
        }
        ConnectionRecord &record = connection->second;
        PendingRequest request = record.pending.front();
        if (request.kind == PendingKind::READ_BY_TYPE_UUID) {
            record.pending.pop_front();
            readValue = true;
            readHandle = request.handle;
            if (!event.entries.empty()) {
                readFound = true;
                readHandle = event.entries.front().handle;
                value = event.entries.front().value;
            }
        } else if (request.kind == PendingKind::DISCOVER_CHAR) {
            record.pending.pop_front();
            if (record.serviceIndex >= record.db.size()) {
                ++record.serviceIndex;
                RequestNextServiceCharacteristicsLocked(event.connId, record);
                return;
            }
            DbService &service = record.db[record.serviceIndex];
            uint16_t lastDeclaration = 0;
            for (const auto &entry : event.entries) {
                if (entry.value.size() < 3) {
                    continue;
                }
                DbCharacteristic characteristic;
                characteristic.declarationHandle = entry.handle;
                characteristic.properties = entry.value[0];
                characteristic.valueHandle = Le16(entry.value.data() + 1);
                characteristic.uuid = UuidFromBytes(entry.value.data() + 3, entry.value.size() - 3);
                service.characteristics.push_back(std::move(characteristic));
                lastDeclaration = entry.handle;
            }
            const bool full =
                !event.entries.empty() && LikelyFull(record.mtu, event.entries.size(), event.elementLength);
            const uint32_t next = static_cast<uint32_t>(lastDeclaration) + 1;
            if (full && next <= record.discoverEnd) {
                record.cursor = static_cast<uint16_t>(next);
                PendingRequest nextRequest;
                nextRequest.kind = PendingKind::DISCOVER_CHAR;
                record.pending.push_back(nextRequest);
                BtUuid type = {};
                type.type = BT_UUID_16;
                type.uuid16 = kUuidCharacteristic;
                ATT_ReadByTypeRequest(event.connId, record.cursor, record.discoverEnd, &type);
                return;
            }
            ++record.serviceIndex;
            RequestNextServiceCharacteristicsLocked(event.connId, record);
            return;
        } else {
            return;
        }
    }
    if (readValue) {
        if (!readFound) {
            DeliverRead(event.connId, ATT_ATTRIBUTE_NOT_FOUND, readHandle, false, {});
        } else {
            DeliverRead(event.connId, 0, readHandle, false, value);
        }
    }
}

void GattClient::HandleFindInformationResponse(const ClientEvent &event)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto connection = connections_.find(event.connId);
    if (connection == connections_.end() || connection->second.pending.empty()) {
        return;
    }
    ConnectionRecord &record = connection->second;
    PendingRequest request = record.pending.front();
    if (request.kind != PendingKind::DISCOVER_DESC) {
        return;
    }
    record.pending.pop_front();
    if (record.serviceIndex >= record.db.size() ||
        record.charIndex >= record.db[record.serviceIndex].characteristics.size()) {
        ++record.charIndex;
        RequestNextDescriptorsLocked(event.connId, record);
        return;
    }
    DbCharacteristic &characteristic = record.db[record.serviceIndex].characteristics[record.charIndex];
    uint16_t lastHandle = 0;
    for (const auto &entry : event.entries) {
        DbDescriptor descriptor;
        descriptor.handle = entry.handle;
        descriptor.uuid = UuidFromBytes(entry.value.data(), entry.value.size());
        characteristic.descriptors.push_back(std::move(descriptor));
        lastHandle = entry.handle;
    }

    const size_t uuidLength = (event.format == kFormatHandleUuid128) ? Uuid::kNumBytes128 : Uuid::kNumBytes16;
    const bool full =
        !event.entries.empty() && LikelyFull(record.mtu, event.entries.size(), uuidLength + 2);
    const uint32_t next = static_cast<uint32_t>(lastHandle) + 1;
    if (full && next <= record.discoverEnd) {
        record.cursor = static_cast<uint16_t>(next);
        PendingRequest nextRequest;
        nextRequest.kind = PendingKind::DISCOVER_DESC;
        record.pending.push_back(nextRequest);
        ATT_FindInformationRequest(event.connId, record.cursor, record.discoverEnd);
        return;
    }
    ++record.charIndex;
    RequestNextDescriptorsLocked(event.connId, record);
}

void GattClient::HandleReadResponse(const ClientEvent &event)
{
    bool descriptor = false;
    uint16_t handle = 0;
    std::vector<uint8_t> result;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto connection = connections_.find(event.connId);
        if (connection == connections_.end() || connection->second.pending.empty()) {
            return;
        }
        ConnectionRecord &record = connection->second;
        PendingRequest request = record.pending.front();
        switch (request.kind) {
            case PendingKind::READ_CHAR:
            case PendingKind::READ_DESC:
                record.pending.pop_front();
                record.readHandle = request.handle;
                record.readValue = event.value;
                descriptor = (request.kind == PendingKind::READ_DESC);
                break;
            case PendingKind::READ_BLOB_CHAR:
            case PendingKind::READ_BLOB_DESC:
                record.pending.pop_front();
                record.readValue.insert(record.readValue.end(), event.value.begin(), event.value.end());
                descriptor = (request.kind == PendingKind::READ_BLOB_DESC);
                break;
            default:
                return;
        }
        if (record.readValue.size() > kMaxAttributeLength) {
            record.readValue.resize(kMaxAttributeLength);
        }
        const size_t fullSize = (record.mtu > 1) ? static_cast<size_t>(record.mtu - 1) : 0;
        const bool full = !event.value.empty() && event.value.size() >= fullSize;
        if (full && record.readValue.size() < kMaxAttributeLength) {
            PendingRequest next;
            next.kind = descriptor ? PendingKind::READ_BLOB_DESC : PendingKind::READ_BLOB_CHAR;
            next.handle = record.readHandle;
            record.pending.push_back(next);
            ATT_ReadBlobRequest(event.connId, record.readHandle, static_cast<uint16_t>(record.readValue.size()));
            return;
        }
        handle = record.readHandle;
        result = record.readValue;
        record.readValue.clear();
        record.readHandle = 0;
    }
    DeliverRead(event.connId, 0, handle, descriptor, result);
}

void GattClient::HandleWriteResponse(uint16_t connId)
{
    PendingRequest request;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto connection = connections_.find(connId);
        if (connection == connections_.end() || connection->second.pending.empty()) {
            return;
        }
        request = connection->second.pending.front();
        if (request.kind != PendingKind::WRITE_CHAR && request.kind != PendingKind::WRITE_DESC) {
            return;
        }
        connection->second.pending.pop_front();
        found = true;
    }
    if (!found) {
        return;
    }
    if (request.kind == PendingKind::WRITE_CHAR) {
        DeliverWriteCharacteristic(connId, 0, request.handle);
    } else {
        DeliverWriteDescriptor(connId, 0, request.handle);
    }
}

void GattClient::HandlePrepareResponse(uint16_t connId)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto connection = connections_.find(connId);
    if (connection == connections_.end() || connection->second.pending.empty()) {
        return;
    }
    ConnectionRecord &record = connection->second;
    PendingRequest &request = record.pending.front();
    if (request.kind != PendingKind::PREPARE_CHAR && request.kind != PendingKind::PREPARE_DESC) {
        return;
    }
    request.offset += request.lastChunk;
    if (request.offset < request.value.size()) {
        SendPrepareChunkLocked(connId, record, request);
        return;
    }

    const PendingKind kind = request.kind;
    const uint16_t handle = request.handle;
    record.pending.pop_front();
    PendingRequest execute;
    execute.kind = (kind == PendingKind::PREPARE_CHAR) ? PendingKind::EXECUTE_CHAR : PendingKind::EXECUTE_DESC;
    execute.handle = handle;
    record.pending.push_back(execute);
    ATT_ExecuteWriteRequest(connId, 1);
}

void GattClient::HandleExecuteResponse(uint16_t connId)
{
    PendingRequest request;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto connection = connections_.find(connId);
        if (connection == connections_.end() || connection->second.pending.empty()) {
            return;
        }
        request = connection->second.pending.front();
        switch (request.kind) {
            case PendingKind::EXECUTE_CHAR:
            case PendingKind::EXECUTE_DESC:
            case PendingKind::EXECUTE_WRITE:
            case PendingKind::EXECUTE_SILENT:
                break;
            default:
                return;
        }
        connection->second.pending.pop_front();
        found = true;
    }
    if (!found) {
        return;
    }
    switch (request.kind) {
        case PendingKind::EXECUTE_CHAR:
            DeliverWriteCharacteristic(connId, 0, request.handle);
            break;
        case PendingKind::EXECUTE_DESC:
            DeliverWriteDescriptor(connId, 0, request.handle);
            break;
        case PendingKind::EXECUTE_WRITE:
            DeliverExecuteWrite(connId, 0);
            break;
        default:
            break;
    }
}

void GattClient::HandleNotification(const ClientEvent &event, bool isNotification)
{
    int clientIf = 0;
    RawAddress address {};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto connection = connections_.find(event.connId);
        if (connection == connections_.end()) {
            return;
        }
        clientIf = connection->second.clientIf;
        address = connection->second.address;
    }
    (void)clientIf;
    DeliverNotification(event.connId, address, event.attHandle, event.value, isNotification);
}

void GattClient::HandleTimeout(uint16_t connId)
{
    PendingRequest request;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto connection = connections_.find(connId);
        if (connection == connections_.end() || connection->second.pending.empty()) {
            return;
        }
        request = connection->second.pending.front();
        connection->second.pending.pop_front();
        found = true;
    }
    if (found) {
        HILOGW("%{public}s: request timeout on connId: %{public}d", __func__, static_cast<int>(connId));
        FailPendingRequest(connId, request, ATT_UNLIKELY_ERROR);
    }
}

void GattClient::HandleSendFailure(uint16_t connId)
{
    PendingRequest request;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto connection = connections_.find(connId);
        if (connection == connections_.end() || connection->second.pending.empty()) {
            return;
        }
        request = connection->second.pending.front();
        connection->second.pending.pop_front();
        found = true;
    }
    if (found) {
        HILOGW("%{public}s: send failed on connId: %{public}d", __func__, static_cast<int>(connId));
        FailPendingRequest(connId, request, ATT_UNLIKELY_ERROR);
    }
}

void GattClient::FailPendingRequest(uint16_t connId, const PendingRequest &request, uint8_t status)
{
    switch (request.kind) {
        case PendingKind::READ_CHAR:
        case PendingKind::READ_BLOB_CHAR:
            CompleteRead(connId, false, status, false);
            break;
        case PendingKind::READ_DESC:
        case PendingKind::READ_BLOB_DESC:
            CompleteRead(connId, true, status, false);
            break;
        case PendingKind::READ_BY_TYPE_UUID:
            DeliverRead(connId, status, request.handle, false, {});
            break;
        case PendingKind::WRITE_CHAR:
        case PendingKind::EXECUTE_CHAR:
            DeliverWriteCharacteristic(connId, status, request.handle);
            break;
        case PendingKind::WRITE_DESC:
        case PendingKind::EXECUTE_DESC:
            DeliverWriteDescriptor(connId, status, request.handle);
            break;
        case PendingKind::PREPARE_CHAR:
            DeliverWriteCharacteristic(connId, status, request.handle);
            QueueSilentExecute(connId);
            break;
        case PendingKind::PREPARE_DESC:
            DeliverWriteDescriptor(connId, status, request.handle);
            QueueSilentExecute(connId);
            break;
        case PendingKind::EXECUTE_WRITE:
            DeliverExecuteWrite(connId, status);
            break;
        case PendingKind::EXECUTE_SILENT:
            break;
        case PendingKind::MTU:
            DeliverMtu(connId, (status != 0) ? status : kConnectionFailureStatus, 0);
            break;
        default:
            AbortDiscovery(connId, status);
            break;
    }
}

void GattClient::CompleteRead(uint16_t connId, bool descriptor, uint8_t status, bool useAccumulated)
{
    uint16_t handle = 0;
    std::vector<uint8_t> value;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto connection = connections_.find(connId);
        if (connection == connections_.end()) {
            return;
        }
        ConnectionRecord &record = connection->second;
        if (useAccumulated) {
            value = record.readValue;
        }
        handle = record.readHandle;
        record.readValue.clear();
        record.readHandle = 0;
    }
    DeliverRead(connId, status, handle, descriptor, value);
}

void GattClient::AbortDiscovery(uint16_t connId, uint8_t status)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto connection = connections_.find(connId);
        if (connection == connections_.end()) {
            return;
        }
        connection->second.phase = DiscoveryPhase::DONE;
    }
    HILOGE("%{public}s: discovery aborted on connId: %{public}d, status: %{public}u", __func__,
        static_cast<int>(connId), status);
    DeliverSearchComplete(connId, status);
}

void GattClient::AdvanceDiscoveryAfterEmpty(uint16_t connId, PendingKind kind)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto connection = connections_.find(connId);
    if (connection == connections_.end()) {
        return;
    }
    ConnectionRecord &record = connection->second;
    switch (kind) {
        case PendingKind::DISCOVER_PRIMARY:
            record.cursor = kMinHandle;
            RequestGroupLocked(connId, record, false);
            break;
        case PendingKind::DISCOVER_SECONDARY:
            StartCharacteristicsLocked(connId, record);
            break;
        case PendingKind::DISCOVER_CHAR:
            ++record.serviceIndex;
            RequestNextServiceCharacteristicsLocked(connId, record);
            break;
        case PendingKind::DISCOVER_DESC:
            ++record.charIndex;
            RequestNextDescriptorsLocked(connId, record);
            break;
        default:
            break;
    }
}

void GattClient::StartDiscoveryLocked(uint16_t connId, ConnectionRecord &record)
{
    record.db.clear();
    record.halDb.clear();
    record.cursor = kMinHandle;
    record.discoverEnd = kMaxHandle;
    record.serviceIndex = 0;
    record.charIndex = 0;
    record.phase = DiscoveryPhase::PRIMARY;
    RequestGroupLocked(connId, record, true);
}

void GattClient::RequestGroupLocked(uint16_t connId, ConnectionRecord &record, bool primary)
{
    if (record.cursor < kMinHandle || record.cursor > kMaxHandle || record.cursor > record.discoverEnd) {
        if (primary) {
            record.cursor = kMinHandle;
            RequestGroupLocked(connId, record, false);
        } else {
            StartCharacteristicsLocked(connId, record);
        }
        return;
    }
    record.phase = primary ? DiscoveryPhase::PRIMARY : DiscoveryPhase::SECONDARY;
    PendingRequest request;
    request.kind = primary ? PendingKind::DISCOVER_PRIMARY : PendingKind::DISCOVER_SECONDARY;
    record.pending.push_back(request);
    BtUuid type = {};
    type.type = BT_UUID_16;
    type.uuid16 = primary ? kUuidPrimaryService : kUuidSecondaryService;
    ATT_ReadByGroupTypeRequest(connId, record.cursor, record.discoverEnd, &type);
}

void GattClient::StartCharacteristicsLocked(uint16_t connId, ConnectionRecord &record)
{
    record.serviceIndex = 0;
    record.charIndex = 0;
    record.phase = DiscoveryPhase::CHARACTERISTIC;
    RequestNextServiceCharacteristicsLocked(connId, record);
}

void GattClient::RequestNextServiceCharacteristicsLocked(uint16_t connId, ConnectionRecord &record)
{
    while (record.serviceIndex < record.db.size()) {
        const DbService &service = record.db[record.serviceIndex];
        const uint32_t start = static_cast<uint32_t>(service.startHandle) + 1;
        if (start <= service.endHandle && start <= kMaxHandle) {
            record.cursor = static_cast<uint16_t>(start);
            record.discoverEnd = service.endHandle;
            record.phase = DiscoveryPhase::CHARACTERISTIC;
            PendingRequest request;
            request.kind = PendingKind::DISCOVER_CHAR;
            record.pending.push_back(request);
            BtUuid type = {};
            type.type = BT_UUID_16;
            type.uuid16 = kUuidCharacteristic;
            ATT_ReadByTypeRequest(connId, record.cursor, record.discoverEnd, &type);
            return;
        }
        ++record.serviceIndex;
    }
    record.serviceIndex = 0;
    record.charIndex = 0;
    record.phase = DiscoveryPhase::DESCRIPTOR;
    RequestNextDescriptorsLocked(connId, record);
}

void GattClient::RequestNextDescriptorsLocked(uint16_t connId, ConnectionRecord &record)
{
    while (record.serviceIndex < record.db.size()) {
        DbService &service = record.db[record.serviceIndex];
        while (record.charIndex < service.characteristics.size()) {
            const DbCharacteristic &characteristic = service.characteristics[record.charIndex];
            const uint32_t start = static_cast<uint32_t>(characteristic.valueHandle) + 1;
            uint32_t end = service.endHandle;
            if (record.charIndex + 1 < service.characteristics.size()) {
                end = static_cast<uint32_t>(service.characteristics[record.charIndex + 1].declarationHandle) - 1;
            }
            if (start <= end && start <= kMaxHandle && end <= kMaxHandle) {
                record.cursor = static_cast<uint16_t>(start);
                record.discoverEnd = static_cast<uint16_t>(end);
                record.phase = DiscoveryPhase::DESCRIPTOR;
                PendingRequest request;
                request.kind = PendingKind::DISCOVER_DESC;
                record.pending.push_back(request);
                ATT_FindInformationRequest(connId, record.cursor, record.discoverEnd);
                return;
            }
            ++record.charIndex;
        }
        ++record.serviceIndex;
        record.charIndex = 0;
    }
    FinishDiscoveryLocked(connId, record, 0);
}

void GattClient::FinishDiscoveryLocked(uint16_t connId, ConnectionRecord &record, uint8_t status)
{
    record.phase = DiscoveryPhase::DONE;
    HILOGI("%{public}s: connId: %{public}d, services: %{public}zu", __func__, static_cast<int>(connId),
        record.db.size());
    DeliverSearchComplete(connId, status);
}

void GattClient::SendPrepareChunkLocked(uint16_t connId, ConnectionRecord &record, PendingRequest &request)
{
    const size_t limit = (record.mtu > 5) ? static_cast<size_t>(record.mtu - 5) : 1;
    const size_t remaining = request.value.size() - request.offset;
    const size_t chunk = std::min(limit, remaining);
    AttReadBlobReqPrepareWriteValue blob = {};
    blob.attHandle = request.handle;
    blob.offset = static_cast<uint16_t>(request.offset);
    Buffer *buffer = MakeBuffer(request.value.data() + request.offset, chunk);
    if (buffer == nullptr) {
        const PendingKind kind = request.kind;
        const uint16_t handle = request.handle;
        record.pending.pop_front();
        if (kind == PendingKind::PREPARE_CHAR) {
            DeliverWriteCharacteristic(connId, ATT_UNLIKELY_ERROR, handle);
        } else {
            DeliverWriteDescriptor(connId, ATT_UNLIKELY_ERROR, handle);
        }
        QueueSilentExecuteLocked(connId);
        return;
    }
    ATT_PrepareWriteRequest(connId, blob, buffer);
    BufferFree(buffer);
    request.lastChunk = static_cast<uint16_t>(chunk);
}

void GattClient::QueueSilentExecute(uint16_t connId)
{
    std::lock_guard<std::mutex> lock(mutex_);
    QueueSilentExecuteLocked(connId);
}

void GattClient::QueueSilentExecuteLocked(uint16_t connId)
{
    auto connection = connections_.find(connId);
    if (connection == connections_.end()) {
        return;
    }
    PendingRequest request;
    request.kind = PendingKind::EXECUTE_SILENT;
    connection->second.pending.push_back(request);
    ATT_ExecuteWriteRequest(connId, 0);
}

void GattClient::BuildHalDbLocked(ConnectionRecord &record)
{
    record.halDb.clear();
    for (const auto &service : record.db) {
        btgatt_db_element_t element = {};
        element.uuid = service.uuid;
        element.type = service.isPrimary ? BTGATT_DB_PRIMARY_SERVICE : BTGATT_DB_SECONDARY_SERVICE;
        element.attribute_handle = service.startHandle;
        element.start_handle = service.startHandle;
        element.end_handle = service.endHandle;
        record.halDb.push_back(element);
        for (const auto &characteristic : service.characteristics) {
            btgatt_db_element_t charElement = {};
            charElement.uuid = characteristic.uuid;
            charElement.type = BTGATT_DB_CHARACTERISTIC;
            charElement.attribute_handle = characteristic.valueHandle;
            charElement.properties = characteristic.properties;
            record.halDb.push_back(charElement);
            for (const auto &descriptor : characteristic.descriptors) {
                btgatt_db_element_t descElement = {};
                descElement.uuid = descriptor.uuid;
                descElement.type = BTGATT_DB_DESCRIPTOR;
                descElement.attribute_handle = descriptor.handle;
                record.halDb.push_back(descElement);
            }
        }
    }
}

void GattClient::DeliverOpen(uint16_t connId, int status, int clientIf, const RawAddress &address)
{
    Dispatch([connId, status, clientIf, address]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->open_cb != nullptr) {
            callbacks->open_cb(static_cast<int>(connId), status, clientIf, address);
        }
    });
}

void GattClient::DeliverCancelOpen(int status, int clientIf, const RawAddress &address)
{
    Dispatch([status, clientIf, address]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->cancel_open_cb != nullptr) {
            callbacks->cancel_open_cb(0, status, clientIf, address);
        }
    });
}

void GattClient::DeliverClose(uint16_t connId, int status, int clientIf, const RawAddress &address, int reason)
{
    Dispatch([connId, status, clientIf, address, reason]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->close_cb != nullptr) {
            callbacks->close_cb(static_cast<int>(connId), status, clientIf, address, reason);
        }
    });
}

void GattClient::DeliverSearchComplete(uint16_t connId, int status)
{
    Dispatch([connId, status]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->search_complete_cb != nullptr) {
            callbacks->search_complete_cb(static_cast<int>(connId), status);
        }
    });
}

void GattClient::DeliverRead(uint16_t connId, int status, uint16_t handle, bool descriptor,
    const std::vector<uint8_t> &value)
{
    Dispatch([connId, status, handle, descriptor, value]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks == nullptr) {
            return;
        }
        btgatt_read_params_t params = {};
        params.handle = handle;
        params.status = static_cast<uint8_t>(status);
        const size_t length = std::min(value.size(), kMaxAttributeLength);
        params.value.len = static_cast<uint16_t>(length);
        if (length > 0) {
            (void)memcpy_s(params.value.value, sizeof(params.value.value), value.data(), length);
        }
        if (descriptor) {
            if (callbacks->read_descriptor_cb != nullptr) {
                callbacks->read_descriptor_cb(static_cast<int>(connId), status, params);
            }
        } else if (callbacks->read_characteristic_cb != nullptr) {
            callbacks->read_characteristic_cb(static_cast<int>(connId), status, &params);
        }
    });
}

void GattClient::DeliverWriteCharacteristic(uint16_t connId, int status, uint16_t handle)
{
    Dispatch([connId, status, handle]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->write_characteristic_cb != nullptr) {
            btgatt_rsp_params_t params = {};
            callbacks->write_characteristic_cb(static_cast<int>(connId), status, handle, params);
        }
    });
}

void GattClient::DeliverWriteDescriptor(uint16_t connId, int status, uint16_t handle)
{
    Dispatch([connId, status, handle]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->write_descriptor_cb != nullptr) {
            callbacks->write_descriptor_cb(static_cast<int>(connId), status, handle);
        }
    });
}

void GattClient::DeliverExecuteWrite(uint16_t connId, int status)
{
    Dispatch([connId, status]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->execute_write_cb != nullptr) {
            callbacks->execute_write_cb(static_cast<int>(connId), status);
        }
    });
}

void GattClient::DeliverNotification(uint16_t connId, const RawAddress &address, uint16_t handle,
    const std::vector<uint8_t> &value, bool isNotification)
{
    Dispatch([connId, address, handle, value, isNotification]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks == nullptr || callbacks->notify_cb == nullptr) {
            return;
        }
        btgatt_notify_params_t params = {};
        params.bda = address;
        params.handle = handle;
        params.is_notify = isNotification ? 1 : 0;
        const size_t length = std::min(value.size(), kMaxAttributeLength);
        params.len = static_cast<uint16_t>(length);
        if (length > 0) {
            (void)memcpy_s(params.value, sizeof(params.value), value.data(), length);
        }
        callbacks->notify_cb(static_cast<int>(connId), params);
    });
}

void GattClient::DeliverMtu(uint16_t connId, int status, int mtu)
{
    Dispatch([connId, status, mtu]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->configure_mtu_cb != nullptr) {
            callbacks->configure_mtu_cb(static_cast<int>(connId), status, mtu);
        }
    });
}

void GattClient::DeliverRssi(int clientIf, const RawAddress &address, int rssi, int status)
{
    Dispatch([clientIf, address, rssi, status]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->read_remote_rssi_cb != nullptr) {
            callbacks->read_remote_rssi_cb(clientIf, address, rssi, status);
        }
    });
}

void GattClient::DeliverConnUpdated(uint16_t connId, uint16_t interval, uint16_t latency, uint16_t timeout,
    int status)
{
    Dispatch([connId, interval, latency, timeout, status]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->conn_updated_cb != nullptr) {
            callbacks->conn_updated_cb(
                static_cast<int>(connId), interval, latency, timeout, static_cast<uint8_t>(status));
        }
    });
}

void GattClient::DeliverPhyUpdated(uint16_t connId, uint8_t txPhy, uint8_t rxPhy, int status)
{
    Dispatch([connId, txPhy, rxPhy, status]() {
        const auto *callbacks = ClientCallbacks();
        if (callbacks != nullptr && callbacks->phy_updated_cb != nullptr) {
            callbacks->phy_updated_cb(static_cast<int>(connId), txPhy, rxPhy, static_cast<uint8_t>(status));
        }
    });
}

int BtifGattClientGetDeviceType(const RawAddress &bdAddr)
{
    (void)bdAddr;
    return 0;
}

bt_status_t BtifGattClientRegisterClient(const bluetooth::Uuid &uuid, bool eattSupport)
{
    return GetGattClient().RegisterClient(uuid, eattSupport);
}

bt_status_t BtifGattClientUnregisterClient(int clientIf)
{
    return GetGattClient().UnregisterClient(clientIf);
}

bt_status_t BtifGattClientConnect(int clientIf, const RawAddress &bdAddr, bool isDirect, int transport,
    bool opportunistic, int initiatingPhys)
{
    return GetGattClient().Connect(clientIf, bdAddr, isDirect, transport, opportunistic, initiatingPhys);
}

bt_status_t BtifGattClientDisconnect(int clientIf, const RawAddress &bdAddr, int connId)
{
    return GetGattClient().Disconnect(clientIf, bdAddr, connId);
}

bt_status_t BtifGattClientRefresh(int clientIf, const RawAddress &bdAddr)
{
    return GetGattClient().Refresh(clientIf, bdAddr);
}

bt_status_t BtifGattClientSearchService(int connId, const bluetooth::Uuid *filterUuid)
{
    return GetGattClient().SearchService(connId, filterUuid);
}

void BtifGattClientDiscoverServiceByUuid(int connId, const bluetooth::Uuid &uuid)
{
    (void)GetGattClient().DiscoverServiceByUuid(connId, uuid);
}

bt_status_t BtifGattClientReadCharacteristic(int connId, uint16_t handle, int authReq)
{
    return GetGattClient().ReadCharacteristic(connId, handle, authReq);
}

bt_status_t BtifGattClientReadUsingCharacteristicUuid(int connId, const bluetooth::Uuid &uuid, uint16_t sHandle,
    uint16_t eHandle, int authReq)
{
    return GetGattClient().ReadUsingCharacteristicUuid(connId, uuid, sHandle, eHandle, authReq);
}

bt_status_t BtifGattClientWriteCharacteristic(int connId, uint16_t handle, int writeType, int authReq,
    std::vector<uint8_t> value)
{
    return GetGattClient().WriteCharacteristic(connId, handle, writeType, authReq, value);
}

bt_status_t BtifGattClientReadDescriptor(int connId, uint16_t handle, int authReq)
{
    return GetGattClient().ReadDescriptor(connId, handle, authReq);
}

bt_status_t BtifGattClientWriteDescriptor(int connId, uint16_t handle, int authReq, std::vector<uint8_t> value)
{
    return GetGattClient().WriteDescriptor(connId, handle, authReq, value);
}

bt_status_t BtifGattClientExecuteWrite(int connId, int execute)
{
    return GetGattClient().ExecuteWrite(connId, execute);
}

bt_status_t BtifGattClientRegisterForNotification(int clientIf, const RawAddress &bdAddr, uint16_t handle)
{
    return GetGattClient().RegisterForNotification(clientIf, bdAddr, handle);
}

bt_status_t BtifGattClientDeregisterForNotification(int clientIf, const RawAddress &bdAddr, uint16_t handle)
{
    return GetGattClient().DeregisterForNotification(clientIf, bdAddr, handle);
}

bt_status_t BtifGattClientReadRemoteRssi(int clientIf, const RawAddress &bdAddr)
{
    return GetGattClient().ReadRemoteRssi(clientIf, bdAddr);
}

bt_status_t BtifGattClientConfigureMtu(int connId, int mtu)
{
    return GetGattClient().ConfigureMtu(connId, mtu);
}

bt_status_t BtifGattClientConnParameterUpdate(const RawAddress &bdAddr, int minInterval, int maxInterval,
    int latency, int timeout, uint16_t minCeLen, uint16_t maxCeLen)
{
    return GetGattClient().ConnParameterUpdate(bdAddr, minInterval, maxInterval, latency, timeout, minCeLen,
        maxCeLen);
}

bt_status_t BtifGattClientSetPreferredPhy(const RawAddress &bdAddr, uint8_t txPhy, uint8_t rxPhy,
    uint16_t phyOptions)
{
    return GetGattClient().SetPreferredPhy(bdAddr, txPhy, rxPhy, phyOptions);
}

bt_status_t BtifGattClientReadPhy(const RawAddress &bdAddr,
    std::function<void(uint8_t txPhy, uint8_t rxPhy, uint8_t status)> cb)
{
    return GetGattClient().ReadPhy(bdAddr, std::move(cb));
}

bt_status_t BtifGattClientTestCommand(int command, const btgatt_test_params_t &params)
{
    (void)command;
    (void)params;
    return BT_STATUS_UNSUPPORTED;
}

bt_status_t BtifGattClientGetGattDb(int connId)
{
    return GetGattClient().GetGattDb(connId);
}

bt_status_t BtifGattClientRegisterConnStateCb()
{
    return BT_STATUS_SUCCESS;
}

bt_status_t BtifGattClientDeregisterConnStateCb()
{
    return BT_STATUS_SUCCESS;
}

} // namespace

const btgatt_client_interface_t *BtifGetGattClientInterface()
{
    static const btgatt_client_interface_t table = {
        BtifGattClientRegisterClient,
        BtifGattClientUnregisterClient,
        BtifGattClientConnect,
        BtifGattClientDisconnect,
        BtifGattClientRefresh,
        BtifGattClientSearchService,
        BtifGattClientDiscoverServiceByUuid,
        BtifGattClientReadCharacteristic,
        BtifGattClientReadUsingCharacteristicUuid,
        BtifGattClientWriteCharacteristic,
        BtifGattClientReadDescriptor,
        BtifGattClientWriteDescriptor,
        BtifGattClientExecuteWrite,
        BtifGattClientRegisterForNotification,
        BtifGattClientDeregisterForNotification,
        BtifGattClientReadRemoteRssi,
        BtifGattClientGetDeviceType,
        BtifGattClientConfigureMtu,
        BtifGattClientConnParameterUpdate,
        BtifGattClientSetPreferredPhy,
        BtifGattClientReadPhy,
        BtifGattClientTestCommand,
        BtifGattClientGetGattDb,
        BtifGattClientRegisterConnStateCb,
        BtifGattClientDeregisterConnStateCb,
    };
    return &table;
}
