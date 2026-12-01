/*
 * Copyright (C) 2021 Huawei Device Co., Ltd.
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

#include "gap.h"

#include "log.h"
#include "securec.h"

#include "hci/hci.h"

#include "gap_internal.h"
#include "gap_task_internal.h"

#define GAP_SCANMODE_PENDING_RETRY_MS 50
#define GAP_SCANMODE_PENDING_RETRY_MAX 3
#define GAP_SCANMODE_ACTIVE_TIMEOUT_MS 15000

#ifdef GAP_BREDR_SUPPORT

static int GapWriteScanEnable(void);
static int GapWriteInquiryScanActivity(void);
static int GapWriteInquiryScanType(void);
static int GapWriteCurrentIACLAP(void);
static int GapWritePageScanActivity(void);
static int GapWritePageScanType(void);

static int GapScanModeArmActiveWatchdog(uint32_t generation);
static void GapScanModeRefreshActiveWatchdog(void);
static void GapScanModeDisarmActiveWatchdog(uint32_t generation);
static void GapScanModeActiveTimeout(void *context);
static void GapScanModeActiveTimeoutTask(void *context);
static void GapScanModeCancelPending(uint8_t status);
static void GapScanModeTryStartPending(void);
static void GapScanModePendingTask(void *ctx);
static void GapScanModeSchedulePendingRetry(void);
static void GapScanModePendingTimeout(void *param);
static void GapScanModeFailActive(uint8_t status);
static void GapScanModeTakeCallback(
    ScanModeBlock *scanModeBlock, GapSetScanModeResultCallback *callback, void **context);

static void GapScanModeTakeCallback(
    ScanModeBlock *scanModeBlock, GapSetScanModeResultCallback *callback, void **context)
{
    if (scanModeBlock == NULL || callback == NULL || context == NULL) {
        return;
    }
    *callback = scanModeBlock->callback;
    *context = scanModeBlock->context;
    scanModeBlock->callback = NULL;
    scanModeBlock->context = NULL;
}

static int GapStartScanMode(const GapDiscoverModeInfo *discoverInfo,
    const GapConnectableModeInfo *connectableInfo, GapSetScanModeResultCallback callback, void *context,
    uint32_t generation)
{
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    errno_t discoverCopy = memcpy_s(
        &scanModeBlock->discoverMode, sizeof(GapDiscoverModeInfo), discoverInfo, sizeof(GapDiscoverModeInfo));
    errno_t connectableCopy = memcpy_s(&scanModeBlock->connectableMode,
        sizeof(GapConnectableModeInfo),
        connectableInfo,
        sizeof(GapConnectableModeInfo));
    if (discoverCopy != EOK || connectableCopy != EOK) {
        LOG_ERROR("copy scan mode parameters failed.");
        scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
        scanModeBlock->callback = NULL;
        scanModeBlock->context = NULL;
        scanModeBlock->activeGeneration = 0;
        return GAP_ERR_INVAL_PARAM;
    }
    scanModeBlock->callback = callback;
    scanModeBlock->context = context;
    scanModeBlock->activeGeneration = generation;
    scanModeBlock->status = GAP_SCANMODE_STATUS_CLOSING;

    int armResult = GapScanModeArmActiveWatchdog(generation);
    if (armResult != BT_SUCCESS) {
        LOG_ERROR("scan mode watchdog unavailable ret = %{public}d.", armResult);
        scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
        scanModeBlock->callback = NULL;
        scanModeBlock->context = NULL;
        scanModeBlock->activeGeneration = 0;
        return armResult;
    }

    int ret = GapWriteScanEnable();
    if (ret != BT_SUCCESS) {
        LOG_WARN("");
        scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
        scanModeBlock->callback = NULL;
        scanModeBlock->context = NULL;
        GapScanModeDisarmActiveWatchdog(generation);
    }
    return ret;
}

static int GapScanModeArmActiveWatchdog(uint32_t generation)
{
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    if (scanModeBlock->activeWatchdog == NULL) {
        LOG_ERROR("scan mode active watchdog is null.");
        return GAP_ERR_INVAL_STATE;
    }

    AlarmCancel(scanModeBlock->activeWatchdog);
    if (AlarmSet(scanModeBlock->activeWatchdog, GAP_SCANMODE_ACTIVE_TIMEOUT_MS,
        GapScanModeActiveTimeout, (void *)(uintptr_t)generation) != 0) {
        LOG_ERROR("scan mode active watchdog set failed.");
        return GAP_ERR_REMOTE_ACTION;
    }
    return BT_SUCCESS;
}

static void GapScanModeRefreshActiveWatchdog(void)
{
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    if (scanModeBlock->status == GAP_SCANMODE_STATUS_IDLE || scanModeBlock->activeGeneration == 0) {
        if (scanModeBlock->activeWatchdog != NULL) {
            AlarmCancel(scanModeBlock->activeWatchdog);
        }
        return;
    }

    GapScanModeArmActiveWatchdog(scanModeBlock->activeGeneration);
}

static void GapScanModeDisarmActiveWatchdog(uint32_t generation)
{
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    if (scanModeBlock->activeWatchdog != NULL) {
        AlarmCancel(scanModeBlock->activeWatchdog);
    }
    if (scanModeBlock->activeGeneration == generation) {
        scanModeBlock->activeGeneration = 0;
    }
}

static void GapScanModeFailActive(uint8_t status)
{
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    GapSetScanModeResultCallback callback = scanModeBlock->callback;
    void *context = scanModeBlock->context;

    GapScanModeDisarmActiveWatchdog(scanModeBlock->activeGeneration);
    scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
    scanModeBlock->callback = NULL;
    scanModeBlock->context = NULL;

    if (callback != NULL) {
        callback(status, context);
    }
}

static void GapScanModeActiveTimeoutTask(void *context)
{
    uint32_t generation = (uint32_t)(uintptr_t)context;
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();

    if (scanModeBlock->status == GAP_SCANMODE_STATUS_IDLE) {
        if (scanModeBlock->activeGeneration == generation) {
            scanModeBlock->activeGeneration = 0;
        }
        return;
    }
    if (scanModeBlock->activeGeneration != generation) {
        return;
    }

    LOG_ERROR("scan mode active watchdog timeout, generation=%{public}u", generation);
    GapScanModeFailActive(GAP_STATUS_FAILED);
    GapScanModeTryStartPending();
}

static void GapScanModeActiveTimeout(void *context)
{
    uint32_t generation = (uint32_t)(uintptr_t)context;
    int ret = GapRunTaskBlockProcess(GapScanModeActiveTimeoutTask, (void *)(uintptr_t)generation);
    if (ret != BT_SUCCESS) {
        LOG_ERROR("%{public}s: Run task error.", __FUNCTION__);
    }
}

static void GapScanModeCancelPending(uint8_t status)
{
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    if (!scanModeBlock->hasPending) {
        return;
    }

    GapSetScanModeResultCallback callback = scanModeBlock->pendingCallback;
    void *context = scanModeBlock->pendingContext;
    scanModeBlock->hasPending = 0;
    scanModeBlock->pendingGeneration = 0;
    scanModeBlock->pendingRetryCount = 0;
    scanModeBlock->pendingCallback = NULL;
    scanModeBlock->pendingContext = NULL;

    if (callback != NULL) {
        callback(status, context);
    }
}

static void GapScanModeTryStartPending(void)
{
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    if (!scanModeBlock->hasPending || scanModeBlock->status != GAP_SCANMODE_STATUS_IDLE) {
        return;
    }

    GapDiscoverModeInfo discoverInfo = scanModeBlock->pendingDiscoverMode;
    GapConnectableModeInfo connectableInfo = scanModeBlock->pendingConnectableMode;
    uint32_t generation = scanModeBlock->pendingGeneration;
    GapSetScanModeResultCallback callback = scanModeBlock->pendingCallback;
    void *context = scanModeBlock->pendingContext;

    scanModeBlock->hasPending = 0;
    scanModeBlock->pendingGeneration = 0;
    scanModeBlock->pendingCallback = NULL;
    scanModeBlock->pendingContext = NULL;

    int ret = GapStartScanMode(&discoverInfo, &connectableInfo, callback, context, generation);
    if (ret == BT_SUCCESS) {
        scanModeBlock->pendingRetryCount = 0;
        return;
    }

    LOG_WARN("apply pending scan mode failed ret=%{public}d", ret);
    scanModeBlock->hasPending = 1;
    scanModeBlock->pendingGeneration = generation;
    scanModeBlock->pendingCallback = callback;
    scanModeBlock->pendingContext = context;
    scanModeBlock->pendingRetryCount++;
    if (scanModeBlock->pendingRetryCount >= GAP_SCANMODE_PENDING_RETRY_MAX) {
        GapScanModeCancelPending(GAP_STATUS_FAILED);
        return;
    }
    GapScanModeSchedulePendingRetry();
}

static void GapScanModePendingTask(void *ctx)
{
    (void)ctx;
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    if (!scanModeBlock->hasPending) {
        return;
    }
    if (scanModeBlock->status != GAP_SCANMODE_STATUS_IDLE) {
        // The active request owns the GAP state. Keep polling without an
        // absolute pending timeout; the active watchdog bounds the wait.
        GapScanModeSchedulePendingRetry();
        return;
    }
    GapScanModeTryStartPending();
}

static void GapScanModeSchedulePendingRetry(void)
{
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    if (scanModeBlock->pendingAlarm == NULL) {
        GapScanModeCancelPending(GAP_STATUS_FAILED);
        return;
    }
    AlarmCancel(scanModeBlock->pendingAlarm);
    if (AlarmSet(scanModeBlock->pendingAlarm, GAP_SCANMODE_PENDING_RETRY_MS, GapScanModePendingTimeout, NULL) != 0) {
        LOG_ERROR("scan mode pending retry alarm set failed.");
        GapScanModeCancelPending(GAP_STATUS_FAILED);
    }
}

static void GapScanModePendingTimeout(void *param)
{
    (void)param;
    int ret = GapRunTaskBlockProcess(GapScanModePendingTask, NULL);
    if (ret != BT_SUCCESS) {
        LOG_ERROR("%{public}s: Run task error.", __FUNCTION__);
    }
}

int GAP_SetScanMode(const GapDiscoverModeInfo *discoverInfo, const GapConnectableModeInfo *connectableInfo,
    GapSetScanModeResultCallback callback, void *context)
{
    int ret = BT_SUCCESS;
    ScanModeBlock *scanModeBlock = NULL;

    if (discoverInfo == NULL || connectableInfo == NULL) {
        return GAP_ERR_INVAL_PARAM;
    }

    LOG_INFO("%{public}s:discoverable:[%hhu][%hhu][%04x][%04x], connectable:[%hhu][%hhu][%04x][%04x]",
        __FUNCTION__,
        discoverInfo->mode,
        discoverInfo->type,
        discoverInfo->scanInterval,
        discoverInfo->scanWindow,
        connectableInfo->mode,
        connectableInfo->type,
        connectableInfo->scanInterval,
        connectableInfo->scanWindow);

    if (GapIsBredrEnable() == false) {
        return GAP_ERR_NOT_ENABLE;
    }

    if (discoverInfo->mode > GAP_DISCOVERABLE_MODE_GENERAL || discoverInfo->type > GAP_INQUIRY_SCAN_TYPE_INTERLACED ||
        discoverInfo->scanInterval < GAP_SCAN_INTERVAL_RANGE_MIN ||
        discoverInfo->scanInterval > GAP_SCAN_INTERVAL_RANGE_MAX ||
        discoverInfo->scanWindow < GAP_SCAN_WINDOW_RANGE_MIN || discoverInfo->scanWindow > discoverInfo->scanInterval ||
        connectableInfo->mode > GAP_CONNECTABLE_MODE || connectableInfo->type > GAP_PAGE_SCAN_TYPE_INTERLACED ||
        connectableInfo->scanInterval < GAP_SCAN_INTERVAL_RANGE_MIN ||
        connectableInfo->scanInterval > GAP_SCAN_INTERVAL_RANGE_MAX ||
        connectableInfo->scanWindow < GAP_SCAN_WINDOW_RANGE_MIN ||
        connectableInfo->scanWindow > connectableInfo->scanInterval) {
        return GAP_ERR_INVAL_PARAM;
    }

    scanModeBlock = GapGetScanModeBlock();
    uint32_t generation = ++scanModeBlock->nextGeneration;
    if (scanModeBlock->status != GAP_SCANMODE_STATUS_IDLE) {
        if (scanModeBlock->pendingAlarm == NULL) {
            ret = GAP_ERR_INVAL_STATE;
            return ret;
        }
        if (scanModeBlock->hasPending) {
            // Only the latest scan-mode target is useful; complete the replaced
            // request so its caller does not wait forever.
            GapScanModeCancelPending(GAP_STATUS_SUPERSEDED);
        }
        errno_t pendingDiscoverCopy = memcpy_s(&scanModeBlock->pendingDiscoverMode,
            sizeof(GapDiscoverModeInfo),
            discoverInfo,
            sizeof(GapDiscoverModeInfo));
        errno_t pendingConnectableCopy = memcpy_s(&scanModeBlock->pendingConnectableMode,
            sizeof(GapConnectableModeInfo),
            connectableInfo,
            sizeof(GapConnectableModeInfo));
        if (pendingDiscoverCopy != EOK || pendingConnectableCopy != EOK) {
            LOG_ERROR("copy pending scan mode parameters failed.");
            return GAP_ERR_INVAL_PARAM;
        }
        scanModeBlock->pendingCallback = callback;
        scanModeBlock->pendingContext = context;
        scanModeBlock->pendingGeneration = generation;
        scanModeBlock->pendingRetryCount = 0;
        scanModeBlock->hasPending = 1;
        GapScanModeSchedulePendingRetry();
        ret = BT_SUCCESS;
    } else {
        ret = GapStartScanMode(discoverInfo, connectableInfo, callback, context, generation);
    }

    return ret;
}

static int GapWriteScanEnable(void)
{
    LOG_DEBUG("%{public}s:", __FUNCTION__);
    HciWriteScanEnableParam hciCmdParam = {0};
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    uint8_t discoverMode = scanModeBlock->discoverMode.mode;
    uint8_t connectableMode = scanModeBlock->connectableMode.mode;
    int ret = BT_SUCCESS;

    if (scanModeBlock->status == GAP_SCANMODE_STATUS_CLOSING) {
        hciCmdParam.scanEnable = 0;
        ret = HCI_WriteScanEnable(&hciCmdParam);
    } else if (scanModeBlock->status == GAP_SCANMODE_STATUS_SETTING) {
        if (discoverMode != GAP_DISCOVERABLE_MODE_NON && connectableMode != GAP_CONNECTABLE_MODE_NON) {
            hciCmdParam.scanEnable = INQUIRY_SCAN_ENABLED_PAGE_SCAN_ENABLED;
        } else if (connectableMode != GAP_CONNECTABLE_MODE_NON) {
            hciCmdParam.scanEnable = INQUIRY_SCAN_DISABLED_PAGE_SCAN_ENABLED;
        } else if (discoverMode != GAP_DISCOVERABLE_MODE_NON) {
            hciCmdParam.scanEnable = INQUIRY_SCAN_ENABLED_PAGE_SCAN_DISABLED;
        } else {
            hciCmdParam.scanEnable = NO_SCANS_ENABLED;
        }
        ret = HCI_WriteScanEnable(&hciCmdParam);
    } else {
        ret = GAP_ERR_INVAL_STATE;
    }
    return ret;
}

NO_SANITIZE("cfi") void GapWriteScanEnableComplete(const HciWriteScanEnableReturnParam *param)
{
    GapScanModeRefreshActiveWatchdog();
    LOG_DEBUG("%{public}s:", __FUNCTION__);
    int ret = GAP_SUCCESS;
    GapSetScanModeResultCallback callback = NULL;
    void *callbackContext = NULL;
    ScanModeBlock *scanModeBlock = NULL;
    uint8_t retStatus = param->status;

    if (GapIsBredrEnable() == false) {
        LOG_ERROR("Not Enable.");
        return;
    }

    scanModeBlock = GapGetScanModeBlock();
    if (scanModeBlock->status == GAP_SCANMODE_STATUS_CLOSING) {
        if (retStatus == HCI_SUCCESS) {
            if (scanModeBlock->discoverMode.mode) {
                scanModeBlock->status = GAP_SCANMODE_STATUS_SETTING;
                ret = GapWriteInquiryScanActivity();
            } else if (scanModeBlock->connectableMode.mode) {
                scanModeBlock->status = GAP_SCANMODE_STATUS_SETTING;
                ret = GapWritePageScanActivity();
            } else {
                scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
                GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
            }
            if (ret != BT_SUCCESS) {
                LOG_ERROR("HCI Command Error ret = %{public}d.", ret);
                retStatus = GAP_STATUS_FAILED;
                GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
                scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
            }
        } else {
            scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
            GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
        }
    } else if (scanModeBlock->status == GAP_SCANMODE_STATUS_SETTING) {
        scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
        GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
    } else {
        LOG_WARN("");
    }

    if (callback != NULL) {
        callback(retStatus, callbackContext);
    }
}

static int GapWriteInquiryScanActivity(void)
{
    LOG_DEBUG("%{public}s:", __FUNCTION__);
    int ret = BT_SUCCESS;
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    HciWriteInquiryScanActivityParam hciCmdParam = {0};

    if (scanModeBlock->status == GAP_SCANMODE_STATUS_SETTING) {
        hciCmdParam.inquiryScanInterval = scanModeBlock->discoverMode.scanInterval;
        hciCmdParam.inquiryScanWindow = scanModeBlock->discoverMode.scanWindow;
        ret = HCI_WriteInquiryScanActivity(&hciCmdParam);
    } else {
        ret = GAP_ERR_INVAL_STATE;
    }
    return ret;
}

void GapWriteInquiryScanActivityComplete(const HciWriteInquiryScanActivityReturnParam *param)
{
    GapScanModeRefreshActiveWatchdog();
    LOG_DEBUG("%{public}s:", __FUNCTION__);
    GapSetScanModeResultCallback callback = NULL;
    void *callbackContext = NULL;
    uint8_t retStatus = param->status;

    if (GapIsBredrEnable() == false) {
        LOG_ERROR("Not Enable.");
        return;
    }

    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    if (scanModeBlock->status == GAP_SCANMODE_STATUS_SETTING) {
        if (retStatus == HCI_SUCCESS) {
            int ret = GapWriteInquiryScanType();
            if (ret != BT_SUCCESS) {
                scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
                retStatus = GAP_STATUS_FAILED;
                GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
                LOG_ERROR("HCI Command Error ret = %{public}d.", ret);
            }
        } else {
            scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
            GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
        }
    }

    if (callback != NULL) {
        callback(retStatus, callbackContext);
    }
}

static int GapWriteInquiryScanType(void)
{
    LOG_DEBUG("%{public}s:", __FUNCTION__);
    int ret = BT_SUCCESS;
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    HciWriteInquiryScanTypeParam hciCmdParam = {0};

    if (scanModeBlock->status == GAP_SCANMODE_STATUS_SETTING) {
        hciCmdParam.scanType = scanModeBlock->discoverMode.type;
        ret = HCI_WriteInquiryScanType(&hciCmdParam);
    } else {
        ret = GAP_ERR_INVAL_STATE;
    }
    return ret;
}

void GapWriteInquiryScanTypeComplete(const HciWriteInquiryScanTypeReturnParam *param)
{
    GapScanModeRefreshActiveWatchdog();
    LOG_DEBUG("%{public}s:", __FUNCTION__);
    ScanModeBlock *scanModeBlock = NULL;
    GapSetScanModeResultCallback callback = NULL;
    void *callbackContext = NULL;
    uint8_t retStatus = param->status;

    if (GapIsBredrEnable() == false) {
        LOG_ERROR("Not Enable.");
        return;
    }

    scanModeBlock = GapGetScanModeBlock();
    if (scanModeBlock->status == GAP_SCANMODE_STATUS_SETTING) {
        if (retStatus == HCI_SUCCESS) {
            int ret = GapWriteCurrentIACLAP();
            if (ret != BT_SUCCESS) {
                LOG_ERROR("HCI Command Error ret = %{public}d.", ret);
                GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
                retStatus = GAP_STATUS_FAILED;
                scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
            }
        } else {
            scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
            GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
        }
    }

    if (callback != NULL) {
        callback(retStatus, callbackContext);
    }
}

static int GapWriteCurrentIACLAP(void)
{
    LOG_DEBUG("%{public}s:", __FUNCTION__);
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    uint8_t discoverableMode = scanModeBlock->discoverMode.mode;
    uint8_t numCurrentIAC = 0;
    uint32_t iacLAP[CURRENT_IAC_MAX_NUM] = {0};

    if (discoverableMode & (GAP_DISCOVERABLE_MODE_GENERAL)) {
        iacLAP[numCurrentIAC] = LAP_GENERAL_INQUIRY_ACCESS;
        numCurrentIAC++;
    } else if (discoverableMode & (GAP_DISCOVERABLE_MODE_LIMITED)) {
        /* Limited discoverable uses LIAC only; GIAC would make it generally discoverable. */
        iacLAP[numCurrentIAC] = LAP_LIMITED_INQUIRY_ACCESS;
        numCurrentIAC++;
    }

    HciWriteCurrentIacLapParam param = {
        .numCurrentIAC = numCurrentIAC,
        .iacLAP = iacLAP,
    };

    return HCI_WriteCurrentIacLap(&param);
}

void GapWriteCurrentIACLAPComplete(const HciWriteCurrentIacLapReturnParam *param)
{
    GapScanModeRefreshActiveWatchdog();
    LOG_DEBUG("%{public}s:", __FUNCTION__);
    ScanModeBlock *scanModeBlock = NULL;
    GapSetScanModeResultCallback callback = NULL;
    void *callbackContext = NULL;
    uint8_t retStatus = param->status;

    if (GapIsBredrEnable() == false) {
        LOG_ERROR("Not Enable.");
        return;
    }

    scanModeBlock = GapGetScanModeBlock();
    if (scanModeBlock->status == GAP_SCANMODE_STATUS_SETTING) {
        if (retStatus == HCI_SUCCESS) {
            int ret = GapUpdateClassOfDeviceForDiscoverable(
                (scanModeBlock->discoverMode.mode & (GAP_INQUIRY_MODE_LIMITED)) != 0);
            if (ret != BT_SUCCESS) {
                LOG_ERROR("HCI Command Error ret = %{public}d.", ret);
                retStatus = GAP_STATUS_FAILED;
                scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
                GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
            }
        } else {
            GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
            scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
        }
    }

    if (callback != NULL) {
        callback(retStatus, callbackContext);
    }
}

static int GapWritePageScanActivity(void)
{
    LOG_DEBUG("%{public}s:", __FUNCTION__);
    int ret = BT_SUCCESS;
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    HciWritePageScanActivityParam hciCmdParam = {0};

    hciCmdParam.pageScanInterval = scanModeBlock->connectableMode.scanInterval;
    hciCmdParam.pageScanWindow = scanModeBlock->connectableMode.scanWindow;
    ret = HCI_WritePageScanActivity(&hciCmdParam);
    return ret;
}

void GapWritePageScanActivityComplete(const HciWritePageScanActivityReturnParam *param)
{
    GapScanModeRefreshActiveWatchdog();
    LOG_DEBUG("%{public}s:", __FUNCTION__);
    GapSetScanModeResultCallback callback = NULL;
    void *callbackContext = NULL;
    uint8_t retStatus = param->status;

    if (GapIsBredrEnable() == false) {
        LOG_ERROR("Not Enable.");
        return;
    }

    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    if (scanModeBlock->status == GAP_SCANMODE_STATUS_SETTING) {
        if (retStatus == HCI_SUCCESS) {
            int ret = GapWritePageScanType();
            if (ret != BT_SUCCESS) {
                LOG_ERROR("HCI Command Error ret = %{public}d.", ret);
                scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
                GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
                retStatus = GAP_STATUS_FAILED;
            }
        } else {
            GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
            scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
        }
    }

    if (callback != NULL) {
        callback(retStatus, callbackContext);
    }
}

static int GapWritePageScanType(void)
{
    LOG_DEBUG("%{public}s:", __FUNCTION__);
    int ret = BT_SUCCESS;
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    HciWritePageScanTypeParam hciCmdParam = {0};

    hciCmdParam.pageScanType = scanModeBlock->connectableMode.type;
    ret = HCI_WritePageScanType(&hciCmdParam);
    return ret;
}

void GapWritePageScanTypeComplete(const HciWritePageScanTypeReturnParam *param)
{
    GapScanModeRefreshActiveWatchdog();
    LOG_DEBUG("%{public}s:", __FUNCTION__);
    GapSetScanModeResultCallback callback = NULL;
    void *callbackContext = NULL;
    uint8_t retStatus = param->status;

    if (GapIsBredrEnable() == false) {
        LOG_ERROR("Not Enable.");
        return;
    }

    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();
    if (scanModeBlock->status == GAP_SCANMODE_STATUS_SETTING) {
        if (retStatus == HCI_SUCCESS) {
            int ret = GapWriteScanEnable();
            if (ret != BT_SUCCESS) {
                LOG_ERROR("HCI Command Error ret = %{public}d.", ret);
                GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
                scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
                retStatus = GAP_STATUS_FAILED;
            }
        } else {
            GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
            scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
        }
    }

    if (callback != NULL) {
        callback(retStatus, callbackContext);
    }
}

void GapWriteClassOfDeviceComplete(const HciWriteClassofDeviceReturnParam *param)
{
    GapScanModeRefreshActiveWatchdog();
    LOG_DEBUG("%{public}s:", __FUNCTION__);
    ScanModeBlock *scanModeBlock = NULL;
    GapSetScanModeResultCallback callback = NULL;
    void *callbackContext = NULL;
    uint8_t retStatus = param->status;

    if (GapIsBredrEnable() == false) {
        LOG_ERROR("Not Enable.");
        return;
    }

    scanModeBlock = GapGetScanModeBlock();
    if (scanModeBlock->status == GAP_SCANMODE_STATUS_SETTING) {
        if (retStatus == HCI_SUCCESS) {
            int ret = BT_SUCCESS;
            if (scanModeBlock->connectableMode.mode) {
                ret = GapWritePageScanActivity();
            } else {
                ret = GapWriteScanEnable();
            }
            if (ret != BT_SUCCESS) {
                LOG_ERROR("HCI Command Error ret = %{public}d.", ret);
                retStatus = GAP_STATUS_FAILED;
                scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
                GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
            }
        } else {
            scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
            GapScanModeTakeCallback(scanModeBlock, &callback, &callbackContext);
        }
    }

    if (callback != NULL) {
        callback(retStatus, callbackContext);
    }
}

void GapScanModeDisable(void)
{
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();

    GapScanModeFailActive(GAP_STATUS_FAILED);
    GapScanModeCancelPending(GAP_STATUS_FAILED);
    if (scanModeBlock->pendingAlarm != NULL) {
        AlarmCancel(scanModeBlock->pendingAlarm);
    }
    if (scanModeBlock->activeWatchdog != NULL) {
        AlarmCancel(scanModeBlock->activeWatchdog);
    }
    scanModeBlock->status = GAP_SCANMODE_STATUS_IDLE;
}

void GapScanModeFinalize(void)
{
    ScanModeBlock *scanModeBlock = GapGetScanModeBlock();

    GapScanModeFailActive(GAP_STATUS_FAILED);
    GapScanModeCancelPending(GAP_STATUS_FAILED);
    if (scanModeBlock->pendingAlarm != NULL) {
        AlarmCancel(scanModeBlock->pendingAlarm);
        AlarmDelete(scanModeBlock->pendingAlarm);
        scanModeBlock->pendingAlarm = NULL;
    }
    if (scanModeBlock->activeWatchdog != NULL) {
        AlarmCancel(scanModeBlock->activeWatchdog);
        AlarmDelete(scanModeBlock->activeWatchdog);
        scanModeBlock->activeWatchdog = NULL;
    }
}

#endif
