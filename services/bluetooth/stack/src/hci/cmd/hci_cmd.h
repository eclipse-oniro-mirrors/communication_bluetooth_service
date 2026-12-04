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

#ifndef HCI_CMD_H
#define HCI_CMD_H

#include <stdint.h>

#include "packet.h"
#include "platform/include/alarm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t opCode;
    void *param;
    Packet *packet;
    Alarm *alarm;
    // Monotonic generation assigned at allocation: the timeout alarm carries this number
    // (never the HciCmd pointer), so a stale timeout task cannot collide with a newer
    // command reallocated at the same address (malloc reuse, ABA).
    uint32_t generation;
    // Monotonic timestamp set when the command enters the pending table. Used for latency
    // and timeout diagnostics; zero means the command has not been tracked yet.
    uint64_t sentMs;
} HciCmd;

void HciInitCmd();
void HciCloseCmd();

void HciSetNumberOfHciCmd(uint8_t numberOfHciCmd);

// Outcome of HciCmdOnCommandComplete, reported back to the event entry so its log line can
// distinguish a controller event-form violation from an ordinary drop.
typedef enum {
    HCI_CC_RESULT_DISPATCHED = 0,      // matched a pending command; dispatch to upper layers
    HCI_CC_RESULT_DROPPED,             // late/timed-out answer, no pending command, empty body,
                                       // or success-status Complete for a no-handler opcode
    HCI_CC_RESULT_FORM_VIOLATION,      // failing Complete for an opcode that has no Complete
                                       // form (handled through the failure row, not dispatched)
} HciCcHandleResult;

// status is the Complete's first return parameter byte (Vol 4 Part E 7.7.14), 0xFF when the
// body is empty. returnParametersLength is the Complete event's return parameter length.
// Results other than HCI_CC_RESULT_DISPATCHED must not be dispatched to the upper layers:
// DROPPED covers the late answer of a timed-out command of the same opcode, no pending command
// of this opcode, returnParametersLength 0 (an empty body is a Controller violation, Vol 4
// Part E 4.5: the Status shall always be returned, reported through the failure row), and a
// success-status Complete for an opcode with no handler. FORM_VIOLATION covers a failing
// Complete for an opcode whose spec defines no Command_Complete form (e.g. LE Create
// Connection, Vol 4 Part E 7.8.12): the embedded Status is routed to the failure row instead.
HciCcHandleResult HciCmdOnCommandComplete(uint16_t opCode, uint8_t status, uint8_t returnParametersLength);
bool HciCmdOnCommandStatus(uint16_t opCode, uint8_t status);

HciCmd *HciAllocCmd(uint16_t opCode, const void *param, size_t paramLength);
int HciSendCmd(HciCmd *cmd);

#ifdef __cplusplus
}
#endif

#endif