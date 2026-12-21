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
#define LOG_TAG "gatt_server_manager"
#endif

#include "att.h"
#include "att/att_common.h"
/* Prerequisite types for the hardware gatt headers (RawAddress,
 * bt_status_t, btgatt_db_element_t are declared in these, not in the
 * gatt headers themselves). */
#include "hardware/bluetooth.h"
#include "hardware/bt_common_types.h"
#include "types/raw_address.h"
#include "hardware/bt_gatt_server.h"
#include "log.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <new>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "btif/common/bt_log_addr.h"
#include "btif/profiles/gatt/gatt_common.h"
#include "gap_le_if.h"
#include "btif/core/core_util.h"
#include "btif/profiles/gatt/gatt_internal.h"
#include "gatt_server_manager.h"
#include "gatt_server_db_read.h"

#include <securec.h>

namespace OHOS {
namespace bluetooth {

/* Find Information response UUID format (see ATT Find Information Response, Core v5.2 Vol3 Part F
 * 3.4.3): 0x01 = handle-and-16-bit-UUID, 0x02 = handle-and-128-bit-UUID. */
constexpr uint8_t ATT_FIND_INFO_FORMAT_16BIT = 0x01;
constexpr uint8_t ATT_FIND_INFO_FORMAT_128BIT = 0x02;
/* Find Information response entry: attribute handle (2) + UUID (2 or 16). */
constexpr uint8_t ATT_HANDLE_VALUE_PAIR_16_LEN = 4;
constexpr uint8_t ATT_HANDLE_VALUE_PAIR_128_LEN = 18;

/* ATT field sizes (Core v5.2 Vol3 Part F). */
constexpr size_t UUID16_BYTE_LEN = 2;
constexpr size_t UUID128_BYTE_LEN = 16;
constexpr uint8_t BITS_PER_BYTE = 8;
constexpr uint8_t ATT_HANDLE_BYTE_LEN = 2;
constexpr uint8_t ATT_FIND_INFO_RSP_HEADER_LEN = 2;    /* opcode + format */
constexpr uint8_t ATT_READ_BY_TYPE_ENTRY_HEADER_LEN = 2; /* per-entry attribute handle */
constexpr uint8_t ATT_PDU_OVERHEAD_LEN = 3;
constexpr uint16_t PREPARE_WRITE_QUEUE_MAX_LEN = 512;
/* Core v6.0 Vol 3 Part F §3.2.9: the maximum length of an attribute value is 512 octets. */
constexpr uint16_t GATT_MAX_ATTR_VALUE_LEN = 512;
constexpr uint8_t CCCD_SUBSCRIBE_MIN_VALUE_LEN = 2;
/* Table 3.11 bit 1: Client Characteristic Configuration Indicate enable.
 * (Bit 0 is Notify; the old NOTIFY name described the wrong bit.) */
constexpr uint16_t CCCD_INDICATE_ENABLE_MASK = 0x0002;
constexpr uint8_t SERVICE_CHANGED_VALUE_BYTE_LEN = 4;  /* start handle(2) + end handle(2) */
constexpr uint8_t ATT_EXECUTE_WRITE_EXECUTE_FLAG = 0x01;
constexpr uint16_t ATT_MTU_DEFAULT_SIZE = 23;

/* Stack-local permission bits. Service-layer GattPermission values do NOT
 * match this layout; the plain readable/writable bits are translated at
 * registration (TranslatePlainPermissions below) - the service-layer security
 * bits (encrypted/MITM/signed) are ignored until their enforcement lands
 * (tracked separately). Bit 15 is the explicit no-access marker: unlike
 * permissions == 0, which keeps the legacy default-readable behaviour for
 * internal attributes, it denies read and write with the per-operation error
 * code through the existing required-bit check (Vol 3 Part G, Table 7.3). */
constexpr uint16_t GATT_ATTR_PERM_READABLE = 1 << 0;
constexpr uint16_t GATT_ATTR_PERM_WRITEABLE = 1 << 1;
constexpr uint16_t GATT_ATTR_PERM_ENCRYPTION = 1 << 2;
constexpr uint16_t GATT_ATTR_PERM_AUTHENTICATION = 1 << 3;
constexpr uint16_t GATT_ATTR_PERM_AUTHORIZATION = 1 << 4;
constexpr uint16_t GATT_ATTR_PERM_NOT_ACCESSIBLE = 1 << 15;

/* Translates service-layer GattPermission bits into the stack-local map.
 * Only the plain readable/writable bits carry over; the security bits are
 * dropped (the stack does not enforce them yet), matching the effective
 * behaviour before the translation existed. 0x01 = READABLE, 0x10 = WRITEABLE
 * in the service-layer layout. */
static uint16_t TranslatePlainPermissions(uint16_t gattPerm)
{
    uint16_t stackPerm = 0;
    if ((gattPerm & 0x01) != 0) {
        stackPerm |= GATT_ATTR_PERM_READABLE;
    }
    if ((gattPerm & 0x10) != 0) {
        stackPerm |= GATT_ATTR_PERM_WRITEABLE;
    }
    return stackPerm;
}

static void SendAttErrorResponse(uint16_t connectHandle, uint16_t cid, uint8_t reqOpcode,
    uint16_t handle, uint8_t errorCode)
{
    AttError err = {};
    err.reqOpcode = reqOpcode;
    err.attHandleInError = handle;
    err.errorCode = errorCode;
    ATT_ErrorResponseCid(connectHandle, cid, &err);
}

/* Copy the payload bytes out of an inbound ATT request buffer. */
static std::vector<uint8_t> CopyBufferValue(Buffer *buffer)
{
    std::vector<uint8_t> value;
    if (buffer != nullptr) {
        uint8_t *ptr = static_cast<uint8_t *>(BufferPtr(buffer));
        uint32_t len = BufferGetSize(buffer);
        value.assign(ptr, ptr + len);
    }
    return value;
}

/* Answer a READ request straight from the local database value. */
static void SendReadValueFromLocalDb(uint16_t connectHandle, uint16_t cid, uint16_t handle,
    const std::vector<uint8_t> &localValue)
{
    Buffer *buffer = BufferMalloc(static_cast<uint32_t>(localValue.size()));
    if (buffer == nullptr) {
        /* Vol 3 Part F §3.3: allocation failure is Insufficient Resources
         * (0x11), Handle In Error 0x0000. */
        SendAttErrorResponse(connectHandle, cid, READ_REQUEST, 0, ATT_INSUFFICIENT_RESOURECES);
        return;
    }
    /* An empty local value is a legal zero-length read response (Core v6.0
     * Vol 3 Part F Table 3.19: Attribute Value 0 to ATT_MTU-1). */
    if (!localValue.empty() && memcpy_s(BufferPtr(buffer), BufferGetSize(buffer),
        localValue.data(), localValue.size()) != EOK) {
        HILOGE("GattServerAttCallback: copy read value failed");
    } else {
        ATT_ReadResponseCid(connectHandle, cid, buffer);
    }
    BufferFree(buffer);
    HILOGI("GattServerAttCallback: READ response (auto from local DB) handle=%04x len=%{public}zu cid=%04x",
        handle, localValue.size(), cid);
}

GattServerManager::GattServerManager()
{
    InitReadByTypeHandlers();
}

/* Initial value carried by the service-layer registration element (bt_by-era
 * interface extension, field restored on both sides of the boundary). The
 * peer header version without the member compiles to an empty initial value,
 * which matches the peer never carrying one. */
template<typename T, typename = void> struct HasDbInitialValue : std::false_type {};
template<typename T> struct HasDbInitialValue<T, std::void_t<decltype(std::declval<const T>().value)>>
    : std::true_type {};

/* Templated so the member access is type-dependent: the discarded if-constexpr
 * branch is then skipped at instantiation when the peer header lacks the field. */
template<typename T>
static const std::vector<uint8_t> &DbElementInitialValue(const T &elem)
{
    static const std::vector<uint8_t> kEmptyInitialValue;
    if constexpr (HasDbInitialValue<T>::value) {
        return elem.value;
    } else {
        return kEmptyInitialValue;
    }
}

void GattServerManager::InitReadByTypeHandlers()
{
    readByTypeHandlers_[0x2800] = [this](uint16_t s, uint16_t e, uint16_t,
        std::vector<AttReadByTypeRspDataList> &r, uint16_t &len) {
            ReadServiceDeclarations(s, e, r, len);
        };
    readByTypeHandlers_[0x2801] = [this](uint16_t s, uint16_t e, uint16_t,
        std::vector<AttReadByTypeRspDataList> &r, uint16_t &len) {
            ReadServiceDeclarations(s, e, r, len);
        };
    readByTypeHandlers_[0x2802] = [this](uint16_t, uint16_t, uint16_t,
        std::vector<AttReadByTypeRspDataList> &r, uint16_t &len) {
            len = 0;
        };
    readByTypeHandlers_[0x2803] = [this](uint16_t s, uint16_t e, uint16_t,
        std::vector<AttReadByTypeRspDataList> &r, uint16_t &len) {
            ReadCharacteristicOrDescriptor(s, e, r, len);
        };
    const uint16_t descriptorUuids[] = {0x2804, 0x2805, 0x2806, 0x2807, 0x2808, 0x2809,
        0x2902};
    for (uint16_t uuid : descriptorUuids) {
        readByTypeHandlers_[uuid] = [this](uint16_t s, uint16_t e, uint16_t u,
            std::vector<AttReadByTypeRspDataList> &r, uint16_t &len) {
                ReadDescriptorDeclarations(s, e, u, r, len);
            };
    }
    /* The five GAP/GATT value UUIDs bypass the handler table: HandleAttReadByType
     * dispatches them to the access-checked candidate path directly. */
}

GattServerManager &GattServerManager::GetInstance()
{
    static GattServerManager instance;
    return instance;
}

void GattServerManager::RegisterAttServerCallbacks()
{
    std::lock_guard<std::mutex> lock(regMutex_);
    if (!attRegistered_) {
        /* ATT_ConnectRegister has a single global slot (g_attConnect): the later
         * registrant overwrites the earlier one (BtifGattInit enables the server
         * first and the client second, so the server's LE connect callback was
         * overwritten). The LE connect subscriber table is used instead: multiple
         * subscribers coexist and are independent of the client's global
         * registration. */
        ATT_LeConnectSubscribe(GattServerAttLeConnected, GattServerAttLeDisconnected, nullptr);
        ATT_ServerDataRegisterCid(GattServerAttCallbackCid, nullptr);
        attRegistered_ = true;
        HILOGI("RegisterAttServerCallbacks: ATT server callbacks registered (cid-aware, LE fan-out)");
    }
}

void GattServerManager::RefreshGapDeviceName()
{
    if (gapDeviceNameHandle_ == 0) {
        return;
    }
    std::string deviceName = CoreGetLocalDeviceNameCopy();
    if (deviceName.empty()) {
        deviceName = localName_;
    }
    std::vector<uint8_t> newValue(deviceName.begin(), deviceName.end());
    GattServerAttribute *attr = FindGattAttributeByHandle(gapDeviceNameHandle_);
    if (attr != nullptr && attr->value != newValue) {
        attr->value = newValue;
        HILOGI("RefreshGapDeviceName: updated name=%{public}s", deviceName.c_str());
    }
}

GattServerAttribute *GattServerManager::AllocateCharacteristic(GattServerService &svc,
    const ::bluetooth::Uuid &uuid, uint8_t properties, std::vector<uint8_t> initialValue)
{
    GattServerAttribute attr = {};
    attr.handle = nextAttHandle_++;
    attr.valueHandle = nextAttHandle_++;
    attr.uuid = uuid;
    attr.type = BTGATT_DB_CHARACTERISTIC;
    attr.properties = properties;
    attr.internal = true;
    attr.value = std::move(initialValue);
    svc.attributes.push_back(attr);
    return &svc.attributes.back();
}

GattServerAttribute *GattServerManager::AllocateDescriptor(GattServerService &svc,
    const ::bluetooth::Uuid &uuid, std::vector<uint8_t> initialValue)
{
    GattServerAttribute attr = {};
    attr.handle = nextAttHandle_++;
    attr.uuid = uuid;
    attr.type = BTGATT_DB_DESCRIPTOR;
    attr.internal = true;
    attr.value = std::move(initialValue);
    svc.attributes.push_back(attr);
    return &svc.attributes.back();
}

void GattServerManager::RegisterGenericAccessService()
{
    if (gapServiceRegistered_) {
        return;
    }
    gapServiceRegistered_ = true;

    GattServerService gs;
    gs.serverIf = 0;
    gs.uuid = ::bluetooth::Uuid::From16Bit(0x1800);
    gs.startHandle = nextAttHandle_;
    gs.serviceHandle = gs.startHandle;

    GattServerAttribute svc = {};
    svc.handle = nextAttHandle_++;
    svc.uuid = gs.uuid;
    svc.type = BTGATT_DB_PRIMARY_SERVICE;
    svc.internal = true;
    gs.attributes.push_back(svc);

    std::string deviceName = CoreGetLocalDeviceNameCopy();
    if (deviceName.empty()) {
        deviceName = localName_;
    }
    GattServerAttribute *devName = AllocateCharacteristic(gs,
        ::bluetooth::Uuid::From16Bit(0x2A00), 0x02,
        std::vector<uint8_t>(deviceName.begin(), deviceName.end()));
    /* Declared writable: name writes keep reaching the framework forward. */
    devName->permissions = GATT_ATTR_PERM_READABLE | GATT_ATTR_PERM_WRITEABLE;
    gapDeviceNameHandle_ = devName->valueHandle;

    GattServerAttribute *appearance = AllocateCharacteristic(gs,
        ::bluetooth::Uuid::From16Bit(0x2A01), 0x02, std::vector<uint8_t>{0x00, 0x00});
    appearance->permissions = GATT_ATTR_PERM_READABLE | GATT_ATTR_PERM_WRITEABLE;
    (void)appearance;

    gs.endHandle = nextAttHandle_ - 1;
    services_.push_back(gs);
    HILOGI("RegisterGenericAccessService: GAP service registered start=%04x end=%04x name=%{public}s",
        gs.startHandle, gs.endHandle, deviceName.c_str());
}

void GattServerManager::RegisterGenericAttributeService()
{
    if (gattServiceRegistered_) {
        return;
    }
    gattServiceRegistered_ = true;

    GattServerService gs;
    gs.serverIf = 0;
    gs.uuid = ::bluetooth::Uuid::From16Bit(0x1801);
    gs.startHandle = nextAttHandle_;
    gs.serviceHandle = gs.startHandle;

    GattServerAttribute svc = {};
    svc.handle = nextAttHandle_++;
    svc.uuid = gs.uuid;
    svc.type = BTGATT_DB_PRIMARY_SERVICE;
    svc.internal = true;
    gs.attributes.push_back(svc);

    /* Vol 3 Part G Table 7.3: Service Changed is Not Readable, Not Writable;
     * the declaration makes the generic permission check answer reads (0x02)
     * and writes (0x03) on every path. */
    GattServerAttribute *scAttr = AllocateCharacteristic(gs,
        ::bluetooth::Uuid::From16Bit(0x2A05), 0x20, std::vector<uint8_t>{0, 0, 0, 0});
    scAttr->permissions = GATT_ATTR_PERM_NOT_ACCESSIBLE;
    serviceChangedHandle_ = scAttr->valueHandle;

    GattServerAttribute *cccd = AllocateDescriptor(gs,
        ::bluetooth::Uuid::From16Bit(0x2902), std::vector<uint8_t>{0, 0});
    cccd->permissions = GATT_ATTR_PERM_READABLE | GATT_ATTR_PERM_WRITEABLE;
    serviceChangedCccdHandle_ = cccd->handle;

    /* Client Supported Features stays client-writable (Vol 3 Part G 7.2). */
    GattServerAttribute *csfAttr = AllocateCharacteristic(gs,
        ::bluetooth::Uuid::From16Bit(0x2B29), 0x0A, std::vector<uint8_t>{0});
    csfAttr->permissions = GATT_ATTR_PERM_READABLE | GATT_ATTR_PERM_WRITEABLE;

    /* Database Hash is server-managed read-only (Vol 3 Part G 7.3). */
    GattServerAttribute *dbhAttr = AllocateCharacteristic(gs,
        ::bluetooth::Uuid::From16Bit(0x2B2A), 0x02, std::vector<uint8_t>(16, 0));
    dbhAttr->permissions = GATT_ATTR_PERM_READABLE;
    databaseHashHandle_ = dbhAttr->valueHandle;

    gs.endHandle = nextAttHandle_ - 1;
    services_.push_back(gs);
    HILOGI("RegisterGenericAttributeService: GATT service registered start=%04x end=%04x",
        gs.startHandle, gs.endHandle);
    /* The database hash is computed by Enable() after releasing mutex_;
     * UpdateDatabaseHash locks mutex_ itself and must not run under it. */
}

void GattServerManager::NotifyServiceChanged()
{
    std::vector<uint16_t> subscribed;
    uint16_t start = 0xFFFF;
    uint16_t end = 0;
    uint16_t indicationHandle = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto &entry : serviceChangedSubscribed_) {
            if (entry.second) {
                subscribed.push_back(entry.first);
            }
        }
        for (auto &s : services_) {
            if (s.serverIf == 0) {
                continue;
            }
            if (s.startHandle < start) {
                start = s.startHandle;
            }
            if (s.endHandle > end) {
                end = s.endHandle;
            }
        }
        indicationHandle = serviceChangedHandle_;
    }
    if (subscribed.empty()) {
        return;
    }
    if (start > end) {
        return;
    }
    uint8_t val[SERVICE_CHANGED_VALUE_BYTE_LEN] = { static_cast<uint8_t>(start & 0xFF),
        static_cast<uint8_t>(start >> BITS_PER_BYTE), static_cast<uint8_t>(end & 0xFF),
        static_cast<uint8_t>(end >> BITS_PER_BYTE) };
    for (uint16_t connId : subscribed) {
        Buffer *buffer = BufferMalloc(SERVICE_CHANGED_VALUE_BYTE_LEN);
        if (buffer == nullptr) {
            continue;
        }
        if (memcpy_s(BufferPtr(buffer), BufferGetSize(buffer), val, SERVICE_CHANGED_VALUE_BYTE_LEN) != EOK) {
            HILOGE("NotifyServiceChanged: copy value failed");
            BufferFree(buffer);
            continue;
        }
        ATT_HandleValueIndication(connId, indicationHandle, buffer);
        BufferFree(buffer);
    }
}

void GattServerManager::Enable()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        RegisterAttServerCallbacks();
        RegisterGenericAccessService();
        RegisterGenericAttributeService();
    }
    /* Blocking GAP registration outside mutex_: GapRunTaskBlockProcess waits
     * for the Stack thread, whose ATT handlers take the same mutex_. Same
     * idiom as Register() calling RegisterAttServerCallbacks before its lock. */
    RegisterGapConnCallback();
    /* Database hash after releasing the lock: UpdateDatabaseHash locks mutex_
     * internally (snapshot + write-back), so holding it here self-deadlocks.
     * Same idiom as AddService/DeleteService. */
    UpdateDatabaseHash();
}

bt_status_t GattServerManager::Register(const ::bluetooth::Uuid &uuid, bool eattSupport)
{
    HILOGI("GattServerRegister uuid=%{public}s eattSupport=%{public}d", uuid.ToString().c_str(), eattSupport);
    const btgatt_server_callbacks_t gate = BtifGetGattServerCallbacksSnapshot();
    if (gate.register_server_cb == nullptr) {
        HILOGE("GattServerRegister: server callbacks not registered");
        return BT_STATUS_UNHANDLED;
    }
    RegisterAttServerCallbacks();
    int serverIf;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        serverIf = nextServerIf_++;
        if (nextServerIf_ == 0) {
            /* Skip the 0 sentinel on uint16 wraparound so a wrapped id never
             * collides with the invalid-serverIf convention. */
            nextServerIf_ = 1;
        }
        registeredServerIfs_.push_back(serverIf);
    }
    const btgatt_server_callbacks_t callbacks = BtifGetGattServerCallbacksSnapshot();
    if (callbacks.register_server_cb != nullptr) {
        callbacks.register_server_cb(0, serverIf, uuid);
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t GattServerManager::Unregister(int serverIf)
{
    HILOGI("GattServerUnregister serverIf=%{public}d", serverIf);
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = services_.begin(); it != services_.end();) {
        if (it->serverIf == serverIf) {
            it = services_.erase(it);
        } else {
            ++it;
        }
    }
    registeredServerIfs_.erase(std::remove(registeredServerIfs_.begin(),
        registeredServerIfs_.end(), serverIf), registeredServerIfs_.end());
    return BT_STATUS_SUCCESS;
}

bt_status_t GattServerManager::Connect(int serverIf, const RawAddress &bdAddr,
                                       bool isDirect, int transport)
{
    (void)serverIf;
    (void)isDirect;
    /* HAL transport is btgatt_transport_t; only LE is implemented. AUTO/BREDR → UNSUPPORTED
     * (do not silently treat non-LE as LE). Map GATT_TRANSPORT_LE → BT_TRANSPORT_LE for ATT. */
    if (transport != GATT_TRANSPORT_LE) {
        HILOGW("GattServerConnect: unsupported transportIn=%{public}d serverIf=%{public}d",
            transport, serverIf);
        return BT_STATUS_UNSUPPORTED;
    }
    const uint8_t attTransport = BT_TRANSPORT_LE;

    BtAddr peer = {};
    GattAddrTypeSource typeSource = GattAddrTypeSource::FALLBACK;
    if (!GattMakeBtAddr(bdAddr, peer, &typeSource)) {
        HILOGE("GattServerConnect: failed to copy device address");
        return BT_STATUS_PARM_INVALID;
    }

    /* Same preferred LE params as Client FillConnectParams (gatt_common.h). */
    AttConnect connectPara = {};
    connectPara.leConnParaVar.connIntervalMin = LE_CONN_INTERVAL_MIN;
    connectPara.leConnParaVar.connIntervalMax = LE_CONN_INTERVAL_MAX;
    connectPara.leConnParaVar.connLatency = LE_CONN_LATENCY_DEFAULT;
    connectPara.leConnParaVar.supervisionTimeout = LE_CONN_SUPERVISION_TIMEOUT;

    HILOGI("GattServerConnect: addr=%{public}s type=%{public}u typeSource=%{public}s "
           "transportIn=%{public}d attTransport=%{public}u",
        BtLogAnonAddr(bdAddr.ToString()).c_str(), peer.type, GattAddrTypeSourceToStr(typeSource),
        transport, attTransport);
    ATT_ConnectReq(attTransport, &connectPara, &peer, nullptr);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattServerManager::Disconnect(int serverIf, const RawAddress &bdAddr, int connId)
{
    (void)serverIf;
    (void)bdAddr;
    (void)connId;
    HILOGI("GattServerDisconnect connId=%{public}d", connId);
    if (connId > 0) {
        ATT_DisconnectReq(static_cast<uint16_t>(connId));
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t GattServerManager::AddService(int serverIf, std::vector<btgatt_db_element_t> service)
{
    HILOGI("GattServerAddService serverIf=%{public}d elements=%{public}zu",
        serverIf, service.size());
    if (service.empty()) {
        return BT_STATUS_FAIL;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        GattServerService gs;
        gs.serverIf = serverIf;
        gs.uuid = service[0].uuid;
        gs.startHandle = nextAttHandle_;
        for (auto &elem : service) {
            gs.attributes.push_back(BuildServiceElement(elem));
        }
        gs.endHandle = nextAttHandle_ - 1;
        gs.serviceHandle = gs.startHandle;
        services_.push_back(gs);
        HILOGI("GattServerAddService registered start=%04x end=%04x", gs.startHandle, gs.endHandle);
    }
    /* Hash and Service Changed run after releasing the lock so a slow CMAC
     * never blocks concurrent IPC callers against the database lock. */
    UpdateDatabaseHash();
    NotifyServiceChanged();
    const btgatt_server_callbacks_t callbacks = BtifGetGattServerCallbacksSnapshot();
    if (callbacks.service_added_cb != nullptr) {
        callbacks.service_added_cb(0, serverIf, service);
    }
    return BT_STATUS_SUCCESS;
}

GattServerAttribute GattServerManager::BuildServiceElement(btgatt_db_element_t &elem)
{
    GattServerAttribute attr = {};
    attr.handle = nextAttHandle_++;
    attr.uuid = elem.uuid;
    attr.type = elem.type;
    attr.properties = elem.properties;
    attr.permissions = TranslatePlainPermissions(elem.permissions);
    if (elem.type == BTGATT_DB_INCLUDED_SERVICE) {
        attr.includedHandle = elem.start_handle;
        attr.includedEndHandle = elem.end_handle;
    }
    const auto &initialValue = DbElementInitialValue(elem);
    if (!initialValue.empty()) {
        attr.value = initialValue;
    }
    if (elem.type == BTGATT_DB_CHARACTERISTIC) {
        /* A characteristic must expose a separate Characteristic Value
         * attribute (decl handle + 1) per Core v5.2 Vol3 Part G 3.3. */
        attr.valueHandle = nextAttHandle_++;
        elem.attribute_handle = attr.valueHandle;
    } else {
        elem.attribute_handle = attr.handle;
    }
    return attr;
}

bt_status_t GattServerManager::StopService(int serverIf, int serviceHandle)
{
    HILOGI("GattServerStopService serverIf=%{public}d handle=%{public}d", serverIf, serviceHandle);
    int status = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = FindGattServiceByStartHandle(static_cast<uint16_t>(serviceHandle));
        if (it == nullptr || it->serverIf != serverIf) {
            status = 0x85;
        } else {
            /* Peer access gate only; attributes stay in the database, so the
             * database hash is unchanged and no Service Changed is queued. */
            it->enabled = false;
        }
    }
    const btgatt_server_callbacks_t callbacks = BtifGetGattServerCallbacksSnapshot();
    if (callbacks.service_stopped_cb != nullptr) {
        callbacks.service_stopped_cb(status, serverIf, serviceHandle);
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t GattServerManager::DeleteService(int serverIf, int serviceHandle)
{
    HILOGI("GattServerDeleteService serverIf=%{public}d handle=%{public}d", serverIf, serviceHandle);
    int status = 0;
    bool removed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = services_.begin(); it != services_.end(); ++it) {
            if (it->serverIf == serverIf && it->startHandle == static_cast<uint16_t>(serviceHandle)) {
                services_.erase(it);
                removed = true;
                break;
            }
        }
    }
    if (removed) {
        UpdateDatabaseHash();
        NotifyServiceChanged();
    } else {
        /* Align with StopService's miss code: deleting a non-existent service
         * reports 0x85 instead of a bare success. */
        status = 0x85;
    }
    const btgatt_server_callbacks_t callbacks = BtifGetGattServerCallbacksSnapshot();
    if (callbacks.service_deleted_cb != nullptr) {
        callbacks.service_deleted_cb(status, serverIf, serviceHandle);
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t GattServerManager::SendIndication(int serverIf, int attributeHandle, int connId,
                                              int confirm, std::vector<uint8_t> value)
{
    (void)serverIf;
    uint16_t connectHandle = static_cast<uint16_t>(connId);
    uint16_t handle = static_cast<uint16_t>(attributeHandle);
    HILOGI("GattServerSendIndication connId=%{public}d handle=%04x confirm=%{public}d len=%{public}zu",
        connId, handle, confirm, value.size());
    /* A zero-length value is legal (Core v6.0 Vol 3 Part F Table 3.38:
     * Attribute Value 0 to ATT_MTU-3); a zero-size buffer carries a bare PDU. */
    Buffer *buffer = BufferMalloc(static_cast<uint32_t>(value.size()));
    if (buffer == nullptr) {
        return BT_STATUS_NOMEM;
    }
    if (!value.empty()) {
        if (memcpy_s(BufferPtr(buffer), BufferGetSize(buffer), value.data(), value.size()) != EOK) {
            HILOGE("GattServerSendIndication: copy value failed");
            BufferFree(buffer);
            return BT_STATUS_FAIL;
        }
    }
    if (confirm != 0) {
        /* Indication: the result is reported exactly once by the confirmation
         * path (success) or the send-failure / transaction-timeout path
         * (failure) - never synchronously here. */
        ATT_HandleValueIndication(connectHandle, handle, buffer);
    } else {
        /* Notification: fire-and-forget, keep the synchronous success report. */
        ATT_HandleValueNotification(connectHandle, handle, buffer);
        const btgatt_server_callbacks_t callbacks = BtifGetGattServerCallbacksSnapshot();
        if (callbacks.indication_sent_cb != nullptr) {
            callbacks.indication_sent_cb(connId, BT_STATUS_SUCCESS);
        }
    }
    BufferFree(buffer);
    return BT_STATUS_SUCCESS;
}

/* Report a send-response confirmation to the framework; the callback shape is
 * (status, handle) only. */
static void ReportResponseConfirmation(int status, uint16_t handle)
{
    const btgatt_server_callbacks_t callbacks = BtifGetGattServerCallbacksSnapshot();
    if (callbacks.response_confirmation_cb != nullptr) {
        callbacks.response_confirmation_cb(status, handle);
    }
}

/* Failure arm of SendResponse: the pending entry is already dequeued, so answer
 * the request with an Error Response and report the confirmation. */
bt_status_t GattServerManager::RespondAttErrorAndConfirm(uint16_t connectHandle, const PendingAttRequest &req,
    const btgatt_response_t &response, int status)
{
    SendAttErrorResponse(connectHandle, req.lecid, MapAttRequestEventToOpcode(req.event),
        response.attr_value.handle, static_cast<uint8_t>(status));
    ReportResponseConfirmation(status, response.attr_value.handle);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattServerManager::SendResponse(int connId, int transId, int status,
                                            const btgatt_response_t &response)
{
    PendingAttRequest req = {};
    bool found = false;
    uint16_t connectHandle = static_cast<uint16_t>(connId);
    {
        std::lock_guard<std::mutex> lock(pendingMutex_);
        auto it = pendingRequests_.find(static_cast<uint16_t>(transId));
        if (it != pendingRequests_.end()) {
            req = it->second;
            connectHandle = it->second.connectHandle;
            pendingRequests_.erase(it);
            found = true;
        }
    }
    if (!found) {
        /* Vol 3 Part F §3.4.4: a response PDU is sent only in reply to a received
         * request PDU. An unknown transId has no request in flight, so nothing may
         * be sent and no confirmation may be reported. */
        HILOGW("GattServerSendResponse: unknown transId=%{public}d", transId);
        return BT_STATUS_PARM_INVALID;
    }
    HILOGI("GattServerSendResponse connId=%{public}d transId=%{public}d status=%{public}d event=%04x",
        connId, transId, status, req.event);
    if (status != 0) {
        return RespondAttErrorAndConfirm(connectHandle, req, response, status);
    }
    bt_status_t result = BT_STATUS_SUCCESS;
    switch (req.event) {
        case ATT_READ_REQUEST_ID:
            result = SendReadOrBlobResponse(connectHandle, req.lecid, response, false);
            break;
        case ATT_READ_BLOB_REQUEST_ID:
            result = SendReadOrBlobResponse(connectHandle, req.lecid, response, true);
            break;
        case ATT_WRITE_REQUEST_ID:
            if (req.commitCccdOnResponse) {
                UpdateCccdValue(req.connectHandle, req.cccdHandle, req.cccdValue);
            }
            ATT_WriteResponseCid(connectHandle, req.lecid);
            break;
        default:
            break;
    }
    if (result != BT_STATUS_SUCCESS) {
        /* Vol 3 Part F §3.3 (69193-69195): allocation failure answers Insufficient
         * Resources (0x11) with Handle In Error 0x0000; the next clause (69197+)
         * maps a processing failure to Unlikely Error (0x0E). The pending entry
         * is already erased, so this error response is the only reply the peer
         * gets for the request. */
        uint8_t errorCode = (result == BT_STATUS_NOMEM) ? ATT_INSUFFICIENT_RESOURECES : ATT_UNLIKELY_ERROR;
        SendAttErrorResponse(connectHandle, req.lecid, MapAttRequestEventToOpcode(req.event), 0, errorCode);
        return result;
    }
    ReportResponseConfirmation(status, response.attr_value.handle);
    return result;
}

bt_status_t GattServerManager::SendReadOrBlobResponse(uint16_t connectHandle, uint16_t lecid,
    const btgatt_response_t &response, bool isBlob)
{
    uint32_t len = response.attr_value.len;
    /* A zero-length value is legal (Core v6.0 Vol 3 Part F Table 3.19:
     * Attribute Value 0 to ATT_MTU-1); a zero-size buffer carries a bare PDU. */
    Buffer *buffer = BufferMalloc(len);
    if (buffer == nullptr) {
        return BT_STATUS_NOMEM;
    }
    if (len > 0 &&
        memcpy_s(BufferPtr(buffer), BufferGetSize(buffer), response.attr_value.value, len) != EOK) {
        HILOGE("GattServerSendResponse: copy read value failed");
        BufferFree(buffer);
        return BT_STATUS_FAIL;
    }
    if (isBlob) {
        ATT_ReadBlobResponseCid(connectHandle, lecid, buffer);
    } else {
        ATT_ReadResponseCid(connectHandle, lecid, buffer);
    }
    BufferFree(buffer);
    return BT_STATUS_SUCCESS;
}

bt_status_t GattServerManager::SetPreferredPhy(const RawAddress &bdAddr, uint8_t txPhy,
                                               uint8_t rxPhy, uint16_t phyOptions)
{
    BtAddr addr = {};
    /* Same type resolution as Connect: GapAddrCompare rejects type mismatch. */
    if (!GattMakeBtAddr(bdAddr, addr)) {
        HILOGE("SetPreferredPhy: failed to copy device address");
        return BT_STATUS_FAIL;
    }
    int ret = GAPIF_LeSetPhy(&addr, GAP_LE_ALL_PHY_USE_REQUESTED, txPhy, rxPhy, phyOptions);
    HILOGI("GattServerSetPreferredPhy tx=%u rx=%u ret=%{public}d addr.type=%hhu",
        txPhy, rxPhy, ret, addr.type);
    return ret == BT_SUCCESS ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

bt_status_t GattServerManager::ReadPhy(
    const RawAddress &bdAddr,
    GattReadPhyCallback cb)
{
    HILOGI("[SRV_READ_PHY] enter addr=%{public}s", BtLogAnonAddr(bdAddr.ToString()).c_str());
    BtAddr addr = {};
    /* Same type resolution as Connect: GapAddrCompare rejects type mismatch. */
    if (!GattMakeBtAddr(bdAddr, addr)) {
        HILOGE("[SRV_READ_PHY] failed to copy device address");
        return BT_STATUS_FAIL;
    }

    if (!cb) {
        HILOGW("[SRV_READ_PHY] no cb, dropping async completion");
        return BT_STATUS_SUCCESS;
    }

    Alarm *alarm = AlarmCreate("gattSrvRdPhy", false);
    if (alarm == nullptr) {
        HILOGE("[SRV_READ_PHY] AlarmCreate failed, framework will report failure");
        return BT_STATUS_FAIL;
    }

    RawAddress *bdaPtr = new (std::nothrow) RawAddress(bdAddr);
    if (bdaPtr == nullptr) {
        HILOGE("[SRV_READ_PHY] alloc addr failed, framework will report failure");
        AlarmDelete(alarm);
        return BT_STATUS_FAIL;
    }

    /* Register the pending entry before issuing GAP so a fast completion
     * cannot arrive ahead of the registration and be dropped as unknown. */
    bool firstForAddr = false;
    if (!RegisterPendingServerReadPhy(bdAddr, cb, alarm, bdaPtr, &firstForAddr)) {
        return BT_STATUS_FAIL;
    }
    if (!firstForAddr) {
        /* Same address already in flight: the outstanding command's completion
         * fans out to every queued entry, so no second command is issued. */
        return BT_STATUS_SUCCESS;
    }
    int rc = GAPIF_LeReadPhy(&addr);
    if (rc != BT_SUCCESS) {
        HILOGE("[SRV_READ_PHY] GAPIF_LeReadPhy ret=%{public}d, framework will report failure", rc);
        /* removed=false means the timeout already removed this entry and
         * reported the failure - returning FAIL here would double-report. */
        bool removed = TeardownOwnPendingServerReadPhy(bdAddr, alarm, bdaPtr);
        return removed ? BT_STATUS_FAIL : BT_STATUS_SUCCESS;
    }
    return BT_STATUS_SUCCESS;
}

void GattServerManager::RegisterGapConnCallback()
{
    std::lock_guard<std::mutex> lock(regMutex_);
    if (gapLeConnRegistered_) {
        return;
    }
    static GapLeConnCallback gapLeConnCb = {};
    gapLeConnCb.lePhyUpdateComplete = GattServerManager::GapLePhyUpdateComplete;
    gapLeConnCb.leReadPhyResult = GattServerManager::GapLeReadPhyResultCallback;
    uint8_t handle = GAP_LE_CONN_CALLBACK_EX_HANDLE_INVALID;
    int ret = GAPIF_RegisterLeConnCallbackEx(&gapLeConnCb, nullptr, &handle);
    if (ret == BT_SUCCESS) {
        gapLeConnRegistered_ = true;
        HILOGI("RegisterGapConnCallback registered handle=%hhu", handle);
    } else {
        HILOGE("RegisterGapConnCallback failed ret=%{public}d", ret);
    }
}

uint16_t GattServerManager::AllocateTransId(const PendingAttRequest &req)
{
    std::lock_guard<std::mutex> lock(pendingMutex_);
    uint16_t transId = nextTransId_++;
    if (nextTransId_ == 0) {
        nextTransId_ = 1;
    }
    /* Skip ids still in flight so a wrapped-around transId never overwrites
     * a pending request and misroutes its response to a new connection. */
    while (pendingRequests_.count(transId) != 0) {
        transId = nextTransId_++;
        if (nextTransId_ == 0) {
            nextTransId_ = 1;
        }
    }
    pendingRequests_[transId] = req;
    return transId;
}

bool GattServerManager::IsDescriptorHandle(uint16_t handle)
{
    for (auto &s : services_) {
        for (auto &a : s.attributes) {
            if (a.handle == handle || a.valueHandle == handle) {
                /* A characteristic value handle resolves to its declaration
                 * attribute, which is not a descriptor. */
                return (a.valueHandle == 0) && (a.type == BTGATT_DB_DESCRIPTOR);
            }
        }
    }
    return false;
}

GattServerService *GattServerManager::FindGattServiceByStartHandle(uint16_t startHandle)
{
    for (auto &s : services_) {
        if (s.startHandle == startHandle) {
            return &s;
        }
    }
    return nullptr;
}

GattServerAttribute *GattServerManager::FindGattAttributeByHandle(uint16_t handle)
{
    for (auto &s : services_) {
        for (auto &a : s.attributes) {
            if (a.handle == handle || a.valueHandle == handle) {
                return &a;
            }
        }
    }
    return nullptr;
}

GattServerAttribute *GattServerManager::FindEnabledGattAttributeByHandle(uint16_t handle)
{
    for (auto &s : services_) {
        if (!s.enabled) {
            continue;
        }
        for (auto &a : s.attributes) {
            if (a.handle == handle || a.valueHandle == handle) {
                return &a;
            }
        }
    }
    return nullptr;
}

RawAddress GattServerManager::GetPeerAddr(uint16_t connectHandle)
{
    BtAddr addr = GetPeerBtAddr(connectHandle);
    return RawAddress(addr.addr);
}

BtAddr GattServerManager::GetPeerBtAddr(uint16_t connectHandle)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = connectedPeerAddrs_.find(connectHandle);
    return (it != connectedPeerAddrs_.end()) ? it->second : BtAddr {};
}

uint16_t GattServerManager::GetNegotiatedMtu(uint16_t connectHandle, uint16_t cid)
{
    /* ATT_MTU is per ATT bearer. Prefer the ATT layer's bearer state so EATT
     * channels do not inherit the UATT negotiated MTU. */
    AttConnectInfo *bearer = AttGetConnectInfoByConnectHandleAndLeCid(connectHandle, cid);
    if (bearer != nullptr && bearer->mtu >= ATT_MTU_DEFAULT_SIZE) {
        return std::min<uint16_t>(bearer->mtu, ATT_MTU_MAX_SIZE);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = negotiatedMtu_.find(connectHandle);
    return (it != negotiatedMtu_.end()) ? it->second : ATT_MTU_DEFAULT_SIZE;
}

uint8_t GattServerManager::CheckAttAccess(const BtAddr &peer, uint16_t permissions, bool internal, bool isRead)
{
    if (permissions == 0) {
        /* Only internal GAP/GATT attributes use the legacy default-readable
         * behaviour. Application attributes must declare permissions. */
        return internal ? 0 : (isRead ? ATT_READ_NOT_PERMITTED : ATT_WRITE_NOT_PERMITTED);
    }
    const uint16_t required = isRead ? GATT_ATTR_PERM_READABLE : GATT_ATTR_PERM_WRITEABLE;
    if ((permissions & required) == 0) {
        return isRead ? ATT_READ_NOT_PERMITTED : ATT_WRITE_NOT_PERMITTED;
    }
    if ((permissions & GATT_ATTR_PERM_AUTHORIZATION) != 0) {
        return ATT_INSUFFICIENT_AUTHORIZATION;
    }
    const bool needEncryption = (permissions & GATT_ATTR_PERM_ENCRYPTION) != 0;
    const bool needAuth = (permissions & GATT_ATTR_PERM_AUTHENTICATION) != 0;
    if (!needEncryption && !needAuth) {
        return 0;
    }
    GAP_LeSecurityStatus status = GAP_LE_NO_ENCRYPTION;
    uint8_t encKeySize = 0;
    if (GAPIF_LeGetSecurityStatus(&peer, &status, &encKeySize) != BT_SUCCESS) {
        return ATT_INSUFFICIENT_ENCRYPTION;
    }
    if (needAuth && status != GAP_LE_AUTHENTICATED_ENCRYPTION) {
        return ATT_INSUFFICIENT_AUTHENTICATION;
    }
    if (status == GAP_LE_NO_ENCRYPTION) {
        return ATT_INSUFFICIENT_ENCRYPTION;
    }
    if (encKeySize == 0) {
        return ATT_INSUFFICIENT_ENCRYPTION_KEY_SIZE;
    }
    return 0;
}

uint16_t GattServerManager::FindConnectionHandleByAddr(const BtAddr *addr)
{
    if (addr == nullptr) {
        return 0;
    }
    RawAddress bda(addr->addr);
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &kv : connectedPeerAddrs_) {
        if (RawAddress(kv.second.addr) == bda) {
            return kv.first;
        }
    }
    return 0;
}

uint8_t GattServerManager::MapAttRequestEventToOpcode(uint16_t event)
{
    switch (event) {
        case ATT_READ_BY_TYPE_REQUEST_ID:
            return 0x08;
        case ATT_READ_REQUEST_ID:
            return 0x0A;
        case ATT_READ_BLOB_REQUEST_ID:
            return 0x0C;
        case ATT_READ_BY_GROUP_TYPE_REQUEST_ID:
            return 0x10;
        case ATT_WRITE_REQUEST_ID:
            return 0x12;
        case ATT_EXECUTE_WRITE_REQUEST_ID:
            return 0x18;
        case ATT_FIND_INFORMATION_REQUEST_ID:
            return 0x04;
        case ATT_FIND_BY_TYPE_VALUE_REQUEST_ID:
            return 0x06;
        case ATT_READ_MULTIPLE_REQUEST_ID:
            return 0x0E;
        case ATT_WRITE_COMMAND_ID:
            return 0x52;
        case ATT_SIGNED_WRITE_COMMAND_ID:
            return 0xD2;
        default:
            return 0x00;
    }
}

void GattServerManager::HandleAttExchangeMtu(uint16_t connectHandle, uint16_t cid, void *eventData)
{
    AttExchangeMTUType *mtuReq = static_cast<AttExchangeMTUType *>(eventData);
    uint16_t peerMtu = (mtuReq != nullptr) ? mtuReq->mtuSize : ATT_MTU_DEFAULT_SIZE;
    HILOGI("GattServerAttCallback: MTU request peerMtu=%u cid=%04x", peerMtu, cid);
    /* ATT_EXCHANGE_MTU_RSP carries the server's maximum receive MTU, not min(local, peer).
     * The negotiated MTU is per connection and is min(clamped peer, local max). */
    if (peerMtu < ATT_MTU_DEFAULT_SIZE) {
        peerMtu = ATT_MTU_DEFAULT_SIZE;
    } else if (peerMtu > ATT_MTU_MAX_SIZE) {
        peerMtu = ATT_MTU_MAX_SIZE;
    }
    uint16_t negotiated = (peerMtu < serverMtu_) ? peerMtu : serverMtu_;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        negotiatedMtu_[connectHandle] = negotiated;
    }
    /* EATT MTU exchange is answered by att_eatt.c (AttEattReplyMtuExchangeError), so this
     * handler only serves UATT requests; the non-Cid response goes to the UATT fixed channel. */
    ATT_ExchangeMTUResponse(connectHandle, serverMtu_);
    /* Report to the framework layer (cross-repo boundary): without this the
     * app's BLEMtuChange never fires (the MTU is already negotiated). */
    const btgatt_server_callbacks_t callbacks = BtifGetGattServerCallbacksSnapshot();
    if (callbacks.mtu_changed_cb != nullptr) {
        HILOGI("GattServerAttCallback: mtu_changed_cb connId=%u mtu=%u", connectHandle, negotiated);
        callbacks.mtu_changed_cb(static_cast<int>(connectHandle), static_cast<int>(negotiated));
    }
}

void GattServerManager::HandleAttReadByGroupType(uint16_t connectHandle, uint16_t cid,
                                                 void *eventData)
{
    AttEventData *attGroupData = static_cast<AttEventData *>(eventData);
    AttReadGroupReq groupReq = attGroupData->attReadByGroupTypeRequest.readGroupRequest;
    uint16_t startH = groupReq.handleRange.startHandle;
    uint16_t endH = groupReq.handleRange.endHandle;
    uint16_t reqUuid = (groupReq.uuid != nullptr && groupReq.uuid->type == BT_UUID_16)
        ? groupReq.uuid->uuid16 : 0;
    HILOGI("GattServerAttCallback: READ BY GROUP TYPE start=%04x end=%04x uuid=%04x cid=%04x",
        startH, endH, reqUuid, cid);
    /* Collect under the lock, send after releasing it: the response path
     * enqueues onto the processing queue and must not block the lock. */
    std::vector<AttReadGoupAttributeData> services;
    uint16_t valueLen = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        services.reserve(services_.size());
        if (reqUuid == 0x2800) {
            CollectGroupTypeServices(startH, endH, services, valueLen);
        }
    }
    if (services.empty()) {
        SendAttErrorResponse(connectHandle, cid, READ_BY_GROUP_TYPE_REQUEST, startH, ATT_ATTRIBUTE_NOT_FOUND);
        return;
    }
    ATT_ReadByGroupTypeResponseCid(connectHandle, cid,
        static_cast<uint16_t>(ATT_GROUP_ENTRY_HEADER_LEN + valueLen),
        services.data(), static_cast<uint16_t>(services.size()));
    for (auto &s : services) {
        delete[] s.attributeValue;
    }
}

/* Collect Primary Service declarations in the handle range for a Read By Group
 * Type response; valueLen is the per-entry value size (2 or 16). */
void GattServerManager::CollectGroupTypeServices(uint16_t startH, uint16_t endH,
    std::vector<AttReadGoupAttributeData> &services, uint16_t &valueLen)
{
    bool has128 = false;
    for (auto &s : services_) {
        if (!s.enabled) {
            continue;
        }
        if (s.startHandle >= startH && s.startHandle <= endH && !s.uuid.Is16Bit()) {
            has128 = true;
            break;
        }
    }
    valueLen = has128 ? static_cast<uint16_t>(UUID128_BYTE_LEN)
                      : static_cast<uint16_t>(UUID16_BYTE_LEN);
    for (auto &s : services_) {
        if (!s.enabled) {
            continue;
        }
        if (s.startHandle < startH || s.startHandle > endH) {
            continue;
        }
        AttReadGoupAttributeData data = {};
        data.attHandle = s.startHandle;
        data.groupEndHandle = s.endHandle;
        data.attributeValue = new (std::nothrow) uint8_t[valueLen > 0 ? valueLen : 1];
        if (data.attributeValue == nullptr) {
            continue;
        }
        if (!FillUuidDeclValue(s.uuid, valueLen, data.attributeValue)) {
            delete[] data.attributeValue;
            continue;
        }
        services.push_back(data);
    }
}

/* Vol 3 Part F §3.4.4,1 note: attribute types compare as 128-bit UUIDs, so a
 * 128-bit value equal to the Bluetooth base UUID carrying a 16-bit payload is
 * the same type as that 16-bit UUID. Returns the 16-bit value, or 0 when the
 * request carries no 16-bit-equivalent type - identical to today's non-16-bit
 * path (0 misses every handler and answers ATTRIBUTE_NOT_FOUND). */
static uint16_t NormalizeToShortUuid(const BtUuid *uuid)
{
    if (uuid == nullptr) {
        return 0;
    }
    if (uuid->type == BT_UUID_16) {
        return uuid->uuid16;
    }
    if (uuid->type == BT_UUID_128) {
        ::bluetooth::Uuid asUuid = ::bluetooth::Uuid::From128BitLE(uuid->uuid128);
        if (asUuid.Is16Bit()) {
            return asUuid.As16Bit();
        }
    }
    return 0;
}

/* The GAP/GATT value UUIDs served by the access-checked candidate path in
 * HandleAttReadByType; declaration UUIDs stay on the handler table. */
static bool IsGattServiceValueUuid(uint16_t uuid)
{
    switch (uuid) {
        case 0x2A00:
        case 0x2A01:
        case 0x2A05:
        case 0x2B29:
        case 0x2B2A:
            return true;
        default:
            return false;
    }
}

/* Vol 3 Part F §3.4.4,1: a candidate that fails the access check is not
 * included and ends the scan - the error goes out only when it is the first
 * candidate; otherwise the attributes before it are returned. */
bool GattServerManager::FilterAndAssembleValueCandidates(uint16_t connectHandle, uint16_t cid,
    const BtAddr &peer, const std::vector<ReadByTypeCandidate> &candidates,
    std::vector<AttReadByTypeRspDataList> &results)
{
    size_t kept = 0;
    uint8_t firstError = 0;
    uint16_t firstErrorHandle = 0;
    for (size_t i = 0; i < candidates.size(); ++i) {
        uint8_t access = CheckAttAccess(peer, candidates[i].permissions, candidates[i].internal, true);
        if (access != 0) {
            firstError = access;
            firstErrorHandle = candidates[i].handle;
            break;
        }
        ++kept;
    }
    if (firstError != 0 && kept == 0) {
        SendAttErrorResponse(connectHandle, cid, READ_BY_TYPE_REQUEST, firstErrorHandle, firstError);
        return false;
    }
    for (size_t i = 0; i < kept; ++i) {
        AttReadByTypeRspDataList item = {};
        item.attHandle.attHandle = candidates[i].handle;
        const uint16_t dataLen = static_cast<uint16_t>(candidates[i].value.size());
        if (dataLen > 0) {
            item.attributeValue = new (std::nothrow) uint8_t[dataLen];
            if (item.attributeValue == nullptr) {
                continue;
            }
            if (memcpy_s(item.attributeValue, dataLen, candidates[i].value.data(), dataLen) != EOK) {
                delete[] item.attributeValue;
                continue;
            }
        }
        /* Zero-length value: item stays zero-initialized - the ATT
         * assembly sends the bare 2-octet handle entry. */
        results.push_back(item);
    }
    return true;
}

void GattServerManager::HandleAttReadByType(uint16_t connectHandle, uint16_t cid, void *eventData)
{
    AttEventData *attTypeData = static_cast<AttEventData *>(eventData);
    AttReadByTypeReq req = attTypeData->attReadByTypeRequest.readHandleRangeUuid;
    uint16_t startH = req.handleRange.startHandle;
    uint16_t endH = req.handleRange.endHandle;
    uint16_t reqUuid = NormalizeToShortUuid(req.uuid);
    HILOGI("GattServerAttCallback: READ BY TYPE start=%{public}04x end=%{public}04x uuid=%{public}04x cid=%04x",
        startH, endH, reqUuid, cid);
    /* Collect under the lock, send after releasing it: the response path
     * enqueues onto the processing queue and must not block the lock. */
    std::vector<AttReadByTypeRspDataList> results;
    std::vector<ReadByTypeCandidate> candidates;
    uint16_t valueLen = 0;
    bool handled = true;
    const bool valueUuid = IsGattServiceValueUuid(reqUuid);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (valueUuid) {
            CollectReadByTypeCandidates(startH, endH, reqUuid, candidates, valueLen);
        } else {
            auto handler = readByTypeHandlers_.find(reqUuid);
            if (handler == readByTypeHandlers_.end()) {
                handled = false;
            } else {
                handler->second(startH, endH, reqUuid, results, valueLen);
            }
        }
    }
    if (!handled) {
        HILOGW("GattServerAttCallback: READ BY TYPE uuid=%04x not handled", reqUuid);
        SendAttErrorResponse(connectHandle, cid, READ_BY_TYPE_REQUEST, startH, ATT_ATTRIBUTE_NOT_FOUND);
        return;
    }
    if (valueUuid) {
        const BtAddr peer = GetPeerBtAddr(connectHandle);
        if (!FilterAndAssembleValueCandidates(connectHandle, cid, peer, candidates, results)) {
            return;
        }
    }
    SendReadByTypeResponse(connectHandle, cid, reqUuid, startH, endH, valueLen, results);
}

/* Sends the collected entries (0x0A when the readable set is empty) and
 * releases the entry buffers in every path. */
void GattServerManager::SendReadByTypeResponse(uint16_t connectHandle, uint16_t cid, uint16_t reqUuid,
    uint16_t startH, uint16_t endH, uint16_t valueLen, std::vector<AttReadByTypeRspDataList> &results)
{
    HILOGI("GattServerAttCallback: READ BY TYPE rsp uuid=%{public}04x valuelen=%{public}u "
           "results=%{public}zu start=%{public}04x end=%{public}04x",
        reqUuid, valueLen, results.size(), startH, endH);
    if (results.empty()) {
        SendAttErrorResponse(connectHandle, cid, READ_BY_TYPE_REQUEST, startH, ATT_ATTRIBUTE_NOT_FOUND);
    } else {
        /* The Length field is one octet (Vol 3 Part F, 3.4.4,2, Table 3.16);
         * clamp to 255 before the uint8 narrowing - the att layer additionally
         * truncates each entry to min(ATT_MTU-4, 253). */
        uint16_t entryLen = static_cast<uint16_t>(ATT_READ_BY_TYPE_ENTRY_HEADER_LEN + valueLen);
        ATT_ReadByTypeResponseCid(connectHandle, cid,
            static_cast<uint8_t>(std::min(entryLen, static_cast<uint16_t>(0xFF))),
            results.data(), static_cast<uint16_t>(results.size()));
    }
    for (auto &r : results) {
        delete[] r.attributeValue;
    }
}

void GattServerManager::ReadServiceDeclarations(uint16_t startH, uint16_t endH,
    std::vector<AttReadByTypeRspDataList> &results, uint16_t &valueLen)
{
    bool has128 = false;
    for (auto &s : services_) {
        if (!s.enabled) {
            continue;
        }
        if (s.startHandle >= startH && s.startHandle <= endH && !s.uuid.Is16Bit()) {
            has128 = true;
            break;
        }
    }
    valueLen = has128 ? static_cast<uint16_t>(UUID128_BYTE_LEN)
                      : static_cast<uint16_t>(UUID16_BYTE_LEN);
    for (auto &s : services_) {
        if (!s.enabled) {
            continue;
        }
        if (s.startHandle < startH || s.startHandle > endH) {
            continue;
        }
        AttReadByTypeRspDataList item = {};
        item.attHandle.attHandle = s.startHandle;
        item.attributeValue = new (std::nothrow) uint8_t[valueLen > 0 ? valueLen : 1];
        if (item.attributeValue == nullptr) {
            continue;
        }
        if (!FillUuidDeclValue(s.uuid, valueLen, item.attributeValue)) {
            delete[] item.attributeValue;
            continue;
        }
        results.push_back(item);
    }
}

void GattServerManager::ReadCharacteristicOrDescriptor(uint16_t startH, uint16_t endH,
    std::vector<AttReadByTypeRspDataList> &results, uint16_t &valueLen)
{
    bool hasChar = false;
    for (auto &s : services_) {
        if (!s.enabled) {
            continue;
        }
        for (auto &a : s.attributes) {
            if (a.handle >= startH && a.handle <= endH &&
                a.type == BTGATT_DB_CHARACTERISTIC) {
                hasChar = true;
            }
        }
    }
    if (hasChar) {
        ReadCharacteristicDeclarations(startH, endH, results, valueLen);
    }
}

/* Scan one service's attributes for Read By Type matches and append the entries
 * that share the response's single value length. Returns true when a
 * mixed-length attribute was found: the caller stops both loops before it, the
 * client continues from the last returned handle and discovers the deferred
 * attribute on the next page. */
bool GattServerManager::ScanServiceReadByType(const GattServerService &service, uint16_t startH, uint16_t endH,
    uint16_t reqUuid, uint16_t &commonLen, bool &firstEntry, std::vector<ReadByTypeCandidate> &candidates)
{
    for (const auto &a : service.attributes) {
        if (a.handle < startH || a.handle > endH || !a.uuid.Is16Bit() || a.uuid.As16Bit() != reqUuid) {
            continue;
        }
        const uint16_t dataLen = static_cast<uint16_t>(a.value.size());
        if (firstEntry) {
            commonLen = dataLen;
            firstEntry = false;
        } else if (dataLen != commonLen) {
            return true;
        }
        ReadByTypeCandidate candidate = {};
        candidate.handle = (a.valueHandle != 0) ? a.valueHandle : a.handle;
        candidate.permissions = a.permissions;
        candidate.internal = a.internal;
        candidate.value = a.value;
        candidates.push_back(std::move(candidate));
    }
    return false;
}

void GattServerManager::CollectReadByTypeCandidates(uint16_t startH, uint16_t endH,
    uint16_t reqUuid, std::vector<ReadByTypeCandidate> &candidates, uint16_t &valueLen)
{
    if (reqUuid == 0x2A00) {
        RefreshGapDeviceName();
    }
    uint16_t commonLen = 0;
    bool firstEntry = true;
    for (auto &s : services_) {
        if (!s.enabled) {
            continue;
        }
        /* One Read By Type Response carries a single value length for all
         * entries. Defer mixed-length attributes to the next page. */
        if (ScanServiceReadByType(s, startH, endH, reqUuid, commonLen, firstEntry, candidates)) {
            break;
        }
    }
    if (!candidates.empty()) {
        valueLen = commonLen;
    }
}

/* Resolve attribute read state under mutex_: value snapshot, permissions and
 * whether the handle is a descriptor. */
bool GattServerManager::LookupAttributeForRead(uint16_t handle, std::vector<uint8_t> &localValue,
    uint16_t &permissions, bool &internal, bool &isDesc)
{
    std::lock_guard<std::mutex> lock(mutex_);
    /* The GAP name read is the only path that needs a fresh device name. */
    if (handle == gapDeviceNameHandle_) {
        RefreshGapDeviceName();
    }
    GattServerAttribute *attr = FindEnabledGattAttributeByHandle(handle);
    if (attr == nullptr) {
        return false;
    }
    permissions = attr->permissions;
    internal = attr->internal;
    localValue = attr->value;
    /* Resolved under the lock; descriptors never carry a valueHandle. */
    isDesc = (attr->type == BTGATT_DB_DESCRIPTOR);
    return true;
}

/* Vol 3 Part F, 3.4.1,1: a request the server does not serve is answered with
 * Error Response "Request Not Supported" (0x06); no pending entry is created. */
void GattServerManager::ForwardReadToFramework(uint16_t connectHandle, uint16_t cid, uint16_t event,
    uint16_t reqOpcode, uint16_t handle, bool isDesc, uint16_t offset, bool isLongRead)
{
    const btgatt_server_callbacks_t callbacks = BtifGetGattServerCallbacksSnapshot();
    bool hasReadCb = isDesc ? (callbacks.request_read_descriptor_cb != nullptr)
                            : (callbacks.request_read_characteristic_cb != nullptr);
    if (!hasReadCb) {
        SendAttErrorResponse(connectHandle, cid, reqOpcode, handle, ATT_REQUEST_NOT_SUPPORTED);
        return;
    }
    uint16_t transId = AllocateTransId({connectHandle, cid, event, isLongRead});
    RawAddress peer = GetPeerAddr(connectHandle);
    if (isDesc) {
        callbacks.request_read_descriptor_cb(
            connectHandle, transId, peer, handle, offset, isLongRead);
    } else {
        callbacks.request_read_characteristic_cb(
            connectHandle, transId, peer, handle, offset, isLongRead);
    }
}

void GattServerManager::HandleAttRead(uint16_t connectHandle, uint16_t cid, uint16_t event,
                                      void *eventData)
{
    AttEventData *attData = static_cast<AttEventData *>(eventData);
    AttReadReq readReq = attData->attReadRequest.readHandle;
    HILOGI("GattServerAttCallback: READ request handle=%04x cid=%04x", readReq.attHandle, cid);
    std::vector<uint8_t> localValue;
    uint16_t permissions = 0;
    bool internal = false;
    bool isDesc = false;
    if (!LookupAttributeForRead(readReq.attHandle, localValue, permissions, internal, isDesc)) {
        /* Core v6.0 Vol 3 Part F §3.4.4,1: invalid handle answers Invalid Handle (0x01). */
        SendAttErrorResponse(connectHandle, cid, READ_REQUEST, readReq.attHandle, ATT_INVALID_HANDLE);
        return;
    }
    uint8_t access = CheckAttAccess(GetPeerBtAddr(connectHandle), permissions, internal, true);
    if (access != 0) {
        SendAttErrorResponse(connectHandle, cid, READ_REQUEST, readReq.attHandle, access);
        return;
    }
    if (!localValue.empty()) {
        SendReadValueFromLocalDb(connectHandle, cid, readReq.attHandle, localValue);
        return;
    }
    ForwardReadToFramework(connectHandle, cid, event, READ_REQUEST, readReq.attHandle, isDesc, 0, false);
}

void GattServerManager::HandleAttReadBlob(uint16_t connectHandle, uint16_t cid, uint16_t event,
                                          void *eventData)
{
    AttEventData *attBlobData = static_cast<AttEventData *>(eventData);
    AttReadBlobReqPrepareWriteValue readBlob = attBlobData->attReadBlobRequest.readBlob;
    HILOGI("GattServerAttCallback: READ BLOB handle=%04x offset=%u cid=%04x",
        readBlob.attHandle, readBlob.offset, cid);
    std::vector<uint8_t> localValue;
    uint16_t permissions = 0;
    bool internal = false;
    bool isDesc = false;
    if (!LookupAttributeForRead(readBlob.attHandle, localValue, permissions, internal, isDesc)) {
        /* Core v6.0 Vol 3 Part F §3.4.4,5: invalid handle answers Invalid Handle (0x01). */
        SendAttErrorResponse(connectHandle, cid, READ_BLOB_REQUEST, readBlob.attHandle, ATT_INVALID_HANDLE);
        return;
    }
    uint8_t access = CheckAttAccess(GetPeerBtAddr(connectHandle), permissions, internal, true);
    if (access != 0) {
        SendAttErrorResponse(connectHandle, cid, READ_BLOB_REQUEST, readBlob.attHandle, access);
        return;
    }
    if (SendReadBlobFromLocalValue(connectHandle, cid, readBlob, localValue)) {
        return;
    }
    ForwardReadToFramework(connectHandle, cid, event, READ_BLOB_REQUEST, readBlob.attHandle,
        isDesc, readBlob.offset, true);
}

/* Answer a READ BLOB request from the local database value. True means the
 * request was handled here (value present in range), so the caller must not
 * fall through to the framework callback. */
bool GattServerManager::SendReadBlobFromLocalValue(uint16_t connectHandle, uint16_t cid,
    const AttReadBlobReqPrepareWriteValue &readBlob, const std::vector<uint8_t> &localValue)
{
    if (localValue.empty() || readBlob.offset >= localValue.size()) {
        return false;
    }
    uint16_t chunk = static_cast<uint16_t>(localValue.size() - readBlob.offset);
    uint16_t negotiatedMtu = GetNegotiatedMtu(connectHandle, cid);
    uint16_t maxChunk = (negotiatedMtu > ATT_PDU_OVERHEAD_LEN)
        ? static_cast<uint16_t>(negotiatedMtu - ATT_PDU_OVERHEAD_LEN) : 20;
    if (chunk > maxChunk) {
        chunk = maxChunk;
    }
    Buffer *buffer = BufferMalloc(chunk);
    if (buffer == nullptr) {
        /* Vol 3 Part F §3.3: allocation failure is Insufficient Resources
         * (0x11), Handle In Error 0x0000. */
        SendAttErrorResponse(connectHandle, cid, READ_BLOB_REQUEST, 0, ATT_INSUFFICIENT_RESOURECES);
        return true;
    }
    if (memcpy_s(BufferPtr(buffer), BufferGetSize(buffer),
        localValue.data() + readBlob.offset, chunk) != EOK) {
        HILOGE("GattServerAttCallback: copy read blob value failed");
    } else {
        ATT_ReadBlobResponseCid(connectHandle, cid, buffer);
    }
    BufferFree(buffer);
    return true;
}

void GattServerManager::HandleAttReadRequests(uint16_t connectHandle, uint16_t cid,
    uint16_t event, void *eventData, Buffer *buffer)
{
    if (event == ATT_READ_REQUEST_ID) {
        HandleAttRead(connectHandle, cid, event, eventData);
    } else if (event == ATT_READ_BLOB_REQUEST_ID) {
        HandleAttReadBlob(connectHandle, cid, event, eventData);
    } else {
        HandleAttReadMultiple(connectHandle, cid, buffer);
    }
}

void GattServerManager::HandleAttWriteRequests(uint16_t connectHandle, uint16_t cid,
    uint16_t event, void *eventData, Buffer *buffer)
{
    if (event == ATT_WRITE_REQUEST_ID) {
        HandleAttWrite(connectHandle, cid, event, eventData, buffer);
    } else if (event == ATT_PREPARE_WRITE_REQUEST_ID) {
        HandleAttPrepareWrite(connectHandle, cid, event, eventData, buffer);
    } else if (event == ATT_EXECUTE_WRITE_REQUEST_ID) {
        HandleAttExecuteWrite(connectHandle, cid, event, eventData);
    } else {
        HandleAttWriteCommand(connectHandle, cid, event, eventData, buffer);
    }
}

/* Resolve attribute write state under mutex_: permissions and attribute kind
 * (CCCD / descriptor). */
bool GattServerManager::LookupAttributeForWrite(uint16_t handle, uint16_t &permissions,
    bool &internal, bool &isCccd, bool &isDesc)
{
    std::lock_guard<std::mutex> lock(mutex_);
    GattServerAttribute *attr = FindEnabledGattAttributeByHandle(handle);
    if (attr == nullptr) {
        return false;
    }
    permissions = attr->permissions;
    internal = attr->internal;
    isCccd = (attr->uuid == ::bluetooth::Uuid::From16Bit(0x2902));
    /* Resolved under the lock; descriptors never carry a valueHandle. */
    isDesc = (attr->type == BTGATT_DB_DESCRIPTOR);
    return true;
}

/* Store a CCCD value and refresh the Service Changed subscription. Caller must
 * hold mutex_; direct-write paths come through UpdateCccdValue, the
 * prepare/execute commit loop calls this locked core directly. */
void GattServerManager::UpdateCccdValueLocked(uint16_t connectHandle, uint16_t handle,
    const std::vector<uint8_t> &value)
{
    GattServerAttribute *attr = FindGattAttributeByHandle(handle);
    if (attr != nullptr) {
        attr->value = value;
        UpdateServiceChangedSubscription(connectHandle, handle, value);
    }
}

/* Store a CCCD value and refresh the Service Changed subscription. */
void GattServerManager::UpdateCccdValue(uint16_t connectHandle, uint16_t handle,
    const std::vector<uint8_t> &value)
{
    std::lock_guard<std::mutex> lock(mutex_);
    UpdateCccdValueLocked(connectHandle, handle, value);
}

/* Vol 3 Part F, 3.4.1,1: an unserved request gets Error Response 0x06; a Write
 * Command takes no response (3.4.5,3) and is dropped without an error. */
void GattServerManager::ForwardWriteToFramework(uint16_t connectHandle, uint16_t cid, uint16_t event,
    uint16_t reqOpcode, uint16_t handle, bool isDesc, bool needResponse, bool reportUnserved,
    const std::vector<uint8_t> &value, bool deferCccdCommit)
{
    const btgatt_server_callbacks_t callbacks = BtifGetGattServerCallbacksSnapshot();
    bool hasWriteCb = isDesc ? (callbacks.request_write_descriptor_cb != nullptr)
                             : (callbacks.request_write_characteristic_cb != nullptr);
    if (!hasWriteCb) {
        if (reportUnserved) {
            SendAttErrorResponse(connectHandle, cid, reqOpcode, handle, ATT_REQUEST_NOT_SUPPORTED);
        } else {
            HILOGW("GattServerAttCallback: WRITE COMMAND handle=%04x dropped, no serving callback", handle);
        }
        return;
    }
    PendingAttRequest pending = {connectHandle, cid, event, false};
    if (deferCccdCommit) {
        pending.commitCccdOnResponse = true;
        pending.cccdHandle = handle;
        pending.cccdValue = value;
    }
    uint16_t transId = AllocateTransId(pending);
    RawAddress peer = GetPeerAddr(connectHandle);
    if (isDesc) {
        callbacks.request_write_descriptor_cb(
            connectHandle, transId, peer, handle, 0, needResponse, false, value);
    } else {
        callbacks.request_write_characteristic_cb(
            connectHandle, transId, peer, handle, 0, needResponse, false, value);
    }
}

void GattServerManager::HandleAttWrite(uint16_t connectHandle, uint16_t cid, uint16_t event,
                                       void *eventData, Buffer *buffer)
{
    AttEventData *attWriteData = static_cast<AttEventData *>(eventData);
    AttHandleValue writeReq = attWriteData->attWriteRequest.writeRequest;
    uint16_t handle = writeReq.attHandle;
    std::vector<uint8_t> value = CopyBufferValue(buffer);
    HILOGI("GattServerAttCallback: WRITE request handle=%04x len=%{public}zu cid=%04x",
        handle, value.size(), cid);
    bool isCccd = false;
    bool isDesc = false;
    uint16_t permissions = 0;
    bool internal = false;
    if (!LookupAttributeForWrite(handle, permissions, internal, isCccd, isDesc)) {
        /* Core v6.0 Vol 3 Part F §3.4.5,1: invalid handle answers Invalid Handle (0x01). */
        SendAttErrorResponse(connectHandle, cid, WRITE_REQUEST, handle, ATT_INVALID_HANDLE);
        return;
    }
    uint8_t access = CheckAttAccess(GetPeerBtAddr(connectHandle), permissions, internal, false);
    if (access != 0) {
        SendAttErrorResponse(connectHandle, cid, WRITE_REQUEST, handle, access);
        return;
    }
    if (isCccd) {
        if (internal) {
            UpdateCccdValue(connectHandle, handle, value);
            HILOGI("GattServerAttCallback: internal CCCD subscribed handle=%04x", handle);
            ATT_WriteResponseCid(connectHandle, cid);
            return;
        }
        /* Commit stack CCCD copy in SendResponse only if the framework accepts. */
        HILOGI("GattServerAttCallback: application CCCD write forwarded handle=%04x", handle);
        ForwardWriteToFramework(connectHandle, cid, event, WRITE_REQUEST, handle, true, true, true, value, true);
        return;
    }
    ForwardWriteToFramework(connectHandle, cid, event, WRITE_REQUEST, handle, isDesc, true, true, value);
}

void GattServerManager::UpdateServiceChangedSubscription(uint16_t connectHandle, uint16_t handle,
    const std::vector<uint8_t> &value)
{
    if (handle != serviceChangedCccdHandle_ || value.size() < CCCD_SUBSCRIBE_MIN_VALUE_LEN) {
        return;
    }
    serviceChangedSubscribed_[connectHandle] =
        ((value[0] | (value[1] << BITS_PER_BYTE)) & CCCD_INDICATE_ENABLE_MASK) != 0;
}

/* Resolve permissions/internal of an attribute under mutex_. */
bool GattServerManager::LookupAttributePermissions(uint16_t handle, uint16_t &permissions,
    bool &internal)
{
    std::lock_guard<std::mutex> lock(mutex_);
    GattServerAttribute *attr = FindEnabledGattAttributeByHandle(handle);
    if (attr == nullptr) {
        return false;
    }
    permissions = attr->permissions;
    internal = attr->internal;
    return true;
}

/* Send one Prepare Write response echoing handle, offset and value. */
static void SendPrepareWriteResponse(uint16_t connectHandle, uint16_t cid, uint16_t handle,
    uint16_t offset, const std::vector<uint8_t> &value)
{
    AttReadBlobReqPrepareWriteValue rsp = {};
    rsp.attHandle = handle;
    rsp.offset = offset;
    /* A zero-length part value is legal (Core v6.0 Vol 3 Part F Table 3.35:
     * Part Attribute Value 0 to ATT_MTU-5); a zero-size buffer carries a bare PDU. */
    Buffer *rspBuffer = BufferMalloc(value.size());
    if (rspBuffer == nullptr) {
        /* Vol 3 Part F §3.3: allocation failure is Insufficient Resources
         * (0x11), Handle In Error 0x0000. */
        SendAttErrorResponse(connectHandle, cid, PREPARE_WRITE_REQUEST, 0, ATT_INSUFFICIENT_RESOURECES);
        return;
    }
    if (!value.empty()) {
        if (memcpy_s(BufferPtr(rspBuffer), BufferGetSize(rspBuffer), value.data(),
            value.size()) != EOK) {
            HILOGE("GattServerAttCallback: copy prepare write value failed");
            BufferFree(rspBuffer);
            return;
        }
    }
    ATT_PrepareWriteResponseCid(connectHandle, cid, rsp, rspBuffer);
    BufferFree(rspBuffer);
}

void GattServerManager::HandleAttPrepareWrite(uint16_t connectHandle, uint16_t cid,
                                              uint16_t event, void *eventData, Buffer *buffer)
{
    AttEventData *attWriteData = static_cast<AttEventData *>(eventData);
    AttPrepareWrite prep = attWriteData->attWriteRequest.prepareWrite;
    uint16_t handle = prep.handleValue.attHandle;
    uint16_t offset = prep.offset;
    std::vector<uint8_t> value = CopyBufferValue(buffer);
    HILOGI("GattServerAttCallback: PREPARE WRITE handle=%04x offset=%u len=%{public}zu cid=%04x",
        handle, offset, value.size(), cid);

    uint16_t permissions = 0;
    bool internal = false;
    if (!LookupAttributePermissions(handle, permissions, internal)) {
        /* Core v6.0 Vol 3 Part F §3.4.6,1: invalid handle answers Invalid Handle (0x01). */
        SendAttErrorResponse(connectHandle, cid, PREPARE_WRITE_REQUEST, handle, ATT_INVALID_HANDLE);
        return;
    }
    uint8_t access = CheckAttAccess(GetPeerBtAddr(connectHandle), permissions, internal, false);
    if (access != 0) {
        SendAttErrorResponse(connectHandle, cid, PREPARE_WRITE_REQUEST, handle, access);
        return;
    }
    /* Read-only attributes (Service Changed, Database Hash) are already
     * rejected by the generic permission check above via their declarations. */
    uint8_t prepareError = CheckPrepareWrite(connectHandle, handle);
    if (prepareError != 0) {
        SendAttErrorResponse(connectHandle, cid, PREPARE_WRITE_REQUEST, handle, prepareError);
        return;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        prepareWriteQueue_[connectHandle].push_back({handle, offset, value});
    }
    SendPrepareWriteResponse(connectHandle, cid, handle, offset, value);
}

/* Validate one prepared write; returns 0 or the ATT error code. */
uint8_t GattServerManager::CheckPrepareWrite(uint16_t connectHandle, uint16_t handle)
{
    std::lock_guard<std::mutex> lock(mutex_);
    GattServerAttribute *attr = FindEnabledGattAttributeByHandle(handle);
    if (attr == nullptr) {
        /* Core v6.0 Vol 3 Part F §3.4.6,1: an invalid handle answers Invalid
         * Handle (0x01); Attribute Not Found is not a valid code for this PDU. */
        return ATT_INVALID_HANDLE;
    }
    if (!attr->internal) {
        /* Reject reliable writes to application attributes. */
        return ATT_REQUEST_NOT_SUPPORTED;
    }
    /* Core v6.0 Vol 3 Part F §3.4.6,1 note: value validation happens when the
     * ATT_EXECUTE_WRITE_REQ is received; only handle/permissions/queue space here. */
    if (prepareWriteQueue_[connectHandle].size() >= PREPARE_WRITE_QUEUE_MAX_LEN) {
        return ATT_PREPARE_QUEUE_FULL;
    }
    return 0;
}

void GattServerManager::HandleAttExecuteWrite(uint16_t connectHandle, uint16_t cid,
                                              uint16_t event, void *eventData)
{
    AttEventData *attExecData = static_cast<AttEventData *>(eventData);
    AttExecuteWrite exec = attExecData->attExecuteWriteRequest.excuteWrite;
    HILOGI("GattServerAttCallback: EXECUTE WRITE flag=%u cid=%04x", exec.flag, cid);
    if (exec.flag == ATT_EXECUTE_WRITE_EXECUTE_FLAG) {
        uint16_t errorHandle = 0;
        uint8_t errorCode = ApplyPreparedWrites(connectHandle, cid, event, errorHandle);
        if (errorCode != 0) {
            SendAttErrorResponse(connectHandle, cid, EXECUTE_WRITE_REQUEST, errorHandle, errorCode);
            return;
        }
    } else {
        std::lock_guard<std::mutex> lock(mutex_);
        prepareWriteQueue_[connectHandle].clear();
    }
    ATT_ExecuteWriteResponseCid(connectHandle, cid);
}

/* §3.4.6,3 validation pass over one prepare queue: offset beyond the projected
 * length -> 0x07; value beyond the max attribute length -> 0x0D. §3.4.6,1:
 * entries execute in the order received, so each offset is checked against the
 * projected length after earlier entries of the same handle. Returns 0 when the
 * whole queue is writable; on error the caller discards the queue. */
uint8_t GattServerManager::ValidatePreparedQueueLocked(const std::vector<PrepareWriteEntry> &queue,
    uint16_t &errorHandle)
{
    std::map<uint16_t, size_t> projectedLen;
    for (const auto &entry : queue) {
        GattServerAttribute *attr = FindEnabledGattAttributeByHandle(entry.handle);
        if (attr == nullptr) {
            continue;
        }
        size_t current = attr->value.size();
        auto pit = projectedLen.find(entry.handle);
        if (pit != projectedLen.end()) {
            current = pit->second;
        }
        if (entry.offset > current) {
            errorHandle = entry.handle;
            return ATT_INVALID_OFFSET;
        }
        if (entry.offset + entry.value.size() > GATT_MAX_ATTR_VALUE_LEN) {
            errorHandle = entry.handle;
            return ATT_INVALID_ATTRIBUTE_VALUE_LENGTH;
        }
        size_t newLen = entry.offset + entry.value.size();
        if (newLen > current) {
            projectedLen[entry.handle] = newLen;
        }
    }
    return 0;
}

uint8_t GattServerManager::ApplyPreparedWrites(uint16_t connectHandle, uint16_t cid, uint16_t event,
    uint16_t &errorHandle)
{
    std::vector<uint8_t> gapNameWrite;
    bool gapNameWritten = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = prepareWriteQueue_.find(connectHandle);
        if (it == prepareWriteQueue_.end()) {
            return 0;
        }
        uint8_t errorCode = ValidatePreparedQueueLocked(it->second, errorHandle);
        if (errorCode != 0) {
            /* Either §3.4.6,3 failure discards the whole queue. */
            it->second.clear();
            return errorCode;
        }
        for (const auto &entry : it->second) {
            GattServerAttribute *attr = FindEnabledGattAttributeByHandle(entry.handle);
            if (attr == nullptr) {
                continue;
            }
            if (entry.offset + entry.value.size() > attr->value.size()) {
                attr->value.resize(entry.offset + entry.value.size());
            }
            std::copy(entry.value.begin(), entry.value.end(), attr->value.begin() + entry.offset);
            /* Execute has no per-attribute result: optimistic commit. */
            if (attr->uuid == ::bluetooth::Uuid::From16Bit(0x2902)) {
                UpdateCccdValueLocked(connectHandle, entry.handle, attr->value);
            }
            /* The GAP name stays single-sunk on the framework write callback
             * (same as the direct path): snapshot the assembled name here and
             * forward it after the lock so the framework updates the broadcast
             * name. A rejection cannot map to an ATT response (execute carries
             * no per-attribute result) - Write Command standing. */
            if (entry.handle == gapDeviceNameHandle_) {
                gapNameWrite = attr->value;
                gapNameWritten = true;
            }
        }
        it->second.clear();
    }
    /* Dispatch on the entry marker, not the value length: a zero-length name
     * write still reaches the framework, same as the direct path. */
    if (gapNameWritten) {
        ForwardWriteToFramework(connectHandle, cid, event, EXECUTE_WRITE_REQUEST,
            gapDeviceNameHandle_, false, false, false, gapNameWrite);
    }
    return 0;
}

/* Snapshot each requested attribute (per-item lock); sets invalidFound when a
 * handle does not resolve, since 0x0000 cannot carry the error as a sentinel. */
void GattServerManager::CollectReadMultipleItems(Buffer *buffer,
    std::vector<ReadMultipleItem> &items, bool &invalidFound, uint16_t &invalidHandle)
{
    if (buffer == nullptr) {
        return;
    }
    uint8_t *ptr = static_cast<uint8_t *>(BufferPtr(buffer));
    uint32_t len = BufferGetSize(buffer);
    uint32_t off = 0;
    while (off + ATT_HANDLE_BYTE_LEN <= len) {
        uint16_t h = static_cast<uint16_t>(ptr[off]) |
            (static_cast<uint16_t>(ptr[off + 1]) << BITS_PER_BYTE);
        off += ATT_HANDLE_BYTE_LEN;
        ReadMultipleItem item = {h, 0, false, {}};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            GattServerAttribute *attr = FindEnabledGattAttributeByHandle(h);
            if (attr == nullptr) {
                invalidFound = true;
                invalidHandle = h;
                break;
            }
            item.permissions = attr->permissions;
            item.internal = attr->internal;
            item.value = attr->value;
        }
        items.push_back(std::move(item));
    }
}

/* Access-check every item and concatenate values; false when an Error Response
 * was already sent. */
bool GattServerManager::BuildReadMultipleValues(uint16_t connectHandle, uint16_t cid,
    const BtAddr &peer, uint16_t negotiatedMtu, const std::vector<ReadMultipleItem> &items,
    std::vector<uint8_t> &values)
{
    size_t maxValueLen = (negotiatedMtu > 1) ? static_cast<size_t>(negotiatedMtu - 1) : 0;
    for (const auto &item : items) {
        uint8_t access = CheckAttAccess(peer, item.permissions, item.internal, true);
        if (access != 0) {
            SendAttErrorResponse(connectHandle, cid, READ_MULTIPLE_REQUEST, item.handle, access);
            return false;
        }
        /* Vol 3 Part F §3.4.4,8: only the first (ATT_MTU-1) octets of the Set
         * Of Values are included; the overflowing tail is dropped, not errored. */
        size_t room = maxValueLen - values.size();
        size_t take = std::min(item.value.size(), room);
        values.insert(values.end(), item.value.begin(), item.value.begin() + take);
        if (take < item.value.size()) {
            break;
        }
    }
    return true;
}

/* Send the Read Multiple response. An all-zero-length selection still gets a
 * success response: Table 3.23 allows 0 to (ATT_MTU-1) octets, and a null
 * buffer assembles into a bare opcode PDU. */
static void SendReadMultipleResponse(uint16_t connectHandle, uint16_t cid,
    const std::vector<uint8_t> &values)
{
    if (values.empty()) {
        ATT_ReadMultipleResponseCid(connectHandle, cid, nullptr);
        return;
    }
    Buffer *resp = BufferMalloc(static_cast<uint32_t>(values.size()));
    if (resp == nullptr) {
        /* Vol 3 Part F §3.3: allocation failure is Insufficient Resources
         * (0x11), Handle In Error 0x0000. */
        SendAttErrorResponse(connectHandle, cid, READ_MULTIPLE_REQUEST, 0, ATT_INSUFFICIENT_RESOURECES);
        return;
    }
    if (memcpy_s(BufferPtr(resp), BufferGetSize(resp), values.data(), values.size()) != EOK) {
        HILOGE("GattServerAttCallback: copy read multiple values failed");
    } else {
        ATT_ReadMultipleResponseCid(connectHandle, cid, resp);
    }
    BufferFree(resp);
}

void GattServerManager::HandleAttReadMultiple(uint16_t connectHandle, uint16_t cid, Buffer *buffer)
{
    HILOGI("GattServerAttCallback: READ MULTIPLE cid=%04x", cid);
    std::vector<ReadMultipleItem> items;
    bool invalidFound = false;
    uint16_t invalidHandle = 0;
    CollectReadMultipleItems(buffer, items, invalidFound, invalidHandle);
    /* Keep the response out of the critical section: the attribute lock must
     * not be held across a blocking queue enqueue. */
    if (invalidFound) {
        SendAttErrorResponse(connectHandle, cid, READ_MULTIPLE_REQUEST, invalidHandle, ATT_INVALID_HANDLE);
        return;
    }
    const BtAddr peer = GetPeerBtAddr(connectHandle);
    uint16_t negotiatedMtu = GetNegotiatedMtu(connectHandle, cid);
    std::vector<uint8_t> values;
    if (!BuildReadMultipleValues(connectHandle, cid, peer, negotiatedMtu, items, values)) {
        return;
    }
    SendReadMultipleResponse(connectHandle, cid, values);
}

void GattServerManager::HandleAttWriteCommand(uint16_t connectHandle, uint16_t cid,
                                              uint16_t event, void *eventData, Buffer *buffer)
{
    AttEventData *attWriteCmdData = static_cast<AttEventData *>(eventData);
    uint16_t handle = (event == ATT_WRITE_COMMAND_ID)
        ? attWriteCmdData->attWriteRequest.writeCommand.attHandle
        : attWriteCmdData->attWriteRequest.signedWriteCommand.attHandleValueObj.attHandle;
    std::vector<uint8_t> value = CopyBufferValue(buffer);
    HILOGI("GattServerAttCallback: WRITE COMMAND handle=%04x len=%{public}zu cid=%04x",
        handle, value.size(), cid);
    uint16_t permissions = 0;
    bool internal = false;
    bool isCccd = false;
    bool isDesc = false;
    if (!LookupAttributeForWrite(handle, permissions, internal, isCccd, isDesc)) {
        /* A Write Command cannot be answered with an Error Response: drop it. */
        return;
    }
    if (CheckAttAccess(GetPeerBtAddr(connectHandle), permissions, internal, false) != 0) {
        return;
    }
    if (isCccd) {
        /* Write Command has no response: optimistic commit. */
        UpdateCccdValue(connectHandle, handle, value);
        if (internal) {
            HILOGI("GattServerAttCallback: internal CCCD subscribed via WRITE COMMAND handle=%04x", handle);
            return;
        }
        HILOGI("GattServerAttCallback: application CCCD write command forwarded handle=%04x", handle);
        ForwardWriteToFramework(connectHandle, cid, event, WRITE_COMMAND, handle, true, false, false, value);
        return;
    }
    ForwardWriteToFramework(connectHandle, cid, event, WRITE_COMMAND, handle, isDesc, false, false, value);
}

void GattServerManager::HandleAttFindInformation(uint16_t connectHandle, uint16_t cid,
                                                 void *eventData)
{
    HILOGI("GattServerAttCallback: FIND INFORMATION cid=%04x", cid);
    AttEventData *attFindData = static_cast<AttEventData *>(eventData);
    AttHandleRange range = attFindData->attFindInformationRequest.findInformationRequest;
    std::vector<AttHandleUuid> pairs;
    bool has128 = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        CollectHandleUuidPairsLocked(range, pairs, has128);
    }
    if (!pairs.empty()) {
        SendFindInformationPage(connectHandle, cid, pairs, has128);
        return;
    }
    SendAttErrorResponse(connectHandle, cid, FIND_INFORMATION_REQUEST, range.startHandle, ATT_ATTRIBUTE_NOT_FOUND);
}

/* Build one (handle, UUID) pair; false when the 128-bit UUID copy fails. */
static bool BuildHandleUuidPair(const GattServerAttribute &a, AttHandleUuid *pair)
{
    pair->attHandle = a.handle;
    if (a.uuid.Is16Bit()) {
        pair->uuid.uuid16 = a.uuid.As16Bit();
        return true;
    }
    auto u128 = a.uuid.To128BitLE();
    return memcpy_s(pair->uuid.uuid128, sizeof(pair->uuid.uuid128),
        u128.data(), u128.size()) == EOK;
}

void GattServerManager::CollectHandleUuidPairsLocked(const AttHandleRange &range,
    std::vector<AttHandleUuid> &pairs, bool &has128)
{
    bool firstMatch = true;
    bool stop = false;
    for (auto &s : services_) {
        if (!s.enabled) {
            continue;
        }
        if (stop) {
            break;
        }
        for (auto &a : s.attributes) {
            if (a.handle < range.startHandle || a.handle > range.endHandle) {
                continue;
            }
            /* A single Find Information Response has one UUID format. Stop this
             * page at a width change; the client continues from the last handle. */
            if (firstMatch) {
                has128 = !a.uuid.Is16Bit();
                firstMatch = false;
            } else if (!a.uuid.Is16Bit() != has128) {
                /* Stop before the width change and skip the rest of the
                 * services too; otherwise the response mixes formats and the
                 * descriptor at the change point is permanently skipped. */
                stop = true;
                break;
            }
            AttHandleUuid pair = {};
            if (BuildHandleUuidPair(a, &pair)) {
                pairs.push_back(pair);
            }
        }
    }
}

/* Find Information must fit into the negotiated ATT MTU. ATT's AttFindInformationResponseAsync
 * rejects the whole response (ServerCallbackBTBADPARAM) if inforDataLen > MTU-2 and never
 * pages itself, so we page here: only send as many pairs as fit, the client continues with
 * the next range using the last handle. Use the 16-bit format when all UUIDs are 16-bit to
 * keep the payload small; otherwise fall back to 128-bit. */
void GattServerManager::SendFindInformationPage(uint16_t connectHandle, uint16_t cid,
    std::vector<AttHandleUuid> &pairs, bool has128)
{
    uint8_t format = has128 ? ATT_FIND_INFO_FORMAT_128BIT : ATT_FIND_INFO_FORMAT_16BIT;
    uint16_t pairSize = has128 ? ATT_HANDLE_VALUE_PAIR_128_LEN : ATT_HANDLE_VALUE_PAIR_16_LEN;
    uint16_t maxPairs = 0;
    uint16_t negotiatedMtu = GetNegotiatedMtu(connectHandle, cid);
    if (pairSize > 0 && negotiatedMtu > ATT_FIND_INFO_RSP_HEADER_LEN) {
        maxPairs = static_cast<uint16_t>((negotiatedMtu - ATT_FIND_INFO_RSP_HEADER_LEN) / pairSize);
    }
    if (maxPairs == 0) {
        maxPairs = 1;
    }
    uint16_t sendNum = (pairs.size() > maxPairs) ? maxPairs
                                                 : static_cast<uint16_t>(pairs.size());
    ATT_FindInformationResponseCid(connectHandle, cid, format, pairs.data(), sendNum);
}

/* Declaration attribute type for the ATT Find By Type Value Request
 * (see the ATT protocol clause in spec Vol 3 Part F). */
static uint16_t MapDeclarationType(bt_gatt_db_attribute_type_t type)
{
    switch (type) {
        case BTGATT_DB_PRIMARY_SERVICE: return 0x2800;
        case BTGATT_DB_SECONDARY_SERVICE: return 0x2801;
        case BTGATT_DB_INCLUDED_SERVICE: return 0x2802;
        case BTGATT_DB_CHARACTERISTIC: return 0x2803;
        case BTGATT_DB_DESCRIPTOR: return 0x2801;
        default: return 0;
    }
}

/* True when the attribute is in the handle range and matches the Find By Type
 * Value request: declaration type or attribute UUID equals attType, and the
 * searched value matches. */
static bool IsFindByTypeValueMatch(const GattServerAttribute &a, uint16_t startH, uint16_t endH,
    uint16_t attType, const uint8_t *valuePtr, uint32_t valueLen)
{
    if (a.handle < startH || a.handle > endH) {
        return false;
    }
    uint16_t declType = MapDeclarationType(a.type);
    bool typeMatch = (a.uuid.Is16Bit() && a.uuid.As16Bit() == attType) ||
        (declType != 0 && declType == attType);
    if (!typeMatch) {
        return false;
    }
    if (valueLen == 0) {
        return true;
    }
    if (a.uuid.Is16Bit() && valueLen == UUID16_BYTE_LEN) {
        uint8_t u[UUID16_BYTE_LEN] = { static_cast<uint8_t>(a.uuid.As16Bit() & 0xFF),
            static_cast<uint8_t>(a.uuid.As16Bit() >> BITS_PER_BYTE) };
        return memcmp(u, valuePtr, UUID16_BYTE_LEN) == 0;
    }
    return a.value.size() >= valueLen && memcmp(a.value.data(), valuePtr, valueLen) == 0;
}

/* Collect (handle, group end) infos of matching attributes under mutex_. */
void GattServerManager::CollectFindByTypeValueInfos(const AttFindByTypeValueReq &req,
    const uint8_t *valuePtr, uint32_t valueLen, std::vector<AttHandleInfo> &infos)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &s : services_) {
        if (!s.enabled) {
            continue;
        }
        for (auto &a : s.attributes) {
            if (!IsFindByTypeValueMatch(a, req.handleRange.startHandle,
                req.handleRange.endHandle, req.attType, valuePtr, valueLen)) {
                continue;
            }
            AttHandleInfo info = {};
            info.attHandle = a.handle;
            info.groupEndHandle = s.endHandle;
            infos.push_back(info);
        }
    }
}

void GattServerManager::HandleAttFindByTypeValue(uint16_t connectHandle, uint16_t cid,
                                                 void *eventData, Buffer *buffer)
{
    HILOGI("GattServerAttCallback: FIND BY TYPE VALUE cid=%04x", cid);
    AttEventData *attFindData = static_cast<AttEventData *>(eventData);
    AttFindByTypeValueReq req = attFindData->attFindByTypeValueRequest.findByTypeValueRequest;
    std::vector<AttHandleInfo> infos;
    if (buffer == nullptr) {
        /* Vol 3 Part F §3.3: a request whose PDU carries no Attribute Value is
         * invalid (0x04), Handle In Error 0x0000. Treating it as a wildcard
         * would match every attribute of the type. */
        SendAttErrorResponse(connectHandle, cid, FIND_BY_TYPE_VALUE_REQUEST, 0, ATT_INVALID_PDU);
        return;
    }
    const uint8_t *valuePtr = static_cast<uint8_t *>(BufferPtr(buffer));
    uint32_t valueLen = BufferGetSize(buffer);
    CollectFindByTypeValueInfos(req, valuePtr, valueLen, infos);
    if (!infos.empty()) {
        ATT_FindByTypeValueResponseCid(connectHandle, cid, infos.data(),
            static_cast<uint16_t>(infos.size()));
        return;
    }
    SendAttErrorResponse(connectHandle, cid, FIND_BY_TYPE_VALUE_REQUEST,
        req.handleRange.startHandle, ATT_ATTRIBUTE_NOT_FOUND);
}

void GattServerManager::HandleAttUnsupported(uint16_t connectHandle, uint16_t cid, uint16_t event)
{
    SendAttErrorResponse(connectHandle, cid, MapAttRequestEventToOpcode(event), 0, ATT_REQUEST_NOT_SUPPORTED);
}

/* Report an indication outcome to the framework exactly once. The callback
 * shape is (conn_id, status) only; the framework matches the handle from its
 * own notify cache. */
static void ReportIndicationSent(uint16_t connectHandle, bt_status_t status)
{
    const btgatt_server_callbacks_t callbacks = BtifGetGattServerCallbacksSnapshot();
    if (callbacks.indication_sent_cb != nullptr) {
        callbacks.indication_sent_cb(connectHandle, status);
    }
}

/* Request-event switch of GattServerAttCallbackCid, kept out of the callback
 * body so the indication result events stay the visible top-level branches. */
void GattServerManager::DispatchAttRequestEvent(uint16_t connectHandle, uint16_t cid, uint16_t event,
    void *eventData, Buffer *buffer)
{
    GattServerManager &mgr = GetInstance();
    switch (event) {
        case ATT_EXCHANGE_MTU_REQUEST_ID:
            mgr.HandleAttExchangeMtu(connectHandle, cid, eventData);
            break;
        case ATT_READ_BY_GROUP_TYPE_REQUEST_ID:
            mgr.HandleAttReadByGroupType(connectHandle, cid, eventData);
            break;
        case ATT_READ_BY_TYPE_REQUEST_ID:
            mgr.HandleAttReadByType(connectHandle, cid, eventData);
            break;
        case ATT_READ_REQUEST_ID:
        case ATT_READ_BLOB_REQUEST_ID:
        case ATT_READ_MULTIPLE_REQUEST_ID:
            mgr.HandleAttReadRequests(connectHandle, cid, event, eventData, buffer);
            break;
        case ATT_WRITE_REQUEST_ID:
        case ATT_PREPARE_WRITE_REQUEST_ID:
        case ATT_EXECUTE_WRITE_REQUEST_ID:
        case ATT_WRITE_COMMAND_ID:
        case ATT_SIGNED_WRITE_COMMAND_ID:
            mgr.HandleAttWriteRequests(connectHandle, cid, event, eventData, buffer);
            break;
        case ATT_FIND_INFORMATION_REQUEST_ID:
            mgr.HandleAttFindInformation(connectHandle, cid, eventData);
            break;
        case ATT_FIND_BY_TYPE_VALUE_REQUEST_ID:
            mgr.HandleAttFindByTypeValue(connectHandle, cid, eventData, buffer);
            break;
        case ATT_UNKNOW_OPCODE_ID:
            mgr.HandleAttUnknownOpcode(connectHandle, cid, eventData);
            break;
        default:
            mgr.HandleAttUnsupported(connectHandle, cid, event);
            break;
    }
}

void GattServerManager::GattServerAttCallbackCid(uint16_t connectHandle, uint16_t cid,
                                                 uint16_t event, void *eventData, Buffer *buffer,
                                                 void *context)
{
    (void)context;
    /* Indication result events carry no eventData by design: the transaction
     * timeout and the pre-transaction send failure are reported to the
     * framework exactly once as the indication outcome. */
    if (event == ATT_TRANSACTION_TIME_OUT_ID || event == ATT_INDICATION_SEND_FAILED_ID) {
        ReportIndicationSent(connectHandle, BT_STATUS_FAIL);
        return;
    }
    if (eventData == nullptr) {
        return;
    }
    if (event == ATT_HANDLE_VALUE_CONFIRMATION_ID) {
        /* Confirmation of a sent indication: report the success exactly once. */
        ReportIndicationSent(connectHandle, BT_STATUS_SUCCESS);
        return;
    }
    DispatchAttRequestEvent(connectHandle, cid, event, eventData, buffer);
}

void GattServerManager::HandleAttUnknownOpcode(uint16_t connectHandle, uint16_t cid,
                                               void *eventData)
{
    uint8_t *unknowOpcode = static_cast<uint8_t *>(eventData);
    SendAttErrorResponse(connectHandle, cid, (unknowOpcode != nullptr) ? *unknowOpcode : 0, 0,
        ATT_REQUEST_NOT_SUPPORTED);
}

void GattServerManager::GattServerAttLeConnected(uint16_t connectHandle,
                                                 AttLeConnectCallback *data, void *context)
{
    (void)context;
    if (data == nullptr) {
        return;
    }
    HILOGI("GattServerAttLeConnected status=%{public}u role=%{public}u", data->status, data->role);
    RawAddress bda(data->addr.addr);
    btif_storage_set_remote_addr_type(bda, static_cast<tBLE_ADDR_TYPE>(data->addr.type));
    GattServerManager &mgr = GetInstance();
    std::vector<int> serverIfs;
    {
        std::lock_guard<std::mutex> lock(mgr.mutex_);
        mgr.connectedPeerAddrs_[connectHandle] = data->addr;
        serverIfs = mgr.registeredServerIfs_;
    }
    const btgatt_server_callbacks_t callbacks = BtifGetGattServerCallbacksSnapshot();
    if (callbacks.connection_cb != nullptr) {
        for (int serverIf : serverIfs) {
            callbacks.connection_cb(connectHandle, serverIf, 1, bda, data->status);
        }
    }
}

void GattServerManager::GattServerAttLeDisconnected(uint16_t connectHandle,
                                                    AttLeDisconnectCallback *data, void *context)
{
    (void)context;
    /* The disconnect reason comes from the ATT layer: reason is the HCI
     * Disconnect Complete reason code (remote user terminated, encryption /
     * pairing failure, link timeout and friends are distinguished at the link
     * layer), status is the ATT layer's own teardown result
     * (LE_DISCONNECT_SUCCESS / LE_DISCONNECT_FAIL, see att.h). This path used
     * to drop data entirely and always report reason=0, so the upper layer
     * (HID Device et al.) saw reason=0 forever and could not diagnose the
     * disconnect cause; the values are now passed through to connection_cb
     * verbatim, with a log line. A null data keeps the legacy 0 semantics. */
    const uint8_t attStatus = (data != nullptr) ? data->status : LE_DISCONNECT_FAIL;
    const uint8_t reason = (data != nullptr) ? data->reason : 0;
    HILOGI("GattServerAttLeDisconnected conn=%{public}04x attStatus=0x%{public}02x hciReason=0x%{public}02x",
        connectHandle, attStatus, reason);
    GattServerManager &mgr = GetInstance();
    RawAddress bda {};
    std::vector<int> serverIfs;
    {
        std::lock_guard<std::mutex> lock(mgr.mutex_);
        auto it = mgr.connectedPeerAddrs_.find(connectHandle);
        if (it != mgr.connectedPeerAddrs_.end()) {
            bda = RawAddress(it->second.addr);
        }
        mgr.connectedPeerAddrs_.erase(connectHandle);
        mgr.negotiatedMtu_.erase(connectHandle);
        mgr.serviceChangedSubscribed_.erase(connectHandle);
        mgr.prepareWriteQueue_.erase(connectHandle);
        serverIfs = mgr.registeredServerIfs_;
    }
    /* pendingRequests_ is guarded by pendingMutex_; drop this connection's
     * entries so their transIds can be reused after disconnect. */
    {
        std::lock_guard<std::mutex> lock(mgr.pendingMutex_);
        for (auto it = mgr.pendingRequests_.begin(); it != mgr.pendingRequests_.end();) {
            if (it->second.connectHandle == connectHandle) {
                it = mgr.pendingRequests_.erase(it);
            } else {
                ++it;
            }
        }
    }

    if (!bda.IsEmpty()) {
        mgr.ClearPendingServerReadPhy(bda);
    }
    const btgatt_server_callbacks_t callbacks = BtifGetGattServerCallbacksSnapshot();
    if (callbacks.connection_cb != nullptr) {
        for (int serverIf : serverIfs) {
            callbacks.connection_cb(connectHandle, serverIf, 0, bda, reason);
        }
    }
}

}  // namespace bluetooth
}  // namespace OHOS
