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

#include "btif/core/core_br_scanner.h"

#include <string>

#include "btif/common/btif_constants.h"
#include "btif/common/btif_task_scheduler.h"
#include "gap_comm.h"
#include "gap_if.h"
#include "log.h"

CoreBrScanner::CoreBrScanner() = default;

CoreBrScanner::~CoreBrScanner()
{
    UnregisterDiscoveryCallback();
}

void CoreBrScanner::SetInquiryResultCallback(InquiryResultCallback callback)
{
    std::lock_guard<std::mutex> lock(callbackMutex_);
    inquiryResultCallback_ = std::move(callback);
}

void CoreBrScanner::SetRemoteNameCallback(RemoteNameCallback callback)
{
    std::lock_guard<std::mutex> lock(callbackMutex_);
    remoteNameCallback_ = std::move(callback);
}

void CoreBrScanner::SetInquiryCompleteCallback(InquiryCompleteCallback callback)
{
    std::lock_guard<std::mutex> lock(callbackMutex_);
    inquiryCompleteCallback_ = std::move(callback);
}

CoreBrScanner::StartResult CoreBrScanner::Start()
{
    return state_.Start();
}

bool CoreBrScanner::Cancel()
{
    return state_.Cancel();
}

bool CoreBrScanner::Stop()
{
    auto previous = state_.GetState();
    if (previous == bluetooth::btif::CoreDiscoveryStateMachine::State::IDLE) {
        return false;
    }
    if (previous == bluetooth::btif::CoreDiscoveryStateMachine::State::CANCELLING) {
        // A cancel is already in flight. Do not start a second inquiry or post a
        // duplicate cancel; the pending start (if any) is consumed on completion.
        return true;
    }

    // Move to CANCELLING instead of IDLE. Start() can queue a pending start
    // while the old GAP inquiry is still completing, preventing a late
    // completion callback from terminating the new inquiry.
    (void)state_.Cancel();
    if (!PostCancelInquiry()) {
        inquiryStarted_.store(false);
        (void)GAPIF_InquiryCancel();
        HandleInquiryComplete(BT_SUCCESS);
    }
    return true;
}

bool CoreBrScanner::ConsumePendingStart()
{
    return state_.ConsumePendingStart();
}

bluetooth::btif::CoreDiscoveryStateMachine::State CoreBrScanner::GetState() const
{
    return state_.GetState();
}

bool CoreBrScanner::PostStartInquiry()
{
    if (state_.GetState() != bluetooth::btif::CoreDiscoveryStateMachine::State::ACTIVE) {
        return true;
    }
    if (!bluetooth::btif::TaskScheduler::Post(
        bluetooth::btif::BtifTaskLane::CONTROL, [this]() { StartInquiry(); })) {
        HILOGW("drop inquiry start: control lane unavailable");
        return false;
    }
    return true;
}

bool CoreBrScanner::PostCancelInquiry()
{
    if (!bluetooth::btif::TaskScheduler::Post(
        bluetooth::btif::BtifTaskLane::CONTROL, [this]() { CancelInquiry(); })) {
        HILOGW("drop inquiry cancel: control lane unavailable");
        // Complete the logical cancel locally. The service already received
        // STOPPED, and leaving the state machine in CANCELLING would block all
        // future discovery starts.
        HandleInquiryComplete(BT_SUCCESS);
        return false;
    }
    return true;
}

void CoreBrScanner::StartInquiry()
{
    if (state_.GetState() != bluetooth::btif::CoreDiscoveryStateMachine::State::ACTIVE) {
        return;
    }

    int result = GAPIF_Inquiry(GAP_INQUIRY_MODE_GENERAL, bluetooth::btif::kInquiryLength);
    if (result == BT_SUCCESS || result == BT_ALREADY) {
        inquiryStarted_.store(true);
        return;
    }

    HILOGE("discovery start failed result=%{public}d", result);
    inquiryStarted_.store(false);
    (void)state_.Stop();
    InquiryCompleteCallback failedCallback;
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        failedCallback = inquiryCompleteCallback_;
    }
    if (failedCallback != nullptr) {
        failedCallback(false);
    }
}

void CoreBrScanner::CancelInquiry()
{
    if (!inquiryStarted_.load()) {
        // Start and cancel were both queued before GAPIF_Inquiry ran. Complete the
        // cancellation locally so the state machine cannot remain CANCELLING.
        inquiryStarted_.store(false);
        HandleInquiryComplete(BT_SUCCESS);
        return;
    }
    inquiryStarted_.store(false);
    int result = GAPIF_InquiryCancel();
    if (result != BT_SUCCESS && result != BT_ALREADY) {
        HILOGE("discovery cancel failed result=%{public}d", result);
        // The controller will not deliver an inquiry-complete event for a
        // rejected cancel. Complete the state machine locally so CANCELLING
        // cannot block all future discovery starts.
        HandleInquiryComplete(BT_SUCCESS);
        return;
    }
    HILOGI("discovery cancel GAP request completed result=%{public}d", result);
}

bool CoreBrScanner::RegisterDiscoveryCallback()
{
    if (callbackRegistered_.load()) {
        return true;
    }

    static const GapDiscoveryCallback callbacks = {
        InquiryResultNoRssi,
        InquiryResultWithRssi,
        ExtendedInquiryResult,
        RemoteName,
        InquiryComplete,
    };

    int result = GAPIF_RegisterDiscoveryCallback(&callbacks, this);
    if (result != BT_SUCCESS && result != BT_ALREADY) {
        HILOGE("register discovery callback failed result=%{public}d", result);
        return false;
    }
    callbackRegistered_.store(true);
    return true;
}

void CoreBrScanner::UnregisterDiscoveryCallback()
{
    if (!callbackRegistered_.load()) {
        return;
    }
    GAPIF_DeregisterDiscoveryCallback();
    callbackRegistered_.store(false);
}

void CoreBrScanner::InquiryResultNoRssi(
    const BtAddr *address, uint32_t classOfDevice, void *context)
{
    auto *scanner = static_cast<CoreBrScanner *>(context);
    if (scanner == nullptr || address == nullptr) {
        return;
    }
    scanner->HandleInquiryResult(*address, classOfDevice, 0, false, nullptr, 0);
}

void CoreBrScanner::InquiryResultWithRssi(
    const BtAddr *address, uint32_t classOfDevice, int8_t rssi, void *context)
{
    auto *scanner = static_cast<CoreBrScanner *>(context);
    if (scanner == nullptr || address == nullptr) {
        return;
    }
    scanner->HandleInquiryResult(*address, classOfDevice, rssi, true, nullptr, 0);
}

void CoreBrScanner::ExtendedInquiryResult(
    const BtAddr *address,
    uint32_t classOfDevice,
    int8_t rssi,
    const uint8_t eir[GAP_EIR_SIZE_MAX],
    void *context)
{
    auto *scanner = static_cast<CoreBrScanner *>(context);
    if (scanner == nullptr || address == nullptr) {
        return;
    }

    size_t nameLength = 0;
    const uint8_t *name = FindEirLocalName(eir, nameLength);
    scanner->HandleInquiryResult(*address, classOfDevice, rssi, true, name, nameLength);
}

void CoreBrScanner::RemoteName(
    uint8_t status, const BtAddr *address, const uint8_t name[GAP_NAME_SIZE_MAX], void *context)
{
    auto *scanner = static_cast<CoreBrScanner *>(context);
    if (scanner == nullptr) {
        return;
    }
    scanner->HandleRemoteName(status, address, name);
}

void CoreBrScanner::InquiryComplete(uint8_t status, void *context)
{
    auto *scanner = static_cast<CoreBrScanner *>(context);
    if (scanner == nullptr) {
        return;
    }
    scanner->HandleInquiryComplete(status);
}

void CoreBrScanner::HandleInquiryResult(
    const BtAddr &address,
    uint32_t classOfDevice,
    int8_t rssi,
    bool hasRssi,
    const uint8_t *name,
    size_t nameLength)
{
    InquiryResultCallback callback;
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        callback = inquiryResultCallback_;
    }
    if (callback != nullptr) {
        callback(address, classOfDevice, rssi, hasRssi, name, nameLength);
    }
}

void CoreBrScanner::HandleRemoteName(uint8_t status, const BtAddr *address, const uint8_t *name)
{
    RemoteNameCallback callback;
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        callback = remoteNameCallback_;
    }
    if (callback != nullptr) {
        callback(status, address, name);
    }
}

void CoreBrScanner::HandleInquiryComplete(uint8_t status)
{
    (void)status;
    inquiryStarted_.store(false);
    bool cancelled = false;
    if (!state_.Complete(cancelled)) {
        return;
    }

    InquiryCompleteCallback callback;
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        callback = inquiryCompleteCallback_;
    }
    if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CONTROL,
        [callback, cancelled]() {
            if (callback != nullptr) {
                callback(cancelled);
            }
        })) {
        HILOGW("drop inquiry complete: control lane unavailable");
    }
}

const uint8_t *CoreBrScanner::FindEirLocalName(
    const uint8_t eir[GAP_EIR_SIZE_MAX], size_t &nameLength)
{
    size_t offset = 0;
    while (offset < GAP_EIR_SIZE_MAX && eir[offset] != 0) {
        uint8_t length = eir[offset];
        if (offset + static_cast<size_t>(length) + 1 > GAP_EIR_SIZE_MAX) {
            break;
        }
        uint8_t type = eir[offset + 1];
        if ((type == bluetooth::btif::kEirTypeCompleteLocalName ||
             type == bluetooth::btif::kEirTypeShortenedLocalName) &&
            length > 1) {
            nameLength = static_cast<size_t>(length - 1);
            if (nameLength > GAP_NAME_SIZE_MAX) {
                nameLength = GAP_NAME_SIZE_MAX;
            }
            return &eir[offset + 1] + 1;
        }
        offset += static_cast<size_t>(length) + 1;
    }
    return nullptr;
}
