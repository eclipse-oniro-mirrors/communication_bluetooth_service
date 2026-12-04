/*
 * Copyright (C) 2022 Huawei Device Co., Ltd.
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
#include "allocator.h"
#include "buffer.h"
#include "cmd/hci_cmd.h"
#include "log.h"
#include "packet.h"
#include "platform/include/event.h"
#include "platform/include/list.h"
#include "platform/include/mutex.h"
#include "platform/include/thread.h"
#include "btm/btm_thread.h"
#include "hci_vendor_if.h"
#include "hci/hci_le_vendor_capabilities.h"

typedef struct {
    HCIVendorEventCallback callback;
    /* Original registration pointer is retained for identity matching only;
     * dispatch always uses the value copy above. */
    const HCIVendorEventCallback *callbackRef;
    void *context;
    bool removed;
} HCIVendorEventCallbackBlock;

static List *g_hciVendorCallbackList = NULL;
static Mutex *g_hciVendorCallbackListLock = NULL;
/* Lifecycle primitives. The lifecycle lock is long-lived (never deleted by
 * Close) so every entry point can atomically check `closing` before touching
 * the list or the idle event. The idle Event uses pthread_cond_broadcast, so
 * multiple concurrent deregister/close waiters are all released together --
 * unlike the previous single-token semaphore (D-15/D-16). */
static Mutex *g_hciVendorLifecycleLock = NULL;
static Event *g_hciVendorIdleEvent = NULL;
static bool g_hciVendorClosing = false;
static uint32_t g_hciVendorWaiters = 0;
/* A deregister must not free a callback context that an in-flight vendor
 * event is still using. Blocks are tombstoned and freed only when the last
 * snapshot callback finishes. */
static uint32_t g_hciVendorCallbackInFlight = 0;
static __thread uint32_t g_hciVendorCallbackDepth = 0;
/* One deferred close at a time; both writers run on the processing thread. */
static bool g_hciVendorCloseRetryPending = false;

/* Bound every Close-phase wait so a vendor callback that never returns cannot
 * hang the bluetooth-off path; exceeding it degrades to a forced cleanup. */
#define HCI_VENDOR_CLOSE_WAIT_TIMEOUT_MS 5000
#define HCI_VENDOR_CLOSE_POLL_MS 10

/* Lock order: lifecycleLock -> listLock -> Event internal mutex. */
static void HciVendorCallbackSnapshotEnterLocked(void)
{
    if (g_hciVendorCallbackInFlight++ == 0) {
        if (g_hciVendorIdleEvent != NULL) {
            EventClear(g_hciVendorIdleEvent);
        }
    }
}

static void HciVendorCallbackSnapshotLeave(void)
{
    if (g_hciVendorLifecycleLock == NULL) {
        return;
    }
    MutexLock(g_hciVendorLifecycleLock);
    if (g_hciVendorCallbackListLock != NULL) {
        MutexLock(g_hciVendorCallbackListLock);
    }
    if (g_hciVendorCallbackInFlight > 0) {
        g_hciVendorCallbackInFlight--;
    }
    bool idle = (g_hciVendorCallbackInFlight == 0);
    if (idle && g_hciVendorIdleEvent != NULL) {
        EventSet(g_hciVendorIdleEvent);
    }
    if (g_hciVendorCallbackListLock != NULL) {
        MutexUnlock(g_hciVendorCallbackListLock);
    }
    MutexUnlock(g_hciVendorLifecycleLock);
}

static void HciVendorWaitCallbacksIdle(void)
{
    /* Do not wait from within a vendor callback: self-deadlock (D-15). */
    if (g_hciVendorCallbackDepth > 0 || g_hciVendorLifecycleLock == NULL) {
        return;
    }
    Event *idleEvent = NULL;
    MutexLock(g_hciVendorLifecycleLock);
    if (g_hciVendorCallbackListLock != NULL) {
        MutexLock(g_hciVendorCallbackListLock);
    }
    bool ready = (g_hciVendorCallbackInFlight == 0);
    if (!ready && g_hciVendorIdleEvent != NULL) {
        idleEvent = g_hciVendorIdleEvent;
        g_hciVendorWaiters++;
    }
    if (g_hciVendorCallbackListLock != NULL) {
        MutexUnlock(g_hciVendorCallbackListLock);
    }
    MutexUnlock(g_hciVendorLifecycleLock);

    if (ready) {
        return;
    }
    if (idleEvent == NULL) {
        LOG_ERROR("%{public}s: idle event unavailable", __FUNCTION__);
        return;
    }
    int64_t waitRemainingMs = HCI_VENDOR_CLOSE_WAIT_TIMEOUT_MS;
    while (waitRemainingMs > 0) {
        MutexLock(g_hciVendorLifecycleLock);
        bool idle = (g_hciVendorCallbackInFlight == 0);
        MutexUnlock(g_hciVendorLifecycleLock);
        if (idle) {
            break;
        }
        EventWait(idleEvent, HCI_VENDOR_CLOSE_POLL_MS);
        waitRemainingMs -= HCI_VENDOR_CLOSE_POLL_MS;
    }
    if (waitRemainingMs <= 0) {
        LOG_ERROR("%{public}s: callbacks still in flight after %{public}d ms, force proceed",
            __FUNCTION__, HCI_VENDOR_CLOSE_WAIT_TIMEOUT_MS);
    }
    MutexLock(g_hciVendorLifecycleLock);
    if (g_hciVendorWaiters > 0) {
        g_hciVendorWaiters--;
    }
    MutexUnlock(g_hciVendorLifecycleLock);
}

static HCIVendorEventCallbackBlock *HCIVendorAllocCallbackBlock(const HCIVendorEventCallback *callback, void *context)
{
    HCIVendorEventCallbackBlock *block = MEM_MALLOC.alloc(sizeof(HCIVendorEventCallbackBlock));
    if (block != NULL) {
        block->callback = *callback;
        block->callbackRef = callback;
        block->context = context;
        block->removed = false;
    }
    return block;
}

static void HCIVendorFreeCallbacksBlock(void *block)
{
    MEM_MALLOC.free(block);
}

static HCIVendorEventCallbackBlock *HciVendorSnapshotCallbacks(size_t *outCount, bool forClose)
{
    if (g_hciVendorLifecycleLock == NULL || g_hciVendorCallbackListLock == NULL ||
        g_hciVendorCallbackList == NULL || outCount == NULL) {
        return NULL;
    }

    MutexLock(g_hciVendorLifecycleLock);
    if (g_hciVendorClosing && !forClose) {
        /* One-way barrier: no new dispatch snapshot after Close starts. */
        MutexUnlock(g_hciVendorLifecycleLock);
        return NULL;
    }
    MutexLock(g_hciVendorCallbackListLock);
    size_t count = 0;
    ListNode *node = ListGetFirstNode(g_hciVendorCallbackList);
    while (node != NULL) {
        HCIVendorEventCallbackBlock *block = ListGetNodeData(node);
        if (block != NULL && !block->removed) {
            count++;
        }
        node = ListGetNextNode(node);
    }
    if (count > 0) {
        HciVendorCallbackSnapshotEnterLocked();
    }

    HCIVendorEventCallbackBlock *snapshot = NULL;
    if (count > 0) {
        snapshot = MEM_MALLOC.alloc(sizeof(HCIVendorEventCallbackBlock) * count);
        if (snapshot == NULL) {
            LOG_ERROR("%{public}s: alloc callback snapshot error", __FUNCTION__);
            /* Undo the in-flight increment under both locks and broadcast idle,
             * otherwise deregister/Close would wait forever. */
            if (g_hciVendorCallbackInFlight > 0) {
                g_hciVendorCallbackInFlight--;
            }
            if (g_hciVendorCallbackInFlight == 0 && g_hciVendorIdleEvent != NULL) {
                EventSet(g_hciVendorIdleEvent);
            }
            MutexUnlock(g_hciVendorCallbackListLock);
            MutexUnlock(g_hciVendorLifecycleLock);
            *outCount = 0;
            return NULL;
        }
        size_t i = 0;
        node = ListGetFirstNode(g_hciVendorCallbackList);
        while (node != NULL && i < count) {
            HCIVendorEventCallbackBlock *block = ListGetNodeData(node);
            if (block != NULL && !block->removed) {
                snapshot[i] = *block;
                i++;
            }
            node = ListGetNextNode(node);
        }
    }
    MutexUnlock(g_hciVendorCallbackListLock);
    MutexUnlock(g_hciVendorLifecycleLock);
    *outCount = count;
    return snapshot;
}

static void HciVendorFreeSnapshot(HCIVendorEventCallbackBlock *snapshot)
{
    if (snapshot != NULL) {
        MEM_MALLOC.free(snapshot);
        HciVendorCallbackSnapshotLeave();
    }
}

NO_SANITIZE("cfi") void HciVendorClosed(void)
{
    size_t count = 0;
    HCIVendorEventCallbackBlock *snapshot = HciVendorSnapshotCallbacks(&count, true);
    g_hciVendorCallbackDepth++;
    for (size_t i = 0; i < count; i++) {
        if (snapshot[i].callback.hciVendorClosed != NULL) {
            snapshot[i].callback.hciVendorClosed(snapshot[i].context);
        }
    }
    g_hciVendorCallbackDepth--;
    HciVendorFreeSnapshot(snapshot);
}

void HciVendorInit(void)
{
    /* Lifecycle lock is created once and intentionally retained across Close. */
    if (g_hciVendorLifecycleLock == NULL) {
        g_hciVendorLifecycleLock = MutexCreate();
        if (g_hciVendorLifecycleLock == NULL) {
            LOG_ERROR("%{public}s:create lifecycle mutex error.", __FUNCTION__);
        }
    }
    if (g_hciVendorLifecycleLock != NULL) {
        MutexLock(g_hciVendorLifecycleLock);
        g_hciVendorClosing = false;
        g_hciVendorWaiters = 0;
        g_hciVendorCallbackInFlight = 0;
    }

    /* Existing resources are reused; a partial failure is rolled back so a
     * retry starts clean instead of leaking the half-built set. */
    if (g_hciVendorCallbackList == NULL) {
        g_hciVendorCallbackList = ListCreate(HCIVendorFreeCallbacksBlock);
        if (g_hciVendorCallbackList == NULL) {
            LOG_ERROR("%{public}s:malloc error.", __FUNCTION__);
        }
    }
    if (g_hciVendorCallbackListLock == NULL) {
        g_hciVendorCallbackListLock = MutexCreate();
        if (g_hciVendorCallbackListLock == NULL) {
            LOG_ERROR("%{public}s:create mutex error.", __FUNCTION__);
        }
    }
    if (g_hciVendorIdleEvent == NULL) {
        g_hciVendorIdleEvent = EventCreate(false); /* manual-clear, broadcast semantics */
        if (g_hciVendorIdleEvent != NULL) {
            EventSet(g_hciVendorIdleEvent); /* initial state: idle */
        } else {
            LOG_ERROR("%{public}s:create idle event error.", __FUNCTION__);
        }
    } else {
        EventSet(g_hciVendorIdleEvent); /* re-arm idle state on re-init */
    }

    if (g_hciVendorCallbackList == NULL || g_hciVendorCallbackListLock == NULL ||
        g_hciVendorIdleEvent == NULL) {
        LOG_ERROR("%{public}s:init incomplete, rolling back", __FUNCTION__);
        if (g_hciVendorIdleEvent != NULL) {
            EventDelete(g_hciVendorIdleEvent);
            g_hciVendorIdleEvent = NULL;
        }
        if (g_hciVendorCallbackListLock != NULL) {
            MutexDelete(g_hciVendorCallbackListLock);
            g_hciVendorCallbackListLock = NULL;
        }
        if (g_hciVendorCallbackList != NULL) {
            ListDelete(g_hciVendorCallbackList);
            g_hciVendorCallbackList = NULL;
        }
    }

    if (g_hciVendorLifecycleLock != NULL) {
        MutexUnlock(g_hciVendorLifecycleLock);
    }
    HciLeVendorCapabilitiesInit();
}

static void HciVendorCloseRetryTask(void *context)
{
    (void)context;
    /* Flag access joins the lifecycle-lock convention (the only unguarded
     * lifecycle state). The lock never spans HciVendorClose - it takes the
     * same lock itself. */
    if (g_hciVendorLifecycleLock != NULL) {
        MutexLock(g_hciVendorLifecycleLock);
    }
    g_hciVendorCloseRetryPending = false;
    if (g_hciVendorLifecycleLock != NULL) {
        MutexUnlock(g_hciVendorLifecycleLock);
    }
    HciVendorClose();
}

/* A close requested from inside a vendor callback cannot wait or destroy
 * (D-16). Posting the retry to the processing thread defers it until the
 * callback stack has unwound, preserving the close instead of dropping it. */
static void HciVendorCloseDeferred(void)
{
    /* Confirm the executor before arming the retry latch: a NULL processing
     * thread never sets it, so no reset path is needed and the window in
     * which a concurrent deferred close early-returned on the latch and lost
     * its close disappears. */
    Thread *thread = BTM_GetProcessingThread();
    if (thread == NULL) {
        LOG_ERROR("%{public}s: no processing thread, deferred close lost", __FUNCTION__);
        return;
    }
    if (g_hciVendorLifecycleLock != NULL) {
        MutexLock(g_hciVendorLifecycleLock);
    }
    if (g_hciVendorCloseRetryPending) {
        if (g_hciVendorLifecycleLock != NULL) {
            MutexUnlock(g_hciVendorLifecycleLock);
        }
        return;
    }
    g_hciVendorCloseRetryPending = true;
    if (g_hciVendorLifecycleLock != NULL) {
        MutexUnlock(g_hciVendorLifecycleLock);
    }
    ThreadPostTask(thread, HciVendorCloseRetryTask, NULL);
}

void HciVendorClose(void)
{
    /* Closing from inside a vendor callback must not wait/destroy (D-16). */
    if (g_hciVendorCallbackDepth > 0) {
        LOG_ERROR("%{public}s: defer close requested from callback", __FUNCTION__);
        HciVendorCloseDeferred();
        return;
    }
    if (g_hciVendorLifecycleLock == NULL) {
        HciLeVendorCapabilitiesDeinit();
        return;
    }

    /* Set the one-way barrier under the lifecycle lock: no new snapshot or
     * registration may start once closing is set. */
    MutexLock(g_hciVendorLifecycleLock);
    if (g_hciVendorClosing) {
        MutexUnlock(g_hciVendorLifecycleLock);
        return;
    }
    g_hciVendorClosing = true;
    MutexUnlock(g_hciVendorLifecycleLock);

    HciVendorClosed(); /* dispatches hciVendorClosed via a forced snapshot below */
    HciVendorWaitCallbacksIdle();

    /* Wait until no in-flight snapshot and no waiters remain before destroying
     * the event/list resources; bounded so a stuck callback cannot hang Close. */
    int64_t waitRemainingMs = HCI_VENDOR_CLOSE_WAIT_TIMEOUT_MS;
    while (waitRemainingMs > 0) {
        MutexLock(g_hciVendorLifecycleLock);
        bool safe = (g_hciVendorCallbackInFlight == 0 && g_hciVendorWaiters == 0);
        MutexUnlock(g_hciVendorLifecycleLock);
        if (safe) {
            break;
        }
        if (g_hciVendorIdleEvent != NULL) {
            EventWait(g_hciVendorIdleEvent, HCI_VENDOR_CLOSE_POLL_MS);
        }
        waitRemainingMs -= HCI_VENDOR_CLOSE_POLL_MS;
    }
    if (waitRemainingMs <= 0) {
        LOG_ERROR("%{public}s: close wait timed out after %{public}d ms, force cleanup",
            __FUNCTION__, HCI_VENDOR_CLOSE_WAIT_TIMEOUT_MS);
    }

    MutexLock(g_hciVendorLifecycleLock);
    if (g_hciVendorIdleEvent != NULL) {
        EventDelete(g_hciVendorIdleEvent);
        g_hciVendorIdleEvent = NULL;
    }
    if (g_hciVendorCallbackListLock != NULL) {
        MutexDelete(g_hciVendorCallbackListLock);
        g_hciVendorCallbackListLock = NULL;
    }
    if (g_hciVendorCallbackList != NULL) {
        ListDelete(g_hciVendorCallbackList);
        g_hciVendorCallbackList = NULL;
    }
    MutexUnlock(g_hciVendorLifecycleLock);

    HciLeVendorCapabilitiesDeinit();
}

int HCIVIF_RegisterVendorEventCallback(
    const HCIVendorEventCallback *callback, void *context)
{
    if (callback == NULL) {
        LOG_ERROR("%{public}s: callback is null", __FUNCTION__);
        return BT_BAD_PARAM;
    }

    if ((g_hciVendorCallbackList == NULL) || ((g_hciVendorCallbackListLock == NULL)) ||
        (g_hciVendorLifecycleLock == NULL)) {
        LOG_ERROR("%{public}s: hci vendor not ready", __FUNCTION__);
        return BT_BAD_STATUS;
    }

    MutexLock(g_hciVendorLifecycleLock);
    if (g_hciVendorClosing) {
        MutexUnlock(g_hciVendorLifecycleLock);
        LOG_ERROR("%{public}s: hci vendor closing", __FUNCTION__);
        return BT_BAD_STATUS;
    }
    MutexLock(g_hciVendorCallbackListLock);

    HCIVendorEventCallbackBlock *block = HCIVendorAllocCallbackBlock(callback, context);
    if (block == NULL) {
        MutexUnlock(g_hciVendorCallbackListLock);
        MutexUnlock(g_hciVendorLifecycleLock);
        return BT_NO_MEMORY;
    }
    ListAddLast(g_hciVendorCallbackList, block);
    MutexUnlock(g_hciVendorCallbackListLock);
    MutexUnlock(g_hciVendorLifecycleLock);

    return BT_SUCCESS;
}

int HCIVIF_DeregisterVendorEventCallback(const HCIVendorEventCallback *callback)
{
    if (callback == NULL) {
        return BT_BAD_PARAM;
    }

    if ((g_hciVendorCallbackList == NULL) || ((g_hciVendorCallbackListLock == NULL)) ||
        (g_hciVendorLifecycleLock == NULL)) {
        LOG_ERROR("%{public}s: hci vendor not ready", __FUNCTION__);
        return BT_BAD_STATUS;
    }

    /* Tombstoning is allowed during Close, but must be synchronized with the
     * list destruction. */
    MutexLock(g_hciVendorLifecycleLock);
    if (g_hciVendorCallbackList != NULL && g_hciVendorCallbackListLock != NULL) {
        MutexLock(g_hciVendorCallbackListLock);
        HCIVendorEventCallbackBlock *block = NULL;
        ListNode *node = ListGetFirstNode(g_hciVendorCallbackList);
        while (node != NULL) {
            block = ListGetNodeData(node);
            if (block != NULL && block->callbackRef == callback) {
                block->removed = true;
                ListRemoveNode(g_hciVendorCallbackList, block);
                break;
            }
            node = ListGetNextNode(node);
        }
        MutexUnlock(g_hciVendorCallbackListLock);
    }
    MutexUnlock(g_hciVendorLifecycleLock);

    HciVendorWaitCallbacksIdle();
    return BT_SUCCESS;
}

#ifdef BT_STACK_TEST
static HCIVIF_SendCmdHook g_sendCmdTestHook = NULL;

void HCIVIF_SetSendCmdHook(HCIVIF_SendCmdHook hook)
{
    g_sendCmdTestHook = hook;
}
#endif

int HCIVIF_SendCmd(uint16_t opCode, const void *param, size_t paramLength)
{
#ifdef BT_STACK_TEST
    if (g_sendCmdTestHook != NULL) {
        return g_sendCmdTestHook(opCode, param, paramLength);
    }
#endif

    HciCmd *cmd = HciAllocCmd(opCode, param, paramLength);
    return HciSendCmd(cmd);
}

NO_SANITIZE("cfi") void HciEventOnVendorCommandComplete(uint16_t opCode, const void *param, uint8_t paramLength)
{
    if (g_hciVendorCallbackListLock == NULL) {
        LOG_ERROR("g_hciVendorCallbackListLock is null");
        return;
    }

    size_t count = 0;
    HCIVendorEventCallbackBlock *snapshot = HciVendorSnapshotCallbacks(&count, false);
    g_hciVendorCallbackDepth++;
    for (size_t i = 0; i < count; i++) {
        if (snapshot[i].callback.hciCommandCompleteEvent != NULL) {
            snapshot[i].callback.hciCommandCompleteEvent(opCode, param, paramLength, snapshot[i].context);
        }
    }
    g_hciVendorCallbackDepth--;
    HciVendorFreeSnapshot(snapshot);
}

NO_SANITIZE("cfi") void HciEventOnVendorCommandFailed(uint16_t opCode, uint8_t status)
{
    if (g_hciVendorCallbackListLock == NULL) {
        LOG_ERROR("g_hciVendorCallbackListLock is null");
        return;
    }

    size_t count = 0;
    HCIVendorEventCallbackBlock *snapshot = HciVendorSnapshotCallbacks(&count, false);
    g_hciVendorCallbackDepth++;
    for (size_t i = 0; i < count; i++) {
        if (snapshot[i].callback.hciCommandFailedEvent != NULL) {
            snapshot[i].callback.hciCommandFailedEvent(opCode, status, snapshot[i].context);
        }
    }
    g_hciVendorCallbackDepth--;
    HciVendorFreeSnapshot(snapshot);
}

NO_SANITIZE("cfi") void HciEventOnVendorSpecificEvent(struct Packet *packet)
{
    if (g_hciVendorCallbackListLock == NULL) {
        LOG_ERROR("g_hciVendorCallbackListLock is null");
        return;
    }
    if (packet == NULL) {
        LOG_ERROR("HciEventOnVendorSpecificEvent: packet is null");
        return;
    }

    uint32_t payloadLength = PacketPayloadSize(packet);
    if (payloadLength == 0) {
        LOG_WARN("HciEventOnVendorSpecificEvent: empty payload");
        return;
    }

    Buffer *payloadBuffer = PacketContinuousPayload(packet);
    if (payloadBuffer == NULL) {
        LOG_WARN("HciEventOnVendorSpecificEvent: no payload buffer");
        return;
    }

    const uint8_t *payload = (const uint8_t *)BufferPtr(payloadBuffer);
    if (payload == NULL) {
        LOG_WARN("HciEventOnVendorSpecificEvent: payload pointer is null");
        return;
    }

    uint8_t subevent = payload[0];
    const void *eventPayload = (payloadLength > 1) ? (payload + 1) : NULL;
    if (payloadLength - 1 > UINT8_MAX) {
        LOG_WARN("HciEventOnVendorSpecificEvent: payload too long %{public}u, drop", payloadLength);
        return;
    }
    uint8_t eventPayloadLength = (payloadLength > 1) ? (uint8_t)(payloadLength - 1) : 0;

    size_t count = 0;
    HCIVendorEventCallbackBlock *snapshot = HciVendorSnapshotCallbacks(&count, false);
    g_hciVendorCallbackDepth++;
    for (size_t i = 0; i < count; i++) {
        if (snapshot[i].callback.hciVendorSpecificEvent != NULL) {
            snapshot[i].callback.hciVendorSpecificEvent(subevent, eventPayload, eventPayloadLength,
                snapshot[i].context);
        }
    }
    g_hciVendorCallbackDepth--;
    HciVendorFreeSnapshot(snapshot);
}
