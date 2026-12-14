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

#include "hci_evt_cmd_complete.h"

#include <string.h>

#include "platform/include/allocator.h"
#include "platform/include/list.h"
#include "platform/include/mutex.h"

#include "hci/cmd/hci_cmd.h"
#include "hci/hci.h"
#include "hci/hci_def.h"

#include "hci_evt_controller_baseband_cmd_complete.h"
#include "hci_evt_info_params_cmd_complete.h"
#include "hci_evt_le_cmd_complete.h"
#include "hci_evt_link_ctrl_cmd_complete.h"
#include "hci_evt_link_policy_cmd_complete.h"
#include "hci_evt_status_params_cmd_complete.h"
#include "hci_vendor_if.h"

#include "log.h"

// Whether any module owns a Command_Complete handler for opCode. Commands whose spec defines
// no Command_Complete form (e.g. LE Create Connection, Vol 4 Part E 7.8.12) have no handler;
// a Complete arriving for them is a controller event-form violation, see hci_cmd.c.
bool HciEvtHasCommandCompleteHandler(uint16_t opCode)
{
    switch (GET_OGF(opCode)) {
        case HCI_COMMAND_OGF_LINK_CONTROL:
            return HciEventOnLinkControlHasCompleteHandler(opCode);
        case HCI_COMMAND_OGF_LINK_POLICY:
            return HciEventOnLinkPolicyHasCompleteHandler(opCode);
        case HCI_COMMAND_OGF_CONTTOLLER_AND_BASEBAND:
            return HciEventOnControllerBasebandHasCompleteHandler(opCode);
        case HCI_COMMAND_OGF_INFORMATIONAL_PARAMETERS:
            return HciEventOnInformationalParametersHasCompleteHandler(opCode);
        case HCI_COMMAND_OGF_STATUS_PARAMETERS:
            return HciEventOnStatusParametersHasCompleteHandler(opCode);
        case HCI_COMMAND_OGF_LE_CONTROLLER:
            return HciEventOnLeHasCompleteHandler(opCode);
        case HCI_COMMAND_OGF_VENDOR_SPECIFIC:
            // Vendor Completes go through the single unified vendor entry.
            return true;
        default:
            return false;
    }
}

void HciEventOnCommandCompleteEvent(Packet *packet)
{
    Buffer *payloadBuffer = PacketContinuousPayload(packet);
    if (payloadBuffer == NULL) {
        return;
    }

    if (BufferGetSize(payloadBuffer) < sizeof(HciCommandCompleteEventParam)) {
        return;
    }

    HciCommandCompleteEventParam *param = (HciCommandCompleteEventParam *)BufferPtr(payloadBuffer);
    if (param == NULL) {
        return;
    }
    uint8_t returnParametersLength = BufferGetSize(payloadBuffer) - sizeof(HciCommandCompleteEventParam);
    // The first return parameter byte is the command status (Vol 4 Part E 7.7.14); absent only
    // on an empty body, which the tracking layer reports as a malformed Complete.
    uint8_t completeStatus =
        (returnParametersLength > 0) ? *((uint8_t *)param + sizeof(HciCommandCompleteEventParam)) : 0xFF;
    HciCcHandleResult result = HciCmdOnCommandComplete(param->commandOpcode, completeStatus, returnParametersLength);
    if (result == HCI_CC_RESULT_FORM_VIOLATION) {
        LOG_WARN("CommandComplete form violation handled as command failure: "
                 "opcode=0x%{public}04x status=0x%{public}02x",
            param->commandOpcode, completeStatus);
        return;
    }
    // DROPPED: late answer of a timed-out command, no pending command of this opcode, empty
    // body, or a success-status Complete for an opcode that has no Complete handler.
    if (result != HCI_CC_RESULT_DISPATCHED) {
        LOG_WARN("CommandComplete dropped (late/unmatched) opcode=0x%{public}04x status=0x%{public}02x",
            param->commandOpcode, completeStatus);
        return;
    }

    const void *returnParameters = (uint8_t *)param + sizeof(HciCommandCompleteEventParam);

    switch (GET_OGF(param->commandOpcode)) {
        case HCI_COMMAND_OGF_LINK_CONTROL:
            HciEventOnLinkControlCommandComplete(param->commandOpcode, returnParameters, returnParametersLength);
            break;
        case HCI_COMMAND_OGF_LINK_POLICY:
            HciEventOnLinkPolicyCommandComplete(param->commandOpcode, returnParameters, returnParametersLength);
            break;
        case HCI_COMMAND_OGF_CONTTOLLER_AND_BASEBAND:
            HciEventOnControllerBasebandCommandComplete(param->commandOpcode, returnParameters, returnParametersLength);
            break;
        case HCI_COMMAND_OGF_INFORMATIONAL_PARAMETERS:
            HciEventOnInformationalParametersCommandComplete(
                param->commandOpcode, returnParameters, returnParametersLength);
            break;
        case HCI_COMMAND_OGF_STATUS_PARAMETERS:
            HciEventOnStatusParametersCommandComplete(param->commandOpcode, returnParameters, returnParametersLength);
            break;
        case HCI_COMMAND_OGF_LE_CONTROLLER:
            HciEventOnLeCommandComplete(param->commandOpcode, returnParameters, returnParametersLength);
            break;
        case HCI_COMMAND_OGF_VENDOR_SPECIFIC:
            HciEventOnVendorCommandComplete(param->commandOpcode, returnParameters, returnParametersLength);
            break;
        default:
            break;
    }
}
