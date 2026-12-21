/*
 * Copyright (C) 2026 Huawei Device Co., Ltd.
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
#define LOG_TAG "bt_stack_hid_host"
#endif

#include "hid_host_ble.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "btif/profiles/gatt/gatt.h"
#include "btif/profiles/gatt/gatt_internal.h"
#include "btif/common/bt_log_addr.h"
#include "gap_le_if.h"
#include "hid_common.h"
#include "hid_host_profile.h"
#include "log.h"
#include "log_util.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {

namespace {

/* ---------------- BLE HID Host (HOGP) ---------------- */
constexpr uint16_t HOGP_UUID_HID_SERVICE = 0x1812;
constexpr uint16_t HOGP_UUID_HID_INFO = 0x2A4A;
constexpr uint16_t HOGP_UUID_REPORT_MAP = 0x2A4B;
constexpr uint16_t HOGP_UUID_HID_CONTROL_POINT = 0x2A4C;
constexpr uint16_t HOGP_UUID_REPORT = 0x2A4D;
constexpr uint16_t HOGP_UUID_PROTOCOL_MODE = 0x2A4E;
constexpr uint16_t HOGP_UUID_PNP_ID = 0x2A50;
constexpr uint16_t HOGP_UUID_CCCD = 0x2902;
constexpr uint16_t HOGP_UUID_REPORT_REFERENCE = 0x2908;
constexpr size_t HOGP_REPORT_REFERENCE_LEN = 2;
constexpr size_t HOGP_REPORT_REFERENCE_ID_IDX = 0;
constexpr size_t HOGP_REPORT_REFERENCE_TYPE_IDX = 1;
constexpr uint8_t HOGP_REPORT_TYPE_INPUT = 0x01;

constexpr uint8_t HOGP_PROTOCOL_MODE_REPORT = 0x01;
constexpr uint8_t HOGP_CCCD_NOTIFY = 0x01;
constexpr uint8_t HOGP_CCCD_DISABLED = 0x00;
constexpr uint16_t HOGP_UINT16_HIGH_BYTE_SHIFT = 8;
constexpr uint32_t HOGP_REPORT_ITEM_MAX = 0xFFFF;
constexpr uint32_t HOGP_REPORT_BITS_MAX = 0xFFFF;

/* HID Report Map item encoding (Device Class Definition for HID 1.11, section 6.2). */
constexpr uint8_t HOGP_HID_ITEM_TYPE_MAIN = 0x00;
constexpr uint8_t HOGP_HID_ITEM_TYPE_GLOBAL = 0x01;
constexpr uint8_t HOGP_HID_ITEM_TAG_REPORT_SIZE = 0x07;
constexpr uint8_t HOGP_HID_ITEM_TAG_REPORT_ID = 0x08;
constexpr uint8_t HOGP_HID_ITEM_TAG_INPUT = 0x08;
constexpr uint8_t HOGP_HID_ITEM_TAG_REPORT_COUNT = 0x09;
constexpr uint8_t HOGP_HID_ITEM_LONG_PREFIX = 0xFE;
/* Long item layout after the prefix: bDataSize byte + bLongItemTag byte. */
constexpr size_t HOGP_HID_ITEM_LONG_PREFIX_LEN = 1;
constexpr size_t HOGP_HID_ITEM_LONG_HEADER_LEN = 2;
constexpr uint8_t HOGP_HID_ITEM_SIZE_MASK = 0x03;
constexpr uint8_t HOGP_HID_ITEM_SIZE_CODE_4 = 0x03;
constexpr size_t HOGP_HID_ITEM_MAX_BYTES = 4;
constexpr uint8_t HOGP_HID_ITEM_TYPE_SHIFT = 2;
constexpr uint8_t HOGP_HID_ITEM_TYPE_MASK = 0x03;
constexpr uint8_t HOGP_HID_ITEM_TAG_SHIFT = 4;
constexpr uint8_t HOGP_HID_ITEM_TAG_MASK = 0x0F;
constexpr uint32_t HOGP_BITS_PER_BYTE = 8;
constexpr uint32_t HOGP_BITS_ROUND_UP = 7;

/* Fixed layouts of the HID Information and PnP ID characteristics. */
constexpr size_t HOGP_HID_INFO_COUNTRY_IDX = 2;
constexpr size_t HOGP_PNP_SOURCE_IDX = 0;
constexpr size_t HOGP_PNP_VENDOR_ID_LO_IDX = 1;
constexpr size_t HOGP_PNP_VENDOR_ID_HI_IDX = 2;
constexpr size_t HOGP_PNP_PRODUCT_ID_LO_IDX = 3;
constexpr size_t HOGP_PNP_PRODUCT_ID_HI_IDX = 4;
constexpr size_t HOGP_PNP_VERSION_LO_IDX = 5;
constexpr size_t HOGP_PNP_VERSION_HI_IDX = 6;

/* One "%02x " formatted byte plus NUL. */
constexpr size_t HOGP_HEX_BYTE_BUF_LEN = 4;

constexpr uint16_t HOGP_HID_INFO_LEN = 4;
constexpr uint16_t HOGP_PNP_ID_LEN = 7;
constexpr uint16_t HOGP_DEFAULT_VENDOR_ID = 0x0001;
constexpr uint16_t HOGP_DEFAULT_PRODUCT_ID = 0x0001;
constexpr uint16_t HOGP_DEFAULT_PRODUCT_VERSION = 0x0100;
constexpr char HOGP_DEFAULT_DEVICE_NAME[] = "Bluetooth HID";

constexpr uint8_t HOGP_PROP_BIT_NOTIFY = 0x10;

constexpr int HOGP_GATT_SUCCESS = 0;
constexpr int HOGP_GATT_WRITE = 2;

/* 7.5ms / 15ms connection intervals. */
constexpr int HOGP_CONN_INTERVAL_MIN = 0x0006;
constexpr int HOGP_CONN_INTERVAL_MAX = 0x000C;
constexpr int HOGP_CONN_LATENCY = 0;
constexpr int HOGP_CONN_TIMEOUT = 500;
constexpr uint16_t HOGP_MIN_CE_LEN = 0;
constexpr uint16_t HOGP_MAX_CE_LEN = 0;

const btgatt_client_interface_t *GattClientClient()
{
    return BtifGetGattClientInterface();
}

constexpr uint8_t K_HID_APP_UUID_TAG[10] = {0x9E, 0xCA, 0x7A, 0x0C, 0x1B, 0x2E, 0x4D, 0x61, 0x9F, 0x30};

/* Protects interpose/routing state; g_routeMutex before GattCallbacksMutex. */
std::mutex g_routeMutex;
btgatt_client_callbacks_t g_prevCallbacksStorage = {};
const btgatt_client_callbacks_t *g_prevCallbacks = nullptr;
bool g_interposed = false;
std::set<int> g_hidClientIfs;
std::set<uint16_t> g_hidConns;
/* Recently released HID clientIfs; late callbacks must not be forwarded. */
constexpr size_t K_RELEASED_HID_CLIENT_IF_MAX = 16;
std::deque<int> g_releasedHidClientIfs;

bool MakeHidAppUuid(const BtAddr &addr, ::bluetooth::Uuid &out)
{
    ::bluetooth::Uuid::UUID128Bit bytes {};
    if (memcpy_s(bytes.data(), bytes.size(), K_HID_APP_UUID_TAG, sizeof(K_HID_APP_UUID_TAG)) != EOK) {
        HILOGE("[HOGP] build app uuid failed");
        return false;
    }
    if (memcpy_s(bytes.data() + sizeof(K_HID_APP_UUID_TAG), BT_ADDRESS_SIZE, addr.addr, BT_ADDRESS_SIZE) != EOK) {
        HILOGE("[HOGP] build app uuid failed");
        return false;
    }
    out = ::bluetooth::Uuid::From128BitBE(bytes);
    return true;
}

bool ParseHidAppUuid(const ::bluetooth::Uuid &uuid, std::string &addrStr)
{
    const ::bluetooth::Uuid::UUID128Bit bytes = uuid.To128BitBE();
    if (memcmp(bytes.data(), K_HID_APP_UUID_TAG, sizeof(K_HID_APP_UUID_TAG)) != 0) {
        return false;
    }
    BtAddr addr = {};
    if (memcpy_s(addr.addr, BT_ADDRESS_SIZE, bytes.data() + sizeof(K_HID_APP_UUID_TAG), BT_ADDRESS_SIZE) != EOK) {
        return false;
    }
    addrStr = BtAddrToString(addr);
    return true;
}

bool IsHidClientIf(int clientIf)
{
    std::lock_guard<std::mutex> lock(g_routeMutex);
    return clientIf != 0 && g_hidClientIfs.find(clientIf) != g_hidClientIfs.end();
}

void AddHidClientIf(int clientIf)
{
    if (clientIf == 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_routeMutex);
    g_hidClientIfs.insert(clientIf);
    /* A reused clientIf is a fresh registration, not a late callback. */
    auto iter = std::find(g_releasedHidClientIfs.begin(), g_releasedHidClientIfs.end(), clientIf);
    if (iter != g_releasedHidClientIfs.end()) {
        g_releasedHidClientIfs.erase(iter);
    }
}

/* Caller holds g_routeMutex. */
void RememberReleasedHidClientIf(int clientIf)
{
    if (clientIf <= 0) {
        return;
    }
    auto iter = std::find(g_releasedHidClientIfs.begin(), g_releasedHidClientIfs.end(), clientIf);
    if (iter != g_releasedHidClientIfs.end()) {
        g_releasedHidClientIfs.erase(iter);
    }
    g_releasedHidClientIfs.push_back(clientIf);
    while (g_releasedHidClientIfs.size() > K_RELEASED_HID_CLIENT_IF_MAX) {
        g_releasedHidClientIfs.pop_front();
    }
}

/* Clear stale released marker on fresh registration of a clientIf. */
void ForgetReleasedHidClientIf(int clientIf)
{
    if (clientIf == 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_routeMutex);
    auto iter = std::find(g_releasedHidClientIfs.begin(), g_releasedHidClientIfs.end(), clientIf);
    if (iter != g_releasedHidClientIfs.end()) {
        g_releasedHidClientIfs.erase(iter);
    }
}

bool ConsumeReleasedHidClientIf(int clientIf)
{
    if (clientIf == 0) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_routeMutex);
    auto iter = std::find(g_releasedHidClientIfs.begin(), g_releasedHidClientIfs.end(), clientIf);
    if (iter == g_releasedHidClientIfs.end()) {
        return false;
    }
    g_releasedHidClientIfs.erase(iter);
    return true;
}

void RemoveHidClientIf(int clientIf)
{
    std::lock_guard<std::mutex> lock(g_routeMutex);
    g_hidClientIfs.erase(clientIf);
    RememberReleasedHidClientIf(clientIf);
}

/* Release a GATT client registration not owned by any live device. */
void ReleaseHidClientIf(int clientIf)
{
    if (clientIf <= 0) {
        return;
    }
    RemoveHidClientIf(clientIf);
    const btgatt_client_interface_t *gatt = GattClientClient();
    if (gatt != nullptr && gatt->unregister_client != nullptr) {
        (void)gatt->unregister_client(clientIf);
    }
}

bool IsHidConn(int connId)
{
    std::lock_guard<std::mutex> lock(g_routeMutex);
    return connId > 0 && g_hidConns.find(static_cast<uint16_t>(connId)) != g_hidConns.end();
}

void AddHidConn(int connId)
{
    if (connId <= 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_routeMutex);
    g_hidConns.insert(static_cast<uint16_t>(connId));
}

void RemoveHidConn(int connId)
{
    std::lock_guard<std::mutex> lock(g_routeMutex);
    g_hidConns.erase(static_cast<uint16_t>(connId));
}

using BleTask = std::function<void(HidHostBleDevice &)>;

void PostByAddr(const std::string &addrStr, BleTask task, std::function<void()> onMissing = nullptr)
{
    const bool posted = HidHostProfile::GetInstance().PostTask([addrStr, task = std::move(task),
        onMissing]() {
        HidHostBleDevice *device = HidHostProfile::GetInstance().FindBleByAddrString(addrStr);
        if (device != nullptr) {
            task(*device);
        } else if (onMissing != nullptr) {
            onMissing();
        } else {
            HILOGW("[HOGP] device %{public}s gone, event dropped", BtLogAnonAddr(addrStr).c_str());
        }
    });
    if (!posted) {
        if (onMissing != nullptr) {
            onMissing();
        }
        HILOGW("[HOGP] post by addr failed, event dropped");
    }
}

void PostByConn(int connId, BleTask task)
{
    const bool posted = HidHostProfile::GetInstance().PostTask([connId, task = std::move(task)]() {
        HidHostBleDevice *device = HidHostProfile::GetInstance().FindBleByConnId(connId);
        if (device != nullptr) {
            task(*device);
        } else {
            HILOGW("[HOGP] conn %{public}d gone, event dropped", connId);
        }
    });
    if (!posted) {
        HILOGW("[HOGP] post by conn failed, event dropped");
    }
}

/* LE security result drives the session to discovery. */
void OnLeSecurityResult(const BtAddr *addr, uint8_t result, GAP_LeSecurityStatus status, void *context)
{
    (void)context;
    if (addr == nullptr) {
        return;
    }
    const std::string addrStr = BtAddrToString(*addr);
    HILOGI("[HOGP] LE security result=%{public}u status=%{public}d addr=%{public}s", result,
        static_cast<int>(status), BtLogAnonAddr(addrStr).c_str());
    PostByAddr(addrStr, [result, status](HidHostBleDevice &device) {
        device.OnSecurityResult(result, static_cast<int>(status));
    });
}

struct HidHostLePairContext {
    int reserved;
};
HidHostLePairContext g_hidHostLePairContext = { 0 };

void OnHidHostLePairComplete(const BtAddr *addr, uint8_t result, uint8_t keyType, void *context)
{
    (void)keyType;
    (void)context;
    if (addr == nullptr) {
        return;
    }
    const std::string addrStr = BtAddrToString(*addr);
    /* Ignore non-HID pairings (pairing is global). */
    if (!HidHostProfile::GetInstance().HasBleSession(addrStr)) {
        return;
    }
    HILOGI("[HOGP] LE pair complete result=%{public}u addr=%{public}s", result, BtLogAnonAddr(addrStr).c_str());
    PostByAddr(addrStr, [result](HidHostBleDevice &device) {
        device.OnPairComplete(result);
    });
}

bool SnapshotPrevCallbacks(btgatt_client_callbacks_t &out)
{
    std::lock_guard<std::mutex> lock(g_routeMutex);
    if (g_prevCallbacks == nullptr) {
        return false;
    }
    /* Refresh chained framework callbacks while interposed. */
    btgatt_client_callbacks_t latest = BtifGetGattClientCallbacksRawSnapshot();
    if (latest.register_client_cb != nullptr) {
        g_prevCallbacksStorage = latest;
    }
    out = g_prevCallbacksStorage;
    return true;
}

static void ForwardRegisterClient(int status, int clientIf, const ::bluetooth::Uuid &uuid)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.register_client_cb != nullptr) {
        cb.register_client_cb(status, clientIf, uuid);
    }
}

static void ForwardOpen(int connId, int status, int clientIf, const RawAddress &bda)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.open_cb != nullptr) {
        cb.open_cb(connId, status, clientIf, bda);
    }
}

static void ForwardClose(int connId, int status, int clientIf, const RawAddress &bda, int reason)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.close_cb != nullptr) {
        cb.close_cb(connId, status, clientIf, bda, reason);
    }
}

static void ForwardCancelOpen(int connId, int status, int clientIf, const RawAddress &bda)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.cancel_open_cb != nullptr) {
        cb.cancel_open_cb(connId, status, clientIf, bda);
    }
}

static void ForwardSearchComplete(int connId, int status)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.search_complete_cb != nullptr) {
        cb.search_complete_cb(connId, status);
    }
}

static void ForwardRegisterForNotification(int connId, int registered, int status, uint16_t handle)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.register_for_notification_cb != nullptr) {
        cb.register_for_notification_cb(connId, registered, status, handle);
    }
}

static void ForwardNotify(int connId, const btgatt_notify_params_t &pData)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.notify_cb != nullptr) {
        cb.notify_cb(connId, pData);
    }
}

static void ForwardReadCharacteristic(int connId, int status, btgatt_read_params_t *pData)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.read_characteristic_cb != nullptr) {
        cb.read_characteristic_cb(connId, status, pData);
    }
}

static void ForwardWriteCharacteristic(int connId, int status, uint16_t handle,
                                       const btgatt_rsp_params_t &pData)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.write_characteristic_cb != nullptr) {
        cb.write_characteristic_cb(connId, status, handle, pData);
    }
}

static void ForwardReadDescriptor(int connId, int status, const btgatt_read_params_t &pData)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.read_descriptor_cb != nullptr) {
        cb.read_descriptor_cb(connId, status, pData);
    }
}

static void ForwardWriteDescriptor(int connId, int status, uint16_t handle)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.write_descriptor_cb != nullptr) {
        cb.write_descriptor_cb(connId, status, handle);
    }
}

static void ForwardExecuteWrite(int connId, int status)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.execute_write_cb != nullptr) {
        cb.execute_write_cb(connId, status);
    }
}

static void ForwardReadRemoteRssi(int clientIf, const RawAddress &bda, int rssi, int status)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.read_remote_rssi_cb != nullptr) {
        cb.read_remote_rssi_cb(clientIf, bda, rssi, status);
    }
}

static void ForwardConfigureMtu(int connId, int status, int mtu)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.configure_mtu_cb != nullptr) {
        cb.configure_mtu_cb(connId, status, mtu);
    }
}

static void ForwardCongestion(int connId, bool congested)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.congestion_cb != nullptr) {
        cb.congestion_cb(connId, congested);
    }
}

static void ForwardGattDb(int connId, const btgatt_db_element_t *db, int count)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.get_gatt_db_cb != nullptr) {
        cb.get_gatt_db_cb(connId, db, count);
    }
}

static void ForwardServicesRemoved(int connId, uint16_t startHandle, uint16_t endHandle)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.services_removed_cb != nullptr) {
        cb.services_removed_cb(connId, startHandle, endHandle);
    }
}

static void ForwardServicesAdded(int connId, const btgatt_db_element_t &added, int addedCount)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.services_added_cb != nullptr) {
        cb.services_added_cb(connId, added, addedCount);
    }
}

static void ForwardPhyUpdated(int connId, uint8_t txPhy, uint8_t rxPhy, uint8_t status)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.phy_updated_cb != nullptr) {
        cb.phy_updated_cb(connId, txPhy, rxPhy, status);
    }
}

static void ForwardConnUpdated(int connId, uint16_t interval, uint16_t latency, uint16_t timeout,
                               uint8_t status)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.conn_updated_cb != nullptr) {
        cb.conn_updated_cb(connId, interval, latency, timeout, status);
    }
}

static void ForwardServiceChanged(int connId)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.service_changed_cb != nullptr) {
        cb.service_changed_cb(connId);
    }
}

static void ForwardConnState(int clientIf, const RawAddress &bda, int connId, bool connected, int reason)
{
    btgatt_client_callbacks_t cb {};
    if (SnapshotPrevCallbacks(cb) && cb.conn_state_cb != nullptr) {
        cb.conn_state_cb(clientIf, bda, connId, connected, reason);
    }
}

void OnRegisterClientCb(int status, int clientIf, const ::bluetooth::Uuid &uuid)
{
    HILOGI("[HOGP] register_client status=%{public}d clientIf=%{public}d", status, clientIf);
    std::string addrStr;
    if (!ParseHidAppUuid(uuid, addrStr)) {
        if (status == HOGP_GATT_SUCCESS && clientIf != 0) {
            ForgetReleasedHidClientIf(clientIf);
        }
        ForwardRegisterClient(status, clientIf, uuid);
        return;
    }
    HILOGI("[HOGP] register_client addr=%{public}s", BtLogAnonAddr(addrStr).c_str());
    if (status == HOGP_GATT_SUCCESS && clientIf != 0) {
        AddHidClientIf(clientIf);
    }
    PostByAddr(addrStr, [status, clientIf](HidHostBleDevice &device) {
        device.OnClientRegistered(status, clientIf);
    }, [status, clientIf]() {
        /* Device gone: release the registered clientIf. */
        if (status == HOGP_GATT_SUCCESS) {
            ReleaseHidClientIf(clientIf);
        }
    });
}

void OnOpenCb(int connId, int status, int clientIf, const RawAddress &bda)
{
    if (!IsHidClientIf(clientIf)) {
        if (ConsumeReleasedHidClientIf(clientIf)) {
            /* Late open for a link we already released: drop and retire the entry. */
            HILOGI("[HOGP] drop late open connId=%{public}d clientIf=%{public}d", connId, clientIf);
            if (status == HOGP_GATT_SUCCESS) {
                RemoveHidConn(connId);
            }
            return;
        }
        ForwardOpen(connId, status, clientIf, bda);
        return;
    }
    HILOGI("[HOGP] open connId=%{public}d status=%{public}d clientIf=%{public}d addr=%{public}s",
        connId, status, clientIf, BtLogAnonAddr(RawToAddrString(bda)).c_str());
    if (status == HOGP_GATT_SUCCESS) {
        AddHidConn(connId);
    }
    PostByAddr(RawToAddrString(bda), [connId, status](HidHostBleDevice &device) {
        device.OnOpen(connId, status);
    });
}

void OnCloseCb(int connId, int status, int clientIf, const RawAddress &bda, int reason)
{
    if (!IsHidClientIf(clientIf) && !IsHidConn(connId)) {
        if (ConsumeReleasedHidClientIf(clientIf)) {
            /* Late close for a link we already released: terminal, drop it. */
            HILOGI("[HOGP] drop late close connId=%{public}d clientIf=%{public}d", connId, clientIf);
            RemoveHidConn(connId);
            return;
        }
        ForwardClose(connId, status, clientIf, bda, reason);
        return;
    }
    HILOGI("[HOGP] close connId=%{public}d status=%{public}d clientIf=%{public}d reason=%{public}d addr=%{public}s",
        connId, status, clientIf, reason, BtLogAnonAddr(RawToAddrString(bda)).c_str());
    RemoveHidConn(connId);
    PostByAddr(RawToAddrString(bda), [connId, status, reason](HidHostBleDevice &device) {
        device.OnClose(connId, status, reason);
    });
}

void OnSearchCompleteCb(int connId, int status)
{
    if (!IsHidConn(connId)) {
        ForwardSearchComplete(connId, status);
        return;
    }
    PostByConn(connId, [connId, status](HidHostBleDevice &device) {
        device.OnSearchComplete(connId, status);
    });
}

void OnGattDbCb(int connId, const btgatt_db_element_t *db, int count)
{
    if (!IsHidConn(connId)) {
        ForwardGattDb(connId, db, count);
        return;
    }
    if (db == nullptr || count <= 0) {
        HILOGW("[HOGP] gatt db empty connId=%{public}d", connId);
        PostByConn(connId, [connId](HidHostBleDevice &device) {
            device.OnGattDb(connId, {});
        });
        return;
    }
    std::vector<btgatt_db_element_t> copy(db, db + count);
    PostByConn(connId, [connId, copy = std::move(copy)](HidHostBleDevice &device) {
        device.OnGattDb(connId, copy);
    });
}

void OnReadCharacteristicCb(int connId, int status, btgatt_read_params_t *pData)
{
    if (!IsHidConn(connId)) {
        ForwardReadCharacteristic(connId, status, pData);
        return;
    }
    if (pData == nullptr) {
        return;
    }
    uint16_t len = (pData->value.len <= BTGATT_MAX_ATTR_LEN) ? pData->value.len : BTGATT_MAX_ATTR_LEN;
    std::vector<uint8_t> value(pData->value.value, pData->value.value + len);
    uint16_t handle = pData->handle;
    PostByConn(connId, [connId, status, handle, value = std::move(value)](HidHostBleDevice &device) {
        device.OnReadCharacteristic(connId, status, handle, value);
    });
}

void OnWriteCharacteristicCb(int connId, int status, uint16_t handle, const btgatt_rsp_params_t &pData)
{
    if (!IsHidConn(connId)) {
        ForwardWriteCharacteristic(connId, status, handle, pData);
        return;
    }
    PostByConn(connId, [connId, status, handle](HidHostBleDevice &device) {
        device.OnWriteCharacteristic(connId, status, handle);
    });
}

void OnWriteDescriptorCb(int connId, int status, uint16_t handle)
{
    if (!IsHidConn(connId)) {
        ForwardWriteDescriptor(connId, status, handle);
        return;
    }
    PostByConn(connId, [connId, status, handle](HidHostBleDevice &device) {
        device.OnWriteDescriptor(connId, status, handle);
    });
}

void OnNotifyCb(int connId, const btgatt_notify_params_t &pData)
{
    if (!IsHidConn(connId)) {
        ForwardNotify(connId, pData);
        return;
    }
    uint16_t handle = pData.handle;
    uint16_t len = (pData.len <= BTGATT_MAX_ATTR_LEN) ? pData.len : BTGATT_MAX_ATTR_LEN;
    std::vector<uint8_t> value(pData.value, pData.value + len);
    PostByConn(connId, [connId, handle, value = std::move(value)](HidHostBleDevice &device) {
        device.OnNotify(connId, handle, value);
    });
}

void OnRegisterForNotificationCb(int connId, int registered, int status, uint16_t handle)
{
    if (!IsHidConn(connId)) {
        ForwardRegisterForNotification(connId, registered, status, handle);
        return;
    }
    HILOGI("[HOGP] register_for_notification connId=%{public}d registered=%{public}d status=%{public}d "
        "handle=%{public}04x", connId, registered, status, handle);
    PostByConn(connId, [connId, registered, status](HidHostBleDevice &device) {
        device.OnRegisterForNotification(connId, registered, status);
    });
}

void OnCancelOpenCb(int connId, int status, int clientIf, const RawAddress &bda)
{
    ForwardCancelOpen(connId, status, clientIf, bda);
}

void OnReadDescriptorCb(int connId, int status, const btgatt_read_params_t &pData)
{
    if (!IsHidConn(connId)) {
        ForwardReadDescriptor(connId, status, pData);
        return;
    }
    uint16_t handle = pData.handle;
    uint16_t len = (pData.value.len <= BTGATT_MAX_ATTR_LEN) ? pData.value.len : BTGATT_MAX_ATTR_LEN;
    std::vector<uint8_t> value(pData.value.value, pData.value.value + len);
    PostByConn(connId, [connId, status, handle, value = std::move(value)](HidHostBleDevice &device) {
        device.OnReadDescriptor(connId, status, handle, value);
    });
}

void OnExecuteWriteCb(int connId, int status)
{
    ForwardExecuteWrite(connId, status);
}

void OnReadRemoteRssiCb(int clientIf, const RawAddress &bda, int rssi, int status)
{
    ForwardReadRemoteRssi(clientIf, bda, rssi, status);
}

void OnConfigureMtuCb(int connId, int status, int mtu)
{
    ForwardConfigureMtu(connId, status, mtu);
}

void OnCongestionCb(int connId, bool congested)
{
    ForwardCongestion(connId, congested);
}

void OnServicesRemovedCb(int connId, uint16_t startHandle, uint16_t endHandle)
{
    ForwardServicesRemoved(connId, startHandle, endHandle);
}

void OnServicesAddedCb(int connId, const btgatt_db_element_t &added, int addedCount)
{
    ForwardServicesAdded(connId, added, addedCount);
}

void OnPhyUpdatedCb(int connId, uint8_t txPhy, uint8_t rxPhy, uint8_t status)
{
    ForwardPhyUpdated(connId, txPhy, rxPhy, status);
}

void OnConnUpdatedCb(int connId, uint16_t interval, uint16_t latency, uint16_t timeout, uint8_t status)
{
    ForwardConnUpdated(connId, interval, latency, timeout, status);
}

void OnServiceChangedCb(int connId)
{
    ForwardServiceChanged(connId);
}

void OnConnStateCb(int clientIf, const RawAddress &bda, int connId, bool connected, int reason)
{
    ForwardConnState(clientIf, bda, connId, connected, reason);
}

}  // namespace

namespace {
const btgatt_client_callbacks_t kChainedCallbacks = {
    OnRegisterClientCb,             /* register_client_cb */
    OnOpenCb,                       /* open_cb */
    OnCloseCb,                      /* close_cb */
    OnCancelOpenCb,                 /* cancel_open_cb */
    OnSearchCompleteCb,             /* search_complete_cb */
    OnRegisterForNotificationCb,    /* register_for_notification_cb */
    OnNotifyCb,                     /* notify_cb */
    OnReadCharacteristicCb,         /* read_characteristic_cb */
    OnWriteCharacteristicCb,        /* write_characteristic_cb */
    OnReadDescriptorCb,             /* read_descriptor_cb */
    OnWriteDescriptorCb,            /* write_descriptor_cb */
    OnExecuteWriteCb,               /* execute_write_cb */
    OnReadRemoteRssiCb,             /* read_remote_rssi_cb */
    OnConfigureMtuCb,               /* configure_mtu_cb */
    OnCongestionCb,                 /* congestion_cb */
    OnGattDbCb,                     /* get_gatt_db_cb */
    OnServicesRemovedCb,            /* services_removed_cb */
    OnServicesAddedCb,              /* services_added_cb */
    OnPhyUpdatedCb,                 /* phy_updated_cb */
    OnConnUpdatedCb,                /* conn_updated_cb */
    OnServiceChangedCb,             /* service_changed_cb */
    OnConnStateCb,                  /* conn_state_cb */
};

void EnsureInterposed()
{
    bool needEnable = false;
    {
        std::lock_guard<std::mutex> lock(g_routeMutex);
        /* Keep chained target in sync with framework callbacks. */
        g_prevCallbacksStorage = BtifGetGattClientCallbacksRawSnapshot();
        g_prevCallbacks = &g_prevCallbacksStorage;
        if (!g_interposed) {
            BtifGattOverrideClientCallbacks(&kChainedCallbacks);
            g_interposed = true;
            needEnable = true;
        }
    }
    if (needEnable) {
        BtifGattClientEnable();
        HILOGI("[HOGP] gatt client callbacks interposed");
    }
}
}  // namespace

void HidHostBleReleaseGattInterpose()
{
    std::lock_guard<std::mutex> lock(g_routeMutex);
    if (g_interposed) {
        BtifGattOverrideClientCallbacks(nullptr);
    }
    g_prevCallbacks = nullptr;
    g_prevCallbacksStorage = {};
    g_interposed = false;
    g_hidClientIfs.clear();
    g_hidConns.clear();
    g_releasedHidClientIfs.clear();
    HILOGI("[HOGP] gatt client callbacks restored");
}

HidHostBleDevice::HidHostBleDevice(const BtAddr &addr)
    : addr_(addr), addrStr_(BtAddrToString(addr)), anonAddr_(BtLogAnonAddr(addrStr_))
{
}

HidHostBleDevice::~HidHostBleDevice()
{
    CleanupLocal();
    ReleaseClient();
}

int HidHostBleDevice::Connect()
{
    if (state_ != BleState::IDLE) {
        HILOGW("[HOGP] %{public}s connect ignored, state=%{public}d", anonAddr_.c_str(), static_cast<int>(state_));
        return HID_HOST_FAILURE;
    }
    disconnectPending_ = false;
    const btgatt_client_interface_t *gatt = GattClientClient();
    if (gatt == nullptr || gatt->register_client == nullptr) {
        HILOGE("[HOGP] %{public}s gatt client interface unavailable", anonAddr_.c_str());
        return HID_HOST_FAILURE;
    }
    EnsureInterposed();
    NotifyState(HidHostConnState::CONNECTING);
    state_ = BleState::REGISTERING;
    ::bluetooth::Uuid appUuid {};
    if (!MakeHidAppUuid(addr_, appUuid)) {
        state_ = BleState::IDLE;
        NotifyState(HidHostConnState::DISCONNECTED);
        return HID_HOST_FAILURE;
    }
    bt_status_t status = gatt->register_client(appUuid, false);
    if (status != BT_STATUS_SUCCESS) {
        HILOGE("[HOGP] %{public}s register gatt client failed st=%{public}d", anonAddr_.c_str(), status);
        state_ = BleState::IDLE;
        NotifyState(HidHostConnState::DISCONNECTED);
        return HID_HOST_FAILURE;
    }
    HILOGI("[HOGP] %{public}s registering gatt client", anonAddr_.c_str());
    return HID_HOST_SUCCESS;
}

void HidHostBleDevice::OnClientRegistered(int status, int clientIf)
{
    if (disconnectPending_) {
        HILOGI("[HOGP] %{public}s register cb while disconnect pending status=%{public}d clientIf=%{public}d",
            anonAddr_.c_str(), status, clientIf);
        if (status == HOGP_GATT_SUCCESS && clientIf != 0) {
            ReleaseHidClientIf(clientIf);
        }
        FinalizeDisconnect();
        return;
    }
    if (state_ != BleState::REGISTERING) {
        HILOGW("[HOGP] %{public}s register cb ignored, state=%{public}d", anonAddr_.c_str(),
            static_cast<int>(state_));
        if (status == HOGP_GATT_SUCCESS) {
            ReleaseHidClientIf(clientIf);
        }
        return;
    }
    if (status != HOGP_GATT_SUCCESS || clientIf == 0) {
        if (status == HOGP_GATT_SUCCESS) {
            ReleaseHidClientIf(clientIf);
        }
        FailAndDisconnect("gatt client register rejected");
        return;
    }
    clientIf_ = clientIf;
    ConnectGatt();
}

void HidHostBleDevice::ConnectGatt()
{
    const btgatt_client_interface_t *gatt = GattClientClient();
    if (gatt == nullptr || gatt->connect == nullptr) {
        FailAndDisconnect("gatt client interface unavailable");
        return;
    }
    state_ = BleState::CONNECTING;
    bt_status_t status = gatt->connect(clientIf_, BtAddrToRaw(addr_), true, BT_TRANSPORT_LE, false, 0);
    if (status != BT_STATUS_SUCCESS) {
        HILOGE("[HOGP] %{public}s LE connect request failed st=%{public}d", anonAddr_.c_str(), status);
        FailAndDisconnect("le connect request failed");
        return;
    }
    HILOGI("[HOGP] %{public}s connecting, clientIf=%{public}d", anonAddr_.c_str(), clientIf_);
}

int HidHostBleDevice::Disconnect()
{
    if (state_ == BleState::IDLE && connId_ == 0 && clientIf_ == 0) {
        return HID_HOST_SUCCESS;
    }
    if (state_ == BleState::DISCONNECTING) {
        return HID_HOST_SUCCESS;
    }
    if (connId_ == 0 && (state_ == BleState::REGISTERING || state_ == BleState::CONNECTING)) {
        /* Keep GATT client until the in-flight connect callback arrives. */
        state_ = BleState::DISCONNECTING;
        disconnectPending_ = true;
        NotifyState(HidHostConnState::DISCONNECTED);
        HILOGI("[HOGP] %{public}s disconnect pending in-flight connect", anonAddr_.c_str());
        return HID_HOST_SUCCESS;
    }
    state_ = BleState::DISCONNECTING;
    const btgatt_client_interface_t *gatt = GattClientClient();
    if (connId_ != 0 && clientIf_ != 0 && gatt != nullptr && gatt->disconnect != nullptr) {
        (void)gatt->disconnect(clientIf_, BtAddrToRaw(addr_), connId_);
        RemoveHidConn(connId_);
    }
    FinalizeDisconnect();
    HILOGI("[HOGP] %{public}s disconnected", anonAddr_.c_str());
    return HID_HOST_SUCCESS;
}

void HidHostBleDevice::OnOpen(int connId, int status)
{
    if (disconnectPending_) {
        HILOGI("[HOGP] %{public}s open cb while disconnect pending connId=%{public}d status=%{public}d",
            anonAddr_.c_str(), connId, status);
        if (status == HOGP_GATT_SUCCESS && connId != 0) {
            RemoveHidConn(connId);
        }
        FinalizeDisconnect();
        return;
    }
    if (state_ == BleState::IDLE && connId_ == 0 && clientIf_ == 0) {
        HILOGW("[HOGP] %{public}s open cb ignored in idle state connId=%{public}d status=%{public}d",
            anonAddr_.c_str(), connId, status);
        return;
    }
    if (status != HOGP_GATT_SUCCESS) {
        FailAndDisconnect("open failed");
        return;
    }
    connId_ = static_cast<uint16_t>(connId);
    state_ = BleState::ENCRYPTING;
    HILOGI("[HOGP] %{public}s connected connId=%{public}04x, request encryption, discovery on result",
        anonAddr_.c_str(), connId_);
    RequestLinkEncryption();
}

void HidHostBleDevice::OnSecurityResult(uint8_t result, int status)
{
    if (state_ != BleState::ENCRYPTING) {
        HILOGW("[HOGP] %{public}s security result ignored, state=%{public}d",
            anonAddr_.c_str(), static_cast<int>(state_));
        return;
    }
    if (result == GAP_STATUS_SUCCESS && status >= static_cast<int>(GAP_LE_UNAUTHENTICATED_ENCRYPTION)) {
        HILOGI("[HOGP] %{public}s LE link secured status=%{public}d, start discovery",
            anonAddr_.c_str(), status);
    } else {
        /* Security failure: disconnect instead of continuing discovery. */
        HILOGE("[HOGP] %{public}s LE security failed result=%{public}u status=%{public}d",
            anonAddr_.c_str(), result, status);
        FailAndDisconnect("link security failed");
        return;
    }
    state_ = BleState::DISCOVERING;
    StartDiscovery();
}

void HidHostBleDevice::RequestLinkEncryption()
{
    BtAddr addr = addr_;
    /* Encrypt bonded peers with the persisted LTK first; pair only without key. */
    int ret = GAPIF_LeRequestSecurity(&addr, GAP_LE_UNAUTHENTICATED_ENCRYPTION, OnLeSecurityResult, nullptr);
    if (ret == BT_SUCCESS) {
        HILOGI("[HOGP] %{public}s LE link security requested, waiting for result callback", anonAddr_.c_str());
        return;
    }
    HILOGW("[HOGP] %{public}s LE security request failed(ret=%{public}d), pair instead", anonAddr_.c_str(), ret);
    ret = GAPIF_LePair(&addr);
    if (ret != BT_SUCCESS) {
        HILOGE("[HOGP] %{public}s request LE pairing failed ret=%{public}d", anonAddr_.c_str(), ret);
        FailAndDisconnect("LE security and pairing request failed");
        return;
    }
    pairFallbackPending_ = true;
    HILOGI("[HOGP] %{public}s LE pairing requested, waiting for pair result before discovery", anonAddr_.c_str());
}

void HidHostBleDevice::OnPairComplete(uint8_t result)
{
    if (state_ != BleState::ENCRYPTING || !pairFallbackPending_) {
        HILOGI("[HOGP] %{public}s LE pair result ignored state=%{public}d fallback=%{public}d",
            anonAddr_.c_str(), static_cast<int>(state_), pairFallbackPending_ ? 1 : 0);
        return;
    }
    pairFallbackPending_ = false;
    if (result != GAP_STATUS_SUCCESS) {
        HILOGE("[HOGP] %{public}s LE pairing failed result=%{public}u", anonAddr_.c_str(), result);
        FailAndDisconnect("LE pairing failed");
        return;
    }
    HILOGI("[HOGP] %{public}s LE pairing succeeded, verify link security", anonAddr_.c_str());
    BtAddr addr = addr_;
    int ret = GAPIF_LeRequestSecurity(&addr, GAP_LE_UNAUTHENTICATED_ENCRYPTION, OnLeSecurityResult, nullptr);
    if (ret != BT_SUCCESS) {
        HILOGE("[HOGP] %{public}s LE security request after pairing failed ret=%{public}d",
            anonAddr_.c_str(), ret);
        FailAndDisconnect("LE security request after pairing failed");
    }
}

void HidHostBleDevice::OnClose(int connId, int status, int reason)
{
    HILOGI("[HOGP] %{public}s closed connId=%{public}d status=%{public}d reason=%{public}d",
        anonAddr_.c_str(), connId, status, reason);
    if (state_ == BleState::IDLE && connId_ == 0 && clientIf_ == 0) {
        return;
    }
    CleanupLocal();
    NotifyState(HidHostConnState::DISCONNECTED);
    ReleaseClient();
    ScheduleSessionCleanup();
}

void HidHostBleDevice::StartDiscovery()
{
    const btgatt_client_interface_t *gatt = GattClientClient();
    if (gatt == nullptr || gatt->search_service == nullptr) {
        FailAndDisconnect("gatt client interface unavailable");
        return;
    }
    if (gatt->conn_parameter_update != nullptr) {
        bt_status_t paramRet = gatt->conn_parameter_update(BtAddrToRaw(addr_),
            HOGP_CONN_INTERVAL_MIN, HOGP_CONN_INTERVAL_MAX, HOGP_CONN_LATENCY, HOGP_CONN_TIMEOUT,
            HOGP_MIN_CE_LEN, HOGP_MAX_CE_LEN);
        if (paramRet == BT_STATUS_SUCCESS) {
            HILOGI("[HOGP] %{public}s request conn interval [%{public}d..%{public}d]",
                anonAddr_.c_str(), HOGP_CONN_INTERVAL_MIN, HOGP_CONN_INTERVAL_MAX);
        } else {
            HILOGW("[HOGP] %{public}s request conn interval failed ret=%{public}d",
                anonAddr_.c_str(), paramRet);
        }
    }
    ::bluetooth::Uuid hidUuid = ::bluetooth::Uuid::From16Bit(HOGP_UUID_HID_SERVICE);
    bt_status_t status = gatt->search_service(static_cast<int>(connId_), &hidUuid);
    if (status != BT_STATUS_SUCCESS) {
        HILOGW("[HOGP] %{public}s search service ret=%{public}d", anonAddr_.c_str(), status);
        FailAndDisconnect("search service failed");
        return;
    }
    HILOGI("[HOGP] %{public}s search HID service(0x%{public}04x)", anonAddr_.c_str(), HOGP_UUID_HID_SERVICE);
}

void HidHostBleDevice::OnSearchComplete(int connId, int status)
{
    if (state_ != BleState::DISCOVERING || connId != static_cast<int>(connId_)) {
        return;
    }
    if (status != HOGP_GATT_SUCCESS) {
        HILOGW("[HOGP] %{public}s service discovery status=%{public}d", anonAddr_.c_str(), status);
        FailAndDisconnect("service discovery failed");
        return;
    }
    const btgatt_client_interface_t *gatt = GattClientClient();
    if (gatt == nullptr || gatt->get_gatt_db == nullptr || gatt->get_gatt_db(connId) != BT_STATUS_SUCCESS) {
        HILOGW("[HOGP] %{public}s get gatt db failed", anonAddr_.c_str());
        FailAndDisconnect("get gatt db failed");
    }
}

void HidHostBleDevice::OnGattDb(int connId, const std::vector<btgatt_db_element_t> &db)
{
    if (connId != static_cast<int>(connId_) || state_ != BleState::DISCOVERING) {
        return;
    }
    if (!ParseHogpDatabase(db)) {
        HILOGW("[HOGP] %{public}s no usable HOGP service, db len=%{public}zu", anonAddr_.c_str(), db.size());
        FailAndDisconnect("no usable HOGP service");
        return;
    }
    HILOGI("[HOGP] %{public}s handles: info=%{public}04x map=%{public}04x proto=%{public}04x "
        "input=%{public}04x cccd=%{public}04x ctrl=%{public}04x reports=%{public}zu",
        anonAddr_.c_str(), handles_.hidInfo, handles_.reportMap, handles_.protocolMode,
        handles_.inputReport, handles_.inputReportCccd, handles_.controlPoint,
        handles_.notifyReports.size());
    for (const auto &report : handles_.notifyReports) {
        HILOGI("[HOGP] %{public}s input report value=0x%{public}04x cccd=0x%{public}04x",
            anonAddr_.c_str(), report.valueHandle, report.cccdHandle);
    }
    state_ = BleState::READING_INFO;
    ReadHidInfo();
}

void HidHostBleDevice::HandleHogpCharacteristic(const btgatt_db_element_t &element)
{
    if (!element.uuid.Is16Bit()) {
        return;
    }
    switch (element.uuid.As16Bit()) {
        case HOGP_UUID_HID_INFO:
            handles_.hidInfo = element.attribute_handle;
            break;
        case HOGP_UUID_REPORT_MAP:
            handles_.reportMap = element.attribute_handle;
            break;
        case HOGP_UUID_PROTOCOL_MODE:
            handles_.protocolMode = element.attribute_handle;
            break;
        case HOGP_UUID_HID_CONTROL_POINT:
            handles_.controlPoint = element.attribute_handle;
            break;
        case HOGP_UUID_PNP_ID:
            handles_.pnpId = element.attribute_handle;
            break;
        case HOGP_UUID_REPORT:
            if ((element.properties & HOGP_PROP_BIT_NOTIFY) != 0) {
                if (handles_.inputReport == 0) {
                    handles_.inputReport = element.attribute_handle;
                }
                handles_.notifyReports.push_back({element.attribute_handle, 0});
            }
            break;
        default:
            break;
    }
}

void HidHostBleDevice::HandleHogpDescriptor(const btgatt_db_element_t &element, uint16_t ownerValueHandle)
{
    if (ownerValueHandle == 0 || !element.uuid.Is16Bit() || handles_.notifyReports.empty()) {
        return;
    }
    uint16_t uuid = element.uuid.As16Bit();
    if (uuid == HOGP_UUID_REPORT_REFERENCE) {
        for (auto &report : handles_.notifyReports) {
            if (report.valueHandle == ownerValueHandle && report.reportRefHandle == 0) {
                report.reportRefHandle = element.attribute_handle;
                return;
            }
        }
        return;
    }
    if (uuid != HOGP_UUID_CCCD) {
        return;
    }
    NotifyReport &last = handles_.notifyReports.back();
    if (last.valueHandle != ownerValueHandle || last.cccdHandle != 0) {
        return;
    }
    last.cccdHandle = element.attribute_handle;
    if (handles_.inputReportCccd == 0 && last.valueHandle == handles_.inputReport) {
        handles_.inputReportCccd = element.attribute_handle;
    }
}

bool HidHostBleDevice::ParseHogpDatabase(const std::vector<btgatt_db_element_t> &db)
{
    handles_ = {};
    uint16_t hidStart = 0;
    uint16_t hidEnd = 0;
    for (const auto &element : db) {
        if (element.type == BTGATT_DB_PRIMARY_SERVICE && element.uuid.Is16Bit() &&
            element.uuid.As16Bit() == HOGP_UUID_HID_SERVICE) {
            hidStart = element.start_handle;
            hidEnd = element.end_handle;
            break;
        }
    }
    if (hidStart == 0 || hidEnd < hidStart) {
        return false;
    }
    handles_.hasHidService = true;

    uint16_t ownerValueHandle = 0;
    for (const auto &element : db) {
        if (element.attribute_handle < hidStart || element.attribute_handle > hidEnd) {
            continue;
        }
        if (element.type == BTGATT_DB_CHARACTERISTIC) {
            ownerValueHandle = element.attribute_handle;
            HandleHogpCharacteristic(element);
        } else if (element.type == BTGATT_DB_DESCRIPTOR) {
            HandleHogpDescriptor(element, ownerValueHandle);
        }
    }
    return handles_.reportMap != 0;
}

void HidHostBleDevice::ReadHidInfo()
{
    if (handles_.hidInfo == 0) {
        ReadReportMap();
        return;
    }
    const btgatt_client_interface_t *gatt = GattClientClient();
    if (gatt == nullptr || gatt->read_characteristic == nullptr ||
        gatt->read_characteristic(connId_, handles_.hidInfo, 0) != BT_STATUS_SUCCESS) {
        ReadReportMap();
    }
}

void HidHostBleDevice::ReadReportMap()
{
    if (handles_.reportMap == 0) {
        FailAndDisconnect("report map missing");
        return;
    }
    reportMap_.clear();
    const btgatt_client_interface_t *gatt = GattClientClient();
    if (gatt == nullptr || gatt->read_characteristic == nullptr ||
        gatt->read_characteristic(connId_, handles_.reportMap, 0) != BT_STATUS_SUCCESS) {
        FailAndDisconnect("read report map failed");
    }
}

void HidHostBleDevice::FinishReportMap()
{
    HILOGI("[HOGP] %{public}s report map len=%{public}zu", anonAddr_.c_str(), reportMap_.size());
    DumpReportMap();
    ParseReportMap();
    BindInputReportsFromReferences();
}

void HidHostBleDevice::OnReadCharacteristic(int connId, int status, uint16_t handle,
                                            const std::vector<uint8_t> &value)
{
    if (state_ == BleState::IDLE || connId != static_cast<int>(connId_)) {
        return;
    }
    if (handle == handles_.hidInfo) {
        if (status == HOGP_GATT_SUCCESS && value.size() >= HOGP_HID_INFO_LEN) {
            hidVersion_ = static_cast<uint16_t>(value[0] |
                (static_cast<uint16_t>(value[1]) << HOGP_UINT16_HIGH_BYTE_SHIFT));
            hidCountry_ = value[HOGP_HID_INFO_COUNTRY_IDX];
        } else {
            HILOGW("[HOGP] %{public}s read HID information failed status=%{public}d", anonAddr_.c_str(), status);
        }
        ReadReportMap();
        return;
    }
    if (handle == handles_.reportMap) {
        /* GATT client completes ATT long reads and delivers the whole value. */
        if (status != HOGP_GATT_SUCCESS || value.empty()) {
            FailAndDisconnect("report map read failed");
            return;
        }
        reportMap_ = value;
        FinishReportMap();
        return;
    }
    if (handle == handles_.pnpId) {
        ParsePnpId(status, value);
        WriteProtocolMode();
    }
}

void HidHostBleDevice::DumpReportMap()
{
    constexpr size_t chunk = 32;
    char byte[HOGP_HEX_BYTE_BUF_LEN] = {0};
    for (size_t offset = 0; offset < reportMap_.size(); offset += chunk) {
        std::string line;
        for (size_t i = offset; i < reportMap_.size() && i < offset + chunk; i++) {
            if (snprintf_s(byte, sizeof(byte), sizeof(byte) - 1, "%02x ", reportMap_[i]) < 0) {
                continue;
            }
            line += byte;
        }
        HILOGD("[HOGP] %{public}s report map[%{public}02zu]: %{public}s",
            anonAddr_.c_str(), offset, line.c_str());
    }
}

void HidHostBleDevice::ApplyReportMapItem(uint8_t type, uint8_t tag, uint32_t value,
    uint8_t &reportId, uint32_t &reportSize, uint32_t &reportCount, std::vector<InputReportBits> &reports)
{
    if (type == HOGP_HID_ITEM_TYPE_GLOBAL && tag == HOGP_HID_ITEM_TAG_REPORT_ID) {
        reportId = static_cast<uint8_t>(value);
        return;
    }
    if (type == HOGP_HID_ITEM_TYPE_GLOBAL && tag == HOGP_HID_ITEM_TAG_REPORT_SIZE) {
        reportSize = (value > HOGP_REPORT_ITEM_MAX) ? HOGP_REPORT_ITEM_MAX : value;
        return;
    }
    if (type == HOGP_HID_ITEM_TYPE_GLOBAL && tag == HOGP_HID_ITEM_TAG_REPORT_COUNT) {
        reportCount = (value > HOGP_REPORT_ITEM_MAX) ? HOGP_REPORT_ITEM_MAX : value;
        return;
    }
    if (type != HOGP_HID_ITEM_TYPE_MAIN || tag != HOGP_HID_ITEM_TAG_INPUT || reportId == 0) {
        return;
    }
    uint32_t bits = 0;
    if (reportSize != 0 && reportCount > (HOGP_REPORT_BITS_MAX / reportSize)) {
        bits = HOGP_REPORT_BITS_MAX;
    } else {
        bits = reportSize * reportCount;
    }
    for (auto &entry : reports) {
        if (entry.id == reportId) {
            entry.bits = (entry.bits > (HOGP_REPORT_BITS_MAX - bits)) ? HOGP_REPORT_BITS_MAX : (entry.bits + bits);
            return;
        }
    }
    reports.push_back({reportId, bits});
}

std::vector<HidHostBleDevice::ReportMapReport> HidHostBleDevice::ParseReportMapEntries(
    const std::vector<uint8_t> &reportMap)
{
    std::vector<InputReportBits> reports;
    uint32_t reportSize = 0;
    uint32_t reportCount = 0;
    uint8_t reportId = 0;
    size_t i = 0;
    while (i < reportMap.size()) {
        const uint8_t prefix = reportMap[i];
        if (prefix == HOGP_HID_ITEM_LONG_PREFIX) {
            if (i + HOGP_HID_ITEM_LONG_HEADER_LEN >= reportMap.size()) {
                break;
            }
            const size_t skip =
                HOGP_HID_ITEM_LONG_PREFIX_LEN + HOGP_HID_ITEM_LONG_HEADER_LEN + reportMap[i + 1];
            if (i + skip > reportMap.size()) {
                break;
            }
            i += skip;
            continue;
        }
        size_t size = prefix & HOGP_HID_ITEM_SIZE_MASK;
        if (size == HOGP_HID_ITEM_SIZE_CODE_4) {
            size = HOGP_HID_ITEM_MAX_BYTES;
        }
        if (i + 1 + size > reportMap.size()) {
            break;
        }
        uint32_t value = 0;
        for (size_t b = 0; b < size; b++) {
            value |= static_cast<uint32_t>(reportMap[i + 1 + b]) << (HOGP_UINT16_HIGH_BYTE_SHIFT * b);
        }
        const uint8_t type = (prefix >> HOGP_HID_ITEM_TYPE_SHIFT) & HOGP_HID_ITEM_TYPE_MASK;
        const uint8_t tag = (prefix >> HOGP_HID_ITEM_TAG_SHIFT) & HOGP_HID_ITEM_TAG_MASK;
        ApplyReportMapItem(type, tag, value, reportId, reportSize, reportCount, reports);
        i += 1 + size;
    }
    std::vector<ReportMapReport> result;
    for (const auto &entry : reports) {
        const uint16_t dataLen = static_cast<uint16_t>((entry.bits + HOGP_BITS_ROUND_UP) / HOGP_BITS_PER_BYTE);
        if (dataLen != 0) {
            result.push_back({entry.id, dataLen});
        }
    }
    return result;
}

void HidHostBleDevice::ParseReportMap()
{
    std::vector<ReportMapReport> parsed = ParseReportMapEntries(reportMap_);
    handles_.inputReports.clear();
    for (const auto &entry : parsed) {
        handles_.inputReports.push_back({entry.id, entry.dataLen});
        HILOGI("[HOGP] %{public}s report id=0x%{public}02x dataLen=%{public}u",
            anonAddr_.c_str(), entry.id, entry.dataLen);
    }
}

HidHostBleDevice::ReportReferenceInfo HidHostBleDevice::ParseReportReference(const std::vector<uint8_t> &value)
{
    ReportReferenceInfo info {};
    if (value.size() < HOGP_REPORT_REFERENCE_LEN) {
        return info;
    }
    info.id = value[HOGP_REPORT_REFERENCE_ID_IDX];
    info.type = value[HOGP_REPORT_REFERENCE_TYPE_IDX];
    info.valid = true;
    return info;
}

bool HidHostBleDevice::ResolveInputReport(const ReportReferenceInfo &reference,
    const std::vector<ReportMapReport> &inputs, ReportMapReport &bound)
{
    if (!reference.valid || reference.type != HOGP_REPORT_TYPE_INPUT) {
        return false;
    }
    for (const auto &input : inputs) {
        if (input.id == reference.id) {
            bound = input;
            return true;
        }
    }
    return false;
}

void HidHostBleDevice::BindInputReportsFromReferences()
{
    reportRefReadActive_ = false;
    reportRefReadFailed_ = false;
    reportRefReadIndex_ = 0;
    for (auto &report : handles_.notifyReports) {
        report.id = 0;
        report.dataLen = 0;
    }
    const btgatt_client_interface_t *gatt = GattClientClient();
    bool canReadRefs = gatt != nullptr && gatt->read_descriptor != nullptr && !handles_.notifyReports.empty();
    for (const auto &report : handles_.notifyReports) {
        if (report.reportRefHandle == 0) {
            canReadRefs = false;
            break;
        }
    }
    if (!canReadRefs) {
        HILOGW("[HOGP] %{public}s report reference unavailable, bind by declaration order", anonAddr_.c_str());
        BindInputReportsToHandles();
        ReadPnpId();
        return;
    }
    reportRefReadActive_ = true;
    RequestNextReportReferenceRead();
}

void HidHostBleDevice::RequestNextReportReferenceRead()
{
    if (reportRefReadIndex_ >= handles_.notifyReports.size()) {
        FinishReportReferenceReads();
        return;
    }
    const btgatt_client_interface_t *gatt = GattClientClient();
    uint16_t handle = handles_.notifyReports[reportRefReadIndex_].reportRefHandle;
    if (gatt == nullptr || gatt->read_descriptor == nullptr ||
        gatt->read_descriptor(connId_, handle, 0) != BT_STATUS_SUCCESS) {
        HILOGW("[HOGP] %{public}s read report reference 0x%{public}04x request failed",
            anonAddr_.c_str(), handle);
        reportRefReadFailed_ = true;
        FinishReportReferenceReads();
    }
}

void HidHostBleDevice::FinishReportReferenceReads()
{
    reportRefReadActive_ = false;
    if (reportRefReadFailed_) {
        HILOGW("[HOGP] %{public}s report reference read failed, bind by declaration order", anonAddr_.c_str());
        BindInputReportsToHandles();
    } else {
        for (const auto &report : handles_.notifyReports) {
            HILOGI("[HOGP] %{public}s bind notifyHandle=0x%{public}04x id=0x%{public}02x dataLen=%{public}u",
                anonAddr_.c_str(), report.valueHandle, report.id, report.dataLen);
        }
    }
    ReadPnpId();
}

void HidHostBleDevice::OnReadDescriptor(int connId, int status, uint16_t handle,
                                        const std::vector<uint8_t> &value)
{
    if (!reportRefReadActive_ || state_ == BleState::IDLE || connId != static_cast<int>(connId_)) {
        return;
    }
    if (reportRefReadIndex_ >= handles_.notifyReports.size() ||
        handles_.notifyReports[reportRefReadIndex_].reportRefHandle != handle) {
        HILOGW("[HOGP] %{public}s unexpected report reference 0x%{public}04x", anonAddr_.c_str(), handle);
        reportRefReadFailed_ = true;
        FinishReportReferenceReads();
        return;
    }
    NotifyReport &report = handles_.notifyReports[reportRefReadIndex_];
    ReportReferenceInfo reference = ParseReportReference(value);
    ReportMapReport bound {};
    if (status != HOGP_GATT_SUCCESS || !ResolveInputReport(reference, handles_.inputReports, bound)) {
        HILOGW("[HOGP] %{public}s report reference read failed status=%{public}d len=%{public}zu",
            anonAddr_.c_str(), status, value.size());
        reportRefReadFailed_ = true;
        FinishReportReferenceReads();
        return;
    }
    report.id = bound.id;
    report.dataLen = bound.dataLen;
    HILOGI("[HOGP] %{public}s report ref notifyHandle=0x%{public}04x id=0x%{public}02x dataLen=%{public}u",
        anonAddr_.c_str(), report.valueHandle, report.id, report.dataLen);
    reportRefReadIndex_++;
    RequestNextReportReferenceRead();
}

void HidHostBleDevice::BindInputReportsToHandles()
{
    for (auto &report : handles_.notifyReports) {
        report.id = 0;
        report.dataLen = 0;
    }
    if (handles_.notifyReports.size() != handles_.inputReports.size()) {
        HILOGW("[HOGP] %{public}s report binding skipped: inputReports=%{public}zu notifyReports=%{public}zu",
            anonAddr_.c_str(), handles_.inputReports.size(), handles_.notifyReports.size());
        return;
    }
    /* Bind notify handles to input reports in declaration order. */
    for (size_t i = 0; i < handles_.inputReports.size(); ++i) {
        handles_.notifyReports[i].id = handles_.inputReports[i].id;
        handles_.notifyReports[i].dataLen = handles_.inputReports[i].dataLen;
        HILOGI("[HOGP] %{public}s bind[%{public}zu] notifyHandle=0x%{public}04x id=0x%{public}02x dataLen=%{public}u",
            anonAddr_.c_str(), i, handles_.notifyReports[i].valueHandle, handles_.notifyReports[i].id,
            handles_.notifyReports[i].dataLen);
    }
}

bool HidHostBleDevice::HasInputReportIdPrefix(const std::vector<uint8_t> &value) const
{
    for (const auto &report : handles_.inputReports) {
        if (report.dataLen + 1 == value.size() && value[0] == report.id) {
            return true;
        }
    }
    return false;
}

const HidHostBleDevice::ReportMapReport *HidHostBleDevice::FindUniqueInputReportByLength(size_t length) const
{
    const ReportMapReport *target = nullptr;
    for (const auto &report : handles_.inputReports) {
        if (report.dataLen != length) {
            continue;
        }
        if (target != nullptr) {
            return nullptr;
        }
        target = &report;
    }
    return target;
}

HidHostBleDevice::NotifyReport *HidHostBleDevice::FindNotifyReport(uint16_t valueHandle)
{
    for (auto &report : handles_.notifyReports) {
        if (report.valueHandle == valueHandle) {
            return &report;
        }
    }
    return nullptr;
}

void HidHostBleDevice::ApplyDefaultPnp(const char *reason)
{
    pnpInf_.vendorId = HOGP_DEFAULT_VENDOR_ID;
    pnpInf_.productId = HOGP_DEFAULT_PRODUCT_ID;
    pnpInf_.version = HOGP_DEFAULT_PRODUCT_VERSION;
    HILOGI("[HOGP] %{public}s %{public}s, use default vendor=0x%{public}04x product=0x%{public}04x "
        "version=0x%{public}04x", anonAddr_.c_str(), reason, pnpInf_.vendorId, pnpInf_.productId,
        pnpInf_.version);
}

void HidHostBleDevice::ReadPnpId()
{
    if (handles_.pnpId == 0) {
        ApplyDefaultPnp("no pnp id characteristic");
        WriteProtocolMode();
        return;
    }
    const btgatt_client_interface_t *gatt = GattClientClient();
    if (gatt == nullptr || gatt->read_characteristic == nullptr ||
        gatt->read_characteristic(connId_, handles_.pnpId, 0) != BT_STATUS_SUCCESS) {
        HILOGW("[HOGP] %{public}s read pnp id request failed", anonAddr_.c_str());
        ApplyDefaultPnp("pnp id request failed");
        WriteProtocolMode();
    }
}

void HidHostBleDevice::ParsePnpId(int status, const std::vector<uint8_t> &value)
{
    if (status != HOGP_GATT_SUCCESS || value.size() < HOGP_PNP_ID_LEN) {
        HILOGW("[HOGP] %{public}s read pnp id failed status=%{public}d len=%{public}zu",
            anonAddr_.c_str(), status, value.size());
        ApplyDefaultPnp("invalid pnp id value");
        return;
    }
    pnpInf_.vendorId = static_cast<uint16_t>(value[HOGP_PNP_VENDOR_ID_LO_IDX] |
        (static_cast<uint16_t>(value[HOGP_PNP_VENDOR_ID_HI_IDX]) << HOGP_UINT16_HIGH_BYTE_SHIFT));
    pnpInf_.productId = static_cast<uint16_t>(value[HOGP_PNP_PRODUCT_ID_LO_IDX] |
        (static_cast<uint16_t>(value[HOGP_PNP_PRODUCT_ID_HI_IDX]) << HOGP_UINT16_HIGH_BYTE_SHIFT));
    pnpInf_.version = static_cast<uint16_t>(value[HOGP_PNP_VERSION_LO_IDX] |
        (static_cast<uint16_t>(value[HOGP_PNP_VERSION_HI_IDX]) << HOGP_UINT16_HIGH_BYTE_SHIFT));
    HILOGI("[HOGP] %{public}s pnp id source=%{public}u vendor=0x%{public}04x product=0x%{public}04x "
        "version=0x%{public}04x", anonAddr_.c_str(), value[HOGP_PNP_SOURCE_IDX], pnpInf_.vendorId,
        pnpInf_.productId, pnpInf_.version);
}

void HidHostBleDevice::WriteProtocolMode()
{
    state_ = BleState::CONFIGURING;
    const btgatt_client_interface_t *gatt = GattClientClient();
    if (handles_.protocolMode == 0 || gatt == nullptr || gatt->write_characteristic == nullptr) {
        EnableInputReportNotification();
        return;
    }
    std::vector<uint8_t> value {HOGP_PROTOCOL_MODE_REPORT};
    bt_status_t status = gatt->write_characteristic(
        connId_, handles_.protocolMode, HOGP_GATT_WRITE, 0, value);
    if (status != BT_STATUS_SUCCESS) {
        HILOGW("[HOGP] %{public}s write protocol mode failed st=%{public}d", anonAddr_.c_str(), status);
        EnableInputReportNotification();
    }
}

void HidHostBleDevice::OnWriteCharacteristic(int connId, int status, uint16_t handle)
{
    if (state_ == BleState::IDLE || connId != static_cast<int>(connId_) || handle != handles_.protocolMode) {
        return;
    }
    if (status != HOGP_GATT_SUCCESS) {
        HILOGW("[HOGP] %{public}s protocol mode rejected status=%{public}d", anonAddr_.c_str(), status);
    }
    EnableInputReportNotification();
}

bool HidHostBleDevice::IsNotifyReportHandle(uint16_t valueHandle) const
{
    for (const auto &report : handles_.notifyReports) {
        if (report.valueHandle == valueHandle) {
            return true;
        }
    }
    return false;
}

bool HidHostBleDevice::IsNotifyReportCccd(uint16_t cccdHandle) const
{
    for (const auto &report : handles_.notifyReports) {
        if (report.cccdHandle == cccdHandle) {
            return true;
        }
    }
    return false;
}

void HidHostBleDevice::EnableInputReportNotification()
{
    const btgatt_client_interface_t *gatt = GattClientClient();
    if (gatt == nullptr) {
        FailAndDisconnect("gatt client interface unavailable");
        return;
    }
    pendingCccdWrites_ = 0;
    failedCccdWrites_ = 0;
    size_t notifyReports = 0;
    for (const auto &report : handles_.notifyReports) {
        if (report.cccdHandle == 0) {
            continue;
        }
        notifyReports++;
        if (gatt->register_for_notification != nullptr) {
            bt_status_t regStatus = gatt->register_for_notification(
                clientIf_, BtAddrToRaw(addr_), report.valueHandle);
            if (regStatus != BT_STATUS_SUCCESS) {
                HILOGW("[HOGP] %{public}s register notification 0x%{public}04x failed st=%{public}d",
                    anonAddr_.c_str(), report.valueHandle, regStatus);
                failedCccdWrites_++;
                continue;
            }
        }
        std::vector<uint8_t> cccd {HOGP_CCCD_NOTIFY, HOGP_CCCD_DISABLED};
        bt_status_t status = BT_STATUS_FAIL;
        if (gatt->write_descriptor != nullptr) {
            status = gatt->write_descriptor(connId_, report.cccdHandle, 0, cccd);
        }
        if (status == BT_STATUS_SUCCESS) {
            pendingCccdWrites_++;
        } else {
            HILOGW("[HOGP] %{public}s write CCCD 0x%{public}04x failed st=%{public}d",
                anonAddr_.c_str(), report.cccdHandle, status);
            failedCccdWrites_++;
        }
    }
    HILOGI("[HOGP] %{public}s enable CCCD pending=%{public}zu failed=%{public}zu reports=%{public}zu",
        anonAddr_.c_str(), pendingCccdWrites_, failedCccdWrites_, handles_.notifyReports.size());
    if (notifyReports == 0) {
        FailAndDisconnect("no notify input report CCCD");
        return;
    }
    if (pendingCccdWrites_ == 0) {
        FailAndDisconnect("input report CCCD enable failed");
    }
}

void HidHostBleDevice::OnWriteDescriptor(int connId, int status, uint16_t handle)
{
    if (state_ == BleState::IDLE || connId != static_cast<int>(connId_) || !IsNotifyReportCccd(handle)) {
        return;
    }
    HILOGI("[HOGP] %{public}s CCCD 0x%{public}04x write status=%{public}d", anonAddr_.c_str(), handle, status);
    if (status != HOGP_GATT_SUCCESS) {
        HILOGE("[HOGP] %{public}s CCCD 0x%{public}04x write failed status=%{public}d",
            anonAddr_.c_str(), handle, status);
        failedCccdWrites_++;
    }
    if (pendingCccdWrites_ > 0) {
        pendingCccdWrites_--;
    }
    if (failedCccdWrites_ > 0 && pendingCccdWrites_ == 0) {
        FailAndDisconnect("input report CCCD write failed");
        return;
    }
    if (pendingCccdWrites_ == 0 && !uhidReadyNotified_) {
        uhidReadyNotified_ = true;
        OpenUhidAndNotify();
    }
}

void HidHostBleDevice::OpenUhidAndNotify()
{
    if (reportMap_.empty()) {
        FailAndDisconnect("empty report map");
        return;
    }
    hidInf_ = HidInformation();
    hidInf_.hparsVer = hidVersion_;
    hidInf_.ctryCode = hidCountry_;
    hidInf_.descInfo = reportMap_;
    hidInf_.serviceName = HOGP_DEFAULT_DEVICE_NAME;

    if (uhid_ == nullptr) {
        uhid_ = std::make_unique<HidHostUhid>(addrStr_);
    }
    if (uhid_->Open() != HID_HOST_SUCCESS) {
        FailAndDisconnect("uhid open failed");
        return;
    }
    if (uhid_->SendHidInfo(HOGP_DEFAULT_DEVICE_NAME, pnpInf_, hidInf_) != HID_HOST_SUCCESS) {
        FailAndDisconnect("uhid create failed");
        return;
    }
    state_ = BleState::READY;
    HILOGI("[HOGP] %{public}s ready, uhid created descLen=%{public}zu",
        anonAddr_.c_str(), hidInf_.descInfo.size());
    NotifyState(HidHostConnState::CONNECTED);
}

void HidHostBleDevice::OnNotify(int connId, uint16_t handle, const std::vector<uint8_t> &value)
{
    if (connId != static_cast<int>(connId_) || state_ != BleState::READY) {
        return;
    }
    NotifyReport *notify = FindNotifyReport(handle);
    if (value.empty() || uhid_ == nullptr || notify == nullptr) {
        return;
    }
    bool prepend = false;
    uint8_t prependId = 0;
    if (notify->dataLen != 0) {
        /* Bound handle: judge by the report declared for this characteristic only. */
        if (value.size() == static_cast<size_t>(notify->dataLen)) {
            prepend = true;
            prependId = notify->id;
        }
    } else if (!HasInputReportIdPrefix(value)) {
        const ReportMapReport *target = FindUniqueInputReportByLength(value.size());
        if (target != nullptr) {
            prepend = true;
            prependId = target->id;
        }
    }
    std::vector<uint8_t> data;
    if (prepend) {
        data.reserve(value.size() + 1);
        data.push_back(prependId);
        data.insert(data.end(), value.begin(), value.end());
    } else {
        data = value;
    }
    HILOGI("[HOGP] %{public}s notify handle=0x%{public}04x len=%{public}zu id=0x%{public}02x "
        "prepend=%{public}d out=%{public}zu",
        anonAddr_.c_str(), handle, value.size(), prepend ? prependId : 0,
        prepend ? 1 : 0, data.size());
    (void)uhid_->SendData(data.data(), static_cast<uint16_t>(data.size()));
}

void HidHostBleDevice::OnRegisterForNotification(int connId, int registered, int status)
{
    HILOGI("[HOGP] %{public}s notification registered=%{public}d status=%{public}d connId=%{public}d",
        anonAddr_.c_str(), registered, status, connId);
    if (state_ == BleState::IDLE || connId != static_cast<int>(connId_)) {
        return;
    }
    if (status != HOGP_GATT_SUCCESS) {
        HILOGE("[HOGP] %{public}s register notification failed status=%{public}d connId=%{public}d",
            anonAddr_.c_str(), status, connId);
        FailAndDisconnect("register notification failed");
    }
}

void HidHostBleDevice::NotifyState(HidHostConnState state)
{
    HidHostProfile::GetInstance().NotifyConnState(addr_, state);
}

void HidHostBleDevice::ScheduleSessionCleanup()
{
    const std::string addrStr = addrStr_;
    HidHostProfile::GetInstance().PostTask([addrStr]() {
        HidHostProfile::GetInstance().RemoveBleDeviceIfIdle(addrStr);
    });
}

void HidHostBleDevice::FailAndDisconnect(const char *reason)
{
    HILOGE("[HOGP] %{public}s fail: %{public}s", anonAddr_.c_str(), reason);
    const uint16_t connId = connId_;
    const int clientIf = clientIf_;
    CleanupLocal();
    NotifyState(HidHostConnState::DISCONNECTED);
    const btgatt_client_interface_t *gatt = GattClientClient();
    if (connId != 0 && clientIf != 0 && gatt != nullptr && gatt->disconnect != nullptr) {
        (void)gatt->disconnect(clientIf, BtAddrToRaw(addr_), connId);
        RemoveHidConn(connId);
    }
    ReleaseClient();
    ScheduleSessionCleanup();
}

void HidHostBleDevice::FinalizeDisconnect()
{
    CleanupLocal();
    NotifyState(HidHostConnState::DISCONNECTED);
    ReleaseClient();
    ScheduleSessionCleanup();
}

void HidHostBleDevice::CleanupLocal()
{
    if (uhid_ != nullptr) {
        (void)uhid_->Close();
        (void)uhid_->Destroy();
        uhid_.reset();
    }
    handles_ = {};
    reportMap_.clear();
    pendingCccdWrites_ = 0;
    failedCccdWrites_ = 0;
    reportRefReadActive_ = false;
    reportRefReadFailed_ = false;
    reportRefReadIndex_ = 0;
    hidInf_ = HidInformation();
    hidVersion_ = 0;
    hidCountry_ = 0;
    uhidReadyNotified_ = false;
    disconnectPending_ = false;
    pairFallbackPending_ = false;
    connId_ = 0;
    state_ = BleState::IDLE;
}

void HidHostBleDevice::ReleaseClient()
{
    if (clientIf_ == 0) {
        return;
    }
    const btgatt_client_interface_t *gatt = GattClientClient();
    if (gatt != nullptr && gatt->unregister_client != nullptr) {
        (void)gatt->unregister_client(clientIf_);
    }
    RemoveHidClientIf(clientIf_);
    clientIf_ = 0;
    connId_ = 0;
}

int HidHostBleRegisterPairCallback()
{
    GapLePairCallback callback = {};
    callback.lePairComplete = OnHidHostLePairComplete;
    return GAPIF_RegisterLePairCallback(&callback, &g_hidHostLePairContext);
}

void HidHostBleDeregisterPairCallback()
{
    (void)GAPIF_DeregisterLePairCallbackByContext(&g_hidHostLePairContext);
}

}  // namespace bluetooth
}  // namespace OHOS
