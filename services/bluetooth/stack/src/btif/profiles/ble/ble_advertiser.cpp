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

#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <vector>

#include "alarm.h"
#include "btif/common/btif_task_scheduler.h"
#include "btm.h"
#include "gap_le_if.h"
#include "gap/gap_le.h"
#include "log.h"
#include "securec.h"

namespace {

/* Typed constants use UPPER_SNAKE_CASE per the coding style guide. */
constexpr uint8_t ADVERTISER_ID_INVALID = 0xFF;
/* Retired watchdog alarms kept before sweeping the oldest; the newest entry
 * may still be the executing callback's own alarm and is never the sweep victim. */
constexpr size_t RETIRED_ALARMS_MAX = 8;
constexpr uint16_t LEGACY_EVENT_BIT = 0x0010;
constexpr uint16_t CONNECTABLE_EVENT_BIT = 0x0001;
constexpr uint16_t SCANNABLE_EVENT_BIT = 0x0002;
constexpr uint8_t GAP_ADV_DATA_OP_COMPLETE = 0x03;
/* LE advertising duration is coded in 10 ms units (Vol 4, Part E, 7.8.53). */
constexpr uint64_t ADV_DURATION_SEC_TO_10MS = 100;
constexpr uint8_t GAP_ADV_FRAG_PREF_COMPLETE = GAP_CONTROLLER_SHOULD_NOT_FRAGMENT;
constexpr uint8_t DEFAULT_TX_POWER = 0x7F;
/* A released handle is kept reserved until its terminated/remove-complete event
 * arrives. If a controller fails to deliver that event, a bounded watchdog
 * releases it so the handle pool cannot be permanently exhausted (D-13/D-14). */
constexpr uint64_t ADV_DRAIN_TIMEOUT_MS = 2000;
/* HCI LE advertising duration is expressed in 10 ms units. */
constexpr uint64_t ADV_DURATION_UNIT_MS = 10;

struct DrainTimeoutContext {
    class BtifBleAdvertiserImpl *owner = nullptr;
    uint8_t advertiserId = ADVERTISER_ID_INVALID;
    uint32_t generation = 0;
};

/* Same shape as DrainTimeoutContext: a bounded host-side expiry for legacy
 * advertising, which has no controller-side termination event. */
struct AdvTimeoutContext {
    class BtifBleAdvertiserImpl *owner = nullptr;
    uint8_t advertiserId = ADVERTISER_ID_INVALID;
    uint32_t generation = 0;
};

/* Framework advertiser ids are handed out in [ADVERTISER_ID_MIN, ADVERTISER_ID_MAX].
 * The upper bound matches the extended-advertising handle space (0x00-0xEF) so a
 * framework advertiser id maps 1:1 onto a GAP advertising set handle. */
constexpr uint8_t ADVERTISER_ID_MIN = 0x01;
constexpr uint8_t ADVERTISER_ID_MAX = GAP_LE_ADV_HANDLE_MAX;
/* HCI 7.8.54 Advertising_Data_Length domain: 0-251, other values reserved;
 * one HCI command cannot carry more, larger payloads need fragmentation. */
constexpr uint16_t ADV_DATA_SINGLE_CMD_MAX = 251;

struct AdvertiserRecord {
    uint8_t advertiserId = ADVERTISER_ID_INVALID;
    bool registered = false;
    bool extended = false;
    bool started = false;
    /* Generation is bumped on every (re)allocation. A late command or
     * callback carrying an older generation is discarded (OCR-35). */
    uint32_t generation = 0;
    /* Applied stages drive reverse-order rollback on failure (OCR-34). */
    bool paramsApplied = false;
    bool dataApplied = false;
    bool periodicApplied = false;
    bool periodicDataApplied = false;
    bool periodicEnabled = false;
    bool enabled = false;
    /* Draining: handle was released but a termination event may still be in
     * flight; keep it reserved so a late event cannot hit a recycled set. */
    bool draining = false;
    /* S26: extended-start registration report is deferred to the param-set
     * completion, which carries the controller-selected power. */
    bool startReportPending = false;
    BleAdvertiserInterface::IdTxPowerStatusCallback startRegisterCb = nullptr;
    /* removePending: Remove Advertising Set command sent, waiting for the
     * controller Command Complete before the handle may be recycled. */
    bool removePending = false;
    uint16_t duration = 0;
    uint8_t maxExtAdvEvents = 0;
    /* S25 conservative tier: per-set Advertising SID for the extended path; filled
     * through BtifBleAdvertiserSetAdvertisingSid until the framework params carry
     * the field. Default 0 = historical behavior. */
    uint8_t advertisingSid = 0;
    AdvertiseParameters params = {};
    std::vector<uint8_t> advData;
    std::vector<uint8_t> scanRsp;
    PeriodicAdvertisingParameters periodicParams = {};
    std::vector<uint8_t> periodicData;
    BleAdvertiserInterface::StatusCallback timeoutCb;
    BleAdvertiserInterface::IdStatusCallback idTimeoutCb;
};

struct PendingParamCallback {
    uint8_t advertiserId = ADVERTISER_ID_INVALID;
    uint32_t generation = 0;
    BleAdvertiserInterface::ParametersCallback callback;
};

struct DrainAlarm {
    Alarm *alarm = nullptr;
    DrainTimeoutContext *context = nullptr;
};

struct LegacyTimeoutAlarm {
    Alarm *alarm = nullptr;
    AdvTimeoutContext *context = nullptr;
};

class BtifBleAdvertiserImpl : public BleAdvertiserInterface {
public:
    BtifBleAdvertiserImpl() = default;
    ~BtifBleAdvertiserImpl() override
    {
        if (routerRegistered_.load(std::memory_order_acquire)) {
            (void)GAPIF_DeregisterExAdvRouterCallback();
        }
        std::lock_guard<std::mutex> lock(lock_);
        for (auto &entry : drainAlarms_) {
            if (entry.second.alarm != nullptr) {
                AlarmCancel(entry.second.alarm);
                AlarmDelete(entry.second.alarm);
            }
            delete entry.second.context;
        }
        drainAlarms_.clear();
        for (auto &entry : legacyTimeoutAlarms_) {
            if (entry.second.alarm != nullptr) {
                AlarmCancel(entry.second.alarm);
                AlarmDelete(entry.second.alarm);
            }
            delete entry.second.context;
        }
        legacyTimeoutAlarms_.clear();
        for (auto *alarm : retiredAlarms_) {
            AlarmDelete(alarm);
        }
        retiredAlarms_.clear();
    }

    void RegisterAdvertiser(IdStatusCallback cb) override
    {
        EnsureRouterRegistered();
        uint8_t id = AllocateAdvertiserId();
        HILOGI("BtifBleAdvertiserImpl::RegisterAdvertiser: id=%{public}u", id);
        if (cb) {
            cb(id, (id == ADVERTISER_ID_INVALID) ? BT_STATUS_FAIL : BT_STATUS_SUCCESS);
        }
    }
    void GetOwnAddress(uint8_t advertiserId, GetAddressCallback cb) override
    {
        if (cb) {
            RawAddress addr = {};
            AdvertiserRecord record;
            uint32_t generation = 0;
            if (FindRecord(advertiserId, record, generation)) {
                /* S24 conservative tier: answer with the address family the local
                 * device actually transmits with (same source the connect path
                 * uses), so the reply matches what a peer observes. The callback
                 * signature stays type-less; a read failure keeps the historical
                 * all-zero answer so the contract holds (controller init pending). */
                BtAddr localAddr = {};
                int ret = BT_OPERATION_FAILED;
                if (BTM_GetOwnAddressType() == OWN_ADDRESS_TYPE_RANDOM) {
                    ret = BTM_GetLeRandomAddress(&localAddr);
                } else {
                    ret = BTM_GetLocalAddr(&localAddr);
                }
                if (ret == BT_SUCCESS) {
                    addr = RawAddress(localAddr.addr);
                }
            }
            /* Unknown advertiserId also lands on the all-zero answer: the callback
             * carries no status, so the zero address is the failure shape. */
            cb(0x00 /* BLE_ADDR_PUBLIC */, addr);
        }
    }
    /* S25 conservative tier: record the per-set Advertising SID until the
     * framework params carry the field; ApplyParameters clamps it into the
     * 4-bit range at the extended path. */
    uint8_t SetAdvertisingSid(uint8_t advertiserId, uint8_t advertisingSid)
    {
        AdvertiserRecord record;
        uint32_t generation = 0;
        if (!FindRecord(advertiserId, record, generation)) {
            return BT_STATUS_PARM_INVALID;
        }
        record.advertisingSid = advertisingSid;
        return CommitRecord(advertiserId, generation, record) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
    }

    void SetParameters(uint8_t advertiserId, AdvertiseParameters params,
                       ParametersCallback cb) override
    {
        EnsureRouterRegistered();
        uint8_t status = BT_STATUS_SUCCESS;
        AdvertiserRecord record;
        uint32_t generation = 0;
        bool deferred = false;
        if (!IsValidTxPower(params.tx_power)) {
            HILOGE("BtifBleAdvertiserImpl::SetParameters: invalid tx_power=%{public}d", params.tx_power);
            status = BT_STATUS_FAIL;
        } else if (!FindRecord(advertiserId, record, generation)) {
            HILOGE("BtifBleAdvertiserImpl::SetParameters: unknown id=%{public}u", advertiserId);
            status = BT_STATUS_FAIL;
        } else {
            record.params = params;
            record.extended = UsesExtendedCmd(record);
            /* Register the completion callback BEFORE sending the HCI command.
             * The GAP thread may deliver Set Param Complete before the command
             * call returns; registering afterwards loses the callback (D-09). */
            size_t pendingIndex = 0;
            if (record.extended && cb) {
                std::lock_guard<std::mutex> lock(lock_);
                pendingParamCallbacks_.push_back({advertiserId, generation, cb});
                pendingIndex = pendingParamCallbacks_.size() - 1;
                deferred = true;
            }
            status = ApplyParameters(record) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
            if (status != BT_STATUS_SUCCESS && deferred) {
                std::lock_guard<std::mutex> lock(lock_);
                /* Remove exactly the entry just enqueued: with consecutive
                 * SetParameters on the same advertiser, (id, generation) is
                 * not unique and erasing the first match loses the earlier
                 * callback while leaving this one to fire twice. */
                if (pendingIndex < pendingParamCallbacks_.size()) {
                    pendingParamCallbacks_.erase(pendingParamCallbacks_.begin() + pendingIndex);
                }
                deferred = false;
            }
            if (status == BT_STATUS_SUCCESS) {
                (void)CommitRecord(advertiserId, generation, record);
            }
        }
        HILOGI("BtifBleAdvertiserImpl::SetParameters: id=%{public}u status=%{public}u deferred=%{public}d",
            advertiserId, status, deferred ? 1 : 0);
        if (cb && !deferred) {
            cb(status, status == BT_STATUS_SUCCESS ? static_cast<int8_t>(DEFAULT_TX_POWER) : params.tx_power);
        }
    }
    void SetData(int advertiserId, bool setScanRsp, std::vector<uint8_t> data,
                 StatusCallback cb) override
    {
        uint8_t status = BT_STATUS_SUCCESS;
        AdvertiserRecord record;
        uint32_t generation = 0;
        if (!FindRecord(static_cast<uint8_t>(advertiserId), record, generation)) {
            HILOGE("BtifBleAdvertiserImpl::SetData: unknown id=%{public}d", advertiserId);
            status = BT_STATUS_FAIL;
        } else {
            if (setScanRsp) {
                record.scanRsp = data;
            } else {
                record.advData = data;
            }
            status = ApplyData(record, setScanRsp) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
            if (status == BT_STATUS_SUCCESS) {
                (void)CommitRecord(static_cast<uint8_t>(advertiserId), generation, record);
            }
        }
        HILOGI("BtifBleAdvertiserImpl::SetData: id=%{public}d rsp=%{public}d status=%{public}u",
            advertiserId, setScanRsp, status);
        if (cb) {
            cb(status);
        }
    }
    void Enable(uint8_t advertiserId, bool enable, StatusCallback cb,
                uint16_t duration, uint8_t maxExtAdvEvents,
                StatusCallback timeoutCb) override
    {
        EnsureRouterRegistered();
        uint8_t status = BT_STATUS_SUCCESS;
        AdvertiserRecord record;
        uint32_t generation = 0;
        if (!FindRecord(advertiserId, record, generation)) {
            HILOGE("BtifBleAdvertiserImpl::Enable: unknown id=%{public}u", advertiserId);
            status = BT_STATUS_FAIL;
        } else {
            if (enable) {
                record.duration = duration;
                record.maxExtAdvEvents = maxExtAdvEvents;
                record.timeoutCb = timeoutCb;
            }
            status = ApplyEnable(record, enable) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
            if (status == BT_STATUS_SUCCESS) {
                (void)CommitRecord(advertiserId, generation, record);
            }
        }
        HILOGI("BtifBleAdvertiserImpl::Enable: id=%{public}u enable=%{public}d status=%{public}u",
            advertiserId, enable, status);
        if (cb) {
            cb(status);
        }
        ForwardAdvertisingEnabled(advertiserId, enable, status);
    }
    void Unregister(uint8_t advertiserId) override
    {
        AdvertiserRecord record;
        uint32_t generation = 0;
        if (FindRecord(advertiserId, record, generation)) {
            RollbackAdvertiserSet(record);
            (void)CommitRecord(advertiserId, generation, record);
        }
        ReleaseAdvertiserId(advertiserId);
        HILOGI("BtifBleAdvertiserImpl::Unregister: id=%{public}u", advertiserId);
    }
    void StartAdvertising(uint8_t advertiserId, StatusCallback cb,
                          AdvertiseParameters params,
                          std::vector<uint8_t> advertiseData,
                          std::vector<uint8_t> scanResponseData,
                          int timeoutS, StatusCallback timeoutCb) override
    {
        EnsureRouterRegistered();
        uint8_t status = BT_STATUS_SUCCESS;
        AdvertiserRecord record;
        uint32_t generation = 0;
        if (!IsValidTxPower(params.tx_power)) {
            status = BT_STATUS_FAIL;
        } else if (!FindRecord(advertiserId, record, generation)) {
            HILOGE("BtifBleAdvertiserImpl::StartAdvertising: unknown id=%{public}u", advertiserId);
            status = BT_STATUS_FAIL;
        } else if (timeoutS < 0 || static_cast<uint64_t>(timeoutS) * ADV_DURATION_SEC_TO_10MS > UINT16_MAX) {
            HILOGE("BtifBleAdvertiserImpl::StartAdvertising: invalid timeoutS=%{public}d", timeoutS);
            status = BT_STATUS_FAIL;
        } else {
            record.params = params;
            record.extended = UsesExtendedCmd(record);
            record.advData = advertiseData;
            record.scanRsp = scanResponseData;
            record.started = false;
            record.duration = static_cast<uint16_t>(timeoutS * ADV_DURATION_SEC_TO_10MS); /* seconds -> 10ms units */
            record.timeoutCb = timeoutCb;

            if (!ApplyParameters(record)) {
                status = BT_STATUS_FAIL;
            } else if (!ApplyData(record, false) || !ApplyData(record, true)) {
                status = BT_STATUS_FAIL;
            } else if (!ApplyEnable(record, true)) {
                status = BT_STATUS_FAIL;
            } else {
                record.started = true;
            }
            if (status != BT_STATUS_SUCCESS) {
                RollbackAdvertiserSet(record);
            }
            (void)CommitRecord(advertiserId, generation, record);
        }
        HILOGI("BtifBleAdvertiserImpl::StartAdvertising: id=%{public}u status=%{public}u", advertiserId, status);
        if (cb) {
            cb(status);
        }
    }
    void StartAdvertisingSet(
        uint8_t clientId, int regId, IdTxPowerStatusCallback registerCb,
        AdvertiseParameters params, std::vector<uint8_t> advertiseData,
        std::vector<uint8_t> scanResponseData,
        PeriodicAdvertisingParameters periodicParams,
        std::vector<uint8_t> periodicData, uint16_t duration,
        uint8_t maxExtAdvEvents, IdStatusCallback timeoutCb) override
    {
        EnsureRouterRegistered();
        (void)clientId;
        (void)regId;
        uint8_t id = AllocateAdvertiserId();
        uint8_t status = BT_STATUS_SUCCESS;
        int8_t txPower = params.tx_power;
        bool registerCbReported = false;
        if (!IsValidTxPower(params.tx_power)) {
            status = BT_STATUS_FAIL;
            if (id != ADVERTISER_ID_INVALID) {
                ReleaseAdvertiserId(id);
            }
            id = ADVERTISER_ID_INVALID;
        } else if (id == ADVERTISER_ID_INVALID) {
            HILOGE("BtifBleAdvertiserImpl::StartAdvertisingSet: no free advertiser id");
            status = BT_STATUS_FAIL;
        } else {
            /* ExecuteAdvertisingSetStart owns the register report: failure and
             * legacy-success fire it synchronously; extended success defers it
             * to the param-set completion (controller-selected power, S26). */
            status = ExecuteAdvertisingSetStart(id, params, advertiseData, scanResponseData,
                periodicParams, periodicData, duration, maxExtAdvEvents, timeoutCb,
                registerCb, txPower);
            registerCbReported = true;
        }
        HILOGI("BtifBleAdvertiserImpl::StartAdvertisingSet: id=%{public}u status=%{public}u", id, status);
        if (registerCb && !registerCbReported) {
            registerCb(id, txPower, status);
        }
    }
    void SetPeriodicAdvertisingParameters(int advertiserId,
                                          PeriodicAdvertisingParameters parameters,
                                          StatusCallback cb) override
    {
        uint8_t status = BT_STATUS_SUCCESS;
        AdvertiserRecord record;
        uint32_t generation = 0;
        if (!FindRecord(static_cast<uint8_t>(advertiserId), record, generation)) {
            status = BT_STATUS_FAIL;
        } else {
            record.periodicParams = parameters;
            status = ApplyPeriodicParameters(record) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
            if (status == BT_STATUS_SUCCESS) {
                (void)CommitRecord(static_cast<uint8_t>(advertiserId), generation, record);
            }
        }
        HILOGI("BtifBleAdvertiserImpl::SetPeriodicAdvertisingParameters: id=%{public}d status=%{public}u",
            advertiserId, status);
        if (cb) {
            cb(status);
        }
    }
    void SetPeriodicAdvertisingData(int advertiserId, std::vector<uint8_t> data,
                                    StatusCallback cb) override
    {
        uint8_t status = BT_STATUS_SUCCESS;
        AdvertiserRecord record;
        uint32_t generation = 0;
        if (!FindRecord(static_cast<uint8_t>(advertiserId), record, generation)) {
            status = BT_STATUS_FAIL;
        } else {
            record.periodicData = data;
            status = ApplyPeriodicData(record) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
            if (status == BT_STATUS_SUCCESS) {
                (void)CommitRecord(static_cast<uint8_t>(advertiserId), generation, record);
            }
        }
        HILOGI("BtifBleAdvertiserImpl::SetPeriodicAdvertisingData: id=%{public}d status=%{public}u",
            advertiserId, status);
        if (cb) {
            cb(status);
        }
    }
    void SetPeriodicAdvertisingEnable(int advertiserId, bool enable,
                                      bool includeAdi, StatusCallback cb) override
    {
        (void)includeAdi;
        uint8_t status = BT_STATUS_SUCCESS;
        AdvertiserRecord record;
        uint32_t generation = 0;
        if (!FindRecord(static_cast<uint8_t>(advertiserId), record, generation)) {
            status = BT_STATUS_FAIL;
        } else {
            status = ApplyPeriodicEnable(record, enable) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
            if (status == BT_STATUS_SUCCESS) {
                (void)CommitRecord(static_cast<uint8_t>(advertiserId), generation, record);
            }
        }
        HILOGI("BtifBleAdvertiserImpl::SetPeriodicAdvertisingEnable: id=%{public}d enable=%{public}d "
            "status=%{public}u", advertiserId, enable, status);
        if (cb) {
            cb(status);
        }
    }
    void RegisterCallbacks(AdvertisingCallbacks* callbacks) override
    {
        std::lock_guard<std::mutex> lock(lock_);
        callbacks_ = callbacks;
        HILOGI("BtifBleAdvertiserImpl::RegisterCallbacks: %{public}p", callbacks);
    }

private:
    /* Cancel and remove the watchdog for a handle. Called with lock_ held from
     * the event paths, and from the alarm callback itself. */
    void CancelDrainWatchdog(uint8_t advertiserId)
    {
        std::lock_guard<std::mutex> lock(lock_);
        CancelDrainWatchdogLocked(advertiserId);
    }

    /* Retired alarms are cancelled before retirement, so any but the newest
     * (the possibly executing one) can go; cap the table across advertise cycles. */
    void SweepRetiredAlarmsLocked()
    {
        while (retiredAlarms_.size() > RETIRED_ALARMS_MAX) {
            AlarmDelete(retiredAlarms_.front());
            retiredAlarms_.erase(retiredAlarms_.begin());
        }
    }

    void CancelDrainWatchdogLocked(uint8_t advertiserId)
    {
        auto it = drainAlarms_.find(advertiserId);
        if (it == drainAlarms_.end()) {
            return;
        }
        if (it->second.alarm != nullptr) {
            AlarmCancel(it->second.alarm);
            /* Retire instead of delete: this may be called from the alarm's
             * own callback, where AlarmDelete would free the running alarm. */
            retiredAlarms_.push_back(it->second.alarm);
            SweepRetiredAlarmsLocked();
        }
        delete it->second.context;
        drainAlarms_.erase(it);
    }

    static void OnDrainTimeout(void *parameter)
    {
        DrainTimeoutContext *context = static_cast<DrainTimeoutContext *>(parameter);
        if (context == nullptr || context->owner == nullptr) {
            return;
        }
        BtifBleAdvertiserImpl *self = context->owner;
        uint8_t id = context->advertiserId;
        uint32_t generation = context->generation;
        std::vector<ParametersCallback> toFail;
        {
            std::lock_guard<std::mutex> lock(self->lock_);
            auto record = self->records_.find(id);
            /* Only release if the handle is still the same (draining/removing)
             * generation; a recycled handle with a new generation is untouched. */
            if (record == self->records_.end() || record->second.generation != generation ||
                (!record->second.draining && !record->second.removePending)) {
                return;
            }
            /* The generation guards above stay first: taking the pending params
             * only after them guarantees every taken callback is delivered
             * below, never orphaned by an early return (D-13/D-14 contract). */
            self->TakePendingParamsLocked(id, toFail);
            HILOGW("OnDrainTimeout: force release handle=%{public}u gen=%{public}u", id, generation);
            record->second = AdvertiserRecord();
            record->second.registered = false;
            self->CancelDrainWatchdogLocked(id);
        }
        /* Never invoke application callbacks under lock_; the consumer
         * re-enters the advertiser state machine. */
        for (auto &cb : toFail) {
            PostToAppThread([cb]() { cb(BT_STATUS_FAIL, static_cast<int8_t>(DEFAULT_TX_POWER)); });
        }
    }

    /* Bounded watchdog for a reserved (draining/removing) handle. */
    void ArmDrainWatchdog(uint8_t advertiserId, uint32_t generation)
    {
        std::lock_guard<std::mutex> lock(lock_);
        if (drainAlarms_.find(advertiserId) != drainAlarms_.end()) {
            return; /* already armed */
        }
        Alarm *alarm = AlarmCreate("advDrain", false);
        if (alarm == nullptr) {
            HILOGE("ArmDrainWatchdog: create alarm failed");
            return;
        }
        auto *context = new DrainTimeoutContext{this, advertiserId, generation};
        if (AlarmSet(alarm, ADV_DRAIN_TIMEOUT_MS, &BtifBleAdvertiserImpl::OnDrainTimeout, context) != 0) {
            HILOGE("ArmDrainWatchdog: set alarm failed");
            AlarmDelete(alarm);
            delete context;
            return;
        }
        drainAlarms_[advertiserId] = {alarm, context};
    }

    /* Cancel the legacy timeout alarm. Call with lock_ held; safe from the
     * alarm's own callback (retire instead of delete, same as the drain path). */
    void CancelLegacyTimeoutLocked(uint8_t advertiserId)
    {
        auto it = legacyTimeoutAlarms_.find(advertiserId);
        if (it == legacyTimeoutAlarms_.end()) {
            return;
        }
        if (it->second.alarm != nullptr) {
            AlarmCancel(it->second.alarm);
            retiredAlarms_.push_back(it->second.alarm);
            SweepRetiredAlarmsLocked();
        }
        delete it->second.context;
        legacyTimeoutAlarms_.erase(it);
    }

    void CancelLegacyTimeout(uint8_t advertiserId)
    {
        std::lock_guard<std::mutex> lock(lock_);
        CancelLegacyTimeoutLocked(advertiserId);
    }

    /* Host-side duration expiry for legacy advertising: no extended terminate
     * event exists, so the advertisement must be stopped here and the recorded
     * timeout callback delivered, mirroring the extended path. */
    void ArmLegacyTimeout(uint8_t advertiserId, uint32_t generation, uint16_t duration)
    {
        std::lock_guard<std::mutex> lock(lock_);
        CancelLegacyTimeoutLocked(advertiserId);
        Alarm *alarm = AlarmCreate("advTimeout", false);
        if (alarm == nullptr) {
            HILOGE("ArmLegacyTimeout: create alarm failed");
            return;
        }
        auto *context = new AdvTimeoutContext{this, advertiserId, generation};
        uint64_t delayMs = static_cast<uint64_t>(duration) * ADV_DURATION_UNIT_MS;
        if (AlarmSet(alarm, delayMs, &BtifBleAdvertiserImpl::OnLegacyTimeout, context) != 0) {
            HILOGE("ArmLegacyTimeout: set alarm failed");
            AlarmDelete(alarm);
            delete context;
            return;
        }
        legacyTimeoutAlarms_[advertiserId] = {alarm, context};
    }

    static void OnLegacyTimeout(void *parameter)
    {
        AdvTimeoutContext *context = static_cast<AdvTimeoutContext *>(parameter);
        if (context == nullptr || context->owner == nullptr) {
            return;
        }
        context->owner->HandleLegacyTimeout(context->advertiserId, context->generation);
    }

    void HandleLegacyTimeout(uint8_t advertiserId, uint32_t generation)
    {
        StatusCallback timeoutCb;
        AdvertiserRecord record;
        {
            std::lock_guard<std::mutex> lock(lock_);
            auto it = records_.find(advertiserId);
            if (it == records_.end() || it->second.generation != generation ||
                !it->second.registered || !it->second.started) {
                /* Recycled or already stopped: drop only our own alarm, a
                 * re-armed entry for a newer generation stays live. */
                auto alarmIt = legacyTimeoutAlarms_.find(advertiserId);
                if (alarmIt != legacyTimeoutAlarms_.end() && alarmIt->second.context != nullptr &&
                    alarmIt->second.context->generation == generation) {
                    CancelLegacyTimeoutLocked(advertiserId);
                }
                return;
            }
            record = it->second;
            timeoutCb = std::move(it->second.timeoutCb);
            it->second.timeoutCb = nullptr;
            CancelLegacyTimeoutLocked(advertiserId);
        }
        {
            std::lock_guard<std::mutex> lock(lock_);
            auto it = records_.find(advertiserId);
            if (it == records_.end() || it->second.generation != generation ||
                it->second.timeoutCb != nullptr) {
                /* Recycled or re-enabled in the gap (a re-arm refills timeoutCb):
                 * tearing the controller-side advertisement down now would kill
                 * the fresh one, so drop this stale timeout without a callback. */
                return;
            }
        }
        (void)ApplyEnable(record, false);
        {
            std::lock_guard<std::mutex> lock(lock_);
            auto it = records_.find(advertiserId);
            if (it != records_.end() && it->second.generation == generation) {
                it->second.enabled = false;
                it->second.started = false;
            }
        }
        if (timeoutCb) {
            PostToAppThread([timeoutCb]() { timeoutCb(BT_STATUS_SUCCESS); });
        }
    }

    /* HCI Command Complete error codes are not bt_status_t values. Map before
     * handing them to the framework callback (D-11). */
    static uint8_t MapHciStatusToBtStatus(uint8_t hciStatus)
    {
        switch (hciStatus) {
            case 0x00: /* HCI_SUCCESS */
                return BT_STATUS_SUCCESS;
            case 0x0C: /* Command Disallowed */
            case 0x11: /* Invalid HCI Command Parameters */
            case 0x42: /* Unknown Advertising Set */
                return BT_STATUS_PARM_INVALID;
            default:
                return BT_STATUS_FAIL;
        }
    }

    /* Framework callbacks must run on the callback/JNI lane, never on the GAP
     * event thread (ble_advertiser.h contract; D-12). */
    static void PostToAppThread(std::function<void()> task)
    {
        if (!bluetooth::btif::TaskScheduler::Post(
            bluetooth::btif::BtifTaskLane::CALLBACK, std::move(task))) {
            HILOGW("PostToAppThread: callback lane unavailable");
        }
    }

    static void OnSetParamResult(uint8_t status, uint8_t advHandle, uint8_t selectTxPower, void *context)
    {
        auto *self = static_cast<BtifBleAdvertiserImpl *>(context);
        if (self != nullptr) {
            self->HandleSetParamResult(status, advHandle, selectTxPower);
        }
    }

    static void OnAdvSetTerminated(uint8_t status, uint8_t advHandle, uint16_t connectionHandle,
        uint8_t completedNumber, void *context)
    {
        (void)connectionHandle;
        (void)completedNumber;
        auto *self = static_cast<BtifBleAdvertiserImpl *>(context);
        if (self != nullptr) {
            self->HandleAdvSetTerminated(status, advHandle);
        }
    }

    static void OnAdvSetRemoved(uint8_t status, uint8_t advHandle, void *context)
    {
        auto *self = static_cast<BtifBleAdvertiserImpl *>(context);
        if (self != nullptr) {
            self->HandleAdvSetRemoved(status, advHandle);
        }
    }

    void HandleSetParamResult(uint8_t status, uint8_t advHandle, uint8_t selectTxPower)
    {
        PendingParamCallback pending = {};
        AdvertiserRecord record;
        uint32_t currentGeneration = 0;
        bool startReportPending = false;
        BleAdvertiserInterface::IdTxPowerStatusCallback startCb = nullptr;
        {
            std::lock_guard<std::mutex> lock(lock_);
            for (auto it = pendingParamCallbacks_.begin(); it != pendingParamCallbacks_.end(); ++it) {
                if (it->advertiserId == advHandle) {
                    pending = *it;
                    pendingParamCallbacks_.erase(it);
                    break;
                }
            }
            auto it = records_.find(advHandle);
            if (it != records_.end()) {
                record = it->second;
                currentGeneration = it->second.generation;
                /* S26: consume a pending extended-start registration report;
                 * the completion carries the controller-selected power. */
                if (it->second.startReportPending) {
                    startReportPending = true;
                    startCb = std::move(it->second.startRegisterCb);
                    it->second.startReportPending = false;
                    it->second.startRegisterCb = nullptr;
                }
            }
        }
        if (startReportPending) {
            bool stale = !record.registered;
            uint8_t result = stale ? BT_STATUS_FAIL : MapHciStatusToBtStatus(status);
            int8_t power = stale ? static_cast<int8_t>(DEFAULT_TX_POWER)
                                 : static_cast<int8_t>(selectTxPower);
            HILOGI("HandleSetParamResult: start report handle=%{public}u status=%{public}u "
                "power=%{public}d stale=%{public}d", advHandle, result, power, stale ? 1 : 0);
            IdTxPowerStatusCallback cb = std::move(startCb);
            PostToAppThread([cb, advHandle, result, power]() { cb(advHandle, power, result); });
        }
        if (pending.callback) {
            bool stale = !record.registered || currentGeneration != pending.generation;
            uint8_t result = stale ? BT_STATUS_FAIL : MapHciStatusToBtStatus(status);
            int8_t power = stale ? static_cast<int8_t>(DEFAULT_TX_POWER)
                                 : static_cast<int8_t>(selectTxPower);
            HILOGI("HandleSetParamResult: handle=%{public}u status=%{public}u power=%{public}d stale=%{public}d",
                advHandle, result, power, stale ? 1 : 0);
            ParametersCallback cb = std::move(pending.callback);
            PostToAppThread([cb, result, power]() { cb(result, power); });
        }
    }

    void HandleAdvSetTerminated(uint8_t status, uint8_t advHandle)
    {
        /* 0x3C (duration) / 0x43 (event limit) are "advertising expired";
         * status 0 is a connection and must not fire the timeout callback. */
        const bool expired = (status == 0x3C || status == 0x43);
        StatusCallback timeoutCb;
        IdStatusCallback idTimeoutCb;
        {
            std::lock_guard<std::mutex> lock(lock_);
            auto it = records_.find(advHandle);
            if (it == records_.end()) {
                return;
            }
            /* Consume the event for a draining (released) handle so a late
             * event cannot hit a recycled set (D-13). */
            if (it->second.draining) {
                it->second.draining = false;
                /* Keep the watchdog armed while removePending is still set:
                 * the remove-complete may never arrive, and cancelling here
                 * would leave the handle reserved forever. */
                if (!it->second.removePending) {
                    CancelDrainWatchdogLocked(advHandle);
                }
                return;
            }
            if (!it->second.registered || !it->second.enabled || !expired) {
                return;
            }
            timeoutCb = std::move(it->second.timeoutCb);
            idTimeoutCb = std::move(it->second.idTimeoutCb);
            it->second.timeoutCb = nullptr;
            it->second.idTimeoutCb = nullptr;
            it->second.enabled = false;
            it->second.started = false;
        }
        if (timeoutCb || idTimeoutCb) {
            PostToAppThread([timeoutCb, idTimeoutCb, advHandle]() {
                if (timeoutCb) {
                    timeoutCb(BT_STATUS_SUCCESS);
                }
                if (idTimeoutCb) {
                    idTimeoutCb(advHandle, BT_STATUS_SUCCESS);
                }
            });
        }
    }

    /* Controller confirmed set removal: this is the only safe point to recycle
     * the advertising handle (D-14). */
    void HandleAdvSetRemoved(uint8_t status, uint8_t advHandle)
    {
        std::vector<ParametersCallback> toFail;
        {
            std::lock_guard<std::mutex> lock(lock_);
            auto it = records_.find(advHandle);
            if (it == records_.end() || !it->second.removePending) {
                return;
            }
            it->second.removePending = false;
            if (status == 0x00) {
                /* Success: release for reuse and stop the fallback watchdog. */
                CancelDrainWatchdogLocked(advHandle);
                TakePendingParamsLocked(advHandle, toFail);
                it->second = AdvertiserRecord();
                it->second.registered = false;
            } else {
                /* Failure: the controller still owns this set. Keep the handle
                 * reserved (draining) so it is never recycled with stale config,
                 * and report the failure to any registered callback. */
                HILOGW("HandleAdvSetRemoved: remove failed status=%{public}u handle=%{public}u", status, advHandle);
                it->second.draining = true;
                it->second.registered = false;
                if (it->second.timeoutCb) {
                    StatusCallback cb = std::move(it->second.timeoutCb);
                    it->second.timeoutCb = nullptr;
                    PostToAppThread([cb]() { cb(BT_STATUS_FAIL); });
                }
            }
        }
        for (auto &cb : toFail) {
            PostToAppThread([cb]() { cb(BT_STATUS_FAIL, static_cast<int8_t>(DEFAULT_TX_POWER)); });
        }
    }

    void EnsureRouterRegistered()
    {
        if (routerRegistered_.load(std::memory_order_acquire)) {
            return;
        }
        std::lock_guard<std::mutex> lock(lock_);
        if (routerRegistered_.load(std::memory_order_relaxed)) {
            return;
        }
        GapExAdvRouterCallback router = {};
        router.exAdvSetParamResult = &BtifBleAdvertiserImpl::OnSetParamResult;
        router.exAdvTerminatedAdvSet = &BtifBleAdvertiserImpl::OnAdvSetTerminated;
        router.exAdvRemoveHandleResult = &BtifBleAdvertiserImpl::OnAdvSetRemoved;
        int ret = GAPIF_RegisterExAdvRouterCallback(&router, this);
        routerRegistered_.store(ret == BT_SUCCESS, std::memory_order_release);
        HILOGI("EnsureRouterRegistered: ret=%{public}d", ret);
    }

    static bool IsLegacyProperties(uint16_t eventProperties)
    {
        return (eventProperties & LEGACY_EVENT_BIT) != 0;
    }

    // A controller that supports LE Extended Advertising must be driven only via the
    // extended command set; legacy-advertising apps are expressed with the UseLegacyPDU
    // bit (0x10). Legacy commands are used only on controllers without extended support,
    // so the two command sets are never mixed in one power cycle (Core spec Vol2 PartE).
    static bool UsesExtendedCmd(const AdvertiserRecord &record)
    {
        if (BTM_IsControllerSupportLeExtendedAdvertising()) {
            return true;
        }
        return !IsLegacyProperties(record.params.advertising_event_properties);
    }

    static bool MapAdvType(uint16_t eventProperties, uint8_t &advType)
    {
        const bool legacy = IsLegacyProperties(eventProperties);
        const uint16_t properties = eventProperties & ~LEGACY_EVENT_BIT;
        /* Core v6.0 Vol 4 Part E 7.8.5: CONNECTABLE and SCANNABLE are
         * mutually exclusive for extended advertising. Do not silently map an
         * illegal extended combination to a valid legacy type. */
        if (!legacy && (properties & CONNECTABLE_EVENT_BIT) != 0 &&
            (properties & SCANNABLE_EVENT_BIT) != 0) {
            return false;
        }
        switch (properties) {
            case CONNECTABLE_EVENT_BIT:
            case CONNECTABLE_EVENT_BIT | SCANNABLE_EVENT_BIT:
                advType = GAP_ADV_TYPE_CONN_UNDIR;
                return true;
            case SCANNABLE_EVENT_BIT:
                advType = GAP_ADV_TYPE_SCAN_UNDIR;
                return true;
            case 0x0000:
                advType = GAP_ADV_TYPE_NON_CONN_UNDIR;
                return true;
            default:
                return false;
        }
    }

    /* Snapshot under the lock; callers work on a copy and commit it back with
     * the generation, so no raw pointer escapes the critical section. */
    bool FindRecord(uint8_t advertiserId, AdvertiserRecord &out, uint32_t &generation)
    {
        std::lock_guard<std::mutex> lock(lock_);
        auto it = records_.find(advertiserId);
        if (it == records_.end() || !it->second.registered) {
            return false;
        }
        out = it->second;
        generation = it->second.generation;
        return true;
    }

    bool CommitRecord(uint8_t advertiserId, uint32_t generation, const AdvertiserRecord &record)
    {
        std::lock_guard<std::mutex> lock(lock_);
        auto it = records_.find(advertiserId);
        if (it == records_.end() || !it->second.registered || it->second.generation != generation) {
            return false;
        }
        it->second = record;
        it->second.generation = generation;
        return true;
    }

    uint8_t AllocateAdvertiserId()
    {
        std::lock_guard<std::mutex> lock(lock_);
        for (uint8_t id = ADVERTISER_ID_MIN; id <= ADVERTISER_ID_MAX; id++) {
            auto it = records_.find(id);
            /* A draining/removing handle stays reserved until its in-flight
             * event arrives; otherwise a late event would hit a new set. */
            bool reserved = (it != records_.end() && (it->second.draining || it->second.removePending));
            if (!reserved && (it == records_.end() || !it->second.registered)) {
                AdvertiserRecord &record = records_[id];
                record = AdvertiserRecord();
                record.advertiserId = id;
                record.registered = true;
                record.generation = ++nextGeneration_;
                return id;
            }
        }
        return ADVERTISER_ID_INVALID;
    }

    void TakePendingParamsLocked(uint8_t advertiserId, std::vector<ParametersCallback> &toFail)
    {
        for (auto it = pendingParamCallbacks_.begin(); it != pendingParamCallbacks_.end();) {
            if (it->advertiserId != advertiserId) {
                ++it;
                continue;
            }
            if (it->callback) {
                toFail.push_back(std::move(it->callback));
            }
            it = pendingParamCallbacks_.erase(it);
        }
    }

    void ReleaseAdvertiserId(uint8_t advertiserId)
    {
        std::vector<ParametersCallback> toFail;
        bool waitRemoveComplete = false;
        uint32_t reservedGeneration = 0;
        {
            std::lock_guard<std::mutex> lock(lock_);
            TakePendingParamsLocked(advertiserId, toFail);
            auto it = records_.find(advertiserId);
            if (it != records_.end()) {
                waitRemoveComplete = it->second.removePending;
                if (waitRemoveComplete) {
                    /* Keep the handle reserved. A late terminated event or the
                     * remove-complete callback will consume it (D-13/D-14). */
                    it->second.draining = true;
                    it->second.registered = false;
                    it->second.timeoutCb = nullptr;
                    it->second.idTimeoutCb = nullptr;
                    /* A deferred start report (S26) must not fire after release. */
                    it->second.startReportPending = false;
                    it->second.startRegisterCb = nullptr;
                    reservedGeneration = it->second.generation;
                } else {
                    it->second = AdvertiserRecord();
                    it->second.registered = false;
                }
            }
        }
        if (waitRemoveComplete) {
            ArmDrainWatchdog(advertiserId, reservedGeneration);
        }
        /* Never invoke application callbacks under lock_; the consumer
         * re-enters the advertiser state machine. */
        for (auto &cb : toFail) {
            PostToAppThread([cb]() { cb(BT_STATUS_FAIL, static_cast<int8_t>(DEFAULT_TX_POWER)); });
        }
    }

    static bool IsValidTxPower(int8_t txPower)
    {
        /* Core 7.8.5: 0x7F means "no preference"; otherwise -127..+20 dBm. */
        return txPower == static_cast<int8_t>(DEFAULT_TX_POWER) || (txPower >= -127 && txPower <= 20);
    }

    /* Reverse-order teardown of whatever stages succeeded. GAP has no
     * "remove data/params" command, so disabling is the strongest available
     * rollback before the handle is released (OCR-34). */
    void RollbackAdvertiserSet(AdvertiserRecord &record)
    {
        if (record.periodicEnabled) {
            (void)ApplyPeriodicEnable(record, false);
            record.periodicEnabled = false;
        }
        if (record.enabled) {
            (void)ApplyEnable(record, false);
            record.enabled = false;
        }
        if (record.extended && record.paramsApplied) {
            /* Mark removePending BEFORE sending: the controller may deliver
             * Command Complete before GAPIF returns, and a late marker would
             * make HandleAdvSetRemoved drop the event and leak the handle. */
            uint32_t reservedGeneration = 0;
            {
                std::lock_guard<std::mutex> lock(lock_);
                auto it = records_.find(record.advertiserId);
                if (it != records_.end()) {
                    it->second.removePending = true;
                    it->second.draining = true;
                    reservedGeneration = it->second.generation;
                }
            }
            /* Bounded fallback: release this handle even if the controller
             * never reports remove-complete (D-14). */
            ArmDrainWatchdog(record.advertiserId, reservedGeneration);
            int ret = GAPIF_LeExAdvRemoveSet(record.advertiserId);
            record.removePending = (ret == BT_SUCCESS);
            record.draining = (ret == BT_SUCCESS);
            if (ret != BT_SUCCESS) {
                std::lock_guard<std::mutex> lock(lock_);
                auto it = records_.find(record.advertiserId);
                if (it != records_.end()) {
                    it->second.removePending = false;
                    it->second.draining = false;
                }
                /* Command was not sent; no complete will arrive, so the
                 * watchdog is unnecessary. */
                CancelDrainWatchdogLocked(record.advertiserId);
            }
        }
        record.dataApplied = false;
        record.periodicApplied = false;
        record.periodicDataApplied = false;
        record.paramsApplied = false;
    }

    /* Drive the params/data/periodic/enable stages of a fresh advertising set
     * and commit it; on failure roll back, release the id and report INVALID. */
    uint8_t ExecuteAdvertisingSetStart(uint8_t &id, AdvertiseParameters params,
        std::vector<uint8_t> advertiseData, std::vector<uint8_t> scanResponseData,
        PeriodicAdvertisingParameters periodicParams, std::vector<uint8_t> periodicData,
        uint16_t duration, uint8_t maxExtAdvEvents, IdStatusCallback timeoutCb,
        IdTxPowerStatusCallback registerCb, int8_t requestedTxPower)
    {
        uint8_t status = BT_STATUS_SUCCESS;
        AdvertiserRecord record;
        uint32_t generation = 0;
        (void)FindRecord(id, record, generation);
        record.params = params;
        record.extended = UsesExtendedCmd(record);
        record.advData = advertiseData;
        record.scanRsp = scanResponseData;
        record.periodicParams = periodicParams;
        record.periodicData = periodicData;
        record.duration = duration;
        record.maxExtAdvEvents = maxExtAdvEvents;
        record.started = false;
        record.idTimeoutCb = timeoutCb;

        if (!ApplyParameters(record)) {
            status = BT_STATUS_FAIL;
        } else if (!ApplyData(record, false) || !ApplyData(record, true)) {
            status = BT_STATUS_FAIL;
        } else if (periodicParams.enable && (!ApplyPeriodicParameters(record) || !ApplyPeriodicData(record))) {
            status = BT_STATUS_FAIL;
        } else if (!ApplyEnable(record, true)) {
            status = BT_STATUS_FAIL;
        } else {
            record.started = true;
        }
        if (status != BT_STATUS_SUCCESS) {
            RollbackAdvertiserSet(record);
            /* Commit rollback state (removePending) before release so the
             * handle stays reserved until remove-complete arrives. */
            (void)CommitRecord(id, generation, record);
            ReleaseAdvertiserId(id);
            id = ADVERTISER_ID_INVALID;
            if (registerCb) {
                registerCb(id, requestedTxPower, BT_STATUS_FAIL);
            }
        } else {
            if (UsesExtendedCmd(record)) {
                /* Extended: the registration report waits for the param-set
                 * completion, which carries the controller-selected power
                 * (S26); the interface contract wants "when the set is
                 * advertising", not the enqueue moment. */
                record.startReportPending = true;
                record.startRegisterCb = registerCb;
            } else if (registerCb) {
                registerCb(id, requestedTxPower, BT_STATUS_SUCCESS);
            }
            (void)CommitRecord(id, generation, record);
        }
        return status;
    }

    bool ApplyParameters(AdvertiserRecord &record)
    {
        int ret;
        if (UsesExtendedCmd(record)) {
            GapLeExAdvParam advExParam = {};
            advExParam.advIntervalMin = record.params.min_interval;
            advExParam.advIntervalMax = record.params.max_interval;
            advExParam.advChannelMap = record.params.channel_map;
            advExParam.advFilterPolicy = GAP_ADVERTISING_NOT_USE_WL;
            advExParam.peerAddr = nullptr;
            // Legacy PDUs are sent on the primary advertising channel and require 1M PHY.
            advExParam.primaryAdvPhy = IsLegacyProperties(record.params.advertising_event_properties)
                ? GAP_LE_PHY_1M
                : record.params.primary_advertising_phy;
            advExParam.secondaryAdvMaxSkip = 0;
            advExParam.secondaryAdvPhy = IsLegacyProperties(record.params.advertising_event_properties)
                ? GAP_LE_PHY_1M
                : record.params.secondary_advertising_phy;
            advExParam.advSid = BleAdvertiserClampAdvertisingSid(record.advertisingSid);
            advExParam.scanRequestNotifyEnable = record.params.scan_request_notification_enable;
            // Pass full event properties through: the controller derives the PDU type from
            // the UseLegacyPDU bit (Vol2 PartE Table 7.2), so legacy 0x10/0x12/0x13 survive.
            ret = GAPIF_LeExAdvSetParam(record.advertiserId, record.params.advertising_event_properties,
                static_cast<uint8_t>(record.params.tx_power), advExParam);
        } else {
            if (HasActiveLegacyExcept(record)) {
                HILOGE("BtifBleAdvertiserImpl::ApplyParameters: legacy adv already active");
                return false;
            }
            GapLeAdvParam advParam = {};
            advParam.advIntervalMin = static_cast<uint16_t>(record.params.min_interval);
            advParam.advIntervalMax = static_cast<uint16_t>(record.params.max_interval);
            advParam.advChannelMap = record.params.channel_map;
            advParam.advFilterPolicy = GAP_ADVERTISING_NOT_USE_WL;
            BtAddr emptyPeerAddr = {};
            advParam.peerAddr = &emptyPeerAddr;
            uint8_t advType = GAP_ADV_TYPE_NON_CONN_UNDIR;
            if (!MapAdvType(record.params.advertising_event_properties, advType)) {
                HILOGW("%{public}s: invalid advertising properties 0x%{public}04x", __FUNCTION__,
                    record.params.advertising_event_properties);
                return false;
            }
            ret = GAPIF_LeAdvSetParam(advType, advParam);
        }
        if (ret == BT_SUCCESS) {
            record.paramsApplied = true;
        }
        return ret == BT_SUCCESS;
    }

    bool ApplyData(AdvertiserRecord &record, bool scanRsp)
    {
        int ret;
        const std::vector<uint8_t> &data = scanRsp ? record.scanRsp : record.advData;
        if (UsesExtendedCmd(record)) {
            uint16_t maxDataLen = GAP_ADVERTISING_DATA_LENGTH_MAX;
            if (!IsLegacyProperties(record.params.advertising_event_properties)) {
                uint16_t controllerMax = 0;
                (void)GAP_LeExAdvGetMaxDataLen(&controllerMax);
                /* 0 = capability not read yet; keep the pre-check 255 floor. */
                maxDataLen = controllerMax != 0 ? controllerMax : 0xFF;
                /* One HCI command's length field is 0-251 (reserved above):
                 * tighten the ceiling so the later uint8 length cast can never
                 * wrap; larger payloads stay rejected (fragmentation is a
                 * separate feature), not silently truncated. */
                if (maxDataLen > ADV_DATA_SINGLE_CMD_MAX) {
                    maxDataLen = ADV_DATA_SINGLE_CMD_MAX;
                }
            }
            /* Reject instead of truncating: a silent cut would hand the peer a
             * shortened payload while the framework believes the full value was sent. */
            if (data.size() > maxDataLen) {
                HILOGE("[ADV] data len=%{public}zu exceeds controller max %{public}u", data.size(), maxDataLen);
                return false;
            }
            uint8_t len = static_cast<uint8_t>(data.size());
            const uint8_t *ptr = len > 0 ? data.data() : nullptr;
            ret = scanRsp
                ? GAPIF_LeExAdvSetScanRspData(record.advertiserId, GAP_ADV_DATA_OP_COMPLETE,
                    GAP_ADV_FRAG_PREF_COMPLETE, len, ptr)
                : GAPIF_LeExAdvSetData(record.advertiserId, GAP_ADV_DATA_OP_COMPLETE,
                    GAP_ADV_FRAG_PREF_COMPLETE, len, ptr);
        } else {
            /* Vol 4 Part E 7.8.7/7.8.8: legacy Advertising_Data_Length is
             * 0x00-0x1F. Reject instead of truncating: a bare byte cut would
             * hand the peer a malformed AD structure. */
            if (data.size() > GAP_ADVERTISING_DATA_LENGTH_MAX) {
                HILOGE("[ADV] data len=%{public}zu exceeds legacy max %{public}d",
                    data.size(), GAP_ADVERTISING_DATA_LENGTH_MAX);
                return false;
            }
            uint8_t len = static_cast<uint8_t>(data.size());
            const uint8_t *ptr = len > 0 ? data.data() : nullptr;
            ret = scanRsp ? GAPIF_LeAdvSetScanRspData(len, ptr)
                          : GAPIF_LeAdvSetData(len, ptr);
        }
        if (ret == BT_SUCCESS) {
            record.dataApplied = true;
        }
        return ret == BT_SUCCESS;
    }

    bool ApplyEnable(AdvertiserRecord &record, bool enable)
    {
        int ret;
        if (UsesExtendedCmd(record)) {
            GapExAdvSet set = {};
            set.advHandle = record.advertiserId;
            set.duration = enable ? record.duration : 0;
            set.maxExAdvEvt = enable ? record.maxExtAdvEvents : 0;
            ret = GAPIF_LeExAdvSetEnable(enable ? 1 : 0, 1, &set);
        } else {
            ret = GAPIF_LeAdvSetEnable(enable ? 1 : 0);
        }
        if (ret == BT_SUCCESS) {
            record.enabled = enable;
            record.started = enable;
            if (!UsesExtendedCmd(record)) {
                if (enable && record.duration != 0) {
                    ArmLegacyTimeout(record.advertiserId, record.generation, record.duration);
                } else {
                    CancelLegacyTimeout(record.advertiserId);
                }
            }
        }
        return ret == BT_SUCCESS;
    }

    bool ApplyPeriodicParameters(AdvertiserRecord &record)
    {
        const PeriodicAdvertisingParameters &p = record.periodicParams;
        int ret = GAPIF_LePeriodicAdvSetParam(record.advertiserId, p.min_interval, p.max_interval,
            p.periodic_advertising_properties);
        if (ret == BT_SUCCESS) {
            record.periodicApplied = true;
        }
        return ret == BT_SUCCESS;
    }

    bool ApplyPeriodicData(AdvertiserRecord &record)
    {
        const std::vector<uint8_t> &data = record.periodicData;
        if (data.size() > 0xFF) {
            HILOGE("[ADV] periodic data len=%{public}zu exceeds the 255-octet single-command limit", data.size());
            return false;
        }
        uint8_t len = static_cast<uint8_t>(data.size());
        const uint8_t *ptr = len > 0 ? data.data() : nullptr;
        int ret = GAPIF_LePeriodicAdvSetData(record.advertiserId, GAP_ADV_DATA_OP_COMPLETE, len, ptr);
        if (ret == BT_SUCCESS) {
            record.periodicDataApplied = true;
        }
        return ret == BT_SUCCESS;
    }

    bool ApplyPeriodicEnable(AdvertiserRecord &record, bool enable)
    {
        int ret = GAPIF_LePeriodicAdvSetEnable(enable ? 1 : 0, record.advertiserId);
        if (ret == BT_SUCCESS) {
            record.periodicEnabled = enable;
        }
        return ret == BT_SUCCESS;
    }

    bool HasActiveLegacyExcept(const AdvertiserRecord &except)
    {
        std::lock_guard<std::mutex> lock(lock_);
        for (auto &entry : records_) {
            if (entry.first == except.advertiserId) {
                continue;
            }
            if (entry.second.registered && !entry.second.extended && entry.second.started) {
                return true;
            }
        }
        return false;
    }

    void ForwardAdvertisingEnabled(uint8_t advertiserId, bool enable, uint8_t status)
    {
        AdvertisingCallbacks *callbacks = nullptr;
        {
            std::lock_guard<std::mutex> lock(lock_);
            callbacks = callbacks_;
        }
        if (callbacks != nullptr) {
            callbacks->OnAdvertisingEnabled(advertiserId, enable, status);
        }
    }

    std::mutex lock_;
    std::map<uint8_t, AdvertiserRecord> records_;
    std::deque<PendingParamCallback> pendingParamCallbacks_;
    std::map<uint8_t, DrainAlarm> drainAlarms_;
    std::map<uint8_t, LegacyTimeoutAlarm> legacyTimeoutAlarms_;
    /* Alarms that already fired are retired here: they must not be deleted
     * from inside their own callback (AlarmDelete would free the running
     * alarm), so they are deleted in the destructor instead. */
    std::vector<Alarm *> retiredAlarms_;
    uint32_t nextGeneration_ = 0;
    std::atomic<bool> routerRegistered_{false};
    AdvertisingCallbacks *callbacks_ = nullptr;
};

} // namespace

/* Framework-facing advertiser instance: legacy and extended advertising are
 * driven through the open-stack GAP advertising layer. The dlsym entry
 * get_ble_advertiser_instance (btif_entry.cpp) resolves to this instance. */
BleAdvertiserInterface *BtifGetBleAdvertiserInstance()
{
    static BtifBleAdvertiserImpl instance;
    return &instance;
}

int BtifBleAdvertiserSetAdvertisingSid(uint8_t advertiserId, uint8_t advertisingSid)
{
    auto *impl = static_cast<BtifBleAdvertiserImpl *>(BtifGetBleAdvertiserInstance());
    return impl->SetAdvertisingSid(advertiserId, advertisingSid);
}
