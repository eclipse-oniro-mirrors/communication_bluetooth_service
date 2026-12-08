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

#include "hci.h"
#include "hci/hci_tx_gate.h"

#include "btm/btm_thread.h"
#include "btstack.h"
#include "log.h"
#include "packet.h"
#include "platform/include/allocator.h"
#include "platform/include/event.h"
#include "platform/include/module.h"
#include "platform/include/queue.h"
#include "platform/include/reactor.h"
#include "platform/include/semaphore.h"
#include "platform/include/thread.h"

#include "acl/hci_acl.h"
#include "iso/hci_iso.h"
#include "cmd/hci_cmd.h"
#include "evt/hci_evt.h"
#include "hdi_client.h"
#include "hci_def.h"
#include "hci_failure.h"
#include "hci_internal.h"
#include "hci_vendor_if.h"

#include "securec.h"

#define HCI_TX_QUEUE_SIZE INT32_MAX
#define HCI_RX_QUEUE_SIZE INT32_MAX
#define HCI_WAIT_HDI_INIT_TIME 5000

static HdiCallbacks g_hdiCallbacks;

static Queue *g_hciCmdTxQueue = NULL;
static Queue *g_hciDataTxQueue = NULL;
static Queue *g_hciRxQueue = NULL;

static ReactorItem *g_hciCmdTxReactorItem = NULL;
static ReactorItem *g_hciDataTxReactorItem = NULL;
static ReactorItem *g_hciRxReactorItem = NULL;

static Mutex *g_hciTxLock = NULL;
static HciTxGate g_hciTxGate = { false, false };

static Semaphore *g_waitHdiInit;
static HdiStatus g_hdiInitStatus = HDI_STATUS_UNKNOWN;
static Mutex *g_hdiInitLock = NULL;

static HdiClient *g_hdiClient = NULL;

static bool g_transmissionCapture = false;
static void (*g_transmissionCallback)(uint8_t type, const uint8_t *data, uint16_t length) = NULL;

static Thread *g_hciTxThread = NULL;

// Function Declare
static void HciSendPacketCallback(void *param);
static void HciRecvPacketCallback(void *param);

static void HciFreePacket(void *packet)
{
    HciPacket *hciPacket = packet;
    if (hciPacket != NULL) {
        PacketFree(hciPacket->packet);
    }
    MEM_MALLOC.free(packet);
}

// g_hdiInitLock serializes publishing and taking g_waitHdiInit / g_hdiInitStatus:
// init and the HDI callback run on different threads.
static bool HciPublishWaitHdiInit(Semaphore *sem)
{
    if (g_hdiInitLock == NULL) {
        return false;
    }
    MutexLock(g_hdiInitLock);
    g_waitHdiInit = sem;
    MutexUnlock(g_hdiInitLock);
    return true;
}

static void HciPostWaitHdiInit()
{
    if (g_hdiInitLock == NULL) {
        return;
    }
    MutexLock(g_hdiInitLock);
    Semaphore *sem = g_waitHdiInit;
    if (sem != NULL) {
        SemaphorePost(sem);
    }
    MutexUnlock(g_hdiInitLock);
}

static void HciReleaseWaitHdiInit()
{
    Semaphore *sem = NULL;
    if (g_hdiInitLock == NULL) {
        return;
    }
    MutexLock(g_hdiInitLock);
    sem = g_waitHdiInit;
    g_waitHdiInit = NULL;
    MutexUnlock(g_hdiInitLock);
    if (sem != NULL) {
        SemaphoreDelete(sem);
    }
}

static void HciSetHdiInitStatus(HdiStatus status)
{
    if (g_hdiInitLock == NULL) {
        g_hdiInitStatus = status;
        return;
    }
    MutexLock(g_hdiInitLock);
    g_hdiInitStatus = status;
    MutexUnlock(g_hdiInitLock);
}

static HdiStatus HciGetHdiInitStatus()
{
    if (g_hdiInitLock == NULL) {
        return g_hdiInitStatus;
    }
    MutexLock(g_hdiInitLock);
    HdiStatus status = g_hdiInitStatus;
    MutexUnlock(g_hdiInitLock);
    return status;
}

static int HciInitQueue()
{
    int result = BT_SUCCESS;

    do {
        g_hciTxLock = MutexCreate();
        // Process-lifetime lock: a late HDI callback may still use it after HCI_Close.
        if (g_hdiInitLock == NULL) {
            g_hdiInitLock = MutexCreate();
        }
        g_hciCmdTxQueue = QueueCreate(HCI_TX_QUEUE_SIZE);
        g_hciDataTxQueue = QueueCreate(HCI_TX_QUEUE_SIZE);
        if (g_hciTxLock == NULL || g_hdiInitLock == NULL || g_hciCmdTxQueue == NULL ||
            g_hciDataTxQueue == NULL) {
            result = BT_OPERATION_FAILED;
            break;
        }
        Reactor *reactor = ThreadGetReactor(g_hciTxThread);
        g_hciCmdTxReactorItem =
            ReactorRegister(reactor, QueueGetDequeueFd(g_hciCmdTxQueue), NULL, HciSendPacketCallback, NULL);
        g_hciDataTxReactorItem =
            ReactorRegister(reactor, QueueGetDequeueFd(g_hciDataTxQueue), NULL, HciSendPacketCallback, NULL);
        if (g_hciCmdTxReactorItem == NULL || g_hciDataTxReactorItem == NULL) {
            result = BT_OPERATION_FAILED;
            break;
        }
        g_hciRxQueue = QueueCreate(HCI_RX_QUEUE_SIZE);
        if (g_hciRxQueue != NULL) {
            Reactor *rxReactor = ThreadGetReactor(BTM_GetProcessingThread());
            g_hciRxReactorItem =
                ReactorRegister(rxReactor, QueueGetDequeueFd(g_hciRxQueue), NULL, HciRecvPacketCallback, NULL);
        } else {
            result = BT_OPERATION_FAILED;
            break;
        }
    } while (0);

    return result;
}

NO_SANITIZE("cfi") static int HciInitHal()
{
    int result = BT_SUCCESS;

    HciSetHdiInitStatus(HDI_STATUS_UNKNOWN);
    Semaphore *waitHdiInit = SemaphoreCreate(0);
    if (waitHdiInit == NULL) {
        LOG_ERROR("HdiInited semaphore create failed");
        return BT_OPERATION_FAILED;
    }
    // Publish before HdiClientInit: the library may invoke the callback synchronously.
    if (!HciPublishWaitHdiInit(waitHdiInit)) {
        LOG_ERROR("HdiInited semaphore publish failed");
        SemaphoreDelete(waitHdiInit);
        return BT_OPERATION_FAILED;
    }
    int ret = HdiClientInit(g_hdiClient, &g_hdiCallbacks);
    if (ret == HDI_STATUS_SUCCESS) {
        if (SemaphoreWaitTimeout(waitHdiInit, HCI_WAIT_HDI_INIT_TIME) != 0) {
            LOG_ERROR("HdiInited wait timeout");
            HciSetHdiInitStatus(HDI_STATUS_TRANSPORT_ERROR);
            result = BT_OPERATION_FAILED;
        } else {
            HdiStatus initStatus = HciGetHdiInitStatus();
            if (initStatus != HDI_STATUS_SUCCESS) {
                LOG_ERROR("HdiInited failed: %{public}d", initStatus);
                result = BT_OPERATION_FAILED;
            }
        }
    } else {
        LOG_ERROR("hdiInit failed: %{public}d", ret);
        result = BT_OPERATION_FAILED;
    }
    HciReleaseWaitHdiInit();

    return result;
}

static void HciCloseQueue()
{
    if (g_hciCmdTxReactorItem != NULL) {
        ReactorUnregister(g_hciCmdTxReactorItem);
        g_hciCmdTxReactorItem = NULL;
    }
    if (g_hciDataTxReactorItem != NULL) {
        ReactorUnregister(g_hciDataTxReactorItem);
        g_hciDataTxReactorItem = NULL;
    }

    if (g_hciRxReactorItem != NULL) {
        ReactorUnregister(g_hciRxReactorItem);
        g_hciRxReactorItem = NULL;
    }

    if (g_hciCmdTxQueue != NULL) {
        QueueDelete(g_hciCmdTxQueue, HciFreePacket);
        g_hciCmdTxQueue = NULL;
    }

    if (g_hciDataTxQueue != NULL) {
        QueueDelete(g_hciDataTxQueue, HciFreePacket);
        g_hciDataTxQueue = NULL;
    }

    if (g_hciRxQueue != NULL) {
        QueueDelete(g_hciRxQueue, HciFreePacket);
        g_hciRxQueue = NULL;
    }

    if (g_hciTxLock != NULL) {
        MutexDelete(g_hciTxLock);
        g_hciTxLock = NULL;
    }
}

int HCI_Initialize()
{
    LOG_DEBUG("%{public}s start", __FUNCTION__);
    int result;
    HciTxGateReset(&g_hciTxGate);

    do {
        g_hdiClient = HdiClientCreate();
        if (g_hdiClient == NULL) {
            result = BT_OPERATION_FAILED;
            break;
        }

        HciInitFailure();
        HciInitCmd();
        HciInitEvent();
        HciInitAcl();
        HciInitIso();
        HciVendorInit();

        g_hciTxThread = ThreadCreate("HciTx");
        if (g_hciTxThread == NULL) {
            result = BT_OPERATION_FAILED;
            break;
        }

        result = HciInitQueue();
        if (result != BT_SUCCESS) {
            break;
        }

        result = HciInitHal();
    } while (0);

    if (result != BT_SUCCESS) {
        if (g_hdiClient != NULL) {
            HdiClientClose(g_hdiClient);
            HdiClientDestroy(g_hdiClient);
            g_hdiClient = NULL;
        }

        HciCloseQueue();

        if (g_hciTxThread != NULL) {
            ThreadDelete(g_hciTxThread);
            g_hciTxThread = NULL;
        }
    }
    LOG_DEBUG("%{public}s end", __FUNCTION__);
    return result;
}

static void CleanTxPacket()
{
    if (g_hciCmdTxQueue != NULL) {
        HciPacket *packet = QueueTryDequeue(g_hciCmdTxQueue);
        while (packet != NULL) {
            HciFreePacket(packet);
            packet = QueueTryDequeue(g_hciCmdTxQueue);
        }
    }
    if (g_hciDataTxQueue != NULL) {
        HciPacket *packet = QueueTryDequeue(g_hciDataTxQueue);
        while (packet != NULL) {
            HciFreePacket(packet);
            packet = QueueTryDequeue(g_hciDataTxQueue);
        }
    }
}

static void CleanRxPacket()
{
    if (g_hciRxQueue != NULL) {
        HciPacket *packet = QueueTryDequeue(g_hciRxQueue);
        while (packet != NULL) {
            HciFreePacket(packet);
            packet = QueueTryDequeue(g_hciRxQueue);
        }
    }
}

static void WaitRxTaskCompleteTask(void *context)
{
    Event *taskCompleteEvent = (Event *)context;
    if (taskCompleteEvent != NULL) {
        EventSet(taskCompleteEvent);
    }
}

static void WaitRxTaskComplete()
{
    const int taskTimeout = 1000;

    Event *taskCompleteEvent = EventCreate(true);
    if (taskCompleteEvent != NULL) {
        ThreadPostTask(BTM_GetProcessingThread(), WaitRxTaskCompleteTask, taskCompleteEvent);
        EventWait(taskCompleteEvent, taskTimeout);
        EventDelete(taskCompleteEvent);
    }
}

NO_SANITIZE("cfi") void HCI_Close()
{
    LOG_DEBUG("%{public}s start", __FUNCTION__);

    HciTxGateStop(&g_hciTxGate);
    CleanTxPacket();

    if (g_hciCmdTxReactorItem != NULL) {
        ReactorUnregister(g_hciCmdTxReactorItem);
        g_hciCmdTxReactorItem = NULL;
    }
    if (g_hciDataTxReactorItem != NULL) {
        ReactorUnregister(g_hciDataTxReactorItem);
        g_hciDataTxReactorItem = NULL;
    }

    if (g_hciTxThread != NULL) {
        ThreadDelete(g_hciTxThread);
        g_hciTxThread = NULL;
    }

    if (g_hdiClient != NULL) {
        HdiClientClose(g_hdiClient);
    }

    CleanRxPacket();

    if (g_hciRxReactorItem != NULL) {
        ReactorUnregister(g_hciRxReactorItem);
        g_hciRxReactorItem = NULL;
    }

    WaitRxTaskComplete();

    if (g_hciCmdTxQueue != NULL) {
        QueueDelete(g_hciCmdTxQueue, HciFreePacket);
        g_hciCmdTxQueue = NULL;
    }
    if (g_hciDataTxQueue != NULL) {
        QueueDelete(g_hciDataTxQueue, HciFreePacket);
        g_hciDataTxQueue = NULL;
    }
    if (g_hciTxLock != NULL) {
        MutexDelete(g_hciTxLock);
        g_hciTxLock = NULL;
    }

    if (g_hciRxQueue != NULL) {
        QueueDelete(g_hciRxQueue, HciFreePacket);
        g_hciRxQueue = NULL;
    }

    HciCloseCmd();
    HciCloseEvent();
    HciCloseAcl();
    HciCloseIso();
    HciCloseFailure();
    HciVendorClose();

    if (g_hdiClient != NULL) {
        HdiClientDestroy(g_hdiClient);
        g_hdiClient = NULL;
    }

    LOG_DEBUG("%{public}s end", __FUNCTION__);
}

static void HciOnHDIInited(HdiStatus status)
{
    HciSetHdiInitStatus(status);
    HciPostWaitHdiInit();
}

static void HciOnReceivedHciPacket(HdiPacketType type, const HdiPacket *btPacket)
{
    if (g_transmissionCapture && g_transmissionCallback != NULL) {
        uint8_t transType = (type == HDI_PACKET_EVENT) ? TRANSMISSON_TYPE_C2H_EVENT : TRANSMISSON_TYPE_C2H_DATA;
        g_transmissionCallback(transType, btPacket->data, btPacket->size);
    }

    HciPacket *hciPacket = MEM_MALLOC.alloc(sizeof(HciPacket));
    if (hciPacket != NULL) {
        switch (type) {
            case HDI_PACKET_ACL:
                hciPacket->type = C2H_ACLDATA;
                break;
            case HDI_PACKET_EVENT:
                hciPacket->type = C2H_EVENT;
                break;
            case HDI_PACKET_ISO:
                hciPacket->type = C2H_ISODATA;
                break;
            default:
                // Unsupported HCI RX packet type: drop it rather than enqueueing an
                // unclassified packet with an uninitialized type.
                LOG_WARN("unsupported HCI RX packet type=%{public}d", (int)type);
                MEM_MALLOC.free(hciPacket);
                return;
        }

        hciPacket->packet = PacketMalloc(0, 0, btPacket->size);
        PacketPayloadWrite(hciPacket->packet, btPacket->data, 0, btPacket->size);

        if (!QueueEnqueue(g_hciRxQueue, hciPacket)) {
            HciFreePacket(hciPacket);
        }
    }
}

static void HciTxSendPacket(HciPacket *packet)
{
    if (packet == NULL) {
        return;
    }
    if (g_hdiClient == NULL) {
        LOG_ERROR("HDI is invalid.");
        HciFreePacket(packet);
        return;
    }

    HdiPacket btPacket;
    btPacket.size = PacketSize(packet->packet);
    btPacket.data = MEM_MALLOC.alloc(btPacket.size);
    if (btPacket.data == NULL) {
        LOG_ERROR("Send packet alloc failed, size:%{public}d", btPacket.size);
        HciFreePacket(packet);
        return;
    }
    PacketRead(packet->packet, btPacket.data, 0, btPacket.size);

    int result;
    switch (packet->type) {
        case H2C_CMD:
            result = HdiClientSendPacket(g_hdiClient, HDI_PACKET_CMD, &btPacket);
            break;
        case H2C_ACLDATA:
            result = HdiClientSendPacket(g_hdiClient, HDI_PACKET_ACL, &btPacket);
            break;
        case H2C_SCODATA:
            result = HdiClientSendPacket(g_hdiClient, HDI_PACKET_SCO, &btPacket);
            break;
        case H2C_ISODATA:
            result = HdiClientSendPacket(g_hdiClient, HDI_PACKET_ISO, &btPacket);
            break;
        default:
            result = HDI_STATUS_UNKNOWN;
            break;
    }

    if (result != HDI_STATUS_SUCCESS) {
        LOG_ERROR("Send packet to HDI failed: %{public}d", result);
    } else if (g_transmissionCapture && g_transmissionCallback != NULL) {
        uint8_t type = (packet->type == H2C_CMD) ? TRANSMISSON_TYPE_H2C_CMD : TRANSMISSON_TYPE_H2C_DATA;
        g_transmissionCallback(type, btPacket.data, btPacket.size);
    }

    MEM_MALLOC.free(btPacket.data);
    HciFreePacket(packet);
}

// Single in-flight gate: exactly one HCI packet is sent through HDI at a time.
// Commands are drained before data so a burst of ACL/ISO traffic cannot delay
// control commands indefinitely.
static void HciTxTrySendNext()
{
    for (;;) {
        if (g_hciTxLock == NULL) {
            return;
        }

        HciPacket *packet = NULL;
        MutexLock(g_hciTxLock);
        if (!HciTxGateCanSend(&g_hciTxGate)) {
            MutexUnlock(g_hciTxLock);
            return;
        }
        packet = QueueTryDequeue(g_hciCmdTxQueue);
        if (packet == NULL) {
            packet = QueueTryDequeue(g_hciDataTxQueue);
        }
        if (packet == NULL) {
            MutexUnlock(g_hciTxLock);
            return;
        }
        (void)HciTxGateTryBegin(&g_hciTxGate);
        MutexUnlock(g_hciTxLock);

        HciTxSendPacket(packet);

        MutexLock(g_hciTxLock);
        HciTxGateComplete(&g_hciTxGate);
        MutexUnlock(g_hciTxLock);
    }
}

NO_SANITIZE("cfi") static void HciSendPacketCallback(void *param)
{
    (void)param;
    HciTxTrySendNext();
}

static void HciRecvPacketCallback(void *param)
{
    HciPacket *packet = QueueTryDequeue(g_hciRxQueue);
    if (packet != NULL) {
        switch (packet->type) {
            case C2H_ACLDATA:
                HciOnAclData(packet->packet);
                break;
            case C2H_EVENT:
                HciOnEvent(packet->packet);
                break;
            case C2H_ISODATA:
                HciOnIsoData(packet->packet);
                break;
            case C2H_SCODATA:
                // NOT IMPLETEMENTED
                break;
            default:
                break;
        }
        HciFreePacket(packet);
    }
}

void HciPushToTxQueue(HciPacket *packet)
{
    if (packet == NULL || g_hciTxLock == NULL || HciTxGateIsStopped(&g_hciTxGate)) {
        HciFreePacket(packet);
        return;
    }

    MutexLock(g_hciTxLock);
    Queue *queue = (packet->type == H2C_CMD) ? g_hciCmdTxQueue : g_hciDataTxQueue;
    bool enqueued = QueueTryEnqueue(queue, packet);
    MutexUnlock(g_hciTxLock);

    if (!enqueued) {
        HciPacketType type = packet->type;
        LOG_ERROR("HCI tx queue full, drop packet type:%{public}d", type);
        HciFreePacket(packet);
    }
}

int HCI_SetTransmissionCaptureCallback(void (*onTransmission)(uint8_t type, const uint8_t *data, uint16_t length))
{
    g_transmissionCallback = onTransmission;
    return BT_SUCCESS;
}

int HCI_EnableTransmissionCapture()
{
    g_transmissionCapture = true;
    return BT_SUCCESS;
}

int HCI_DisableTransmissionCapture()
{
    g_transmissionCapture = false;
    return BT_SUCCESS;
}

// Test seam: inject a raw HCI event packet through the exact production RX
// path (HciOnReceivedHciPacket - the same entry the HDI transport callback
// uses), so the event is parsed on the stack processing thread like a real
// controller event. Only meaningful when the stack is running; without the RX
// queue the event cannot be processed with production semantics, so the
// injection is rejected instead of taking a shortcut. See hci.h.
int HCI_InjectReceivedEvent(const uint8_t *data, uint16_t length)
{
    if (data == NULL || length == 0) {
        return BT_BAD_PARAM;
    }
    if (g_hciRxQueue == NULL) {
        return BT_OPERATION_FAILED;
    }

    HdiPacket packet = {
        .data = (uint8_t *)data,
        .size = length,
    };
    HciOnReceivedHciPacket(HDI_PACKET_EVENT, &packet);
    return BT_SUCCESS;
}

static HdiCallbacks g_hdiCallbacks = {
    .onInited = HciOnHDIInited,
    .onPacket = HciOnReceivedHciPacket,
};
