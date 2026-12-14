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

#include "btif/core/core_discovery_manager.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>

#include "btif/common/btif_constants.h"
#include "btif/common/btif_task_scheduler.h"
#include "btif/core/core_callbacks.h"
#include "btif/core/core_ble_discovery.h"
#include "btif/core/core_device_store.h"
#include "btif/core/core_pairing_manager.h"
#include "btif/core/core_util.h"
#include "alarm.h"
#include "gap_comm.h"
#include "gap_if.h"
#include "log.h"
#include "securec.h"

using bluetooth::btif::CoreDiscoveryStateMachine;

namespace {
constexpr uint8_t K_PAIRING_DEFER_MAX = 4;

struct AlarmDeleter {
    void operator()(Alarm *alarm) const
    {
        if (alarm != nullptr) {
            AlarmCancel(alarm);
            AlarmDelete(alarm);
        }
    }
};
using AlarmPtr = std::shared_ptr<Alarm>;

AlarmPtr MakeAlarm(const char *name)
{
    return AlarmPtr(AlarmCreate(name, false), AlarmDeleter());
}
} // namespace

struct CoreDiscoveryManager::State {
    std::set<std::string> nameRequested;
    std::mutex nameRequestMutex;
    // Protects pairingAlarm, pairingGeneration, pairingMode transitions and
    // pendingDiscoveryStart updates. Alarm module calls stay outside this lock.
    std::mutex pairingMutex;
    std::atomic<bool> pairingMode{false};
    std::atomic<bool> pendingDiscoveryStart{false};
    uint64_t pairingGeneration = 0;
    uint8_t pairingDeferCount = 0;
    AlarmPtr pairingAlarm;
};

CoreDiscoveryManager::CoreDiscoveryManager() : state_(std::make_unique<State>())
{
    scanner_.SetInquiryResultCallback(
        [this](const BtAddr &address,
            uint32_t classOfDevice,
            int8_t rssi,
            bool hasRssi,
            const uint8_t *name,
            size_t nameLength) {
            HandleInquiryResult(address, classOfDevice, rssi, hasRssi, name, nameLength);
        });
    scanner_.SetRemoteNameCallback(
        [this](uint8_t status, const BtAddr *address, const uint8_t *name) {
            HandleRemoteName(status, address, name);
        });
    scanner_.SetInquiryCompleteCallback(
        [this](bool cancelled) {
            HandleInquiryComplete(cancelled);
        });
}

CoreDiscoveryManager::~CoreDiscoveryManager() = default;

CoreDiscoveryManager &CoreDiscoveryManager::GetInstance()
{
    static CoreDiscoveryManager instance;
    return instance;
}

CoreDiscoveryManager::State &CoreDiscoveryManager::GetState()
{
    return *state_;
}

int CoreDiscoveryManager::StartInternal()
{
    if (state_->pairingMode.load()) {
        state_->pendingDiscoveryStart.store(true);
        HILOGI("discovery start deferred while pairing");
        return BT_STATUS_SUCCESS;
    }

    CoreBrScanner::StartResult start = scanner_.Start();
    if (!start.changed) {
        if (start.queued) {
            HILOGI("discovery start queued, state CANCELLING");
        } else {
            HILOGI("discovery start ignored, already ACTIVE");
        }
        return BT_STATUS_SUCCESS;
    }

    NotifyDiscoveryStarted();
    if (!scanner_.PostStartInquiry()) {
        // Roll back the logical start so the service does not remain in
        // DISCOVERY_STARTED while no inquiry task can run.
        (void)scanner_.Stop();
        NotifyDiscoveryStopped();
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

int CoreDiscoveryManager::CancelInternal()
{
    state_->pendingDiscoveryStart.store(false);
    auto state = scanner_.GetState();
    if (state == CoreDiscoveryStateMachine::State::IDLE) {
        HILOGI("discovery cancel ignored, already IDLE");
        return BT_STATUS_SUCCESS;
    }
    if (state == CoreDiscoveryStateMachine::State::CANCELLING || !scanner_.Cancel()) {
        HILOGI("discovery cancel ignored, already CANCELLING");
        return BT_STATUS_SUCCESS;
    }

    // Report STOPPED before the asynchronous GAP cleanup, matching the
    // service's synchronous cancel contract.
    NotifyDiscoveryStopped();
    scanner_.PostCancelInquiry();
    return BT_STATUS_SUCCESS;
}

bool CoreDiscoveryManager::RegisterCallbackInternal()
{
    return scanner_.RegisterDiscoveryCallback();
}

void CoreDiscoveryManager::UnregisterCallbackInternal()
{
    scanner_.UnregisterDiscoveryCallback();
    std::lock_guard<std::mutex> lock(state_->nameRequestMutex);
    state_->nameRequested.clear();
}

void CoreDiscoveryManager::StopInternal()
{
    state_->pendingDiscoveryStart.store(false);
    auto previous = scanner_.GetState();
    bool wasActive = scanner_.Stop();
    {
        std::lock_guard<std::mutex> lock(state_->nameRequestMutex);
        state_->nameRequested.clear();
    }
    // CancelInternal already reported STOPPED when it moved ACTIVE -> CANCELLING.
    // Only ACTIVE needs the stop notification here, otherwise cleanup after cancel
    // would report STOPPED a second time.
    if (wasActive && previous == CoreDiscoveryStateMachine::State::ACTIVE) {
        NotifyDiscoveryStopped();
    }
}

void CoreDiscoveryManager::SetPairingModeInternal(bool enabled)
{
    if (enabled) {
        EnablePairingMode();
        return;
    }
    DisablePairingMode();
}

void CoreDiscoveryManager::EnablePairingMode()
{
    AlarmPtr newAlarm = MakeAlarm("btPairing");
    if (newAlarm == nullptr) {
        HILOGE("pairing discovery timeout alarm create failed");
        return;
    }

    AlarmPtr oldAlarm;
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(state_->pairingMutex);
        bool previous = state_->pairingMode.exchange(true);
        if (!previous) {
            HILOGI("pairing discovery lock on");
        }
        generation = ++state_->pairingGeneration;
        oldAlarm = std::move(state_->pairingAlarm);
    }

    // Alarm module is external to this class. Keep all Alarm calls outside
    // pairingMutex to avoid lock inversion with the alarm thread.
    if (oldAlarm != nullptr) {
        AlarmCancel(oldAlarm.get());
    }
    AlarmCancel(newAlarm.get());
    if (AlarmSet(newAlarm.get(), bluetooth::btif::kPairingDiscoveryTimeoutMs,
        OnPairingTimeout, nullptr) != 0) {
        HILOGE("pairing discovery timeout alarm set failed");
        std::lock_guard<std::mutex> lock(state_->pairingMutex);
        if (generation == state_->pairingGeneration) {
            state_->pairingMode.store(false);
            ++state_->pairingGeneration;
        }
        return;
    }

    {
        std::lock_guard<std::mutex> lock(state_->pairingMutex);
        if (state_->pairingMode.load() && generation == state_->pairingGeneration) {
            state_->pairingAlarm = std::move(newAlarm);
        }
    }
}

void CoreDiscoveryManager::DisablePairingMode()
{
    AlarmPtr oldAlarm;
    bool replay = false;
    {
        std::lock_guard<std::mutex> lock(state_->pairingMutex);
        if (state_->pairingMode.exchange(false)) {
            HILOGI("pairing discovery lock off");
        }
        state_->pairingDeferCount = 0;
        ++state_->pairingGeneration;
        oldAlarm = std::move(state_->pairingAlarm);
        // Replay even after a timeout has already cleared pairingMode: the
        // pending request must not be lost when the pairing state is released.
        replay = state_->pendingDiscoveryStart.exchange(false);
    }

    if (oldAlarm != nullptr) {
        AlarmCancel(oldAlarm.get());
    }
    if (replay) {
        HILOGI("replay deferred discovery after pairing");
        if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CONTROL,
            []() { CoreDiscoveryManager::Start(); })) {
            HILOGW("drop deferred discovery: control lane unavailable");
        }
    }
}

void CoreDiscoveryManager::OnPairingTimeout(void *parameter)
{
    (void)parameter;
    CoreDiscoveryManager::GetInstance().HandlePairingTimeout();
}

void CoreDiscoveryManager::HandlePairingTimeout()
{
    bool replay = false;
    {
        std::lock_guard<std::mutex> lock(state_->pairingMutex);
        if (!state_->pairingMode.exchange(false)) {
            return;
        }
        ++state_->pairingGeneration;
        // Keep the alarm object: it may be re-armed from its own callback.
        replay = state_->pendingDiscoveryStart.exchange(false);
    }

    HILOGW("pairing discovery lock timed out");
    if (replay) {
        if (CorePairingManager::IsPairingInProgress()) {
            // The discovery lock expired, but authentication is still running.
            // Keep the request pending and retry with the same watchdog; the
            // deferral is bounded so a stalled BR pairing cannot block discovery
            // forever.
            if (DeferPairingReplay()) {
                HILOGW("pairing still active, defer discovery replay");
                return;
            }
            HILOGW("pairing still active but defer limit reached, replay discovery anyway");
        }
        state_->pairingDeferCount = 0;
        if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CONTROL,
            []() { CoreDiscoveryManager::Start(); })) {
            HILOGW("drop timed-out discovery replay: control lane unavailable");
        }
    }
}

bool CoreDiscoveryManager::DeferPairingReplay()
{
    AlarmPtr alarm;
    {
        std::lock_guard<std::mutex> lock(state_->pairingMutex);
        alarm = state_->pairingAlarm;
        if (alarm == nullptr || state_->pairingDeferCount >= K_PAIRING_DEFER_MAX) {
            return false;
        }
        state_->pairingDeferCount++;
        state_->pairingMode.store(true);
        ++state_->pairingGeneration;
        state_->pendingDiscoveryStart.store(true);
    }
    if (AlarmSet(alarm.get(), bluetooth::btif::kPairingDiscoveryTimeoutMs, OnPairingTimeout, nullptr) != 0) {
        std::lock_guard<std::mutex> lock(state_->pairingMutex);
        state_->pairingMode.store(false);
        return false;
    }
    return true;
}

bool CoreDiscoveryManager::IsPairingModeInternal()
{
    return state_->pairingMode.load();
}

int CoreDiscoveryManager::Start()
{
    return GetInstance().StartInternal();
}

int CoreDiscoveryManager::Cancel()
{
    return GetInstance().CancelInternal();
}

bool CoreDiscoveryManager::RegisterCallback()
{
    return GetInstance().RegisterCallbackInternal();
}

void CoreDiscoveryManager::UnregisterCallback()
{
    GetInstance().UnregisterCallbackInternal();
}

void CoreDiscoveryManager::Stop()
{
    GetInstance().StopInternal();
}

void CoreDiscoveryManager::SetPairingMode(bool enabled)
{
    GetInstance().SetPairingModeInternal(enabled);
}

bool CoreDiscoveryManager::IsPairingMode()
{
    return GetInstance().IsPairingModeInternal();
}

void CoreDiscoveryManager::RequestRemoteName(const RawAddress &address)
{
    BtAddr btAddress = CoreUtil::ToBtAddr(address);
    if (!bluetooth::btif::TaskScheduler::Post(
        bluetooth::btif::BtifTaskLane::CONTROL, [btAddress]() {
            CoreDiscoveryManager::GetInstance().RequestRemoteNameNow(&btAddress);
        })) {
        HILOGW("drop remote name request: control lane unavailable");
    }
}

void CoreDiscoveryManager::HandleInquiryResult(
    const BtAddr &address,
    uint32_t classOfDevice,
    int8_t rssi,
    bool hasRssi,
    const uint8_t *name,
    size_t nameLength)
{
    if (!CoreCallbackRegistry::HasDeviceFound()) {
        return;
    }

    DeviceFoundEvent event;
    event.address = CoreUtil::ToRawAddress(address);
    CorePairingManager::RememberBrAddress(event.address);
    event.classOfDevice = classOfDevice;
    event.hasClassOfDevice = true;
    event.rssi = rssi;
    event.hasRssi = hasRssi;
    event.deviceType = BT_DEVICE_DEVTYPE_BREDR;

    if (name != nullptr && nameLength > 0) {
        LogName("eir", name, nameLength);
        CoreDeviceStore::RememberName(event.address, name, nameLength);
        event.nameLength = std::min(nameLength, static_cast<size_t>(GAP_NAME_SIZE_MAX));
        if (memcpy_s(event.name.name, sizeof(event.name.name), name, event.nameLength) != EOK) {
            HILOGE("copy inquiry result device name failed");
            return;
        }
    }

    QueueDeviceFound(event);
    if (name == nullptr || nameLength == 0) {
        BtAddr addressCopy = address;
        if (!bluetooth::btif::TaskScheduler::Post(
            bluetooth::btif::BtifTaskLane::CONTROL, [addressCopy]() {
                CoreDiscoveryManager::GetInstance().RequestRemoteNameNow(&addressCopy);
            })) {
            HILOGW("drop remote name request: control lane unavailable");
        }
    }
}

void CoreDiscoveryManager::HandleRemoteName(
    uint8_t status, const BtAddr *address, const uint8_t *name)
{
    if (address == nullptr) {
        return;
    }

    std::string key(reinterpret_cast<const char *>(address->addr), RawAddress::kLength);
    {
        std::lock_guard<std::mutex> lock(state_->nameRequestMutex);
        state_->nameRequested.erase(key);
    }

    if (status != BT_SUCCESS || name == nullptr) {
        HILOGW("remote name request failed status=%{public}d", static_cast<int>(status));
        return;
    }

    size_t nameLength = 0;
    while (nameLength < GAP_NAME_SIZE_MAX && name[nameLength] != 0) {
        nameLength++;
    }
    if (nameLength == 0) {
        return;
    }

    LogName("remote", name, nameLength);
    RawAddress reportAddress = CoreUtil::ToRawAddress(*address);
    CoreDeviceStore::RememberName(reportAddress, name, nameLength);
    if (ReportRemoteName(reportAddress, name, nameLength)) {
        QueueRemoteNameFound(reportAddress, name, nameLength);
    }
}

void CoreDiscoveryManager::HandleInquiryComplete(bool cancelled)
{
    if (cancelled) {
        if (scanner_.ConsumePendingStart()) {
            HILOGI("discovery execute pending start");
            Start();
        }
        return;
    }

    NotifyDiscoveryStopped();
}

void CoreDiscoveryManager::RequestRemoteNameNow(const BtAddr *address)
{
    if (address == nullptr) {
        return;
    }
    std::string key(reinterpret_cast<const char *>(address->addr), RawAddress::kLength);
    {
        std::lock_guard<std::mutex> lock(state_->nameRequestMutex);
        if (!state_->nameRequested.insert(key).second) {
            return;
        }
    }

    int ret = GAPIF_GetRemoteName(address);
    if (ret == BT_SUCCESS) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(state_->nameRequestMutex);
        state_->nameRequested.erase(key);
    }
    HILOGW("remote name request failed ret=%{public}d", ret);
}

void CoreDiscoveryManager::QueueRemoteNameFound(
    const RawAddress &address, const uint8_t *name, size_t nameLength)
{
    if (!CoreCallbackRegistry::HasDeviceFound()) {
        return;
    }

    DeviceFoundEvent event;
    event.address = address;
    event.nameLength = std::min(nameLength, sizeof(event.name.name));
    if (event.nameLength == 0) {
        return;
    }
    if (memcpy_s(event.name.name, sizeof(event.name.name), name, event.nameLength) != EOK) {
        HILOGE("copy remote name to device found event failed");
        return;
    }
    event.deviceType = BT_DEVICE_DEVTYPE_BREDR;
    QueueDeviceFound(event);
}

bool CoreDiscoveryManager::ReportRemoteName(
    const RawAddress &address, const uint8_t *name, size_t nameLength)
{
    bt_bdname_t bdName = {};
    size_t copyLength = std::min(nameLength, sizeof(bdName.name));
    if (copyLength == 0) {
        return false;
    }
    if (memcpy_s(bdName.name, sizeof(bdName.name), name, copyLength) != EOK) {
        HILOGE("copy remote name for property failed");
        return false;
    }

    std::array<bt_property_t, bluetooth::btif::kNamePropertyCount> properties = {};
    properties[0].type = BT_PROPERTY_BDADDR;
    properties[0].len = sizeof(address);
    properties[0].val = const_cast<RawAddress *>(&address);
    properties[1].type = BT_PROPERTY_BDNAME;
    properties[1].len = static_cast<int>(copyLength);
    properties[1].val = &bdName;
    RawAddress callbackAddress = address;
    CoreCallbackRegistry::NotifyRemoteDeviceProperties(
        BT_STATUS_SUCCESS, &callbackAddress, bluetooth::btif::kNamePropertyCount, properties.data());
    return true;
}

void CoreDiscoveryManager::QueueDeviceFound(const DeviceFoundEvent &source)
{
    auto event = std::make_shared<DeviceFoundEvent>(source);
    if (!PostDelegateTask([event]() { DispatchDeviceFound(event); })) {
        HILOGW("drop discovery callback: callback lane unavailable");
    }
}

void CoreDiscoveryManager::DispatchDeviceFound(std::shared_ptr<DeviceFoundEvent> event)
{
    if (event == nullptr || !CoreCallbackRegistry::HasDeviceFound()) {
        return;
    }

    std::array<bt_property_t, bluetooth::btif::kDevicePropertyMax> properties = {};
    int count = 0;
    auto appendProperty = [&properties, &count](bt_property_type_t type, int len, void *val) {
        if (count >= static_cast<int>(properties.size())) {
            return;
        }
        properties[count].type = type;
        properties[count].len = len;
        properties[count].val = val;
        count++;
    };
    appendProperty(BT_PROPERTY_BDADDR, static_cast<int>(sizeof(event->address)), &event->address);
    if (event->nameLength > 0) {
        appendProperty(BT_PROPERTY_BDNAME, static_cast<int>(event->nameLength), &event->name);
    }
    if (event->hasClassOfDevice) {
        appendProperty(BT_PROPERTY_CLASS_OF_DEVICE, static_cast<int>(sizeof(event->classOfDevice)),
            &event->classOfDevice);
    }
    appendProperty(BT_PROPERTY_TYPE_OF_DEVICE, static_cast<int>(sizeof(event->deviceType)), &event->deviceType);
    if (event->hasRssi) {
        appendProperty(BT_PROPERTY_REMOTE_RSSI, static_cast<int>(sizeof(event->rssi)), &event->rssi);
    }
    CoreCallbackRegistry::NotifyDeviceFound(count, properties.data());
}

void CoreDiscoveryManager::NotifyDiscoveryStarted()
{
    // Interim orchestration: run the BLE discovery channel for the same
    // session. Removed once the bluetooth repo drives BLE discovery through
    // its own entry (BR/BLE path split).
    CoreBleDiscovery::Start();
    CoreBootstrapNotifyDiscoveryState(BT_DISCOVERY_STARTED);
}

void CoreDiscoveryManager::NotifyDiscoveryStopped()
{
    CoreBleDiscovery::Cancel();
    CoreBootstrapNotifyDiscoveryState(BT_DISCOVERY_STOPPED);
}

bool CoreDiscoveryManager::PostDelegateTask(std::function<void()> task)
{
    return bluetooth::btif::TaskScheduler::Post(
        bluetooth::btif::BtifTaskLane::CALLBACK,
        std::move(task),
        bluetooth::btif::BtifTaskPolicy::DROP_OLDEST);
}

void CoreDiscoveryManager::LogName(const char *source, const uint8_t *name, size_t length)
{
    std::string text(reinterpret_cast<const char *>(name), length);
    HILOGI("%{public}s length=%{public}d text=%{public}s",
        source, static_cast<int>(length), text.c_str());
}
