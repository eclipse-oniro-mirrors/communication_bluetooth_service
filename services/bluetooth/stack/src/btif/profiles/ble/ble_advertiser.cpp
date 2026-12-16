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

#include "btif/profiles/ble/ble.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

#include "alarm.h"
#include "btm.h"
#include "btstack.h"
#include "gap_le_if.h"
#include "log.h"

namespace {

constexpr uint8_t kAdvPropertyConnectable = 0x01;
constexpr uint8_t kAdvPropertyScannable = 0x02;
constexpr uint8_t kAdvPropertyLegacy = 0x10;
constexpr uint8_t kAdvChannelMapAll = 0x07;
constexpr uint8_t kAdvFilterAllowAny = 0x00;
constexpr uint32_t kLegacyIntervalMin = 0x0020;
constexpr uint32_t kLegacyIntervalMax = 0x4000;
constexpr uint32_t kExtIntervalMin = 0x000020;
constexpr uint32_t kExtIntervalMax = 0xFFFFFF;
constexpr uint32_t kLegacyAdvDataLenMax = GAP_ADVERTISING_DATA_LENGTH_MAX;
// Single advertising-data write keeps the payload within one HCI command.
constexpr uint32_t kExtAdvDataLenMax = 251;
constexpr uint8_t kMaxAdvSets = 8;
constexpr int32_t kHciDurationUnitsPerSecond = 100;  // HCI duration unit is 10ms
// Upper bound on how long connect suspension keeps advertising down when the
// link neither comes up nor is reported disconnected.
constexpr uint64_t kConnectSuspendFallbackMs = 3000;

class BtifBleAdvertiser : public BleAdvertiserInterface {
public:
    void RegisterAdvertiser(IdStatusCallback cb) override
    {
        if (cb == nullptr) {
            return;
        }
        RegisterAclCallbacks();
        // Scanner and advertiser share the LE role mask; keep all roles to avoid
        // disabling the roles another profile has already published.
        (void)GAPIF_LeSetRole(GAP_LE_ROLE_BROADCASTER | GAP_LE_ROLE_OBSERVER | GAP_LE_ROLE_PERIPHERAL |
                              GAP_LE_ROLE_CENTRAL);

        uint8_t id = kInvalidId;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (uint8_t i = 0; i < kMaxAdvSets; i++) {
                if (!slots_[i].used) {
                    slots_[i] = AdvSlot();
                    slots_[i].used = true;
                    id = i;
                    break;
                }
            }
        }
        HILOGI("%{public}s: id=%{public}d", __func__, id);
        if (id == kInvalidId) {
            cb(kInvalidId, BT_STATUS_FAIL);
            return;
        }
        cb(id, BT_STATUS_SUCCESS);
    }

    void GetOwnAddress(uint8_t advertiserId, GetAddressCallback cb) override
    {
        (void)advertiserId;
        (void)cb;
        // Not required by the current advertising clients; the controller reports
        // its own address through the regular adapter state instead.
    }

    void SetParameters(uint8_t advertiserId, AdvertiseParameters params, ParametersCallback cb) override
    {
        int ret = ConfigureParameters(advertiserId, params);
        if (cb != nullptr) {
            cb(StatusToByte(ret), ret == BT_SUCCESS ? params.tx_power : 0);
        }
    }

    void SetData(int advertiserId, bool setScanRsp, std::vector<uint8_t> data, StatusCallback cb) override
    {
        int ret = ConfigureData(advertiserId, setScanRsp, data);
        if (cb != nullptr) {
            cb(StatusToByte(ret));
        }
    }

    void Enable(uint8_t advertiserId, bool enable, StatusCallback cb, uint16_t duration, uint8_t maxExtAdvEvents,
        StatusCallback timeoutCb) override
    {
        (void)timeoutCb;
        int ret = SetEnabled(advertiserId, enable, SecondsToHciDuration(duration), maxExtAdvEvents);
        if (cb != nullptr) {
            cb(StatusToByte(ret));
        }
    }

    void Unregister(uint8_t advertiserId) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (advertiserId >= kMaxAdvSets || !slots_[advertiserId].used) {
            return;
        }
        bool extendedApi = slots_[advertiserId].extendedApi;
        slots_[advertiserId] = AdvSlot();
        if (!extendedApi) {
            (void)GAPIF_LeAdvSetEnable(0);
            return;
        }
        GapExAdvSet advSet = {};
        advSet.advHandle = advertiserId;
        (void)GAPIF_LeExAdvSetEnable(0, 1, &advSet);
        (void)GAPIF_LeExAdvRemoveSet(advertiserId);
    }

    void StartAdvertising(uint8_t advertiserId, StatusCallback cb, AdvertiseParameters params,
        std::vector<uint8_t> advertise_data, std::vector<uint8_t> scan_response_data, int timeoutS,
        StatusCallback timeoutCb) override
    {
        (void)timeoutCb;
        int ret = ConfigureParameters(advertiserId, params);
        if (ret == BT_SUCCESS) {
            ret = ConfigureData(advertiserId, false, advertise_data);
        }
        if (ret == BT_SUCCESS && !scan_response_data.empty()) {
            ret = ConfigureData(advertiserId, true, scan_response_data);
        }
        if (ret == BT_SUCCESS) {
            ret = SetEnabled(advertiserId, true, SecondsToHciDuration(timeoutS), 0);
        }
        if (cb != nullptr) {
            cb(StatusToByte(ret));
        }
    }

    void StartAdvertisingSet(uint8_t clientId, int regId, IdTxPowerStatusCallback registerCb,
        AdvertiseParameters params, std::vector<uint8_t> advertise_data, std::vector<uint8_t> scan_response_data,
        PeriodicAdvertisingParameters periodic_params, std::vector<uint8_t> periodic_data, uint16_t duration,
        uint8_t maxExtAdvEvents, IdStatusCallback timeoutCb) override
    {
        (void)clientId;
        (void)regId;
        (void)registerCb;
        (void)params;
        (void)advertise_data;
        (void)scan_response_data;
        (void)periodic_params;
        (void)periodic_data;
        (void)duration;
        (void)maxExtAdvEvents;
        (void)timeoutCb;
        // Stub: no current client starts advertising sets through this entry.
    }

    void SetPeriodicAdvertisingParameters(int advertiserId, PeriodicAdvertisingParameters parameters,
        StatusCallback cb) override
    {
        (void)advertiserId;
        (void)parameters;
        (void)cb;
        // Stub: periodic advertising is not used by the current advertising clients.
    }

    void SetPeriodicAdvertisingData(int advertiserId, std::vector<uint8_t> data, StatusCallback cb) override
    {
        (void)advertiserId;
        (void)data;
        (void)cb;
        // Stub: periodic advertising is not used by the current advertising clients.
    }

    void SetPeriodicAdvertisingEnable(int advertiserId, bool enable, bool includeAdi, StatusCallback cb) override
    {
        (void)advertiserId;
        (void)enable;
        (void)includeAdi;
        (void)cb;
        // Stub: periodic advertising is not used by the current advertising clients.
    }

    void RegisterCallbacks(AdvertisingCallbacks* callbacks) override
    {
        (void)callbacks;
        // Stub: completion is reported through the per-request callbacks of the synchronous GAP interface.
    }

private:
    static constexpr uint8_t kInvalidId = 0xFF;

    struct AdvSlot {
        bool used = false;
        // Extended advertising API is preferred whenever the controller supports it,
        // even for legacy PDU properties, so that several advertising sets can coexist.
        bool extendedApi = false;
        bool legacyPdu = false;
        bool enabled = false;
    };

    bool IsValidLocked(uint8_t id) const
    {
        return id < kMaxAdvSets && slots_[id].used;
    }

    static uint8_t StatusToByte(int ret)
    {
        return ret == BT_SUCCESS ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
    }

    static uint16_t SecondsToHciDuration(int32_t seconds)
    {
        if (seconds <= 0) {
            return 0;
        }
        int32_t units = seconds * kHciDurationUnitsPerSecond;
        return static_cast<uint16_t>(std::min<int32_t>(units, 0xFFFF));
    }

    static uint32_t ClampInterval(uint32_t interval, uint32_t minValue, uint32_t maxValue)
    {
        return std::min(std::max(interval, minValue), maxValue);
    }

    static bool IsZeroAddress(const uint8_t *addr)
    {
        for (size_t i = 0; i < BT_ADDRESS_SIZE; i++) {
            if (addr[i] != 0) {
                return false;
            }
        }
        return true;
    }

    int ConfigureParameters(uint8_t id, const AdvertiseParameters &params)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!IsValidLocked(id)) {
            return BT_BAD_PARAM;
        }
        bool extendedApi = BTM_IsControllerSupportLeExtendedAdvertising();
        int ret = extendedApi ? ConfigureExtendedParameters(id, params) : ConfigureLegacyParameters(params);
        if (ret == BT_SUCCESS) {
            slots_[id].extendedApi = extendedApi;
            slots_[id].legacyPdu = (params.advertising_event_properties & kAdvPropertyLegacy) != 0;
        }
        return ret;
    }

    static int ConfigureLegacyParameters(const AdvertiseParameters &params)
    {
        GapLeAdvParam gapParam = {};
        gapParam.advIntervalMin = static_cast<uint16_t>(
            ClampInterval(params.min_interval, kLegacyIntervalMin, kLegacyIntervalMax));
        gapParam.advIntervalMax = static_cast<uint16_t>(
            ClampInterval(params.max_interval, kLegacyIntervalMin, kLegacyIntervalMax));
        if (gapParam.advIntervalMin > gapParam.advIntervalMax) {
            gapParam.advIntervalMin = gapParam.advIntervalMax;
        }
        gapParam.advChannelMap = params.channel_map != 0 ? params.channel_map : kAdvChannelMapAll;
        gapParam.peerAddr = nullptr;
        gapParam.advFilterPolicy = kAdvFilterAllowAny;

        uint8_t advType = GAP_ADV_TYPE_NON_CONN_UNDIR;
        if ((params.advertising_event_properties & kAdvPropertyConnectable) != 0) {
            advType = GAP_ADV_TYPE_CONN_UNDIR;
        } else if ((params.advertising_event_properties & kAdvPropertyScannable) != 0) {
            advType = GAP_ADV_TYPE_SCAN_UNDIR;
        }
        return GAPIF_LeAdvSetParam(advType, gapParam);
    }

    static int ConfigureExtendedParameters(uint8_t id, const AdvertiseParameters &params)
    {
        if (params.own_addr_type == BT_RANDOM_DEVICE_ADDRESS && !IsZeroAddress(params.own_addr)) {
            (void)GAPIF_LeExAdvSetRandAddr(id, params.own_addr);
        }
        GapLeExAdvParam gapParam = {};
        gapParam.advIntervalMin = ClampInterval(params.min_interval, kExtIntervalMin, kExtIntervalMax);
        gapParam.advIntervalMax = ClampInterval(params.max_interval, kExtIntervalMin, kExtIntervalMax);
        if (gapParam.advIntervalMin > gapParam.advIntervalMax) {
            gapParam.advIntervalMin = gapParam.advIntervalMax;
        }
        gapParam.advChannelMap = params.channel_map != 0 ? params.channel_map : kAdvChannelMapAll;
        gapParam.peerAddr = nullptr;
        gapParam.advFilterPolicy = kAdvFilterAllowAny;
        gapParam.primaryAdvPhy = params.primary_advertising_phy != 0 ? params.primary_advertising_phy : GAP_LE_PHY_1M;
        gapParam.secondaryAdvPhy =
            params.secondary_advertising_phy != 0 ? params.secondary_advertising_phy : GAP_LE_PHY_1M;
        gapParam.advSid = 0;
        gapParam.secondaryAdvMaxSkip = 0;
        gapParam.scanRequestNotifyEnable = params.scan_request_notification_enable;
        return GAPIF_LeExAdvSetParam(id, params.advertising_event_properties, params.tx_power, gapParam);
    }

    int ConfigureData(int advertiserId, bool setScanRsp, const std::vector<uint8_t> &data)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (advertiserId < 0 || advertiserId >= kMaxAdvSets) {
            return BT_BAD_PARAM;
        }
        uint8_t id = static_cast<uint8_t>(advertiserId);
        if (!IsValidLocked(id)) {
            return BT_BAD_PARAM;
        }
        const uint8_t *payload = data.empty() ? nullptr : data.data();
        if (!slots_[id].extendedApi) {
            if (data.size() > kLegacyAdvDataLenMax) {
                return BT_BAD_PARAM;
            }
            if (setScanRsp) {
                return GAPIF_LeAdvSetScanRspData(static_cast<uint8_t>(data.size()), payload);
            }
            return GAPIF_LeAdvSetData(static_cast<uint8_t>(data.size()), payload);
        }
        uint32_t maxLen = slots_[id].legacyPdu ? kLegacyAdvDataLenMax : kExtAdvDataLenMax;
        if (data.size() > maxLen) {
            return BT_BAD_PARAM;
        }
        if (setScanRsp) {
            return GAPIF_LeExAdvSetScanRspData(id, GAP_ADVERTISING_DATA_OPERATION_COMPLETE,
                GAP_CONTROLLER_SHOULD_NOT_FRAGMENT, static_cast<uint8_t>(data.size()), payload);
        }
        return GAPIF_LeExAdvSetData(id, GAP_ADVERTISING_DATA_OPERATION_COMPLETE,
            GAP_CONTROLLER_SHOULD_NOT_FRAGMENT, static_cast<uint8_t>(data.size()), payload);
    }

    int SetEnabled(uint8_t id, bool enable, uint16_t hciDuration, uint8_t maxExtAdvEvents)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!IsValidLocked(id)) {
            return BT_BAD_PARAM;
        }
        int ret = BT_SUCCESS;
        if (!slots_[id].extendedApi) {
            // The legacy HCI advertiser is a single global instance and has no
            // duration field; legacy advertising stays on until disabled.
            ret = GAPIF_LeAdvSetEnable(enable ? 1 : 0);
        } else {
            GapExAdvSet advSet = {};
            advSet.advHandle = id;
            advSet.duration = enable ? hciDuration : 0;
            advSet.maxExAdvEvt = enable ? maxExtAdvEvents : 0;
            ret = GAPIF_LeExAdvSetEnable(enable ? 1 : 0, 1, &advSet);
        }
        if (ret == BT_SUCCESS) {
            slots_[id].enabled = enable;
        }
        return ret;
    }

    // The controller silently disables connectable advertising when an LE link is
    // established, and it stays off after the peer disconnects. Restore the still
    // enabled sets so the device stays discoverable for the next attempt.
    static void OnAclDisconnected(uint8_t status, uint16_t handle, uint8_t reason, void *context)
    {
        (void)status;
        (void)handle;
        (void)reason;
        static_cast<BtifBleAdvertiser *>(context)->ResumeAdvertising();
    }

    static void OnResumeFallback(void *parameter)
    {
        static_cast<BtifBleAdvertiser *>(parameter)->ResumeAdvertising();
    }

    static void OnBrAclDisconnected(uint8_t status, uint16_t handle, uint8_t reason, void *context)
    {
        OnAclDisconnected(status, handle, reason, context);
    }

    void RegisterAclCallbacks()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (aclCallbacksRegistered_) {
            return;
        }
        // BTM keeps the pointer instead of copying the struct and dereferences it
        // on every ACL event, so register the member itself; a stack copy left a
        // dangling callback pointer that crashed the stack thread.
        aclCallbacks_ = {};
        aclCallbacks_.disconnectionComplete = OnBrAclDisconnected;
        aclCallbacks_.leDisconnectionComplete = OnAclDisconnected;
        if (BTM_RegisterAclCallbacks(&aclCallbacks_, this) == BT_SUCCESS) {
            aclCallbacksRegistered_ = true;
        }
    }

    // Takes every enabled set down without clearing its desired state, so the
    // create reaches a Controller that is otherwise never in standby.
public:
    void SuspendForConnect()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (connectSuspended_) {
            return;
        }
        connectSuspended_ = true;
        bool anySet = false;
        for (uint8_t id = 0; id < kMaxAdvSets; id++) {
            if (!slots_[id].used || !slots_[id].enabled) {
                continue;
            }
            anySet = true;
            DisableSetLocked(id);
        }
        HILOGI("%{public}s: anySet=%{public}d", __func__, anySet ? 1 : 0);
        if (!anySet) {
            return;
        }
        if (resumeAlarm_ == nullptr) {
            resumeAlarm_ = AlarmCreate("bleAdvResume", false);
        }
        if (resumeAlarm_ == nullptr) {
            HILOGE("create advertising resume alarm failed");
            return;
        }
        if (AlarmSet(resumeAlarm_, kConnectSuspendFallbackMs, OnResumeFallback, this) != 0) {
            HILOGE("arm advertising resume alarm failed");
        }
    }

    void ResumeAdvertising()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (resumeAlarm_ != nullptr) {
            AlarmCancel(resumeAlarm_);
        }
        connectSuspended_ = false;
        for (uint8_t id = 0; id < kMaxAdvSets; id++) {
            if (!slots_[id].used || !slots_[id].enabled) {
                continue;
            }
            EnableSetLocked(id);
        }
    }

    void OnLeLinkUp()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (resumeAlarm_ != nullptr) {
            AlarmCancel(resumeAlarm_);
        }
        connectSuspended_ = false;
    }

private:
    void DisableSetLocked(uint8_t id)
    {
        if (!slots_[id].extendedApi) {
            (void)GAPIF_LeAdvSetEnable(0);
            return;
        }
        GapExAdvSet advSet = {};
        advSet.advHandle = id;
        (void)GAPIF_LeExAdvSetEnable(0, 1, &advSet);
    }

    void EnableSetLocked(uint8_t id)
    {
        if (!slots_[id].extendedApi) {
            (void)GAPIF_LeAdvSetEnable(1);
            return;
        }
        GapExAdvSet advSet = {};
        advSet.advHandle = id;
        (void)GAPIF_LeExAdvSetEnable(1, 1, &advSet);
    }

    std::mutex mutex_;
    std::array<AdvSlot, kMaxAdvSets> slots_ {};
    BtmAclCallbacks aclCallbacks_ {};
    bool aclCallbacksRegistered_ = false;
    bool connectSuspended_ = false;
    Alarm *resumeAlarm_ = nullptr;
};

BtifBleAdvertiser *GetAdvertiser()
{
    static BtifBleAdvertiser instance;
    return &instance;
}

} // namespace

BleAdvertiserInterface *BtifGetBleAdvertiserInstance()
{
    return GetAdvertiser();
}

void BtifBleAdvertiserSuspendForConnect()
{
    GetAdvertiser()->SuspendForConnect();
}

void BtifBleAdvertiserResumeAdvertising()
{
    GetAdvertiser()->ResumeAdvertising();
}

void BtifBleAdvertiserOnLeLinkUp()
{
    GetAdvertiser()->OnLeLinkUp();
}
