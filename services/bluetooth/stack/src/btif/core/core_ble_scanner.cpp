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

#include "btif/core/core_ble_scanner.h"

#include <algorithm>
#include <functional>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <set>
#include <string>

#include "btif/common/btif_constants.h"
#include "btif/common/btif_task_scheduler.h"
#include "btif/common/bt_log_addr.h"
#include "btif/core/core_ble_adv_cache.h"
#include "btif/core/core_ble_adv_cod.h"
#include "btif/core/core_ble_discovery.h"
#include "btif/core/core_ble_scan_filter.h"
#include "btif/core/core_ble_scan_policy.h"
#include "btif/core/core_pairing_manager.h"
#include "btif/core/core_sdp_discovery.h"
#include "btif/core/core_device_store.h"
#include "btm/btm_le_sec.h"
#include "btm.h"
#include "btstack.h"
#include "gap_comm.h"
#include "gap_le_if.h"
#include "hardware/bluetooth.h"
#include "hci/hci_error.h"
#include "log.h"
#include "platform/include/alarm.h"
#include "securec.h"

using bluetooth::btif::CoreBleScanPolicy;
using bluetooth::core::CoreApcfBatchscanConfigStorage;
using bluetooth::core::CoreApcfBatchscanDisable;
using bluetooth::core::CoreApcfBatchscanEnable;
using bluetooth::core::CoreApcfBatchscanReadReports;
using bluetooth::core::CoreApcfOnDiscoveryDemandChanged;
using bluetooth::core::CoreApcfPassScanFilter;
using bluetooth::core::CoreApcfScanFilterAdd;
using bluetooth::core::CoreApcfScanFilterClear;
using bluetooth::core::CoreApcfScanFilterEnable;
using bluetooth::core::CoreApcfScanFilterParamSetup;

namespace {

using BleScanCaller = CoreBleScanPolicy::Caller;
using BleScanParam = CoreBleScanPolicy::Param;

/* Scanner ids handed out by RegisterScanner start at 1; 0 means "no scanner". */
constexpr int SCANNER_ID_ALLOC_START = 1;
/* Upper bound keeps the reported id inside the uint8_t the framework API
 * reports through; 0 stays invalid and 0xFF stays the invalid sentinel. */
constexpr int SCANNER_ID_MAX = 0xFE;
/* Stage-timeout self-heal budget per scan session: after this many heal
 * attempts the scanner gives up and faults (sticky) as before. */
constexpr uint8_t K_SCAN_HEAL_MAX_COUNT = 3;

}  // namespace

enum class BleScanMode : uint8_t {
    LEGACY,
    EXTENDED,
};

enum class BleScanState : uint8_t {
    IDLE,
    DISABLING,
    SETTING_PARAM,
    ENABLING,
    SCANNING,
    STOPPING,
};

struct AlarmDeleter {
    void operator()(Alarm *alarm) const
    {
        if (alarm != nullptr) {
            AlarmCancel(alarm);
            AlarmDelete(alarm);
        }
    }
};

using AlarmPtr = std::unique_ptr<Alarm, AlarmDeleter>;

struct CoreBleScanner::State {
    std::mutex scanMutex;
    bool scanRegistered = false;
    bool exScanRegistered = false;
    bool scanning = false;
    CoreBleScanPolicy scanPolicy{
        GAP_SCAN_INTERVAL_RANGE_MAX,
        static_cast<uint16_t>(GAP_SCAN_INTERVAL_RANGE_MAX / bluetooth::btif::kScanDutyDenominator),
        GAP_SCAN_WINDOW_RANGE_MAX};
    CoreBleScanPolicy::Caller scanTrigger = CoreBleScanPolicy::Caller::NONE;
    uint8_t scanRetryCount = 0;
    uint8_t scanHealCount = 0;
    /* Mirror of bt_dm_scan g_leScanExtOnly (7.8.10 wedge lock): armed by the
     * runtime fallback after the first legacy 0x0C; sticky, cleared only by
     * the test hook. */
    bool extendedRetryTried = false;
    bool scanReconfigure = false;
    bool bleRoleSet = false;
    bool scanFault = false;
    BleScanMode scanMode = BleScanMode::LEGACY;
    BleScanState scanState = BleScanState::IDLE;
    GapExScanCallback exScanCallback = {};
    AlarmPtr scanStageAlarm;
    uint32_t scanStageGeneration = 0;
    // Connect-prep scan inhibit: a bounded pause of the whole scan while a
    // dedicated create-connection is posted. Restores the dm-era
    // bt_dm_le_scan_inhibit in the core scanner (7885).
    bool scanInhibited = false;
    AlarmPtr inhibitAlarm;
    uint32_t inhibitGeneration = 0;
};

CoreBleScanner::CoreBleScanner() : state_(std::make_unique<State>())
{
}

CoreBleScanner::~CoreBleScanner() = default;

CoreBleScanner &::CoreBleScanner::GetInstance()
{
    static CoreBleScanner instance;
    return instance;
}

CoreBleScanner::State &CoreBleScanner::GetState()
{
    return *state_;
}

namespace {

// The BLE scan state machine historically held scanMutex while issuing GAP
// commands. Keep the lock only for state changes and release it around GAP.
thread_local std::unique_lock<std::mutex> *g_scanLock = nullptr;

class ScanLockScope {
public:
    explicit ScanLockScope(std::unique_lock<std::mutex> &lock) : previous_(g_scanLock)
    {
        g_scanLock = &lock;
    }

    ~ScanLockScope()
    {
        g_scanLock = previous_;
    }

private:
    std::unique_lock<std::mutex> *previous_ = nullptr;
};

template <typename Func>
auto CallGapWithUnlock(Func &&func) -> decltype(func())
{
    if (g_scanLock != nullptr && g_scanLock->owns_lock()) {
        g_scanLock->unlock();
        auto result = func();
        g_scanLock->lock();
        return result;
    }
    return func();
}

RawAddress ToRawAddress(const BtAddr &address)
{
    RawAddress result;
    if (memcpy_s(result.address, sizeof(result.address), address.addr, RawAddress::kLength) != EOK) {
        HILOGE("convert bt address failed");
        return RawAddress{};
    }
    return result;
}

class GattScannerCallbackLease {
public:
    GattScannerCallbackLease() : callbacks_(BtifAcquireGattScannerCallbacks()) {}

    ~GattScannerCallbackLease()
    {
        if (callbacks_ != nullptr) {
            BtifReleaseGattScannerCallbacks();
        }
    }

    const btgatt_scanner_callbacks_t *Get() const
    {
        return callbacks_;
    }

private:
    const btgatt_scanner_callbacks_t *callbacks_ = nullptr;
};

static void ReportScanResult(
    uint16_t eventType, uint8_t addressType, RawAddress reportAddress, int8_t rssi, std::vector<uint8_t> data)
{
    GattScannerCallbackLease lease;
    const btgatt_scanner_callbacks_t *current = lease.Get();
    if (current == nullptr || current->scan_result_cb == nullptr) {
        return;
    }
    current->scan_result_cb(eventType, addressType, &reportAddress, 0, 0, 0, 0, rssi, 0, data);
}

static void HandleGattScanResult(
    uint16_t eventType, uint8_t addressType, RawAddress reportAddress, int8_t rssi, std::vector<uint8_t> data)
{
    ::CorePairingManager::RememberLeAddress(reportAddress, addressType);
    ReportScanResult(eventType, addressType, reportAddress, rssi, data);
}

static void DispatchToGattScanner(
    uint8_t advType, const BtAddr *address, const GapAdvReportParam &report, const RawAddress &rawAddress)
{
    const btgatt_scanner_callbacks_t *callbacks = BtifGetGattScannerCallbacks();
    if (callbacks == nullptr || callbacks->scan_result_cb == nullptr) {
        return;
    }
    // The scan-filter engine gates the report: APCF path forwards everything
    // (controller pre-filtered); soft path applies the host filter snapshot.
    if (!CoreApcfPassScanFilter(rawAddress, address->type, report.data, report.dataLen, report.rssi)) {
        return;
    }
    std::vector<uint8_t> data;
    if (report.data != nullptr && report.dataLen > 0) {
        data.assign(report.data, report.data + report.dataLen);
    }
    // The scanner callback enters the service/GATT layer. Do not run it on the
    // GAP task: GAP commands are synchronous and will deadlock with discovery
    // start/cancel if the service callback waits for the Settings thread.
    uint16_t eventType = advType;
    uint8_t addressType = address->type;
    int8_t rssi = report.rssi;
    RawAddress reportAddress = rawAddress;
    auto task = std::bind(HandleGattScanResult, eventType, addressType, reportAddress, rssi, data);
    if (!bluetooth::btif::TaskScheduler::Post(
        bluetooth::btif::BtifTaskLane::CALLBACK, task)) {
        HILOGW("drop GATT scan result: callback lane unavailable");
    }
}

/* ADV_IND 0x00, ADV_SCAN_IND 0x02, SCAN_RSP 0x04 (HCI LE Advertising Report event, spec Vol 4 Part E). */
constexpr uint8_t K_ADV_REPORT_IND = 0x00;
constexpr uint8_t K_ADV_REPORT_SCAN_IND = 0x02;
constexpr uint8_t K_ADV_REPORT_SCAN_RSP = 0x04;

/* Vol 4 Part E 7.7.65,13: the extended event_type is a flags bitfield, not the
 * legacy enum; priority: scan response, directed, connectable + scannable,
 * scannable, else non-connectable (mirrors the bt_by sink mapping). */
static uint8_t MapExEventTypeToLegacy(uint8_t eventType)
{
    if (eventType & 0x08) {
        return K_ADV_REPORT_SCAN_RSP;
    }
    if (eventType & 0x04) {
        return 0x01;
    }
    if ((eventType & 0x03) == 0x03) {
        return K_ADV_REPORT_IND;
    }
    if (eventType & 0x02) {
        return K_ADV_REPORT_SCAN_IND;
    }
    return 0x03;
}

/* SeedBondedHidServiceUuids moved to core_ble_discovery (report hand-off). */

/* scannerAdvType reaches scan_result_cb verbatim (legacy enum or extended
 * bitfield); discoveryAdvType is the legacy enum used by the ADV+SCAN_RSP
 * merge, so extended complete reports must be mapped by the caller. */
static void OnAdvertisingReportSplit(uint8_t scannerAdvType, uint8_t discoveryAdvType,
    const BtAddr *address, GapAdvReportParam report, const BtAddr *currentAddress, void *context)
{
    (void)currentAddress;
    (void)context;
    if (address == nullptr) {
        return;
    }

    RawAddress rawAddress = ToRawAddress(*address);
    DispatchToGattScanner(scannerAdvType, address, report, rawAddress);
    // Discovery channel hand-off: gating, ADV+SCAN_RSP merge, cod synthesis
    // and device-found delivery live in the core_ble_discovery module.
    CoreBleDiscovery::HandleScanReport(discoveryAdvType, address, report.rssi, report.data, report.dataLen);
}

void OnAdvertisingReport(
    uint8_t advType, const BtAddr *address, GapAdvReportParam report, const BtAddr *currentAddress, void *context)
{
    OnAdvertisingReportSplit(advType, advType, address, report, currentAddress, context);
}

void OnExtendedAdvertisingReport(
    uint8_t advType, const BtAddr *address, GapExAdvReportParam report, const BtAddr *currentAddress, void *context)
{
    if (address == nullptr) {
        return;
    }
    GapAdvReportParam legacyReport = {};
    legacyReport.dataLen = report.dataLen;
    legacyReport.data = report.data;
    legacyReport.rssi = report.rssi;

    /* Vol 4 Part E 7.7.65,13: bit5-6 is Data_Status; the discovery merge uses
     * complete data only and drops fragments without reassembly (as the bt_by
     * sink does), while the GATT scanner keeps every raw report for its apps. */
    const uint8_t dataStatus = (advType >> 5) & 0x03;
    if (dataStatus != 0x00) {
        DispatchToGattScanner(advType, address, legacyReport, ToRawAddress(*address));
        return;
    }
    OnAdvertisingReportSplit(advType, MapExEventTypeToLegacy(advType), address, legacyReport,
        currentAddress, context);
}

void AdvanceScanStateLocked();
void HandleScanParamComplete(uint8_t status);
void HandleScanEnableComplete(uint8_t status);
void ApplyCallerChangeLocked();
bool RequestScanParam();

void OnExtendedScanParamResult(uint8_t status, void *context)
{
    (void)context;
    HandleScanParamComplete(status);
}

void OnExtendedScanEnableResult(uint8_t status, void *context)
{
    (void)context;
    HandleScanEnableComplete(status);
}

void OnScanParamResult(uint8_t status, void *context)
{
    (void)context;
    HandleScanParamComplete(status);
}

void OnScanEnableResult(uint8_t status, void *context)
{
    (void)context;
    HandleScanEnableComplete(status);
}

namespace {
const GapScanCallback kScanCallback = {
    OnAdvertisingReport,
    OnScanParamResult,
    OnScanEnableResult,
};
}  // namespace

bool EnsureExScanCallbackRegistered()
{
    if (::CoreBleScanner::GetInstance().GetState().exScanRegistered) {
        return true;
    }
    ::CoreBleScanner::GetInstance().GetState().exScanCallback = {};
    ::CoreBleScanner::GetInstance().GetState().exScanCallback.exAdvertisingReport = OnExtendedAdvertisingReport;
    ::CoreBleScanner::GetInstance().GetState().exScanCallback.scanExSetParamResult = OnExtendedScanParamResult;
    ::CoreBleScanner::GetInstance().GetState().exScanCallback.scanExSetEnableResult = OnExtendedScanEnableResult;
    int registerResult = CallGapWithUnlock([]() {
        return GAPIF_RegisterExScanCallback(&::CoreBleScanner::GetInstance().GetState().exScanCallback, nullptr);
    });
    if (registerResult != BT_SUCCESS) {
        return false;
    }
    ::CoreBleScanner::GetInstance().GetState().exScanRegistered = true;
    return true;
}

bool EnsureScanCallbackRegistered()
{
    if (::CoreBleScanner::GetInstance().GetState().scanRegistered) {
        return true;
    }
    int registerResult = CallGapWithUnlock([]() {
        return GAPIF_RegisterScanCallback(&kScanCallback, nullptr);
    });
    if (registerResult != BT_SUCCESS) {
        return false;
    }
    ::CoreBleScanner::GetInstance().GetState().scanRegistered = true;
    return true;
}

bool EnsureBleRole()
{
    if (::CoreBleScanner::GetInstance().GetState().bleRoleSet) {
        return true;
    }
    uint8_t roles = GAP_LE_ROLE_BROADCASTER | GAP_LE_ROLE_OBSERVER | GAP_LE_ROLE_PERIPHERAL | GAP_LE_ROLE_CENTRAL;
    int ret = CallGapWithUnlock([roles]() { return GAPIF_LeSetRole(roles); });
    HILOGI("BLE set role result=%{public}d", ret);
    if (ret != BT_SUCCESS && ret != BT_ALREADY) {
        return false;
    }
    ::CoreBleScanner::GetInstance().GetState().bleRoleSet = true;
    return true;
}

const char *ScanStateName(BleScanState state)
{
    switch (state) {
        case BleScanState::IDLE:
            return "IDLE";
        case BleScanState::DISABLING:
            return "DISABLING";
        case BleScanState::SETTING_PARAM:
            return "SETTING_PARAM";
        case BleScanState::ENABLING:
            return "ENABLING";
        case BleScanState::SCANNING:
            return "SCANNING";
        case BleScanState::STOPPING:
            return "STOPPING";
        default:
            return "UNKNOWN";
    }
}

bool HasCallerLocked(BleScanCaller caller)
{
    return ::CoreBleScanner::GetInstance().GetState().scanPolicy.HasCaller(caller);
}

void AddCallerLocked(BleScanCaller caller)
{
    ::CoreBleScanner::GetInstance().GetState().scanPolicy.AddCaller(caller);
}

void RemoveCallerLocked(BleScanCaller caller)
{
    ::CoreBleScanner::GetInstance().GetState().scanPolicy.RemoveCaller(caller);
}

bool NeedScanLocked()
{
    return ::CoreBleScanner::GetInstance().GetState().scanPolicy.NeedScan() &&
        !::CoreBleScanner::GetInstance().GetState().scanInhibited;
}

void ResetScanSessionLocked()
{
    /* scanMode/extendedRetryTried are NOT reset here: the extOnly wedge lock
     * survives sessions, mirroring bt_dm_scan g_leScanExtOnly. */
    ::CoreBleScanner::GetInstance().GetState().scanRetryCount = 0;
    ::CoreBleScanner::GetInstance().GetState().scanHealCount = 0;
}

void ActivateScanCallerLocked(BleScanCaller caller)
{
    if (!NeedScanLocked()) {
        ResetScanSessionLocked();
    }
    AddCallerLocked(caller);
    ::CoreBleScanner::GetInstance().GetState().scanTrigger = caller;
    ::CoreBleScanner::GetInstance().GetState().scanFault = false;
}

// State may advance while CallGapWithUnlock releases the lock; only fail in the expected state.
bool ScanStateIsLocked(BleScanState state)
{
    return ::CoreBleScanner::GetInstance().GetState().scanState == state;
}

void GetOptimalParamLocked(uint16_t &interval, uint16_t &window, bool &filterDuplicates)
{
    CoreBleScanPolicy::OptimalParam param = ::CoreBleScanner::GetInstance().GetState().scanPolicy.GetOptimalParam();
    interval = param.interval;
    window = param.window;
    filterDuplicates = param.filterDuplicates;
}

void CancelScanStageTimeoutLocked();

void FailScan(const char *stage, int status, bool allowExtendedFallback = false)
{
    CancelScanStageTimeoutLocked();
    HILOGI(
        "BLE scan failed stage=%{public}s status=%{public}d mode=%{public}d callers=0x%{public}02x", stage, status,
        static_cast<int>(::CoreBleScanner::GetInstance().GetState().scanMode),
        ::CoreBleScanner::GetInstance().GetState().scanPolicy.GetCallerMask());

    if (allowExtendedFallback && ::CoreBleScanner::GetInstance().GetState().scanMode == BleScanMode::LEGACY &&
        !::CoreBleScanner::GetInstance().GetState().extendedRetryTried && status == HCI_COMMAND_DISALLOWED &&
        BTM_IsControllerSupportLeSetExtendedScanParameters() &&
        BTM_IsControllerSupportLeSetExtendedScanEnable()) {
        ::CoreBleScanner::GetInstance().GetState().extendedRetryTried = true;
        ::CoreBleScanner::GetInstance().GetState().scanMode = BleScanMode::EXTENDED;
        ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::IDLE;
        ::CoreBleScanner::GetInstance().GetState().scanning = false;
        ::CoreBleScanner::GetInstance().GetState().scanFault = false;
        ::CoreBleScanner::GetInstance().GetState().scanRetryCount = 1;
        HILOGI(
            "BLE legacy scan 0x0c, retry with extended scan callers=0x%{public}02x",
            ::CoreBleScanner::GetInstance().GetState().scanPolicy.GetCallerMask());
        HILOGW("BLE scan: this board wedges the legacy scan pair - locked to extended");
        AdvanceScanStateLocked();
        return;
    }

    if (::CoreBleScanner::GetInstance().GetState().scanTrigger != BleScanCaller::NONE) {
        RemoveCallerLocked(::CoreBleScanner::GetInstance().GetState().scanTrigger);
        ::CoreBleScanner::GetInstance().GetState().scanTrigger = BleScanCaller::NONE;
    }
    ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::IDLE;
    ::CoreBleScanner::GetInstance().GetState().scanning = false;

    if (NeedScanLocked() && ::CoreBleScanner::GetInstance().GetState().scanRetryCount < 1) {
        ::CoreBleScanner::GetInstance().GetState().scanRetryCount++;
        ::CoreBleScanner::GetInstance().GetState().scanFault = false;
        HILOGI(
            "BLE scan retry with remaining callers=0x%{public}02x",
            ::CoreBleScanner::GetInstance().GetState().scanPolicy.GetCallerMask());
        AdvanceScanStateLocked();
        return;
    }
    ::CoreBleScanner::GetInstance().GetState().scanFault = true;
}

void CancelScanStageTimeoutLocked()
{
    ++::CoreBleScanner::GetInstance().GetState().scanStageGeneration;
    if (::CoreBleScanner::GetInstance().GetState().scanStageAlarm != nullptr) {
        AlarmCancel(::CoreBleScanner::GetInstance().GetState().scanStageAlarm.get());
    }
}

void ArmScanStageTimeoutLocked();

void OnScanStageTimeout(void *context)
{
    uint32_t generation = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(context));
    std::unique_lock<std::mutex> lock(::CoreBleScanner::GetInstance().GetState().scanMutex);
    ScanLockScope scanLockScope(lock);
    if (generation != ::CoreBleScanner::GetInstance().GetState().scanStageGeneration) {
        return;
    }
    if (::CoreBleScanner::GetInstance().GetState().scanState == BleScanState::IDLE ||
        ::CoreBleScanner::GetInstance().GetState().scanState == BleScanState::SCANNING) {
        return;
    }
    HILOGE(
        "BLE scan stage timeout state=%{public}s mode=%{public}d callers=0x%{public}02x",
        ScanStateName(::CoreBleScanner::GetInstance().GetState().scanState),
        static_cast<int>(::CoreBleScanner::GetInstance().GetState().scanMode),
        ::CoreBleScanner::GetInstance().GetState().scanPolicy.GetCallerMask());
    /* The stage complete never arrived and the HCI command timeout fan-out
     * never reaches this per-stage completion, so heal the stage instead of
     * faulting: controller state unknown, force a stop-first resync (disabling
     * an already-disabled scanner has no effect, Vol 4 Part E 7.8.11). Bounded:
     * a controller that never completes exhausts the budget and faults below. */
    if (++::CoreBleScanner::GetInstance().GetState().scanHealCount > K_SCAN_HEAL_MAX_COUNT) {
        HILOGE(
            "BLE scan stage heal budget exhausted, fault state=%{public}s count=%{public}u",
            ScanStateName(::CoreBleScanner::GetInstance().GetState().scanState),
            ::CoreBleScanner::GetInstance().GetState().scanHealCount);
        FailScan("stage-timeout", HCI_TIMEOUT, false);
        return;
    }
    HILOGI(
        "BLE scan stage heal %{public}u/%{public}u with stop-first resync",
        ::CoreBleScanner::GetInstance().GetState().scanHealCount, K_SCAN_HEAL_MAX_COUNT);
    if (!::CoreBleScanner::GetInstance().GetState().scanning) {
        /* Core 7.8.11: disable on an already-disabled scanner has no effect;
         * skip the extra disable when the host has no scan in progress. */
        ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::IDLE;
        CancelScanStageTimeoutLocked();
        RequestScanParam();
        return;
    }
    ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::STOPPING;
    ArmScanStageTimeoutLocked();
    int ret;
    if (::CoreBleScanner::GetInstance().GetState().scanMode == BleScanMode::EXTENDED) {
        ret = CallGapWithUnlock([]() { return GAPIF_LeExScanSetEnable(0, 1, 0, 0); });
    } else {
        ret = CallGapWithUnlock([]() { return GAPIF_LeScanSetEnable(0, 1); });
    }
    if (ret != BT_SUCCESS) {
        FailScan("heal-disable", ret);
    }
}

void ArmScanStageTimeoutLocked()
{
    CancelScanStageTimeoutLocked();
    if (::CoreBleScanner::GetInstance().GetState().scanStageAlarm == nullptr) {
        ::CoreBleScanner::GetInstance().GetState().scanStageAlarm = AlarmPtr(AlarmCreate("BtLeScan", false));
        if (::CoreBleScanner::GetInstance().GetState().scanStageAlarm == nullptr) {
            HILOGE("BLE scan stage timeout alarm create failed");
            return;
        }
    }
    uint32_t generation = ::CoreBleScanner::GetInstance().GetState().scanStageGeneration;
    if (AlarmSet(::CoreBleScanner::GetInstance().GetState().scanStageAlarm.get(),
        bluetooth::btif::kBleScanStageTimeoutMs, OnScanStageTimeout,
        reinterpret_cast<void *>(static_cast<uintptr_t>(generation))) != 0) {
        HILOGE(
            "BLE scan stage timeout arm failed state=%{public}s",
            ScanStateName(::CoreBleScanner::GetInstance().GetState().scanState));
        return;
    }
    HILOGI(
        "BLE scan stage timeout armed state=%{public}s mode=%{public}d timeoutMs=%{public}d",
        ScanStateName(::CoreBleScanner::GetInstance().GetState().scanState),
        static_cast<int>(::CoreBleScanner::GetInstance().GetState().scanMode), bluetooth::btif::kBleScanStageTimeoutMs);
}

void OnInhibitTimeout(void *context)
{
    uint32_t generation = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(context));
    /* Same invariant as OnScanStageTimeout: CallGapWithUnlock only releases the
     * mutex when the lock is paired with ScanLockScope on this thread. */
    std::unique_lock<std::mutex> lock(::CoreBleScanner::GetInstance().GetState().scanMutex);
    ScanLockScope scanLockScope(lock);
    if (generation != ::CoreBleScanner::GetInstance().GetState().inhibitGeneration) {
        return;
    }
    ::CoreBleScanner::GetInstance().GetState().scanInhibited = false;
    HILOGI(
        "BLE scan inhibit expired, re-evaluate callers=0x%{public}02x",
        ::CoreBleScanner::GetInstance().GetState().scanPolicy.GetCallerMask());
    ApplyCallerChangeLocked();
}

bool ArmInhibitTimeoutLocked(uint32_t durationMs)
{
    auto &state = ::CoreBleScanner::GetInstance().GetState();
    ++state.inhibitGeneration;
    if (state.inhibitAlarm == nullptr) {
        state.inhibitAlarm = AlarmPtr(AlarmCreate("BtLeScanInhibit", false));
        if (state.inhibitAlarm == nullptr) {
            HILOGE("BLE scan inhibit alarm create failed");
            return false;
        }
    }
    uint32_t generation = state.inhibitGeneration;
    if (AlarmSet(state.inhibitAlarm.get(), durationMs, OnInhibitTimeout,
        reinterpret_cast<void *>(static_cast<uintptr_t>(generation))) != 0) {
        HILOGE("BLE scan inhibit alarm arm failed");
        return false;
    }
    return true;
}

bool RequestScanParam()
{
    uint16_t interval = GAP_SCAN_INTERVAL_RANGE_MAX;
    uint16_t window = GAP_SCAN_WINDOW_RANGE_MAX;
    bool filterDuplicates = true;
    GetOptimalParamLocked(interval, window, filterDuplicates);
    (void)filterDuplicates;

    GapLeScanParam parameter = {};
    parameter.scanType = 1;
    parameter.param.scanInterval = interval;
    parameter.param.scanWindow = window;
    ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::SETTING_PARAM;
    ArmScanStageTimeoutLocked();

    if (::CoreBleScanner::GetInstance().GetState().scanMode == BleScanMode::EXTENDED) {
        if (!EnsureExScanCallbackRegistered()) {
            FailScan("ext-register", BT_BAD_STATUS);
            return false;
        }
        int ret = CallGapWithUnlock([&parameter]() {
            return GAPIF_LeExScanSetParam(GAP_SCAN_NOT_USE_WL, GAP_EX_SCAN_PHY_1M, &parameter);
        });
        HILOGI(
            "BLE extended scan param request interval=%{public}u window=%{public}u ret=%{public}d", interval, window,
            ret);
        if (ret != BT_SUCCESS) {
            if (ScanStateIsLocked(BleScanState::SETTING_PARAM)) {
                FailScan("ex-param", ret);
            } else {
                HILOGW("BLE scan state advanced during extended param request, skip fail handling");
            }
            return false;
        }
        return true;
    }

    int ret = CallGapWithUnlock([&parameter]() { return GAPIF_LeScanSetParam(parameter, GAP_SCAN_NOT_USE_WL); });
    HILOGI("BLE legacy scan param request interval=%{public}u window=%{public}u ret=%{public}d", interval, window, ret);
    if (ret != BT_SUCCESS) {
        if (ScanStateIsLocked(BleScanState::SETTING_PARAM)) {
            FailScan("param", ret, true);
        } else {
            HILOGW("BLE scan state advanced during param request, skip fail handling");
        }
        return false;
    }
    return true;
}

bool RequestScanEnable()
{
    uint16_t interval = GAP_SCAN_INTERVAL_RANGE_MAX;
    uint16_t window = GAP_SCAN_WINDOW_RANGE_MAX;
    bool filterDuplicates = true;
    GetOptimalParamLocked(interval, window, filterDuplicates);
    (void)interval;
    (void)window;

    ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::ENABLING;
    ArmScanStageTimeoutLocked();
    if (::CoreBleScanner::GetInstance().GetState().scanMode == BleScanMode::EXTENDED) {
        int ret = CallGapWithUnlock([filterDuplicates]() {
            return GAPIF_LeExScanSetEnable(1, filterDuplicates ? 1 : 0, 0, 0);
        });
        HILOGI("BLE extended scan enable request filterDuplicates=%{public}d ret=%{public}d",
            filterDuplicates ? 1 : 0, ret);
        if (ret != BT_SUCCESS) {
            if (ScanStateIsLocked(BleScanState::ENABLING)) {
                FailScan("ex-enable", ret);
            } else {
                HILOGW("BLE scan state advanced during extended enable request, skip fail handling");
            }
            return false;
        }
        return true;
    }

    int ret = CallGapWithUnlock([filterDuplicates]() { return GAPIF_LeScanSetEnable(1, filterDuplicates ? 1 : 0); });
    HILOGI("BLE legacy scan enable request filterDuplicates=%{public}d ret=%{public}d", filterDuplicates ? 1 : 0, ret);
    if (ret != BT_SUCCESS) {
        if (ScanStateIsLocked(BleScanState::ENABLING)) {
            FailScan("enable", ret, true);
        } else {
            HILOGW("BLE scan state advanced during enable request, skip fail handling");
        }
        return false;
    }
    return true;
}

void RequestScanStopLocked()
{
    if (::CoreBleScanner::GetInstance().GetState().scanState != BleScanState::SCANNING) {
        return;
    }
    ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::STOPPING;
    ArmScanStageTimeoutLocked();
    int ret;
    if (::CoreBleScanner::GetInstance().GetState().scanMode == BleScanMode::EXTENDED) {
        ret = CallGapWithUnlock([]() { return GAPIF_LeExScanSetEnable(0, 1, 0, 0); });
    } else {
        ret = CallGapWithUnlock([]() { return GAPIF_LeScanSetEnable(0, 1); });
    }
    HILOGI(
        "BLE scan stop request mode=%{public}d ret=%{public}d",
        static_cast<int>(::CoreBleScanner::GetInstance().GetState().scanMode), ret);
    if (ret != BT_SUCCESS) {
        if (ScanStateIsLocked(BleScanState::STOPPING)) {
            FailScan("stop", ret);
        } else {
            HILOGW("BLE scan state advanced during stop request, skip fail handling");
        }
    }
}

/* Self-locking variant for callers that do not hold scanMutex. The
 * ScanLockScope makes CallGapWithUnlock release the mutex around the blocking
 * GAP call on this thread too; without it the wait deadlocks (S-2). */
void RequestScanStop()
{
    std::unique_lock<std::mutex> lock(::CoreBleScanner::GetInstance().GetState().scanMutex);
    ScanLockScope scanLockScope(lock);
    RequestScanStopLocked();
}

void StartScanSequence()
{
    if (!NeedScanLocked()) {
        /* A start that fizzles out silently is undebuggable: say why. */
        HILOGW("BLE scan start dropped: no active caller demands scanning");
        return;
    }
    if (!EnsureScanCallbackRegistered() || !EnsureBleRole()) {
        FailScan("init", BT_BAD_STATUS);
        return;
    }
    // Only clear the controller state when this host believes a scan is running.
    // Sending LE Set Scan Enable(0) while already stopped commonly returns
    // Command Disallowed, which is now treated as a hard failure.
    if (!::CoreBleScanner::GetInstance().GetState().scanning) {
        RequestScanParam();
        return;
    }
    ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::DISABLING;
    ArmScanStageTimeoutLocked();
    int ret;
    if (::CoreBleScanner::GetInstance().GetState().scanMode == BleScanMode::EXTENDED) {
        ret = CallGapWithUnlock([]() { return GAPIF_LeExScanSetEnable(0, 1, 0, 0); });
    } else {
        ret = CallGapWithUnlock([]() { return GAPIF_LeScanSetEnable(0, 1); });
    }
    HILOGI(
        "BLE scan disable request mode=%{public}d ret=%{public}d callers=0x%{public}02x",
        static_cast<int>(::CoreBleScanner::GetInstance().GetState().scanMode), ret,
        ::CoreBleScanner::GetInstance().GetState().scanPolicy.GetCallerMask());
    if (ret != BT_SUCCESS) {
        if (ScanStateIsLocked(BleScanState::DISABLING)) {
            FailScan("disable", ret);
        } else {
            HILOGW("BLE scan state advanced during disable request, skip fail handling");
        }
    }
}

void AdvanceScanStateLocked()
{
    if (!NeedScanLocked()) {
        RequestScanStopLocked();
        return;
    }
    if (::CoreBleScanner::GetInstance().GetState().scanState != BleScanState::IDLE) {
        return;
    }
    if (::CoreBleScanner::GetInstance().GetState().scanFault) {
        HILOGI("BLE scan is in fault state, wait for explicit restart");
        return;
    }
    StartScanSequence();
}

void ApplyCallerChangeLocked()
{
    if (::CoreBleScanner::GetInstance().GetState().scanState == BleScanState::SCANNING) {
        ::CoreBleScanner::GetInstance().GetState().scanReconfigure = true;
        RequestScanStopLocked();
        return;
    }
    AdvanceScanStateLocked();
}

void ScheduleScanStateUpdate()
{
    if (!bluetooth::btif::TaskScheduler::Post(bluetooth::btif::BtifTaskLane::CONTROL, []() {
            std::unique_lock<std::mutex> lock(::CoreBleScanner::GetInstance().GetState().scanMutex);
            ScanLockScope scanLockScope(lock);
            ApplyCallerChangeLocked();
        })) {
        HILOGW("drop BLE scan state update: control lane unavailable");
    }
}

void HandleScanParamComplete(uint8_t status)
{
    std::unique_lock<std::mutex> lock(::CoreBleScanner::GetInstance().GetState().scanMutex);
    ScanLockScope scanLockScope(lock);
    HILOGI(
        "BLE scan param complete state=%{public}s status=%{public}d callers=0x%{public}02x",
        ScanStateName(::CoreBleScanner::GetInstance().GetState().scanState), status,
        ::CoreBleScanner::GetInstance().GetState().scanPolicy.GetCallerMask());
    if (::CoreBleScanner::GetInstance().GetState().scanState != BleScanState::SETTING_PARAM) {
        return;
    }
    if (status != BT_SUCCESS) {
        FailScan("param-complete", status, true);
        return;
    }
    if (!NeedScanLocked() || ::CoreBleScanner::GetInstance().GetState().scanFault) {
        CancelScanStageTimeoutLocked();
        ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::IDLE;
        return;
    }
    RequestScanEnable();
}

static void HandleDisableCompleteLocked(uint8_t status)
{
    if (status != BT_SUCCESS && status != HCI_COMMAND_DISALLOWED) {
        FailScan("disable-complete", status);
        return;
    }
    if (status == HCI_COMMAND_DISALLOWED) {
        /* 0x0C on a disable toggle means "already disabled" and is benign.
         * Do not fault or consume a retry/heal budget just because the
         * controller was already off. */
        HILOGI("BLE disable-complete 0x0c treated as already disabled");
        ::CoreBleScanner::GetInstance().GetState().scanning = false;
        CancelScanStageTimeoutLocked();
        ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::IDLE;
    }
    if (!NeedScanLocked() || ::CoreBleScanner::GetInstance().GetState().scanFault) {
        CancelScanStageTimeoutLocked();
        ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::IDLE;
        return;
    }
    RequestScanParam();
}

static void HandleEnableCompleteLocked(uint8_t status)
{
    if (status != BT_SUCCESS) {
        FailScan("enable-complete", status, true);
        return;
    }
    ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::SCANNING;
    ::CoreBleScanner::GetInstance().GetState().scanning = true;
    ::CoreBleScanner::GetInstance().GetState().scanRetryCount = 0;
    ::CoreBleScanner::GetInstance().GetState().scanHealCount = 0;
    ::CoreBleScanner::GetInstance().GetState().scanTrigger = BleScanCaller::NONE;
    CancelScanStageTimeoutLocked();
    HILOGI("BLE scan state=SCANNING");
    if (!NeedScanLocked()) {
        RequestScanStopLocked();
    }
}

static void HandleStopCompleteLocked(uint8_t status)
{
    if (status != BT_SUCCESS && status != HCI_COMMAND_DISALLOWED) {
        FailScan("stop-complete", status);
        return;
    }
    if (status == HCI_COMMAND_DISALLOWED) {
        HILOGI("BLE stop-complete 0x0c treated as already disabled");
        CancelScanStageTimeoutLocked();
    }
    ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::IDLE;
    ::CoreBleScanner::GetInstance().GetState().scanning = false;
    CancelScanStageTimeoutLocked();
    HILOGI("BLE scan state=IDLE");
    if (::CoreBleScanner::GetInstance().GetState().scanReconfigure) {
        ::CoreBleScanner::GetInstance().GetState().scanReconfigure = false;
        HILOGI("BLE scan reconfigure with merged parameters");
    }
    if (NeedScanLocked() && !::CoreBleScanner::GetInstance().GetState().scanFault) {
        AdvanceScanStateLocked();
    }
}

void HandleScanEnableComplete(uint8_t status)
{
    std::unique_lock<std::mutex> lock(::CoreBleScanner::GetInstance().GetState().scanMutex);
    ScanLockScope scanLockScope(lock);
    HILOGI(
        "BLE scan enable complete state=%{public}s status=%{public}d callers=0x%{public}02x",
        ScanStateName(::CoreBleScanner::GetInstance().GetState().scanState), status,
        ::CoreBleScanner::GetInstance().GetState().scanPolicy.GetCallerMask());
    switch (::CoreBleScanner::GetInstance().GetState().scanState) {
        case BleScanState::DISABLING:
            HandleDisableCompleteLocked(status);
            return;
        case BleScanState::ENABLING:
            HandleEnableCompleteLocked(status);
            return;
        case BleScanState::STOPPING:
            HandleStopCompleteLocked(status);
            return;
        default:
            break;
    }
    HILOGI(
        "BLE scan enable complete ignored, state=%{public}s",
        ScanStateName(::CoreBleScanner::GetInstance().GetState().scanState));
}

class BtifBleScanner : public BleScannerInterface {
   public:
    void RegisterCallbacks(ScanningCallbacks *callbacks) override
    {
        (void)callbacks;
        HILOGI("BLE scanner RegisterCallbacks called");
    }

    void RegisterScanner(RegisterCallback callback) override
    {
        int id = AllocScannerId();
        if (id == 0) {
            HILOGE("BLE scanner RegisterScanner: alloc failed");
            if (callback != nullptr) {
                callback(0, BT_STATUS_FAIL);
            }
            return;
        }
        HILOGI("BLE scanner RegisterScanner: alloc scannerId=%{public}d", id);
        if (callback != nullptr) {
            callback(static_cast<uint8_t>(id), BT_STATUS_SUCCESS);
        }
    }

    void Unregister(int scannerId) override
    {
        if (scannerId <= 0) {
            HILOGW("BLE scanner Unregister: invalid scannerId=%{public}d", scannerId);
            return;
        }
        std::lock_guard<std::mutex> lock(scannerIdMutex_);
        auto it = scannerIds_.find(scannerId);
        if (it == scannerIds_.end()) {
            HILOGW("BLE scanner Unregister: scannerId=%{public}d not allocated", scannerId);
            return;
        }
        scannerIds_.erase(it);
        HILOGI("BLE scanner Unregister: released scannerId=%{public}d", scannerId);
    }

    void Scan(bool start) override
    {
        if (start && BtifGetGattScannerCallbacks() == nullptr) {
            HILOGW("BLE scan start dropped: scanner callbacks not registered");
            return;
        }
        bool schedule = false;
        {
            std::lock_guard<std::mutex> lock(::CoreBleScanner::GetInstance().GetState().scanMutex);
            bool active = HasCallerLocked(BleScanCaller::GATT);
            if (start == active) {
                if (start && ::CoreBleScanner::GetInstance().GetState().scanFault) {
                    ::CoreBleScanner::GetInstance().GetState().scanFault = false;
                    schedule = true;
                }
            } else {
                if (start) {
                    if (!NeedScanLocked()) {
                        ResetScanSessionLocked();
                    }
                    AddCallerLocked(BleScanCaller::GATT);
                    ::CoreBleScanner::GetInstance().GetState().scanTrigger = BleScanCaller::GATT;
                    ::CoreBleScanner::GetInstance().GetState().scanFault = false;
                } else {
                    RemoveCallerLocked(BleScanCaller::GATT);
                }
                schedule = true;
            }
        }
        if (schedule) {
            ScheduleScanStateUpdate();
        }
    }

    void ScanFilterParamSetup(
        uint8_t clientIf, uint8_t action, uint8_t filtIndex, std::unique_ptr<btgatt_filt_param_setup_t> filtParam,
        FilterParamSetupCallback callback) override
    {
        CoreApcfScanFilterParamSetup(clientIf, action, filtIndex, filtParam.get(), callback);
    }

    void ScanFilterAdd(int filterIndex, std::vector<ApcfCommand> filters, FilterConfigCallback callback) override
    {
        CoreApcfScanFilterAdd(filterIndex, std::move(filters), callback);
    }

    void ScanFilterClear(int filtIndex, FilterConfigCallback callback) override
    {
        CoreApcfScanFilterClear(filtIndex, callback);
    }

    void ScanFilterEnable(bool enable, EnableCallback callback) override
    {
        CoreApcfScanFilterEnable(enable, callback);
    }

    void SetScanParameters(
        uint32_t scanInterval, uint32_t scanWindow, uint8_t legacy, uint8_t scanPhy,
        std::function<void(uint8_t status)> callback) override
    {
        (void)legacy;
        (void)scanPhy;
        if (scanInterval < bluetooth::btif::kLeScanIntervalMin ||
            scanInterval > bluetooth::btif::kLeScanIntervalMax ||
            scanWindow < bluetooth::btif::kLeScanWindowMin || scanWindow > bluetooth::btif::kLeScanWindowMax ||
            scanWindow > scanInterval) {
            HILOGE("invalid BLE scan parameters interval=%{public}u window=%{public}u", scanInterval, scanWindow);
            if (callback != nullptr) {
                callback(HCI_INVALID_HCI_COMMAND_PARAMETERS);
            }
            return;
        }
        uint16_t interval = static_cast<uint16_t>(scanInterval);
        uint16_t window = static_cast<uint16_t>(scanWindow);
        {
            std::lock_guard<std::mutex> lock(::CoreBleScanner::GetInstance().GetState().scanMutex);
            ::CoreBleScanner::GetInstance().GetState().scanPolicy.SetGattParam({interval, window, true, true});
        }
        ScheduleScanStateUpdate();
        if (callback != nullptr) {
            callback(0);
        }
    }

    void BatchscanConfigStorage(int clientIf, int batchScanFullMax, int batchScanTruncMax,
        int batchScanNotifyThreshold, Callback callback) override
    {
        CoreApcfBatchscanConfigStorage(clientIf, batchScanFullMax, batchScanTruncMax,
            batchScanNotifyThreshold, callback);
    }

    void BatchscanEnable(
        int scanMode, int scanInterval, int scanWindow, int addrType, int discardRule, Callback callback) override
    {
        CoreApcfBatchscanEnable(scanMode, scanInterval, scanWindow, addrType, discardRule, callback);
    }

    void BatchscanDisable(Callback callback) override
    {
        CoreApcfBatchscanDisable(callback);
    }

    void BatchscanReadReports(int clientIf, int scanMode) override
    {
        CoreApcfBatchscanReadReports(clientIf, scanMode);
    }

    void StartSync(
        uint8_t sid, RawAddress address, uint16_t skip, uint16_t timeout, StartSyncCb startCallback,
        SyncReportCb reportCallback, SyncLostCb lostCallback) override
    {
        /* The open stack has no HCI LE Periodic Advertising Create Sync command
         * sender (only the receive-side complete/error handlers exist), so the
         * periodic-advertising-sync feature cannot be driven here. */
        HILOGI("BLE scanner StartSync: sid=%{public}u addr=%{public}s skip=%{public}u timeout=%{public}u "
            "(periodic sync not supported, no-op)",
            sid, BtLogAnonAddr(address.ToString()).c_str(), skip, timeout);
        (void)startCallback;
        (void)reportCallback;
        (void)lostCallback;
    }

    void StopSync(uint16_t handle) override
    {
        HILOGI("BLE scanner StopSync: handle=%{public}u (periodic sync not supported, no-op)", handle);
    }

private:
    int AllocScannerId()
    {
        std::lock_guard<std::mutex> lock(scannerIdMutex_);
        /* Bounded wrap-skip: the id is reported through a uint8_t, so an
         * unbounded counter would alias onto live ids and leak slots when the
         * aliased value is refused by Unregister's guard. */
        int probe = 0;
        int id = nextScannerId_;
        while (scannerIds_.find(id) != scannerIds_.end()) {
            if (++probe > SCANNER_ID_MAX) {
                HILOGE("BLE scanner AllocScannerId: id space exhausted");
                return 0;
            }
            id = (id >= SCANNER_ID_MAX) ? SCANNER_ID_ALLOC_START : id + 1;
        }
        nextScannerId_ = (id >= SCANNER_ID_MAX) ? SCANNER_ID_ALLOC_START : id + 1;
        scannerIds_.insert(id);
        return id;
    }

    int nextScannerId_ = SCANNER_ID_ALLOC_START;
    std::mutex scannerIdMutex_;
    std::set<int> scannerIds_;
};

}  // namespace

BleScannerInterface *BtifGetBleScannerInstance()
{
    static BtifBleScanner instance;
    return &instance;
}

void BtifSetBleDiscoveryParam(uint16_t interval, uint16_t window)
{
    std::lock_guard<std::mutex> lock(::CoreBleScanner::GetInstance().GetState().scanMutex);
    ::CoreBleScanner::GetInstance().GetState().scanPolicy.SetDiscoveryParam({
        interval,
        window,
        false, /* keep scan responses alive for the ADV+SCAN_RSP merge */
        true,
    });
}
void BtifSetBleScanCallerActive(BtifBleScanCaller caller, bool active)
{
    BleScanCaller internal = static_cast<BleScanCaller>(static_cast<uint8_t>(caller));
    bool schedule = false;
    {
        std::lock_guard<std::mutex> lock(::CoreBleScanner::GetInstance().GetState().scanMutex);
        bool current = HasCallerLocked(internal);
        if (current != active) {
            if (active) {
                ActivateScanCallerLocked(internal);
            } else {
                RemoveCallerLocked(internal);
            }
            schedule = true;
        }
    }
    if (schedule) {
        if (internal == BleScanCaller::DISCOVERY) {
            CoreApcfOnDiscoveryDemandChanged(active);
        }
        // Apply outside the caller's lock. The control task owns state transitions
        // and the subsequent GAP calls.
        ScheduleScanStateUpdate();
    }
}

void BtifBleScanRecover()
{
    bool schedule = false;
    {
        std::lock_guard<std::mutex> lock(::CoreBleScanner::GetInstance().GetState().scanMutex);
        HILOGI(
            "BLE scan recover entry state=%{public}s mode=%{public}d fault=%{public}d callers=0x%{public}02x",
            ScanStateName(::CoreBleScanner::GetInstance().GetState().scanState),
            static_cast<int>(::CoreBleScanner::GetInstance().GetState().scanMode),
            ::CoreBleScanner::GetInstance().GetState().scanFault ? 1 : 0,
            ::CoreBleScanner::GetInstance().GetState().scanPolicy.GetCallerMask());
        if (::CoreBleScanner::GetInstance().GetState().scanState == BleScanState::SCANNING &&
            !::CoreBleScanner::GetInstance().GetState().scanFault) {
            HILOGI("BLE scan recover ignored, already SCANNING");
            return;
        }
        CancelScanStageTimeoutLocked();
        ::CoreBleScanner::GetInstance().GetState().scanState = BleScanState::IDLE;
        ::CoreBleScanner::GetInstance().GetState().scanning = false;
        ::CoreBleScanner::GetInstance().GetState().scanFault = false;
        /* The extOnly wedge lock survives recover by design (mirror of
         * bt_dm_scan g_leScanExtOnly, armed by the runtime fallback);
         * only the BT_STACK_TEST hook clears it. */
        ::CoreBleScanner::GetInstance().GetState().scanRetryCount = 0;
        /* The wedge-heal budget is per-session too: a recovered scanner starts
         * with a fresh scanHealCount, matching the fresh scanRetryCount. */
        ::CoreBleScanner::GetInstance().GetState().scanHealCount = 0;
        schedule = true;
    }
    if (schedule) {
        ScheduleScanStateUpdate();
    }
}

#ifdef BT_STACK_TEST
void CoreBleScanner::ResetExtOnlyForTest()
{
    std::lock_guard<std::mutex> lock(::CoreBleScanner::GetInstance().GetState().scanMutex);
    ::CoreBleScanner::GetInstance().GetState().extendedRetryTried = false;
    ::CoreBleScanner::GetInstance().GetState().scanMode = BleScanMode::LEGACY;
}
#endif

extern "C" void BtifInhibitBleScan(uint32_t durationMs)
{
    /* durationMs == 0 would disarm the timerfd (all-zero itimerspec) and the
     * inhibit would never expire; the only contract is a bounded pause. */
    if (durationMs == 0) {
        return;
    }
    {
        /* ScanLockScope pairs the lock with CallGapWithUnlock: the failure path
         * calls ApplyCallerChangeLocked, which may stop/start scanning via GAPIF. */
        std::unique_lock<std::mutex> lock(::CoreBleScanner::GetInstance().GetState().scanMutex);
        ScanLockScope scanLockScope(lock);
        /* Arm first: if the timer cannot be scheduled, leaving scanInhibited=true
         * would pause scanning forever (OCR-18). */
        if (!ArmInhibitTimeoutLocked(durationMs)) {
            ::CoreBleScanner::GetInstance().GetState().scanInhibited = false;
            ApplyCallerChangeLocked();
            return;
        }
        ::CoreBleScanner::GetInstance().GetState().scanInhibited = true;
        HILOGI(
            "BLE scan inhibited %{public}u ms for connect prep state=%{public}s callers=0x%{public}02x",
            durationMs, ScanStateName(::CoreBleScanner::GetInstance().GetState().scanState),
            ::CoreBleScanner::GetInstance().GetState().scanPolicy.GetCallerMask());
    }
    /* Stop without holding scanMutex: GAPIF blocks until the Stack thread
     * drains the stop task and the scan-complete handlers take the same
     * mutex, so holding it across the wait deadlocks. The inhibit gate keeps
     * the stop-completion path from restarting in the gap; the stop itself
     * re-checks the state under the lock. */
    RequestScanStop();
}
BleScannerInterface *CoreBleScanner::GetInterface()
{
    return BtifGetBleScannerInstance();
}
void CoreBleScanner::SetCallerActive(BtifBleScanCaller caller, bool active)
{
    BtifSetBleScanCallerActive(caller, active);
}
void CoreBleScanner::Recover()
{
    BtifBleScanRecover();
}
