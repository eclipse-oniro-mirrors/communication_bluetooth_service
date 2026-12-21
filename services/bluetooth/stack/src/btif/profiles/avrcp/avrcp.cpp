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

#include "btif/profiles/avrcp/avrcp.h"

#include "profile/avrcp/avrcp_channel.h"
#include "profile/avrcp/avrcp_ct_service.h"

namespace {
using bluetooth::avrcp::ct::AvrcpCtService;

bt_status_t AvrcpInit(btrc_ctrl_callbacks_t *callbacks)
{
    return AvrcpCtService::GetInstance().Init(callbacks);
}
bt_status_t AvrcpSendPassThroughCmd(const RawAddress &bdAddr, uint8_t keyCode, uint8_t keyState)
{
    return AvrcpCtService::GetInstance().SendPassThroughCmd(bdAddr, keyCode, keyState);
}
bt_status_t AvrcpSendGroupNavigationCmd(const RawAddress &bdAddr, uint8_t keyCode, uint8_t keyState)
{
    return AvrcpCtService::GetInstance().SendGroupNavigationCmd(bdAddr, keyCode, keyState);
}
bt_status_t AvrcpSetPlayerAppSettingCmd(const RawAddress &bdAddr, uint8_t numAttrib, uint8_t *attribIds,
    uint8_t *attribVals)
{
    return AvrcpCtService::GetInstance().SetPlayerAppSettingCmd(bdAddr, numAttrib, attribIds, attribVals);
}
bt_status_t AvrcpPlayItemCmd(const RawAddress &bdAddr, uint8_t scope, uint8_t *uid, uint16_t uidCounter)
{
    return AvrcpCtService::GetInstance().PlayItemCmd(bdAddr, scope, uid, uidCounter);
}
bt_status_t AvrcpGetCurrentMetadataCmd(const RawAddress &bdAddr)
{
    return AvrcpCtService::GetInstance().GetCurrentMetadataCmd(bdAddr);
}
bt_status_t AvrcpGetPlaybackStateCmd(const RawAddress &bdAddr)
{
    return AvrcpCtService::GetInstance().GetPlaybackStateCmd(bdAddr);
}
bt_status_t AvrcpGetNowPlayingListCmd(const RawAddress &bdAddr, uint32_t start, uint32_t end)
{
    return AvrcpCtService::GetInstance().GetNowPlayingListCmd(bdAddr, start, end);
}
bt_status_t AvrcpGetFolderListCmd(const RawAddress &bdAddr, uint32_t start, uint32_t end)
{
    return AvrcpCtService::GetInstance().GetFolderListCmd(bdAddr, start, end);
}
bt_status_t AvrcpGetPlayerListCmd(const RawAddress &bdAddr, uint32_t start, uint32_t end)
{
    return AvrcpCtService::GetInstance().GetPlayerListCmd(bdAddr, start, end);
}
bt_status_t AvrcpChangeFolderPathCmd(const RawAddress &bdAddr, uint8_t direction, uint8_t *uid)
{
    return AvrcpCtService::GetInstance().ChangeFolderPathCmd(bdAddr, direction, uid);
}
bt_status_t AvrcpSetBrowsedPlayerCmd(const RawAddress &bdAddr, uint16_t playerId)
{
    return AvrcpCtService::GetInstance().SetBrowsedPlayerCmd(bdAddr, playerId);
}
bt_status_t AvrcpSetAddressedPlayerCmd(const RawAddress &bdAddr, uint16_t playerId)
{
    return AvrcpCtService::GetInstance().SetAddressedPlayerCmd(bdAddr, playerId);
}
bt_status_t AvrcpSetVolumeRsp(const RawAddress &bdAddr, uint8_t absVol, uint8_t label)
{
    return AvrcpCtService::GetInstance().SetVolumeRsp(bdAddr, absVol, label);
}
bt_status_t AvrcpRegisterAbsVolRsp(const RawAddress &bdAddr, btrc_notification_type_t rspType, uint8_t absVol,
    uint8_t label)
{
    return AvrcpCtService::GetInstance().RegisterAbsVolRsp(bdAddr, rspType, absVol, label);
}
[[maybe_unused]] bt_status_t AvrcpSetAbsoluteVolumeCmd(const RawAddress &bdAddr, uint8_t absVol)
{
    return AvrcpCtService::GetInstance().SetAbsoluteVolume(bdAddr, absVol);
}
void AvrcpCleanup(void)
{
    AvrcpCtService::GetInstance().Cleanup();
}
}  // namespace

void BtifAvrcpTgPostTask(void (*task)(void *), void *context)
{
    if (task == nullptr) {
        return;
    }
    bluetooth::avrcp::AvrcpChannel::GetInstance().PostTask([task, context]() { task(context); });
}

uint8_t BtifAvrcpTgGetConnId(const RawAddress *addr)
{
    if (addr == nullptr) {
        return bluetooth::avrcp::AvrcpChannel::invalidConnId;
    }
    return bluetooth::avrcp::AvrcpChannel::GetInstance().GetConnIdByAddr(*addr);
}

const btrc_ctrl_interface_t g_avrcpInterface = {
    sizeof(btrc_ctrl_interface_t),
    AvrcpInit,
    AvrcpSendPassThroughCmd,
    AvrcpSendGroupNavigationCmd,
    AvrcpSetPlayerAppSettingCmd,
    AvrcpPlayItemCmd,
    AvrcpGetCurrentMetadataCmd,
    AvrcpGetPlaybackStateCmd,
    AvrcpGetNowPlayingListCmd,
    AvrcpGetFolderListCmd,
    AvrcpGetPlayerListCmd,
    AvrcpChangeFolderPathCmd,
    AvrcpSetBrowsedPlayerCmd,
    AvrcpSetAddressedPlayerCmd,
    AvrcpSetVolumeRsp,
    AvrcpRegisterAbsVolRsp,
    AvrcpCleanup,
};

extern "C" const btrc_ctrl_interface_t *btif_avrcp_get_interface(void)
{
    return &g_avrcpInterface;
}
