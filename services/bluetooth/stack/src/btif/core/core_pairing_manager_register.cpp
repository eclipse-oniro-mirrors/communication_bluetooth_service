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

#include "btif/core/core_pairing_manager_register.h"

#include <chrono>
#include <mutex>

#include "btif/core/core_discovery_manager.h"
#include "btif/core/core_pairing_manager.h"
#include "btif/core/core_pairing_manager_state.h"
#include "gap_if.h"
#include "log.h"

namespace {

/* Cleanup waits for in-flight callbacks to drain before tearing the state down. */
constexpr uint32_t K_CALLBACK_CLEANUP_WAIT_MS = 2000;

}  // namespace

/* Ownership token for the pairing manager's GAP callback slots. Registration
 * and deregistration carry this token so only this owner's slots are removed;
 * the clear-all deregisters would also wipe the service-layer agent's slots,
 * which outlive a stack cleanup. */
static char g_corePairingGapContext;

bool CorePairingManager::RegisterAuthenticationSlot()
{
    ::CorePairingManager::GetInstance().GetState().authCallbacks = {};
    ::CorePairingManager::GetInstance().GetState().authCallbacks.userConfirmReq = OnUserConfirmRequest;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.userPasskeyReq = OnUserPasskeyRequest;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.userPasskeyNotification = OnUserPasskeyNotification;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.pinCodeReq = OnPinCodeRequest;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.linkKeyReq = OnLinkKeyRequest;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.linkKeyNotification = OnLinkKeyNotification;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.simplePairComplete = OnSimplePairComplete;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.IOCapabilityReq = OnIOCapabilityRequest;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.IOCapabilityRsp = OnIOCapabilityResponse;
    ::CorePairingManager::GetInstance().GetState().authCallbacks.authenticationComplete = OnAuthenticationComplete;
    int ret =
        GAPIF_RegisterAuthenticationCallback(&::CorePairingManager::GetInstance().GetState().authCallbacks, nullptr);
    if (ret != BT_SUCCESS) {
        HILOGE("register authentication callback failed ret=%{public}d", ret);
        return false;
    }
    return true;
}

bool CorePairingManager::RegisterLePairSlot()
{
    ::CorePairingManager::GetInstance().GetState().lePairCallbacks = {};
    ::CorePairingManager::GetInstance().GetState().lePairCallbacks.lePairFeatureReq = OnLePairFeatureReq;
    ::CorePairingManager::GetInstance().GetState().lePairCallbacks.lePairFeatureInd = OnLePairFeatureInd;
    ::CorePairingManager::GetInstance().GetState().lePairCallbacks.lePairScUserConfirmReq = OnLePairScUserConfirmReq;
    ::CorePairingManager::GetInstance().GetState().lePairCallbacks.lePairComplete = OnLePairComplete;
    ::CorePairingManager::GetInstance().GetState().lePairCallbacks.lePairKeyNotify = OnLePairKeyNotify;
    int ret = GAPIF_RegisterLePairCallback(
        &::CorePairingManager::GetInstance().GetState().lePairCallbacks, &g_corePairingGapContext);
    if (ret != BT_SUCCESS) {
        HILOGE("register LE pair callback failed ret=%{public}d", ret);
        (void)GAPIF_DeregisterAuthenticationCallback();
        return false;
    }
    return true;
}

bool CorePairingManager::RegisterLeSecuritySlot()
{
    /* The service-layer BleSecurity agent holds its own slot in the chained
     * registration, so this slot must answer encryption key requests too;
     * without it the gap layer would decline every request after a reboot. */
    ::CorePairingManager::GetInstance().GetState().leSecurityCallbacks.encryptionComplete = OnLeEncryptionComplete;
    ::CorePairingManager::GetInstance().GetState().leSecurityCallbacks.leLocalEncryptionKeyReqEvent =
        OnLeLocalEncryptionKeyReq;
    ::CorePairingManager::GetInstance().GetState().leSecurityCallbacks.leRemoteEncryptionKeyReqEvent =
        OnLeRemoteEncryptionKeyReq;
    int ret = GAPIF_RegisterLeSecurityCallback(
        &::CorePairingManager::GetInstance().GetState().leSecurityCallbacks, &g_corePairingGapContext);
    if (ret != BT_SUCCESS) {
        HILOGE("register LE security callback failed ret=%{public}d", ret);
        (void)GAPIF_DeregisterLePairCallbackByContext(&g_corePairingGapContext);
        (void)GAPIF_DeregisterAuthenticationCallback();
        return false;
    }
    return true;
}

bool CorePairingManager::RegisterCallback()
{
    std::lock_guard<std::mutex> callbackLock(::CorePairingManager::GetInstance().GetState().callbackMutex);
    if (::CorePairingManager::GetInstance().GetState().authCallbackRegistered) {
        return true;
    }
    if (!RegisterAuthenticationSlot()) {
        return false;
    }
    if (!RegisterLePairSlot()) {
        return false;
    }
    if (!RegisterLeSecuritySlot()) {
        return false;
    }
    ::CorePairingManager::GetInstance().GetState().authCallbackRegistered = true;
    ::CorePairingManager::GetInstance().GetState().callbacksAllowed.store(true, std::memory_order_release);
    LoadPairedStore();
    LoadBondStore();
    return true;
}

void CorePairingManager::Cleanup()
{
    bool needDeregister = false;
    {
        std::lock_guard<std::mutex> callbackLock(::CorePairingManager::GetInstance().GetState().callbackMutex);
        ::CorePairingManager::GetInstance().GetState().callbacksAllowed.store(false, std::memory_order_release);
        needDeregister = ::CorePairingManager::GetInstance().GetState().authCallbackRegistered;
        ::CorePairingManager::GetInstance().GetState().authCallbackRegistered = false;
    }
    // Deregister outside callbackMutex: the GAPIF calls wait on the GAP task.
    // Token-based deregisters only: the clear-all variants would also wipe the
    // service-layer agent's slots, which outlive a stack cleanup.
    if (needDeregister) {
        (void)GAPIF_DeregisterLeSecurityCallbackByContext(&g_corePairingGapContext);
        (void)GAPIF_DeregisterLePairCallbackByContext(&g_corePairingGapContext);
        (void)GAPIF_DeregisterAuthenticationCallback();
    }
    {
        std::unique_lock<std::mutex> waitLock(::CorePairingManager::GetInstance().GetState().callbackWaitMutex);
        if (!::CorePairingManager::GetInstance().GetState().callbackDone.wait_for(
            waitLock, std::chrono::milliseconds(K_CALLBACK_CLEANUP_WAIT_MS), []() {
                return ::CorePairingManager::GetInstance().GetState().callbacksInFlight.load() == 0;
            })) {
            HILOGW("pairing callback cleanup timeout, continue with non-callback cleanup");
        }
    }
    ::CoreDiscoveryManager::SetPairingMode(false);
    CancelAllLeWatchdogs();
    {
        AlarmPtr pendingAlarm;
        {
            std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().brAuthMutex);
            ::CorePairingManager::GetInstance().GetState().hasPendingBrAuth = false;
            pendingAlarm = std::move(::CorePairingManager::GetInstance().GetState().brAuthAlarm);
        }
    }
    // Persist the current in-memory bond state before the process exits. The
    // stores are only saved when they were actually loaded, so an early cleanup
    // cannot overwrite a valid file with an empty map.
    if (::CorePairingManager::GetInstance().GetState().pairedStoreLoaded) {
        SavePairedStore();
    }
    if (::CorePairingManager::GetInstance().GetState().bondStoreLoaded) {
        SaveBondStore();
    }
    std::lock_guard<std::mutex> lock(::CorePairingManager::GetInstance().GetState().bondMutex);
    ::CorePairingManager::GetInstance().GetState().bondKeys.clear();
    ::CorePairingManager::GetInstance().GetState().pendingBondKeys.clear();
    ::CorePairingManager::GetInstance().GetState().attemptGeneration.clear();
    ::CorePairingManager::GetInstance().GetState().committedGeneration.clear();
    ::CorePairingManager::GetInstance().GetState().bondTransport.clear();
    ::CorePairingManager::GetInstance().GetState().pairedAddresses.clear();
    ::CorePairingManager::GetInstance().GetState().bondStates.clear();
    ::CorePairingManager::GetInstance().GetState().bondStoreLoaded = false;
    ::CorePairingManager::GetInstance().GetState().pairedStoreLoaded = false;
}
