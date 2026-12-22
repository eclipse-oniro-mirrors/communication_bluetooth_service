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

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

#include "btif/core/core_ble_scanner.h"
#include "btif/profiles/ble/ble.h"
#include "btif/profiles/profile_interfaces.h"
#include "btif/profiles/gatt/gatt_common.h"
#include "btif/profiles/gatt/gatt_internal.h"

#include "log.h"
#include "securec.h"

btgatt_client_callbacks_t g_clientCallbacksStorage = {};
btgatt_server_callbacks_t g_serverCallbacksStorage = {};
btgatt_client_callbacks_t g_emptyClientCallbacks = {};
btgatt_server_callbacks_t g_emptyServerCallbacks = {};

namespace {

const btgatt_callbacks_t *&GattCallbacks()
{
    static const btgatt_callbacks_t *callbacks = nullptr;
    return callbacks;
}

// Protects the GattCallbacks pointer during profile init/cleanup and scanner
// callback lookup. The pointed-to callback table is owned by the service.
std::mutex &GattCallbacksMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::atomic<int> &GattScannerCallbacksInFlight()
{
    static std::atomic<int> count{0};
    return count;
}

std::mutex &GattScannerWaitMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::condition_variable &GattScannerWait()
{
    static std::condition_variable condition;
    return condition;
}

thread_local int g_gattScannerCallbackDepth = 0;

constexpr uint32_t K_SCANNER_CLEANUP_WAIT_MS = 2000;

const btgatt_client_callbacks_t *&ClientCallbacksOverride()
{
    static const btgatt_client_callbacks_t *callbacks = nullptr;
    return callbacks;
}

const btgatt_server_callbacks_t *&ServerCallbacksOverride()
{
    static const btgatt_server_callbacks_t *callbacks = nullptr;
    return callbacks;
}

bt_status_t BtifGattInit(const btgatt_callbacks_t *callbacks)
{
    /* Snapshot consumers copy the table under this mutex, so the wait-free
     * publish here cannot tear a reader's copy. */
    {
        std::lock_guard<std::mutex> lock(GattCallbacksMutex());
        GattCallbacks() = callbacks;
        if (callbacks != nullptr) {
            /* Publish one immutable snapshot per callback role. Consumers no
             * longer observe a half-initialized client/server pair. */
            if (callbacks->client != nullptr &&
                memcpy_s(&g_clientCallbacksStorage, sizeof(g_clientCallbacksStorage),
                    callbacks->client, sizeof(g_clientCallbacksStorage)) == EOK) {
                g_clientCallbacks.Set(&g_clientCallbacksStorage, true);
            } else {
                g_clientCallbacks.Set(&g_emptyClientCallbacks, false);
            }
            if (callbacks->server != nullptr &&
                memcpy_s(&g_serverCallbacksStorage, sizeof(g_serverCallbacksStorage),
                    callbacks->server, sizeof(g_serverCallbacksStorage)) == EOK) {
                g_serverCallbacks.Set(&g_serverCallbacksStorage, true);
            } else {
                g_serverCallbacks.Set(&g_emptyServerCallbacks, false);
            }
        } else {
            g_clientCallbacks.Set(&g_emptyClientCallbacks, false);
            g_serverCallbacks.Set(&g_emptyServerCallbacks, false);
        }
    }
    /* Enable after publishing: GAP registration blocks on the Stack thread
     * (GapRunTaskBlockProcess slow path), whose dispatchers take the callbacks
     * mutex for snapshots — holding it across the wait deadlocks. */
    BtifGattServerEnable();
    /* Register ATT/GAP/BTM callbacks for the GATT client profile so the
     * framework GattClientRegister/Connect/Read/Write/Notify flows can route
     * ATT responses back through the client interface. */
    BtifGattClientEnable();
    return BT_STATUS_SUCCESS;
}

void BtifGattCleanup()
{
    {
        std::lock_guard<std::mutex> lock(GattCallbacksMutex());
        GattCallbacks() = nullptr;
        ClientCallbacksOverride() = nullptr;
        ServerCallbacksOverride() = nullptr;
        g_clientCallbacks.Set(&g_emptyClientCallbacks, false);
        g_serverCallbacks.Set(&g_emptyServerCallbacks, false);
    }
    // A cleanup invoked from inside a scanner callback cannot wait for itself.
    if (g_gattScannerCallbackDepth > 0) {
        return;
    }
    // Wait for scanner callbacks already using the previous table. New
    // Acquire calls observe the null pointer and cannot enter.
    std::unique_lock<std::mutex> waitLock(GattScannerWaitMutex());
    if (!GattScannerWait().wait_for(waitLock, std::chrono::milliseconds(K_SCANNER_CLEANUP_WAIT_MS), []() {
            return GattScannerCallbacksInFlight().load() == 0;
        })) {
        HILOGW("gatt scanner callback cleanup timeout, abandon cleanup");
    }
}

} // namespace

const btgatt_scanner_callbacks_t *BtifAcquireGattScannerCallbacks()
{
    std::lock_guard<std::mutex> lock(GattCallbacksMutex());
    if (GattCallbacks() == nullptr || GattCallbacks()->scanner == nullptr) {
        return nullptr;
    }
    GattScannerCallbacksInFlight().fetch_add(1);
    ++g_gattScannerCallbackDepth;
    return GattCallbacks()->scanner;
}

/* Immutable callback snapshots. Empty snapshots keep operator-> valid even
 * after Cleanup for call sites that already passed an active check. */
GattClientCallbacksRef g_clientCallbacks;
GattServerCallbacksRef g_serverCallbacks;

void BtifGattOverrideClientCallbacks(const btgatt_client_callbacks_t *callbacks)
{
    std::lock_guard<std::mutex> lock(GattCallbacksMutex());
    ClientCallbacksOverride() = callbacks;
}

void BtifGattOverrideServerCallbacks(const btgatt_server_callbacks_t *callbacks)
{
    std::lock_guard<std::mutex> lock(GattCallbacksMutex());
    ServerCallbacksOverride() = callbacks;
}

btgatt_client_callbacks_t BtifGetGattClientCallbacksSnapshot()
{
    /* Copy the published table under the callbacks mutex: this copy and the
     * re-init memcpy_s into the same storage are serialized by that mutex, so
     * a dispatcher can never observe a half-copied table, and the local copy
     * stays coherent for the whole framework call regardless of concurrent
     * cleanup. Returns a zeroed table when callbacks are not registered. */
    std::lock_guard<std::mutex> lock(GattCallbacksMutex());
    if (ClientCallbacksOverride() != nullptr) {
        return *ClientCallbacksOverride();
    }
    if (!static_cast<bool>(g_clientCallbacks)) {
        return {};
    }
    return g_clientCallbacksStorage;
}

btgatt_server_callbacks_t BtifGetGattServerCallbacksSnapshot()
{
    std::lock_guard<std::mutex> lock(GattCallbacksMutex());
    if (ServerCallbacksOverride() != nullptr) {
        return *ServerCallbacksOverride();
    }
    if (!static_cast<bool>(g_serverCallbacks)) {
        return {};
    }
    return g_serverCallbacksStorage;
}

/* Underlying framework tables, ignoring any override table. */
btgatt_client_callbacks_t BtifGetGattClientCallbacksRawSnapshot()
{
    std::lock_guard<std::mutex> lock(GattCallbacksMutex());
    if (!static_cast<bool>(g_clientCallbacks)) {
        return {};
    }
    return g_clientCallbacksStorage;
}

btgatt_server_callbacks_t BtifGetGattServerCallbacksRawSnapshot()
{
    std::lock_guard<std::mutex> lock(GattCallbacksMutex());
    if (!static_cast<bool>(g_serverCallbacks)) {
        return {};
    }
    return g_serverCallbacksStorage;
}

const char *GattAddrTypeSourceToStr(GattAddrTypeSource source)
{
    switch (source) {
        case GattAddrTypeSource::STORAGE:
            return "storage";
        case GattAddrTypeSource::FALLBACK:
            return "fallback";
        default:
            return "unknown";
    }
}

bool GattMakeBtAddr(const RawAddress &bdAddr, BtAddr &addr, GattAddrTypeSource *typeSource)
{
    addr = {};
    if (memcpy_s(addr.addr, RawAddress::kLength, bdAddr.address, RawAddress::kLength) != EOK) {
        return false;
    }

    GattAddrTypeSource source = GattAddrTypeSource::FALLBACK;
    uint8_t cachedAddrType = BT_PUBLIC_DEVICE_ADDRESS;
    if (btif_storage_get_remote_addr_type(&bdAddr, &cachedAddrType) == BT_STATUS_SUCCESS) {
        addr.type = cachedAddrType;
        source = GattAddrTypeSource::STORAGE;
    } else {
        addr.type = (bdAddr.address[RawAddress::kLength - 1] & LE_RANDOM_ADDR_MASK)
                        ? BT_RANDOM_DEVICE_ADDRESS
                        : BT_PUBLIC_DEVICE_ADDRESS;
        source = GattAddrTypeSource::FALLBACK;
    }

    if (addr.type == BT_PUBLIC_IDENTITY_ADDRESS || addr.type == BT_RANDOM_IDENTITY_ADDRESS) {
        HILOGW("GattMakeBtAddr: identity addr type=%{public}u for %{public}s (pass-through)",
            addr.type, bdAddr.ToString().c_str());
    }

    if (typeSource != nullptr) {
        *typeSource = source;
    }
    return true;
}

void BtifReleaseGattScannerCallbacks()
{
    if (g_gattScannerCallbackDepth > 0) {
        --g_gattScannerCallbackDepth;
    }
    if (GattScannerCallbacksInFlight().fetch_sub(1) == 1) {
        GattScannerWait().notify_all();
    }
}

const btgatt_scanner_callbacks_t *BtifGetGattScannerCallbacks()
{
    // Return a thread-local snapshot of the callback table. The service owns the
    // original table and may clear it during cleanup; callers must not retain a
    // pointer into that table after the lock is released.
    thread_local btgatt_scanner_callbacks_t snapshot = {};
    std::lock_guard<std::mutex> lock(GattCallbacksMutex());
    if (GattCallbacks() == nullptr || GattCallbacks()->scanner == nullptr) {
        return nullptr;
    }
    snapshot = *GattCallbacks()->scanner;
    return &snapshot;
}

const void *ProfileInterfaces::GetGatt()
{
    static const btgatt_interface_t table = {
        sizeof(btgatt_interface_t),
        BtifGattInit,
        BtifGattCleanup,
        BtifGetGattClientInterface(),
        BtifGetGattServerInterface(),
        BtifGetBleScannerInstance(),
        BtifGetBleAdvertiserInstance(),
    };
    return &table;
}
