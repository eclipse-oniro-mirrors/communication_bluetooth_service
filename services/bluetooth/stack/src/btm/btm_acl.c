/*
 * Copyright (C) 2021-2022 Huawei Device Co., Ltd.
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

#include "btm_acl.h"

#include <securec.h>
#include <stdatomic.h>

#include "btif/common/bt_log_addr.h"
#include "hci/hci.h"
#include "hci/hci_le_controller_5_0.h"
#include "hci/hci_le_controller_6_0.h"
#include "hci/hci_error.h"
#include "log.h"
#include "platform/include/alarm.h"
#include "platform/include/allocator.h"
#include "platform/include/list.h"
#include "platform/include/mutex.h"
#include "platform/include/queue.h"
#include "platform/include/semaphore.h"
#include "platform/include/thread.h"

#include "btm.h"
#include "btm_acl_def.h"
#include "btm_controller.h"
#include "btm_inq_db.h"
#include "btm_le_sec.h"
#include "gap/gap_internal.h"
#include "btm_thread.h"
#include "btm_wl.h"
#include "gap_le_if.h"
#include "btif/core/core_ble_scanner_cif.h"

#define STATUS_NONE 0
#define STATUS_INITIALIZED 1

/* Direct-create retry machinery (delay backoff, attempt budget, address
 * book): formal build path. Default on; board-verified on 7885 (backoff
 * restart after link loss). The macro is a debug-era compile-time switch kept
 * in classic #ifdef form; the off path is not a supported configuration —
 * no in-tree consumer builds it off and no peer system provides such a
 * switch for this mechanism either. */
#ifndef BTM_CONNECT_RETRY
#define BTM_CONNECT_RETRY 1
#endif
/* Pairing relies on this prep suspending the scan around the create; the scan
 * suspension call went away with the dm layer in the core restructure, so the
 * prep currently cancels the initiator only. Re-adding a suspension hook is a
 * board-verification item (7885 adaptation). */
#define BTM_CONNECT_RETRY_DELAY_MS 800
#define BTM_CONNECT_RETRY_MAX 5
#define BTM_LE_CREATE_DEFER_MS 400

#define IS_INITIALIZED() (g_status == STATUS_INITIALIZED)

#define CLEANUP_TIMEOUT 5000

#define ACTION_ADD_TO_WHITE_LIST 1
#define ACTION_REMOVE_FORM_WHITE_LIST 2

typedef struct {
    uint8_t action;
    BtAddr addr;
} BtmWhiteListPendingAction;

typedef struct {
    const BtmAclCallbacks *callbacks;
    void *context;
} BtmAclCallbacksBlock;

static List *g_aclList = NULL;
/* Lock hierarchy: ABOVE g_autoConnectLock and g_lePairedDevicesLock
 * (BTM_LeCancelConnect nests both under this lock) - never take it under
 * either of them. */
Mutex *g_aclListLock = NULL;  // shared with btm_acl_features.c
static List *g_aclCallbackList = NULL;
static Mutex *g_aclCallbackListLock = NULL;
List *g_remoteSupportRequestList = NULL;  // shared with btm_acl_features.c

static HciEventCallbacks g_hciEventCallbacks;

static Mutex *g_cleanupMutex = NULL;
static uint16_t g_cleanupHandle = 0xffff;
static Semaphore *g_cleanupEvent = NULL;
static Alarm *g_cleanupTimer = NULL;

static uint8_t g_status = STATUS_NONE;

static uint16_t g_leScanInterval = LE_SCAN_INTERVAL_DEFAULT;
static uint16_t g_leScanWindow = LE_SCAN_WINDOW_DEFAULT;

static Mutex *g_leConnectionCancelLock = NULL;
static List *g_leConnectionCancelList = NULL;

static Queue *g_leWhiteListPendingActionQueue;

/* Lock hierarchy: MIDDLE layer. g_lePairedDevicesLock and g_aclListLock are
 * above (taken before) this lock; g_whiteListLock is below (taken under it,
 * see BtmUpdateWhiteList). All platform Mutex are PTHREAD_MUTEX_RECURSIVE -
 * same-thread re-entry is fine, cross-thread reverse nesting ABBA-deadlocks.
 * Never take g_lePairedDevicesLock/g_aclListLock while holding this lock. */
Mutex *g_autoConnectLock = NULL;  // shared with btm_acl_dbaf.c

/* Scan-arbiter preemption of the whitelist auto-reconnect. All fields guarded
 * by g_autoConnectLock. */
static uint32_t g_autoConnectSuspendCount = 0;
static bool g_autoConnectDeferred = false;
static bool g_autoConnectPending = false;

#if BTM_CONNECT_RETRY
static BtAddr g_retryAddr = {{0}, BT_PUBLIC_DEVICE_ADDRESS};
static bool g_retryPending = false;
static uint8_t g_retryCount = 0;
static Alarm *g_retryTimer = NULL;
static bool g_useDirectLeCreate = false;
/* Whitelist auto-connect restart after a failed create is scheduled with
 * backoff instead of issued inline (see BtmScheduleAutoConnRestartLocked). */
static Alarm *g_autoConnRestartTimer = NULL;
static uint8_t g_autoConnRestartCount = 0;
/* True between a locally-issued LE create and its completion (or cancel
 * complete). BtmSoftPrepLeCreate cancels only when set, so two connect owners
 * cannot ping-pong cancels at event rate. */
static bool g_leCreateInFlight = false;
/* Filter Accept List create owner and bounded watchdog: a FAL create that
 * never completes must hand the initiator back to the auto-connect scheduler. */
static bool g_falCreatePending = false;
static Alarm *g_falCreateWatchdogTimer = NULL;
#define BTM_FAL_CREATE_TIMEOUT_MS 5000

/* All retry/create state is owned by g_autoConnectLock. These helpers give API,
 * HCI and alarm contexts one serialised way to read/write it; the platform
 * mutex is recursive, so callers that already hold the lock stay safe. */
static BtAddr BtmRetryGetAddr(void)
{
    BtAddr addr = {{0}, BT_PUBLIC_DEVICE_ADDRESS};
    MutexLock(g_autoConnectLock);
    addr = g_retryAddr;
    MutexUnlock(g_autoConnectLock);
    return addr;
}

static bool BtmRetryStart(const BtAddr *addr, uint8_t maxCount)
{
    bool started = false;
    MutexLock(g_autoConnectLock);
    if (!g_retryPending && g_retryCount < maxCount) {
        if (addr != NULL) {
            g_retryAddr = *addr;
        }
        g_retryPending = true;
        g_retryCount++;
        started = true;
    }
    MutexUnlock(g_autoConnectLock);
    return started;
}

static void BtmRetrySetPending(bool pending)
{
    MutexLock(g_autoConnectLock);
    g_retryPending = pending;
    MutexUnlock(g_autoConnectLock);
}

static void BtmRetryResetCount(void)
{
    MutexLock(g_autoConnectLock);
    g_retryCount = 0;
    MutexUnlock(g_autoConnectLock);
}

/* BTM_LeConnect runs on btif threads while the Stack thread also touches the
 * counter under g_autoConnectLock, so the reset must be serialized too. */
static void BtmAutoConnRestartResetCount(void)
{
    MutexLock(g_autoConnectLock);
    g_autoConnRestartCount = 0;
    MutexUnlock(g_autoConnectLock);
}

static void BtmRetrySetDirect(bool direct)
{
    MutexLock(g_autoConnectLock);
    g_useDirectLeCreate = direct;
    MutexUnlock(g_autoConnectLock);
}

static bool BtmRetryIsDirect(void)
{
    bool direct = false;
    MutexLock(g_autoConnectLock);
    direct = g_useDirectLeCreate;
    MutexUnlock(g_autoConnectLock);
    return direct;
}

static uint8_t BtmRetryGetCount(void)
{
    uint8_t count = 0;
    MutexLock(g_autoConnectLock);
    count = g_retryCount;
    MutexUnlock(g_autoConnectLock);
    return count;
}

static void BtmLeCreateSetInFlight(bool inFlight)
{
    MutexLock(g_autoConnectLock);
    g_leCreateInFlight = inFlight;
    MutexUnlock(g_autoConnectLock);
}

static bool BtmLeCreateIsInFlight(void)
{
    bool inFlight = false;
    MutexLock(g_autoConnectLock);
    inFlight = g_leCreateInFlight;
    MutexUnlock(g_autoConnectLock);
    return inFlight;
}

/* 1c latch gate: Peer_Address_Type of the most recent create. NONE = no create
 * or a whitelist-form create (peer type ignored by the controller). Only a 0x0C
 * refusal on a plain 0x00/0x01 direct create counts for the legacy-family lock. */
#define LE_CREATE_PEER_ADDR_TYPE_NONE 0xFF
static uint8_t g_leCreatePeerAddrType = LE_CREATE_PEER_ADDR_TYPE_NONE;

/* Direct create connection timeout, the exact shape of the peer stack's
 * per-device direct-connect alarm (default 30s, board-overridable): a direct
 * create that produces no completion event is canceled, the requester is
 * failed through the cancel completion path, and the bonded device falls back
 * to the whitelist auto-connect. Whitelist-form creates are not armed. */
#ifndef LE_CREATE_CONN_TIMEOUT_MS
#define LE_CREATE_CONN_TIMEOUT_MS 30000
#endif
#define BTM_LE_CREATE_CONN_TIMEOUT_MS LE_CREATE_CONN_TIMEOUT_MS
static bool g_leCreateIdentityUpgraded = false;
static bool g_lePlainRetryPending = false;
static bool g_lePlainRetryActive = false;
static atomic_uint g_leCreateGeneration = 0;
static BtAddr g_leIdentityCreateAddr = {.addr = {0}, .type = BT_PUBLIC_DEVICE_ADDRESS};
static Alarm *g_leIdentityFallbackTimer = NULL;

/* Locked accessors for the create retry state above: written from the CC
 * handlers, the create issue path and the (queue-converged) timeout tasks,
 * so every access goes through g_autoConnectLock. */
static bool BtmLeCreateIsIdentityUpgraded(void)
{
    bool upgraded = false;
    MutexLock(g_autoConnectLock);
    upgraded = g_leCreateIdentityUpgraded;
    MutexUnlock(g_autoConnectLock);
    return upgraded;
}

static void BtmLeCreateSetIdentityUpgraded(bool upgraded)
{
    MutexLock(g_autoConnectLock);
    g_leCreateIdentityUpgraded = upgraded;
    MutexUnlock(g_autoConnectLock);
}

static bool BtmLeCreateGetPlainRetryPending(void)
{
    bool pending = false;
    MutexLock(g_autoConnectLock);
    pending = g_lePlainRetryPending;
    MutexUnlock(g_autoConnectLock);
    return pending;
}

static void BtmLeCreateSetPlainRetryPending(bool pending)
{
    MutexLock(g_autoConnectLock);
    g_lePlainRetryPending = pending;
    MutexUnlock(g_autoConnectLock);
}

static bool BtmLeCreateGetPlainRetryActive(void)
{
    bool active = false;
    MutexLock(g_autoConnectLock);
    active = g_lePlainRetryActive;
    MutexUnlock(g_autoConnectLock);
    return active;
}

static void BtmLeCreateSetPlainRetryActive(bool active)
{
    MutexLock(g_autoConnectLock);
    g_lePlainRetryActive = active;
    MutexUnlock(g_autoConnectLock);
}

static uint8_t BtmLeCreateGetPeerAddrType(void)
{
    uint8_t peerAddrType = LE_CREATE_PEER_ADDR_TYPE_NONE;
    MutexLock(g_autoConnectLock);
    peerAddrType = g_leCreatePeerAddrType;
    MutexUnlock(g_autoConnectLock);
    return peerAddrType;
}

static void BtmLeCreateSetPeerAddrType(uint8_t peerAddrType)
{
    MutexLock(g_autoConnectLock);
    g_leCreatePeerAddrType = peerAddrType;
    MutexUnlock(g_autoConnectLock);
}

static BtAddr BtmLeCreateGetIdentityAddr(void)
{
    BtAddr addr = {.addr = {0}, .type = BT_PUBLIC_DEVICE_ADDRESS};
    MutexLock(g_autoConnectLock);
    addr = g_leIdentityCreateAddr;
    MutexUnlock(g_autoConnectLock);
    return addr;
}

static void BtmLeCreateSetIdentityAddr(const BtAddr *addr)
{
    MutexLock(g_autoConnectLock);
    if (addr != NULL) {
        g_leIdentityCreateAddr = *addr;
    }
    MutexUnlock(g_autoConnectLock);
}

/* Unit D: create-command-family fallback lock, the mirror image of
 * g_leScanExtOnly (bt_dm_scan.cpp) for the scan pair. Some controllers reject
 * the legacy LE Create Connection command (0x200D) with 0x0C Command
 * Disallowed in every state (Vol 4, Part E, 7.8.12 gives no such refusal
 * condition) while accepting the extended form (0x2043). Once observed the
 * defect is a controller fact: the latch is sticky across HCI Reset, armed by
 * the runtime fallback, and only cleared by the test hook. */
static bool g_leCreateExtOnly = false;

static void BtmLeCreateMaybeLockExt(void)
{
    if (!g_leCreateExtOnly && BTM_IsControllerSupportLeExtendedCreateConnection()) {
        g_leCreateExtOnly = true;
        LOG_WARN("LE create: legacy 0x200D disallowed (0x0C), locked to extended 0x2043");
        LOG_WARN("LE create: this board wedges the legacy create");
    }
}

bool BtmIsLeCreateExtOnlyForTest(void)
{
    return g_leCreateExtOnly;
}

void BtmSetLeCreateExtOnlyForTest(bool extOnly)
{
    g_leCreateExtOnly = extOnly;
}

void BtmResetLeCreateExtOnlyForTest(void)
{
    g_leCreateExtOnly = false;
}

static void BtmOnConnectRetryTimeout(void *context);
static void BtmOnDeferredLeCreateTimeout(void *context);
static void BtmSoftPrepLeCreate(void);
static void BtmOnIdentityFallbackTimeout(void *context);
static void BtmRetryLeCreatePlain(void);
static void BtmScheduleAutoConnRestartLocked(void);
static void BtmOnFalCreateWatchdog(void *context);
static void BtmOnFalCreateWatchdogTask(void *context);
static bool IsEqualAddr(const uint8_t addr1[BT_ADDRESS_SIZE], const uint8_t addr2[BT_ADDRESS_SIZE]);

/* Vol 4, Part E, 7.8.12 allows a single pending LE create at a time: a slot
 * already holding another peer's pending defer fails BT_ALREADY instead of
 * silently superseding it. Slot write and timer arm are one lock step. */
static int BtmRetryDeferArm(const BtAddr *addr)
{
    int result = BT_ALREADY;
    MutexLock(g_autoConnectLock);
    if (!g_retryPending ||
        (memcmp(g_retryAddr.addr, addr->addr, BT_ADDRESS_SIZE) == 0 &&
            g_retryAddr.type == addr->type)) {
        g_retryAddr = *addr;
        g_retryPending = true;
        AlarmCancel(g_retryTimer);
        AlarmSet(g_retryTimer, BTM_LE_CREATE_DEFER_MS, BtmOnDeferredLeCreateTimeout, NULL);
        result = BT_SUCCESS;
    }
    MutexUnlock(g_autoConnectLock);
    return result;
}

/* Diagnosis for a dropped deferred/soft-retry create. Grades the drop by cancel
 * list membership, then scans the table: a CONNECTING record under another key
 * is a retry-key mismatch (the owner reports its own outcome; this orphan task
 * only logs); a same-key record already CONNECTED is the benign double-arm
 * fast-connect path and stays LOG_DEBUG. */
static void BtmDiagnoseDroppedRetryCreate(const BtAddr *retryAddr)
{
    char anonAddr[BT_LOG_ADDR_STR_LEN];
    BtLogAnonAddrFormat(anonAddr, retryAddr->addr);

    bool canceled = false;
    MutexLock(g_leConnectionCancelLock);
    ListNode *node = ListGetFirstNode(g_leConnectionCancelList);
    while (node != NULL) {
        BtAddr *entry = ListGetNodeData(node);
        if (entry != NULL && entry->type == retryAddr->type && IsEqualAddr(entry->addr, retryAddr->addr)) {
            canceled = true;
            break;
        }
        node = ListGetNextNode(node);
    }
    MutexUnlock(g_leConnectionCancelLock);

    if (canceled) {
        LOG_INFO("%{public}s: dropped retry create, addr=%{public}s was canceled", __FUNCTION__, anonAddr);
    } else {
        LOG_ERROR("%{public}s: dropped retry create, no CONNECTING record for addr=%{public}s type=%{public}u",
            __FUNCTION__, anonAddr, retryAddr->type);
    }

    MutexLock(g_aclListLock);
    bool keyMismatch = false;
    bool benignConnected = false;
    char mismatchAddr[BT_LOG_ADDR_STR_LEN] = {0};
    node = ListGetFirstNode(g_aclList);
    while (node != NULL) {
        BtmAclConnection *connection = ListGetNodeData(node);
        if (connection->transport == TRANSPORT_LE_STACK) {
            if (connection->state == CONNECTING) {
                keyMismatch = true;
                BtLogAnonAddrFormat(mismatchAddr, connection->addr.addr);
                break;
            }
            if (IsEqualAddr(connection->addr.addr, retryAddr->addr)) {
                benignConnected = true;
            }
        }
        node = ListGetNextNode(node);
    }
    MutexUnlock(g_aclListLock);

    if (keyMismatch) {
        LOG_ERROR("%{public}s: retry key mismatch, slot addr=%{public}s but CONNECTING record addr=%{public}s",
            __FUNCTION__, anonAddr, mismatchAddr);
    } else if (benignConnected) {
        LOG_DEBUG("%{public}s: same-key record already CONNECTED (fast double-arm), drop is benign", __FUNCTION__);
    }
}

static void BtmOnLeCreateConnectionCancelComplete(const HciLeCreateConnectionCancelReturnParam *returnParam);
static int BtmLeExtendedCreateConnectionDirect(const BtAddr *addr);
static int BtmLeExtendedCreateConnectionDirect(const BtAddr *addr);
static bool BtmHasBrAclInProgressUnlocked(void);
static int BtmLeCreateConnectionDirect(const BtAddr *addr);
static int BtmIssueLeCreate(const BtAddr *addr);
#endif

static BtmAclConnection *AllocAclConnection()
{
    BtmAclConnection *connection = MEM_CALLOC.alloc(sizeof(BtmAclConnection));
    if (connection != NULL) {
        connection->refCount = 0;
        connection->isInitiator = false;
        connection->timeoutTimer = AlarmCreate(NULL, false);

        connection->remoteFeatures.bredr.featureStatus = REQUEST_NOT_COMPLETED;
        connection->remoteFeatures.bredr.extendedFeatureStatus = REQUEST_NOT_COMPLETED;
        connection->remoteFeatures.le.featureStatus = REQUEST_NOT_COMPLETED;

        // No PAwR association until the Enhanced Connection Complete [v2]
        // event (0x29) reports one (7.7.65,10 No values).
        connection->pawrAdvertisingHandle = 0xFF;
        connection->pawrSyncHandle = 0xFFFF;
    }
    return connection;
}

static void FreeAclConnection(void *connection)
{
    BtmAclConnection *aclConnection = (BtmAclConnection *)connection;
    if (aclConnection != NULL) {
        if (aclConnection->timeoutTimer != NULL) {
            AlarmCancel(aclConnection->timeoutTimer);
            AlarmDelete(aclConnection->timeoutTimer);
            aclConnection->timeoutTimer = NULL;
        }
    }
    MEM_CALLOC.free(connection);
}

static BtmAclCallbacksBlock *BtmAllocAclCallbacksBlock(const BtmAclCallbacks *callbacks, void *context)
{
    BtmAclCallbacksBlock *block = MEM_CALLOC.alloc(sizeof(BtmAclCallbacksBlock));
    if (block != NULL) {
        block->callbacks = callbacks;
        block->context = context;
    }
    return block;
}

static void BtmFreeAclCallbacksBlock(void *block)
{
    MEM_CALLOC.free(block);
}

static void BtmAclAllocRes()
{
    g_aclListLock = MutexCreate();
    g_aclList = ListCreate(FreeAclConnection);

    g_remoteSupportRequestList = ListCreate(MEM_MALLOC.free);

    g_aclCallbackListLock = MutexCreate();
    g_aclCallbackList = ListCreate(BtmFreeAclCallbacksBlock);

    g_cleanupMutex = MutexCreate();
    g_cleanupEvent = SemaphoreCreate(0);
    g_cleanupTimer = AlarmCreate("AclCleanup", false);

    g_leScanInterval = LE_SCAN_INTERVAL_DEFAULT;
    g_leScanWindow = LE_SCAN_WINDOW_DEFAULT;

    g_leConnectionCancelLock = MutexCreate();
    g_leConnectionCancelList = ListCreate(MEM_MALLOC.free);

    g_leWhiteListPendingActionQueue = QueueCreate(UINT16_MAX);
    g_autoConnectLock = MutexCreate();
    /* New session: any suspend count left over from the previous one (e.g.
     * the adapter was disabled inside a connect-prep inhibit window, where no
     * scan-stop event ever planned the resume) would otherwise defer
     * auto-connect at this enable until some later scan cycle. */
    g_autoConnectSuspendCount = 0;
    g_autoConnectDeferred = false;

#if BTM_CONNECT_RETRY
    g_retryTimer = AlarmCreate("BtmConnRetry", false);
#endif
    g_autoConnRestartTimer = AlarmCreate("BtmAutoConnRs", false);
    g_falCreateWatchdogTimer = AlarmCreate("BtmFalCreateWd", false);
    g_leIdentityFallbackTimer = AlarmCreate("BtmIdentFb", false);
}

void BtmInitAcl()
{
    LOG_DEBUG("%{public}s start", __FUNCTION__);

    BtmAclAllocRes();

    g_status = STATUS_INITIALIZED;

    LOG_DEBUG("%{public}s end", __FUNCTION__);
}

bool BtmAclIsInitialized(void)
{
    return g_status == STATUS_INITIALIZED;
}

static void BtmAclFreeRes()
{
#if BTM_CONNECT_RETRY
    /* Reset the retry slot before g_autoConnectLock is deleted below (7.8.12
     * allows a single pending create): a defer pending across a BT off/on
     * cycle would otherwise fail the first connect to another peer with
     * BT_ALREADY. */
    if (g_autoConnectLock != NULL) {
        MutexLock(g_autoConnectLock);
        g_retryPending = false;
        g_retryCount = 0;
        (void)memset_s(g_retryAddr.addr, BT_ADDRESS_SIZE, 0, BT_ADDRESS_SIZE);
        g_retryAddr.type = BT_PUBLIC_DEVICE_ADDRESS;
        MutexUnlock(g_autoConnectLock);
    }
#endif
    if (g_cleanupMutex != NULL) {
        MutexDelete(g_cleanupMutex);
        g_cleanupMutex = NULL;
    }
    if (g_cleanupEvent != NULL) {
        SemaphoreDelete(g_cleanupEvent);
        g_cleanupEvent = NULL;
    }
    if (g_cleanupTimer != NULL) {
        AlarmDelete(g_cleanupTimer);
        g_cleanupTimer = NULL;
    }
    if (g_aclList != NULL) {
        ListDelete(g_aclList);
        g_aclList = NULL;
    }
    if (g_remoteSupportRequestList != NULL) {
        ListDelete(g_remoteSupportRequestList);
        g_remoteSupportRequestList = NULL;
    }
    if (g_aclListLock != NULL) {
        MutexDelete(g_aclListLock);
        g_aclListLock = NULL;
    }
    if (g_aclCallbackListLock != NULL) {
        MutexDelete(g_aclCallbackListLock);
        g_aclCallbackListLock = NULL;
    }
    if (g_aclCallbackList != NULL) {
        ListDelete(g_aclCallbackList);
        g_aclCallbackList = NULL;
    }
    if (g_leConnectionCancelList != NULL) {
        ListDelete(g_leConnectionCancelList);
        g_leConnectionCancelList = NULL;
    }
    if (g_leConnectionCancelLock != NULL) {
        MutexDelete(g_leConnectionCancelLock);
        g_leConnectionCancelLock = NULL;
    }
    if (g_autoConnectLock != NULL) {
        MutexDelete(g_autoConnectLock);
        g_autoConnectLock = NULL;
    }
    if (g_leWhiteListPendingActionQueue != NULL) {
        QueueDelete(g_leWhiteListPendingActionQueue, MEM_MALLOC.free);
        g_leWhiteListPendingActionQueue = NULL;
    }

#if BTM_CONNECT_RETRY
    if (g_retryTimer != NULL) {
        AlarmCancel(g_retryTimer);
        AlarmDelete(g_retryTimer);
        g_retryTimer = NULL;
    }
#endif
    if (g_falCreateWatchdogTimer != NULL) {
        AlarmCancel(g_falCreateWatchdogTimer);
        AlarmDelete(g_falCreateWatchdogTimer);
        g_falCreateWatchdogTimer = NULL;
    }
    if (g_autoConnRestartTimer != NULL) {
        AlarmCancel(g_autoConnRestartTimer);
        AlarmDelete(g_autoConnRestartTimer);
        g_autoConnRestartTimer = NULL;
    }
    if (g_leIdentityFallbackTimer != NULL) {
        AlarmCancel(g_leIdentityFallbackTimer);
        AlarmDelete(g_leIdentityFallbackTimer);
        g_leIdentityFallbackTimer = NULL;
    }
}

void BtmCloseAcl()
{
    LOG_DEBUG("%{public}s start", __FUNCTION__);

    g_status = STATUS_NONE;

    BtmAclFreeRes();

    LOG_DEBUG("%{public}s end", __FUNCTION__);
}

void BtmStartAcl()
{
    g_leScanInterval = LE_SCAN_INTERVAL_DEFAULT;
    g_leScanWindow = LE_SCAN_WINDOW_DEFAULT;

    HCI_RegisterEventCallbacks(&g_hciEventCallbacks);
}

void BtmStopAcl()
{
    HCI_DeregisterEventCallbacks(&g_hciEventCallbacks);

    MutexLock(g_aclListLock);
    ListClear(g_aclList);
    ListClear(g_remoteSupportRequestList);
    MutexUnlock(g_aclListLock);

    MutexLock(g_aclCallbackListLock);
    ListClear(g_aclCallbackList);
    MutexUnlock(g_aclCallbackListLock);

    MutexLock(g_leConnectionCancelLock);
    ListClear(g_leConnectionCancelList);
    MutexUnlock(g_leConnectionCancelLock);
}

static bool IsEqualAddr(const uint8_t addr1[BT_ADDRESS_SIZE], const uint8_t addr2[BT_ADDRESS_SIZE])
{
    bool isEqual = true;
    for (uint8_t i = 0; i < BT_ADDRESS_SIZE; i++) {
        if (addr1[i] != addr2[i]) {
            isEqual = false;
            break;
        }
    }
    return isEqual;
}

static BtmAclConnection *BtmAclFindConnectionByAddr(const BtAddr *addr)
{
    BtmAclConnection *connection = NULL;

    ListNode *node = ListGetFirstNode(g_aclList);
    while (node != NULL) {
        connection = ListGetNodeData(node);
        if (connection->transport == TRANSPORT_BREDR_STACK) {
            if (IsEqualAddr(connection->addr.addr, addr->addr)) {
                break;
            }
        }
        connection = NULL;
        node = ListGetNextNode(node);
    }

    return connection;
}

static BtmAclConnection *BtmAclFindLeConnectionByAddr(const BtAddr *addr)
{
    BtmAclConnection *connection = NULL;

    ListNode *node = ListGetFirstNode(g_aclList);
    while (node != NULL) {
        connection = ListGetNodeData(node);
        if (connection->transport == TRANSPORT_LE_STACK) {
            if (IsEqualAddr(connection->addr.addr, addr->addr)) {
                break;
            }
        }
        connection = NULL;
        node = ListGetNextNode(node);
    }

    return connection;
}

/* Normalize through the bond store, keeping the raw key when the lookup fails
 * (unbonded peer). The paired identity is time-invariant, so both record keys
 * normalize to the same identity for one bond. */
static void BtmNormalizeAddrKeepRaw(const BtAddr *addr, BtAddr *norm)
{
    *norm = *addr;
    BtAddr paired = *addr;
    if (BTM_ConvertToPairedAddress(addr, &paired) == BT_SUCCESS) {
        *norm = paired;
    }
}

/* Connection-complete / cancel lookup: the caller's key (identity-normalized on
 * the CC path, converted on the cancel path) may differ byte-wise from the raw
 * record key written at BTM_LeConnect (route 2: the record keeps the caller's
 * original key). Both record keys are normalized before a 6-octet compare; the
 * type leg is deliberately dropped because the CC event type (0x00/0x01) can
 * differ from the bond record type of the same identity. Normalized equality
 * implies the same bond, so this can never match a different device. Caller
 * must hold g_aclListLock. */
static BtmAclConnection *BtmAclFindLeConnectionForLeCreateCompleteUnlocked(const BtAddr *ccAddr)
{
    BtmAclConnection *connection = NULL;

    ListNode *node = ListGetFirstNode(g_aclList);
    while (node != NULL) {
        connection = ListGetNodeData(node);
        if (connection->transport == TRANSPORT_LE_STACK) {
            BtAddr norm = {{0}, BT_PUBLIC_DEVICE_ADDRESS};
            BtmNormalizeAddrKeepRaw(&connection->addr, &norm);
            bool matched = IsEqualAddr(norm.addr, ccAddr->addr);
            if (!matched) {
                BtmNormalizeAddrKeepRaw(&connection->lePeerAddr, &norm);
                matched = IsEqualAddr(norm.addr, ccAddr->addr);
            }
            if (matched) {
                break;
            }
        }
        connection = NULL;
        node = ListGetNextNode(node);
    }

    return connection;
}

BtmAclConnection *BtmAclFindConnectionByHandle(uint16_t handle)  // shared with btm_acl_features.c
{
    BtmAclConnection *connection = NULL;

    ListNode *node = ListGetFirstNode(g_aclList);
    while (node != NULL) {
        connection = ListGetNodeData(node);
        if (connection != NULL) {
            if (connection->connectionHandle == handle) {
                break;
            }
            connection = NULL;
        }

        node = ListGetNextNode(node);
    }

    return connection;
}

static int BtmAclCreateConnection(const BtAddr *addr)
{
    uint8_t pageScanRepetitionMode = HCI_PAGE_SCAN_REPETITION_MODE_R1;
    uint16_t clockOffset = 0;

    BtmInquiryInfo inquiryInfo = {0};
    int queryResult = BtmQueryInquiryInfoByAddr(addr, &inquiryInfo);
    if (queryResult == BT_SUCCESS) {
        pageScanRepetitionMode = inquiryInfo.pageScanRepetitionMode;
        clockOffset = inquiryInfo.clockOffset;
    }

    HciCreateConnectionParam param = {
        .bdAddr =
            {
                .raw = {0},
            },
        .packetType = (HCI_PACKET_TYPE_DM1 | HCI_PACKET_TYPE_DH1 | HCI_PACKET_TYPE_DM3 | HCI_PACKET_TYPE_DH3 |
                       HCI_PACKET_TYPE_DM5 | HCI_PACKET_TYPE_DH5),
        .pageScanRepetitionMode = pageScanRepetitionMode,
        .reserved = 0,
        .clockOffset = clockOffset,
        .allowRoleSwitch = BTM_IsControllerSupportRoleSwitch() ? HCI_ALLOW_ROLE_SWITCH : HCI_NOT_ALLOW_ROLE_SWITCH,
    };
    if (memcpy_s(param.bdAddr.raw, BT_ADDRESS_SIZE, addr->addr, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("[BTM] memcpy_s failed");
    }

    return HCI_CreateConnection(&param);
}

int BTM_AclConnect(const BtAddr *addr)
{
    if (addr == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    int result = BT_SUCCESS;
    MutexLock(g_aclListLock);
    if (ListGetSize(g_aclList) >= BTM_MAX_ACL) {
        MutexUnlock(g_aclListLock);
        result = BT_CONNECT_NUM_MAX;
    } else {
        BtmAclConnection *connection = BtmAclFindConnectionByAddr(addr);
        if (connection != NULL) {
            if (connection->state != CONNECTING) {
                result = BT_BAD_STATUS;
            }
            MutexUnlock(g_aclListLock);
        } else {
            connection = AllocAclConnection();
            if (connection != NULL) {
                connection->addr = *addr;
                connection->transport = TRANSPORT_BREDR_STACK;
                connection->isInitiator = true;
                connection->state = CONNECTING;
                connection->role = HCI_ROLE_MASTER;

                ListAddLast(g_aclList, connection);
            } else {
                MutexUnlock(g_aclListLock);
                return BT_NO_MEMORY;
            }
            result = BtmAclCreateConnection(addr);
            if (result != BT_SUCCESS) {
                ListRemoveNode(g_aclList, connection);
            }

            MutexUnlock(g_aclListLock);
        }
    }

    return result;
}

static void BtmAclTimeoutTask(void *context)
{
    BtmAclConnection *connection = (BtmAclConnection *)context;
    MutexLock(g_aclListLock);
    ListNode *node = ListGetFirstNode(g_aclList);
    while (node != NULL) {
        if (connection != ListGetNodeData(node)) {
            node = ListGetNextNode(node);
            continue;
        }
        if (connection->refCount == 0) {
            connection->state = DISCONNECTING;

            HciDisconnectParam disconnectParam = {
                .connectionHandle = connection->connectionHandle,
                .reason = HCI_REMOTE_USER_TERMINATED_CONNECTION,
            };
            HCI_Disconnect(&disconnectParam);
        }
        break;
    }
    MutexUnlock(g_aclListLock);
}

static void BtmAclTimeout(void *context)
{
    Thread *thread = BTM_GetProcessingThread();
    if (thread != NULL) {
        ThreadPostTask(thread, BtmAclTimeoutTask, context);
    }
}

static void BtmWriteLinkSupervisionTimeout(uint16_t connectionHandle)
{
    HciWriteLinkSupervisionTimeoutParam supervisionParam = {0};
    supervisionParam.handle = connectionHandle;
    supervisionParam.linkSupervisionTimeout = BTM_LINK_SUPERVISION_TIMEOUT;
    int supervisionResult = HCI_WriteLinkSupervisionTimeout(&supervisionParam);
    if (supervisionResult != BT_SUCCESS) {
        LOG_WARN("%{public}s: set link supervision timeout failed, handle:0x%{public}04x result:%{public}d",
            __FUNCTION__, connectionHandle, supervisionResult);
        return;
    }
    LOG_INFO("%{public}s: set link supervision timeout:0x%{public}04x handle:0x%{public}04x",
        __FUNCTION__, BTM_LINK_SUPERVISION_TIMEOUT, connectionHandle);
}

static void BtmOnReadLinkSupervisionTimeoutComplete(const HciReadLinkSupervisionTimeoutReturnParam *returnParam)
{
    if (returnParam == NULL) {
        return;
    }
    if (returnParam->status != HCI_SUCCESS) {
        LOG_WARN("%{public}s: read link supervision timeout failed, handle:0x%{public}04x status:%{public}u",
            __FUNCTION__, returnParam->handle, returnParam->status);
        BtmWriteLinkSupervisionTimeout(returnParam->handle);
        return;
    }
    LOG_INFO("%{public}s: current link supervision timeout:0x%{public}04x handle:0x%{public}04x", __FUNCTION__,
        returnParam->linkSupervisionTimeout, returnParam->handle);
    if (returnParam->linkSupervisionTimeout != BTM_LINK_SUPERVISION_TIMEOUT) {
        BtmWriteLinkSupervisionTimeout(returnParam->handle);
    }
}

static void BtmOnWriteLinkSupervisionTimeoutComplete(const HciWriteLinkSupervisionTimeoutReturnParam *returnParam)
{
    if (returnParam == NULL) {
        return;
    }
    if (returnParam->status != HCI_SUCCESS) {
        LOG_WARN("%{public}s: write link supervision timeout failed, handle:0x%{public}04x status:%{public}u",
            __FUNCTION__, returnParam->handle, returnParam->status);
    }
}

static void BtmUpdateLinkSupervisionTimeout(uint16_t connectionHandle)
{
    HciReadLinkSupervisionTimeoutParam readParam = {0};
    readParam.handle = connectionHandle;
    int readResult = HCI_ReadLinkSupervisionTimeout(&readParam);
    if (readResult != BT_SUCCESS) {
        LOG_WARN("%{public}s: read link supervision timeout failed, handle:0x%{public}04x result:%{public}d",
            __FUNCTION__, connectionHandle, readResult);
        BtmWriteLinkSupervisionTimeout(connectionHandle);
    }
}

static void BtmNotifyConnectionComplete(const HciConnectionCompleteEventParam *eventParam, BtAddr *addr,
    const uint8_t *cod)
{
    BtmAclConnectCompleteParam connectCompleteParam = {0};
    connectCompleteParam.status = eventParam->status;
    connectCompleteParam.connectionHandle = eventParam->connectionHandle;
    connectCompleteParam.addr = addr;
    if (memcpy_s(connectCompleteParam.classOfDevice, COD_SIZE, cod, COD_SIZE) != EOK) {
        LOG_ERROR("copy class of device failed");
    }
    connectCompleteParam.encyptionEnabled = eventParam->encryptionEnabled;

    MutexLock(g_aclCallbackListLock);
    ListNode *node = ListGetFirstNode(g_aclCallbackList);
    while (node != NULL) {
        BtmAclCallbacksBlock *block = (BtmAclCallbacksBlock *)ListGetNodeData(node);
        if (block->callbacks->connectionComplete != NULL) {
            block->callbacks->connectionComplete(&connectCompleteParam, block->context);
        }
        node = ListGetNextNode(node);
    }
    MutexUnlock(g_aclCallbackListLock);
}

/* Report an ACL connection completion to every registered upper layer callback. */
NO_SANITIZE("cfi") static void BtmOnConnectionComplete(const HciConnectionCompleteEventParam *eventParam)
{
    if (eventParam->linkType != HCI_LINK_TYPE_ACL ||
        (eventParam->status == HCI_CONNECTION_ALREADY_EXISTS)) {
        return;
    }

    BtAddr addr = {0};
    addr.type = BT_PUBLIC_DEVICE_ADDRESS;
    if (memcpy_s(addr.addr, BT_ADDRESS_SIZE, eventParam->bdAddr.raw, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("[BTM] memcpy_s failed");
    }

    uint8_t cod[COD_SIZE] = {0, 0, 0};

    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByAddr(&addr);
    if (connection != NULL) {
        if (eventParam->status == HCI_SUCCESS) {
            connection->connectionHandle = eventParam->connectionHandle;
            connection->state = CONNECTED;

            if (memcpy_s(cod, COD_SIZE, connection->remoteCod, COD_SIZE) != EOK) {
                LOG_ERROR("[BTM] memcpy_s failed");
            }

            AlarmSet(connection->timeoutTimer,
                connection->isInitiator ? ACL_TIMEOUT : ACL_PASSIVE_TIMEOUT,
                BtmAclTimeout,
                connection);
        } else {
            ListRemoveNode(g_aclList, connection);
        }
    }
    MutexUnlock(g_aclListLock);

    if (eventParam->status == HCI_SUCCESS) {
        HciReadRemoteVersionInformationParam cmdParam = {0};
        cmdParam.connectionHandle = eventParam->connectionHandle;
        HCI_ReadRemoteVersionInformation(&cmdParam);
        BtmUpdateLinkSupervisionTimeout(eventParam->connectionHandle);
    }

    BtmNotifyConnectionComplete(eventParam, &addr, cod);
}

static void BtmOnConnectionIndication(const HciConnectionIndicationEventParam *eventParam)
{
    if (eventParam->linkType != HCI_LINK_TYPE_ACL) {
        return;
    }

    BtAddr addr = {
        .addr = {0},
        .type = BT_PUBLIC_DEVICE_ADDRESS,
    };
    if (memcpy_s(addr.addr, BT_ADDRESS_SIZE, eventParam->bdAddr.raw, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("[BTM] memcpy_s failed");
    }

    MutexLock(g_aclListLock);
    if (ListGetSize(g_aclList) >= BTM_MAX_ACL) {
        MutexUnlock(g_aclListLock);
        HciRejectConnectionRequestParam param = {
            .bdAddr = eventParam->bdAddr,
            .reason = HCI_CONNECTION_REJECTED_DUE_TO_LIMITED_RESOURCES,
        };
        HCI_RejectConnectionRequest(&param);
        return;
    }

    BtmAclConnection *connection = AllocAclConnection();
    if (connection == NULL) {
        /* No slot for an inbound connection: reject it instead of dropping the
         * indication silently, so the peer learns the refusal immediately. */
        LOG_WARN("%{public}s: alloc failed, rejecting inbound connection", __FUNCTION__);
        HciRejectConnectionRequestParam rejectParam = {
            .bdAddr = eventParam->bdAddr,
            .reason = HCI_CONNECTION_REJECTED_DUE_TO_LIMITED_RESOURCES,
        };
        HCI_RejectConnectionRequest(&rejectParam);
        MutexUnlock(g_aclListLock);
        return;
    }

    connection->addr = addr;
    connection->transport = TRANSPORT_BREDR_STACK;
    connection->state = CONNECTING;
    connection->isInitiator = false;

    if (memcpy_s(connection->remoteCod, COD_SIZE, eventParam->classOfDevice, COD_SIZE) != EOK) {
        LOG_ERROR("[BTM] memcpy_s failed");
    }

    uint8_t role = HCI_ROLE_SLAVE;
    if (ListGetSize(g_aclList) > 0) {
        if (BTM_IsControllerSupportRoleSwitch()) {
            role = HCI_ROLE_MASTER;
        }
    }
    connection->role = role;

    ListAddLast(g_aclList, connection);

    HciAcceptConnectionReqestParam acceptParam = {
        .bdAddr = eventParam->bdAddr,
        .role = role,
    };
    int result = HCI_AcceptConnectionRequest(&acceptParam);
    if (result != BT_SUCCESS) {
        ListRemoveNode(g_aclList, connection);
    }

    MutexUnlock(g_aclListLock);
}

static void BtmConvertAddressForConnection(BtAddr *addr)
{
    /* 7885 unit 3: a stale RPA input is not a bond key - translate it to the
     * paired (identity) address first so the lookups below key correctly. */
    BtAddr pairedAddr;
    if (BTM_ConvertToPairedAddress(addr, &pairedAddr) == BT_SUCCESS) {
        *addr = pairedAddr;
    }

    bool localResolve = false;
    BtAddr address;
    if (BTM_IsControllerSupportLlPrivacy()) {
        if (BTM_IsDeviceInResolvingList(addr)) {
            int result = BTM_GetRemoteIdentityAddress(addr, &address);
            if (result == BT_SUCCESS) {
                *addr = address;
            }
        } else {
            localResolve = true;
        }
    } else {
        localResolve = true;
    }

    if (localResolve) {
        int result = BTM_GetCurrentRemoteAddress(addr, &address);
        if (result == BT_SUCCESS) {
            *addr = address;
        }
    }
}

int BtmLeExtendedCreateConnection(uint8_t initiatorFilterPolicy)
{
    /* Whitelist form: peer type ignored by the controller (1c gate record). */
    BtmLeCreateSetPeerAddrType(LE_CREATE_PEER_ADDR_TYPE_NONE);
    uint8_t ownAddressType = LOCAL_ADDR_TYPE_PUBLIC;
    if (BTM_GetOwnAddressType() == OWN_ADDRESS_TYPE_RANDOM) {
        ownAddressType = BTM_IsControllerSupportLlPrivacy() ? LOCAL_ADDR_TYPE_RPA_OR_RANDOM : LOCAL_ADDR_TYPE_RANDOM;
    }

    uint8_t countOfSets = 1;
    uint8_t initiatingPhys = LE_1M_PHY;
    if (BTM_IsControllerSupportLe2MPhy()) {
        initiatingPhys |= LE_2M_PHY;
        countOfSets++;
    }
    if (BTM_IsControllerSupportLeCodedPhy()) {
        initiatingPhys |= LE_CODED_PHY;
        countOfSets++;
    }

    uint16_t leScanInterval = g_leScanInterval;
    uint16_t leScanWindow = g_leScanWindow;

    HciLeConnectionParamSet *sets = MEM_MALLOC.alloc(sizeof(HciLeConnectionParamSet) * countOfSets);
    if (sets == NULL) {
        LOG_ERROR("sets is NULL");
        return BT_NO_MEMORY;
    }
    for (uint8_t i = 0; i < countOfSets; i++) {
        sets[i].scanInterval = leScanInterval;
        sets[i].scanWindow = leScanWindow;
        sets[i].connIntervalMin = LE_CONN_INTERVAL_MIN_DEFAULT;
        sets[i].connIntervalMax = LE_CONN_INTERVAL_MAX_DEFAULT;
        sets[i].connLatency = LE_CONN_LATENCY_DEFAULT;
        sets[i].supervisionTimeout = LE_SUPERVISION_TIMEOUT_DEFAULT;
        sets[i].minimumCELength = LE_MINIMUM_CE_LENGTH_DEFAULT;
        sets[i].maximumCELength = LE_MAXIMUM_CE_LENGTH_DEFAULT;
    }

    HciLeExtendedCreateConnectionParam param = {
        .initiatingFilterPolicy = initiatorFilterPolicy,
        .peerAddressType = 0,
        .peerAddress = {.raw = {0}},
        .ownAddressType = ownAddressType,
        .initiatingPhys = initiatingPhys,
        .sets = sets,
    };

    int result = HCI_LeExtendedCreateConnection(&param);

    MEM_MALLOC.free(sets);

    if (result == BT_SUCCESS) {
        BtmLeCreateSetInFlight(true);
    }
    return result;
}

static int BtmStartAutoConnectionInternal()
{
    if (g_autoConnectSuspendCount > 0) {
        /* Scanning owns the radio: remember the request, re-arm on resume. */
        g_autoConnectDeferred = true;
        return BT_SUCCESS;
    }
#if BTM_CONNECT_RETRY
    /* The white list (Filter Accept List) reconnect is a create like any other:
     * a leftover initiator has to be cancelled first and the scan suspended
     * while the command is posted (the arbiter hands the scan back when the
     * suspension expires). Skipping this made an automatic reconnect fail
     * whenever discovery or an application scan was running. */
    BtmSoftPrepLeCreate();
#endif
    int result;
    /* 7885 F7: the legacy whitelist create family is wedge-prone on the same
     * firmware as the legacy direct create - the extended whitelist form is
     * the latch-covered path whenever the controller can do 0x2043. */
    if (g_leCreateExtOnly || BTM_IsControllerSupportLeExtendedCreateConnection()) {
        result = BtmLeExtendedCreateConnection(INITIATOR_FILTER_USE_WHITE_LIST);
    } else {
        uint8_t ownAddressType = LOCAL_ADDR_TYPE_PUBLIC;
        if (BTM_GetOwnAddressType() == OWN_ADDRESS_TYPE_RANDOM) {
            ownAddressType =
                BTM_IsControllerSupportLlPrivacy() ? LOCAL_ADDR_TYPE_RPA_OR_RANDOM : LOCAL_ADDR_TYPE_RANDOM;
        }

        uint16_t leScanInterval = g_leScanInterval;
        uint16_t leScanWindow = g_leScanWindow;

        HciLeCreateConnectionParam param = {
            .leScanInterval = leScanInterval,
            .leScanWindow = leScanWindow,
            .initiatorFilterPolicy = INITIATOR_FILTER_USE_WHITE_LIST,
            .peerAddressType = 0,
            .peerAddress =
                {
                    .raw = {0},
                },
            .ownAddressType = ownAddressType,
            .connIntervalMin = LE_CONN_INTERVAL_MIN_DEFAULT,
            .connIntervalMax = LE_CONN_INTERVAL_MAX_DEFAULT,
            .connLatency = LE_CONN_LATENCY_DEFAULT,
            .supervisionTimeout = LE_SUPERVISION_TIMEOUT_DEFAULT,
            .minimumCELength = LE_MINIMUM_CE_LENGTH_DEFAULT,
            .maximumCELength = LE_MAXIMUM_CE_LENGTH_DEFAULT,
        };
        BtmLeCreateSetPeerAddrType(LE_CREATE_PEER_ADDR_TYPE_NONE);
        result = HCI_LeCreateConnection(&param);
    }
    if (result == BT_SUCCESS) {
        g_autoConnectPending = true;
        BtmLeCreateSetInFlight(true);
        g_falCreatePending = true;
        if (g_falCreateWatchdogTimer != NULL) {
            AlarmCancel(g_falCreateWatchdogTimer);
            AlarmSet(g_falCreateWatchdogTimer, BTM_FAL_CREATE_TIMEOUT_MS, BtmOnFalCreateWatchdog, NULL);
        }
    }
    return result;
}

/* Backoff schedule for the post-failure whitelist auto-connect restart:
 * 1s/2s/4s/8s, then 8s forever (shift capped at 3). An immediate inline restart makes the failure path
 * oscillate with a concurrent direct create - each completion event re-issues
 * the other side's create and the prep cancel ping-pongs at event rate. */
static void BtmOnAutoConnRestartTimeoutTask(void *context)
{
    (void)context;
    /* Snapshot outside g_autoConnectLock: BTM_IsLeConnectionPending takes
     * g_aclListLock, and aclList -> autoConnect is an existing nesting edge
     * (BTM_LeCancelConnect); reversing it here would ABBA-deadlock. */
    bool directPending = BTM_IsLeConnectionPending();
    MutexLock(g_autoConnectLock);
    if (!directPending && BtmGetDeviceCountInWhiteList() > 0) {
        (void)BtmStartAutoConnectionInternal();
    } else {
        LOG_INFO("%{public}s: auto-connect restart skipped directPending=%{public}d wl=%{public}u",
            __FUNCTION__, directPending ? 1 : 0, BtmGetDeviceCountInWhiteList());
    }
    MutexUnlock(g_autoConnectLock);
}

/* See BtmOnIdentityFallbackTimeout: alarm callbacks converge to the Stack thread. */
static void BtmOnAutoConnRestartTimeout(void *context)
{
    (void)context;
    int postRet = BTM_RunTaskInProcessingQueue(PROCESSING_QUEUE_ID_BTM, BtmOnAutoConnRestartTimeoutTask, NULL);
    if (postRet != BT_SUCCESS) {
        LOG_WARN("%{public}s: post auto-conn restart task failed %{public}d", __FUNCTION__, postRet);
    }
}

static void BtmOnFalCreateWatchdogTask(void *context)
{
    (void)context;
    MutexLock(g_autoConnectLock);
    if (!g_falCreatePending) {
        MutexUnlock(g_autoConnectLock);
        return;
    }
    LOG_WARN("%{public}s: FAL create watchdog fired, restart auto-connect", __FUNCTION__);
    g_falCreatePending = false;
    BtmScheduleAutoConnRestartLocked();
    MutexUnlock(g_autoConnectLock);
}

/* See BtmOnIdentityFallbackTimeout: alarm callbacks converge to the Stack
 * processing queue, so state guarded beyond g_autoConnectLock stays safe
 * when this path is extended. */
static void BtmOnFalCreateWatchdog(void *context)
{
    (void)context;
    int postRet = BTM_RunTaskInProcessingQueue(PROCESSING_QUEUE_ID_BTM, BtmOnFalCreateWatchdogTask, NULL);
    if (postRet != BT_SUCCESS) {
        LOG_WARN("%{public}s: post FAL watchdog task failed %{public}d", __FUNCTION__, postRet);
    }
}

/* Caller must hold g_autoConnectLock. */
static void BtmScheduleAutoConnRestartLocked(void)
{
    if (g_autoConnRestartTimer == NULL) {
        return;
    }
    /* Backoff schedule: 1s/2s/4s/8s, then 8s forever (shift capped at 3);
     * the historic 10s clamp was unreachable at this point and is removed. */
    uint32_t shift = g_autoConnRestartCount;
    if (shift > 3) {
        shift = 3;
    }
    uint32_t delay = 1000u << shift;
    if (g_autoConnRestartCount < 4) {
        g_autoConnRestartCount++;
    }
    AlarmCancel(g_autoConnRestartTimer);
    AlarmSet(g_autoConnRestartTimer, delay, BtmOnAutoConnRestartTimeout, NULL);
    LOG_INFO("%{public}s: auto-connect restart scheduled in %{public}ums (round %{public}u)",
        __FUNCTION__, delay, g_autoConnRestartCount);
}

int BtmStartAutoConnection()
{
    int result;
    MutexLock(g_autoConnectLock);
    if (BtmGetDeviceCountInWhiteList() > 0) {
        result = BtmStartAutoConnectionInternal();
    } else {
        result = BT_SUCCESS;
    }
    MutexUnlock(g_autoConnectLock);
    return result;
}

static int BtmStopAutoConnectionInternal(void)
{
    g_autoConnectPending = false;
    return HCI_LeCreateConnectionCancel();
}

/* Scan arbiter preemption. Suspend cancels a live create (the cancel complete
 * arrives as a connection event); resume re-arms the deferred request. */
int BTM_SuspendLeAutoConnect(void)
{
    MutexLock(g_autoConnectLock);
    g_autoConnectSuspendCount++;
    if (g_autoConnectPending) {
        g_autoConnectDeferred = true;
        (void)BtmStopAutoConnectionInternal();
    }
    MutexUnlock(g_autoConnectLock);
    return BT_SUCCESS;
}

int BTM_ResumeLeAutoConnect(void)
{
    /* Snapshot outside g_autoConnectLock: BTM_IsLeConnectionPending takes
     * g_aclListLock, and aclList -> autoConnect is an existing nesting edge;
     * reversing it here would ABBA-deadlock. */
    bool directPending = BTM_IsLeConnectionPending();
    MutexLock(g_autoConnectLock);
    if (g_autoConnectSuspendCount > 0) {
        g_autoConnectSuspendCount--;
    }
    if (g_autoConnectSuspendCount == 0 && g_autoConnectDeferred) {
        g_autoConnectDeferred = false;
        /* A pending direct create owns the initiator: restarting the whitelist
         * auto-connect here would cancel it (create prep cancels an in-flight
         * create). The conn-complete failure path re-schedules auto-connect
         * with backoff when the direct attempt ends without a connection. */
        if (BtmGetDeviceCountInWhiteList() > 0 && !directPending &&
            BtmStartAutoConnectionInternal() != BT_SUCCESS) {
            /* Re-arm failed: keep it pending so a later resume retries. */
            g_autoConnectDeferred = true;
        }
    }
    MutexUnlock(g_autoConnectLock);
    return BT_SUCCESS;
}

bool BTM_IsLeAutoConnectPending(void)
{
    bool pending;
    MutexLock(g_autoConnectLock);
    pending = g_autoConnectPending;
    MutexUnlock(g_autoConnectLock);
    return pending;
}

int BtmStopAutoConnection()
{
    int result;
    MutexLock(g_autoConnectLock);
    if (BtmGetDeviceCountInWhiteList() > 0) {
        result = BtmStopAutoConnectionInternal();
    } else {
        result = BT_SUCCESS;
    }
    MutexUnlock(g_autoConnectLock);
    return result;
}

static void BtmUpdateWhiteList()
{
    BtmWhiteListPendingAction *action = QueueTryDequeue(g_leWhiteListPendingActionQueue);
    while (action != NULL) {
        uint8_t whiteListAddressType = (action->addr.type == BT_PUBLIC_DEVICE_ADDRESS) ? WHITE_LIST_ADDRESS_TYPE_PUBLIC
                                                                                       : WHITE_LIST_ADDRESS_TYPE_RANDOM;
        if (action->action == ACTION_ADD_TO_WHITE_LIST) {
            BtmAddDeviceToWhiteList(whiteListAddressType, &action->addr);
        } else if (action->action == ACTION_REMOVE_FORM_WHITE_LIST) {
            BtmRemoveDeviceFromWhiteList(whiteListAddressType, &action->addr);
        }
        MEM_MALLOC.free(action);

        action = QueueTryDequeue(g_leWhiteListPendingActionQueue);
    }
}

static int BtmLeCreateConnection(const BtAddr *addr)
{
    MutexLock(g_autoConnectLock);
    if (BtmGetDeviceCountInWhiteList() > 0) {
        BtmWhiteListPendingAction *action = MEM_MALLOC.alloc(sizeof(BtmWhiteListPendingAction));
        if (action != NULL) {
            action->action = ACTION_ADD_TO_WHITE_LIST;
            action->addr = *addr;
            if (!QueueEnqueue(g_leWhiteListPendingActionQueue, action)) {
                MEM_MALLOC.free(action);
            }
        } else {
            /* Dropping the deferred add leaves the FAL out of sync with the bond
             * database; surface it so the desync is diagnosable. */
            LOG_WARN("%{public}s: pending add alloc failed, FAL desync", __FUNCTION__);
        }
        MutexUnlock(g_autoConnectLock);
        return BtmStopAutoConnectionInternal();
    } else {
        uint8_t whiteListAddressType =
            (addr->type == BT_PUBLIC_DEVICE_ADDRESS) ? WHITE_LIST_ADDRESS_TYPE_PUBLIC : WHITE_LIST_ADDRESS_TYPE_RANDOM;
        BtmAddDeviceToWhiteList(whiteListAddressType, addr);
        MutexUnlock(g_autoConnectLock);
        return BtmStartAutoConnectionInternal();
    }
}

#if BTM_CONNECT_RETRY
/* A BR page in progress occupies the same controller create channel as LE
 * create. Count CONNECTING as well as CONNECTED when the board quirk is
 * enabled; default off preserves the historical behaviour. */
#ifndef BR_PAGE_BLOCKS_LE_CREATE
#define BR_PAGE_BLOCKS_LE_CREATE 0
#endif
static bool BtmHasBrAclInProgressUnlocked(void)
{
    ListNode *node = ListGetFirstNode(g_aclList);
    while (node != NULL) {
        BtmAclConnection *connection = (BtmAclConnection *)ListGetNodeData(node);
        if (connection != NULL && connection->transport == TRANSPORT_BREDR_STACK &&
            (connection->state == CONNECTED ||
             (BR_PAGE_BLOCKS_LE_CREATE && connection->state == CONNECTING))) {
            return true;
        }
        node = ListGetNextNode(node);
    }
    return false;
}

static int BtmLeCreateConnectionDirect(const BtAddr *addr)
{
    uint8_t ownAddressType = LOCAL_ADDR_TYPE_PUBLIC;
    if (BTM_GetOwnAddressType() == OWN_ADDRESS_TYPE_RANDOM) {
        ownAddressType =
            BTM_IsControllerSupportLlPrivacy() ? LOCAL_ADDR_TYPE_RPA_OR_RANDOM : LOCAL_ADDR_TYPE_RANDOM;
    }

    uint8_t peerAddressType =
        (addr->type == BT_PUBLIC_DEVICE_ADDRESS) ? PEER_ADDR_TYPE_PUBLIC : PEER_ADDR_TYPE_RANDOM;
    BtmLeCreateSetPeerAddrType(peerAddressType);

    HciLeCreateConnectionParam param = {
        .leScanInterval = g_leScanInterval,
        .leScanWindow = g_leScanWindow,
        .initiatorFilterPolicy = INITIATOR_FILTER_NO_WHITE_LIST,
        .peerAddressType = peerAddressType,
        .peerAddress = {.raw = {0}},
        .ownAddressType = ownAddressType,
        .connIntervalMin = LE_CONN_INTERVAL_MIN_DEFAULT,
        .connIntervalMax = LE_CONN_INTERVAL_MAX_DEFAULT,
        .connLatency = LE_CONN_LATENCY_DEFAULT,
        .supervisionTimeout = LE_SUPERVISION_TIMEOUT_DEFAULT,
        .minimumCELength = LE_MINIMUM_CE_LENGTH_DEFAULT,
        .maximumCELength = LE_MAXIMUM_CE_LENGTH_DEFAULT,
    };
    if (memcpy_s(param.peerAddress.raw, BT_ADDRESS_SIZE, addr->addr, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("%{public}s: copy peer address failed", __FUNCTION__);
        return BT_OS_ERROR;
    }

    char anonAddr[BT_LOG_ADDR_STR_LEN];
    BtLogAnonAddrFormat(anonAddr, addr->addr);
    LOG_INFO("%{public}s: legacy DIRECT create peerType=%{public}u addr=%{public}s",
        __FUNCTION__, peerAddressType, anonAddr);
    int result = HCI_LeCreateConnection(&param);
    if (result == BT_SUCCESS) {
        BtmLeCreateSetInFlight(true);
        /* Same direct-create timeout as the extended form. */
        BtmLeCreateSetIdentityAddr(addr);
        AlarmSet(g_leIdentityFallbackTimer, BTM_LE_CREATE_CONN_TIMEOUT_MS,
            BtmOnIdentityFallbackTimeout, NULL);
    }
    return result;
}

static int BtmIssueLeCreate(const BtAddr *addr)
{
    if (BtmRetryIsDirect()) {
        /* Unit D: the DIRECT selector picks the command form by the create lock
         * (g_leCreateExtOnly). The legacy form stays the default and the
         * send-failure fallback. */
        if (g_leCreateExtOnly) {
            char anonAddr[BT_LOG_ADDR_STR_LEN];
            BtLogAnonAddrFormat(anonAddr, addr->addr);
            LOG_WARN("create issue: extended direct addr=%{public}s type=%{public}u",
                anonAddr, addr->type);
            return BtmLeExtendedCreateConnectionDirect(addr);
        }
        char anonAddr[BT_LOG_ADDR_STR_LEN];
        BtLogAnonAddrFormat(anonAddr, addr->addr);
        LOG_WARN("create issue: legacy direct addr=%{public}s type=%{public}u",
            anonAddr, addr->type);
        return BtmLeCreateConnectionDirect(addr);
    }
    return BtmLeCreateConnection(addr);
}

/* Extended direct create body (0x2043, Vol 4 Part E 7.8.66) with an explicit
 * peer address type; the identity lookup lives in the wrapper below so the
 * plain fallback can force 0x00/0x01 without being re-upgraded. */
static int BtmLeExtCreateConnectionDirectTyped(const BtAddr *addr, uint8_t peerAddressType)
{
    uint8_t ownAddressType = LOCAL_ADDR_TYPE_PUBLIC;
    if (BTM_GetOwnAddressType() == OWN_ADDRESS_TYPE_RANDOM) {
        ownAddressType =
            BTM_IsControllerSupportLlPrivacy() ? LOCAL_ADDR_TYPE_RPA_OR_RANDOM : LOCAL_ADDR_TYPE_RANDOM;
    }
    HciLeConnectionParamSet set = {
        .scanInterval = g_leScanInterval,
        .scanWindow = g_leScanWindow,
        .connIntervalMin = LE_CONN_INTERVAL_MIN_DEFAULT,
        .connIntervalMax = LE_CONN_INTERVAL_MAX_DEFAULT,
        .connLatency = LE_CONN_LATENCY_DEFAULT,
        .supervisionTimeout = LE_SUPERVISION_TIMEOUT_DEFAULT,
        .minimumCELength = LE_MINIMUM_CE_LENGTH_DEFAULT,
        .maximumCELength = LE_MAXIMUM_CE_LENGTH_DEFAULT,
    };
    BtmLeCreateSetPeerAddrType(peerAddressType);
    HciLeExtendedCreateConnectionParam param = {
        .initiatingFilterPolicy = INITIATOR_FILTER_NO_WHITE_LIST,
        .peerAddressType = peerAddressType,
        .peerAddress = {.raw = {0}},
        .ownAddressType = ownAddressType,
        .initiatingPhys = LE_1M_PHY,
        .sets = &set,
    };
    if (memcpy_s(param.peerAddress.raw, BT_ADDRESS_SIZE, addr->addr, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("%{public}s: copy peer address failed", __FUNCTION__);
        return BT_OS_ERROR;
    }
    char anonAddr[BT_LOG_ADDR_STR_LEN];
    BtLogAnonAddrFormat(anonAddr, addr->addr);
    LOG_INFO("%{public}s: extended direct create addr=%{public}s "
             "peerType=%{public}u ownType=%{public}u",
        __FUNCTION__, anonAddr, param.peerAddressType, ownAddressType);
    int result = HCI_LeExtendedCreateConnection(&param);
    if (result == BT_SUCCESS) {
        BtmLeCreateSetInFlight(true);
    }
    return result;
}

/* Identity-form (7.8.66 0x02/0x03) create upgrade switch. Hardcoded on: a
 * controller that rejects the identity types fails the create in place and the
 * failure-event fallback retries in the plain form (BtmRetryLeCreatePlain), so
 * no build-time escape hatch is needed today. Promote this to a build/runtime
 * feature if a board ever has to skip the upgrade. */
static bool g_leIdentityTypeUpgradeEnabled = true;

/* Directed Extended Create Connection [v1]: the extended form of the legacy
 * direct create, used when the create lock g_leCreateExtOnly is set (controller
 * rejects the legacy 0x200D form at runtime).
 * LE 1M only, same parameter defaults as the legacy direct form. */
static int BtmLeExtendedCreateConnectionDirect(const BtAddr *addr)
{
    uint8_t peerAddressType =
        (addr->type == BT_PUBLIC_DEVICE_ADDRESS) ? PEER_ADDR_TYPE_PUBLIC : PEER_ADDR_TYPE_RANDOM;
    /* 7.8.66 Peer_Address_Type 0x02/0x03 (identity form): the controller matches
     * advertisers by resolving their RPA against the resolving list, immune to
     * peer RPA rotation. Lookup-driven - the bond identity is known
     * from the paired-device list, not from the stored type byte. */
    if (!g_leIdentityTypeUpgradeEnabled) {
        LOG_WARN("create issue: identity upgrade disabled, type stays 0x%{public}02x", peerAddressType);
    } else if (BtmIsLeBondIdentityAddress(addr)) {
        peerAddressType = (addr->type == BT_PUBLIC_DEVICE_ADDRESS) ? PEER_ADDR_TYPE_PUBLIC_IDENTITY
                                                                    : PEER_ADDR_TYPE_RANDOM_IDENTITY;
        LOG_WARN("create issue: identity type upgraded to 0x%{public}02x", peerAddressType);
    } else {
        LOG_WARN("create issue: identity lookup miss, type stays 0x%{public}02x", peerAddressType);
    }
    int result = BtmLeExtCreateConnectionDirectTyped(addr, peerAddressType);
    if (result == BT_SUCCESS) {
        /* Arm the direct-create timeout for every direct create (the peer
         * stack arms its per-device direct-connect alarm the same way; only
         * the identity form additionally flags the upgrade for the
         * failure-event fallback). */
        BtmLeCreateSetIdentityUpgraded(peerAddressType > PEER_ADDR_TYPE_RANDOM);
        BtmLeCreateSetIdentityAddr(addr);
        AlarmSet(g_leIdentityFallbackTimer, BTM_LE_CREATE_CONN_TIMEOUT_MS,
            BtmOnIdentityFallbackTimeout, NULL);
    }
    return result;
}

/* Create prep: cancel any leftover initiator, then suspend the scan for the
 * command post (the arbiter hands the scan back when the suspension expires).
 * No scan stop: no stack stops scanning before creating. */
static void BtmSoftPrepLeCreate(void)
{
    /* A completion event is consumed long after its initiator command was
     * issued. Generation pins the event to the create attempt that produced
     * it, so a late failure cannot mark a newer plaintext retry. */
    (void)atomic_fetch_add_explicit(&g_leCreateGeneration, 1U, memory_order_seq_cst);

    /* Always cancel initiator (even if WL empty) - a leftover Extended Create
     * pending is the usual cause of HCI 0x0C COMMAND_DISALLOWED. The scan is
     * suspended rather than stopped: the arbiter hands it back to its owner when
     * the suspension expires, so a create that never completes cannot cost the
     * scan for the rest of the boot.
     * The cancel is sent only when a create is actually in flight. An
     * unconditional cancel lets a whitelist auto-restart and a concurrent
     * direct create cancel each other at event rate; an idle initiator needs
     * no cancel. */
    if (BtmLeCreateIsInFlight()) {
        (void)HCI_LeCreateConnectionCancel();
    }
    /* Bounded scan inhibit (was bt_dm_le_scan_inhibit, restored in the core
     * scanner as BtifInhibitBleScan): 5s matches the dm-era
     * BT_LE_SCAN_INHIBIT_CONNECT_MS. The scan re-evaluates and resumes itself
     * on expiry, so a create that never completes cannot cost the scan. */
    BtifInhibitBleScan(5000);
}

static void BtmOnIdentityFallbackTimeoutTask(void *context)
{
    (void)context;
    if (!IS_INITIALIZED()) {
        return;
    }
    /* Disable drops the LE module but not the stack: a pending create that
     * never completed (and a cancel the firmware never answered) leaves the
     * in-flight flag set, so the timer must not act while LE is down - the
     * peer stacks cancel pending-create timers at teardown for the same
     * reason (handler-thread-bound alarms). */
    if (!GapIsLeEnable()) {
        BtmLeCreateSetIdentityUpgraded(false);
        BtmLeCreateSetPlainRetryPending(false);
        return;
    }
    /* Direct create produced no completion event within the timeout (peer
     * stack shape: cancel, fail the requester through the cancel completion,
     * fall back to the whitelist auto-connect). The pending flag routes the
     * two cancel-completion shapes (0x02 connection complete, or a failed
     * cancel with no connection complete) to the whitelist instead of the
     * failure-event plain retry. */
    if (!BtmLeCreateIsInFlight()) {
        return;
    }
    if (BtmLeCreateGetPlainRetryActive()) {
        /* The plain retry is a direct create under the same timeout: it went
         * silent too, so cancel it and land on the whitelist. */
        LOG_ERROR("%{public}s: plain retry create silent, cancel + whitelist fallback", __FUNCTION__);
        (void)HCI_LeCreateConnectionCancel();
        return;
    }
    BtmLeCreateSetPlainRetryPending(true);
    BtmLeCreateSetIdentityUpgraded(false);
    LOG_ERROR("%{public}s: direct create silent, cancel + whitelist fallback", __FUNCTION__);
    (void)HCI_LeCreateConnectionCancel();
}

/* Alarm callbacks run on the alarm thread; converge the HCI cancel and the
 * scan inhibit onto the Stack thread, the stack's single execution context. */
static void BtmOnIdentityFallbackTimeout(void *context)
{
    (void)context;
    int postRet = BTM_RunTaskInProcessingQueue(PROCESSING_QUEUE_ID_BTM, BtmOnIdentityFallbackTimeoutTask, NULL);
    if (postRet != BT_SUCCESS) {
        LOG_WARN("%{public}s: post identity-fallback task failed %{public}d", __FUNCTION__, postRet);
    }
}

/* One plain-form retry for a failed identity-form create. The peer type is
 * forced (no identity lookup), so the retry cannot be upgraded again;
 * soft-prep reuses the shared leftover-cancel + scan-suspend post. When the
 * retry cannot even be issued, the whitelist auto-connect is the fallback. */
static void BtmRetryLeCreatePlain(void)
{
    BtmLeCreateSetPlainRetryPending(false);
    BtmLeCreateSetIdentityUpgraded(false);
    BtmLeCreateSetPeerAddrType(LE_CREATE_PEER_ADDR_TYPE_NONE);
    BtmSoftPrepLeCreate();
    BtAddr identityAddr = BtmLeCreateGetIdentityAddr();
    const BtAddr *addr = &identityAddr;
    int result;
    if (g_leCreateExtOnly) {
        uint8_t peerAddrType =
            (addr->type == BT_PUBLIC_DEVICE_ADDRESS) ? PEER_ADDR_TYPE_PUBLIC : PEER_ADDR_TYPE_RANDOM;
        result = BtmLeExtCreateConnectionDirectTyped(addr, peerAddrType);
    } else {
        result = BtmLeCreateConnectionDirect(addr);
    }
    if (result == BT_SUCCESS) {
        BtmLeCreateSetPlainRetryActive(true);
        /* The retry is a direct create too: same per-create timeout. */
        AlarmSet(g_leIdentityFallbackTimer, BTM_LE_CREATE_CONN_TIMEOUT_MS,
            BtmOnIdentityFallbackTimeout, NULL);
        char anonAddr[BT_LOG_ADDR_STR_LEN];
        BtLogAnonAddrFormat(anonAddr, addr->addr);
        LOG_ERROR("plain retry create issued addr=%{public}s type=%{public}u",
            anonAddr, addr->type);
    } else {
        LOG_ERROR("plain retry create issue failed, fall back to whitelist auto-connect");
        (void)BtmStartAutoConnection();
    }
}

/* A failed cancel means the controller had no create pending: no connection
 * complete follows, so a pending watchdog fallback completes here - same
 * whitelist destination as the 0x02 connection-complete path. A successful
 * cancel is followed by a HCI_UNKNOWN_CONNECTION_IDENTIFIER connection
 * complete, which the whitelist helper consumes instead. */
static void BtmOnLeCreateConnectionCancelComplete(const HciLeCreateConnectionCancelReturnParam *returnParam)
{
    if (!GapIsLeEnable()) {
        BtmLeCreateSetPlainRetryPending(false);
        return;
    }
    if (returnParam->status != HCI_SUCCESS && BtmLeCreateGetPlainRetryPending()) {
        BtmLeCreateSetPlainRetryPending(false);
        (void)BtmStartAutoConnection();
    }
}

static void BtmOnDeferredLeCreateTimeoutTask(void *context)
{
    (void)context;
    LOG_INFO("%{public}s: deferred LE create after BR prep", __FUNCTION__);
    BtAddr retryAddr = BtmRetryGetAddr();
    BtmRetrySetPending(false);
    /* The CONNECTING entry can be removed (e.g. canceled) while the defer
     * timer is pending - never resurrect it with a fresh create. */
    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindLeConnectionByAddr(&retryAddr);
    bool stillConnecting = connection != NULL && connection->state == CONNECTING;
    MutexUnlock(g_aclListLock);
    if (!stillConnecting) {
        /* Drop is terminal and report-free: the record owner (cancel path,
         * completion event, teardown) carries the outcome. Diagnose only. */
        BtmDiagnoseDroppedRetryCreate(&retryAddr);
        return;
    }
    /* Issue with the converted key (find above used the raw record key == slot
     * key, route 2): the FAL add/remove domain keeps the converted key. */
    BtAddr cmdAddr = retryAddr;
    BtmConvertAddressForConnection(&cmdAddr);
    BtmSoftPrepLeCreate();
    (void)BtmIssueLeCreate(&cmdAddr);
}

/* See BtmOnIdentityFallbackTimeout: alarm callbacks converge to the Stack thread. */
static void BtmOnDeferredLeCreateTimeout(void *context)
{
    (void)context;
    int postRet = BTM_RunTaskInProcessingQueue(PROCESSING_QUEUE_ID_BTM, BtmOnDeferredLeCreateTimeoutTask, NULL);
    if (postRet != BT_SUCCESS) {
        LOG_WARN("%{public}s: post deferred create task failed %{public}d", __FUNCTION__, postRet);
    }
}
#endif

int BTM_LeConnect(const BtAddr *addr)
{
    if (addr == NULL) {
        return BT_BAD_PARAM;
    }
    char anonAddr[BT_LOG_ADDR_STR_LEN];
    BtLogAnonAddrFormat(anonAddr, addr->addr);
    LOG_INFO("%{public}s: entry addr=%{public}s type=%{public}u",
        __FUNCTION__, anonAddr, addr->type);

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }


    int result = BT_SUCCESS;

    BtAddr leAddr = *addr;
    BtmConvertAddressForConnection(&leAddr);

#if BTM_CONNECT_RETRY
    BtmSoftPrepLeCreate();
    (void)BtmStopAutoConnection();
    BtmRetryResetCount();
    /* A dedicated direct connect supersedes auto-reconnect backoff: an
     * upper-layer initiator is actively driving, so the restart timer
     * restarts from the 1s base afterwards. */
    BtmAutoConnRestartResetCount();
    /* Always DIRECT for dedicated BTM_LeConnect — the DIRECT selector picks the
     * command form (legacy/extended) via the create lock g_leCreateExtOnly; the
     * whitelist form stays reserved for auto-reconnect. (The earlier "whitelist
     * Extended returns 0x0C" justification was specific to the legacy-command
     * wedge and is superseded by the Unit D latch.) */
    BtmRetrySetDirect(true);
#else
    (void)BtmStopAutoConnection();
#endif

    MutexLock(g_aclListLock);

    if (ListGetSize(g_aclList) >= BTM_MAX_ACL) {
        MutexUnlock(g_aclListLock);
        return BT_CONNECT_NUM_MAX;
    }

    BtmAclConnection *connection = BtmAclFindLeConnectionByAddr(addr);
    if (connection != NULL) {
        if (connection->state == CONNECTED) {
            /*
             * ACL already up (typical right after LE pairing). Returning BT_BAD_STATUS
             * made ATT/GATT fail immediately. Leave reuse to AttLeConnectProcess which
             * completes ATT on the existing handle; still log here for diagnosis.
             */
            LOG_INFO("%{public}s: LE ACL already CONNECTED handle=0x%04X (upper layer should reuse)",
                __FUNCTION__, connection->connectionHandle);
            result = BT_BAD_STATUS;
        } else if (connection->state != CONNECTING) {
            result = BT_BAD_STATUS;
        }
#if BTM_CONNECT_RETRY
        else {
            /* Already CONNECTING (e.g. BT-on auto reconnect) — re-arm DIRECT create.
             * Arm with the record (raw) key so the slot stays in the record-key
             * domain (route 2; the conversion moves to the issue points). */
            result = BtmRetryDeferArm(addr);
            BtAddr slotKey = BtmRetryGetAddr();
            if (result == BT_SUCCESS &&
                (!IsEqualAddr(slotKey.addr, connection->addr.addr) || slotKey.type != connection->addr.type)) {
                LOG_ERROR("%{public}s: retry slot key drifted from record key", __FUNCTION__);
            }
            MutexUnlock(g_aclListLock);
            if (result != BT_SUCCESS) {
                return result;
            }
            LOG_INFO("%{public}s: already CONNECTING — defer %{public}dms DIRECT LE create",
                __FUNCTION__, BTM_LE_CREATE_DEFER_MS);
            return BT_SUCCESS;
        }
#endif
    } else {
        connection = AllocAclConnection();
        if (connection != NULL) {
            connection->addr = *addr;
            connection->transport = TRANSPORT_LE_STACK;
            connection->isInitiator = true;
            connection->state = CONNECTING;

            if (BTM_GetOwnAddressType() == OWN_ADDRESS_TYPE_RANDOM) {
                // Random Address
                BTM_GetLeRandomAddress(&connection->leLocalAddr);
            } else {
                // Public Address
                BTM_GetLocalAddr(&connection->leLocalAddr);
            }

            connection->lePeerAddr = leAddr;

            ListAddLast(g_aclList, connection);
        } else {
            /* No connection record: report the allocation failure instead of
             * falling through to a success the caller will wait on forever. */
            MutexUnlock(g_aclListLock);
            return BT_NO_MEMORY;
        }

#if BTM_CONNECT_RETRY
        bool brUp = BtmHasBrAclInProgressUnlocked();
        /* Arm with the record (raw) key: slot, record and all readers stay in
         * one key domain; conversion happens at the issue points. */
        result = BtmRetryDeferArm(addr);
        BtAddr slotKey = BtmRetryGetAddr();
        if (result == BT_SUCCESS &&
            (!IsEqualAddr(slotKey.addr, connection->addr.addr) || slotKey.type != connection->addr.type)) {
            LOG_ERROR("%{public}s: retry slot key drifted from record key", __FUNCTION__);
        }
        if (result != BT_SUCCESS && connection != NULL) {
            /* Retry slot owned by another peer's pending defer: drop the entry
             * registered above so it cannot dangle in CONNECTING. */
            ListRemoveNode(g_aclList, connection);
        }
        MutexUnlock(g_aclListLock);
        if (result != BT_SUCCESS) {
            return result;
        }
        LOG_INFO("%{public}s: defer %{public}dms then DIRECT LE create (brAcl=%{public}d)",
            __FUNCTION__, BTM_LE_CREATE_DEFER_MS, brUp ? 1 : 0);
        return BT_SUCCESS;
#else
        result = BtmLeCreateConnection(&leAddr);
#endif
    }

    MutexUnlock(g_aclListLock);

    return result;
}

// Ranges of the PAwR pair of LE Extended Create Connection [v2] (7.8.66);
// kept in sync with the [v1]/[v2] senders in hci_cmd_le_controller.c and
// hci_cmd_le_controller_5_4.c.
#define PAWR_CONNECT_ADVERTISING_HANDLE_MAX 0xEF
#define PAWR_CONNECT_SUBEVENT_MAX 0x7F

// Same command as BtmLeExtendedCreateConnection above, but directed at a
// specific synchronized device from a subevent of a local PAwR train
// (7.8.66 [v2]). The parameter sets and their defaults mirror the [v1]
// builder; with the Advertising_Handle/Subevent pair used, the Controller
// ignores Initiator_Filter_Policy, Initiating_PHYs, Scan_Interval and
// Scan_Window and selects the connection parameter set of the PHY the train
// operates on (see the sender comment in hci_cmd_le_controller_5_4.c).
static int BtmLeExtendedCreateConnectionV2(const BtAddr *addr, uint8_t advertisingHandle, uint8_t subevent)
{
    uint8_t ownAddressType = LOCAL_ADDR_TYPE_PUBLIC;
    if (BTM_GetOwnAddressType() == OWN_ADDRESS_TYPE_RANDOM) {
        ownAddressType = BTM_IsControllerSupportLlPrivacy() ? LOCAL_ADDR_TYPE_RPA_OR_RANDOM : LOCAL_ADDR_TYPE_RANDOM;
    }

    uint8_t countOfSets = 1;
    uint8_t initiatingPhys = LE_1M_PHY;
    if (BTM_IsControllerSupportLe2MPhy()) {
        initiatingPhys |= LE_2M_PHY;
        countOfSets++;
    }
    if (BTM_IsControllerSupportLeCodedPhy()) {
        initiatingPhys |= LE_CODED_PHY;
        countOfSets++;
    }

    uint16_t leScanInterval = g_leScanInterval;
    uint16_t leScanWindow = g_leScanWindow;

    HciLeConnectionParamSet *sets = MEM_MALLOC.alloc(sizeof(HciLeConnectionParamSet) * countOfSets);
    if (sets == NULL) {
        LOG_ERROR("sets is NULL");
        return BT_NO_MEMORY;
    }
    for (uint8_t i = 0; i < countOfSets; i++) {
        sets[i].scanInterval = leScanInterval;
        sets[i].scanWindow = leScanWindow;
        sets[i].connIntervalMin = LE_CONN_INTERVAL_MIN_DEFAULT;
        sets[i].connIntervalMax = LE_CONN_INTERVAL_MAX_DEFAULT;
        sets[i].connLatency = LE_CONN_LATENCY_DEFAULT;
        sets[i].supervisionTimeout = LE_SUPERVISION_TIMEOUT_DEFAULT;
        sets[i].minimumCELength = LE_MINIMUM_CE_LENGTH_DEFAULT;
        sets[i].maximumCELength = LE_MAXIMUM_CE_LENGTH_DEFAULT;
    }

    HciLeExtendedCreateConnectionV2Param param = {
        .advertisingHandle = advertisingHandle,
        .subevent = subevent,
        // Ignored by the Controller when the PAwR pair above is used
        // (7.8.66); peer-address-direct encoding for the fallback safety of
        // the sender validation.
        .initiatingFilterPolicy = INITIATOR_FILTER_NO_WHITE_LIST,
        .peerAddressType =
            (addr->type == BT_PUBLIC_DEVICE_ADDRESS) ? PEER_ADDR_TYPE_PUBLIC : PEER_ADDR_TYPE_RANDOM,
        .peerAddress = {.raw = {0}},
        .ownAddressType = ownAddressType,
        .initiatingPhys = initiatingPhys,
        .sets = sets,
    };
    if (memcpy_s(param.peerAddress.raw, sizeof(HciBdAddr), addr->addr, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("[BTM] memcpy_s failed");
    }

    int result = HCI_LeExtendedCreateConnectionV2(&param);

    MEM_MALLOC.free(sets);
    if (result == BT_SUCCESS) {
        BtmLeCreateSetInFlight(true);
    }
    return result;
}

// Whether any recorded LE connect attempt (address-based or from a PAwR
// train) is currently in progress. The Link Layer allows a single
// outstanding connection request; the address-based path serializes
// attempts through the Filter Accept List machinery while a train-based
// attempt is one-shot, so the train-based entry refuses to overlap instead
// of queueing. Note: a background auto-connect attempt (Filter Accept List
// auto-connection) is not recorded in g_aclList and is therefore not covered
// by this check; such an overlap is not rejected here and is left to the
// Controller to arbitrate (a disallowed command is surfaced through the
// ordinary failure callbacks).
// Caller must hold g_aclListLock.
static bool BtmIsLeConnectAttemptInProgress(void)
{
    ListNode *node = ListGetFirstNode(g_aclList);
    while (node != NULL) {
        BtmAclConnection *connection = ListGetNodeData(node);
        if (connection->transport == TRANSPORT_LE_STACK && connection->state == CONNECTING) {
            return true;
        }
        node = ListGetNextNode(node);
    }
    return false;
}

// Start the train-based connect attempt behind BTM_LeConnectFromPawr: create
// the CONNECTING record and send the [v2] connect command. Caller must hold
// g_aclListLock. A record for the address that already exists (connected or
// still connecting), or any other in-flight LE connect attempt, fails the
// call - one connection request at a time; the train-based path does not
// queue, the address-based path serializes attempts through the Filter
// Accept List machinery instead. On a send failure the record is dropped
// again so no CONNECTING entry lingers for an attempt that never left.
static int BtmStartLePawrConnectAttemptLocked(
    const BtAddr *addr, const BtAddr *leAddr, uint8_t advertisingHandle, uint8_t subevent)
{
    BtmAclConnection *connection = BtmAclFindLeConnectionByAddr(addr);
    if (connection != NULL || BtmIsLeConnectAttemptInProgress()) {
        return BT_BAD_STATUS;
    }

    connection = AllocAclConnection();
    if (connection == NULL) {
        return BT_NO_MEMORY;
    }
    connection->addr = *addr;
    connection->transport = TRANSPORT_LE_STACK;
    connection->isInitiator = true;
    connection->state = CONNECTING;

    if (BTM_GetOwnAddressType() == OWN_ADDRESS_TYPE_RANDOM) {
        // Random Address
        BTM_GetLeRandomAddress(&connection->leLocalAddr);
    } else {
        // Public Address
        BTM_GetLocalAddr(&connection->leLocalAddr);
    }
    connection->lePeerAddr = *leAddr;

    ListAddLast(g_aclList, connection);

    int result = BtmLeExtendedCreateConnectionV2(leAddr, advertisingHandle, subevent);
    if (result != BT_SUCCESS) {
        ListRemoveNode(g_aclList, connection);
    }
    return result;
}

int BTM_LeConnectFromPawr(const BtAddr *addr, uint8_t advertisingHandle, uint8_t subevent)
{
    // Both parameters 0xFF: the PAwR pair is not used and the call falls
    // back to the address-based connect (7.8.66 [v2]), i.e. exactly
    // BTM_LeConnect including its Filter Accept List behavior.
    if (advertisingHandle == 0xFF && subevent == 0xFF) {
        return BTM_LeConnect(addr);
    }

    // Advertising_Handle and Subevent shall both be 0xFF (not used) or both
    // be valid (7.8.66); a 0xFF on exactly one of the pair is not allowed.
    if (advertisingHandle == 0xFF || subevent == 0xFF ||
        advertisingHandle > PAWR_CONNECT_ADVERTISING_HANDLE_MAX || subevent > PAWR_CONNECT_SUBEVENT_MAX) {
        return BT_BAD_PARAM;
    }

    if (addr == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    if (!BTM_IsControllerSupportPawrAdvertiser()) {
        return BT_NOT_SUPPORT;
    }

    BtAddr leAddr = *addr;
    BtmConvertAddressForConnection(&leAddr);

    MutexLock(g_aclListLock);

    if (ListGetSize(g_aclList) >= BTM_MAX_ACL) {
        MutexUnlock(g_aclListLock);
        return BT_CONNECT_NUM_MAX;
    }
    int result = BtmStartLePawrConnectAttemptLocked(addr, &leAddr, advertisingHandle, subevent);

    MutexUnlock(g_aclListLock);

    return result;
}

static void BtmConvertAddressForConnectionComplete(BtAddr *addr)
{
    BtAddr pairedAddress;
    int result = BTM_ConvertToPairedAddress(addr, &pairedAddress);
    if (result == BT_SUCCESS) {
        *addr = pairedAddress;
    }
}

static void BtmRemoveAllConnectingLeConnection()
{
    BtmAclConnection *connection = NULL;
    ListNode *node = ListGetFirstNode(g_aclList);
    while (node != NULL) {
        connection = ListGetNodeData(node);
        node = ListGetNextNode(node);
        if (connection->transport == TRANSPORT_LE_STACK && connection->state == CONNECTING) {
            ListRemoveNode(g_aclList, connection);
        }
    }
}

static void BtmUpdateLeConnectionOnConnectComplete(
    const BtAddr *addr, uint8_t peerAddrType, const HciLeConnectionCompleteEventParam *eventParam,
    bool retryScheduled)
{
    MutexLock(g_aclListLock);

    if (eventParam->status == HCI_SUCCESS) {
        /* ccAddr is identity-normalized by the caller; the record keeps the raw
         * caller key, so the match must run on normalized keys (6 octets, type
         * dropped - see the lookup's contract). */
        BtmAclConnection *connection = BtmAclFindLeConnectionForLeCreateCompleteUnlocked(addr);
        if (connection != NULL) {
            connection->connectionHandle = eventParam->connectionHandle;
            connection->state = CONNECTED;

            if (memcpy_s(connection->lePeerAddr.addr, BT_ADDRESS_SIZE, eventParam->peerAddress.raw,
                BT_ADDRESS_SIZE) != EOK) {
                LOG_ERROR("[BTM] memcpy_s failed");
            }
            connection->lePeerAddr.type = peerAddrType;
        } else {
            connection = AllocAclConnection();
            if (connection == NULL) {
                MutexUnlock(g_aclListLock);
                return;
            }

            connection->addr = *addr;
            connection->connectionHandle = eventParam->connectionHandle;
            connection->transport = TRANSPORT_LE_STACK;
            connection->state = CONNECTED;
            connection->isInitiator = false;

            if (BTM_GetOwnAddressType() == OWN_ADDRESS_TYPE_RANDOM) {
                // Random Address
                BTM_GetLeRandomAddress(&connection->leLocalAddr);
            } else {
                // Public Address
                BTM_GetLocalAddr(&connection->leLocalAddr);
            }

            if (memcpy_s(connection->lePeerAddr.addr, BT_ADDRESS_SIZE, eventParam->peerAddress.raw,
                BT_ADDRESS_SIZE) != EOK) {
                LOG_ERROR("[BTM] memcpy_s failed");
            }
            connection->lePeerAddr.type = peerAddrType;

            ListAddLast(g_aclList, connection);
        }
    } else if (eventParam->status == HCI_UNKNOWN_CONNECTION_IDENTIFIER) {
        // Cancel. Do nothing.
    } else if (eventParam->status == HCI_CONNECTION_ALREADY_EXISTS) {
        // Already exists. Do nothing.
    } else if (eventParam->status == HCI_COMMAND_DISALLOWED && retryScheduled) {
        /* Soft-retry keeps CONNECTING + white-list; do not tear down. */
    } else {
        BtmRemoveAllConnectingLeConnection();
    }

    MutexUnlock(g_aclListLock);
}

NO_SANITIZE("cfi") static void BtmLeCancelConnectCallback(uint8_t status)
{
    /* The cancel completed: no create remains in flight. */
    BtmLeCreateSetInFlight(false);
    MutexLock(g_leConnectionCancelLock);

    ListNode *node1 = ListGetFirstNode(g_leConnectionCancelList);
    BtAddr *addr = NULL;

    ListNode *node2 = NULL;
    BtmAclCallbacksBlock *block = NULL;

    while (node1 != NULL) {
        addr = ListGetNodeData(node1);

        MutexLock(g_aclCallbackListLock);
        node2 = ListGetFirstNode(g_aclCallbackList);

        while (node2 != NULL) {
            block = (BtmAclCallbacksBlock *)ListGetNodeData(node2);
            if (block->callbacks->leConnectionComplete != NULL) {
                block->callbacks->leConnectionComplete(status, 0, addr, 0, block->context);
            }
            node2 = ListGetNextNode(node2);
        }
        MutexUnlock(g_aclCallbackListLock);

        node1 = ListGetNextNode(node1);
    }

    ListClear(g_leConnectionCancelList);

    MutexUnlock(g_leConnectionCancelLock);
}

static void BtmLeReadRemoteFeatures(uint16_t connectionHandle)
{
    if (BTM_IsControllerSupportLeExtendedFeatureSet()) {
        // Bluetooth 6.0 (7.8.129): one read fetches every page the remote has,
        // completing via subevent 0x2B instead of the legacy 0x04 event.
        HciLeReadAllRemoteFeaturesParam allParam = {
            .connectionHandle = connectionHandle,
            .pagesRequested = LE_MAX_FEATURE_PAGE_NUMBER,   // 0x0A: all 11 pages
        };
        int ret = HCI_LeReadAllRemoteFeatures(&allParam);
        if (ret == BT_SUCCESS) {
            return;
        }

        // 0x0088 was not sent, so no 0x2B event will arrive; fall through to
        // the legacy page-0 read below so features still resolve via 0x04.
        LOG_WARN("%{public}s: 0x0088 send failed, fall back to 0x0016: %{public}d", __FUNCTION__, ret);
    }

    // Bit 63 clear, or the 0x0088 send failed above: send the legacy read.
    HciLeReadRemoteFeaturesParam cmdParam = {
        .connectionHandle = connectionHandle,
    };
    HCI_LeReadRemoteFeatures(&cmdParam);
}

static void BtmLeSetDataLength(uint16_t connectionHandle)
{
    if (!BTM_IsControllerSupportLeDataPacketLengthExtension()) {
        return;
    }

    uint16_t maxTxOctets = 0;
    uint16_t maxTxTime = 0;
    // rx octets/time are required by the API but are not needed to configure TX data length.
    uint16_t maxRxOctets = 0;
    uint16_t maxRxTime = 0;
    if (BTM_GetLeMaxDataLength(&maxTxOctets, &maxTxTime, &maxRxOctets, &maxRxTime) != BT_SUCCESS) {
        return;
    }

    HciLeSetDataLengthParam cmdParam = {
        .connectionHandle = connectionHandle,
        .txOctets = maxTxOctets,
        .txTime = maxTxTime,
    };
    int ret = HCI_LeSetDataLength(&cmdParam);
    if (ret != BT_SUCCESS) {
        LOG_WARN("%{public}s: HCI_LeSetDataLength failed:%{public}d", __FUNCTION__, ret);
    }
}

NO_SANITIZE("cfi") static void BtmOnLeConnectCallback(
    const BtAddr *addrList, uint8_t addrCount, uint8_t status, uint16_t connectionHandle, uint16_t role)
{
    MutexLock(g_aclCallbackListLock);

    ListNode *node = NULL;
    BtmAclCallbacksBlock *block = NULL;

    for (uint8_t i = 0; i < addrCount; i++) {
        node = ListGetFirstNode(g_aclCallbackList);
        while (node != NULL) {
            block = (BtmAclCallbacksBlock *)ListGetNodeData(node);
            if (block->callbacks->leConnectionComplete != NULL) {
                block->callbacks->leConnectionComplete(status, connectionHandle, addrList + i, role, block->context);
            }
            node = ListGetNextNode(node);
        }
    }

    MutexUnlock(g_aclCallbackListLock);
}

static void BtmGetLeConnectingAddr(BtAddr **addrList, uint8_t *addrCount)
{
    MutexLock(g_aclListLock);

    uint8_t count = 0;
    BtmAclConnection *connection = NULL;

    ListNode *node = ListGetFirstNode(g_aclList);
    while (node != NULL) {
        connection = ListGetNodeData(node);
        if ((connection->transport == TRANSPORT_LE_STACK) && (connection->state == CONNECTING)) {
            count++;
        }
        connection = NULL;
        node = ListGetNextNode(node);
    }

    if (count > 0) {
        *addrList = MEM_CALLOC.alloc(sizeof(BtAddr) * count);
        *addrCount = count;
    }

    if (*addrList != NULL) {
        uint8_t index = 0;
        node = ListGetFirstNode(g_aclList);
        while (node != NULL) {
            connection = ListGetNodeData(node);
            if (connection->transport == TRANSPORT_LE_STACK && connection->state == CONNECTING) {
                (*addrList)[index] = connection->addr;
                index++;
            }
            connection = NULL;
            node = ListGetNextNode(node);
        }
    }

    MutexUnlock(g_aclListLock);
}

bool BTM_IsLeConnectionPending(void)
{
    bool pending = false;
    MutexLock(g_aclListLock);
    ListNode *node = ListGetFirstNode(g_aclList);
    while (node != NULL) {
        BtmAclConnection *connection = ListGetNodeData(node);
        if (connection != NULL && connection->transport == TRANSPORT_LE_STACK &&
            connection->state == CONNECTING) {
            pending = true;
            break;
        }
        node = ListGetNextNode(node);
    }
    MutexUnlock(g_aclListLock);
    return pending;
}

static bool IsZeroAddress(const uint8_t addr[BT_ADDRESS_SIZE])
{
    bool isZeroAddress = true;
    for (uint8_t i = 0; i < BT_ADDRESS_SIZE; i++) {
        if (addr[i] != 0) {
            isZeroAddress = false;
            break;
        }
    }
    return isZeroAddress;
}

static void BtmUpdateUpdateWhiteListOnLeConnectionComplete(
    const BtAddr *addrList, const uint8_t addrCount, const HciLeConnectionCompleteEventParam *eventParam,
    bool retryScheduled)
{
    BtAddr addr = {
        .addr = {0},
        .type = (eventParam->peerAddressType == HCI_PEER_ADDR_TYPE_PUBLIC) ? BT_PUBLIC_DEVICE_ADDRESS
                                                                           : BT_RANDOM_DEVICE_ADDRESS,
    };
    if (memcpy_s(addr.addr, BT_ADDRESS_SIZE, eventParam->peerAddress.raw, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("[BTM] memcpy_s failed");
    }

    /* 7885 W2: bond lookups before g_autoConnectLock - Add/Set/RemoveLePaired
     * Device hold g_lePairedDevicesLock across BtmStop/StartAutoConnection, so
     * a bond lookup under g_autoConnectLock would ABBA-deadlock. */
    bool peerBonded = BtmIsLeBondedDevice(&addr);
    uint8_t *bondedFlags = NULL;
    if (addrList != NULL && addrCount > 0) {
        bondedFlags = MEM_CALLOC.alloc(addrCount);
        if (bondedFlags != NULL) {
            for (uint8_t i = 0; i < addrCount; i++) {
                bondedFlags[i] = BtmIsLeBondedDevice(&addrList[i]) ? 1 : 0;
            }
        }
    }
    /* Pending-direct-create gate, hoisted before g_autoConnectLock for the
     * same ABBA reason as the bond lookups above. */
    bool directPending = BTM_IsLeConnectionPending();

    MutexLock(g_autoConnectLock);
    /* Any LE connection complete (success, cancel, failure) terminates the
     * outstanding create, including one cancelled by a scan suspension. */
    g_autoConnectPending = false;
    BtmLeCreateSetInFlight(false);
    bool falPending = g_falCreatePending;
    g_falCreatePending = false;
    if (g_falCreateWatchdogTimer != NULL) {
        AlarmCancel(g_falCreateWatchdogTimer);
    }
    bool identityUpgraded = g_leCreateIdentityUpgraded;
    bool plainRetryPending = g_lePlainRetryPending;
    bool plainRetryActive = g_lePlainRetryActive;
    uint32_t createGeneration = atomic_load_explicit(&g_leCreateGeneration, memory_order_seq_cst);
    BtAddr plainFormAddr = g_leIdentityCreateAddr;
    g_leCreateIdentityUpgraded = false;
    g_lePlainRetryPending = false;
    if (plainRetryActive) {
        g_lePlainRetryActive = false;
    }
    AlarmCancel(g_leIdentityFallbackTimer);
    if (eventParam->status == HCI_SUCCESS) {
        /* A completed connection proves the radio path works: reset backoff. */
        g_autoConnRestartCount = 0;
    }

    bool restartAutoConnection = false;
    if (eventParam->status == HCI_SUCCESS) {
        if (!peerBonded) {
            uint8_t whiteListAddrType = (eventParam->peerAddressType == HCI_PEER_ADDR_TYPE_PUBLIC)
                                            ? WHITE_LIST_ADDRESS_TYPE_PUBLIC
                                            : WHITE_LIST_ADDRESS_TYPE_RANDOM;
            restartAutoConnection = BtmIsDeviceInWhiteList(whiteListAddrType, &addr);
        }
        /* 7885 W2: a bonded peer keeps its FAL entry for auto reconnect and
         * must not be re-created here - restart stays false. */
    } else if (eventParam->status == HCI_UNKNOWN_CONNECTION_IDENTIFIER) {
        restartAutoConnection = true;
    } else if (eventParam->status == HCI_CONNECTION_ALREADY_EXISTS) {
        restartAutoConnection = !peerBonded;
    }

    BtmUpdateWhiteList();

    if ((eventParam->status == HCI_SUCCESS) || (eventParam->status == HCI_CONNECTION_ALREADY_EXISTS)) {
        if (!peerBonded) {
            uint8_t addrType = (addr.type == BT_PUBLIC_DEVICE_ADDRESS) ? WHITE_LIST_ADDRESS_TYPE_PUBLIC
                                                                       : WHITE_LIST_ADDRESS_TYPE_RANDOM;
            BtmRemoveDeviceFromWhiteList(addrType, &addr);
        }
    } else if (eventParam->status == HCI_UNKNOWN_CONNECTION_IDENTIFIER) {
        // Cancel. Do nothing.
    } else if (eventParam->status == HCI_COMMAND_DISALLOWED && retryScheduled) {
        /* Keep white-list entry for soft LE create retry. A FAL create refusal
         * returns the initiator to the bounded auto-connect scheduler. */
        restartAutoConnection = falPending;
    } else {
        for (uint8_t i = 0; i < addrCount; i++) {
            if (bondedFlags != NULL && bondedFlags[i] != 0) {
                continue;   /* 7885 W2: bonded devices keep their FAL entry */
            }
            uint8_t addrType = ((addrList + i)->type == BT_PUBLIC_DEVICE_ADDRESS) ? WHITE_LIST_ADDRESS_TYPE_PUBLIC
                                                                                  : WHITE_LIST_ADDRESS_TYPE_RANDOM;
            BtmRemoveDeviceFromWhiteList(addrType, addrList + i);
        }
    }

    if (BtmGetDeviceCountInWhiteList() > 0 && restartAutoConnection && !directPending) {
        /* Schedule with backoff instead of restarting inline; a pending
         * direct create keeps the restart quiet until the timer re-checks. */
        BtmScheduleAutoConnRestartLocked();
    }
    MutexUnlock(g_autoConnectLock);

    /* BtmMarkLeBondPlainConnectOnly takes g_lePairedDevicesLock. Calling it
     * under g_autoConnectLock would invert the hierarchy documented above. */
    if (plainRetryActive && eventParam->status == HCI_SUCCESS &&
        createGeneration == atomic_load_explicit(&g_leCreateGeneration, memory_order_seq_cst)) {
        BtmMarkLeBondPlainConnectOnly(&plainFormAddr);
    }

    if (bondedFlags != NULL) {
        MEM_CALLOC.free(bondedFlags);
    }

    /* Identity-form fallback: a pending flag (watchdog cancel completion) and
     * a failed identity-form create are handled per the peer stack shape -
     * the requester is failed and the bonded device falls back to the
     * whitelist auto-connect. Only an actual failure event from an
     * identity-form create gets the one plain-form retry (controller wedge
     * workaround, armed only on the upgrade path). A failed plain retry is
     * spent and also falls back to the whitelist. */
    if (plainRetryActive) {
        if (eventParam->status != HCI_SUCCESS) {
            (void)BtmStartAutoConnection();
        }
    } else if (eventParam->status != HCI_SUCCESS) {
        if (plainRetryPending) {
            (void)BtmStartAutoConnection();
        } else if (identityUpgraded && eventParam->status != HCI_UNKNOWN_CONNECTION_IDENTIFIER &&
                   eventParam->status != HCI_COMMAND_DISALLOWED) {
            BtmRetryLeCreatePlain();
        }
    }
}

/* Malformed-CC rejection path (F3). With this handler installed the hci layer treats
 * the Command_Complete as handled and no longer funnels the refusal to the
 * connection-complete watcher, so this path must carry the full watcher semantics:
 * the latch gate runs on the current peer-addr-type marker before it is consumed.
 * Both paths may fire for one rejection: the retry slot flag itself is not
 * double-armed (g_retryPending-guarded), but the later event taking the 0x0C
 * teardown branch would tear down the CONNECTING record and whitelist entry the
 * retry lives on and raise a spurious failure callback - firmware double-fire
 * is a real hazard, not a harmless duplicate. */
void BtmNotifyLeCreateCmdStatus(uint8_t status)
{
    /* A malformed Command_Complete means the create was refused: the
     * controller has no initiator pending. */
    BtmLeCreateSetInFlight(false);
    if (BtmLeCreateIsIdentityUpgraded()) {
        /* Malformed-CC refusal of the identity-form create: no completion
         * event will follow, so retry once in the plain form. The legacy-lock
         * gate below is plain-form only and stays untouched. */
        AlarmCancel(g_leIdentityFallbackTimer);
        LOG_ERROR("%{public}s: malformed-CC refusal of identity-form create, plain retry", __FUNCTION__);
        BtmRetryLeCreatePlain();
        return;
    }

    BtAddr *addrList = NULL;
    uint8_t addrCount = 0;
    BtmGetLeConnectingAddr(&addrList, &addrCount);

    /* Decide the soft-retry first: the 0x0C branch below keeps the CONNECTING
     * records and white-list only when a retry is actually scheduled. */
    bool scheduleRetry = false;
#if BTM_CONNECT_RETRY
    /* Slot write and timer arm share one critical section: an interleaved
     * BTM_LeConnect defer must not kill this retry timer. */
    if (status == HCI_COMMAND_DISALLOWED && addrList != NULL && addrCount > 0) {
        MutexLock(g_autoConnectLock);
        scheduleRetry = BtmRetryStart(&addrList[0], BTM_CONNECT_RETRY_MAX);
        if (scheduleRetry) {
            AlarmSet(g_retryTimer, BTM_CONNECT_RETRY_DELAY_MS, BtmOnConnectRetryTimeout, NULL);
        }
        MutexUnlock(g_autoConnectLock);
    }
#endif
    if (BtmLeCreateGetPeerAddrType() <= PEER_ADDR_TYPE_RANDOM) {
        if (status == HCI_COMMAND_DISALLOWED) {
            /* Direct-create refusal of the plain form: lock the legacy create
             * onto the extended form when the controller can do 0x2043. */
            BtmLeCreateMaybeLockExt();
        }
    }
    BtmLeCreateSetPeerAddrType(LE_CREATE_PEER_ADDR_TYPE_NONE);

    if (scheduleRetry) {
        LOG_WARN("%{public}s: COMMAND_DISALLOWED via malformed CC, soft-retry %{public}u/%{public}u",
            __FUNCTION__, BtmRetryGetCount(), BTM_CONNECT_RETRY_MAX);
        /* Timer armed where the slot was written; the prep only cancels the
         * initiator and inhibits the scan here. */
        BtmSoftPrepLeCreate();
        if (addrList != NULL) {
            MEM_CALLOC.free(addrList);
        }
        return;
    }

    /* Refusal with no retry scheduled (exhausted 0x0C, retry build disabled,
     * or any non-0x0C status): carry the full watcher semantics of
     * BtmOnLeConnectionComplete - tear down CONNECTING records, clean up the
     * white-list and notify observers. A synthesized completion parameter
     * (zero peer address, the refused status) drives the shared helpers. */
    HciLeConnectionCompleteEventParam synthetic = {0};
    synthetic.status = status;
    BtAddr zeroAddr = {
        .addr = {0},
        .type = BT_PUBLIC_DEVICE_ADDRESS,
    };
    BtmUpdateLeConnectionOnConnectComplete(&zeroAddr, HCI_PEER_ADDR_TYPE_PUBLIC, &synthetic, false);
    BtmUpdateUpdateWhiteListOnLeConnectionComplete(addrList, addrCount, &synthetic, false);
    if (addrCount > 0) {
        BtmOnLeConnectCallback(addrList, addrCount, status, 0, 0);
    }
    if (addrList != NULL) {
        MEM_CALLOC.free(addrList);
    }
}

static void BtmOnLeConnectionComplete(const HciLeConnectionCompleteEventParam *eventParam)
{
    char anonAddr[BT_LOG_ADDR_STR_LEN];
    BtLogAnonAddrFormat(anonAddr, eventParam->peerAddress.raw);
    LOG_INFO("%{public}s: status=0x%02x handle=0x%04x peer=%{public}s",
        __FUNCTION__, eventParam->status, eventParam->connectionHandle,
        anonAddr);
    uint8_t peerAddrType = (eventParam->peerAddressType == HCI_PEER_ADDR_TYPE_PUBLIC) ? BT_PUBLIC_DEVICE_ADDRESS
                                                                                      : BT_RANDOM_DEVICE_ADDRESS;

    BtAddr addr = {
        .addr = {0},
        .type = peerAddrType,
    };
    if (memcpy_s(addr.addr, BT_ADDRESS_SIZE, eventParam->peerAddress.raw, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("[BTM] memcpy_s failed");
    }

    if (!IsZeroAddress(addr.addr)) {
        BtmConvertAddressForConnectionComplete(&addr);
    }

    BtAddr *addrList = NULL;
    uint8_t addrCount = 0;
    BtmGetLeConnectingAddr(&addrList, &addrCount);

    /* Decide the soft-retry first: the 0x0C branch below keeps the CONNECTING
     * records and white-list only when a retry is actually scheduled. */
    bool scheduleRetry = false;
#if BTM_CONNECT_RETRY
    /* Slot write and timer arm share one critical section: an interleaved
     * BTM_LeConnect defer must not kill this retry timer. */
    if (eventParam->status == HCI_COMMAND_DISALLOWED && addrList != NULL && addrCount > 0) {
        MutexLock(g_autoConnectLock);
        scheduleRetry = BtmRetryStart(&addrList[0], BTM_CONNECT_RETRY_MAX);
        if (scheduleRetry) {
            AlarmSet(g_retryTimer, BTM_CONNECT_RETRY_DELAY_MS, BtmOnConnectRetryTimeout, NULL);
        }
        MutexUnlock(g_autoConnectLock);
    }
#endif
    BtmUpdateLeConnectionOnConnectComplete(&addr, peerAddrType, eventParam, scheduleRetry);

    if (eventParam->status == HCI_SUCCESS) {
        BtmLeReadRemoteFeatures(eventParam->connectionHandle);
        BtmLeSetDataLength(eventParam->connectionHandle);
#if BTM_CONNECT_RETRY
        BtmRetryResetCount();
        BtmRetrySetPending(false);
#endif
    }

    if (eventParam->status == HCI_COMMAND_DISALLOWED) {
        /* Unit D: this completion carries a legacy 0x200D refusal - lock the
         * direct create onto the extended form when the controller can do
         * 0x2043 (idempotent when already locked). Production trigger: must
         * stay outside the compile-gated retry block below. Only a 0x00/0x01 direct
         * create refusal counts; identity-type and whitelist-form refusals
         * leave the latch untouched (1c gate). */
        if (BtmLeCreateGetPeerAddrType() <= PEER_ADDR_TYPE_RANDOM) {
            BtmLeCreateMaybeLockExt();
        }
        BtmLeCreateSetPeerAddrType(LE_CREATE_PEER_ADDR_TYPE_NONE);
    }

#if BTM_CONNECT_RETRY
    if (scheduleRetry) {
        BtAddr retrySnapshot = BtmRetryGetAddr();
        char anonAddr[BT_LOG_ADDR_STR_LEN];
        BtLogAnonAddrFormat(anonAddr, retrySnapshot.addr);
        LOG_WARN("%{public}s: COMMAND_DISALLOWED on LE_Create_Connection, soft-retry %{public}u/%{public}u "
                 "addr=%{public}s",
            __FUNCTION__, BtmRetryGetCount(), BTM_CONNECT_RETRY_MAX,
            anonAddr);
        /* Suspend only; the retry's create leaves from BtmOnConnectRetryTimeout. */
        BtmSoftPrepLeCreate();
    }
#endif

    BtmUpdateUpdateWhiteListOnLeConnectionComplete(addrList, addrCount, eventParam, scheduleRetry);

    switch (eventParam->status) {
        case HCI_SUCCESS:
            BtmOnLeConnectCallback(&addr, 1, eventParam->status, eventParam->connectionHandle, eventParam->role);
            break;
        case HCI_UNKNOWN_CONNECTION_IDENTIFIER:
            BtmLeCancelConnectCallback(eventParam->status);
            break;
        case HCI_CONNECTION_ALREADY_EXISTS:
            break;
        case HCI_COMMAND_DISALLOWED:
#if BTM_CONNECT_RETRY
            if (scheduleRetry) {
                break; /* defer failure until soft-retries exhausted */
            }
#endif
            BtmOnLeConnectCallback(
                addrList, addrCount, eventParam->status, eventParam->connectionHandle, eventParam->role);
            break;
        default:
            BtmOnLeConnectCallback(
                addrList, addrCount, eventParam->status, eventParam->connectionHandle, eventParam->role);
            break;
    }

    if (addrList != NULL) {
        MEM_CALLOC.free(addrList);
    }

    /* Scan-arbiter re-evaluation went away with the dm layer; the core scanner
     * re-evaluates its own state on connection events. */
}

static void BtmUpdateLeConnectionOnEnhancedConnectComplete(
    BtmAclConnection *connection, uint8_t peerAddrType, const HciLeEnhancedConnectionCompleteEventParam *eventParam)
{
    connection->connectionHandle = eventParam->connectionHandle;
    connection->state = CONNECTED;

    if (!IsZeroAddress(eventParam->localResolvablePrivateAddress.raw)) {
        if (memcpy_s(connection->leLocalAddr.addr,
            BT_ADDRESS_SIZE,
            eventParam->localResolvablePrivateAddress.raw,
            BT_ADDRESS_SIZE) != EOK) {
            LOG_ERROR("[BTM] memcpy_s failed");
        }
        connection->leLocalAddr.type = BT_RANDOM_DEVICE_ADDRESS;
    }
    if (!IsZeroAddress(eventParam->peerResolvablePrivateAddress.raw)) {
        if (memcpy_s(connection->lePeerAddr.addr,
            BT_ADDRESS_SIZE,
            eventParam->peerResolvablePrivateAddress.raw,
            BT_ADDRESS_SIZE) != EOK) {
            LOG_ERROR("[BTM] memcpy_s failed");
        }
        connection->lePeerAddr.type = BT_RANDOM_DEVICE_ADDRESS;
    }
}

static void BtmAllocLeConnectionOnEnhancedConnectComplete(
    const BtAddr *addr, uint8_t peerAddrType, const HciLeEnhancedConnectionCompleteEventParam *eventParam)
{
    BtmAclConnection *connection = AllocAclConnection();
    if (connection == NULL) {
        return;
    }

    connection->addr = *addr;
    connection->connectionHandle = eventParam->connectionHandle;
    connection->transport = TRANSPORT_LE_STACK;
    connection->state = CONNECTED;
    connection->isInitiator = false;

    if (!IsZeroAddress(eventParam->localResolvablePrivateAddress.raw)) {
        if (memcpy_s(connection->leLocalAddr.addr,
            BT_ADDRESS_SIZE,
            eventParam->localResolvablePrivateAddress.raw,
            BT_ADDRESS_SIZE) != EOK) {
            LOG_ERROR("[BTM] memcpy_s failed");
        }
        connection->leLocalAddr.type = BT_RANDOM_DEVICE_ADDRESS;
    } else {
        if (BTM_GetOwnAddressType() == OWN_ADDRESS_TYPE_RANDOM) {
            // Random Address
            BTM_GetLeRandomAddress(&connection->leLocalAddr);
        } else {
            // Public Address
            BTM_GetLocalAddr(&connection->leLocalAddr);
        }
    }

    if (!IsZeroAddress(eventParam->peerResolvablePrivateAddress.raw)) {
        if (memcpy_s(connection->lePeerAddr.addr,
            BT_ADDRESS_SIZE,
            eventParam->peerResolvablePrivateAddress.raw,
            BT_ADDRESS_SIZE) != EOK) {
            LOG_ERROR("[BTM] memcpy_s failed");
        }
        connection->lePeerAddr.type = BT_RANDOM_DEVICE_ADDRESS;
    } else {
        if (memcpy_s(connection->lePeerAddr.addr, BT_ADDRESS_SIZE, eventParam->peerAddress.raw,
            BT_ADDRESS_SIZE) != EOK) {
            LOG_ERROR("[BTM] memcpy_s failed");
        }
        connection->lePeerAddr.type = peerAddrType;
    }

    ListAddLast(g_aclList, connection);
}

static void BtmUpdateConnectionInfoOnLeEnhancedConnectionComplete(
    const BtAddr *addr, uint8_t peerAddrType, const HciLeEnhancedConnectionCompleteEventParam *eventParam,
    bool retryScheduled)
{
    MutexLock(g_aclListLock);

    if (eventParam->status == HCI_SUCCESS) {
        /* ccAddr is identity-normalized by the caller; the record keeps the raw
         * caller key, so the match must run on normalized keys (6 octets, type
         * dropped - see the lookup's contract). */
        BtmAclConnection *connection = BtmAclFindLeConnectionForLeCreateCompleteUnlocked(addr);
        if (connection != NULL) {
            BtmUpdateLeConnectionOnEnhancedConnectComplete(connection, peerAddrType, eventParam);
        } else {
            BtmAllocLeConnectionOnEnhancedConnectComplete(addr, peerAddrType, eventParam);
        }
    } else if (eventParam->status == HCI_UNKNOWN_CONNECTION_IDENTIFIER) {
        // Cancel. Do nothing.
    } else if (eventParam->status == HCI_CONNECTION_ALREADY_EXISTS) {
        // Already exists. Do nothing.
    } else if (eventParam->status == HCI_COMMAND_DISALLOWED && retryScheduled) {
        /* Soft-retry keeps CONNECTING + white-list; do not tear down. */
    } else {
        BtmRemoveAllConnectingLeConnection();
    }

    MutexUnlock(g_aclListLock);
}

static void BtmUpdateWhiteListOnLeEnhancedConnectionComplete(
    const BtAddr *addrList, const uint8_t addrCount, const HciLeEnhancedConnectionCompleteEventParam *eventParam,
    bool retryScheduled)
{
    BtAddr addr = {
        .addr = {0},
        .type = (eventParam->peerAddressType == HCI_PEER_ADDR_TYPE_PUBLIC) ? BT_PUBLIC_DEVICE_ADDRESS
                                                                           : BT_RANDOM_DEVICE_ADDRESS,
    };
    if (memcpy_s(addr.addr, BT_ADDRESS_SIZE, eventParam->peerAddress.raw, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("[BTM] memcpy_s failed");
    }

    /* 7885 W2: bond lookups before g_autoConnectLock - Add/Set/RemoveLePaired
     * Device hold g_lePairedDevicesLock across BtmStop/StartAutoConnection, so
     * a bond lookup under g_autoConnectLock would ABBA-deadlock. */
    bool peerBonded = BtmIsLeBondedDevice(&addr);
    uint8_t *bondedFlags = NULL;
    if (addrList != NULL && addrCount > 0) {
        bondedFlags = MEM_CALLOC.alloc(addrCount);
        if (bondedFlags != NULL) {
            for (uint8_t i = 0; i < addrCount; i++) {
                bondedFlags[i] = BtmIsLeBondedDevice(&addrList[i]) ? 1 : 0;
            }
        }
    }
    /* Pending-direct-create gate, hoisted before g_autoConnectLock for the
     * same ABBA reason as the bond lookups above. */
    bool directPending = BTM_IsLeConnectionPending();

    MutexLock(g_autoConnectLock);
    /* See BtmUpdateUpdateWhiteListOnLeConnectionComplete. */
    g_autoConnectPending = false;
    BtmLeCreateSetInFlight(false);
    bool falPending = g_falCreatePending;
    g_falCreatePending = false;
    if (g_falCreateWatchdogTimer != NULL) {
        AlarmCancel(g_falCreateWatchdogTimer);
    }
    bool identityUpgraded = g_leCreateIdentityUpgraded;
    bool plainRetryPending = g_lePlainRetryPending;
    bool plainRetryActive = g_lePlainRetryActive;
    uint32_t createGeneration = atomic_load_explicit(&g_leCreateGeneration, memory_order_seq_cst);
    BtAddr plainFormAddr = g_leIdentityCreateAddr;
    g_leCreateIdentityUpgraded = false;
    g_lePlainRetryPending = false;
    if (plainRetryActive) {
        g_lePlainRetryActive = false;
    }
    AlarmCancel(g_leIdentityFallbackTimer);
    if (eventParam->status == HCI_SUCCESS) {
        /* A completed connection proves the radio path works: reset backoff. */
        g_autoConnRestartCount = 0;
    }

    bool restartAutoConnection = false;
    if (eventParam->status == HCI_SUCCESS) {
        if (!peerBonded) {
            uint8_t whiteListAddrType = (eventParam->peerAddressType == HCI_PEER_ADDR_TYPE_PUBLIC)
                                            ? WHITE_LIST_ADDRESS_TYPE_PUBLIC
                                            : WHITE_LIST_ADDRESS_TYPE_RANDOM;
            restartAutoConnection = BtmIsDeviceInWhiteList(whiteListAddrType, &addr);
        }
        /* 7885 W2: a bonded peer keeps its FAL entry for auto reconnect and
         * must not be re-created here - restart stays false. */
    } else if (eventParam->status == HCI_UNKNOWN_CONNECTION_IDENTIFIER) {
        restartAutoConnection = true;
    } else if (eventParam->status == HCI_CONNECTION_ALREADY_EXISTS) {
        restartAutoConnection = !peerBonded;
    }

    BtmUpdateWhiteList();

    if ((eventParam->status == HCI_SUCCESS) || (eventParam->status == HCI_CONNECTION_ALREADY_EXISTS)) {
        if (!peerBonded) {
            uint8_t addrType = (addr.type == BT_PUBLIC_DEVICE_ADDRESS) ? WHITE_LIST_ADDRESS_TYPE_PUBLIC
                                                                       : WHITE_LIST_ADDRESS_TYPE_RANDOM;
            BtmRemoveDeviceFromWhiteList(addrType, &addr);
        }
    } else if (eventParam->status == HCI_UNKNOWN_CONNECTION_IDENTIFIER) {
        // Cancel. Do nothing.
    } else if (eventParam->status == HCI_COMMAND_DISALLOWED && retryScheduled) {
        /* Keep white-list entry for soft LE create retry. A FAL create refusal
         * returns the initiator to the bounded auto-connect scheduler. */
        restartAutoConnection = falPending;
    } else {
        for (uint8_t i = 0; i < addrCount; i++) {
            if (bondedFlags != NULL && bondedFlags[i] != 0) {
                continue;   /* 7885 W2: bonded devices keep their FAL entry */
            }
            uint8_t addrType = ((addrList + i)->type == BT_PUBLIC_DEVICE_ADDRESS) ? WHITE_LIST_ADDRESS_TYPE_PUBLIC
                                                                                  : WHITE_LIST_ADDRESS_TYPE_RANDOM;
            BtmRemoveDeviceFromWhiteList(addrType, addrList + i);
        }
    }

    if (BtmGetDeviceCountInWhiteList() > 0 && restartAutoConnection && !directPending) {
        /* Schedule with backoff instead of restarting inline; a pending
         * direct create keeps the restart quiet until the timer re-checks. */
        BtmScheduleAutoConnRestartLocked();
    }
    MutexUnlock(g_autoConnectLock);

    /* BtmMarkLeBondPlainConnectOnly takes g_lePairedDevicesLock. Calling it
     * under g_autoConnectLock would invert the hierarchy documented above. */
    if (plainRetryActive && eventParam->status == HCI_SUCCESS &&
        createGeneration == atomic_load_explicit(&g_leCreateGeneration, memory_order_seq_cst)) {
        BtmMarkLeBondPlainConnectOnly(&plainFormAddr);
    }

    if (bondedFlags != NULL) {
        MEM_CALLOC.free(bondedFlags);
    }

    /* Identity-form fallback: a pending flag (watchdog cancel completion) and
     * a failed identity-form create are handled per the peer stack shape -
     * the requester is failed and the bonded device falls back to the
     * whitelist auto-connect. Only an actual failure event from an
     * identity-form create gets the one plain-form retry (controller wedge
     * workaround, armed only on the upgrade path). A failed plain retry is
     * spent and also falls back to the whitelist. */
    if (plainRetryActive) {
        if (eventParam->status != HCI_SUCCESS) {
            (void)BtmStartAutoConnection();
        }
    } else if (eventParam->status != HCI_SUCCESS) {
        if (plainRetryPending) {
            (void)BtmStartAutoConnection();
        } else if (identityUpgraded && eventParam->status != HCI_UNKNOWN_CONNECTION_IDENTIFIER &&
                   eventParam->status != HCI_COMMAND_DISALLOWED) {
            BtmRetryLeCreatePlain();
        }
    }
}

static void BtmOnLeEnhancedConnectionComplete(const HciLeEnhancedConnectionCompleteEventParam *eventParam)
{
    char anonAddr[BT_LOG_ADDR_STR_LEN];
    BtLogAnonAddrFormat(anonAddr, eventParam->peerAddress.raw);
    LOG_INFO("%{public}s: status=0x%02x handle=0x%04x peer=%{public}s",
        __FUNCTION__, eventParam->status, eventParam->connectionHandle,
        anonAddr);
    uint8_t peerAddrType = (eventParam->peerAddressType == HCI_PEER_ADDR_TYPE_PUBLIC) ? BT_PUBLIC_DEVICE_ADDRESS
                                                                                      : BT_RANDOM_DEVICE_ADDRESS;

    BtAddr addr = {
        .addr = {0},
        .type = peerAddrType,
    };
    if (memcpy_s(addr.addr, BT_ADDRESS_SIZE, eventParam->peerAddress.raw, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("[BTM] memcpy_s failed");
    }

    if (!IsZeroAddress(addr.addr)) {
        BtmConvertAddressForConnectionComplete(&addr);
    }

    BtAddr *addrList = NULL;
    uint8_t addrCount = 0;
    BtmGetLeConnectingAddr(&addrList, &addrCount);

    /* Decide the soft-retry first: the 0x0C branch below keeps the CONNECTING
     * records and white-list only when a retry is actually scheduled. */
    bool scheduleRetry = false;
#if BTM_CONNECT_RETRY
    /* Slot write and timer arm share one critical section: an interleaved
     * BTM_LeConnect defer must not kill this retry timer. */
    if (eventParam->status == HCI_COMMAND_DISALLOWED && addrList != NULL && addrCount > 0) {
        MutexLock(g_autoConnectLock);
        scheduleRetry = BtmRetryStart(&addrList[0], BTM_CONNECT_RETRY_MAX);
        if (scheduleRetry) {
            AlarmSet(g_retryTimer, BTM_CONNECT_RETRY_DELAY_MS, BtmOnConnectRetryTimeout, NULL);
        }
        MutexUnlock(g_autoConnectLock);
    }
#endif
    BtmUpdateConnectionInfoOnLeEnhancedConnectionComplete(&addr, peerAddrType, eventParam, scheduleRetry);

    if (eventParam->status == HCI_SUCCESS) {
        BtmLeReadRemoteFeatures(eventParam->connectionHandle);
        BtmLeSetDataLength(eventParam->connectionHandle);
#if BTM_CONNECT_RETRY
        BtmRetryResetCount();
        BtmRetrySetPending(false);
#endif
    }

    if (eventParam->status == HCI_COMMAND_DISALLOWED) {
        /* Unit D: idempotent lock trigger (extended-form refusal leaves the
         * latch unchanged; legacy-form refusals arrive via the legacy handler).
         * Production trigger: must stay outside the compile-gated retry block below.
         * Only a 0x00/0x01 direct create refusal counts (1c gate). */
        if (BtmLeCreateGetPeerAddrType() <= PEER_ADDR_TYPE_RANDOM) {
            BtmLeCreateMaybeLockExt();
        }
        BtmLeCreateSetPeerAddrType(LE_CREATE_PEER_ADDR_TYPE_NONE);
    }

#if BTM_CONNECT_RETRY
    if (scheduleRetry) {
        BtAddr retrySnapshot = BtmRetryGetAddr();
        char anonAddr[BT_LOG_ADDR_STR_LEN];
        BtLogAnonAddrFormat(anonAddr, retrySnapshot.addr);
        LOG_WARN("%{public}s: COMMAND_DISALLOWED on LE_Extended_Create_Connection, soft-retry %{public}u/%{public}u "
                 "addr=%{public}s",
            __FUNCTION__, BtmRetryGetCount(), BTM_CONNECT_RETRY_MAX,
            anonAddr);
        /* Suspend only; the retry's create leaves from BtmOnConnectRetryTimeout. */
        BtmSoftPrepLeCreate();
    }
#endif

    BtmUpdateWhiteListOnLeEnhancedConnectionComplete(addrList, addrCount, eventParam, scheduleRetry);

    switch (eventParam->status) {
        case HCI_SUCCESS:
            BtmOnLeConnectCallback(&addr, 1, eventParam->status, eventParam->connectionHandle, eventParam->role);
            break;
        case HCI_UNKNOWN_CONNECTION_IDENTIFIER:
            BtmLeCancelConnectCallback(eventParam->status);
            break;
        case HCI_CONNECTION_ALREADY_EXISTS:
            break;
        case HCI_COMMAND_DISALLOWED:
#if BTM_CONNECT_RETRY
            if (scheduleRetry) {
                break; /* defer failure until soft-retries exhausted */
            }
#endif
            BtmOnLeConnectCallback(
                addrList, addrCount, eventParam->status, eventParam->connectionHandle, eventParam->role);
            break;
        default:
            BtmOnLeConnectCallback(
                addrList, addrCount, eventParam->status, eventParam->connectionHandle, eventParam->role);
            break;
    }

    if (addrList != NULL) {
        MEM_CALLOC.free(addrList);
    }

    /* Scan-arbiter re-evaluation went away with the dm layer; the core scanner
     * re-evaluates its own state on connection events. */
}

// BLUETOOTH SPECIFICATION Version 5.4 | Vol 4, Part E 7.7.65,10: the [v2]
// Enhanced Connection Complete event (0x29) carries the [v1] parameters (0x0A)
// followed by Advertising_Handle and Sync_Handle, which associate the
// connection with the PAwR train it was established from. For connections not
// established from periodic advertising with responses the Controller sets
// them to No Advertising_Handle (0xFF) / No Sync_Handle (0xFFFF) and the Host
// shall ignore them, so the leading [v1] prefix feeds the shared handler
// unchanged; the PAwR association is consumed by the connect-from-PAwR work.
static void BtmOnLeEnhancedConnectionCompleteV2(const HciLeEnhancedConnectionCompleteV2EventParam *eventParam)
{
    if (eventParam == NULL) {
        return;
    }
    BtmOnLeEnhancedConnectionComplete((const HciLeEnhancedConnectionCompleteEventParam *)eventParam);

    // The [v1] handler above created/updated the connection record (it runs
    // after BtmUpdateConnectionInfoOnLeEnhancedConnectionComplete); hang the
    // PAwR association of the 0x29 tail on it. On success the Controller
    // sets Advertising_Handle according to the train for a Central and
    // Sync_Handle according to the train for a Peripheral; all other
    // connections carry the No values (0xFF / 0xFFFF) which are recorded
    // verbatim. On failure the tail is not valid and nothing is recorded.
    if (eventParam->status != HCI_SUCCESS) {
        return;
    }

    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByHandle(eventParam->connectionHandle);
    if (connection != NULL) {
        connection->pawrAdvertisingHandle = eventParam->advertisingHandle;
        connection->pawrSyncHandle = eventParam->syncHandle;
    }
    MutexUnlock(g_aclListLock);
}

int BTM_GetLeConnectionPawrAssociation(
    uint16_t connectionHandle, uint8_t *advertisingHandle, uint16_t *syncHandle)
{
    if (advertisingHandle == NULL || syncHandle == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByHandle(connectionHandle);
    if (connection == NULL) {
        MutexUnlock(g_aclListLock);
        return BT_BAD_STATUS;
    }

    *advertisingHandle = connection->pawrAdvertisingHandle;
    *syncHandle = connection->pawrSyncHandle;
    MutexUnlock(g_aclListLock);

    return BT_SUCCESS;
}

uint8_t BTM_GetAclTranspot(uint16_t connectionHandle)
{
    if (!IS_INITIALIZED()) {
        return -1;
    }

    uint8_t transport = -1;
    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByHandle(connectionHandle);
    if (connection != NULL) {
        transport = connection->transport;
    }
    MutexUnlock(g_aclListLock);
    return transport;
}

int BTM_AclDisconnect(uint16_t connectionHandle, uint8_t reason)
{
    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    int result = BT_SUCCESS;
    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByHandle(connectionHandle);
    if (connection != NULL) {
        if (connection->state != DISCONNECTING) {
            connection->state = DISCONNECTING;

            HciDisconnectParam param = {
                .connectionHandle = connectionHandle,
                .reason = reason,
            };
            result = HCI_Disconnect(&param);
        }
    } else {
        result = BT_BAD_STATUS;
    }
    MutexUnlock(g_aclListLock);
    return result;
}

NO_SANITIZE("cfi") static void BtmOnDisconnectComplete(const HciDisconnectCompleteEventParam *eventParam)
{
    uint8_t transport = 0;

    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByHandle(eventParam->connectionHandle);
    if (connection != NULL) {
        transport = connection->transport;

        if (eventParam->status == HCI_SUCCESS) {
            connection->state = DISCONNECTED;
            ListRemoveNode(g_aclList, connection);
            connection = NULL;
            // The connection is gone, so its pending feature/SSP completion events
            // can no longer fire; drop queued support requests under the same lock.
            BtmRemoveRemoteDeviceSupportRequestsByHandle(eventParam->connectionHandle);
        }
    }
    MutexUnlock(g_aclListLock);

    MutexLock(g_aclCallbackListLock);
    ListNode *node = ListGetFirstNode(g_aclCallbackList);
    BtmAclCallbacksBlock *block = NULL;
    while (node != NULL) {
        block = (BtmAclCallbacksBlock *)ListGetNodeData(node);
        if (transport == TRANSPORT_BREDR_STACK) {
            if (block->callbacks->disconnectionComplete != NULL) {
                block->callbacks->disconnectionComplete(
                    eventParam->status, eventParam->connectionHandle, eventParam->reason, block->context);
            }
        } else if (transport == TRANSPORT_LE_STACK) {
            if (block->callbacks->leDisconnectionComplete != NULL) {
                block->callbacks->leDisconnectionComplete(
                    eventParam->status, eventParam->connectionHandle, eventParam->reason, block->context);
            }
        }
        node = ListGetNextNode(node);
    }
    MutexUnlock(g_aclCallbackListLock);
}

static void BtmOnReadRssiComplete(const HciReadRssiReturnParam *returnParam)
{
    // Zeroed fallback: the callbacks below run whether or not the lookup found the connection.
    BtAddr addr = {
        .addr = {0},
        .type = BT_PUBLIC_DEVICE_ADDRESS,
    };
    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByHandle(returnParam->handle);
    if (connection != NULL) {
        addr = connection->addr;
    }
    MutexUnlock(g_aclListLock);

    MutexLock(g_aclCallbackListLock);
    BtmAclCallbacksBlock *block = NULL;
    ListNode *node = ListGetFirstNode(g_aclCallbackList);
    while (node != NULL) {
        block = ListGetNodeData(node);
        if (block->callbacks->readRssiComplete != NULL) {
            block->callbacks->readRssiComplete(returnParam->status, &addr, returnParam->rssi, block->context);
        }
        node = ListGetNextNode(node);
    }
    MutexUnlock(g_aclCallbackListLock);
}

static void BtmAclOnCommandStatus(uint8_t status, uint16_t commandOpcode)
{
    if (commandOpcode == HCI_DISCONNECT) {
        MutexLock(g_cleanupMutex);
        if (g_cleanupHandle != 0xffff) {
            AlarmCancel(g_cleanupTimer);
            SemaphorePost(g_cleanupEvent);
        }
        MutexUnlock(g_cleanupMutex);
    }
}

int BTM_RegisterAclCallbacks(const BtmAclCallbacks *callbacks, void *context)
{
    if (callbacks == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    BtmAclCallbacksBlock *block = BtmAllocAclCallbacksBlock(callbacks, context);
    if (block == NULL) {
        return BT_NO_MEMORY;
    }

    MutexLock(g_aclCallbackListLock);
    ListAddLast(g_aclCallbackList, block);
    MutexUnlock(g_aclCallbackListLock);
    return BT_SUCCESS;
}

int BTM_DeregisterAclCallbacks(const BtmAclCallbacks *callbacks)
{
    if (callbacks == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    MutexLock(g_aclCallbackListLock);
    BtmAclCallbacksBlock *block = NULL;
    ListNode *node = ListGetFirstNode(g_aclCallbackList);
    while (node != NULL) {
        block = ListGetNodeData(node);
        if (block->callbacks == callbacks) {
            ListRemoveNode(g_aclCallbackList, block);
            break;
        }
        node = ListGetNextNode(node);
    }
    MutexUnlock(g_aclCallbackListLock);
    return BT_SUCCESS;
}

int BtmGetAclHandleByAddress(const BtAddr *addr, uint16_t *handle)
{
    int result = BT_SUCCESS;
    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByAddr(addr);
    if (connection != NULL) {
        *handle = connection->connectionHandle;
    } else {
        result = BT_BAD_STATUS;
    }
    MutexUnlock(g_aclListLock);
    return result;
}

int BtmGetLeAclHandleByAddress(const BtAddr *addr, uint16_t *handle)
{
    int result = BT_SUCCESS;
    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindLeConnectionByAddr(addr);
    if (connection != NULL) {
        *handle = connection->connectionHandle;
    } else {
        result = BT_BAD_STATUS;
    }
    MutexUnlock(g_aclListLock);
    return result;
}

int BtmGetAclAddressByHandle(const uint16_t handle, BtAddr *addr)
{
    int result = BT_SUCCESS;
    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByHandle(handle);
    if (connection != NULL) {
        *addr = connection->addr;
    } else {
        result = BT_BAD_STATUS;
    }
    MutexUnlock(g_aclListLock);
    return result;
}

int BTM_AclAddRef(uint16_t connectionHandle)
{
    if (!IS_INITIALIZED()) {
        return BT_OPERATION_FAILED;
    }

    int result = BT_SUCCESS;

    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByHandle(connectionHandle);
    if (connection != NULL) {
        if (connection->state == DISCONNECTING) {
            result = BT_BAD_STATUS;
        } else {
            connection->refCount++;
            AlarmCancel(connection->timeoutTimer);
            LOG_INFO("%{public}s handle:0x%04x ref:%{public}u", __FUNCTION__, connectionHandle,
                connection->refCount);
        }
    } else {
        result = BT_BAD_PARAM;
    }
    MutexUnlock(g_aclListLock);

    return result;
}

void BtmReleaseConnection(BtmAclConnection *connection)
{
    /* 诊断：refCount 归零后本端会在这里主动发起 HCI_Disconnect，而 reason 用的就是
     * HCI_REMOTE_USER_TERMINATED_CONNECTION(0x13) —— 与“对端主动断开”在 Disconnect
     * Complete 事件里完全一致，单看 reason 无法区分断链方向。这里把发起方打出来。 */
    LOG_INFO("%{public}s handle:0x%04x transport:%{public}u isInitiator:%{public}d ref:%{public}u",
        __FUNCTION__, connection->connectionHandle, connection->transport,
        connection->isInitiator ? 1 : 0, connection->refCount);
    if (connection->isInitiator) {
        connection->state = DISCONNECTING;

        HciDisconnectParam param = {
            .connectionHandle = connection->connectionHandle,
            .reason = HCI_REMOTE_USER_TERMINATED_CONNECTION,
        };
        HCI_Disconnect(&param);
    } else {
        if (connection->transport == TRANSPORT_BREDR_STACK) {
            AlarmSet(connection->timeoutTimer, ACL_PASSIVE_TIMEOUT, BtmAclTimeout, connection);
        } else if (connection->transport == TRANSPORT_LE_STACK) {
            connection->state = DISCONNECTING;

            HciDisconnectParam param = {
                .connectionHandle = connection->connectionHandle,
                .reason = HCI_REMOTE_USER_TERMINATED_CONNECTION,
            };
            HCI_Disconnect(&param);
        }
    }
}

void BTM_AclRelease(uint16_t connectionHandle)
{
    if (!IS_INITIALIZED()) {
        return;
    }

    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByHandle(connectionHandle);
    if (connection != NULL) {
        /* 诊断：refCount 是无符号数，多释放一次会下溢成 0xFFFFFFFF，连接永远释放不掉；
         * 打印递减前后的值，配合 BtmReleaseConnection 的日志即可还原“谁持有引用、谁断的链”。 */
        if (connection->refCount == 0) {
            LOG_WARN("%{public}s handle:0x%04x ref already 0, underflow", __FUNCTION__, connectionHandle);
        }
        connection->refCount--;
        LOG_INFO("%{public}s handle:0x%04x ref:%{public}u state:%{public}d", __FUNCTION__, connectionHandle,
            connection->refCount, connection->state);
        if (connection->refCount == 0) {
            BtmReleaseConnection(connection);
        }
    }
    MutexUnlock(g_aclListLock);
}

int BTM_ReadRssi(const BtAddr *addr)
{
    if (addr == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    uint16_t handle = 0xffff;

    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindLeConnectionByAddr(addr);
    if (connection != NULL && connection->state == CONNECTED) {
        handle = connection->connectionHandle;
    } else {
        MutexUnlock(g_aclListLock);
        return BT_BAD_STATUS;
    }
    MutexUnlock(g_aclListLock);

    HciReadRssiParam param = {
        .handle = handle,
    };
    return HCI_ReadRssi(&param);
}

int BTM_GetLeConnectionAddress(uint16_t connectionHandle, BtAddr *localAddr, BtAddr *peerAddr)
{
    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    int result = BT_SUCCESS;
    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByHandle(connectionHandle);
    if (connection != NULL) {
        *localAddr = connection->leLocalAddr;
        *peerAddr = connection->lePeerAddr;
    } else {
        result = BT_BAD_STATUS;
    }
    MutexUnlock(g_aclListLock);
    return result;
}

static void BtmOnEncryptionChange(const HciEncryptionChangeEventParam *eventParam)
{
    LOG_WARN("btm: EncryptionChange handle=0x%{public}04x status=0x%{public}02x enc=%{public}d",
        eventParam->connectionHandle, eventParam->status, eventParam->encryptionEnabled);
    if (eventParam->status != HCI_SUCCESS) {
        return;
    }

    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByHandle(eventParam->connectionHandle);
    if (connection != NULL) {
        connection->encryption = eventParam->encryptionEnabled;
    }
    MutexUnlock(g_aclListLock);
}

// 5.3 7.7.8 Encryption Change [v2] event (0x59): a 5.3 controller emits v2 for
// the same BR/EDR and LE ACL encryption changes as v1, with the added
// Encryption_Key_Size octet. The ACL encryption state update is identical to
// the v1 handler; the key size is not cached on the ACL record (no consumer).
static void BtmOnEncryptionChangeV2(const HciEncryptionChangeV2EventParam *eventParam)
{
    if (eventParam->status != HCI_SUCCESS) {
        return;
    }

    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByHandle(eventParam->connectionHandle);
    if (connection != NULL) {
        connection->encryption = eventParam->encryptionEnabled;
    }
    MutexUnlock(g_aclListLock);
}

bool BTM_IsSecureConnection(const BtAddr *addr)
{
    if (!IS_INITIALIZED()) {
        return false;
    }

    bool isSecureConnection = false;
    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByAddr(addr);
    if (connection != NULL) {
        if (connection->encryption == LINK_LEVEL_ENCRYPTION_ON_AES_CCM) {
            isSecureConnection = true;
        }
    }
    MutexUnlock(g_aclListLock);
    return isSecureConnection;
}

static void BtmAclOnCleanUpTimeout(void *parameter)
{
    SemaphorePost(g_cleanupEvent);
}

#if BTM_CONNECT_RETRY
static void BtmOnConnectRetryTimeoutTask(void *context)
{
    (void)context;
    BtAddr retryAddr = BtmRetryGetAddr();
    const uint8_t attempt = BtmRetryGetCount();
    char anonAddr[BT_LOG_ADDR_STR_LEN];
    BtLogAnonAddrFormat(anonAddr, retryAddr.addr);
    LOG_WARN("%{public}s: soft-retry LE create for addr=%{public}s attempt=%{public}u "
             "direct=%{public}d",
        __FUNCTION__, anonAddr,
        attempt, BtmRetryIsDirect() ? 1 : 0);

    BtmRetrySetPending(false);

    /* Never recreate a removed entry: a missing CONNECTING item means the
     * attempt was canceled while the timer was pending. */
    MutexLock(g_aclListLock);
    bool aclFull = (ListGetSize(g_aclList) >= BTM_MAX_ACL);
    BtmAclConnection *connection = aclFull ? NULL : BtmAclFindLeConnectionByAddr(&retryAddr);
    bool retryTargetGone = connection == NULL;
    if (connection != NULL && connection->state != CONNECTED) {
        connection->state = CONNECTING;
    }
    MutexUnlock(g_aclListLock);
    if (aclFull) {
        BtmRetryResetCount();
        BtmOnLeConnectCallback(&retryAddr, 1, BT_CONNECT_NUM_MAX, 0, 0);
        return;
    }
    if (retryTargetGone) {
        BtmRetryResetCount();
        /* Drop is terminal and report-free: the record owner (cancel path,
         * completion event, teardown) carries the outcome. Diagnose only. */
        BtmDiagnoseDroppedRetryCreate(&retryAddr);
        return;
    }

    /* COMMAND_DISALLOWED soft-retry must stay on DIRECT — never fall back to
     * the whitelist form (Unit B reverted: the create leaves directly; the
     * DIRECT selector itself issues the extended form on this controller). */
    BtmRetrySetDirect(true);
    /* Issue with the converted key (find above used the raw record key == slot
     * key, route 2): the FAL add/remove domain keeps the converted key. */
    BtAddr cmdAddr = retryAddr;
    BtmConvertAddressForConnection(&cmdAddr);
    BtmSoftPrepLeCreate();
    (void)BtmIssueLeCreate(&cmdAddr);
}

/* See BtmOnIdentityFallbackTimeout: alarm callbacks converge to the Stack thread. */
static void BtmOnConnectRetryTimeout(void *context)
{
    (void)context;
    int postRet = BTM_RunTaskInProcessingQueue(PROCESSING_QUEUE_ID_BTM, BtmOnConnectRetryTimeoutTask, NULL);
    if (postRet != BT_SUCCESS) {
        LOG_WARN("%{public}s: post connect retry task failed %{public}d", __FUNCTION__, postRet);
    }
}
#endif

void BtmCloseAclConnectionByTransport(uint8_t transport)
{
    bool noActiveConnection = false;

    BtmAclConnection *connection = NULL;
    HciDisconnectParam param = {
        .reason = HCI_REMOTE_USER_TERMINATED_CONNECTION,
    };

    while (!noActiveConnection) {
        uint16_t connectionHandle = 0xffff;
        MutexLock(g_aclListLock);
        ListNode *node = ListGetFirstNode(g_aclList);
        while (node != NULL) {
            connection = ListGetNodeData(node);
            if (connection->transport == transport && connection->state == CONNECTED) {
                connectionHandle = connection->connectionHandle;
                connection->state = DISCONNECTING;
                break;
            }
            node = ListGetNextNode(node);
        }
        MutexUnlock(g_aclListLock);

        if (connectionHandle != 0xffff) {
            MutexLock(g_cleanupMutex);
            g_cleanupHandle = connectionHandle;
            MutexUnlock(g_cleanupMutex);

            param.connectionHandle = connectionHandle;
            HCI_Disconnect(&param);

            AlarmSet(g_cleanupTimer, CLEANUP_TIMEOUT, BtmAclOnCleanUpTimeout, NULL);
            SemaphoreWait(g_cleanupEvent);

            MutexLock(g_cleanupMutex);
            g_cleanupHandle = 0xffff;
            MutexUnlock(g_cleanupMutex);
        } else {
            noActiveConnection = true;
        }
    }
}

int BTM_AclCancelConnect(const BtAddr *addr)
{
    if (addr == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    int result;
    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByAddr(addr);
    if (connection != NULL) {
        ListRemoveNode(g_aclList, connection);
        HciCreateConnectionCancelParam param = {
            .bdAddr =
                {
                    .raw = {0},
                },
        };
        if (memcpy_s(param.bdAddr.raw, BT_ADDRESS_SIZE, addr->addr, BT_ADDRESS_SIZE) != EOK) {
            LOG_ERROR("[BTM] memcpy_s failed");
        }
        result = HCI_CreateConnectionCancel(&param);
    } else {
        result = BT_BAD_STATUS;
    }
    MutexUnlock(g_aclListLock);
    return result;
}

int BTM_LeCancelConnect(const BtAddr *addr)
{
    if (addr == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    int reuslt = BT_SUCCESS;
    bool canceledConnecting = false;

    MutexLock(g_aclListLock);

    /* Normalize the cancel key like the CC path: a cancel may arrive under the
     * identity or a stale RPA of the same bond while the record keeps the
     * original connect key. Normalized equality implies the same bond. */
    BtAddr normAddr = *addr;
    BtmNormalizeAddrKeepRaw(addr, &normAddr);
    BtmAclConnection *connection = BtmAclFindLeConnectionForLeCreateCompleteUnlocked(&normAddr);
    if (connection != NULL) {
        if (connection->state == CONNECTING) {
            canceledConnecting = true;
            MutexLock(g_leConnectionCancelLock);
            BtAddr *cancelAddr = MEM_MALLOC.alloc(sizeof(BtAddr));
            if (cancelAddr != NULL) {
                *cancelAddr = *addr;
                ListAddLast(g_leConnectionCancelList, cancelAddr);
            }
            MutexUnlock(g_leConnectionCancelLock);

            BtmWhiteListPendingAction *action = MEM_MALLOC.alloc(sizeof(BtmWhiteListPendingAction));
            if (action != NULL) {
                action->action = ACTION_REMOVE_FORM_WHITE_LIST;
                action->addr = *addr;
                BtmConvertAddressForConnection(&action->addr);
                if (!QueueEnqueue(g_leWhiteListPendingActionQueue, action)) {
                    MEM_MALLOC.free(action);
                }
            } else {
                LOG_WARN("%{public}s: pending remove alloc failed, FAL desync", __FUNCTION__);
            }

            BtmStopAutoConnection();

            ListRemoveNode(g_aclList, connection);
        } else {
            reuslt = BT_BAD_STATUS;
        }
    } else {
        reuslt = BT_BAD_STATUS;
    }

    MutexUnlock(g_aclListLock);

#if BTM_CONNECT_RETRY
    if (canceledConnecting) {
        /* The retry timer is a single global slot: cancel it only when the
         * slot belongs to the canceled device. The slot arms with the record
         * (raw) key (route 2); accept both the raw key and the normalized-key
         * leg (both sides through the bond store) so a cancel under the
         * identity or a stale RPA of the same bond still reaches the slot.
         * The bond lookups must stay outside g_autoConnectLock: paired-device
         * writers hold g_lePairedDevicesLock across auto-connect calls, so a
         * lookup under g_autoConnectLock would ABBA-deadlock. The slot key is
         * therefore snapshotted, normalized off-lock, and revalidated inside
         * the match-and-cancel critical section. */
        BtAddr cancelNormAddr = {{0}, BT_PUBLIC_DEVICE_ADDRESS};
        BtmNormalizeAddrKeepRaw(addr, &cancelNormAddr);
        MutexLock(g_autoConnectLock);
        BtAddr retrySnapshot = g_retryAddr;
        MutexUnlock(g_autoConnectLock);
        BtAddr retryNormAddr = {{0}, BT_PUBLIC_DEVICE_ADDRESS};
        BtmNormalizeAddrKeepRaw(&retrySnapshot, &retryNormAddr);
        MutexLock(g_autoConnectLock);
        bool slotUnchanged = memcmp(retrySnapshot.addr, g_retryAddr.addr, BT_ADDRESS_SIZE) == 0 &&
            retrySnapshot.type == g_retryAddr.type;
        bool slotMatch = slotUnchanged &&
            ((memcmp(addr->addr, g_retryAddr.addr, BT_ADDRESS_SIZE) == 0 && addr->type == g_retryAddr.type) ||
                (memcmp(cancelNormAddr.addr, retryNormAddr.addr, BT_ADDRESS_SIZE) == 0 &&
                    cancelNormAddr.type == retryNormAddr.type));
        if (slotMatch) {
            AlarmCancel(g_retryTimer);
            g_retryPending = false;
        }
        MutexUnlock(g_autoConnectLock);
    }
#endif

    return reuslt;
}

void BTM_IsRemoteDeviceSupportHostSecureSimplePairing(const BtAddr *addr, BTMRemoteDeviceSupportCallback callback)
{
    BtmAclConnection *connection = NULL;
    BTMRemoteDeviceSupportCallback callback_ = NULL;
    bool isSupported = false;

    MutexLock(g_aclListLock);

    connection = BtmAclFindConnectionByAddr(addr);
    if (connection != NULL) {
        if (connection->remoteFeatures.bredr.extendedFeatureStatus != REQUEST_NOT_COMPLETED) {
            callback_ = callback;
            isSupported =
                HCI_SUPPORT_SECURE_SIMPLE_PAIRING_HOST(connection->remoteFeatures.bredr.extendedLmpFeatures.page[1]);
        } else {
            BtmRemoteDeviceSupportRequest *request = MEM_MALLOC.alloc(sizeof(BtmRemoteDeviceSupportRequest));
            if (request != NULL) {
                request->addr = *addr;
                request->callback = callback;
                request->connectionHandle = connection->connectionHandle;
                request->event = REMOTE_EXTENDED_FEATURE_COMPLETE;
                request->feature.extendedFeature = SECURE_SIMPLE_PAIRING_HOST_SUPPORT;

                ListAddLast(g_remoteSupportRequestList, request);
            }
        }
    } else {
        callback_ = callback;
    }

    MutexUnlock(g_aclListLock);

    if (callback_ != NULL) {
        callback_(addr, isSupported);
    }
}

void BTM_IsRemoteDeviceSupportConnectionParametersRequest(const BtAddr *addr, BTMRemoteDeviceSupportCallback callback)
{
    BtmAclConnection *connection = NULL;
    BTMRemoteDeviceSupportCallback callback_ = NULL;
    bool isSupported = false;

    MutexLock(g_aclListLock);

    connection = BtmAclFindConnectionByAddr(addr);
    if (connection != NULL) {
        if (connection->remoteFeatures.bredr.extendedFeatureStatus != REQUEST_NOT_COMPLETED) {
            callback_ = callback;
            isSupported =
                HciSupportConnectionParametersRequestProcedure(connection->remoteFeatures.le.leFeatures.raw);
        } else {
            BtmRemoteDeviceSupportRequest *request = MEM_MALLOC.alloc(sizeof(BtmRemoteDeviceSupportRequest));
            if (request != NULL) {
                request->addr = *addr;
                request->callback = callback;
                request->connectionHandle = connection->connectionHandle;
                request->event = REMOTE_LE_FEATURE_COMPLETE;
                request->feature.leFreature = CONNECTION_PARAMETER_REQUEST;

                ListAddLast(g_remoteSupportRequestList, request);
            }
        }
    } else {
        callback_ = callback;
    }

    MutexUnlock(g_aclListLock);

    if (callback_ != NULL) {
        callback_(addr, isSupported);
    }
}

void BTM_IsRemoteDeviceSupportEdrAcl2MbMode(const BtAddr *addr, BTMRemoteDeviceSupportCallback callback)
{
    BtmAclConnection *connection = NULL;
    BTMRemoteDeviceSupportCallback callback_ = NULL;
    bool isSupported = false;

    MutexLock(g_aclListLock);

    connection = BtmAclFindConnectionByAddr(addr);
    if (connection != NULL) {
        if (connection->remoteFeatures.bredr.featureStatus != REQUEST_NOT_COMPLETED) {
            callback_ = callback;
            isSupported = HCI_SUPPORT_EDR_ACL_2MBS_MODE(connection->remoteFeatures.bredr.lmpFeatures.raw);
        } else {
            BtmRemoteDeviceSupportRequest *request = MEM_MALLOC.alloc(sizeof(BtmRemoteDeviceSupportRequest));
            if (request != NULL) {
                request->addr = *addr;
                request->callback = callback;
                request->connectionHandle = connection->connectionHandle;
                request->event = REMOTE_FEATURE_COMPLETE;
                request->feature.feature = EDR_ACL_2MB_MODE;

                ListAddLast(g_remoteSupportRequestList, request);
            }
        }
    } else {
        callback_ = callback;
    }

    MutexUnlock(g_aclListLock);

    if (callback_ != NULL) {
        callback_(addr, isSupported);
    }
}

void BTM_IsRemoteDeviceSupportEdrAcl3MbMode(const BtAddr *addr, BTMRemoteDeviceSupportCallback callback)
{
    BtmAclConnection *connection = NULL;
    BTMRemoteDeviceSupportCallback callback_ = NULL;
    bool isSupported = false;

    MutexLock(g_aclListLock);

    connection = BtmAclFindConnectionByAddr(addr);
    if (connection != NULL) {
        if (connection->remoteFeatures.bredr.featureStatus != REQUEST_NOT_COMPLETED) {
            callback_ = callback;
            isSupported = HCI_SUPPORT_EDR_ACL_3MBS_MODE(connection->remoteFeatures.bredr.lmpFeatures.raw);
        } else {
            BtmRemoteDeviceSupportRequest *request = MEM_MALLOC.alloc(sizeof(BtmRemoteDeviceSupportRequest));
            if (request != NULL) {
                request->addr = *addr;
                request->callback = callback;
                request->connectionHandle = connection->connectionHandle;
                request->event = REMOTE_FEATURE_COMPLETE;
                request->feature.feature = EDR_ACL_3MB_MODE;

                ListAddLast(g_remoteSupportRequestList, request);
            }
        }
    } else {
        callback_ = callback;
    }

    MutexUnlock(g_aclListLock);

    if (callback_ != NULL) {
        callback_(addr, isSupported);
    }
}

int BTM_SetDefaultLinkPolicySettings(uint16_t linkPolicySettings)
{
    HciWriteDefaultLinkPolicySettingsParam param = {
        .defaultLinkPolicySettings = HCI_LINK_POLICY_DISABLE_ALL,
    };

    if ((linkPolicySettings & BTM_LINK_POLICY_ENABLE_ROLE_SWITCH) && BTM_IsControllerSupportRoleSwitch()) {
        param.defaultLinkPolicySettings |= HCI_LINK_POLICY_ENABLE_ROLE_SWITCH;
    }
    if ((linkPolicySettings & BTM_LINK_POLICY_ENABLE_HOLD_MODE) && BTM_IsControllerSupportHoldMode()) {
        param.defaultLinkPolicySettings |= HCI_LINK_POLICY_ENABLE_HOLD_MODE;
    }
    if ((linkPolicySettings & BTM_LINK_POLICY_ENABLE_SNIFF_MODE) && BTM_IsControllerSupportSniffMode()) {
        param.defaultLinkPolicySettings |= HCI_LINK_POLICY_ENABLE_SNIFF_MODE;
    }

    return HCI_WriteDefaultLinkPolicySettings(&param);
}

int BTM_SetLinkPolicySettings(const BtAddr *addr, uint16_t linkPolicySettings)
{
    uint16_t connectionHandle = 0xffff;
    int result = BtmGetAclHandleByAddress(addr, &connectionHandle);
    if (result != BT_SUCCESS) {
        return result;
    }

    HciWriteLinkPolicySettingsParam param = {
        .connectionHandle = connectionHandle,
        .linkPolicySettings = HCI_LINK_POLICY_DISABLE_ALL,
    };

    if ((linkPolicySettings & BTM_LINK_POLICY_ENABLE_ROLE_SWITCH) && BTM_IsControllerSupportRoleSwitch()) {
        param.linkPolicySettings |= HCI_LINK_POLICY_ENABLE_ROLE_SWITCH;
    }
    if ((linkPolicySettings & BTM_LINK_POLICY_ENABLE_HOLD_MODE) && BTM_IsControllerSupportHoldMode()) {
        param.linkPolicySettings |= HCI_LINK_POLICY_ENABLE_HOLD_MODE;
    }
    if ((linkPolicySettings & BTM_LINK_POLICY_ENABLE_SNIFF_MODE) && BTM_IsControllerSupportSniffMode()) {
        param.linkPolicySettings |= HCI_LINK_POLICY_ENABLE_SNIFF_MODE;
    }

    return HCI_WriteLinkPolicySettings(&param);
}

void BtmOnRoleChange(const HciRoleChangeEventParam *eventParam)
{
    BtAddr addr = {
        .addr = {0},
        .type = BT_PUBLIC_DEVICE_ADDRESS,
    };
    if (memcpy_s(addr.addr, BT_ADDRESS_SIZE, eventParam->bdAddr.raw, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("[BTM] memcpy_s failed");
    }

    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByAddr(&addr);
    if (connection != NULL && eventParam->status == HCI_SUCCESS) {
        connection->role = eventParam->newRole;
    }
    MutexUnlock(g_aclListLock);

    MutexLock(g_aclCallbackListLock);
    ListNode *node = ListGetFirstNode(g_aclCallbackList);
    BtmAclCallbacksBlock *block = NULL;
    while (node != NULL) {
        block = (BtmAclCallbacksBlock *)ListGetNodeData(node);
        if (block->callbacks->roleChange != NULL) {
            block->callbacks->roleChange(eventParam->status, &addr, eventParam->newRole, block->context);
        }
        node = ListGetNextNode(node);
    }
    MutexUnlock(g_aclCallbackListLock);
}

int BTM_GetRole(const BtAddr *addr, uint8_t *role)
{
    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    if (addr == NULL || role == NULL) {
        return BT_BAD_PARAM;
    }

    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByAddr(addr);
    if (connection == NULL) {
        MutexUnlock(g_aclListLock);
        return BT_BAD_STATUS;
    }
    *role = connection->role;
    MutexUnlock(g_aclListLock);

    return BT_SUCCESS;
}

int BTM_SwitchRole(const BtAddr *addr, uint8_t role)
{
    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    if (addr == NULL || (role != BTM_ROLE_MASTER && role != BTM_ROLE_SLAVE)) {
        return BT_BAD_PARAM;
    }

    uint16_t connectionHandle = 0xffff;
    int result = BtmGetAclHandleByAddress(addr, &connectionHandle);
    if (result != BT_SUCCESS) {
        return result;
    }

    BTM_ExitSniffMode(addr);

    HciSwitchRoleParam param = {
        .bdAddr =
            {
                .raw = {0},
            },
        .role = role,
    };
    if (memcpy_s(param.bdAddr.raw, BT_ADDRESS_SIZE, addr->addr, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("[BTM] memcpy_s failed");
    }

    result = HCI_SwitchRole(&param);

    return result;
}

int BTM_SetLeConnectionModeToFast()
{
    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    MutexLock(g_autoConnectLock);

    if (g_leScanInterval != LE_SCAN_INTERVAL_FAST || g_leScanWindow != LE_SCAN_WINDOW_FAST) {
        if (BtmGetDeviceCountInWhiteList() > 0) {
            BtmStopAutoConnectionInternal();
        }

        g_leScanInterval = LE_SCAN_INTERVAL_FAST;
        g_leScanWindow = LE_SCAN_WINDOW_FAST;
    }

    MutexUnlock(g_autoConnectLock);

    return BT_SUCCESS;
}

int BTM_SetLeConnectionModeToSlow()
{
    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    MutexLock(g_autoConnectLock);

    if (g_leScanInterval != LE_SCAN_INTERVAL_SLOW || g_leScanWindow != LE_SCAN_WINDOW_SLOW) {
        if (BtmGetDeviceCountInWhiteList() > 0) {
            BtmStopAutoConnectionInternal();
        }

        g_leScanInterval = LE_SCAN_INTERVAL_SLOW;
        g_leScanWindow = LE_SCAN_WINDOW_SLOW;
    }

    MutexUnlock(g_autoConnectLock);

    return BT_SUCCESS;
}

static uint16_t BtmGenerateSupportedPacketTypes(const HciLmpFeatures *lmpFeature)
{
    uint16_t packetType = BTM_ACL_PACKET_TYPE_DH1 | BTM_ACL_PACKET_TYPE_DM1;

    if (HCI_SUPPORT_3_SLOT_PACKETS(lmpFeature->raw)) {
        packetType |= BTM_ACL_PACKET_TYPE_DH3;
        packetType |= BTM_ACL_PACKET_TYPE_DM3;
    }

    if (HCI_SUPPORT_5_SLOT_PACKETS(lmpFeature->raw)) {
        packetType |= BTM_ACL_PACKET_TYPE_DH5;
        packetType |= BTM_ACL_PACKET_TYPE_DM5;
    }

    if (!HCI_SUPPORT_EDR_ACL_2MBS_MODE(lmpFeature->raw)) {
        packetType |= BTM_ACL_PACKET_TYPE_NO_2_DH1;
        packetType |= BTM_ACL_PACKET_TYPE_NO_2_DH3;
        packetType |= BTM_ACL_PACKET_TYPE_NO_2_DH5;
    } else {
        if (!HCI_SUPPORT_3_SLOT_EDR_PACKET(lmpFeature->raw)) {
            packetType |= BTM_ACL_PACKET_TYPE_NO_2_DH3;
        }
        if (!HCI_SUPPORT_5_SLOT_EDR_PACKET(lmpFeature->raw)) {
            packetType |= BTM_ACL_PACKET_TYPE_NO_2_DH5;
        }
    }

    if (!HCI_SUPPORT_EDR_ACL_3MBS_MODE(lmpFeature->raw)) {
        packetType |= BTM_ACL_PACKET_TYPE_NO_3_DH1;
        packetType |= BTM_ACL_PACKET_TYPE_NO_3_DH3;
        packetType |= BTM_ACL_PACKET_TYPE_NO_3_DH5;
    } else {
        if (!HCI_SUPPORT_3_SLOT_EDR_PACKET(lmpFeature->raw)) {
            packetType |= BTM_ACL_PACKET_TYPE_NO_3_DH3;
        }
        if (!HCI_SUPPORT_5_SLOT_EDR_PACKET(lmpFeature->raw)) {
            packetType |= BTM_ACL_PACKET_TYPE_NO_3_DH5;
        }
    }

    return packetType;
}

int BTM_ChangeConnectionPacketType(const BtAddr *addr, uint16_t packetType)
{
    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    if (addr == NULL) {
        return BT_BAD_PARAM;
    }

    uint16_t connectionHandle = 0xffff;
    uint16_t peerPacketType = 0;

    MutexLock(g_aclListLock);
    BtmAclConnection *connection = BtmAclFindConnectionByAddr(addr);
    if (connection != NULL) {
        connectionHandle = connection->connectionHandle;
        peerPacketType = BtmGenerateSupportedPacketTypes(&connection->remoteFeatures.bredr.lmpFeatures);
    }
    MutexUnlock(g_aclListLock);

    if (connectionHandle == 0xffff) {
        return BT_BAD_STATUS;
    }

    HciLmpFeatures lmpFeatures = {0};
    BtmGetLocalSupportedFeature(&lmpFeatures);
    uint16_t localPacketType = BtmGenerateSupportedPacketTypes(&lmpFeatures);

    const uint16_t usedTypes = BTM_ACL_PACKET_TYPE_DM1 | BTM_ACL_PACKET_TYPE_DH1 | BTM_ACL_PACKET_TYPE_DM3 |
                               BTM_ACL_PACKET_TYPE_DH3 | BTM_ACL_PACKET_TYPE_DM5 | BTM_ACL_PACKET_TYPE_DH5;
    const uint16_t unusedTypes = BTM_ACL_PACKET_TYPE_NO_2_DH1 | BTM_ACL_PACKET_TYPE_NO_3_DH1 |
                                 BTM_ACL_PACKET_TYPE_NO_2_DH3 | BTM_ACL_PACKET_TYPE_NO_3_DH3 |
                                 BTM_ACL_PACKET_TYPE_NO_2_DH5 | BTM_ACL_PACKET_TYPE_NO_3_DH5;

    uint16_t hciPacketType = (packetType & usedTypes) & (localPacketType & usedTypes) & (peerPacketType & usedTypes);
    hciPacketType |= ((packetType & unusedTypes) | (localPacketType & unusedTypes) | (peerPacketType & unusedTypes));

    HciChangeConnectionPacketTypeParam param = {
        .connectionHandle = connectionHandle,
        .packetType = hciPacketType,
    };
    return HCI_ChangeConnectionPacketType(&param);
}

static HciEventCallbacks g_hciEventCallbacks = {
    .connectionComplete = BtmOnConnectionComplete,
    .connectionIndication = BtmOnConnectionIndication,
    .disconnectComplete = BtmOnDisconnectComplete,
    .encryptionChange = BtmOnEncryptionChange,
    .encryptionChangeV2 = BtmOnEncryptionChangeV2,
    .readRemoteSupportedFeaturesComplete = BtmOnReadRemoteSupportedFeaturesComplete,
    .readRemoteVersionInformationComplete = BtmOnReadRemoteVersionInformationComplete,
    .commandStatus = BtmAclOnCommandStatus,
    .roleChange = BtmOnRoleChange,
    .readRemoteExtendedFeaturesComplete = BtmOnReadRemoteExtendedFeaturesComplete,
    .readLinkSupervisionTimeoutComplete = BtmOnReadLinkSupervisionTimeoutComplete,
    .writeLinkSupervisionTimeoutComplete = BtmOnWriteLinkSupervisionTimeoutComplete,

    .readRssiComplete = BtmOnReadRssiComplete,

    .leConnectionComplete = BtmOnLeConnectionComplete,
    .leReadRemoteFeaturesComplete = BtmOnLeReadRemoteFeaturesComplete,
    .leReadAllRemoteFeaturesComplete = BtmOnLeReadAllRemoteFeaturesComplete,
    .leEnhancedConnectionComplete = BtmOnLeEnhancedConnectionComplete,
    .leEnhancedConnectionCompleteV2 = BtmOnLeEnhancedConnectionCompleteV2,
    .leCreateConnectionCancelComplete = BtmOnLeCreateConnectionCancelComplete,
};
