/*
 * Copyright (C) 2026 Huawei Device Co., Ltd.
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

#include "hfp_ag_gap_client.h"

#include "hfp_ag_defines.h"

namespace OHOS {
namespace bluetooth {
int HfpAgGapClient::RegisterServiceSecurity(const BtAddr &address, uint8_t scn)
{
    GapSecChannel secChan {scn};
    securityInfo_.direction = OUTGOING;
    securityInfo_.protocolId = SEC_PROTOCOL_RFCOMM;
    securityInfo_.channelId = secChan;
    securityInfo_.serviceId = HFP_AG;

    /* The outgoing RFCOMM channel has to be opened on an encrypted link: the
     * peer rejects the multiplexer connection request on a link it does not
     * consider encrypted. The encryption of the link is therefore requested
     * here (GAP_SEC_OUT_ENCRYPTION), and GAP turns it into
     * HCI_Set_Connection_Encryption when the link is not marked as encrypted
     * yet.
     *
     * Do not drop the OUT_ENCRYPTION flag: a link that was authenticated with
     * a legacy link key is not encrypted automatically, and the RFCOMM
     * multiplexer would then be opened in the clear. A peer that rejects the
     * encryption request tears the ACL down with reason 0x05 (PIN or Key
     * Missing); the request has to be sent at a moment when the peer has
     * already committed the link key of the fresh bond, see
     * ClassicAdapter::ScheduleConnectAfterPaired. */
    int ret = GAPIF_RegisterServiceSecurity(&address,
        &securityInfo_,
        GAP_SEC_IN_ENCRYPTION | GAP_SEC_IN_AUTHENTICATION | GAP_SEC_OUT_ENCRYPTION | GAP_SEC_OUT_AUTHENTICATION);
    HFP_AG_RETURN_IF_FAIL(ret);
    return BT_SUCCESS;
}

int HfpAgGapClient::DeregisterServiceSecurity(const BtAddr &address) const
{
    int ret = GAPIF_DeregisterServiceSecurity(&address, &securityInfo_);
    HFP_AG_RETURN_IF_FAIL(ret);
    return BT_SUCCESS;
}

bool HfpAgGapClient::IsSecurityInfoEmpty() const
{
    return securityInfo_.direction == 0 &&
           securityInfo_.serviceId == 0 &&
           securityInfo_.protocolId == 0 &&
           securityInfo_.channelId.l2capPsm == 0;
}
}  // namespace bluetooth
}  // namespace OHOS