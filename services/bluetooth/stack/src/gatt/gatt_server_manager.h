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

#ifndef BTSTACK_GATT_SERVER_MANAGER_H
#define BTSTACK_GATT_SERVER_MANAGER_H

#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "alarm.h"
#include "att.h"
#include "gatt/gatt_callback.h"
#include "gap_le_if.h"
#include "hardware/bluetooth.h"
#include "hardware/bt_common_types.h"
#include "types/raw_address.h"
#include "hardware/bt_gatt_server.h"

namespace OHOS {
namespace bluetooth {

/* Each entry models one served ATT attribute. To keep the attribute database
 * conformant with Core v5.2 Vol3 Part G 3.3, a characteristic occupies a
 * characteristic declaration attribute at handle H and a Characteristic Value
 * declaration attribute at handle H+1. The value bytes are stored on the
 * declaration attribute, while valueHandle_ holds the separate value attribute
 * handle (H+1) reported in the declaration. Descriptors (e.g. CCCD 0x2902)
 * follow at H+2 onward as their own BTGATT_DB_DESCRIPTOR attributes. */
struct GattServerAttribute {
    uint16_t handle;
    uint16_t valueHandle = 0;
    ::bluetooth::Uuid uuid;
    bt_gatt_db_attribute_type_t type;
    uint8_t properties;
    uint16_t permissions;
    /* Internal GAP/GATT attributes are built without explicit permission bits.
     * Application-registered attributes with permissions == 0 are not allowed
     * to inherit that default-readable behaviour. */
    bool internal = false;
    uint16_t includedHandle = 0;
    uint16_t includedEndHandle = 0;
    std::vector<uint8_t> value;
};

struct GattServerService {
    int serverIf;
    int serviceHandle;
    uint16_t startHandle;
    uint16_t endHandle;
    ::bluetooth::Uuid uuid;
    /* StopService gates peer access (inbound lookups skip disabled services);
     * attributes stay in the database, so no hash/service-changed side effects. */
    bool enabled = true;
    std::vector<GattServerAttribute> attributes;
};

struct PendingAttRequest {
    PendingAttRequest() = default;
    PendingAttRequest(uint16_t handle, uint16_t cid, uint16_t eventId, bool longRead)
        : connectHandle(handle), lecid(cid), event(eventId), isLongRead(longRead)
    {}
    uint16_t connectHandle;
    /* Source bearer of the request: a non-zero cid pins the response to the
     * requesting EATT channel (Vol 3 Part F, 3.3.3), zero keeps the UATT
     * fixed-channel resolution for legacy requests. */
    uint16_t lecid;
    uint16_t event;
    bool isLongRead;
    /* Commit stack CCCD copy only when the framework accepts (status == 0). */
    bool commitCccdOnResponse = false;
    uint16_t cccdHandle = 0;
    std::vector<uint8_t> cccdValue;
};

struct PendingServerReadPhy {
    GattReadPhyCallback cb;
    Alarm *alarm;
    RawAddress *bdaPtr;
};

class GattServerManager {
public:
    static GattServerManager &GetInstance();

    void Enable();

    bt_status_t Register(const ::bluetooth::Uuid &uuid, bool eattSupport);
    bt_status_t Unregister(int serverIf);
    bt_status_t Connect(int serverIf, const RawAddress &bdAddr, bool isDirect, int transport);
    bt_status_t Disconnect(int serverIf, const RawAddress &bdAddr, int connId);
    bt_status_t AddService(int serverIf, std::vector<btgatt_db_element_t> service);
    bt_status_t StopService(int serverIf, int serviceHandle);
    bt_status_t DeleteService(int serverIf, int serviceHandle);
    bt_status_t SendIndication(int serverIf, int attributeHandle, int connId,
                               int confirm, std::vector<uint8_t> value);
    bt_status_t SendResponse(int connId, int transId, int status,
                             const btgatt_response_t &response);
    /* Failure arm of SendResponse: Error Response plus confirmation report. */
    bt_status_t RespondAttErrorAndConfirm(uint16_t connectHandle, const PendingAttRequest &req,
        const btgatt_response_t &response, int status);
    /* Send a Read (isBlob = false) or Read Blob (isBlob = true) response. */
    bt_status_t SendReadOrBlobResponse(uint16_t connectHandle, uint16_t lecid,
                                       const btgatt_response_t &response, bool isBlob);
    bt_status_t SetPreferredPhy(const RawAddress &bdAddr, uint8_t txPhy,
                                uint8_t rxPhy, uint16_t phyOptions);
    bt_status_t ReadPhy(const RawAddress &bdAddr, GattReadPhyCallback cb);

    static void GapLePhyUpdateComplete(uint8_t status, const BtAddr *addr,
                                       uint8_t txPhy, uint8_t rxPhy, void *context);
    static void GapLeReadPhyResultCallback(uint8_t status, const BtAddr *addr,
                                           uint8_t txPhy, uint8_t rxPhy, void *context);

private:
    GattServerManager();
    GattServerManager(const GattServerManager &) = delete;
    GattServerManager &operator=(const GattServerManager &) = delete;

    void RegisterAttServerCallbacks();
    void InitReadByTypeHandlers();

    void RegisterGapConnCallback();
    /* Multi-slot per address: registers cb/alarm/bdaPtr and reports whether the
     * address transitioned from zero to one pending (the caller issues the GAP
     * command only then; a second request rides the in-flight command). */
    bool RegisterPendingServerReadPhy(const RawAddress &bdAddr,
                                      GattReadPhyCallback cb,
                                      Alarm *alarm, RawAddress *bdaPtr,
                                      bool *firstForAddr);

    void ClearPendingServerReadPhy(const RawAddress &bda);
    /* Removes and frees the caller's own pending entry by address pointer;
     * false only when the timeout already removed and reported it (the caller
     * must not re-report). Same contract as the implementation head comment
     * in gatt_server_read_phy.cpp. */
    bool TeardownOwnPendingServerReadPhy(const RawAddress &bdAddr, Alarm *alarm, RawAddress *bdaPtr);
    static void OnServerReadPhyTimeout(void *data);

    uint16_t FindConnectionHandleByAddr(const BtAddr *addr);

    void RegisterGenericAccessService();
    void RegisterGenericAttributeService();
    void RefreshGapDeviceName();
    /* Computes the database hash into hash; false when the AES-CMAC fails, in
     * which case the caller keeps the previous 0x2B2A value. Self-locking. */
    bool ComputeDatabaseHash(std::vector<uint8_t> &hash);
    /* Rewrites the Database Hash characteristic; no-op on crypto failure. Self-locking. */
    void UpdateDatabaseHash();
    /* Queues Service Changed indications to subscribed peers. Self-locking. */
    void NotifyServiceChanged();
    /* One candidate for the access-checked Read By Type value path: attribute
     * state collected under mutex_, access-checked after the lock is released
     * (Vol 3 Part F §3.4.4,1 filter semantics). */
    struct ReadByTypeCandidate {
        uint16_t handle = 0;
        uint16_t permissions = 0;
        bool internal = false;
        std::vector<uint8_t> value;
    };
    /* Collects value-attribute candidates for the five GAP/GATT value UUIDs;
     * the caller access-checks and assembles the ATT response. Called with
     * mutex_ held. */
    void CollectReadByTypeCandidates(uint16_t startH, uint16_t endH, uint16_t reqUuid,
        std::vector<ReadByTypeCandidate> &candidates, uint16_t &valueLen);
    /* Access-checks candidates and assembles the readable prefix into ATT
     * entries; false when the first candidate failed and its Error Response
     * was already sent. Called without mutex_. */
    bool FilterAndAssembleValueCandidates(uint16_t connectHandle, uint16_t cid, const BtAddr &peer,
        const std::vector<ReadByTypeCandidate> &candidates, std::vector<AttReadByTypeRspDataList> &results);
    /* Sends the collected entries (0x0A when the readable set is empty) and
     * releases the entry buffers in every path. Called without mutex_. */
    void SendReadByTypeResponse(uint16_t connectHandle, uint16_t cid, uint16_t reqUuid,
        uint16_t startH, uint16_t endH, uint16_t valueLen, std::vector<AttReadByTypeRspDataList> &results);
    /* Per-service inner scan for CollectReadByTypeCandidates; returns true
     * when a mixed-length attribute defers the rest to the next page. */
    bool ScanServiceReadByType(const GattServerService &service, uint16_t startH, uint16_t endH,
        uint16_t reqUuid, uint16_t &commonLen, bool &firstEntry,
        std::vector<ReadByTypeCandidate> &candidates);

    bool IsDescriptorHandle(uint16_t handle);
    GattServerService *FindGattServiceByStartHandle(uint16_t startHandle);
    GattServerAttribute *FindGattAttributeByHandle(uint16_t handle);
    /* Inbound-request variant: attributes of stopped services are not visible,
     * so reads/writes/prepare/execute answer as if the handle did not exist. */
    GattServerAttribute *FindEnabledGattAttributeByHandle(uint16_t handle);
    /* Allocate a characteristic (declaration handle + separate value handle),
     * store its value on the returned declaration attribute. */
    GattServerAttribute *AllocateCharacteristic(GattServerService &svc, const ::bluetooth::Uuid &uuid,
        uint8_t properties, std::vector<uint8_t> initialValue);
    GattServerAttribute *AllocateDescriptor(GattServerService &svc, const ::bluetooth::Uuid &uuid,
        std::vector<uint8_t> initialValue);
    /* Build one database element attribute, assigning handles and reporting the
     * assigned handle back through elem.attribute_handle. */
    GattServerAttribute BuildServiceElement(btgatt_db_element_t &elem);
    RawAddress GetPeerAddr(uint16_t connectHandle);
    BtAddr GetPeerBtAddr(uint16_t connectHandle);
    uint16_t GetNegotiatedMtu(uint16_t connectHandle, uint16_t cid);
    /* Returns 0 when the peer link satisfies the attribute permissions,
     * otherwise an ATT error code for Error Response. */
    uint8_t CheckAttAccess(const BtAddr &peer, uint16_t permissions, bool internal, bool isRead);
    uint16_t AllocateTransId(const PendingAttRequest &req);
    uint8_t MapAttRequestEventToOpcode(uint16_t event);

    void HandleAttExchangeMtu(uint16_t connectHandle, uint16_t cid, void *eventData);
    void HandleAttReadByGroupType(uint16_t connectHandle, uint16_t cid, void *eventData);
    /* Collect Primary Service declarations in the handle range for a Read By
     * Group Type response; valueLen is the per-entry value size (2 or 16). */
    void CollectGroupTypeServices(uint16_t startH, uint16_t endH,
        std::vector<AttReadGoupAttributeData> &services, uint16_t &valueLen);
    void HandleAttReadByType(uint16_t connectHandle, uint16_t cid, void *eventData);
    void ReadServiceDeclarations(uint16_t startH, uint16_t endH,
        std::vector<AttReadByTypeRspDataList> &results, uint16_t &valueLen);
    void ReadCharacteristicDeclarations(uint16_t startH, uint16_t endH,
        std::vector<AttReadByTypeRspDataList> &results, uint16_t &valueLen);
    void ReadDescriptorDeclarations(uint16_t startH, uint16_t endH, uint16_t reqUuid,
        std::vector<AttReadByTypeRspDataList> &results, uint16_t &valueLen);
    void ReadCharacteristicOrDescriptor(uint16_t startH, uint16_t endH,
        std::vector<AttReadByTypeRspDataList> &results, uint16_t &valueLen);
    void HandleAttRead(uint16_t connectHandle, uint16_t cid, uint16_t event, void *eventData);
    void HandleAttReadBlob(uint16_t connectHandle, uint16_t cid, uint16_t event, void *eventData);
    /* Resolve attribute read state under mutex_: value, permissions, kind.
     * Returns false when the handle does not resolve (caller answers 0x01). */
    bool LookupAttributeForRead(uint16_t handle, std::vector<uint8_t> &localValue,
        uint16_t &permissions, bool &internal, bool &isDesc);
    /* Forward a Read / Read Blob request to the framework serving callback. */
    void ForwardReadToFramework(uint16_t connectHandle, uint16_t cid, uint16_t event,
        uint16_t reqOpcode, uint16_t handle, bool isDesc, uint16_t offset, bool isLongRead);
    /* Resolve attribute write state under mutex_: permissions and kind.
     * Returns false when the handle does not resolve (caller answers 0x01). */
    bool LookupAttributeForWrite(uint16_t handle, uint16_t &permissions, bool &internal,
        bool &isCccd, bool &isDesc);
    /* Resolve permissions/internal of an attribute under mutex_.
     * Returns false when the handle does not resolve (caller answers 0x01). */
    bool LookupAttributePermissions(uint16_t handle, uint16_t &permissions, bool &internal);
    /* Store a CCCD value and refresh the Service Changed subscription. */
    void UpdateCccdValue(uint16_t connectHandle, uint16_t handle, const std::vector<uint8_t> &value);
    /* Locked core of UpdateCccdValue: caller must hold mutex_. Shared by the
     * direct-write paths and the prepare/execute commit loop (W18). */
    void UpdateCccdValueLocked(uint16_t connectHandle, uint16_t handle, const std::vector<uint8_t> &value);
    /* Forward a Write / Write Command to the framework serving callback. */
    void ForwardWriteToFramework(uint16_t connectHandle, uint16_t cid, uint16_t event,
        uint16_t reqOpcode, uint16_t handle, bool isDesc, bool needResponse,
        bool reportUnserved, const std::vector<uint8_t> &value, bool deferCccdCommit = false);
    /* Answer a READ BLOB request from the local database value; true when handled. */
    bool SendReadBlobFromLocalValue(uint16_t connectHandle, uint16_t cid,
        const AttReadBlobReqPrepareWriteValue &readBlob, const std::vector<uint8_t> &localValue);
    /* Dispatch the read-request family (Read / Read Blob / Read Multiple). */
    void HandleAttReadRequests(uint16_t connectHandle, uint16_t cid,
                               uint16_t event, void *eventData, Buffer *buffer);
    /* Validate one prepared write; returns 0 or the ATT error code. */
    uint8_t CheckPrepareWrite(uint16_t connectHandle, uint16_t handle);
    void HandleAttWrite(uint16_t connectHandle, uint16_t cid, uint16_t event, void *eventData, Buffer *buffer);
    /* Dispatch the write-request family (Write / Prepare / Execute / Write Command). */
    void HandleAttWriteRequests(uint16_t connectHandle, uint16_t cid,
                                uint16_t event, void *eventData, Buffer *buffer);
    void HandleAttExecuteWrite(uint16_t connectHandle, uint16_t cid, uint16_t event, void *eventData);
    /* Validate queued prepared writes then apply them; returns 0 or the ATT
     * error code with the failing handle in errorHandle (queue cleared either
     * way). A GAP name entry is forwarded to the framework after the lock. */
    uint8_t ApplyPreparedWrites(uint16_t connectHandle, uint16_t cid, uint16_t event, uint16_t &errorHandle);
    /* Update the Service Changed subscription state from a CCCD write (mutex_ held). */
    void UpdateServiceChangedSubscription(uint16_t connectHandle, uint16_t handle,
                                          const std::vector<uint8_t> &value);
    /* One attribute snapshot for a Read Multiple request. */
    struct ReadMultipleItem {
        uint16_t handle;
        uint16_t permissions;
        bool internal;
        std::vector<uint8_t> value;
    };
    /* Snapshot each requested attribute (per-item lock). */
    void CollectReadMultipleItems(Buffer *buffer, std::vector<ReadMultipleItem> &items,
        bool &invalidFound, uint16_t &invalidHandle);
    /* Access-check items and concatenate values; false when an error was answered. */
    bool BuildReadMultipleValues(uint16_t connectHandle, uint16_t cid, const BtAddr &peer,
        uint16_t negotiatedMtu, const std::vector<ReadMultipleItem> &items,
        std::vector<uint8_t> &values);
    void HandleAttReadMultiple(uint16_t connectHandle, uint16_t cid, Buffer *buffer);
    void HandleAttWriteCommand(uint16_t connectHandle, uint16_t cid, uint16_t event, void *eventData, Buffer *buffer);
    void HandleAttFindInformation(uint16_t connectHandle, uint16_t cid, void *eventData);
    /* Collect (handle, UUID) pairs in the range; mutex_ held by the caller. */
    void CollectHandleUuidPairsLocked(const AttHandleRange &range,
        std::vector<AttHandleUuid> &pairs, bool &has128);
    /* Send one Find Information response page, MTU-limited. */
    void SendFindInformationPage(uint16_t connectHandle, uint16_t cid,
        std::vector<AttHandleUuid> &pairs, bool has128);
    void HandleAttFindByTypeValue(uint16_t connectHandle, uint16_t cid, void *eventData, Buffer *buffer);
    /* Collect (handle, group end) infos of matching attributes under mutex_. */
    void CollectFindByTypeValueInfos(const AttFindByTypeValueReq &req, const uint8_t *valuePtr,
        uint32_t valueLen, std::vector<AttHandleInfo> &infos);
    void HandleAttUnsupported(uint16_t connectHandle, uint16_t cid, uint16_t event);
    /* Reply to an unknown ATT opcode with the request-not-supported error. */
    void HandleAttUnknownOpcode(uint16_t connectHandle, uint16_t cid, void *eventData);

    static void GattServerAttCallbackCid(uint16_t connectHandle, uint16_t cid,
                                         uint16_t event, void *eventData, Buffer *buffer, void *context);
    /* Request-event switch of GattServerAttCallbackCid. */
    static void DispatchAttRequestEvent(uint16_t connectHandle, uint16_t cid,
                                        uint16_t event, void *eventData, Buffer *buffer);
    static void GattServerAttLeConnected(uint16_t connectHandle,
                                         AttLeConnectCallback *data, void *context);
    static void GattServerAttLeDisconnected(uint16_t connectHandle,
                                            AttLeDisconnectCallback *data, void *context);

    std::mutex mutex_;
    std::vector<GattServerService> services_;
    std::vector<int> registeredServerIfs_;
    uint16_t nextAttHandle_ = 0x0001;
    uint16_t serverMtu_ = 247;
    std::map<uint16_t, uint16_t> negotiatedMtu_;
    std::map<uint16_t, BtAddr> connectedPeerAddrs_;
    std::map<uint16_t, std::function<void(uint16_t, uint16_t, uint16_t,
        std::vector<AttReadByTypeRspDataList>&, uint16_t&)>> readByTypeHandlers_;
    struct PrepareWriteEntry {
        uint16_t handle;
        uint16_t offset;
        std::vector<uint8_t> value;
    };
    /* §3.4.6,3 validation pass over one prepare queue; see the .cpp for the
     * error codes. Caller holds mutex_ and discards the queue on non-zero. */
    uint8_t ValidatePreparedQueueLocked(const std::vector<PrepareWriteEntry> &queue, uint16_t &errorHandle);
    void ClearPrepareWriteQueue(uint16_t connectHandle);
    void HandleAttPrepareWrite(uint16_t connectHandle, uint16_t cid, uint16_t event, void *eventData, Buffer *buffer);

    std::mutex pendingMutex_;
    std::unordered_map<uint16_t, PendingAttRequest> pendingRequests_;
    uint16_t nextTransId_ = 1;
    uint16_t nextServerIf_ = 1;
    bool attRegistered_ = false;
    bool gapServiceRegistered_ = false;
    bool gattServiceRegistered_ = false;
    std::string localName_ = "OpenHarmony";
    uint16_t gapDeviceNameHandle_ = 0;
    uint16_t databaseHashHandle_ = 0;
    uint16_t serviceChangedHandle_ = 0;
    uint16_t serviceChangedCccdHandle_ = 0;
    std::map<uint16_t, bool> serviceChangedSubscribed_;
    std::map<uint16_t, std::vector<PrepareWriteEntry>> prepareWriteQueue_;

    std::mutex pendingServerReadPhyMutex_;
    /* One queue per address: several framework callers may read the same PHY
     * concurrently; a single in-flight GAPIF command fans out to the queue. */
    std::unordered_map<RawAddress, std::vector<PendingServerReadPhy>> pendingServerReadPhy_;

    std::mutex regMutex_;
    bool gapLeConnRegistered_ = false;
    static constexpr uint64_t serverReadPhyTimeoutMs = 5000;
    static constexpr uint8_t serverReadPhyTimeoutStatus = 0xEE;
};

}  // namespace bluetooth
}  // namespace OHOS

#endif  // BTSTACK_GATT_SERVER_MANAGER_H
