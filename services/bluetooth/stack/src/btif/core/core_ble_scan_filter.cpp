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

#include "btif/core/core_ble_scan_filter.h"

#include "btif/common/btif_constants.h"
#include "btif/core/core_ble_scan_filter_internal.h"
#include "btif/core/core_ble_scanner.h"
#include "btm.h"
#include "hci/hci_error.h"
#include "hci/hci_le_vendor_capabilities.h"
#include "hci/hci_le_vendor_packets.h"
#include "hci_vendor_if.h"
#include "log.h"
#include "securec.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <queue>
#include <utility>
#include <vector>

namespace bluetooth {
namespace core {

/* The service layer allocates filter indices starting at MIN_APCF_FILTER_INDEX,
 * so 0-2 stay reserved for the stack; index 2 is the DISCOVERY all-match entry. */
constexpr uint8_t MIN_APCF_FILTER_INDEX = 3;
constexpr uint8_t DISCOVERY_RESERVED_FILTER_INDEX = 2;
/* Bounded replay when an ENABLE command fails: do not spin forever on a
 * controller that permanently rejects the command. */
constexpr uint8_t APCF_ENABLE_RECONCILE_MAX = 3;

namespace {

enum class BleScanFilterPath : uint8_t {
    UNKNOWN = 0,
    APCF = 1,
    SOFT_FILTER = 2,
};

const char *PathToString(BleScanFilterPath path)
{
    switch (path) {
        case BleScanFilterPath::APCF:
            return "APCF";
        case BleScanFilterPath::SOFT_FILTER:
            return "SOFT_FILTER";
        default:
            return "UNKNOWN";
    }
}

struct PendingProbeOperation {
    std::function<void()> exec;
    std::function<void()> onFail;
};

/* Batch scan state machine, protected by g_state.mutex. Vendor HCI commands
 * are sent while holding the lock to keep state transitions atomic;
 * HCIVIF_SendCmd is a non-blocking enqueue, so no deadlock is introduced.
 * All upper-layer callbacks are invoked only after releasing the lock. */
enum BatchScanState {
    BATCH_STATE_IDLE = 0,
    BATCH_STATE_NOT_SUPPORTED,
    BATCH_STATE_DISABLED,
    BATCH_STATE_ENABLING,
    BATCH_STATE_ENABLED,
    BATCH_STATE_DISABLING,
    BATCH_STATE_READING,
    BATCH_STATE_ERROR,
};

enum BatchPendingSubCmd {
    BATCH_SUBCMD_NONE = 0,
    BATCH_SUBCMD_SET_STORAGE,
    BATCH_SUBCMD_SET_SCAN_PARAMS,
};

constexpr size_t BATCH_SCAN_CACHE_MAX = 16 * 1024;
/* Airtime budget for the batch scan path, mirroring bt_dm_le_scan_cap_duty
 * with the new-arch policy default (100 / kScanDutyDenominator). */
constexpr int BATCH_DUTY_BUDGET_PERCENT = 100 / bluetooth::btif::kScanDutyDenominator;
constexpr uint32_t BATCH_DUTY_CAP_WINDOW_SLOTS = 0x0010;
constexpr uint32_t BATCH_DUTY_CAP_INTERVAL_MIN_SLOTS = 0x0050;
constexpr uint32_t DUTY_PERCENT_FULL = 100;

/* APCF command-complete event layout: Status(1) || Subcode(1) || payload. */
constexpr uint8_t APCF_EVT_HDR_LEN = 2;
/* READ_EXT_FEATURES complete carries 2 feature bytes after the header. */
constexpr uint8_t APCF_READ_EXT_FEATURES_RSP_MIN_LEN = 4;

/* Batch scan command-complete event layout: Status(1) || Subcode(1) || payload. */
constexpr uint8_t BATCH_EVT_HDR_LEN = 2;
/* READ_RESULT complete always carries DataRead(1) after the header. */
constexpr uint8_t BATCH_READ_RESULT_HDR_LEN = 3;
/* READ_RESULT minimum: header + DataRead(1) + NumRecords(1). */
constexpr uint8_t BATCH_READ_RESULT_MIN_LEN = 4;
constexpr uint8_t BATCH_EVT_INVALID_FIELD = 0xFF;

/* Reserved DISCOVERY no-condition entry: mirrors the service-layer default
 * gate values so the controller keeps reporting under APCF. */
constexpr uint16_t DISCOVERY_FILTER_FEAT_SELN = 0;
constexpr uint16_t DISCOVERY_FILTER_LIST_LOGIC_TYPE = 0x1111;
constexpr uint8_t DISCOVERY_FILTER_FILT_LOGIC_TYPE = 0x01;
constexpr int8_t DISCOVERY_RSSI_HIGH_THRES_DBM = -128;
constexpr uint8_t DISCOVERY_RSSI_LOW_THRES = 0x10;
constexpr uint16_t DISCOVERY_FOUND_TIMEOUT = 500;
constexpr uint8_t DISCOVERY_FOUND_TIMEOUT_CNT = 128;
constexpr uint16_t DISCOVERY_LOST_TIMEOUT = 2599;

struct DispatchState {
    std::mutex mutex;
    /* Host soft-filter tables (owned here; the scanner report path snapshots
     * them through CoreApcfPassScanFilter). */
    /* Controller-side enable lamp is committed only after the ENABLE command
     * completes; desired is what queued operations intend (OCR-14). */
    bool scanFilterEnabled = false;
    bool desiredScanFilterEnabled = false;
    uint8_t enableReconcileCount = 0;
    std::map<int, std::vector<ApcfCommand>> hostScanFilters;
    std::map<int, btgatt_filt_param_setup_t> hostScanFiltParams;
    std::set<uint8_t> scanFilterIndices;

    /* Vendor capability / filter path. Written by vendor callback threads,
     * read by service threads; atomic by the old design. */
    std::atomic<BleScanFilterPath> filterPath{BleScanFilterPath::UNKNOWN};
    std::atomic<bool> vendorCapsKnown{false};
    std::vector<PendingProbeOperation> pendingProbeOperations;
    bool vendorCallbackRegistered = false;
    bool vendorCallbackRegistrationFailed = false;
    bool apcfExtendedFeaturesKnown = false;

    /* APCF operation queue (serialized, one command in flight). */
    std::queue<ApcfPendingOperation> apcfOpQueue;
    bool apcfOpBusy = false;
    std::map<uint8_t, uint8_t> apcfFilterIndexToScannerId;
    /* Controller-side content bookkeeping (APCF path only): indices known to
     * carry content entries, updated from command completions the way the
     * peer stacks maintain their local filter counters. Drives the clear-path
     * subcode sweep; an index whose add op failed mid-way stays untracked,
     * which only skips a defensive sweep. */
    std::set<uint8_t> apcfContentIndices;

    /* Reserved DISCOVERY all-match entry governance (P1/P2). */
    bool discoveryFilterInstalled = false;
    std::atomic<bool> discoveryDemandHeld{false};

    /* --------------------- Batch Scan (vendor HCI 0xFD56) ------------------ */
    int batchScanRefValue = 0;
    Callback batchScanPendingCallback;
    int batchScanPendingSubCmd = BATCH_SUBCMD_NONE;
    std::vector<uint8_t> batchScanCache;
    uint32_t batchScanTotalRecords = 0;
    uint8_t batchScanOwnAddrType = 0;
    bool batchScanReadPending = false;
    uint8_t batchScanFullMax = 0;
    uint8_t batchScanTruncMax = 0;
    uint8_t batchScanNotifyThreshold = 0;
    uint8_t batchScanScanMode = 0;
    uint8_t batchScanDataRead = 0;
    uint32_t batchScanWindowSlots = 0;
    uint32_t batchScanIntervalSlots = 0;
    uint8_t batchScanDiscardRule = 0;
    int batchScanState = BATCH_STATE_IDLE;
};

DispatchState g_state;

int BatchSendEnableLocked();
int BatchSendSetStorageLocked();
int BatchSendSetScanParamsLocked(uint8_t fullEnabled, uint8_t truncEnabled);
int BatchSendReadResultLocked(uint8_t dataRead);
void HandleBatchCommandComplete(const void *param, uint8_t paramLength);
void HandleBatchCommandFailed();
void ResetBatchScanStateLocked();

void RunPendingProbeOperations();
void ProcessApcfOperationQueueLocked(std::unique_lock<std::mutex> &lock);
void FinishApcfOperationFrontLocked(uint8_t status, uint8_t availSpaces,
    std::unique_lock<std::mutex> &lock);
void ReconcileDiscoveryFilter();
void EnqueueInternalFilterEnableLocked(bool enable, std::unique_lock<std::mutex> &lock);
void EnqueueDiscoveryFilterInstallLocked(std::unique_lock<std::mutex> &lock);

void EnqueueApcfOperationLocked(ApcfPendingOperation op, std::unique_lock<std::mutex> &lock)
{
    g_state.apcfOpQueue.push(std::move(op));
    ProcessApcfOperationQueueLocked(lock);
}

void EnqueueInternalFilterEnableLocked(bool enable, std::unique_lock<std::mutex> &lock)
{
    ApcfPendingOperation op;
    op.internal = true;
    op.enableValue = enable ? 1 : 0;
    uint8_t buf[2] = {};
    uint8_t len = HciLeAdvFilterBuildEnable(buf, sizeof(buf), op.enableValue);
    op.cmds.push_back({LE_ADV_FILTER_SUBCODE_ENABLE, std::vector<uint8_t>(buf, buf + len)});
    /* Only the desired lamp changes at enqueue time; the committed lamp is
     * updated by FinishApcfOperationFrontLocked on success. Back-to-back
     * enqueues still observe the intended state. */
    g_state.desiredScanFilterEnabled = enable;
    g_state.apcfOpQueue.push(std::move(op));
    ProcessApcfOperationQueueLocked(lock);
}

void EnqueueDiscoveryFilterInstallLocked(std::unique_lock<std::mutex> &lock)
{
    ApcfPendingOperation op;
    op.internal = true;
    op.clientIf = 0;
    op.filterIndex = DISCOVERY_RESERVED_FILTER_INDEX;
    op.action = LE_ADV_FILTER_ACTION_ADD;
    if (!g_state.desiredScanFilterEnabled) {
        uint8_t buf[2] = {};
        uint8_t len = HciLeAdvFilterBuildEnable(buf, sizeof(buf), 1);
        op.cmds.push_back({LE_ADV_FILTER_SUBCODE_ENABLE, std::vector<uint8_t>(buf, buf + len)});
        g_state.desiredScanFilterEnabled = true;
    }
    /* No-condition entry, but with the service-layer default gate values:
     * a zeroed struct sets rssiHighThres = 0 (>= 0 dBm) and silently drops
     * every real report. Values mirror the service no-condition filter. */
    btgatt_filt_param_setup_t discoveryParam = {};
    discoveryParam.feat_seln = DISCOVERY_FILTER_FEAT_SELN;
    discoveryParam.list_logic_type = DISCOVERY_FILTER_LIST_LOGIC_TYPE;
    discoveryParam.filt_logic_type = DISCOVERY_FILTER_FILT_LOGIC_TYPE;
    discoveryParam.rssi_high_thres = static_cast<uint8_t>(DISCOVERY_RSSI_HIGH_THRES_DBM);
    discoveryParam.rssi_low_thres = DISCOVERY_RSSI_LOW_THRES;
    discoveryParam.dely_mode = soft_filter::DELIVERY_MODE_IMMEDIATE;
    discoveryParam.found_timeout = DISCOVERY_FOUND_TIMEOUT;
    discoveryParam.found_timeout_cnt = DISCOVERY_FOUND_TIMEOUT_CNT;
    discoveryParam.lost_timeout = DISCOVERY_LOST_TIMEOUT;
    discoveryParam.num_of_tracking_entries = 0;
    op.cmds.push_back({LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        BuildSetFilteringParameters(LE_ADV_FILTER_ACTION_ADD,
            DISCOVERY_RESERVED_FILTER_INDEX, &discoveryParam)});
    EnqueueApcfOperationLocked(std::move(op), lock);
    /* discoveryFilterInstalled is set by the completion path on success. */
}

void ReconcileDiscoveryFilter()
{
    if (g_state.filterPath.load() != BleScanFilterPath::APCF) {
        return;
    }
    std::unique_lock<std::mutex> lock(g_state.mutex);
    const bool want = g_state.discoveryDemandHeld.load();
    if (want == g_state.discoveryFilterInstalled) {
        return;
    }
    if (want) {
        EnqueueDiscoveryFilterInstallLocked(lock);
    } else {
        ApcfPendingOperation op;
        op.internal = true;
        op.clientIf = 0;
        op.filterIndex = DISCOVERY_RESERVED_FILTER_INDEX;
        op.action = LE_ADV_FILTER_ACTION_DELETE;
        op.cmds.push_back({LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
            BuildSetFilteringParameters(LE_ADV_FILTER_ACTION_DELETE,
                DISCOVERY_RESERVED_FILTER_INDEX, nullptr)});
        EnqueueApcfOperationLocked(std::move(op), lock);
        /* The flag resets on DELETE completion so the P1 empty-registry lamp
         * check can fire in that same completion. */
    }
}

void ProcessApcfOperationQueueLocked(std::unique_lock<std::mutex> &lock)
{
    if (g_state.apcfOpBusy || g_state.apcfOpQueue.empty()) {
        return;
    }
    ApcfPendingOperation &op = g_state.apcfOpQueue.front();
    if (op.nextCmdIndex >= op.cmds.size()) {
        g_state.apcfOpQueue.pop();
        ProcessApcfOperationQueueLocked(lock);
        return;
    }
    const ApcfHciCmd &cmd = op.cmds[op.nextCmdIndex++];
    int ret = HCIVIF_SendCmd(LE_ADV_FILTER_OPCODE, cmd.param.data(), cmd.param.size());
    if (ret != BT_SUCCESS) {
        op.nextCmdIndex = op.cmds.size(); /* fail rest */
        FinishApcfOperationFrontLocked(BT_STATUS_FAIL, 0, lock);
        return;
    }
    g_state.apcfOpBusy = true;
}

/* Completion-driven bookkeeping for the popped APCF operation: a fully
 * succeeded content-add marks the index as carrying controller-side entries,
 * and a failed ENABLE against a stale lamp schedules an enable-reconcile.
 * Caller holds g_state.mutex. Returns true when the drain must re-enqueue an
 * internal ENABLE to converge on the desired lamp. */
bool UpdateApcfFrontLampsLocked(uint8_t status, const ApcfPendingOperation &op, bool containsEnable)
{
    if (status == BT_STATUS_SUCCESS && op.hasContentCmds) {
        g_state.apcfContentIndices.insert(op.filterIndex);
    }
    if (!containsEnable) {
        return false;
    }
    if (status == BT_STATUS_SUCCESS) {
        /* Commit only on success; a failed ENABLE leaves the old lamp. */
        g_state.scanFilterEnabled = g_state.desiredScanFilterEnabled;
        g_state.enableReconcileCount = 0;
        return false;
    }
    if (g_state.scanFilterEnabled != g_state.desiredScanFilterEnabled &&
        g_state.enableReconcileCount < APCF_ENABLE_RECONCILE_MAX) {
        g_state.enableReconcileCount++;
        HILOGW("APCF enable failed, reconcile to desired=%{public}d (%{public}u/%{public}u)",
            g_state.desiredScanFilterEnabled ? 1 : 0, g_state.enableReconcileCount, APCF_ENABLE_RECONCILE_MAX);
        return true;
    }
    return false;
}

void FinishApcfOperationFrontLocked(uint8_t status, uint8_t availSpaces,
    std::unique_lock<std::mutex> &lock)
{
    if (g_state.apcfOpQueue.empty()) {
        return;
    }
    ApcfPendingOperation op = std::move(g_state.apcfOpQueue.front());
    g_state.apcfOpQueue.pop();
    g_state.apcfOpBusy = false;

    /* The filter index, not the last subcommand code, identifies the filter
     * being configured; the upper layer recycles entries by index. */
    uint8_t filterIndex = op.filterIndex;
    FilterParamSetupCallback paramSetupCb = std::move(op.paramSetupCb);
    FilterConfigCallback configCb = std::move(op.configCb);
    EnableCallback enableCb = std::move(op.enableCb);
    uint8_t action = op.action;
    uint8_t enableValue = op.enableValue;

    bool containsEnable = false;
    for (const auto &cmd : op.cmds) {
        if (cmd.subcode == LE_ADV_FILTER_SUBCODE_ENABLE) {
            containsEnable = true;
            break;
        }
    }
    bool reconcileEnable = UpdateApcfFrontLampsLocked(status, op, containsEnable);

    /* Invoke the service callback without the lock held (scheme C), then let
     * the queue drain guard resume the next operation under the lock.
     * The exit maps any failure to BT_STATUS_FAIL: a non-zero status here is a
     * raw controller error code or a host failure, never a bt_status_t enum
     * (an enum whitelist leaks: 0x02-0x0E collide with the enum values).
     * Exception: HCI_REPEATED_ATTEMPTS (0x17) passes through - it is the APCF
     * self-heal marker the service layer expects (pinned by unit tests), and
     * it lies outside the collision range. */
    lock.unlock();
    uint8_t cbStatus = (status == BT_STATUS_SUCCESS || status == HCI_REPEATED_ATTEMPTS)
        ? status : BT_STATUS_FAIL;
    if (paramSetupCb) {
        paramSetupCb(0, action, cbStatus);
    } else if (configCb) {
        configCb(filterIndex, availSpaces, action, cbStatus);
    } else if (enableCb) {
        enableCb(enableValue, cbStatus);
    }
    lock.lock();
    ProcessApcfOperationQueueLocked(lock);
    if (reconcileEnable) {
        EnqueueInternalFilterEnableLocked(g_state.desiredScanFilterEnabled, lock);
    }
}

void RunPendingProbeOperations()
{
    std::vector<PendingProbeOperation> pending;
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        pending = std::move(g_state.pendingProbeOperations);
    }
    for (auto &op : pending) {
        if (op.exec) {
            op.exec();
        }
    }
    /* The filter path is resolved now: reconcile the reserved DISCOVERY entry
     * against the live demand. Covers flips that raced the first filter call. */
    ReconcileDiscoveryFilter();
}

void RunWhenVendorCapsKnown(const std::function<void()> &exec, const std::function<void()> &onFail)
{
    if (g_state.vendorCapsKnown.load()) {
        exec();
        return;
    }
    std::unique_lock<std::mutex> lock(g_state.mutex);
    if (g_state.vendorCapsKnown.load()) {
        lock.unlock();
        exec();
        return;
    }
    PendingProbeOperation ppo;
    ppo.exec = exec;
    ppo.onFail = onFail;
    g_state.pendingProbeOperations.push_back(std::move(ppo));
}

void HandleVendorCapabilitiesComplete(const void *param, uint8_t paramLength)
{
    BleScanFilterPath path = BleScanFilterPath::UNKNOWN;
    bool needReadExtFeatures = false;
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        HciLeVendorCapabilitiesParse(param, paramLength);
        if (HciLeVendorCapabilitiesIsApcfSupported() &&
            HciLeVendorCapabilitiesGetMaxFilter() >= MIN_APCF_FILTER_INDEX) {
            path = BleScanFilterPath::APCF;
            g_state.filterPath = path;
            if (!g_state.apcfExtendedFeaturesKnown) {
                needReadExtFeatures = true;
            }
        } else {
            path = BleScanFilterPath::SOFT_FILTER;
            g_state.filterPath = path;
        }
        g_state.vendorCapsKnown = true;
        HILOGI("BLE-SCAN-FILTER-PATH=%{public}s", PathToString(path));
    }
    /* The dm-era DmUpdateLocalLeFeaturesTotalTrackable went away with the dm
     * layer; the total-trackable feature has no consumer in this branch. */
    if (needReadExtFeatures) {
        ApcfPendingOperation op;
        uint8_t buf[1] = {};
        uint8_t len = HciLeAdvFilterBuildReadExtendedFeatures(buf, sizeof(buf));
        op.cmds.push_back({LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES,
            std::vector<uint8_t>(buf, buf + len)});
        std::unique_lock<std::mutex> lock(g_state.mutex);
        g_state.apcfOpQueue.push(std::move(op));
        ProcessApcfOperationQueueLocked(lock);
    }
    RunPendingProbeOperations();
}

void HandleVendorCapabilitiesFailure()
{
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        HILOGE("Vendor capabilities probe failed, fall back to soft filter");
        HciLeVendorCapabilitiesClear();
        g_state.vendorCapsKnown = true;
        g_state.filterPath = BleScanFilterPath::SOFT_FILTER;
    }
    RunPendingProbeOperations();
}

/* 0x17 self-heal continuation: must run before the index mapping block below,
 * otherwise the not-yet-rebuilt ADD index would be mis-registered as active.
 * Returns true when this event was consumed by the resync continuation. */
bool HandleApcfResyncLocked(ApcfPendingOperation &op, uint8_t status,
    std::unique_lock<std::mutex> &lock)
{
    if (!op.resyncPending) {
        return false;
    }
    op.resyncPending = false;
    if (status == 0) {
        op.cmds = std::move(op.resyncOrigCmds);
        op.resyncOrigCmds.clear();
        op.nextCmdIndex = 0;
        g_state.apcfOpBusy = false;
        ProcessApcfOperationQueueLocked(lock);
    } else {
        FinishApcfOperationFrontLocked(op.resyncOrigStatus, 0, lock);
    }
    return true;
}

/* Firmware keeps a stale entry on this filter index and rejects the repeated
 * ADD (0x17): delete it once, then re-drive the original commands.
 * Returns true when the compensating DELETE was kicked off. */
bool HandleApcfRepeatedAttemptsLocked(ApcfPendingOperation &op, uint8_t status, uint8_t subcode,
    bool more, std::unique_lock<std::mutex> &lock)
{
    if (status != HCI_REPEATED_ATTEMPTS || more ||
        subcode != LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM ||
        op.action != LE_ADV_FILTER_ACTION_ADD || op.resyncTried) {
        return false;
    }
    HILOGW("HandleApcfCommandComplete: 0x17 on param ADD, resync via DELETE (filterIndex=%{public}u)",
        op.filterIndex);
    op.resyncTried = true;
    op.resyncPending = true;
    op.resyncOrigStatus = status;
    op.resyncOrigCmds = op.cmds;
    op.cmds.clear();
    op.cmds.push_back({LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        BuildSetFilteringParameters(LE_ADV_FILTER_ACTION_DELETE, op.filterIndex, nullptr)});
    op.nextCmdIndex = 0;
    g_state.apcfOpBusy = false;
    ProcessApcfOperationQueueLocked(lock);
    return true;
}

void UpdateApcfFilterIndexMapLocked(ApcfPendingOperation &op)
{
    if (op.action == LE_ADV_FILTER_ACTION_ADD) {
        g_state.apcfFilterIndexToScannerId[op.filterIndex] = op.clientIf;
    } else if (op.action == LE_ADV_FILTER_ACTION_DELETE) {
        g_state.apcfFilterIndexToScannerId.erase(op.filterIndex);
        /* The parameter DELETE removes the whole filter, content included. */
        g_state.apcfContentIndices.erase(op.filterIndex);
    } else if (op.action == LE_ADV_FILTER_ACTION_CLEAR) {
        g_state.apcfFilterIndexToScannerId.clear();
        g_state.apcfContentIndices.clear();
    }
}

void ReconcileDiscoveryAfterParamLocked(ApcfPendingOperation &op,
    std::unique_lock<std::mutex> &lock)
{
    if (op.action == LE_ADV_FILTER_ACTION_CLEAR && g_state.discoveryFilterInstalled &&
        g_state.discoveryDemandHeld.load()) {
        /* CLEAR (0xFF) wipes every controller-side entry, including the
         * reserved DISCOVERY index; reinstall it. Both the flag and the
         * live demand are required: a release that landed while the
         * CLEAR was in flight already has its DELETE queued behind us,
         * and reinstalling here would resurrect the entry. */
        EnqueueDiscoveryFilterInstallLocked(lock);
    } else if ((op.action == LE_ADV_FILTER_ACTION_DELETE ||
                op.action == LE_ADV_FILTER_ACTION_CLEAR) &&
               g_state.apcfFilterIndexToScannerId.empty() &&
               !g_state.discoveryFilterInstalled && g_state.desiredScanFilterEnabled) {
        /* Last entry deleted while the lamp is still on: some
         * controllers report nothing while APCF is enabled with an
         * empty registry. Turn the lamp off. */
        EnqueueInternalFilterEnableLocked(false, lock);
    }
}

void UpdateDiscoveryEntryLocked(ApcfPendingOperation &op, std::unique_lock<std::mutex> &lock)
{
    if (op.action == LE_ADV_FILTER_ACTION_ADD) {
        g_state.discoveryFilterInstalled = true;
        if (!g_state.desiredScanFilterEnabled) {
            /* An ENABLE(0) booked while this install was in flight
             * (empty-registry lamp-off decided before this ADD
             * completed) left the entry registered under a dark lamp:
             * bring the lamp back so the entry takes effect. */
            EnqueueInternalFilterEnableLocked(true, lock);
        }
    } else if (op.action == LE_ADV_FILTER_ACTION_DELETE) {
        g_state.discoveryFilterInstalled = false;
        if (g_state.apcfFilterIndexToScannerId.empty() && g_state.desiredScanFilterEnabled) {
            /* Reserved entry removed and no service entry left: the
             * P1 lamp-off check, reached with the flag already reset. */
            EnqueueInternalFilterEnableLocked(false, lock);
        }
    }
}

/* SET_FILTERING_PARAM completion: refresh the service filter-index map or the
 * reserved DISCOVERY entry, depending on who owns the operation. Fires on the
 * parameter subcode alone: a clear op may carry a best-effort sweep tail, and
 * its bookkeeping must not wait for the tail (a tail subcode would never
 * pass the subcode check anyway). */
void ApplyApcfParamCompleteLocked(ApcfPendingOperation &op, uint8_t status, uint8_t subcode,
    bool more, std::unique_lock<std::mutex> &lock)
{
    (void)more;
    if (status != 0 || subcode != LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM) {
        return;
    }
    if (!op.internal) {
        UpdateApcfFilterIndexMapLocked(op);
        ReconcileDiscoveryAfterParamLocked(op, lock);
    } else {
        UpdateDiscoveryEntryLocked(op, lock);
    }
}

void NoteApcfExtFeaturesLocked(uint8_t status, uint8_t subcode, bool more, uint8_t paramLength)
{
    if (status == 0 && !more && subcode == LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES &&
        paramLength >= APCF_READ_EXT_FEATURES_RSP_MIN_LEN) {
        g_state.apcfExtendedFeaturesKnown = true;
    }
}

/* Available-spaces byte only follows non-ENABLE completions with commands. */
uint8_t ApcfCompleteAvailSpaces(const ApcfPendingOperation &op, uint8_t status, uint8_t subcode,
    const void *param, uint8_t paramLength)
{
    if (status == 0 && !op.cmds.empty() &&
        subcode != LE_ADV_FILTER_SUBCODE_ENABLE &&
        subcode != LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES) {
        return HciLeAdvFilterParseAvailableSpaces(param, paramLength);
    }
    return 0;
}

void HandleApcfCommandComplete(const void *param, uint8_t paramLength)
{
    std::unique_lock<std::mutex> lock(g_state.mutex);
    if (g_state.apcfOpQueue.empty() || !g_state.apcfOpBusy) {
        return;
    }
    if (paramLength < APCF_EVT_HDR_LEN) {
        HILOGE("HandleApcfCommandComplete: malformed event length=%{public}u", paramLength);
        FinishApcfOperationFrontLocked(BT_STATUS_FAIL, 0, lock);
        return;
    }
    ApcfPendingOperation &op = g_state.apcfOpQueue.front();
    uint8_t status = HciLeAdvFilterParseStatus(param);
    bool more = (op.nextCmdIndex < op.cmds.size());
    uint8_t subcode = HciLeAdvFilterParseSubcode(param, paramLength);

    if (HandleApcfResyncLocked(op, status, lock)) {
        return;
    }
    if (HandleApcfRepeatedAttemptsLocked(op, status, subcode, more, lock)) {
        return;
    }
    /* Best-effort tail (clear-path subcode sweep): the decisive parameter
     * command already succeeded, so a rejected sweep command is logged and
     * swallowed instead of failing the operation. */
    const size_t doneIndex = op.nextCmdIndex - 1;
    if (op.bestEffortFrom != APCF_BEST_EFFORT_NONE && doneIndex >= op.bestEffortFrom &&
        status != 0) {
        HILOGW("APCF sweep subcode=%{public}02x status=%{public}02x ignored (best-effort)",
            subcode, status);
        status = 0;
    }
    ApplyApcfParamCompleteLocked(op, status, subcode, more, lock);
    NoteApcfExtFeaturesLocked(status, subcode, more, paramLength);
    uint8_t availSpaces = ApcfCompleteAvailSpaces(op, status, subcode, param, paramLength);
    if (status != 0) {
        FinishApcfOperationFrontLocked(status, availSpaces, lock);
    } else if (more) {
        g_state.apcfOpBusy = false;
        ProcessApcfOperationQueueLocked(lock);
    } else {
        FinishApcfOperationFrontLocked(BT_STATUS_SUCCESS, availSpaces, lock);
    }
}

void OnVendorCommandComplete(uint16_t opCode, const void *param, uint8_t paramLength)
{
    if (opCode == LE_GET_VENDOR_CAPABILITIES_OPCODE) {
        HandleVendorCapabilitiesComplete(param, paramLength);
        return;
    }
    if (opCode == LE_ADV_FILTER_OPCODE) {
        HandleApcfCommandComplete(param, paramLength);
        return;
    }
    if (opCode == LE_BATCH_SCAN_OPCODE) {
        HandleBatchCommandComplete(param, paramLength);
    }
}

void OnVendorCommandFailed(uint16_t opCode, uint8_t status)
{
    HILOGE("Vendor command failed: opCode=%{public}04x status=%{public}02x", opCode, status);
    if (opCode == LE_GET_VENDOR_CAPABILITIES_OPCODE) {
        HandleVendorCapabilitiesFailure();
        return;
    }
    if (opCode == LE_ADV_FILTER_OPCODE) {
        std::unique_lock<std::mutex> lock(g_state.mutex);
        if (!g_state.apcfOpBusy || g_state.apcfOpQueue.empty()) {
            return;
        }
        FinishApcfOperationFrontLocked(BT_STATUS_FAIL, 0, lock);
        return;
    }
    if (opCode == LE_BATCH_SCAN_OPCODE) {
        HandleBatchCommandFailed();
    }
}

void OnVendorClosed()
{
    std::vector<PendingProbeOperation> pending;
    std::vector<ApcfPendingOperation> apcfOps;
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        pending = std::move(g_state.pendingProbeOperations);
        while (!g_state.apcfOpQueue.empty()) {
            apcfOps.push_back(std::move(g_state.apcfOpQueue.front()));
            g_state.apcfOpQueue.pop();
        }
        g_state.apcfOpBusy = false;

        HciLeVendorCapabilitiesClear();
        ResetBatchScanStateLocked();

        g_state.vendorCallbackRegistered = false;
        g_state.vendorCallbackRegistrationFailed = false;
        g_state.vendorCapsKnown = false;
        g_state.filterPath = BleScanFilterPath::UNKNOWN;
        g_state.apcfExtendedFeaturesKnown = false;
        g_state.apcfFilterIndexToScannerId.clear();
        g_state.apcfContentIndices.clear();
        /* The controller APCF state is gone with the adapter: the lamp flag
         * and the reserved-entry flag must restart from the true values. */
        g_state.scanFilterEnabled = false;
        g_state.discoveryFilterInstalled = false;
        g_state.discoveryDemandHeld.store(false);
    }

    for (auto &ppo : pending) {
        if (ppo.onFail) {
            ppo.onFail();
        }
    }
    for (auto &op : apcfOps) {
        if (op.paramSetupCb) {
            op.paramSetupCb(0, op.action, BT_STATUS_FAIL);
        } else if (op.configCb) {
            op.configCb(op.filterIndex, 0, op.action, BT_STATUS_FAIL);
        } else if (op.enableCb) {
            op.enableCb(op.enableValue, BT_STATUS_FAIL);
        }
    }
}

void HandleThresholdSubevent()
{
    const btgatt_scanner_callbacks_t *callbacks = nullptr;
    int refValue = 0;
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        callbacks = BtifGetGattScannerCallbacks();
        refValue = g_state.batchScanRefValue;
    }
    if (callbacks != nullptr && callbacks->batchscan_threshold_cb != nullptr) {
        callbacks->batchscan_threshold_cb(refValue);
    }
}

bool ResolveTrackingScannerIdLocked(uint8_t filterIndex, uint8_t &scannerId)
{
    auto it = g_state.apcfFilterIndexToScannerId.find(filterIndex);
    if (it == g_state.apcfFilterIndexToScannerId.end()) {
        HILOGW("VSE 0x56 filter_index=%{public}u not registered, drop", filterIndex);
        return false;
    }
    scannerId = it->second;
    return true;
}

void HandleTrackingSubevent(const void *payload, uint8_t length)
{
    HciLeAdvFilterTrackEvent track = {};
    if (!HciLeAdvFilterParseTrackingEvent(payload, length, &track)) {
        HILOGW("VSE 0x56 malformed length=%{public}u", length);
        return;
    }

    const btgatt_scanner_callbacks_t *callbacks = BtifGetGattScannerCallbacks();
    uint8_t scannerId = 0;
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        if (!ResolveTrackingScannerIdLocked(track.filterIndex, scannerId)) {
            return;
        }
    }
    if (callbacks == nullptr || callbacks->track_adv_event_cb == nullptr) {
        return;
    }

    btgatt_track_adv_info_t info = {};
    info.client_if = scannerId;
    info.filt_index = track.filterIndex;
    info.advertiser_state = track.advertiserState;
    info.advertiser_info_present = track.advertiserInfoPresent;
    info.addr_type = track.addrType;
    if (memcpy_s(info.bd_addr.address, sizeof(info.bd_addr.address),
            track.address, sizeof(track.address)) != EOK) {
        return;
    }
    info.tx_power = track.txPower;
    info.rssi_value = track.rssi;
    info.time_stamp = track.timeStamp;
    /* The data pointers reference the VSE payload, which stays valid through
     * this synchronous callback; the contract does not allow retaining them. */
    info.adv_pkt_len = track.advPktLen;
    info.p_adv_pkt_data = const_cast<uint8_t *>(track.advPktData);
    info.scan_rsp_len = track.scanRspLen;
    info.p_scan_rsp_data = const_cast<uint8_t *>(track.scanRspData);
    callbacks->track_adv_event_cb(&info);
}

void OnVendorSpecificEvent(uint8_t subevent, const void *payload, uint8_t length)
{
    if (subevent == LE_VSE_SUBCODE_THRESHOLD) {
        HandleThresholdSubevent();
        return;
    }

    if (subevent != LE_VSE_SUBCODE_TRACKING) {
        return;
    }
    HandleTrackingSubevent(payload, length);
}

HCIVendorEventCallback g_vendorEventCallback = {};

void OnVendorCommandCompleteStatic(uint16_t opCode, const void *param, uint8_t paramLength, void *context)
{
    (void)context;
    OnVendorCommandComplete(opCode, param, paramLength);
}

void OnVendorCommandFailedStatic(uint16_t opCode, uint8_t status, void *context)
{
    (void)context;
    OnVendorCommandFailed(opCode, status);
}

void OnVendorClosedStatic(void *context)
{
    (void)context;
    OnVendorClosed();
}

void OnVendorSpecificEventStatic(uint8_t subevent, const void *payload, uint8_t length, void *context)
{
    (void)context;
    OnVendorSpecificEvent(subevent, payload, length);
}

int BatchSendEnableLocked()
{
    uint8_t buf[2];
    uint8_t len = HciLeBatchScanBuildEnable(buf, sizeof(buf), 1);
    return HCIVIF_SendCmd(LE_BATCH_SCAN_OPCODE, buf, len);
}

int BatchSendSetStorageLocked()
{
    uint8_t buf[4];
    uint8_t len = HciLeBatchScanBuildSetStorageParams(
        buf, sizeof(buf), g_state.batchScanFullMax, g_state.batchScanTruncMax,
        g_state.batchScanNotifyThreshold);
    return HCIVIF_SendCmd(LE_BATCH_SCAN_OPCODE, buf, len);
}

int BatchSendSetScanParamsLocked(uint8_t fullEnabled, uint8_t truncEnabled)
{
    uint8_t buf[12];
    uint8_t len = HciLeBatchScanBuildSetScanParams(
        buf, sizeof(buf), fullEnabled, truncEnabled,
        g_state.batchScanWindowSlots, g_state.batchScanIntervalSlots,
        g_state.batchScanOwnAddrType, g_state.batchScanDiscardRule);
    return HCIVIF_SendCmd(LE_BATCH_SCAN_OPCODE, buf, len);
}

int BatchSendReadResultLocked(uint8_t dataRead)
{
    uint8_t buf[2];
    uint8_t len = HciLeBatchScanBuildReadResult(buf, sizeof(buf), dataRead);
    return HCIVIF_SendCmd(LE_BATCH_SCAN_OPCODE, buf, len);
}

void ResetBatchScanStateLocked()
{
    HciLeBatchScanClearCapability();
    g_state.batchScanState = BATCH_STATE_IDLE;
    g_state.batchScanRefValue = 0;
    g_state.batchScanPendingCallback = nullptr;
    g_state.batchScanPendingSubCmd = BATCH_SUBCMD_NONE;
    g_state.batchScanCache.clear();
    g_state.batchScanTotalRecords = 0;
    g_state.batchScanReadPending = false;
}

struct BatchReadAction {
    bool doReport = false;
    bool doReadAgain = false;
    bool doPendingRead = false;
    int pendingReadClientIf = 0;
    const btgatt_scanner_callbacks_t *callbacks = nullptr;
    int refValue = 0;
    uint8_t reportFormat = 0;
    uint32_t total = 0;
    std::vector<uint8_t> reportData;
};

BatchReadAction BuildBatchReadActionLocked(const void *param, uint8_t paramLength)
{
    BatchReadAction action;
    if (g_state.batchScanState != BATCH_STATE_READING) {
        return action;
    }

    uint8_t dataRead = HciLeBatchScanParseDataRead(param);
    uint8_t numRecords = HciLeBatchScanParseNumRecords(param);
    uint8_t rawLen = 0;
    const uint8_t *raw = HciLeBatchScanParseRawData(param, paramLength, &rawLen);

    action.reportFormat = dataRead;
    if (numRecords == 0) {
        action.callbacks = BtifGetGattScannerCallbacks();
        action.refValue = g_state.batchScanRefValue;
        action.total = g_state.batchScanTotalRecords;
        action.reportData = std::move(g_state.batchScanCache);
        g_state.batchScanTotalRecords = 0;
        action.doReport = true;
        action.doPendingRead = g_state.batchScanReadPending;
        g_state.batchScanReadPending = false;
        g_state.batchScanState = BATCH_STATE_ENABLED;
        action.pendingReadClientIf = g_state.batchScanRefValue;
    } else {
        if (raw != nullptr && rawLen != 0) {
            g_state.batchScanCache.insert(g_state.batchScanCache.end(), raw, raw + rawLen);
        }
        g_state.batchScanTotalRecords += numRecords;
        if (g_state.batchScanCache.size() >= BATCH_SCAN_CACHE_MAX) {
            action.callbacks = BtifGetGattScannerCallbacks();
            action.refValue = g_state.batchScanRefValue;
            action.total = g_state.batchScanTotalRecords;
            action.reportData = std::move(g_state.batchScanCache);
            g_state.batchScanTotalRecords = 0;
            action.doReport = true;
            action.doPendingRead = g_state.batchScanReadPending;
            g_state.batchScanReadPending = false;
            g_state.batchScanState = BATCH_STATE_ENABLED;
            action.pendingReadClientIf = g_state.batchScanRefValue;
        } else {
            action.doReadAgain = true;
        }
    }
    return action;
}

void ExecuteBatchReadAction(BatchReadAction action)
{
    if (action.doReport && action.callbacks != nullptr &&
        action.callbacks->batchscan_reports_cb != nullptr) {
        action.callbacks->batchscan_reports_cb(action.refValue, BT_STATUS_SUCCESS,
            action.reportFormat, static_cast<int>(action.total), std::move(action.reportData));
    }
    if (action.doReadAgain) {
        int ret;
        const btgatt_scanner_callbacks_t *failCallbacks = nullptr;
        int failRefValue = 0;
        uint8_t failReportFormat = 0;
        {
            std::lock_guard<std::mutex> lock(g_state.mutex);
            g_state.batchScanDataRead = action.reportFormat;
            ret = BatchSendReadResultLocked(action.reportFormat);
            if (ret != BT_SUCCESS) {
                g_state.batchScanState = BATCH_STATE_ERROR;
                g_state.batchScanReadPending = false;
                failCallbacks = BtifGetGattScannerCallbacks();
                failRefValue = g_state.batchScanRefValue;
                failReportFormat = action.reportFormat;
            }
        }
        if (ret != BT_SUCCESS && failCallbacks != nullptr &&
            failCallbacks->batchscan_reports_cb != nullptr) {
            failCallbacks->batchscan_reports_cb(failRefValue, BT_STATUS_FAIL, failReportFormat, 0, {});
        }
    } else if (action.doPendingRead) {
        CoreApcfBatchscanReadReports(action.pendingReadClientIf, action.reportFormat);
    }
}

/* Deferred effects of a batch command-complete, executed after the lock
 * is released (upper-layer callbacks must not run under the lock). */
struct BatchCompleteOutcome {
    Callback cbToCall;
    uint8_t cbStatus = BT_STATUS_SUCCESS;
    bool callCb = false;
    BatchReadAction readAction;
    bool haveReadAction = false;
    const btgatt_scanner_callbacks_t *readCallbacks = nullptr;
    int readRefValue = 0;
    uint8_t readReportFormat = 0;
    bool reportReadFail = false;
};

/* Fail the pending setup operation and hand its callback to the caller. */
void BatchAbortPendingOpLocked(uint8_t status, BatchCompleteOutcome &out)
{
    out.cbToCall = std::move(g_state.batchScanPendingCallback);
    g_state.batchScanPendingSubCmd = BATCH_SUBCMD_NONE;
    g_state.batchScanState = BATCH_STATE_ERROR;
    out.cbStatus = status;
    out.callCb = true;
}

/* DataRead byte position in a READ_RESULT complete; fall back to the last
 * requested format when the event is too short to carry it. */
uint8_t BatchPickDataRead(const void *param, uint8_t paramLength)
{
    return (paramLength >= BATCH_READ_RESULT_HDR_LEN) ?
        HciLeBatchScanParseDataRead(param) : g_state.batchScanDataRead;
}

void HandleBatchStatusFailureLocked(const void *param, uint8_t paramLength,
    BatchCompleteOutcome &out)
{
    bool wasReading = (g_state.batchScanState == BATCH_STATE_READING);
    g_state.batchScanPendingSubCmd = BATCH_SUBCMD_NONE;
    g_state.batchScanState = BATCH_STATE_ERROR;
    g_state.batchScanCache.clear();
    g_state.batchScanTotalRecords = 0;
    g_state.batchScanReadPending = false;

    uint8_t subcode = (paramLength >= BATCH_EVT_HDR_LEN) ? HciLeBatchScanParseSubcode(param)
                                                         : BATCH_EVT_INVALID_FIELD;
    if (subcode == LE_BATCH_SCAN_SUBCODE_READ_RESULT || wasReading) {
        out.readCallbacks = BtifGetGattScannerCallbacks();
        out.readRefValue = g_state.batchScanRefValue;
        out.readReportFormat = BatchPickDataRead(param, paramLength);
        out.reportReadFail = true;
    } else {
        out.cbToCall = std::move(g_state.batchScanPendingCallback);
        out.cbStatus = BT_STATUS_FAIL;
        out.callCb = true;
    }
}

void HandleBatchEnableCompleteLocked(BatchCompleteOutcome &out)
{
    if (g_state.batchScanPendingSubCmd == BATCH_SUBCMD_SET_STORAGE) {
        if (BatchSendSetStorageLocked() != BT_SUCCESS) {
            BatchAbortPendingOpLocked(BT_STATUS_FAIL, out);
        }
        return;
    }
    if (g_state.batchScanPendingSubCmd == BATCH_SUBCMD_SET_SCAN_PARAMS) {
        uint8_t fullEnabled = (g_state.batchScanScanMode == LE_BATCH_SCAN_FORMAT_FULL) ? 1 : 0;
        if (BatchSendSetScanParamsLocked(fullEnabled, 0) != BT_SUCCESS) {
            BatchAbortPendingOpLocked(BT_STATUS_FAIL, out);
        }
        return;
    }
    /* ENABLE complete without a pending setup sub-command: protocol drift. */
    BatchAbortPendingOpLocked(BT_STATUS_FAIL, out);
}

void HandleBatchSetStorageCompleteLocked(BatchCompleteOutcome &out)
{
    out.cbToCall = std::move(g_state.batchScanPendingCallback);
    g_state.batchScanPendingSubCmd = BATCH_SUBCMD_NONE;
    g_state.batchScanState = BATCH_STATE_ENABLED;
    out.cbStatus = BT_STATUS_SUCCESS;
    out.callCb = true;
}

void HandleBatchSetScanParamsCompleteLocked(BatchCompleteOutcome &out)
{
    out.cbToCall = std::move(g_state.batchScanPendingCallback);
    g_state.batchScanPendingSubCmd = BATCH_SUBCMD_NONE;
    if (g_state.batchScanState == BATCH_STATE_DISABLING) {
        g_state.batchScanState = BATCH_STATE_DISABLED;
    } else {
        g_state.batchScanState = BATCH_STATE_ENABLED;
    }
    g_state.batchScanCache.clear();
    g_state.batchScanTotalRecords = 0;
    g_state.batchScanReadPending = false;
    out.cbStatus = BT_STATUS_SUCCESS;
    out.callCb = true;
}

void HandleBatchReadResultCompleteLocked(const void *param, uint8_t paramLength,
    BatchCompleteOutcome &out)
{
    if (paramLength < BATCH_READ_RESULT_MIN_LEN) {
        /* malformed READ_RESULT: status + subcode + data_read + num_records */
        g_state.batchScanPendingSubCmd = BATCH_SUBCMD_NONE;
        g_state.batchScanState = BATCH_STATE_ERROR;
        g_state.batchScanCache.clear();
        g_state.batchScanTotalRecords = 0;
        g_state.batchScanReadPending = false;
        out.readCallbacks = BtifGetGattScannerCallbacks();
        out.readRefValue = g_state.batchScanRefValue;
        out.readReportFormat = BatchPickDataRead(param, paramLength);
        out.reportReadFail = true;
        return;
    }
    out.readAction = BuildBatchReadActionLocked(param, paramLength);
    out.haveReadAction = true;
}

void HandleBatchCommandComplete(const void *param, uint8_t paramLength)
{
    BatchCompleteOutcome out;
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        if (g_state.batchScanState == BATCH_STATE_IDLE) {
            return;
        }

        uint8_t status = (paramLength >= BATCH_EVT_HDR_LEN) ? HciLeBatchScanParseStatus(param)
                                                            : BATCH_EVT_INVALID_FIELD;
        if (status != 0) {
            HandleBatchStatusFailureLocked(param, paramLength, out);
        } else {
            uint8_t subcode = HciLeBatchScanParseSubcode(param);
            if (subcode == LE_BATCH_SCAN_SUBCODE_ENABLE) {
                HandleBatchEnableCompleteLocked(out);
            } else if (subcode == LE_BATCH_SCAN_SUBCODE_SET_STORAGE_PARAMS) {
                HandleBatchSetStorageCompleteLocked(out);
            } else if (subcode == LE_BATCH_SCAN_SUBCODE_SET_SCAN_PARAMS) {
                HandleBatchSetScanParamsCompleteLocked(out);
            } else if (subcode == LE_BATCH_SCAN_SUBCODE_READ_RESULT) {
                HandleBatchReadResultCompleteLocked(param, paramLength, out);
            }
        }
    }

    if (out.haveReadAction) {
        ExecuteBatchReadAction(std::move(out.readAction));
        return;
    }

    if (out.reportReadFail && out.readCallbacks != nullptr &&
        out.readCallbacks->batchscan_reports_cb != nullptr) {
        out.readCallbacks->batchscan_reports_cb(out.readRefValue, BT_STATUS_FAIL,
            out.readReportFormat, 0, {});
    }

    if (out.callCb && out.cbToCall) {
        out.cbToCall(out.cbStatus);
    }
}

void HandleBatchCommandFailed()
{
    Callback cb;
    const btgatt_scanner_callbacks_t *readCallbacks = nullptr;
    int readRefValue = 0;
    uint8_t readReportFormat = 0;
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        if (g_state.batchScanState == BATCH_STATE_READING) {
            readCallbacks = BtifGetGattScannerCallbacks();
            readRefValue = g_state.batchScanRefValue;
            readReportFormat = g_state.batchScanDataRead;
        } else {
            cb = std::move(g_state.batchScanPendingCallback);
        }
        g_state.batchScanPendingSubCmd = BATCH_SUBCMD_NONE;
        g_state.batchScanState = BATCH_STATE_ERROR;
        g_state.batchScanCache.clear();
        g_state.batchScanTotalRecords = 0;
        g_state.batchScanReadPending = false;
    }
    if (readCallbacks != nullptr && readCallbacks->batchscan_reports_cb != nullptr) {
        readCallbacks->batchscan_reports_cb(readRefValue, BT_STATUS_FAIL, readReportFormat, 0, {});
    }
    if (cb) {
        cb(BT_STATUS_FAIL);
    }
}

/* Soft-filter branches of the four filter entry points. */
void RunScanFilterParamSetupSoftFilter(uint8_t action, uint8_t filtIndex,
    const btgatt_filt_param_setup_t *filtParam, FilterParamSetupCallback cb)
{
    uint8_t status = BT_STATUS_FAIL;
    bool mutated = false;
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        status = soft_filter::ApplyScanFilterParamAction(action, filtIndex, filtParam,
            g_state.hostScanFilters, g_state.hostScanFiltParams, g_state.scanFilterIndices, mutated);
    }
    if (status == BT_STATUS_SUCCESS && mutated) {
        soft_filter::ClearRpaResolveCache();
    }
    if (cb != nullptr) {
        cb(0, action, status);
    }
}

void RunScanFilterAddSoftFilter(int filterIndex, std::vector<ApcfCommand> filters, FilterConfigCallback cb)
{
    uint8_t status = BT_STATUS_FAIL;
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        status = soft_filter::ApplyScanFilterAdd(filterIndex, std::move(filters),
            g_state.hostScanFilters, g_state.scanFilterIndices);
    }
    if (status == BT_STATUS_SUCCESS) {
        soft_filter::ClearRpaResolveCache();
    }
    if (cb != nullptr) {
        cb(filterIndex, 0, 0, status);
    }
}

bool ApcfFiltersContainIrk(const std::vector<ApcfCommand> &filters)
{
    return !std::all_of(filters.begin(), filters.end(),
        [](const ApcfCommand &f) { return !soft_filter::IrkIsPresent(f.irk); });
}

void RunScanFilterAddApcf(int filterIndex, std::vector<ApcfCommand> filters,
    FilterConfigCallback callback)
{
    /* Same bound as ParamSetupRejectedByCaps: maxFilter is a count of filter
     * indices, so index >= count is out of range. */
    if (filterIndex >= HciLeVendorCapabilitiesGetMaxFilter()) {
        if (callback != nullptr) {
            callback(static_cast<uint8_t>(filterIndex), 0, LE_ADV_FILTER_ACTION_ADD, BT_STATUS_UNSUPPORTED);
        }
        return;
    }
    ApcfPendingOperation op;
    op.filterIndex = static_cast<uint8_t>(filterIndex);
    op.hasContentCmds = true;
    op.configCb = callback;
    for (const auto &f : filters) {
        if (!AppendApcfCommandToOperation(op, f)) {
            HILOGE("ScanFilterAdd: build APCF command failed for filterIndex=%{public}d", filterIndex);
            if (callback != nullptr) {
                callback(filterIndex, 0, 0, BT_STATUS_FAIL);
            }
            return;
        }
    }
    std::unique_lock<std::mutex> lock(g_state.mutex);
    EnqueueApcfOperationLocked(std::move(op), lock);
}

/* ConfigStorage / Enable share one reconfigure prologue: store the pending
 * parameters and enter the ENABLING phase. Returns the previous state so the
 * caller picks the first vendor command (already-enabled controllers take the
 * direct SET_* command; the others must go through ENABLE first). */
int BatchPrepareReconfigureLocked(int clientIf, uint8_t pendingSubCmd,
    uint8_t fullMax, uint8_t truncMax, uint8_t notifyThreshold, Callback callback)
{
    const int prevState = g_state.batchScanState;
    g_state.batchScanRefValue = clientIf;
    g_state.batchScanFullMax = fullMax;
    g_state.batchScanTruncMax = truncMax;
    g_state.batchScanNotifyThreshold = notifyThreshold;
    g_state.batchScanPendingCallback = callback;
    g_state.batchScanPendingSubCmd = pendingSubCmd;
    g_state.batchScanState = BATCH_STATE_ENABLING;
    return prevState;
}

int BatchPrepareScanParamsLocked(int scanMode, int scanInterval, int scanWindow, int discardRule,
    Callback callback)
{
    const int prevState = g_state.batchScanState;
    g_state.batchScanScanMode = static_cast<uint8_t>(scanMode);
    g_state.batchScanWindowSlots = static_cast<uint32_t>(scanWindow);
    g_state.batchScanIntervalSlots = static_cast<uint32_t>(scanInterval);
    g_state.batchScanOwnAddrType = BTM_GetOwnAddressType();
    g_state.batchScanDiscardRule = static_cast<uint8_t>(discardRule);
    g_state.batchScanPendingCallback = callback;
    g_state.batchScanPendingSubCmd = BATCH_SUBCMD_SET_SCAN_PARAMS;
    g_state.batchScanState = BATCH_STATE_ENABLING;
    return prevState;
}

/* Shared tail for the first send of a reconfigure: on failure move to ERROR
 * and take the pending callback over for the caller to invoke. */
bool BatchCompleteFirstSendLocked(int sendRet, Callback &cbToCall)
{
    if (sendRet == BT_SUCCESS) {
        return true;
    }
    g_state.batchScanState = BATCH_STATE_ERROR;
    g_state.batchScanPendingSubCmd = BATCH_SUBCMD_NONE;
    cbToCall = std::move(g_state.batchScanPendingCallback);
    return false;
}

/* Enter DISABLING from a stable state: drop the cached reports and stop
 * scanning. On failure move to ERROR and take the pending callback. */
bool BatchBeginDisableLocked(Callback callback, Callback &failCb)
{
    g_state.batchScanPendingCallback = callback;
    g_state.batchScanPendingSubCmd = BATCH_SUBCMD_NONE;
    g_state.batchScanState = BATCH_STATE_DISABLING;
    g_state.batchScanCache.clear();
    g_state.batchScanTotalRecords = 0;
    g_state.batchScanReadPending = false;
    if (BatchSendSetScanParamsLocked(0, 0) == BT_SUCCESS) {
        return true;
    }
    g_state.batchScanState = BATCH_STATE_ERROR;
    failCb = std::move(g_state.batchScanPendingCallback);
    return false;
}

/* Decision of a ReadReports request, made under the lock. */
struct ReadReportsPlan {
    const btgatt_scanner_callbacks_t *callbacks = nullptr;
    int refValue = 0;
    bool reportStatusNow = false;
    int reportStatus = BT_STATUS_SUCCESS;
    bool readPending = false;
    bool send = false;
    uint8_t dataRead = 0;
};

void PlanBatchReadReportsLocked(int clientIf, int scanMode, ReadReportsPlan &plan)
{
    plan.callbacks = BtifGetGattScannerCallbacks();
    plan.refValue = clientIf;
    switch (g_state.batchScanState) {
        case BATCH_STATE_NOT_SUPPORTED:
        case BATCH_STATE_IDLE:
            plan.reportStatusNow = true;
            plan.reportStatus = BT_STATUS_UNSUPPORTED;
            return;
        case BATCH_STATE_ENABLING:
        case BATCH_STATE_DISABLING:
            plan.reportStatusNow = true;
            plan.reportStatus = BT_STATUS_NOT_READY;
            return;
        case BATCH_STATE_READING:
            plan.readPending = true;
            g_state.batchScanReadPending = true;
            g_state.batchScanRefValue = clientIf;
            return;
        case BATCH_STATE_ENABLED:
            if (scanMode != LE_BATCH_SCAN_FORMAT_FULL &&
                scanMode != LE_BATCH_SCAN_FORMAT_TRUNCATED) {
                plan.reportStatusNow = true;
                plan.reportStatus = BT_STATUS_FAIL;
                return;
            }
            plan.send = true;
            plan.dataRead = static_cast<uint8_t>(scanMode);
            g_state.batchScanRefValue = clientIf;
            return;
        default:
            plan.reportStatusNow = true;
            plan.reportStatus = BT_STATUS_FAIL;
            return;
    }
}

/* Issue READ_RESULT; on failure move to ERROR and report BT_STATUS_FAIL. */
void DispatchBatchReadResult(uint8_t dataRead)
{
    const btgatt_scanner_callbacks_t *failCallbacks = nullptr;
    int failRefValue = 0;
    int ret;
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        g_state.batchScanDataRead = dataRead;
        ret = BatchSendReadResultLocked(dataRead);
        if (ret != BT_SUCCESS) {
            g_state.batchScanState = BATCH_STATE_ERROR;
            g_state.batchScanReadPending = false;
            failCallbacks = BtifGetGattScannerCallbacks();
            failRefValue = g_state.batchScanRefValue;
        } else {
            g_state.batchScanState = BATCH_STATE_READING;
        }
    }
    if (ret != BT_SUCCESS && failCallbacks != nullptr &&
        failCallbacks->batchscan_reports_cb != nullptr) {
        failCallbacks->batchscan_reports_cb(failRefValue, BT_STATUS_FAIL, dataRead, 0, {});
    }
}

/* Clamp window/interval to the airtime budget (percent of the interval).
 * Returns BT_STATUS_SUCCESS or BT_STATUS_FAIL for invalid input; 64-bit
 * intermediates avoid overflow at INT_MAX (OCR-17). */
uint8_t ClampBatchScanDuty(int &scanInterval, int &scanWindow)
{
    if (scanInterval <= 0 || scanWindow <= 0 || scanWindow > scanInterval) {
        HILOGE("BatchscanEnable: invalid window=%{public}d interval=%{public}d", scanWindow, scanInterval);
        return BT_STATUS_FAIL;
    }
    uint64_t window = static_cast<uint64_t>(scanWindow);
    uint64_t interval = static_cast<uint64_t>(scanInterval);
    const uint64_t budget = static_cast<uint64_t>(BATCH_DUTY_BUDGET_PERCENT);
    if (budget == 0) {
        return BT_STATUS_FAIL;
    }
    if (window * DUTY_PERCENT_FULL <= interval * budget) {
        return BT_STATUS_SUCCESS;
    }
    window = (window < BATCH_DUTY_CAP_WINDOW_SLOTS) ? window : BATCH_DUTY_CAP_WINDOW_SLOTS;
    uint64_t onBudget = (window * DUTY_PERCENT_FULL + budget - 1) / budget; /* round up */
    interval = (onBudget > BATCH_DUTY_CAP_INTERVAL_MIN_SLOTS) ? onBudget
                                                               : BATCH_DUTY_CAP_INTERVAL_MIN_SLOTS;
    if (window > UINT32_MAX || interval > UINT32_MAX) {
        return BT_STATUS_FAIL;
    }
    HILOGI("BatchscanEnable: airtime budget window=%{public}llu interval=%{public}llu budget=%{public}d%%",
        static_cast<unsigned long long>(window), static_cast<unsigned long long>(interval), BATCH_DUTY_BUDGET_PERCENT);
    scanWindow = static_cast<int>(window);
    scanInterval = static_cast<int>(interval);
    return BT_STATUS_SUCCESS;
}

/* APCF ADD pre-checks against vendor capabilities: report UNSUPPORTED and
 * return true when the request must be dropped. No lock is taken. */
bool ParamSetupRejectedByCaps(uint8_t action, uint8_t filtIndex,
    const btgatt_filt_param_setup_t &filtParam, FilterParamSetupCallback callback)
{
    if (action == LE_ADV_FILTER_ACTION_ADD && filtIndex >= HciLeVendorCapabilitiesGetMaxFilter()) {
        if (callback != nullptr) {
            callback(0, action, BT_STATUS_UNSUPPORTED);
        }
        return true;
    }
    if (action == LE_ADV_FILTER_ACTION_ADD && filtParam.dely_mode == soft_filter::DELIVERY_MODE_ON_FOUND &&
        !HciLeVendorCapabilitiesIsTrackingSupported()) {
        if (callback != nullptr) {
            callback(0, action, BT_STATUS_UNSUPPORTED);
        }
        return true;
    }
    return false;
}

/* Build the SET_FILTERING_PARAM operation and enqueue it. The ENABLE(1) prepend
 * mutates desired state under the lock; the caller's callback is never invoked
 * with the lock held. */
void EnqueueParamSetupOperation(uint8_t clientIf, uint8_t action, uint8_t filtIndex,
    const btgatt_filt_param_setup_t &filtParam, FilterParamSetupCallback callback)
{
    ApcfPendingOperation op;
    op.clientIf = clientIf;
    op.filterIndex = filtIndex;
    op.action = action;
    op.paramSetupCb = callback;
    op.cmds.push_back({LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        BuildSetFilteringParameters(action, filtIndex, &filtParam)});
    {
        std::unique_lock<std::mutex> lock(g_state.mutex);
        if (action == LE_ADV_FILTER_ACTION_ADD && !g_state.desiredScanFilterEnabled) {
            /* Lamp is off but a filter is being configured: prepend
             * ENABLE(1). Covers the service-layer latch that never
             * re-sends enable after the registry went empty. */
            uint8_t buf[2] = {};
            uint8_t len = HciLeAdvFilterBuildEnable(buf, sizeof(buf), 1);
            op.cmds.insert(op.cmds.begin(),
                {LE_ADV_FILTER_SUBCODE_ENABLE, std::vector<uint8_t>(buf, buf + len)});
            g_state.desiredScanFilterEnabled = true;
        }
        EnqueueApcfOperationLocked(std::move(op), lock);
    }
}

}  // namespace

void CoreApcfEnsureVendorCallbackRegistered()
{
    bool needRunPending = false;
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        if (g_state.vendorCallbackRegistered) {
            return;
        }
        g_vendorEventCallback = {};
        g_vendorEventCallback.hciCommandCompleteEvent = OnVendorCommandCompleteStatic;
        g_vendorEventCallback.hciCommandFailedEvent = OnVendorCommandFailedStatic;
        g_vendorEventCallback.hciVendorClosed = OnVendorClosedStatic;
        g_vendorEventCallback.hciVendorSpecificEvent = OnVendorSpecificEventStatic;
        if (HCIVIF_RegisterVendorEventCallback(&g_vendorEventCallback, nullptr) != BT_SUCCESS) {
            HILOGE("Vendor event callback registration failed");
            g_state.vendorCallbackRegistrationFailed = true;
            g_state.vendorCapsKnown = true;
            g_state.filterPath = BleScanFilterPath::SOFT_FILTER;
            needRunPending = true;
            return;
        }
        g_state.vendorCallbackRegistered = true;
        g_state.vendorCallbackRegistrationFailed = false;
        if (HCIVIF_SendCmd(LE_GET_VENDOR_CAPABILITIES_OPCODE, NULL, 0) != BT_SUCCESS) {
            HILOGE("Send vendor capabilities probe failed");
            g_state.vendorCapsKnown = true;
            g_state.filterPath = BleScanFilterPath::SOFT_FILTER;
            needRunPending = true;
        }
    }
    if (needRunPending) {
        RunPendingProbeOperations();
    }
}

void CoreApcfScanFilterParamSetup(uint8_t clientIf, int action, int filtIndex,
    const btgatt_filt_param_setup_t *filtParam, FilterParamSetupCallback callback)
{
    uint8_t delyMode = filtParam ? filtParam->dely_mode : 0;
    int8_t rssiHigh = filtParam ? static_cast<int8_t>(filtParam->rssi_high_thres) : 0;
    HILOGI("ScanFilterParamSetup: clientIf=%{public}u action=%{public}d filtIndex=%{public}d "
        "delyMode=%{public}u rssiHigh=%{public}d", clientIf, action, filtIndex, delyMode, rssiHigh);

    /* Validate before narrowing: 258 would wrap to the reserved index 2. */
    if (action < 0 || action > LE_ADV_FILTER_ACTION_CLEAR || filtIndex < MIN_APCF_FILTER_INDEX ||
        filtIndex > UINT8_MAX) {
        HILOGE("ScanFilterParamSetup: invalid action=%{public}d filtIndex=%{public}d", action, filtIndex);
        if (callback != nullptr) {
            callback(0, action > 0 && action <= UINT8_MAX ? static_cast<uint8_t>(action) : 0, BT_STATUS_PARM_INVALID);
        }
        return;
    }

    CoreApcfEnsureVendorCallbackRegistered();

    auto exec = [clientIf, action = static_cast<uint8_t>(action), filtIndex = static_cast<uint8_t>(filtIndex),
        filtParam = filtParam ? *filtParam : btgatt_filt_param_setup_t{}, callback]() mutable {
        if (g_state.filterPath.load() == BleScanFilterPath::SOFT_FILTER) {
            RunScanFilterParamSetupSoftFilter(action, filtIndex, &filtParam, callback);
            return;
        }
        if (ParamSetupRejectedByCaps(action, filtIndex, filtParam, callback)) {
            return;
        }
        EnqueueParamSetupOperation(clientIf, action, filtIndex, filtParam, callback);
    };
    RunWhenVendorCapsKnown(exec, [callback, action]() {
        if (callback != nullptr) {
            callback(0, action, BT_STATUS_FAIL);
        }
    });
}

void CoreApcfScanFilterAdd(int filterIndex, std::vector<ApcfCommand> filters, FilterConfigCallback callback)
{
    HILOGI("ScanFilterAdd: filterIndex=%{public}d filterCnt=%{public}zu", filterIndex, filters.size());

    /* Mirrors Clear: MIN_APCF_FILTER_INDEX and below are reserved, and an int
     * wider than uint8 would wrap into a reserved index. */
    if (filterIndex < MIN_APCF_FILTER_INDEX || filterIndex > UINT8_MAX) {
        HILOGE("ScanFilterAdd: invalid filterIndex=%{public}d", filterIndex);
        if (callback != nullptr) {
            callback(0, 0, 0, BT_STATUS_PARM_INVALID);
        }
        return;
    }

    if (filters.empty()) {
        /* Empty filter content means no additional match condition (allow-all):
         * the filtering parameters are already set up, nothing to send. */
        HILOGI("ScanFilterAdd: empty filter list, treat as allow-all success");
        if (callback != nullptr) {
            callback(0, 0, 0, BT_STATUS_SUCCESS);
        }
        return;
    }

    CoreApcfEnsureVendorCallbackRegistered();

    auto exec = [filterIndex, filters = std::move(filters), callback]() mutable {
        if (g_state.filterPath.load() == BleScanFilterPath::SOFT_FILTER) {
            RunScanFilterAddSoftFilter(filterIndex, std::move(filters), callback);
            return;
        }
        if (ApcfFiltersContainIrk(filters)) {
            /* APCF IRK support needs resolving-list management; the soft
             * filter resolves RPAs in the host instead. */
            HILOGW("ScanFilterAdd: IRK filter not supported in APCF path");
            if (callback != nullptr) {
                callback(0, 0, 0, BT_STATUS_UNSUPPORTED);
            }
            return;
        }
        RunScanFilterAddApcf(filterIndex, std::move(filters), callback);
    };
    RunWhenVendorCapsKnown(exec, [callback, filterIndex]() {
        if (callback != nullptr) {
            callback(0, 0, 0, BT_STATUS_FAIL);
        }
    });
}

/* Append one CLEAR for every APCF content subcode. Used on the clear path
 * when the completion-driven bookkeeping says the filter carried entries, so
 * a controller that retains entries after the parameter CLEAR/DELETE is
 * swept back into sync (unknown subcodes are ignored by controllers).
 * Wire shape matches the vendor builders' CLEAR branch:
 * [subcode, CLEAR, filterIndex]. */
static void AppendSubcodeClearCommands(ApcfPendingOperation &op, uint8_t filterIndex)
{
    static constexpr uint8_t kContentSubcodes[] = {
        LE_ADV_FILTER_SUBCODE_BROADCASTER_ADDRESS,
        LE_ADV_FILTER_SUBCODE_SERVICE_UUID,
        LE_ADV_FILTER_SUBCODE_SERVICE_SOL_UUID,
        LE_ADV_FILTER_SUBCODE_LOCAL_NAME,
        LE_ADV_FILTER_SUBCODE_MANUFACTURER_DATA,
        LE_ADV_FILTER_SUBCODE_SERVICE_DATA,
    };
    for (uint8_t subcode : kContentSubcodes) {
        ApcfHciCmd cmd;
        cmd.subcode = subcode;
        cmd.param = {subcode, LE_ADV_FILTER_ACTION_CLEAR, filterIndex};
        op.cmds.push_back(std::move(cmd));
    }
}

static void ApcfScanFilterClearExec(int filtIndex, FilterConfigCallback callback)
{
    bool hadEntries = false;
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        /* Completion-driven controller-side bookkeeping: the soft-filter
         * tables are empty on the APCF path and cannot answer this. */
        if (filtIndex == static_cast<int>(soft_filter::FILTER_INDEX_ALL)) {
            hadEntries = !g_state.apcfContentIndices.empty();
        } else {
            hadEntries = g_state.apcfContentIndices.find(static_cast<uint8_t>(filtIndex)) !=
                g_state.apcfContentIndices.end();
        }
        soft_filter::ApplyScanFilterClear(filtIndex, g_state.hostScanFilters,
            g_state.hostScanFiltParams, g_state.scanFilterIndices);
    }
    soft_filter::ClearRpaResolveCache();

    if (g_state.filterPath.load() != BleScanFilterPath::APCF) {
        if (callback != nullptr) {
            callback(0, 0, 0, BT_STATUS_SUCCESS);
        }
        return;
    }

    /* Minimal-set CLEAR policy: always issue the parameter CLEAR/DELETE.
     * When the completion-driven bookkeeping says the filter carried
     * content entries, sweep the content subcodes as a best-effort tail:
     * some controllers retain per-subcode entries after the parameter
     * command, and a rejected sweep must not fail the clear. CLEAR_ALL
     * has no tail: 0xFF is only defined for the parameter command, and
     * the parameter CLEAR is the all-index nuclear option. */
    ApcfPendingOperation op;
    op.filterIndex = static_cast<uint8_t>(filtIndex);
    uint8_t action = (filtIndex == static_cast<int>(soft_filter::FILTER_INDEX_ALL))
                         ? LE_ADV_FILTER_ACTION_CLEAR
                         : LE_ADV_FILTER_ACTION_DELETE;
    op.action = action;
    op.configCb = callback;
    op.cmds.push_back({LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        BuildSetFilteringParameters(action, static_cast<uint8_t>(filtIndex), nullptr)});
    if (hadEntries && filtIndex != static_cast<int>(soft_filter::FILTER_INDEX_ALL)) {
        AppendSubcodeClearCommands(op, static_cast<uint8_t>(filtIndex));
        op.bestEffortFrom = 1;
    }
    std::unique_lock<std::mutex> lock(g_state.mutex);
    EnqueueApcfOperationLocked(std::move(op), lock);
}

void CoreApcfScanFilterClear(int filtIndex, FilterConfigCallback callback)
{
    HILOGI("ScanFilterClear: filtIndex=%{public}d", filtIndex);

    /* 0xFF is CLEAR_ALL; everything below MIN_APCF_FILTER_INDEX is reserved
     * by the stack and must not be reachable from an application call. */
    if (filtIndex < MIN_APCF_FILTER_INDEX || filtIndex > UINT8_MAX) {
        HILOGE("ScanFilterClear: invalid filtIndex=%{public}d", filtIndex);
        if (callback != nullptr) {
            callback(0, 0, 0, BT_STATUS_PARM_INVALID);
        }
        return;
    }

    CoreApcfEnsureVendorCallbackRegistered();

    auto exec = [filtIndex, callback]() { ApcfScanFilterClearExec(filtIndex, callback); };
    RunWhenVendorCapsKnown(exec, [callback]() {
        if (callback != nullptr) {
            callback(0, 0, 0, BT_STATUS_FAIL);
        }
    });
}

void CoreApcfScanFilterEnable(bool enable, EnableCallback callback)
{
    HILOGI("ScanFilterEnable: enable=%{public}d", enable ? 1 : 0);
    CoreApcfEnsureVendorCallbackRegistered();

    auto exec = [enable, callback]() {
        bool softPath = g_state.filterPath.load() != BleScanFilterPath::APCF;
        {
            std::lock_guard<std::mutex> lock(g_state.mutex);
            g_state.desiredScanFilterEnabled = enable;
            /* No controller command on the soft-filter path, so the change is
             * committed immediately. */
            if (softPath) {
                g_state.scanFilterEnabled = enable;
                g_state.enableReconcileCount = 0;
            }
        }
        if (softPath) {
            if (callback != nullptr) {
                callback(enable ? 1 : 0, BT_STATUS_SUCCESS);
            }
            return;
        }
        ApcfPendingOperation op;
        op.enableValue = enable ? 1 : 0;
        op.enableCb = [callback, enable](uint8_t, uint8_t status) {
            if (callback != nullptr) {
                callback(enable ? 1 : 0, status);
            }
        };
        uint8_t buf[2] = {};
        uint8_t len = HciLeAdvFilterBuildEnable(buf, sizeof(buf), op.enableValue);
        op.cmds.push_back({LE_ADV_FILTER_SUBCODE_ENABLE, std::vector<uint8_t>(buf, buf + len)});
        std::unique_lock<std::mutex> lock(g_state.mutex);
        EnqueueApcfOperationLocked(std::move(op), lock);
    };
    RunWhenVendorCapsKnown(exec, [callback, enable]() {
        if (callback != nullptr) {
            callback(enable ? 1 : 0, BT_STATUS_FAIL);
        }
    });
}

bool CoreApcfPassScanFilter(const RawAddress &bda, uint8_t reportAddrType,
    const uint8_t *advData, size_t advLen, int8_t rssi)
{
    if (g_state.filterPath.load() == BleScanFilterPath::APCF) {
        /* The controller pre-filtered; forward everything. */
        return true;
    }
    bool enabled = false;
    std::map<int, std::vector<ApcfCommand>> filtersCopy;
    std::map<int, btgatt_filt_param_setup_t> paramsCopy;
    {
        std::lock_guard<std::mutex> lock(g_state.mutex);
        enabled = g_state.scanFilterEnabled;
        filtersCopy = g_state.hostScanFilters;
        paramsCopy = g_state.hostScanFiltParams;
    }
    return soft_filter::PassHostSoftFilterSnapshot(enabled, filtersCopy, paramsCopy,
        bda, reportAddrType, advData, advLen, rssi);
}

/* Locked state transition behind BatchscanConfigStorage; semantics match
 * BatchscanEnableTransitionLocked. */
static uint8_t BatchscanConfigTransitionLocked(int clientIf, int batchScanFullMax,
    int batchScanTruncMax, int batchScanNotifyThreshold, Callback callback, Callback &cbToCall)
{
    std::lock_guard<std::mutex> lock(g_state.mutex);
    switch (g_state.batchScanState) {
        case BATCH_STATE_NOT_SUPPORTED:
            return BT_STATUS_UNSUPPORTED;
        case BATCH_STATE_ENABLING:
        case BATCH_STATE_DISABLING:
        case BATCH_STATE_READING:
            return BT_STATUS_NOT_READY;
        default:
            break;
    }
    int prevState = BatchPrepareReconfigureLocked(clientIf, BATCH_SUBCMD_SET_STORAGE,
        static_cast<uint8_t>(batchScanFullMax), static_cast<uint8_t>(batchScanTruncMax),
        static_cast<uint8_t>(batchScanNotifyThreshold), callback);
    int ret = (prevState == BATCH_STATE_ENABLED) ? BatchSendSetStorageLocked()
                                                 : BatchSendEnableLocked();
    (void)BatchCompleteFirstSendLocked(ret, cbToCall);
    return BT_STATUS_SUCCESS;
}

static void ExecuteBatchscanConfigStorage(int clientIf, int batchScanFullMax,
    int batchScanTruncMax, int batchScanNotifyThreshold, Callback callback)
{
    if (!HciLeVendorCapabilitiesIsBatchScanSupported()) {
        if (callback != nullptr) {
            callback(BT_STATUS_UNSUPPORTED);
        }
        return;
    }
    Callback cbToCall;
    uint8_t earlyStatus = BatchscanConfigTransitionLocked(clientIf, batchScanFullMax,
        batchScanTruncMax, batchScanNotifyThreshold, callback, cbToCall);
    if (earlyStatus != BT_STATUS_SUCCESS) {
        if (callback != nullptr) {
            callback(earlyStatus);
        }
        return;
    }
    if (cbToCall) {
        cbToCall(BT_STATUS_FAIL);
    }
}

void CoreApcfBatchscanConfigStorage(int clientIf, int batchScanFullMax, int batchScanTruncMax,
    int batchScanNotifyThreshold, Callback callback)
{
    HILOGI("BatchscanConfigStorage: clientIf=%{public}d full=%{public}d trunc=%{public}d notify=%{public}d",
        clientIf, batchScanFullMax, batchScanTruncMax, batchScanNotifyThreshold);
    if (batchScanFullMax < 0 || batchScanFullMax > 0xFF ||
        batchScanTruncMax < 0 || batchScanTruncMax > 0xFF ||
        batchScanNotifyThreshold < 0 || batchScanNotifyThreshold > 0xFF) {
        HILOGE("BatchscanConfigStorage: parameter out of uint8 range");
        if (callback != nullptr) {
            callback(BT_STATUS_FAIL);
        }
        return;
    }
    CoreApcfEnsureVendorCallbackRegistered();

    RunWhenVendorCapsKnown(
        [clientIf, batchScanFullMax, batchScanTruncMax, batchScanNotifyThreshold, callback]() {
            ExecuteBatchscanConfigStorage(clientIf, batchScanFullMax, batchScanTruncMax,
                batchScanNotifyThreshold, callback);
        },
        [callback]() {
            if (callback != nullptr) {
                callback(BT_STATUS_UNSUPPORTED);
            }
        });
}

/* Locked state transition behind BatchscanEnable: returns the early-return
 * status (BT_STATUS_SUCCESS when the transition ran), and sets cbToCall when
 * the first HCI send failed. */
static uint8_t BatchscanEnableTransitionLocked(int scanMode, int scanInterval, int scanWindow,
    int discardRule, Callback callback, Callback &cbToCall)
{
    std::lock_guard<std::mutex> lock(g_state.mutex);
    switch (g_state.batchScanState) {
        case BATCH_STATE_NOT_SUPPORTED:
            return BT_STATUS_UNSUPPORTED;
        case BATCH_STATE_ENABLING:
        case BATCH_STATE_DISABLING:
        case BATCH_STATE_READING:
            return BT_STATUS_NOT_READY;
        default:
            break;
    }
    int prevState = BatchPrepareScanParamsLocked(scanMode, scanInterval, scanWindow,
        discardRule, callback);
    int ret = (prevState == BATCH_STATE_ENABLED) ? BatchSendSetScanParamsLocked(1, 0)
                                                 : BatchSendEnableLocked();
    (void)BatchCompleteFirstSendLocked(ret, cbToCall);
    return BT_STATUS_SUCCESS;
}

static void ExecuteBatchscanEnable(int scanMode, int scanInterval, int scanWindow,
    int discardRule, Callback callback)
{
    if (!HciLeVendorCapabilitiesIsBatchScanSupported() || scanMode != LE_BATCH_SCAN_FORMAT_FULL) {
        if (callback != nullptr) {
            callback(BT_STATUS_UNSUPPORTED);
        }
        return;
    }
    Callback cbToCall;
    uint8_t earlyStatus = BatchscanEnableTransitionLocked(scanMode, scanInterval, scanWindow,
        discardRule, callback, cbToCall);
    if (earlyStatus != BT_STATUS_SUCCESS) {
        if (callback != nullptr) {
            callback(earlyStatus);
        }
        return;
    }
    if (cbToCall) {
        cbToCall(BT_STATUS_FAIL);
    }
}

void CoreApcfBatchscanEnable(int scanMode, int scanInterval, int scanWindow, int addrType,
    int discardRule, Callback callback)
{
    (void)addrType;
    HILOGI("BatchscanEnable: scanMode=%{public}d interval=%{public}d window=%{public}d discard=%{public}d",
        scanMode, scanInterval, scanWindow, discardRule);
    if (scanInterval < 0 || scanWindow < 0 || (discardRule != 0 && discardRule != 1)) {
        HILOGE("BatchscanEnable: invalid scan parameter");
        if (callback != nullptr) {
            callback(BT_STATUS_FAIL);
        }
        return;
    }
    /* Batch scan programs the controller through the vendor opcode, bypassing
     * the LE scan arbiter: apply the same airtime budget here (bt_by used the
     * board-config percent; the board config went away with the dm layer, so
     * the new-arch policy denominator applies, same as the core scanner). */
    uint8_t dutyStatus = ClampBatchScanDuty(scanInterval, scanWindow);
    if (dutyStatus != BT_STATUS_SUCCESS) {
        if (callback != nullptr) {
            callback(dutyStatus);
        }
        return;
    }
    CoreApcfEnsureVendorCallbackRegistered();

    RunWhenVendorCapsKnown(
        [scanMode, scanInterval, scanWindow, discardRule, callback]() {
            ExecuteBatchscanEnable(scanMode, scanInterval, scanWindow, discardRule, callback);
        },
        [callback]() {
            if (callback != nullptr) {
                callback(BT_STATUS_UNSUPPORTED);
            }
        });
}

void CoreApcfBatchscanDisable(Callback callback)
{
    HILOGI("BatchscanDisable");
    CoreApcfEnsureVendorCallbackRegistered();

    auto exec = [callback]() {
        bool noOp = false;
        bool fail = false;
        bool earlyReturn = false;
        uint8_t earlyStatus = 0;
        Callback cbToCall;
        {
            std::lock_guard<std::mutex> lock(g_state.mutex);
            switch (g_state.batchScanState) {
                case BATCH_STATE_IDLE:
                    noOp = true;
                    break;
                case BATCH_STATE_NOT_SUPPORTED:
                    earlyReturn = true;
                    earlyStatus = BT_STATUS_UNSUPPORTED;
                    break;
                case BATCH_STATE_ENABLING:
                case BATCH_STATE_DISABLING:
                case BATCH_STATE_READING:
                    earlyReturn = true;
                    earlyStatus = BT_STATUS_NOT_READY;
                    break;
                default:
                    fail = !BatchBeginDisableLocked(callback, cbToCall);
                    break;
            }
        }
        if (earlyReturn) {
            if (callback != nullptr) {
                callback(earlyStatus);
            }
            return;
        }
        if (noOp) {
            if (callback != nullptr) {
                callback(BT_STATUS_SUCCESS);
            }
        } else if (fail && cbToCall) {
            cbToCall(BT_STATUS_FAIL);
        }
    };

    RunWhenVendorCapsKnown(exec, [callback]() {
        if (callback != nullptr) {
            callback(BT_STATUS_FAIL);
        }
    });
}

void CoreApcfBatchscanReadReports(int clientIf, int scanMode)
{
    HILOGI("BatchscanReadReports: clientIf=%{public}d scanMode=%{public}d", clientIf, scanMode);
    CoreApcfEnsureVendorCallbackRegistered();

    auto exec = [clientIf, scanMode]() {
        ReadReportsPlan plan;
        {
            std::lock_guard<std::mutex> lock(g_state.mutex);
            PlanBatchReadReportsLocked(clientIf, scanMode, plan);
        }

        if (plan.reportStatusNow && plan.callbacks != nullptr &&
            plan.callbacks->batchscan_reports_cb != nullptr) {
            plan.callbacks->batchscan_reports_cb(plan.refValue, plan.reportStatus, 0, 0, {});
        }
        if (plan.readPending) {
            return;
        }

        if (plan.send) {
            DispatchBatchReadResult(plan.dataRead);
        }
    };

    RunWhenVendorCapsKnown(exec, std::function<void()>());
}

bool CoreApcfIsPathSelected()
{
    return g_state.filterPath.load() == BleScanFilterPath::APCF;
}

void CoreApcfOnDiscoveryDemandChanged(bool demandHeld)
{
    CoreApcfEnsureVendorCallbackRegistered();
    g_state.discoveryDemandHeld.store(demandHeld);
    /* Defer until the filter path is resolved; the caps-known replay then
     * reconciles against the live demand. */
    RunWhenVendorCapsKnown([]() { ReconcileDiscoveryFilter(); }, []() {});
}

#ifdef BT_STACK_TEST
void CoreApcfResetForTest()
{
    std::lock_guard<std::mutex> lock(g_state.mutex);
    g_state.pendingProbeOperations.clear();
    while (!g_state.apcfOpQueue.empty()) {
        g_state.apcfOpQueue.pop();
    }
    g_state.apcfOpBusy = false;

    HciLeVendorCapabilitiesClear();
    HciLeBatchScanClearCapability();

    g_state.vendorCallbackRegistrationFailed = false;
    g_state.vendorCapsKnown = false;
    g_state.filterPath = BleScanFilterPath::UNKNOWN;
    g_state.apcfExtendedFeaturesKnown = false;
    g_state.apcfFilterIndexToScannerId.clear();
    g_state.apcfContentIndices.clear();

    g_state.scanFilterIndices.clear();
    g_state.hostScanFilters.clear();
    g_state.hostScanFiltParams.clear();
    g_state.scanFilterEnabled = false;
    g_state.discoveryFilterInstalled = false;
    /* discoveryDemandHeld is owned by the DM observer, not APCF-internal
     * state; keep it so re-registration re-seeds the held demand. */

    g_state.batchScanFullMax = 0;
    g_state.batchScanTruncMax = 0;
    g_state.batchScanNotifyThreshold = 0;
    g_state.batchScanScanMode = 0;
    g_state.batchScanDataRead = 0;
    g_state.batchScanWindowSlots = 0;
    g_state.batchScanIntervalSlots = 0;
    g_state.batchScanOwnAddrType = 0;
    g_state.batchScanDiscardRule = 0;
    ResetBatchScanStateLocked();
}
#endif

}  // namespace core
}  // namespace bluetooth
