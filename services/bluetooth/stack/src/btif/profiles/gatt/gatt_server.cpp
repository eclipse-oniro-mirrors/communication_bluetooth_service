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
#include "btif/common/btif_task_scheduler.h"
#include "btif/core/core_pairing_manager.h"
#include "btif/core/core_util.h"
#include "buffer.h"
#include "btstack.h"
#include "log.h"
#include "securec.h"

namespace {

using bluetooth::Uuid;

constexpr int kServerIf = 1;
constexpr uint8_t kTransIdTransportTag = 0x01;
constexpr uint16_t kDefaultMtu = 23;
constexpr uint16_t kServerExchangeMtu = 0x0200;
constexpr uint8_t kFormatHandleUuid16 = 0x01;
constexpr uint8_t kFormatHandleUuid128 = 0x02;

constexpr uint16_t kUuidPrimaryService = 0x2800;
constexpr uint16_t kUuidSecondaryService = 0x2801;
constexpr uint16_t kUuidIncludeService = 0x2802;
constexpr uint16_t kUuidCharacteristic = 0x2803;
constexpr uint16_t kUuidCccd = 0x2902;

constexpr uint8_t kOpcodeExchangeMtuRequest = 0x02;
constexpr uint8_t kOpcodeFindInformationRequest = 0x04;
constexpr uint8_t kOpcodeFindByTypeValueRequest = 0x06;
constexpr uint8_t kOpcodeReadByTypeRequest = 0x08;
constexpr uint8_t kOpcodeReadRequest = 0x0A;
constexpr uint8_t kOpcodeReadBlobRequest = 0x0C;
constexpr uint8_t kOpcodeReadMultipleRequest = 0x0E;
constexpr uint8_t kOpcodeReadByGroupTypeRequest = 0x10;
constexpr uint8_t kOpcodeWriteRequest = 0x12;
constexpr uint8_t kOpcodePrepareWriteRequest = 0x16;
constexpr uint8_t kOpcodeExecuteWriteRequest = 0x18;

constexpr uint8_t kRequestTypeCharacteristicRead = 0x00;
constexpr uint8_t kRequestTypeCharacteristicWrite = 0x01;
constexpr uint8_t kRequestTypeDescriptorRead = 0x02;
constexpr uint8_t kRequestTypeDescriptorWrite = 0x03;

constexpr uint8_t kPropertyRead = 0x02;
constexpr uint8_t kPropertyWriteWithoutResponse = 0x04;
constexpr uint8_t kPropertyWrite = 0x08;

constexpr uint16_t kPermissionReadMask = 0x0007;
constexpr uint16_t kPermissionWriteMask = 0x007A;

bool IsReadable(uint16_t permissions)
{
    return (permissions & kPermissionReadMask) != 0;
}

bool IsWritable(uint16_t permissions)
{
    return (permissions & kPermissionWriteMask) != 0;
}

bool IsCccd(const Uuid &uuid)
{
    return uuid.Is16Bit() && uuid.As16Bit() == kUuidCccd;
}

size_t UuidLength(const Uuid &uuid)
{
    return uuid.Is16Bit() ? Uuid::kNumBytes16 : Uuid::kNumBytes128;
}

void AppendUuidLe(std::vector<uint8_t> &value, const Uuid &uuid)
{
    if (uuid.Is16Bit()) {
        const uint16_t uuid16 = uuid.As16Bit();
        value.push_back(static_cast<uint8_t>(uuid16 & 0xFF));
        value.push_back(static_cast<uint8_t>(uuid16 >> 8));
        return;
    }
    const Uuid::UUID128Bit bytes = uuid.To128BitLE();
    value.insert(value.end(), bytes.begin(), bytes.end());
}

std::vector<uint8_t> UuidToLeBytes(const Uuid &uuid)
{
    std::vector<uint8_t> value;
    value.reserve(UuidLength(uuid));
    AppendUuidLe(value, uuid);
    return value;
}

Uuid UuidFromBtUuid(const BtUuid &uuid)
{
    if (uuid.type == BT_UUID_16) {
        return Uuid::From16Bit(uuid.uuid16);
    }
    if (uuid.type == BT_UUID_32) {
        return Uuid::From32Bit(uuid.uuid32);
    }
    return Uuid::From128BitLE(uuid.uuid128);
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

uint8_t NormalizeErrorCode(int status)
{
    if (status > 0 && status <= 0xFF) {
        return static_cast<uint8_t>(status);
    }
    return ATT_UNLIKELY_ERROR;
}

void SendErrorResponse(uint16_t connId, uint8_t reqOpcode, uint16_t handle, uint8_t errorCode)
{
    AttError error = {reqOpcode, handle, errorCode};
    ATT_ErrorResponse(connId, &error);
}

bool SendValue(uint16_t connId, bool blob, const uint8_t *data, uint16_t len)
{
    Buffer *buffer = MakeBuffer(data, len);
    if (buffer == nullptr) {
        HILOGE("%{public}s: failed to build value buffer, len: %{public}u", __func__, len);
        return false;
    }
    if (blob) {
        ATT_ReadBlobResponse(connId, buffer);
    } else {
        ATT_ReadResponse(connId, buffer);
    }
    BufferFree(buffer);
    return true;
}

const btgatt_server_callbacks_t *ServerCallbacks()
{
    const btgatt_callbacks_t *callbacks = BtifGetGattCallbacks();
    return (callbacks == nullptr) ? nullptr : callbacks->server;
}

// Run on the callback lane; fall back to inline execution only when the queue is
// saturated, otherwise a registration or an ATT request would be dropped.
void Dispatch(const std::function<void()> &task)
{
    if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CALLBACK, task)) {
        task();
    }
}

struct DescriptorRecord {
    uint16_t handle = 0;
    Uuid uuid;
    uint16_t permissions = 0;
};

struct CharacteristicRecord {
    uint16_t declarationHandle = 0;
    uint16_t valueHandle = 0;
    uint8_t properties = 0;
    uint16_t permissions = 0;
    Uuid uuid;
    std::vector<DescriptorRecord> descriptors;
};

struct ServiceRecord {
    uint16_t handle = 0;
    uint16_t endHandle = 0;
    bool isPrimary = true;
    Uuid uuid;
    std::vector<CharacteristicRecord> characteristics;
};

enum class AttributeKind {
    SERVICE,
    CHARACTERISTIC_DECLARATION,
    CHARACTERISTIC_VALUE,
    DESCRIPTOR,
};

struct AttributeRef {
    AttributeKind kind = AttributeKind::SERVICE;
    size_t service = 0;
    size_t characteristic = 0;
    size_t descriptor = 0;
};

enum class PendingKind {
    READ,
    WRITE,
    PREPARE_WRITE,
    EXECUTE_WRITE,
};

struct PendingRequest {
    int transId = 0;
    PendingKind kind = PendingKind::READ;
    uint16_t handle = 0;
    uint16_t offset = 0;
    bool blob = false;
};

struct ConnectionRecord {
    RawAddress address {};
    uint16_t mtu = kDefaultMtu;
    std::map<uint16_t, uint16_t> cccd;  // descriptor handle -> configuration
    uint16_t indicationHandle = 0;
    std::deque<PendingRequest> pending;
};

class GattServer final {
public:
    void Register(const Uuid &appUuid)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            InitLocked();
        }
        const Uuid uuid = appUuid;
        Dispatch([uuid]() {
            const auto *callbacks = ServerCallbacks();
            if (callbacks != nullptr && callbacks->register_server_cb != nullptr) {
                callbacks->register_server_cb(0, kServerIf, uuid);
            }
        });
    }

    bt_status_t Unregister()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        services_.clear();
        attributes_.clear();
        connections_.clear();
        nextHandle_ = 1;
        return BT_STATUS_SUCCESS;
    }

    bt_status_t Connect(const RawAddress &address)
    {
        AttConnect parameters = {};
        parameters.leConnParaVar.connIntervalMin = 0x0018;
        parameters.leConnParaVar.connIntervalMax = 0x0028;
        parameters.leConnParaVar.connLatency = 0;
        parameters.leConnParaVar.supervisionTimeout = 0x01F4;

        BtAddr peer = CoreUtil::ToBtAddr(address);
        peer.type = CorePairingManager::GetLeAddressType(address);
        bluetooth::btif::gatt::NoteGattOutgoingLeConnection(bluetooth::btif::gatt::GattProfileRole::SERVER, peer);
        ATT_ConnectReq(BT_TRANSPORT_LE, &parameters, &peer, nullptr);
        return BT_STATUS_SUCCESS;
    }

    bt_status_t Disconnect(int connId)
    {
        ATT_DisconnectReq(static_cast<uint16_t>(connId));
        return BT_STATUS_SUCCESS;
    }

    bt_status_t AddService(const std::vector<btgatt_db_element_t> &elements)
    {
        if (elements.empty()) {
            return BT_STATUS_PARM_INVALID;
        }
        if (elements[0].type != BTGATT_DB_PRIMARY_SERVICE && elements[0].type != BTGATT_DB_SECONDARY_SERVICE) {
            return BT_STATUS_PARM_INVALID;
        }

        std::vector<btgatt_db_element_t> added = elements;
        std::unique_lock<std::mutex> lock(mutex_);
        uint32_t needed = 1;
        for (size_t i = 1; i < elements.size(); ++i) {
            if (elements[i].type == BTGATT_DB_CHARACTERISTIC) {
                needed += 2;
            } else if (elements[i].type == BTGATT_DB_DESCRIPTOR) {
                needed += 1;
            }
        }
        if (nextHandle_ == 0) {
            nextHandle_ = 1;
        }
        if (static_cast<uint32_t>(nextHandle_) + needed - 1 > 0xFFFF) {
            return BT_STATUS_NOMEM;
        }

        ServiceRecord service;
        service.handle = static_cast<uint16_t>(nextHandle_++);
        service.isPrimary = (elements[0].type == BTGATT_DB_PRIMARY_SERVICE);
        service.uuid = elements[0].uuid;
        added[0].attribute_handle = service.handle;
        added[0].start_handle = service.handle;

        size_t current = 0;
        bool hasCharacteristic = false;
        for (size_t i = 1; i < elements.size(); ++i) {
            if (elements[i].type == BTGATT_DB_CHARACTERISTIC) {
                CharacteristicRecord characteristic;
                characteristic.uuid = elements[i].uuid;
                characteristic.properties = elements[i].properties;
                characteristic.permissions = elements[i].permissions;
                characteristic.declarationHandle = static_cast<uint16_t>(nextHandle_++);
                characteristic.valueHandle = static_cast<uint16_t>(nextHandle_++);
                // The service layer derives the characteristic handle with FromValueHandle,
                // so the element must expose the value handle.
                added[i].attribute_handle = characteristic.valueHandle;
                service.characteristics.push_back(std::move(characteristic));
                current = service.characteristics.size() - 1;
                hasCharacteristic = true;
            } else if (elements[i].type == BTGATT_DB_DESCRIPTOR && hasCharacteristic) {
                DescriptorRecord descriptor;
                descriptor.uuid = elements[i].uuid;
                descriptor.permissions = elements[i].permissions;
                descriptor.handle = static_cast<uint16_t>(nextHandle_++);
                added[i].attribute_handle = descriptor.handle;
                service.characteristics[current].descriptors.push_back(std::move(descriptor));
            } else {
                HILOGW("%{public}s: unsupported element type: %{public}d at index: %{public}zu", __func__,
                    static_cast<int>(elements[i].type), i);
            }
        }
        service.endHandle = static_cast<uint16_t>(nextHandle_ - 1);
        added[0].end_handle = service.endHandle;
        services_.push_back(std::move(service));
        RebuildAttributesLocked();
        lock.unlock();

        HILOGI("%{public}s: service handle: %{public}#x, end handle: %{public}#x", __func__, added[0].attribute_handle,
            added[0].end_handle);
        Dispatch([added]() {
            const auto *callbacks = ServerCallbacks();
            if (callbacks != nullptr && callbacks->service_added_cb != nullptr) {
                callbacks->service_added_cb(0, kServerIf, added);
            }
        });
        return BT_STATUS_SUCCESS;
    }

    bt_status_t StopService(int serviceHandle)
    {
        return RemoveService(serviceHandle, false);
    }

    bt_status_t DeleteService(int serviceHandle)
    {
        return RemoveService(serviceHandle, true);
    }

    bt_status_t SendIndication(int attributeHandle, int connId, int confirm, const std::vector<uint8_t> &value)
    {
        const uint16_t connectHandle = static_cast<uint16_t>(connId);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto connection = connections_.find(connectHandle);
            if (connection == connections_.end()) {
                HILOGE("%{public}s: no connection, connId: %{public}d", __func__, connId);
                return BT_STATUS_FAIL;
            }
            if (confirm != 0) {
                if (connection->second.indicationHandle != 0) {
                    HILOGW("%{public}s: indication already pending, connId: %{public}d", __func__, connId);
                    return BT_STATUS_FAIL;
                }
                connection->second.indicationHandle = static_cast<uint16_t>(attributeHandle);
            }
        }

        Buffer *buffer = MakeBuffer(value.data(), value.size());
        if (buffer == nullptr) {
            HILOGE("%{public}s: failed to build value buffer, len: %{public}zu", __func__, value.size());
            if (confirm != 0) {
                std::lock_guard<std::mutex> lock(mutex_);
                connections_[connectHandle].indicationHandle = 0;
            }
            return BT_STATUS_FAIL;
        }
        if (confirm != 0) {
            ATT_HandleValueIndication(connectHandle, static_cast<uint16_t>(attributeHandle), buffer);
        } else {
            ATT_HandleValueNotification(connectHandle, static_cast<uint16_t>(attributeHandle), buffer);
        }
        BufferFree(buffer);

        if (confirm == 0) {
            // Notifications are not confirmed by the peer, the ATT layer only reports
            // failures; release the service layer immediately.
            Dispatch([connId]() {
                const auto *callbacks = ServerCallbacks();
                if (callbacks != nullptr && callbacks->indication_sent_cb != nullptr) {
                    callbacks->indication_sent_cb(connId, 0);
                }
            });
        }
        return BT_STATUS_SUCCESS;
    }

    bt_status_t SendResponse(int connId, int transId, int status, const btgatt_response_t &response)
    {
        PendingRequest pending;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!TakePendingLocked(static_cast<uint16_t>(connId), transId, pending)) {
                HILOGW("%{public}s: no pending request, connId: %{public}d, transId: %{public}d", __func__, connId,
                    transId);
                return BT_STATUS_FAIL;
            }
        }

        const uint16_t connectHandle = static_cast<uint16_t>(connId);
        const uint16_t handle = pending.handle;
        const bool success = (status == 0);
        const uint8_t errorCode = success ? 0 : NormalizeErrorCode(status);
        const uint16_t valueLength = std::min<uint16_t>(response.attr_value.len, BTGATT_MAX_ATTR_LEN);

        switch (pending.kind) {
            case PendingKind::READ: {
                const uint8_t reqOpcode = pending.blob ? kOpcodeReadBlobRequest : kOpcodeReadRequest;
                if (!success) {
                    SendErrorResponse(connectHandle, reqOpcode, handle, errorCode);
                } else if (!SendValue(connectHandle, pending.blob, response.attr_value.value, valueLength)) {
                    return BT_STATUS_FAIL;
                }
                break;
            }
            case PendingKind::WRITE:
                if (!success) {
                    SendErrorResponse(connectHandle, kOpcodeWriteRequest, handle, errorCode);
                } else {
                    ATT_WriteResponse(connectHandle);
                }
                break;
            case PendingKind::PREPARE_WRITE: {
                if (!success) {
                    SendErrorResponse(connectHandle, kOpcodePrepareWriteRequest, handle, errorCode);
                    break;
                }
                if (valueLength == 0) {
                    HILOGW("%{public}s: empty prepare write response, connId: %{public}d", __func__, connId);
                    break;
                }
                Buffer *buffer = MakeBuffer(response.attr_value.value, valueLength);
                if (buffer == nullptr) {
                    HILOGE("%{public}s: failed to build prepare write buffer", __func__);
                    break;
                }
                AttReadBlobReqPrepareWriteValue value;
                value.attHandle = handle;
                value.offset = response.attr_value.offset;
                ATT_PrepareWriteResponse(connectHandle, value, buffer);
                BufferFree(buffer);
                break;
            }
            case PendingKind::EXECUTE_WRITE:
                if (!success) {
                    SendErrorResponse(connectHandle, kOpcodeExecuteWriteRequest, 0, errorCode);
                } else {
                    ATT_ExecuteWriteResponse(connectHandle);
                }
                break;
            default:
                break;
        }
        return BT_STATUS_SUCCESS;
    }

    void OnLeConnectCompleted(uint16_t connectHandle, const AttLeConnectCallback &data)
    {
        if (data.status != LE_CONNECT_SUCCESS) {
            HILOGW("%{public}s: connect failed, connId: %{public}d, status: %{public}u", __func__,
                static_cast<int>(connectHandle), data.status);
            return;
        }
        const RawAddress peer = CoreUtil::ToRawAddress(data.addr);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ConnectionRecord &connection = connections_[connectHandle];
            connection = ConnectionRecord();
            connection.address = peer;
        }
        HILOGI("%{public}s: connId: %{public}d, address: %{public}s", __func__, static_cast<int>(connectHandle),
            peer.ToLogString().c_str());
        Dispatch([connectHandle, peer]() {
            const auto *callbacks = ServerCallbacks();
            if (callbacks != nullptr && callbacks->connection_cb != nullptr) {
                callbacks->connection_cb(static_cast<int>(connectHandle), kServerIf, 1, peer, 0);
            }
        });
    }

    void OnLeDisconnectCompleted(uint16_t connectHandle, const AttLeDisconnectCallback &data)
    {
        RawAddress peer {};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto connection = connections_.find(connectHandle);
            if (connection != connections_.end()) {
                peer = connection->second.address;
                connections_.erase(connection);
            }
        }
        const int reason = (data.status == LE_DISCONNECT_SUCCESS) ? static_cast<int>(data.reason) : 0;
        HILOGI("%{public}s: connId: %{public}d, address: %{public}s, reason: %{public}d", __func__,
            static_cast<int>(connectHandle), peer.ToLogString().c_str(), reason);
        Dispatch([connectHandle, peer, reason]() {
            const auto *callbacks = ServerCallbacks();
            if (callbacks != nullptr && callbacks->connection_cb != nullptr) {
                callbacks->connection_cb(static_cast<int>(connectHandle), kServerIf, 0, peer, reason);
            }
        });
    }

    void OnServerData(uint16_t connectHandle, uint16_t event, AttEventData *data, Buffer *buffer)
    {
        if (data == nullptr) {
            return;
        }
        switch (event) {
            case ATT_EXCHANGE_MTU_REQUEST_ID: {
                const uint16_t clientMtu = data->attExchangeMtuRequest.mtuSize;
                Dispatch([this, connectHandle, clientMtu]() { HandleExchangeMtu(connectHandle, clientMtu); });
                break;
            }
            case ATT_FIND_INFORMATION_REQUEST_ID: {
                const uint16_t start = data->attFindInformationRequest.findInformationRequest.startHandle;
                const uint16_t end = data->attFindInformationRequest.findInformationRequest.endHandle;
                Dispatch([this, connectHandle, start, end]() { HandleFindInformation(connectHandle, start, end); });
                break;
            }
            case ATT_FIND_BY_TYPE_VALUE_REQUEST_ID: {
                const uint16_t start = data->attFindByTypeValueRequest.findByTypeValueRequest.handleRange.startHandle;
                const uint16_t end = data->attFindByTypeValueRequest.findByTypeValueRequest.handleRange.endHandle;
                const uint16_t attType = data->attFindByTypeValueRequest.findByTypeValueRequest.attType;
                std::vector<uint8_t> value = CopyBuffer(buffer);
                Dispatch([this, connectHandle, start, end, attType, value]() {
                    HandleFindByTypeValue(connectHandle, start, end, attType, value);
                });
                break;
            }
            case ATT_READ_BY_TYPE_REQUEST_ID: {
                const uint16_t start = data->attReadByTypeRequest.readHandleRangeUuid.handleRange.startHandle;
                const uint16_t end = data->attReadByTypeRequest.readHandleRangeUuid.handleRange.endHandle;
                BtUuid requestUuid = {};
                if (data->attReadByTypeRequest.readHandleRangeUuid.uuid != nullptr) {
                    requestUuid = *data->attReadByTypeRequest.readHandleRangeUuid.uuid;
                }
                Dispatch([this, connectHandle, start, end, requestUuid]() {
                    HandleReadByType(connectHandle, start, end, requestUuid);
                });
                break;
            }
            case ATT_READ_REQUEST_ID: {
                const uint16_t handle = data->attReadRequest.readHandle.attHandle;
                Dispatch([this, connectHandle, handle]() { HandleRead(connectHandle, handle, false, 0); });
                break;
            }
            case ATT_READ_BLOB_REQUEST_ID: {
                const uint16_t handle = data->attReadBlobRequest.readBlob.attHandle;
                const uint16_t offset = data->attReadBlobRequest.readBlob.offset;
                Dispatch([this, connectHandle, handle, offset]() { HandleRead(connectHandle, handle, true, offset); });
                break;
            }
            case ATT_READ_MULTIPLE_REQUEST_ID:
                Dispatch([this, connectHandle]() {
                    SendErrorResponse(connectHandle, kOpcodeReadMultipleRequest, 0, ATT_REQUEST_NOT_SUPPORTED);
                });
                break;
            case ATT_READ_BY_GROUP_TYPE_REQUEST_ID: {
                const uint16_t start = data->attReadByGroupTypeRequest.readGroupRequest.handleRange.startHandle;
                const uint16_t end = data->attReadByGroupTypeRequest.readGroupRequest.handleRange.endHandle;
                BtUuid requestUuid = {};
                if (data->attReadByGroupTypeRequest.readGroupRequest.uuid != nullptr) {
                    requestUuid = *data->attReadByGroupTypeRequest.readGroupRequest.uuid;
                }
                Dispatch([this, connectHandle, start, end, requestUuid]() {
                    HandleReadByGroupType(connectHandle, start, end, requestUuid);
                });
                break;
            }
            case ATT_WRITE_REQUEST_ID: {
                const uint16_t handle = data->attWriteRequest.writeRequest.attHandle;
                std::vector<uint8_t> value = CopyBuffer(buffer);
                Dispatch([this, connectHandle, handle, value]() {
                    HandleWrite(connectHandle, handle, value, true);
                });
                break;
            }
            case ATT_WRITE_COMMAND_ID: {
                const uint16_t handle = data->attWriteCommand.writeCommand.attHandle;
                std::vector<uint8_t> value = CopyBuffer(buffer);
                Dispatch([this, connectHandle, handle, value]() {
                    HandleWrite(connectHandle, handle, value, false);
                });
                break;
            }
            case ATT_PREPARE_WRITE_REQUEST_ID: {
                const uint16_t handle = data->attPreprareWriteRequest.prepareWrite.handleValue.attHandle;
                const uint16_t offset = data->attPreprareWriteRequest.prepareWrite.offset;
                std::vector<uint8_t> value = CopyBuffer(buffer);
                Dispatch([this, connectHandle, handle, offset, value]() {
                    HandlePrepareWrite(connectHandle, handle, offset, value);
                });
                break;
            }
            case ATT_EXECUTE_WRITE_REQUEST_ID: {
                const bool execute = (data->attExecuteWriteRequest.excuteWrite.flag != 0);
                Dispatch([this, connectHandle, execute]() { HandleExecuteWrite(connectHandle, execute); });
                break;
            }
            case ATT_HANDLE_VALUE_CONFIRMATION_ID:
                Dispatch([this, connectHandle]() { HandleIndicationCompleted(connectHandle, true); });
                break;
            case ATT_TRANSACTION_TIME_OUT_ID:
                Dispatch([this, connectHandle]() { HandleIndicationCompleted(connectHandle, false); });
                break;
            default:
                // The ATT layer answers unknown opcodes itself; nothing to do here.
                HILOGW("%{public}s: unhandled event: %{public}#x", __func__, event);
                break;
        }
    }

private:
    void InitLocked()
    {
        if (initialized_) {
            return;
        }
        // ATT keeps a single connection callback slot shared with the GATT client,
        // so register through the hub which routes each link to its owner.
        bluetooth::btif::gatt::RegisterGattLeConnectionHandlers(
            bluetooth::btif::gatt::GattProfileRole::SERVER,
            [this](uint16_t connectHandle, uint8_t status, uint8_t role, const BtAddr &peer) {
                AttLeConnectCallback data = {};
                data.status = status;
                data.role = role;
                data.addr = peer;
                OnLeConnectCompleted(connectHandle, data);
            },
            [this](uint16_t connectHandle, uint8_t status, uint8_t reason) {
                AttLeDisconnectCallback data = {};
                data.status = status;
                data.reason = reason;
                OnLeDisconnectCompleted(connectHandle, data);
            });
        ATT_ServerDataRegister(&GattServer::ServerDataCallback, this);
        initialized_ = true;    }

    static void ServerDataCallback(uint16_t connectHandle, uint16_t event, void *eventData, Buffer *buffer,
        void *context)
    {
        if (context == nullptr) {
            return;
        }
        static_cast<GattServer *>(context)->OnServerData(connectHandle, event,
            static_cast<AttEventData *>(eventData), buffer);
    }

    bt_status_t RemoveService(int serviceHandle, bool deleted)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto service = std::find_if(services_.begin(), services_.end(),
                [serviceHandle](const ServiceRecord &record) { return record.handle == serviceHandle; });
            if (service != services_.end()) {
                services_.erase(service);
                RebuildAttributesLocked();
                for (auto &connection : connections_) {
                    connection.second.cccd.clear();
                }
            }
        }
        HILOGI("%{public}s: service handle: %{public}#x, deleted: %{public}d", __func__, serviceHandle, deleted);
        Dispatch([serviceHandle, deleted]() {
            const auto *callbacks = ServerCallbacks();
            if (callbacks == nullptr) {
                return;
            }
            if (deleted) {
                if (callbacks->service_deleted_cb != nullptr) {
                    callbacks->service_deleted_cb(0, kServerIf, serviceHandle);
                }
            } else if (callbacks->service_stopped_cb != nullptr) {
                callbacks->service_stopped_cb(0, kServerIf, serviceHandle);
            }
        });
        return BT_STATUS_SUCCESS;
    }

    void RebuildAttributesLocked()
    {
        attributes_.clear();
        for (size_t s = 0; s < services_.size(); ++s) {
            const ServiceRecord &service = services_[s];
            AttributeRef serviceRef;
            serviceRef.kind = AttributeKind::SERVICE;
            serviceRef.service = s;
            attributes_[service.handle] = serviceRef;
            for (size_t c = 0; c < service.characteristics.size(); ++c) {
                const CharacteristicRecord &characteristic = service.characteristics[c];
                AttributeRef declarationRef;
                declarationRef.kind = AttributeKind::CHARACTERISTIC_DECLARATION;
                declarationRef.service = s;
                declarationRef.characteristic = c;
                attributes_[characteristic.declarationHandle] = declarationRef;
                AttributeRef valueRef;
                valueRef.kind = AttributeKind::CHARACTERISTIC_VALUE;
                valueRef.service = s;
                valueRef.characteristic = c;
                attributes_[characteristic.valueHandle] = valueRef;
                for (size_t d = 0; d < characteristic.descriptors.size(); ++d) {
                    AttributeRef descriptorRef;
                    descriptorRef.kind = AttributeKind::DESCRIPTOR;
                    descriptorRef.service = s;
                    descriptorRef.characteristic = c;
                    descriptorRef.descriptor = d;
                    attributes_[characteristic.descriptors[d].handle] = descriptorRef;
                }
            }
        }
    }

    bool FindAttributeLocked(uint16_t handle, AttributeRef &ref) const
    {
        auto attribute = attributes_.find(handle);
        if (attribute == attributes_.end()) {
            return false;
        }
        ref = attribute->second;
        return true;
    }

    bool GetAttributeTypeLocked(const AttributeRef &ref, Uuid &uuid) const
    {
        switch (ref.kind) {
            case AttributeKind::SERVICE: {
                const ServiceRecord &service = services_[ref.service];
                uuid = Uuid::From16Bit(service.isPrimary ? kUuidPrimaryService : kUuidSecondaryService);
                return true;
            }
            case AttributeKind::CHARACTERISTIC_DECLARATION:
                uuid = Uuid::From16Bit(kUuidCharacteristic);
                return true;
            case AttributeKind::CHARACTERISTIC_VALUE:
                uuid = services_[ref.service].characteristics[ref.characteristic].uuid;
                return true;
            case AttributeKind::DESCRIPTOR:
                uuid = services_[ref.service].characteristics[ref.characteristic].descriptors[ref.descriptor].uuid;
                return true;
            default:
                return false;
        }
    }

    uint16_t GetMtuLocked(uint16_t connectHandle)
    {
        auto connection = connections_.find(connectHandle);
        if (connection == connections_.end()) {
            return kDefaultMtu;
        }
        return connection->second.mtu;
    }

    size_t PayloadLimitLocked(uint16_t connectHandle)
    {
        const uint16_t mtu = GetMtuLocked(connectHandle);
        return (mtu > 2) ? static_cast<size_t>(mtu - 2) : 0;
    }

    int NextTransIdLocked(uint8_t type)
    {
        serial_ = static_cast<uint16_t>((serial_ % 0x7FFF) + 1);
        return (static_cast<int>(serial_) << 16) | (static_cast<int>(type) << 8) | kTransIdTransportTag;
    }

    PendingRequest AddPendingLocked(uint16_t connectHandle, uint8_t type, PendingKind kind, uint16_t handle,
        uint16_t offset, bool blob)
    {
        PendingRequest pending;
        pending.transId = NextTransIdLocked(type);
        pending.kind = kind;
        pending.handle = handle;
        pending.offset = offset;
        pending.blob = blob;
        connections_[connectHandle].pending.push_back(pending);
        return pending;
    }

    bool TakePendingLocked(uint16_t connectHandle, int transId, PendingRequest &pending)
    {
        auto connection = connections_.find(connectHandle);
        if (connection == connections_.end()) {
            return false;
        }
        auto &requests = connection->second.pending;
        auto request = std::find_if(requests.begin(), requests.end(),
            [transId](const PendingRequest &entry) { return entry.transId == transId; });
        if (request == requests.end()) {
            return false;
        }
        pending = *request;
        requests.erase(request);
        return true;
    }

    void DropPending(uint16_t connectHandle, int transId)
    {
        auto connection = connections_.find(connectHandle);
        if (connection == connections_.end()) {
            return;
        }
        auto &requests = connection->second.pending;
        requests.erase(std::remove_if(requests.begin(), requests.end(),
            [transId](const PendingRequest &entry) { return entry.transId == transId; }), requests.end());
    }

    void HandleExchangeMtu(uint16_t connectHandle, uint16_t clientMtu)
    {
        if (clientMtu < kDefaultMtu) {
            SendErrorResponse(connectHandle, kOpcodeExchangeMtuRequest, 0, ATT_REQUEST_NOT_SUPPORTED);
            return;
        }
        const uint16_t negotiated = std::min(clientMtu, kServerExchangeMtu);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            connections_[connectHandle].mtu = negotiated;
        }
        ATT_ExchangeMTUResponse(connectHandle, kServerExchangeMtu);
        HILOGI("%{public}s: connId: %{public}d, client mtu: %{public}u, negotiated mtu: %{public}u", __func__,
            static_cast<int>(connectHandle), clientMtu, negotiated);
        Dispatch([connectHandle, negotiated]() {
            const auto *callbacks = ServerCallbacks();
            if (callbacks != nullptr && callbacks->mtu_changed_cb != nullptr) {
                callbacks->mtu_changed_cb(static_cast<int>(connectHandle), static_cast<int>(negotiated));
            }
        });
    }

    void HandleFindInformation(uint16_t connectHandle, uint16_t start, uint16_t end)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (start == 0 || start > end) {
            SendErrorResponse(connectHandle, kOpcodeFindInformationRequest, start, ATT_INVALID_HANDLE);
            return;
        }
        const size_t limit = PayloadLimitLocked(connectHandle);
        std::vector<AttHandleUuid> pairs;
        uint8_t format = kFormatHandleUuid16;
        size_t uuidLength = 0;
        size_t used = 0;
        for (auto attribute = attributes_.lower_bound(start); attribute != attributes_.end() && attribute->first <= end;
             ++attribute) {
            Uuid uuid;
            if (!GetAttributeTypeLocked(attribute->second, uuid)) {
                continue;
            }
            const size_t length = UuidLength(uuid);
            if (uuidLength == 0) {
                uuidLength = length;
                format = (length == Uuid::kNumBytes16) ? kFormatHandleUuid16 : kFormatHandleUuid128;
            } else if (length != uuidLength) {
                break;
            }
            if (used + 2 + uuidLength > limit) {
                break;
            }
            AttHandleUuid pair = {};
            pair.attHandle = attribute->first;
            if (uuidLength == Uuid::kNumBytes16) {
                pair.uuid.type = BT_UUID_16;
                pair.uuid.uuid16 = uuid.As16Bit();
            } else {
                pair.uuid.type = BT_UUID_128;
                const Uuid::UUID128Bit bytes = uuid.To128BitLE();
                std::copy(bytes.begin(), bytes.end(), pair.uuid.uuid128);
            }
            pairs.push_back(pair);
            used += 2 + uuidLength;
        }
        if (pairs.empty()) {
            SendErrorResponse(connectHandle, kOpcodeFindInformationRequest, start, ATT_ATTRIBUTE_NOT_FOUND);
            return;
        }
        ATT_FindInformationResponse(connectHandle, format, pairs.data(), static_cast<uint16_t>(pairs.size()));
    }

    void HandleFindByTypeValue(uint16_t connectHandle, uint16_t start, uint16_t end, uint16_t attType,
        const std::vector<uint8_t> &value)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (start == 0 || start > end) {
            SendErrorResponse(connectHandle, kOpcodeFindByTypeValueRequest, start, ATT_INVALID_HANDLE);
            return;
        }
        Uuid requested;
        if (value.size() == Uuid::kNumBytes16) {
            requested = Uuid::From16Bit(static_cast<uint16_t>(value[0] | (value[1] << 8)));
        } else if (value.size() == Uuid::kNumBytes128) {
            requested = Uuid::From128BitLE(value.data());
        } else {
            SendErrorResponse(connectHandle, kOpcodeFindByTypeValueRequest, start, ATT_ATTRIBUTE_NOT_FOUND);
            return;
        }

        const size_t limit = PayloadLimitLocked(connectHandle);
        std::vector<AttHandleInfo> handles;
        if (attType == kUuidPrimaryService) {
            for (const auto &service : services_) {
                if (!service.isPrimary || service.uuid != requested) {
                    continue;
                }
                if (service.handle < start || service.handle > end) {
                    continue;
                }
                if ((handles.size() + 1) * 4 > limit) {
                    break;
                }
                AttHandleInfo info = {};
                info.attHandle = service.handle;
                info.groupEndHandle = service.endHandle;
                handles.push_back(info);
            }
        }
        if (handles.empty()) {
            SendErrorResponse(connectHandle, kOpcodeFindByTypeValueRequest, start, ATT_ATTRIBUTE_NOT_FOUND);
            return;
        }
        ATT_FindByTypeValueResponse(connectHandle, handles.data(), static_cast<uint16_t>(handles.size()));
    }

    void HandleReadByGroupType(uint16_t connectHandle, uint16_t start, uint16_t end, const BtUuid &requestUuid)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (start == 0 || start > end) {
            SendErrorResponse(connectHandle, kOpcodeReadByGroupTypeRequest, start, ATT_INVALID_HANDLE);
            return;
        }
        if (requestUuid.type != BT_UUID_16 ||
            (requestUuid.uuid16 != kUuidPrimaryService && requestUuid.uuid16 != kUuidSecondaryService)) {
            SendErrorResponse(connectHandle, kOpcodeReadByGroupTypeRequest, start, ATT_UNSUPPORTED_GROUP_TYPE);
            return;
        }
        const bool primary = (requestUuid.uuid16 == kUuidPrimaryService);
        const size_t limit = PayloadLimitLocked(connectHandle);
        std::vector<AttReadGoupAttributeData> groups;
        std::vector<std::vector<uint8_t>> values;
        size_t entryLength = 0;
        for (const auto &service : services_) {
            if (service.isPrimary != primary) {
                continue;
            }
            if (service.handle < start || service.handle > end) {
                continue;
            }
            const size_t length = 4 + UuidLength(service.uuid);
            if (entryLength == 0) {
                entryLength = length;
            } else if (length != entryLength) {
                break;
            }
            if ((groups.size() + 1) * entryLength > limit) {
                break;
            }
            AttReadGoupAttributeData group = {};
            group.attHandle = service.handle;
            group.groupEndHandle = service.endHandle;
            groups.push_back(group);
            values.push_back(UuidToLeBytes(service.uuid));
        }
        if (groups.empty()) {
            SendErrorResponse(connectHandle, kOpcodeReadByGroupTypeRequest, start, ATT_ATTRIBUTE_NOT_FOUND);
            return;
        }
        for (size_t i = 0; i < groups.size(); ++i) {
            groups[i].attributeValue = values[i].data();
        }
        ATT_ReadByGroupTypeResponse(connectHandle, static_cast<uint8_t>(entryLength), groups.data(),
            static_cast<uint16_t>(groups.size()));
    }

    std::vector<uint8_t> BuildCharacteristicDeclaration(const CharacteristicRecord &characteristic) const
    {
        std::vector<uint8_t> value;
        value.reserve(3 + UuidLength(characteristic.uuid));
        value.push_back(characteristic.properties);
        value.push_back(static_cast<uint8_t>(characteristic.valueHandle & 0xFF));
        value.push_back(static_cast<uint8_t>(characteristic.valueHandle >> 8));
        AppendUuidLe(value, characteristic.uuid);
        return value;
    }

    void HandleReadByType(uint16_t connectHandle, uint16_t start, uint16_t end, const BtUuid &requestUuid)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (start == 0 || start > end) {
            SendErrorResponse(connectHandle, kOpcodeReadByTypeRequest, start, ATT_INVALID_HANDLE);
            return;
        }
        const size_t limit = PayloadLimitLocked(connectHandle);

        if (requestUuid.type == BT_UUID_16 && requestUuid.uuid16 == kUuidCharacteristic) {
            ReplyCharacteristicDeclarationsLocked(connectHandle, start, end, limit);
            return;
        }
        if (requestUuid.type == BT_UUID_16 &&
            (requestUuid.uuid16 == kUuidPrimaryService || requestUuid.uuid16 == kUuidSecondaryService)) {
            ReplyServiceDeclarationsLocked(connectHandle, start, end, limit, requestUuid.uuid16);
            return;
        }
        if (requestUuid.type == BT_UUID_16 && requestUuid.uuid16 == kUuidIncludeService) {
            SendErrorResponse(connectHandle, kOpcodeReadByTypeRequest, start, ATT_ATTRIBUTE_NOT_FOUND);
            return;
        }

        const Uuid requested = UuidFromBtUuid(requestUuid);
        for (auto attribute = attributes_.lower_bound(start); attribute != attributes_.end() && attribute->first <= end;
             ++attribute) {
            Uuid type;
            if (!GetAttributeTypeLocked(attribute->second, type) || type != requested) {
                continue;
            }
            if (attribute->second.kind == AttributeKind::CHARACTERISTIC_VALUE) {
                const auto &characteristic =
                    services_[attribute->second.service].characteristics[attribute->second.characteristic];
                if (!IsReadable(characteristic.permissions) || (characteristic.properties & kPropertyRead) == 0) {
                    SendErrorResponse(connectHandle, kOpcodeReadByTypeRequest, attribute->first,
                        ATT_READ_NOT_PERMITTED);
                } else {
                    // The service layer only answers plain reads, let the client fall back.
                    SendErrorResponse(connectHandle, kOpcodeReadByTypeRequest, attribute->first,
                        ATT_REQUEST_NOT_SUPPORTED);
                }
                return;
            }
            if (attribute->second.kind == AttributeKind::DESCRIPTOR) {
                const auto &descriptor = services_[attribute->second.service]
                                             .characteristics[attribute->second.characteristic]
                                             .descriptors[attribute->second.descriptor];
                if (!IsReadable(descriptor.permissions)) {
                    SendErrorResponse(connectHandle, kOpcodeReadByTypeRequest, attribute->first,
                        ATT_READ_NOT_PERMITTED);
                    return;
                }
                if (!IsCccd(descriptor.uuid)) {
                    SendErrorResponse(connectHandle, kOpcodeReadByTypeRequest, attribute->first,
                        ATT_REQUEST_NOT_SUPPORTED);
                    return;
                }
                const uint16_t configuration = GetCccdLocked(connectHandle, descriptor.handle);
                AttReadByTypeRspDataList entry = {};
                entry.attHandle.attHandle = descriptor.handle;
                uint8_t data[2] = {static_cast<uint8_t>(configuration & 0xFF),
                    static_cast<uint8_t>(configuration >> 8)};
                if (2 + sizeof(data) > limit) {
                    SendErrorResponse(connectHandle, kOpcodeReadByTypeRequest, start, ATT_ATTRIBUTE_NOT_FOUND);
                    return;
                }
                AttReadByTypeRspDataList list[1] = {entry};
                list[0].attributeValue = data;
                ATT_ReadByTypeResponse(connectHandle, static_cast<uint8_t>(2 + sizeof(data)), list, 1);
                return;
            }
        }
        SendErrorResponse(connectHandle, kOpcodeReadByTypeRequest, start, ATT_ATTRIBUTE_NOT_FOUND);
    }

    void ReplyCharacteristicDeclarationsLocked(uint16_t connectHandle, uint16_t start, uint16_t end, size_t limit)
    {
        std::vector<AttReadByTypeRspDataList> list;
        std::vector<std::vector<uint8_t>> values;
        size_t entryLength = 0;
        for (auto attribute = attributes_.lower_bound(start); attribute != attributes_.end() && attribute->first <= end;
             ++attribute) {
            if (attribute->second.kind != AttributeKind::CHARACTERISTIC_DECLARATION) {
                continue;
            }
            const auto &characteristic =
                services_[attribute->second.service].characteristics[attribute->second.characteristic];
            std::vector<uint8_t> value = BuildCharacteristicDeclaration(characteristic);
            const size_t length = 2 + value.size();
            if (entryLength == 0) {
                entryLength = length;
            } else if (length != entryLength) {
                break;
            }
            if ((list.size() + 1) * entryLength > limit) {
                break;
            }
            AttReadByTypeRspDataList entry = {};
            entry.attHandle.attHandle = attribute->first;
            list.push_back(entry);
            values.push_back(std::move(value));
        }
        if (list.empty()) {
            SendErrorResponse(connectHandle, kOpcodeReadByTypeRequest, start, ATT_ATTRIBUTE_NOT_FOUND);
            return;
        }
        for (size_t i = 0; i < list.size(); ++i) {
            list[i].attributeValue = values[i].data();
        }
        ATT_ReadByTypeResponse(connectHandle, static_cast<uint8_t>(entryLength), list.data(),
            static_cast<uint16_t>(list.size()));
    }

    void ReplyServiceDeclarationsLocked(uint16_t connectHandle, uint16_t start, uint16_t end, size_t limit,
        uint16_t serviceUuid)
    {
        std::vector<AttReadByTypeRspDataList> list;
        std::vector<std::vector<uint8_t>> values;
        size_t entryLength = 0;
        for (auto attribute = attributes_.lower_bound(start); attribute != attributes_.end() && attribute->first <= end;
             ++attribute) {
            const AttributeRef &ref = attribute->second;
            if (ref.kind != AttributeKind::SERVICE) {
                continue;
            }
            const ServiceRecord &service = services_[ref.service];
            const uint16_t expected = service.isPrimary ? kUuidPrimaryService : kUuidSecondaryService;
            if (expected != serviceUuid) {
                continue;
            }
            std::vector<uint8_t> value = UuidToLeBytes(service.uuid);
            const size_t length = 2 + value.size();
            if (entryLength == 0) {
                entryLength = length;
            } else if (length != entryLength) {
                break;
            }
            if ((list.size() + 1) * entryLength > limit) {
                break;
            }
            AttReadByTypeRspDataList entry = {};
            entry.attHandle.attHandle = attribute->first;
            list.push_back(entry);
            values.push_back(std::move(value));
        }
        if (list.empty()) {
            SendErrorResponse(connectHandle, kOpcodeReadByTypeRequest, start, ATT_ATTRIBUTE_NOT_FOUND);
            return;
        }
        for (size_t i = 0; i < list.size(); ++i) {
            list[i].attributeValue = values[i].data();
        }
        ATT_ReadByTypeResponse(connectHandle, static_cast<uint8_t>(entryLength), list.data(),
            static_cast<uint16_t>(list.size()));
    }

    uint16_t GetCccd(uint16_t connectHandle, uint16_t descriptorHandle)
    {
        auto connection = connections_.find(connectHandle);
        if (connection == connections_.end()) {
            return 0;
        }
        auto configuration = connection->second.cccd.find(descriptorHandle);
        return (configuration == connection->second.cccd.end()) ? 0 : configuration->second;
    }

    uint16_t GetCccdLocked(uint16_t connectHandle, uint16_t descriptorHandle)
    {
        return GetCccd(connectHandle, descriptorHandle);
    }

    void HandleRead(uint16_t connectHandle, uint16_t handle, bool blob, uint16_t offset)
    {
        const uint8_t reqOpcode = blob ? kOpcodeReadBlobRequest : kOpcodeReadRequest;
        std::unique_lock<std::mutex> lock(mutex_);
        AttributeRef ref;
        if (!FindAttributeLocked(handle, ref)) {
            lock.unlock();
            SendErrorResponse(connectHandle, reqOpcode, handle, ATT_INVALID_HANDLE);
            return;
        }

        if (ref.kind == AttributeKind::SERVICE) {
            std::vector<uint8_t> value = UuidToLeBytes(services_[ref.service].uuid);
            lock.unlock();
            ReplyLocalValue(connectHandle, handle, blob, offset, reqOpcode, value);
            return;
        }
        if (ref.kind == AttributeKind::CHARACTERISTIC_DECLARATION) {
            std::vector<uint8_t> value = BuildCharacteristicDeclaration(
                services_[ref.service].characteristics[ref.characteristic]);
            lock.unlock();
            ReplyLocalValue(connectHandle, handle, blob, offset, reqOpcode, value);
            return;
        }
        if (ref.kind == AttributeKind::CHARACTERISTIC_VALUE) {
            const auto &characteristic = services_[ref.service].characteristics[ref.characteristic];
            if (!IsReadable(characteristic.permissions) || (characteristic.properties & kPropertyRead) == 0) {
                lock.unlock();
                SendErrorResponse(connectHandle, reqOpcode, handle, ATT_READ_NOT_PERMITTED);
                return;
            }
            const PendingRequest pending = AddPendingLocked(connectHandle, kRequestTypeCharacteristicRead,
                PendingKind::READ, handle, offset, blob);
            const RawAddress peer = connections_[connectHandle].address;
            lock.unlock();
            SendReadRequestToService(pending, connectHandle, peer, true);
            return;
        }

        const DescriptorRecord &descriptor =
            services_[ref.service].characteristics[ref.characteristic].descriptors[ref.descriptor];
        if (!IsReadable(descriptor.permissions)) {
            lock.unlock();
            SendErrorResponse(connectHandle, reqOpcode, handle, ATT_READ_NOT_PERMITTED);
            return;
        }
        if (IsCccd(descriptor.uuid)) {
            const uint16_t configuration = GetCccdLocked(connectHandle, descriptor.handle);
            const std::vector<uint8_t> value = {static_cast<uint8_t>(configuration & 0xFF),
                static_cast<uint8_t>(configuration >> 8)};
            lock.unlock();
            ReplyLocalValue(connectHandle, descriptor.handle, blob, offset, reqOpcode, value);
            return;
        }
        const PendingRequest pending = AddPendingLocked(connectHandle, kRequestTypeDescriptorRead,
            PendingKind::READ, descriptor.handle, offset, blob);
        const RawAddress peer = connections_[connectHandle].address;
        lock.unlock();
        SendReadRequestToService(pending, connectHandle, peer, false);
    }

    void ReplyLocalValue(uint16_t connectHandle, uint16_t handle, bool blob, uint16_t offset, uint8_t reqOpcode,
        const std::vector<uint8_t> &value)
    {
        if (offset > value.size() || (offset == value.size() && blob)) {
            SendErrorResponse(connectHandle, reqOpcode, handle, ATT_INVALID_OFFSET);
            return;
        }
        const size_t remaining = value.size() - offset;
        if (remaining == 0) {
            SendErrorResponse(connectHandle, reqOpcode, handle, ATT_INVALID_OFFSET);
            return;
        }
        (void)SendValue(connectHandle, blob, value.data() + offset, static_cast<uint16_t>(remaining));
    }

    void SendReadRequestToService(const PendingRequest &pending, uint16_t connectHandle, const RawAddress &peer,
        bool characteristic)
    {
        const btgatt_server_callbacks_t *callbacks = ServerCallbacks();
        const bool available = (callbacks != nullptr) &&
            (characteristic ? (callbacks->request_read_characteristic_cb != nullptr)
                            : (callbacks->request_read_descriptor_cb != nullptr));
        if (!available) {
            DropPending(connectHandle, pending.transId);
            SendErrorResponse(connectHandle, pending.blob ? kOpcodeReadBlobRequest : kOpcodeReadRequest,
                pending.handle, ATT_REQUEST_NOT_SUPPORTED);
            return;
        }
        if (characteristic) {
            callbacks->request_read_characteristic_cb(static_cast<int>(connectHandle), pending.transId, peer,
                pending.handle, pending.offset, pending.blob);
        } else {
            callbacks->request_read_descriptor_cb(static_cast<int>(connectHandle), pending.transId, peer,
                pending.handle, pending.offset, pending.blob);
        }
    }

    void HandleWrite(uint16_t connectHandle, uint16_t handle, const std::vector<uint8_t> &value, bool needResponse)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        AttributeRef ref;
        if (!FindAttributeLocked(handle, ref)) {
            lock.unlock();
            if (needResponse) {
                SendErrorResponse(connectHandle, kOpcodeWriteRequest, handle, ATT_INVALID_HANDLE);
            }
            return;
        }

        if (ref.kind == AttributeKind::SERVICE || ref.kind == AttributeKind::CHARACTERISTIC_DECLARATION) {
            lock.unlock();
            if (needResponse) {
                SendErrorResponse(connectHandle, kOpcodeWriteRequest, handle, ATT_WRITE_NOT_PERMITTED);
            }
            return;
        }

        if (ref.kind == AttributeKind::CHARACTERISTIC_VALUE) {
            const auto &characteristic = services_[ref.service].characteristics[ref.characteristic];
            const bool allowed = needResponse ?
                (IsWritable(characteristic.permissions) && (characteristic.properties & kPropertyWrite) != 0) :
                ((characteristic.properties & kPropertyWriteWithoutResponse) != 0);
            if (!allowed) {
                lock.unlock();
                if (needResponse) {
                    SendErrorResponse(connectHandle, kOpcodeWriteRequest, handle, ATT_WRITE_NOT_PERMITTED);
                }
                return;
            }
            const PendingRequest pending = needResponse ?
                AddPendingLocked(connectHandle, kRequestTypeCharacteristicWrite, PendingKind::WRITE, handle, 0,
                    false) :
                PendingRequest();
            const RawAddress peer = connections_[connectHandle].address;
            lock.unlock();
            SendWriteRequestToService(connectHandle, peer, handle, value, needResponse, pending.transId, true);
            return;
        }

        const DescriptorRecord &descriptor =
            services_[ref.service].characteristics[ref.characteristic].descriptors[ref.descriptor];
        if (!IsWritable(descriptor.permissions)) {
            lock.unlock();
            if (needResponse) {
                SendErrorResponse(connectHandle, kOpcodeWriteRequest, handle, ATT_WRITE_NOT_PERMITTED);
            }
            return;
        }
        if (needResponse && IsCccd(descriptor.uuid)) {
            if (value.size() > sizeof(uint16_t)) {
                lock.unlock();
                SendErrorResponse(connectHandle, kOpcodeWriteRequest, handle, ATT_ATTRIBUTE_NOT_LONG);
                return;
            }
            uint16_t configuration = 0;
            for (size_t i = 0; i < value.size(); ++i) {
                configuration |= static_cast<uint16_t>(value[i]) << (8 * i);
            }
            connections_[connectHandle].cccd[descriptor.handle] = configuration;
            lock.unlock();
            ATT_WriteResponse(connectHandle);
            return;
        }
        const PendingRequest pending = needResponse ?
            AddPendingLocked(connectHandle, kRequestTypeDescriptorWrite, PendingKind::WRITE, descriptor.handle, 0,
                false) :
            PendingRequest();
        const RawAddress peer = connections_[connectHandle].address;
        lock.unlock();
        SendWriteRequestToService(connectHandle, peer, descriptor.handle, value, needResponse, pending.transId,
            false);
    }

    void SendWriteRequestToService(uint16_t connectHandle, const RawAddress &peer, uint16_t handle,
        const std::vector<uint8_t> &value, bool needResponse, int transId, bool characteristic)
    {
        const btgatt_server_callbacks_t *callbacks = ServerCallbacks();
        const bool available = (callbacks != nullptr) &&
            (characteristic ? (callbacks->request_write_characteristic_cb != nullptr)
                            : (callbacks->request_write_descriptor_cb != nullptr));
        if (!available) {
            if (needResponse) {
                DropPending(connectHandle, transId);
                SendErrorResponse(connectHandle, kOpcodeWriteRequest, handle, ATT_REQUEST_NOT_SUPPORTED);
            }
            return;
        }
        std::vector<uint8_t> copy = value;
        if (characteristic) {
            callbacks->request_write_characteristic_cb(static_cast<int>(connectHandle), transId, peer, handle, 0,
                needResponse, false, std::move(copy));
        } else {
            callbacks->request_write_descriptor_cb(static_cast<int>(connectHandle), transId, peer, handle, 0,
                needResponse, false, std::move(copy));
        }
    }

    void HandlePrepareWrite(uint16_t connectHandle, uint16_t handle, uint16_t offset,
        const std::vector<uint8_t> &value)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        AttributeRef ref;
        if (!FindAttributeLocked(handle, ref)) {
            lock.unlock();
            SendErrorResponse(connectHandle, kOpcodePrepareWriteRequest, handle, ATT_INVALID_HANDLE);
            return;
        }
        if (ref.kind == AttributeKind::SERVICE || ref.kind == AttributeKind::CHARACTERISTIC_DECLARATION) {
            lock.unlock();
            SendErrorResponse(connectHandle, kOpcodePrepareWriteRequest, handle, ATT_WRITE_NOT_PERMITTED);
            return;
        }
        bool characteristic = (ref.kind == AttributeKind::CHARACTERISTIC_VALUE);
        uint16_t permissions = 0;
        uint8_t properties = 0;
        if (characteristic) {
            const auto &record = services_[ref.service].characteristics[ref.characteristic];
            permissions = record.permissions;
            properties = record.properties;
        } else {
            permissions = services_[ref.service].characteristics[ref.characteristic].descriptors[ref.descriptor]
                              .permissions;
        }
        const bool allowed = characteristic ?
            (properties & kPropertyWrite) != 0 && IsWritable(permissions) : IsWritable(permissions);
        if (!allowed) {
            lock.unlock();
            SendErrorResponse(connectHandle, kOpcodePrepareWriteRequest, handle, ATT_WRITE_NOT_PERMITTED);
            return;
        }
        const PendingRequest pending = AddPendingLocked(connectHandle,
            characteristic ? kRequestTypeCharacteristicWrite : kRequestTypeDescriptorWrite, PendingKind::PREPARE_WRITE,
            handle, offset, false);
        const RawAddress peer = connections_[connectHandle].address;
        lock.unlock();

        const btgatt_server_callbacks_t *callbacks = ServerCallbacks();
        const bool available = (callbacks != nullptr) &&
            (characteristic ? (callbacks->request_write_characteristic_cb != nullptr)
                            : (callbacks->request_write_descriptor_cb != nullptr));
        if (!available) {
            DropPending(connectHandle, pending.transId);
            SendErrorResponse(connectHandle, kOpcodePrepareWriteRequest, handle, ATT_REQUEST_NOT_SUPPORTED);
            return;
        }
        std::vector<uint8_t> copy = value;
        if (characteristic) {
            callbacks->request_write_characteristic_cb(static_cast<int>(connectHandle), pending.transId, peer, handle,
                offset, true, true, std::move(copy));
        } else {
            callbacks->request_write_descriptor_cb(static_cast<int>(connectHandle), pending.transId, peer, handle,
                offset, true, true, std::move(copy));
        }
    }

    void HandleExecuteWrite(uint16_t connectHandle, bool execute)
    {
        int transId = 0;
        RawAddress peer {};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const PendingRequest pending = AddPendingLocked(connectHandle, kRequestTypeCharacteristicWrite,
                PendingKind::EXECUTE_WRITE, 0, 0, false);
            transId = pending.transId;
            peer = connections_[connectHandle].address;
        }
        const btgatt_server_callbacks_t *callbacks = ServerCallbacks();
        if (callbacks == nullptr || callbacks->request_exec_write_cb == nullptr) {
            DropPending(connectHandle, transId);
            SendErrorResponse(connectHandle, kOpcodeExecuteWriteRequest, 0, ATT_REQUEST_NOT_SUPPORTED);
            return;
        }
        callbacks->request_exec_write_cb(static_cast<int>(connectHandle), transId, peer, execute ? 1 : 0);
    }

    void HandleIndicationCompleted(uint16_t connectHandle, bool confirmed)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto connection = connections_.find(connectHandle);
            if (connection == connections_.end() || connection->second.indicationHandle == 0) {
                HILOGW("%{public}s: no pending indication, connId: %{public}d", __func__,
                    static_cast<int>(connectHandle));
                return;
            }
            connection->second.indicationHandle = 0;
        }
        const int status = confirmed ? 0 : 1;
        Dispatch([connectHandle, status]() {
            const auto *callbacks = ServerCallbacks();
            if (callbacks != nullptr && callbacks->indication_sent_cb != nullptr) {
                callbacks->indication_sent_cb(static_cast<int>(connectHandle), status);
            }
        });
    }

    std::mutex mutex_;
    bool initialized_ = false;
    uint16_t serial_ = 0;
    uint32_t nextHandle_ = 1;
    std::vector<ServiceRecord> services_;
    std::map<uint16_t, AttributeRef> attributes_;
    std::map<uint16_t, ConnectionRecord> connections_;
};

GattServer &GetGattServer()
{
    static GattServer server;
    return server;
}

bt_status_t BtifGattServerRegisterServer(const bluetooth::Uuid &uuid, bool eattSupport)
{
    (void)eattSupport;
    GetGattServer().Register(uuid);
    return BT_STATUS_SUCCESS;
}

bt_status_t BtifGattServerUnregisterServer(int serverIf)
{
    (void)serverIf;
    (void)GetGattServer().Unregister();
    return BT_STATUS_SUCCESS;
}

bt_status_t BtifGattServerConnect(int serverIf, const RawAddress &bdAddr, bool isDirect, int transport)
{
    (void)serverIf;
    (void)isDirect;
    if (transport != GATT_TRANSPORT_LE && transport != GATT_TRANSPORT_AUTO) {
        HILOGE("%{public}s: unsupported transport: %{public}d", __func__, transport);
        return BT_STATUS_UNSUPPORTED;
    }
    return GetGattServer().Connect(bdAddr);
}

bt_status_t BtifGattServerDisconnect(int serverIf, const RawAddress &bdAddr, int connId)
{
    (void)serverIf;
    (void)bdAddr;
    return GetGattServer().Disconnect(connId);
}

bt_status_t BtifGattServerAddService(int serverIf, std::vector<btgatt_db_element_t> service)
{
    (void)serverIf;
    return GetGattServer().AddService(service);
}

bt_status_t BtifGattServerStopService(int serverIf, int serviceHandle)
{
    (void)serverIf;
    return GetGattServer().StopService(serviceHandle);
}

bt_status_t BtifGattServerDeleteService(int serverIf, int serviceHandle)
{
    (void)serverIf;
    return GetGattServer().DeleteService(serviceHandle);
}

bt_status_t BtifGattServerSendIndication(int serverIf, int attributeHandle, int connId, int confirm,
    std::vector<uint8_t> value)
{
    (void)serverIf;
    return GetGattServer().SendIndication(attributeHandle, connId, confirm, value);
}

bt_status_t BtifGattServerSendResponse(int connId, int transId, int status, const btgatt_response_t &response)
{
    return GetGattServer().SendResponse(connId, transId, status, response);
}

bt_status_t BtifGattServerSetPreferredPhy(const RawAddress &bdAddr, uint8_t txPhy, uint8_t rxPhy,
    uint16_t phyOptions)
{
    (void)bdAddr;
    (void)txPhy;
    (void)rxPhy;
    (void)phyOptions;
    return BT_STATUS_UNSUPPORTED;
}

bt_status_t BtifGattServerReadPhy(const RawAddress &bdAddr, std::function<void(uint8_t, uint8_t, uint8_t)> cb)
{
    (void)bdAddr;
    (void)cb;
    return BT_STATUS_UNSUPPORTED;
}

} // namespace

const btgatt_server_interface_t *BtifGetGattServerInterface()
{
    static const btgatt_server_interface_t table = {
        BtifGattServerRegisterServer,
        BtifGattServerUnregisterServer,
        BtifGattServerConnect,
        BtifGattServerDisconnect,
        BtifGattServerAddService,
        BtifGattServerStopService,
        BtifGattServerDeleteService,
        BtifGattServerSendIndication,
        BtifGattServerSendResponse,
        BtifGattServerSetPreferredPhy,
        BtifGattServerReadPhy,
    };
    return &table;
}
