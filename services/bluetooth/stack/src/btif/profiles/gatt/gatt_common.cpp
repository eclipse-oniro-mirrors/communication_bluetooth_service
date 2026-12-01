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
#include "log.h"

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

bt_status_t BtifGattInit(const btgatt_callbacks_t *callbacks)
{
    std::lock_guard<std::mutex> lock(GattCallbacksMutex());
    GattCallbacks() = callbacks;
    return BT_STATUS_SUCCESS;
}

void BtifGattCleanup()
{
    {
        std::lock_guard<std::mutex> lock(GattCallbacksMutex());
        GattCallbacks() = nullptr;
    }
    // A cleanup invoked from inside a scanner callback cannot wait for itself.
    // The callback already owns a lease and its table pointer remains valid.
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
