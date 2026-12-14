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

#include "hci_cmd.h"

#include <securec.h>
#include <time.h>

#include "btm/btm_thread.h"
#include "btstack.h"
#include "platform/include/alarm.h"
#include "platform/include/allocator.h"
#include "platform/include/bt_endian.h"
#include "platform/include/list.h"
#include "platform/include/mutex.h"
#include "platform/include/queue.h"

#include "hci/acl/hci_acl.h"
#include "hci/evt/hci_evt_cmd_complete.h"
#include "hci/hci.h"
#include "hci/hci_def.h"
#include "hci/hci_error.h"
#include "hci/hci_failure.h"
#include "hci/hci_internal.h"

#include "hci_cmd_failure.h"
#include "log.h"

#define MAX_QUEUE_SIZE 32

#define CMD_TIMEOUT (10 * 1000)

// A timed-out command's late answer stops being absorbable after this age: once the window
// is gone the answer is presumed lost, and keeping the entry would only swallow the answer
// of a NEWER command with the same opcode (the self-sustaining poison case).
#define TIMED_OUT_CMD_MAX_AGE_MS (2 * CMD_TIMEOUT)

// Monotonic time conversion factors for HciGetMonotonicMs (CLOCK_MONOTONIC in seconds).
#define HCI_MS_PER_SEC (1000)
#define HCI_NS_PER_MS (1000 * 1000)

typedef struct {
    uint16_t opCode;
    uint64_t timestampMs;
} HciTimedOutCmd;

#pragma pack(1)
typedef struct {
    uint16_t opCode;
    uint8_t parameterTotalLength;
} HciCmdHeader;
#pragma pack()

static uint8_t g_numberOfHciCmd = 1;
static Mutex *g_lockNumberOfHciCmd = NULL;

// Monotonic source of HciCmd generations (see HciCmd.generation). Written atomically:
// HciAllocCmd may be called from any business thread.
static uint32_t g_cmdGeneration = 0;

static Queue *g_cmdCache = NULL;

static List *g_processingCmds = NULL;
static Mutex *g_lockProcessingCmds = NULL;

// Commands whose CMD_TIMEOUT fired but whose answer may still arrive later. The HCI layer
// dispatches Command_Complete/Status by opcode only (no pending-command identity), so a late
// answer of a timed-out command would otherwise complete a NEWER command with the same opcode
// (silent wrong result). Each matching late answer consumes one entry here instead
// (see HciCmdOnCommandComplete / HciCmdOnCommandStatus). Entries carry the opcode plus a
// timestamp so aged-out entries (TIMED_OUT_CMD_MAX_AGE_MS) are pruned instead of poisoning
// the answers of later commands forever. The HciCmd itself is freed when the timeout
// dispatches the failure.
static List *g_timedOutCmds = NULL;

// Set at the start of HciCloseCmd, reset by HciInitCmd; checked by the timeout path (the alarm
// callback and the task on the Stack thread) so a command alarm that fires while the command
// layer is tearing down neither posts a task behind the teardown nor touches the deleted
// lock/lists. Atomic because the alarm thread reads it concurrently with the close write.
static bool g_hciCmdClosing = false;

// Function declare
static void HciFreeCmd(void *cmd);
static void HciFreeTimedOutCmd(void *data);
static void HciAddTimedOutCmd(uint16_t opCode);
static uint64_t HciGetMonotonicMs(void);

static int HciPendingCountLocked()
{
    return (g_processingCmds == NULL) ? 0 : (int)ListGetSize(g_processingCmds);
}

void HciInitCmd()
{
    __atomic_store_n(&g_hciCmdClosing, false, __ATOMIC_RELAXED);
    g_cmdCache = QueueCreate(MAX_QUEUE_SIZE);
    g_processingCmds = ListCreate(HciFreeCmd);
    g_timedOutCmds = ListCreate(HciFreeTimedOutCmd);

    g_numberOfHciCmd = 1;
    g_lockNumberOfHciCmd = MutexCreate();
    g_lockProcessingCmds = MutexCreate();
}

// Shutdown of the command layer. The lock is deleted before the lists so the caller must
// guarantee that no command completion / timeout task is still running (HCI_Close drains the
// RX task and shuts the upper modules down before reaching here); deleting the lock first is
// required because the list destructors below may free commands that reference it.
void HciCloseCmd()
{
    // Tear-down barrier for the command timeout path: from here on an alarm that fires must
    // neither post a timeout task (HciCmdOnCmdTimeout) nor run one against the deleted
    // lock/lists (HciCmdTimeoutTask). The commands still tracked here are freed by the
    // ListDelete below, which also cancels their alarms, so the dropped timeouts leak nothing.
    __atomic_store_n(&g_hciCmdClosing, true, __ATOMIC_RELAXED);

    if (g_lockProcessingCmds != NULL) {
        MutexDelete(g_lockProcessingCmds);
        g_lockProcessingCmds = NULL;
    }

    if (g_lockNumberOfHciCmd != NULL) {
        MutexDelete(g_lockNumberOfHciCmd);
        g_lockNumberOfHciCmd = NULL;
    }

    if (g_cmdCache != NULL) {
        QueueDelete(g_cmdCache, HciFreeCmd);
        g_cmdCache = NULL;
    }

    if (g_processingCmds != NULL) {
        ListDelete(g_processingCmds);
        g_processingCmds = NULL;
    }

    if (g_timedOutCmds != NULL) {
        ListDelete(g_timedOutCmds);
        g_timedOutCmds = NULL;
    }
}

static int HciCmdPushToTxQueue(HciCmd *cmd)
{
    int result = BT_SUCCESS;
    HciPacket *hciPacket = MEM_MALLOC.alloc(sizeof(HciPacket));
    if (hciPacket != NULL) {
        hciPacket->type = H2C_CMD;
        hciPacket->packet = cmd->packet;
        cmd->packet = NULL;
        HciPushToTxQueue(hciPacket);
    } else {
        result = BT_NO_MEMORY;
    }
    return result;
}

// Timeout path for one sent command. The failure dispatch below is deliberately outside the
// param guard: HciAllocCmd stores param == NULL for a command sent without one, so guarding
// the dispatch silently dropped the failure row of every parameterless Command_Complete
// command (32 of the 37 such commands predate the guard, so this was a long-standing hole
// rather than a new one). The row contract already requires tolerating a NULL param, and the
// dispatch must run before param is freed, so the guard now covers the free alone. The global
// fan-out below is unconditional and does not consume param.
static void HciCmdTimeoutTask(void *context)
{
    HciCmd *pCmd = NULL;
    uint16_t opCode = 0;
    void *param = NULL;
    uint64_t elapsedMs = 0;
    int pendingAfter = 0;

    // The alarm carries the numeric generation of the command that timed out, never the
    // HciCmd pointer: a command freed by a late answer may be reallocated at the same
    // address (malloc reuse), which would make a stale timeout task match the NEWER
    // command, steal its param and record its opcode as timed out (ABA). The generation
    // is unique per allocation, so a stale task either finds no matching command or
    // cannot collide with a reallocated one.
    uint32_t generation = (uint32_t)(uintptr_t)context;

    if (__atomic_load_n(&g_hciCmdClosing, __ATOMIC_RELAXED)) {
        // HCI_Close is tearing the command layer down: a task posted before the close (the
        // alarm thread never posts one after it, see HciCmdOnCmdTimeout) must not touch the
        // deleted lock or lists. The command it would have timed out is freed by the
        // ListDelete in HciCloseCmd, so nothing leaks here.
        return;
    }

    MutexLock(g_lockProcessingCmds);
    ListNode *node = ListGetFirstNode(g_processingCmds);
    while (node != NULL) {
        pCmd = ListGetNodeData(node);
        if (pCmd->generation == generation) {
            opCode = pCmd->opCode;
            // steal the param and record the opcode before the command is freed: the late
            // answer (if any) must be recognizable in HciCmdOnCommandComplete/Status so it is
            // absorbed instead of completing a newer command with the same opcode
            param = pCmd->param;
            pCmd->param = NULL;
            elapsedMs = HciGetMonotonicMs() - pCmd->sentMs;
            AlarmCancel(pCmd->alarm);
            ListRemoveNode(g_processingCmds, pCmd);
            pendingAfter = HciPendingCountLocked();
            // A bogus 0x0000 opcode must not pollute the absorb list or reach the dispatch
            // below: record it only for a real opcode; the early return releases the param.
            if (opCode != 0) {
                HciAddTimedOutCmd(opCode);
            }
            break;
        } else {
            pCmd = NULL;
        }
        node = ListGetNextNode(node);
    }
    MutexUnlock(g_lockProcessingCmds);

    if (opCode == 0) {
        if (param != NULL) {
            MEM_MALLOC.free(param);
        }
        return;
    }

    LOG_WARN("HCI CMD timeout opcode=0x%{public}04x gen=%{public}u elapsedMs=%{public}u pending=%{public}d",
        opCode, generation, (unsigned int)elapsedMs, pendingAfter);

    // A timed-out command reaches its failure row with or without a param (rows tolerate
    // NULL, see the HciCmdOnFailedFunc contract); dispatch must precede the free below.
    HciOnCmdFailed(opCode, HCI_TIMEOUT, param);

    if (param != NULL) {
        MEM_MALLOC.free(param);
    }

    HciOnCmdTimeout();
    // The timed-out command no longer occupies the single HCI command slot.
    HciSetNumberOfHciCmd(1);
}

static void HciCmdOnCmdTimeout(void *parameter)
{
    if (__atomic_load_n(&g_hciCmdClosing, __ATOMIC_RELAXED)) {
        // HCI_Close in progress: do not post a timeout task behind the teardown. The command
        // is freed by the ListDelete in HciCloseCmd (which cancels its alarm), and the task
        // itself re-checks the flag on the Stack thread as a second line of defense.
        return;
    }
    Thread *thread = BTM_GetProcessingThread();
    if (thread != NULL) {
        ThreadPostTask(thread, HciCmdTimeoutTask, parameter);
    }
}

// Track before transmit: this is the one ordering the command layer rests on. Answers are
// dispatched by opcode against g_processingCmds (HciCmdOnCommandComplete / HciCmdOnCommandStatus)
// and the timeout alarm is the only failure escape for a Controller that never answers, so a
// command that reaches the wire without both has its answer dropped and its caller is never told
// it failed. Taking both first makes "transmitted implies tracked" a property of the code order
// instead of something a failure path has to restore afterwards.
// Returns the failure and leaves @p cmd untracked and owned by the caller when the alarm cannot be
// armed or the entry cannot be added. A missing alarm is refused rather than tolerated: sending
// without the escape is exactly what leaves a lost answer hanging its caller forever.
static int HciCmdTrack(HciCmd *cmd)
{
    int result = BT_SUCCESS;

    MutexLock(g_lockProcessingCmds);
    cmd->sentMs = HciGetMonotonicMs();
    // The alarm goes first on purpose: if it cannot be armed, nothing has been added yet and the
    // refusal needs no rollback.
    if (cmd->alarm == NULL || AlarmSet(cmd->alarm, CMD_TIMEOUT, HciCmdOnCmdTimeout,
            (void *)(uintptr_t)cmd->generation) != 0) {
        // AlarmCreate may already have failed in HciAllocCmd, so the handle is checked too.
        LOG_WARN("HCI CMD track failed opcode=0x%{public}04x gen=%{public}u reason=alarm pending=%{public}d",
            cmd->opCode, cmd->generation, HciPendingCountLocked());
        result = BT_OPERATION_FAILED;
    } else if (!ListAddLast(g_processingCmds, cmd)) {
        // Without the entry the answer would find no pending match and be dropped.
        AlarmCancel(cmd->alarm);
        LOG_WARN("HCI CMD track failed opcode=0x%{public}04x gen=%{public}u reason=list pending=%{public}d",
            cmd->opCode, cmd->generation, HciPendingCountLocked());
        result = BT_NO_MEMORY;
    } else {
        LOG_INFO("HCI CMD tracked opcode=0x%{public}04x gen=%{public}u pending=%{public}d timeoutMs=%{public}d",
            cmd->opCode, cmd->generation, HciPendingCountLocked(), CMD_TIMEOUT);
    }
    MutexUnlock(g_lockProcessingCmds);

    return result;
}

// Undo HciCmdTrack on a path where the packet never left the host. The removal runs the list's
// data destructor (HciFreeCmd), so @p cmd is freed here and must not be touched afterwards - which
// is what keeps the ownership contract of HciSendCmd intact on its failure path too.
static void HciCmdUntrack(HciCmd *cmd)
{
    MutexLock(g_lockProcessingCmds);
    ListRemoveNode(g_processingCmds, cmd);
    MutexUnlock(g_lockProcessingCmds);
}

// Sends one cached command: HciCmdTrack first, then the push, and only a command that came through
// both consumes an outstanding-command credit. On any failure @p cmd is freed and no credit is
// consumed, so the caller's loop re-reads the same count and moves on to the next cached command -
// the same accounting a push failure always had.
static void HciCmdStartCachedCmd(HciCmd *cmd)
{
    if (HciCmdTrack(cmd) != BT_SUCCESS) {
        HciFreeCmd(cmd);
        return;
    }
    if (HciCmdPushToTxQueue(cmd) != BT_SUCCESS) {
        HciCmdUntrack(cmd);
        return;
    }
    g_numberOfHciCmd--;
    LOG_INFO("HCI CMD tx cached opcode=0x%{public}04x gen=%{public}u credit=%{public}u",
        cmd->opCode, cmd->generation, g_numberOfHciCmd);
}

void HciSetNumberOfHciCmd(uint8_t numberOfHciCmd)
{
    (void)numberOfHciCmd;
    MutexLock(g_lockNumberOfHciCmd);

    // Commands are strictly one-at-a-time: the Controller's advertised credits
    // are intentionally ignored. A response releases exactly one slot, which
    // sends at most one cached command.
    if (g_numberOfHciCmd == 0) {
        g_numberOfHciCmd = 1;
        HciCmd *cmd = QueueTryDequeue(g_cmdCache);
        if (cmd != NULL) {
            HciCmdStartCachedCmd(cmd);
        }
    }

    MutexUnlock(g_lockNumberOfHciCmd);
}

static Packet *HciCreateCmdPacket(uint16_t opCode)
{
    Packet *packet = PacketMalloc(sizeof(HciCmdHeader), 0, 0);
    Buffer *headerBuffer = PacketHead(packet);
    HciCmdHeader *header = (HciCmdHeader *)BufferPtr(headerBuffer);
    if (header != NULL) {
        header->opCode = opCode;
        header->parameterTotalLength = 0;
    }

    return packet;
}

static Packet *HciCreateCmdPacketWithParam(uint16_t opCode, const void *param, uint8_t paramLength)
{
    Packet *packet = PacketMalloc(sizeof(HciCmdHeader), 0, paramLength);
    Buffer *headerBuffer = PacketHead(packet);
    HciCmdHeader *header = (HciCmdHeader *)BufferPtr(headerBuffer);
    if (header != NULL) {
        header->opCode = opCode;
        header->parameterTotalLength = paramLength;
    }
    PacketPayloadWrite(packet, param, 0, paramLength);
    return packet;
}

HciCmd *HciAllocCmd(uint16_t opCode, const void *param, size_t paramLength)
{
    HciCmd *cmd = MEM_MALLOC.alloc(sizeof(HciCmd));
    if (cmd != NULL) {
        cmd->opCode = opCode;
        cmd->generation = __atomic_fetch_add(&g_cmdGeneration, 1, __ATOMIC_RELAXED) + 1;
        if (param != NULL && paramLength > 0) {
            cmd->param = MEM_MALLOC.alloc(paramLength);
            if (cmd->param != NULL) {
                (void)memcpy_s(cmd->param, paramLength, param, paramLength);
            }
            cmd->packet = HciCreateCmdPacketWithParam(opCode, param, paramLength);
        } else {
            cmd->packet = HciCreateCmdPacket(opCode);
            cmd->param = NULL;
        }
        cmd->alarm = AlarmCreate(NULL, false);
    }
    return cmd;
}

static void HciFreeCmd(void *cmd)
{
    HciCmd *hciCmd = (HciCmd *)cmd;
    if (hciCmd != NULL) {
        if (hciCmd->alarm != NULL) {
            AlarmCancel(hciCmd->alarm);
            AlarmDelete(hciCmd->alarm);
            hciCmd->alarm = NULL;
        }
        if (hciCmd->param != NULL) {
            MEM_MALLOC.free(hciCmd->param);
            hciCmd->param = NULL;
        }
        if (hciCmd->packet != NULL) {
            PacketFree(hciCmd->packet);
            hciCmd->packet = NULL;
        }
        MEM_MALLOC.free(cmd);
    }
}

static uint64_t HciGetMonotonicMs(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * HCI_MS_PER_SEC + (uint64_t)ts.tv_nsec / HCI_NS_PER_MS;
}

static void HciFreeTimedOutCmd(void *data)
{
    MEM_MALLOC.free(data);
}

// Records that a command of @p opCode timed out so a late answer of it can be absorbed
// instead of completing a newer command with the same opcode. The timestamp enables
// HciAbsorbTimedOutResponse to prune entries whose window has expired.
static void HciAddTimedOutCmd(uint16_t opCode)
{
    HciTimedOutCmd *entry = MEM_MALLOC.alloc(sizeof(HciTimedOutCmd));
    if (entry == NULL) {
        // Without an entry the late answer would complete a newer command with the same
        // opcode - the exact hazard the entry exists to prevent. Nothing else to do here.
        LOG_WARN("HciAddTimedOutCmd: alloc entry failed, opcode 0x%04x not tracked", opCode);
        return;
    }
    entry->opCode = opCode;
    entry->timestampMs = HciGetMonotonicMs();
    if (!ListAddLast(g_timedOutCmds, entry)) {
        // OOM: without the entry the late answer would complete a newer command with the
        // same opcode - the exact hazard the entry exists to prevent (same degradation as
        // the alloc failure above). Free the entry instead of leaking it.
        LOG_WARN("HciAddTimedOutCmd: list insert failed, opcode 0x%04x not tracked", opCode);
        MEM_MALLOC.free(entry);
        return;
    }
}

// Ownership contract: HciSendCmd takes ownership of @p cmd regardless of whether
// it returns BT_SUCCESS or an error. The caller must not access or free @p cmd
// after this call.
// The command is tracked before the packet can leave the host (HciCmdTrack), so an error returned
// here means the command was never transmitted: no error is ever reported for a command that the
// Controller received and will answer. A command the cache takes returns BT_SUCCESS, as it always
// did - it is sent later by HciCmdStartCachedCmd, which tracks it the same way.
// A command the cache cannot take returns BT_NO_MEMORY. The cache is not a side door around the
// "an error means it never went out" rule: a command it dropped would sit in no queue, hold no
// timeout and never reach a completion handler, so nothing would ever report it - while the caller
// was told BT_SUCCESS. The blocking form is not an option either, because this runs under
// g_lockNumberOfHciCmd, the same lock HciSetNumberOfHciCmd needs to drain the cache.
int HciSendCmd(HciCmd *cmd)
{
    int result = BT_SUCCESS;

    MutexLock(g_lockNumberOfHciCmd);

    if (g_numberOfHciCmd == 0) {
        // The reporting form, not the void one: a command the cache cannot take would
        // vanish untracked and untimed-out, with the caller told BT_SUCCESS.
        bool cached = QueueTryEnqueue(g_cmdCache, cmd);
        MutexUnlock(g_lockNumberOfHciCmd);
        if (!cached) {
            HciFreeCmd(cmd);
            return BT_NO_MEMORY;
        }
        return BT_SUCCESS;
    }

    result = HciCmdTrack(cmd);
    if (result != BT_SUCCESS) {
        // Never tracked, never transmitted: @p cmd is still ours to free.
        HciFreeCmd(cmd);
    } else {
        result = HciCmdPushToTxQueue(cmd);
        if (result != BT_SUCCESS) {
            // The packet never left: drop the tracking (which frees @p cmd) and give the
            // outstanding-command slot back, because nothing went out to consume it.
            HciCmdUntrack(cmd);
        } else {
            g_numberOfHciCmd--;
            LOG_INFO("HCI CMD tx opcode=0x%{public}04x gen=%{public}u credit=%{public}u",
                cmd->opCode, cmd->generation, g_numberOfHciCmd);
        }
    }

    MutexUnlock(g_lockNumberOfHciCmd);

    return result;
}

/*
 * Absorbs the answer of a command that already timed out: consumes one matching entry of
 * g_timedOutCmds and returns true, so the caller drops the answer instead of dispatching it.
 * Must be called with g_lockProcessingCmds held.
 *
 * Fallback identity rule: the HCI layer dispatches Command_Complete/Status by opcode only and
 * the completion payload does not carry a pending-command identity, so the timed-out command
 * cannot be told apart from a newer command of the same opcode. Trade-off (kept deliberately):
 * the answer is absorbed only when NO pending command of the same opcode is tracked - then it
 * can only be the timed-out command's own late answer. When a same-opcode command is pending,
 * the answer is presumed to belong to it and is dispatched; a genuinely delayed late answer
 * then completes the newer command with stale data (bounded, one-shot), but the alternative -
 * unconditionally swallowing the first same-opcode answer after a timeout - would also swallow
 * the newer command's legitimate answer, and because every swallowed answer re-adds a timeout
 * entry the poison would self-sustain indefinitely. Entries older than
 * TIMED_OUT_CMD_MAX_AGE_MS are pruned here so a lost answer cannot poison later commands
 * forever.
 */
static bool HciAbsorbTimedOutResponse(uint16_t opCode)
{
    uint64_t nowMs = HciGetMonotonicMs();

    // Prune entries whose absorb window has expired: their late answer is presumed lost and
    // must no longer be absorbed (it would be the answer of a newer command anyway).
    ListNode *node = ListGetFirstNode(g_timedOutCmds);
    while (node != NULL) {
        ListNode *next = ListGetNextNode(node);
        HciTimedOutCmd *entry = ListGetNodeData(node);
        if (entry != NULL && nowMs - entry->timestampMs > TIMED_OUT_CMD_MAX_AGE_MS) {
            ListRemoveNode(g_timedOutCmds, entry);
        }
        node = next;
    }

    // A pending command of the same opcode means the answer belongs to it: do not absorb.
    ListNode *pendingNode = ListGetFirstNode(g_processingCmds);
    while (pendingNode != NULL) {
        HciCmd *pCmd = ListGetNodeData(pendingNode);
        if (pCmd != NULL && pCmd->opCode == opCode) {
            return false;
        }
        pendingNode = ListGetNextNode(pendingNode);
    }

    node = ListGetFirstNode(g_timedOutCmds);
    while (node != NULL) {
        HciTimedOutCmd *entry = ListGetNodeData(node);
        if (entry != NULL && entry->opCode == opCode) {
            ListRemoveNode(g_timedOutCmds, entry);
            return true;
        }
        node = ListGetNextNode(node);
    }
    return false;
}

// false when the Status is the late answer of a timed-out command or matches no pending
// command: the caller (HciEventOnCommandStatusEvent) then skips the commandStatus fan-out,
// mirroring the Command_Complete interception (HciCmdOnCommandComplete)
bool HciCmdOnCommandStatus(uint16_t opCode, uint8_t status)
{
    HciCmd *cmd = NULL;
    uint64_t elapsedMs = 0;
    uint32_t cmdGeneration = 0;
    int pendingBefore = 0;

    MutexLock(g_lockProcessingCmds);
    pendingBefore = HciPendingCountLocked();

    if (HciAbsorbTimedOutResponse(opCode)) {
        LOG_WARN("HCI Command_Status stale absorbed opcode=0x%{public}04x status=0x%{public}02x pending=%{public}d",
            opCode, status, pendingBefore);
        MutexUnlock(g_lockProcessingCmds);
        return false;
    }

    ListNode *node = ListGetFirstNode(g_processingCmds);
    while (node != NULL) {
        cmd = ListGetNodeData(node);
        if (cmd != NULL) {
            if (opCode == cmd->opCode) {
                break;
            }
            cmd = NULL;
        }

        node = ListGetNextNode(node);
    }

    void *param = NULL;

    if (cmd != NULL) {
        elapsedMs = HciGetMonotonicMs() - cmd->sentMs;
        cmdGeneration = cmd->generation;
        AlarmCancel(cmd->alarm);

        param = cmd->param;
        cmd->param = NULL;

        ListRemoveNode(g_processingCmds, cmd);
    }

    MutexUnlock(g_lockProcessingCmds);

    if (cmd == NULL) {
        // No pending command of this opcode and nothing absorbed: the Status does not belong
        // to any tracked command (e.g. the late answer of a timed-out command whose entry was
        // already aged out). Drop it from the fan-out like the Command_Complete path does.
        LOG_WARN("HCI Command_Status opcode: 0x%{public}04x has no pending command, dropped pending=%{public}d",
            opCode, pendingBefore);
        return false;
    }

    LOG_INFO("HCI Command_Status opcode=0x%{public}04x status=0x%{public}02x "
        "gen=%{public}u elapsedMs=%{public}u pending=%{public}d",
        opCode, status, cmdGeneration, (unsigned int)elapsedMs, pendingBefore - 1);

    HciSetNumberOfHciCmd(1);

    if (opCode == HCI_DISCONNECT && status == HCI_SUCCESS && param != NULL) {
        HciDisconnectParam *discParam = (HciDisconnectParam *)param;
        HciAclOnDisconnectStatus(discParam->connectionHandle);
    }

    if (status != HCI_SUCCESS) {
        HciOnCmdFailed(opCode, status, param);
    }

    if (param != NULL) {
        MEM_MALLOC.free(param);
        param = NULL;
    }
    return true;
}

// Outcome categories for the caller's log line; see hci_cmd.h. Besides the late-answer,
// no-pending and empty-body cases, a Complete is also consumed here when the opcode has no
// registered handler: with a failing Status it is a controller event-form violation (the command
// has no Command_Complete form, e.g. Vol 4 Part E 7.8.12, and only Command_Status shall be
// sent), reported through the failure row with the embedded Status; with a success Status the
// command stays pending per spec (7.8.12: until the connection event arrives) and the Complete
// is dropped with a warning.
HciCcHandleResult HciCmdOnCommandComplete(uint16_t opCode, uint8_t status, uint8_t returnParametersLength)
{
    HciCmd *cmd = NULL;
    bool malformed = (returnParametersLength == 0);
    uint64_t elapsedMs = 0;
    uint32_t cmdGeneration = 0;
    int pendingBefore = 0;
    bool formViolation = false;
    bool hasHandler = true;

    MutexLock(g_lockProcessingCmds);
    pendingBefore = HciPendingCountLocked();

    if (HciAbsorbTimedOutResponse(opCode)) {
        LOG_WARN("HCI Command_Complete stale absorbed opcode=0x%{public}04x pending=%{public}d",
            opCode, pendingBefore);
        MutexUnlock(g_lockProcessingCmds);
        return HCI_CC_RESULT_DROPPED;
    }

    ListNode *node = ListGetFirstNode(g_processingCmds);
    while (node != NULL) {
        cmd = ListGetNodeData(node);
        if (cmd != NULL) {
            if (opCode == cmd->opCode) {
                break;
            }
            cmd = NULL;
        }

        node = ListGetNextNode(node);
    }

    void *param = NULL;

    if (cmd != NULL) {
        elapsedMs = HciGetMonotonicMs() - cmd->sentMs;
        cmdGeneration = cmd->generation;
        AlarmCancel(cmd->alarm);
        hasHandler = HciEvtHasCommandCompleteHandler(opCode);
        formViolation = !malformed && !hasHandler && (status != HCI_SUCCESS);
        if (malformed || formViolation) {
            // The removal below runs HciFreeCmd, which would free the block the failure row
            // needs: take it off first, exactly as the timeout path does.
            param = cmd->param;
            cmd->param = NULL;
        }
        ListRemoveNode(g_processingCmds, cmd);
    }

    MutexUnlock(g_lockProcessingCmds);
    if (cmd == NULL) {
        // No pending command of this opcode and nothing absorbed: the Complete does not
        // belong to any tracked command (e.g. the late answer of a timed-out command whose
        // entry was already aged out, or an unexpected event). Dropping it keeps a stale
        // answer from reaching the upper layers; every command sent through HciSendCmd is
        // tracked in g_processingCmds, so a legitimate answer always has a pending match.
        LOG_WARN("HCI Command_Complete opcode: 0x%{public}04x has no pending command, dropped pending=%{public}d",
            opCode, pendingBefore);
        return HCI_CC_RESULT_DROPPED;
    }

    LOG_INFO("HCI Command_Complete opcode=0x%{public}04x gen=%{public}u "
        "elapsedMs=%{public}u pending=%{public}d malformed=%{public}d",
        opCode, cmdGeneration, (unsigned int)elapsedMs, pendingBefore - 1, malformed ? 1 : 0);

    HciSetNumberOfHciCmd(1);
    if (malformed) {
        // No Status was returned to dispatch, so report the malformed Complete through the
        // failure row; param is NULL only when the command was sent without one.
        HciOnCmdFailed(opCode, HCI_MALFORMED_EVENT, param);
        if (param != NULL) {
            MEM_MALLOC.free(param);
        }
        return HCI_CC_RESULT_DROPPED;
    }
    if (formViolation) {
        // Failing Complete for a command whose spec defines no Complete form (7.8.12: the
        // Controller sends Command_Status instead): the embedded Status is what the Status
        // event would have carried (7.7.15), so report it through the failure row.
        LOG_WARN("CC form violation: opcode=0x%{public}04x status=0x%{public}02x routed to failure",
            opCode, status);
        HciOnCmdFailed(opCode, status, param);
        if (param != NULL) {
            MEM_MALLOC.free(param);
        }
        return HCI_CC_RESULT_FORM_VIOLATION;
    }
    if (!hasHandler) {
        // Success-status Complete for a no-handler opcode: per 7.8.12 the command remains
        // pending until its terminal event; nothing to dispatch to a NULL handler row.
        LOG_WARN("CC success but no Complete handler: opcode=0x%{public}04x, dropped", opCode);
        return HCI_CC_RESULT_DROPPED;
    }
    return HCI_CC_RESULT_DISPATCHED;
}
