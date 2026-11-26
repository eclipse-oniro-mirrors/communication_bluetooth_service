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

#ifndef BTIF_CORE_CORE_BR_SCANNER_H
#define BTIF_CORE_CORE_BR_SCANNER_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>

#include "btif/core/core_discovery_state_machine.h"
#include "gap_comm.h"
#include "gap_if.h"

class CoreBrScanner {
public:
    using StartResult = bluetooth::btif::CoreDiscoveryStateMachine::StartResult;

    using InquiryResultCallback = std::function<void(
        const BtAddr &address,
        uint32_t classOfDevice,
        int8_t rssi,
        bool hasRssi,
        const uint8_t *name,
        size_t nameLength)>;
    using RemoteNameCallback = std::function<void(
        uint8_t status,
        const BtAddr *address,
        const uint8_t *name)>;
    using InquiryCompleteCallback = std::function<void(bool cancelled)>;

    CoreBrScanner();
    ~CoreBrScanner();

    void SetInquiryResultCallback(InquiryResultCallback callback);
    void SetRemoteNameCallback(RemoteNameCallback callback);
    void SetInquiryCompleteCallback(InquiryCompleteCallback callback);

    StartResult Start();
    bool Cancel();
    bool Stop();
    bool ConsumePendingStart();

    bool RegisterDiscoveryCallback();
    void UnregisterDiscoveryCallback();

    bluetooth::btif::CoreDiscoveryStateMachine::State GetState() const;

    bool PostStartInquiry();
    bool PostCancelInquiry();

private:
    static void InquiryResultNoRssi(
        const BtAddr *address, uint32_t classOfDevice, void *context);
    static void InquiryResultWithRssi(
        const BtAddr *address, uint32_t classOfDevice, int8_t rssi, void *context);
    static void ExtendedInquiryResult(
        const BtAddr *address,
        uint32_t classOfDevice,
        int8_t rssi,
        const uint8_t eir[GAP_EIR_SIZE_MAX],
        void *context);
    static void RemoteName(
        uint8_t status, const BtAddr *address, const uint8_t name[GAP_NAME_SIZE_MAX], void *context);
    static void InquiryComplete(uint8_t status, void *context);

    void HandleInquiryResult(
        const BtAddr &address,
        uint32_t classOfDevice,
        int8_t rssi,
        bool hasRssi,
        const uint8_t *name,
        size_t nameLength);
    void HandleRemoteName(uint8_t status, const BtAddr *address, const uint8_t *name);
    void HandleInquiryComplete(uint8_t status);

    void StartInquiry();
    void CancelInquiry();

    static const uint8_t *FindEirLocalName(const uint8_t eir[GAP_EIR_SIZE_MAX], size_t &nameLength);

private:
    bluetooth::btif::CoreDiscoveryStateMachine state_;
    std::atomic<bool> callbackRegistered_{false};
    // Written by the CONTROL lane and the GAP inquiry-complete callback.
    std::atomic<bool> inquiryStarted_{false};

    // Guards the callbacks: setters run on the CONTROL lane, callbacks run on the GAP thread.
    std::mutex callbackMutex_;
    InquiryResultCallback inquiryResultCallback_;
    RemoteNameCallback remoteNameCallback_;
    InquiryCompleteCallback inquiryCompleteCallback_;
};

#endif // BTIF_CORE_CORE_BR_SCANNER_H
