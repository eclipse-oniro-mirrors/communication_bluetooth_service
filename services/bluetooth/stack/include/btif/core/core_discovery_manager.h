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

#ifndef BTIF_CORE_CORE_DISCOVERY_MANAGER_H
#define BTIF_CORE_CORE_DISCOVERY_MANAGER_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>

#include "btif/core/core_br_scanner.h"
#include "hardware/bluetooth.h"

class CoreDiscoveryManager final {
public:
    struct State;

    CoreDiscoveryManager();
    ~CoreDiscoveryManager();
    static CoreDiscoveryManager &GetInstance();
    State &GetState();

    static int Start();
    static int Cancel();
    static bool RegisterCallback();
    static void UnregisterCallback();
    static void Stop();
    static void SetPairingMode(bool enabled);
    static bool IsPairingMode();
    static void RequestRemoteName(const RawAddress &address);

private:
    int StartInternal();
    int CancelInternal();
    bool RegisterCallbackInternal();
    void UnregisterCallbackInternal();
    void StopInternal();
    void SetPairingModeInternal(bool enabled);
    void EnablePairingMode();
    void DisablePairingMode();
    bool IsPairingModeInternal();
    static void OnPairingTimeout(void *parameter);
    void HandlePairingTimeout();
    bool DeferPairingReplay();

    struct DeviceFoundEvent {
        RawAddress address;
        bt_bdname_t name = {};
        size_t nameLength = 0;
        uint32_t classOfDevice = 0;
        int8_t rssi = 0;
        bool hasClassOfDevice = false;
        bool hasRssi = false;
        bt_device_type_t deviceType = BT_DEVICE_DEVTYPE_BREDR;
    };

    void HandleInquiryResult(
        const BtAddr &address,
        uint32_t classOfDevice,
        int8_t rssi,
        bool hasRssi,
        const uint8_t *name,
        size_t nameLength);
    void HandleRemoteName(uint8_t status, const BtAddr *address, const uint8_t *name);
    void HandleInquiryComplete(bool cancelled);

    void RequestRemoteNameNow(const BtAddr *address);
    void QueueRemoteNameFound(const RawAddress &address, const uint8_t *name, size_t nameLength);
    bool ReportRemoteName(const RawAddress &address, const uint8_t *name, size_t nameLength);

    void QueueDeviceFound(const DeviceFoundEvent &event);
    static void DispatchDeviceFound(std::shared_ptr<DeviceFoundEvent> event);

    void NotifyDiscoveryStarted();
    void NotifyDiscoveryStopped();

    static bool PostDelegateTask(std::function<void()> task);
    static void LogName(const char *source, const uint8_t *name, size_t length);

private:
    CoreDiscoveryManager(const CoreDiscoveryManager &) = delete;
    CoreDiscoveryManager &operator=(const CoreDiscoveryManager &) = delete;
    std::unique_ptr<State> state_;
    CoreBrScanner scanner_;
};

#endif // BTIF_CORE_CORE_DISCOVERY_MANAGER_H
