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

#include "a2dp_avdtp.h"
#include <chrono>
#include <cstring>
#include <functional>
#include <map>
#include "a2dp_profile.h"
#include "a2dp_profile_peer.h"
#include "a2dp_stack_env.h"
#include "log.h"
#include "log_util.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {
namespace {
struct AvdtpParseArgs {
    uint16_t h;
    const BtAddr &a;
    uint8_t r;
    A2dpAvdtMsg &m;
    const AvdtCtrlData &d;
};

uint8_t HandleCodecConfigNotReady(const std::shared_ptr<A2dpProfilePeer> &peer, const uint8_t retryCmd,
                                  const char *cmdName, const uint8_t retryEvt)
{
    const uint8_t retryCount = peer->IncGetCapRetry();
    if (retryCount > A2DP_GET_CAP_RETRY_MAX) {
        LOG_ERROR("[A2dpAvdtp]%{public}s codec config still not ready after %{public}u retries, abort\n",
            __func__, static_cast<unsigned>(retryCount));
        peer->ResetGetCapRetry();
        return EVT_TIME_OUT;
    }

    LOG_ERROR("[A2dpAvdtp]%{public}s codec config not ready, retry %{public}s(%{public}u/%{public}d)\n",
        __func__, cmdName, static_cast<unsigned>(retryCount), A2DP_GET_CAP_RETRY_MAX);
    peer->SetCurrentCmd(retryCmd);
    peer->SetSignalingTimer(A2DP_ACCEPT_SIGNALLING_TIMEOUT_MS, false);

    return retryEvt;
}
} // namespace
const int MEDIA_CATEGORY = 7;
const int CATEGORY_NOT_SUPPORTED = 0x29;
const int CATEGORY_NO_MEANING = 0x00;
A2dpAvdtp::A2dpAvdtp(const uint8_t role)
{
    peerRole_ = role;
}

uint16_t A2dpAvdtp::RegisterAvdtp(AvdtRegisterParam &rcb)
{
    rcb.ctrlCallback = ProcAvdtpEvent;

    AVDT_Register(&rcb);

    return A2DP_SUCCESS;
}

uint16_t A2dpAvdtp::CreateStream(const BtAddr &addr, const uint8_t codecIndex, uint16_t &handle)
{
    uint16_t ret = AVDT_CreateStream(&addr, &handle, codecIndex);
    return ret;
}

uint16_t A2dpAvdtp::RegisterLocalSEP(AvdtStreamConfig cfg[], const uint8_t number) const
{
    LOG_INFO("[A2dpAvdtp] %{public}s number(%u)\n", __func__, number);

    uint16_t ret = AVDT_RegisterLocalSEP(cfg, number);
    return ret;
}

uint16_t A2dpAvdtp::ConnectReq(const BtAddr &addr) const
{
    uint16_t ret = AVDT_ConnectReq(&addr, peerRole_);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to call AVDT_ConnectReq() \n", __func__);
    } else {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to call AVDT_ConnectReq() \n", __func__);
    }

    return ret;
}

uint16_t A2dpAvdtp::DisconnectReq(const BtAddr &addr)
{
    uint16_t ret = AVDT_DisconnectReq(&addr);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to call AVDT_DisconnectReq() \n", __func__);
    } else {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to AVDT_DisconnectReq() \n", __func__);
    }

    return ret;
}

uint16_t A2dpAvdtp::DiscoverReq(const BtAddr &addr, const uint8_t maxNum, uint8_t &label)
{
    uint16_t ret = AVDT_DiscoverReq(&addr, maxNum, &label);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to call AVDT_DiscoverReq() \n", __func__);
    } else {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to AVDT_DiscoverReq() \n", __func__);
    }

    return ret;
}

uint16_t A2dpAvdtp::GetCapabilityReq(const BtAddr &addr, const uint8_t seid, uint8_t &label)
{
    LOG_INFO("[A2dpAvdtp] %{public}s  acpseid(%u)\n", __func__, seid);

    uint16_t ret = AVDT_GetCapReq(&addr, seid, &label);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to call AVDT_GetCapReq() \n", __func__);
    } else {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to GetCapabilityReq() \n", __func__);
    }

    return ret;
}

uint16_t A2dpAvdtp::GetAllCapabilityReq(const BtAddr &addr, const uint8_t seid, uint8_t &label)
{
    LOG_INFO("[A2dpAvdtp] %{public}s  acpseid(%u)\n", __func__, seid);

    uint16_t ret = AVDT_GetAllCapReq(&addr, seid, &label);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to call AVDT_GetAllCapReq() \n", __func__);
    } else {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to GetAllCapabilityReq() \n", __func__);
    }

    return ret;
}

uint16_t A2dpAvdtp::SetConfigureReq(const BtAddr &addr, const uint16_t handle, const uint8_t seid,
                                    const AvdtSepConfig &cfg, uint8_t &label)
{
    LOG_INFO("[A2dpAvdtp] %{public}s\n", __func__);
    for (int i = 0; i < A2DP_CODEC_SIZE; i++) {
        LOG_INFO("[A2dpAvdtp]%{public}s Data[0x:%x]\n", __func__, cfg.codecInfo[i]);
    }
    AvdtSepConfig cfgCopy = cfg;
    uint16_t ret = AVDT_SetConfigReq(handle, seid, &cfgCopy, &label);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to call AVDT_SetConfigReq() \n", __func__);
    } else {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to SetConfigureReq() \n", __func__);
    }

    return ret;
}

uint16_t A2dpAvdtp::SetConfigureRsp(const uint16_t handle, const uint8_t label, const AvdtCategory category)
{
    LOG_INFO("[A2dpAvdtp] %{public}s handle[%u] label[%u]\n", __func__, handle, label);

    uint16_t ret = AVDT_SetConfigRsp(handle, label, category);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to call AVDT_SetConfigRsp() \n", __func__);
    } else {
        LOG_INFO("[A2dpAvdtp] %{public}s Failed to AVDT_SetConfigRsp() \n", __func__);
    }

    return ret;
}

uint16_t A2dpAvdtp::ReconfigureRsp(const uint16_t handle, const uint8_t label, const AvdtCategory category)
{
    LOG_INFO("[A2dpAvdtp] %{public}s handle[%u] label[%u]\n", __func__, handle, label);

    uint16_t ret = AVDT_ReconfigRsp(handle, label, category);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to call AVDT_ReconfigRsp() \n", __func__);
    } else {
        LOG_INFO("[A2dpAvdtp] %{public}s Failed to AVDT_ReconfigRsp() \n", __func__);
    }

    return ret;
}

uint16_t A2dpAvdtp::WriteStream(uint16_t handle, Packet *pkt, uint32_t timeStamp, uint8_t payloadType, uint16_t marker)
{
    uint16_t ret = AVDT_WriteReq(handle, pkt, timeStamp, payloadType, marker);
    if (ret != A2DP_SUCCESS) {
        LOG_ERROR("[A2dpAvdtp] %{public}s WriteReq failed ret[%u] handle[%u] payload[0x%{public}x]", __func__, ret,
            handle, payloadType);
    }
    return ret;
}

uint16_t A2dpAvdtp::OpenReq(const uint16_t handle, uint8_t &label)
{
    uint16_t ret = AVDT_OpenReq(handle, &label);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to call AVDT_OpenReq() \n", __func__);
    } else {
        LOG_INFO("[A2dpAvdtp] %{public}s Failed to AVDT_OpenReq() \n", __func__);
    }

    return ret;
}

uint16_t A2dpAvdtp::DelayReq(const uint16_t handle, uint8_t &label, uint16_t delayValue)
{
    uint16_t ret = AVDT_DelayReq(handle, &label, delayValue);
    return ret;
}

uint16_t A2dpAvdtp::CloseReq(const uint16_t handle)
{
    LOG_INFO("[A2dpAvdtp] %{public}s handle(%u)\n", __func__, handle);

    uint16_t ret = AVDT_CloseReq(handle);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to call AVDT_CloseReq() \n", __func__);
    } else {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to CloseReq() \n", __func__);
    }

    return ret;
}

uint16_t A2dpAvdtp::CloseRsp(const uint16_t handle, const uint8_t label, const uint8_t errCode)
{
    uint16_t ret = AVDT_CloseRsp(handle, label, errCode);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to call AVDT_CloseRsp() \n", __func__);
    } else {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to CloseRsp() \n", __func__);
    }

    return ret;
}

uint16_t A2dpAvdtp::AbortReq(const uint16_t handle, uint8_t &label)
{
    uint16_t ret = AVDT_AbortReq(handle, &label);
    return ret;
}

uint16_t A2dpAvdtp::SuspendReq(const uint16_t handle, uint8_t &label)
{
    LOG_INFO("[A2dpAvdtp] %{public}s handle(%u)\n", __func__, handle);

    uint16_t handles[] = {handle};
    uint16_t ret = AVDT_SuspendReq(handles, A2DP_STREAM_HANDLES_NUMBER, &label);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to call AVDT_SuspendReq() \n", __func__);
    } else {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to AVDT_SuspendReq() \n", __func__);
    }

    return ret;
}

uint16_t A2dpAvdtp::OpenRsp(const uint16_t handle, uint8_t label, uint8_t errCode)
{
    uint16_t ret = AVDT_OpenRsp(handle, label, errCode);
    LOG_INFO("[AvdtDiag] OpenRsp handle(%{public}u) label(%{public}u) err(%{public}u) ret(%{public}u)",
        handle, label, errCode, ret);
    return ret;
}

uint16_t A2dpAvdtp::StartReq(const uint16_t handle, uint8_t &label)
{
    LOG_INFO("[A2dpAvdtp] %{public}s handle[%u]\n", __func__, handle);

    uint16_t handles[] = {handle};
    uint16_t ret = AVDT_StartReq(handles, A2DP_STREAM_HANDLES_NUMBER, &label);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to call AVDT_StartReq() \n", __func__);
    } else {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to AVDT_StartReq() \n", __func__);
    }

    return ret;
}

uint16_t A2dpAvdtp::SuspendRsp(const uint16_t handle, const uint8_t label, const uint16_t errHandle,
                               const uint8_t errCode)
{
    LOG_INFO("[A2dpAvdtp] %{public}s handle[%u]\n", __func__, handle);

    uint16_t ret = AVDT_SuspendRsp(handle, label, errHandle, errCode);
    return ret;
}

uint16_t A2dpAvdtp::StartRsp(const uint16_t handle, const uint8_t label, const uint16_t errHandle,
                             const uint8_t errCode)
{
    LOG_INFO("[A2dpAvdtp] %{public}s handle[%u]\n", __func__, handle);

    uint16_t ret = AVDT_StartRsp(handle, label, errHandle, errCode);
    return ret;
}

uint16_t A2dpAvdtp::ReconfigureReq(const uint16_t handle, const AvdtSepConfig &cfg, uint8_t &label)
{
    AvdtSepConfig cfgCopy = cfg;
    uint16_t ret = AVDT_ReconfigReq(handle, &cfgCopy, &label);
    if (ret == A2DP_SUCCESS) {
        LOG_DEBUG("[A2dpAvdtp] %{public}s Success to AVDT_ReconfigReq() \n", __func__);
    } else {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to AVDT_ReconfigReq() \n", __func__);
    }

    return ret;
}

void A2dpAvdtp::ProcAvdtpEvent(uint16_t handle, const BtAddr *bdAddr, uint8_t event, const AvdtCtrlData *data,
                               uint8_t role)
{
    LOG_INFO("[A2dpAvdtp]%{public}s role[%u], event[%u] handle[%u] ", __func__, role, event, handle);

    if (bdAddr == nullptr) {
        LOG_ERROR("[A2dpAvdtp]%{public}s null bdAddr, event(%u) dropped\n", __func__, event);
        return;
    }

    std::unique_ptr<A2dpAvdtMsg> msg = std::make_unique<A2dpAvdtMsg>();
    msg->handle = handle;
    msg->event = event;
    msg->role = role;
    if (data != nullptr) {
        int cpyRet = memcpy_s(&msg->a2dpMsg.msg, sizeof(AvdtCtrlData), data, sizeof(AvdtCtrlData));
        if (cpyRet != 0) {
            LOG_ERROR("[A2dpAvdtp] %{public}s memcpy_s failed ret(%d)\n", __func__, cpyRet);
        }
    } else {
        if (memset_s(&msg->a2dpMsg.msg, sizeof(AvdtCtrlData), 0, sizeof(AvdtCtrlData)) != EOK) {
            LOG_ERROR("[gavdp] memset_s failed");
        }
    }

    utility::Message msgData(A2DP_AVDTP_EVT, (int)A2DP_SUCCESS, msg.release());
    SwitchThreadToA2dpService(role, *bdAddr, msgData);
}

void A2dpAvdtp::SwitchThreadToA2dpService(uint8_t role, BtAddr bdAddr, utility::Message msgData)
{
    auto dispatcher = A2dpStackGetDispatcher();
    if (dispatcher == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s dispatcher is not ready\n", __func__);
        delete static_cast<A2dpAvdtMsg *>(msgData.arg2_);
        return;
    }
    A2dpAvdtMsg *msg = static_cast<A2dpAvdtMsg *>(msgData.arg2_);
    bool posted = dispatcher->PostTask([bdAddr, msg]() {
        A2dpProfile *profile = GetProfileInstance(msg->role);
        if (profile == nullptr || profile->FindPeerByAddress(bdAddr) == nullptr) {
            uint8_t otherRole = (msg->role == A2DP_ROLE_SOURCE) ? A2DP_ROLE_SINK : A2DP_ROLE_SOURCE;
            A2dpProfile *other = GetProfileInstance(otherRole);
            if (other != nullptr && other->FindPeerByAddress(bdAddr) != nullptr) {
                char diag[112] = {0};
                (void)snprintf_s(diag, sizeof(diag), sizeof(diag) - 1, "role fix %u->%u evt=%u handle=%u",
                    msg->role, otherRole, msg->event, msg->handle);
                LOG_WARN("[A2dpRouteDiag] %{public}s", diag);
                msg->role = otherRole;
                profile = other;
            }
        }
        if (profile == nullptr) {
            LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance\n", __func__);
            delete msg;
            return;
        }
        utility::Message data(A2DP_AVDTP_EVT, (int)A2DP_SUCCESS, msg);
        profile->ProcessAvdtpCallback(bdAddr, data);
        delete msg;
    });
    if (!posted) {
        LOG_ERROR("[A2dpAvdtp] %{public}s post task failed, drop event(%u) handle(%u)\n", __func__, msg->event,
            msg->handle);
        delete msg;
    }
}

uint8_t A2dpAvdtp::ParseAvdtpDisconnectInd(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                           A2dpAvdtMsg &msg)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    peer->StopSignalingTimer();

    msg.a2dpMsg.stream.addr = bdAddr;
    msg.a2dpMsg.stream.handle = handle;

    return EVT_DISCONNECT_IND;
}

uint8_t A2dpAvdtp::ParseAvdtpConfigureInd(const uint16_t handle, const BtAddr bdAddr, const AvdtCtrlData &data,
                                          const uint8_t role, A2dpAvdtMsg &msg)
{
    LOG_INFO("[A2dpAvdtp] %{public}s role(%u)\n", __func__, role);

    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    if (peer->GetInitSide()) {
        LOG_INFO("[A2dpAvdtp] %{public}s it's initSide, reject the AVDT_CONFIG_IND_EVT \n", __func__);
        AvdtCategory category = {.errCode = AVDT_ERR_BAD_STATE, .category = CATEGORY_NO_MEANING};
        SetConfigureRsp(handle, data.configInd.hdr.label, category);
        return EVT_PARSE_NONE;
    }

    msg.a2dpMsg.configRsp.addr = bdAddr;
    msg.a2dpMsg.configRsp.handle = handle;
    msg.a2dpMsg.configRsp.label = data.configInd.hdr.label;
    if (memcpy_s(msg.a2dpMsg.configRsp.codecInfo, A2DP_CODEC_SIZE, data.configInd.cfg.codecInfo,
        A2DP_CODEC_SIZE) != EOK) {
        LOG_ERROR("[gavdp] memcpy_s failed");
    }
    msg.a2dpMsg.configRsp.role = role;

    peer->SetCurrentCmd(EVT_SETCONFIG_IND);
    peer->SetStreamHandle(handle);
    peer->UpdatePeerMtu(data.configInd.hdr.mtu);
    if (role == A2DP_ROLE_SOURCE) {
        peer->SetInitSide(false);
        peer->SetIntSeid(handle);
        peer->SetAcpSeid(data.configInd.acpSeid);
        peer->SetPeerCapInfo(handle, peer->GetAcpSeid(), data.configInd.cfg, role);
    }

    return EVT_SETCONFIG_IND;
}

bool A2dpAvdtp::ApplyReconfigureCodec(const std::shared_ptr<A2dpProfilePeer> &peer, const uint8_t role,
                                      const uint8_t *codecInfo, uint8_t *resultConfig)
{
    if (role == A2DP_ROLE_SINK) {
        if (!peer->GetCodecConfigure()->SetPeerSourceCodecCapabilities(codecInfo)) {
            LOG_ERROR("[A2dpAvdtp] %{public}s Failed to SetPeerSourceCodecCapabilities()\n", __func__);
            return false;
        }
        return peer->GetCodecConfigure()->SetSinkCodecConfig(codecInfo, resultConfig);
    }
    if (!peer->GetCodecConfigure()->SetPeerSinkCodecCapabilities(codecInfo)) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to SetPeerSinkCodecCapabilities()\n", __func__);
        return false;
    }
    return peer->GetCodecConfigure()->SetCodecConfig(codecInfo, resultConfig);
}

uint8_t A2dpAvdtp::ParseAvdtpReconfigureInd(const uint16_t handle, const BtAddr bdAddr, const AvdtCtrlData &data,
                                            const uint8_t role, A2dpAvdtMsg &msg)
{
    bool ret = false;
    uint8_t resultConfig[A2DP_CODEC_SIZE];
    if (memset_s(resultConfig, A2DP_CODEC_SIZE, 0, A2DP_CODEC_SIZE) != EOK) {
        LOG_ERROR("[gavdp] memset_s failed");
    }
    uint8_t *pResultConfig = &resultConfig[0];
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    if (peer->GetInitSide()) {
        LOG_INFO("[A2dpAvdtp] %{public}s it's initSide, reject the AVDT_RECONFIG_IND_EVT \n", __func__);
        AvdtCategory category = {.errCode = AVDT_ERR_BAD_STATE, .category = CATEGORY_NO_MEANING};
        ReconfigureRsp(handle, data.reconfigInd.hdr.label, category);
        return EVT_PARSE_NONE;
    }

    peer->StopSignalingTimer();
    msg.a2dpMsg.configRsp.addr = bdAddr;
    msg.a2dpMsg.configRsp.handle = handle;
    msg.a2dpMsg.configRsp.label = data.reconfigInd.hdr.label;
    uint8_t codecInfo[A2DP_CODEC_SIZE] = {0};
    if (memcpy_s(codecInfo, A2DP_CODEC_SIZE, data.reconfigInd.cfg.codecInfo, A2DP_CODEC_SIZE) != EOK) {
        LOG_ERROR("[gavdp] memcpy_s failed");
        return EVT_PARSE_NONE;
    }
    ret = ApplyReconfigureCodec(peer, role, codecInfo, pResultConfig);
    LOG_INFO("[A2dpAvdtp] %{public}s SetCodecConfig[%{public}d]\n", __func__, ret);

    if (ret) {
        msg.a2dpMsg.configRsp.category.errCode = AVDT_SUCCESS;
    } else {
        msg.a2dpMsg.configRsp.category.category = MEDIA_CATEGORY;
        msg.a2dpMsg.configRsp.category.errCode = CATEGORY_NOT_SUPPORTED;
    }
    peer->SetCurrentCmd(EVT_RECONFIG_IND);

    return EVT_RECONFIG_IND;
}

uint8_t A2dpAvdtp::ParseAvdtpOpenInd(const uint16_t handle, const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    peer->StopSignalingTimer();
    peer->SetStreamHandle(handle);
    msg.a2dpMsg.stream.addr = bdAddr;
    msg.a2dpMsg.stream.handle = handle;

    return EVT_OPEN_IND;
}

uint8_t A2dpAvdtp::ParseAvdtpCloseInd(const uint16_t handle, const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg,
                                      const AvdtCtrlData &data)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> profilePeer = profile->FindPeerByAddress(bdAddr);
    if (profilePeer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    msg.a2dpMsg.stream.addr = bdAddr;
    msg.a2dpMsg.stream.handle = handle;
    msg.a2dpMsg.stream.label = data.closeInd.label;

    profilePeer->SetStreamHandle(handle);
    profilePeer->StopSignalingTimer();
    profilePeer->SetCurrentCmd(EVT_CLOSE_IND);
    profilePeer->SetSignalingTimer(A2DP_ACCEPT_CLOSING_SIGNALLING_TIMEOUT_MS, false);

    return EVT_CLOSE_IND;
}

uint8_t A2dpAvdtp::ParseAvdtpCloseChannelInd(const BtAddr bdAddr, const uint16_t handle, const uint8_t role,
                                             A2dpAvdtMsg &msg)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    peer->StopSignalingTimer();
    msg.a2dpMsg.stream.addr = bdAddr;

    return EVT_CLOSE_TRANS_IND;
}

uint8_t A2dpAvdtp::ParseAvdtpStartInd(const uint16_t handle, const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg,
                                      const AvdtCtrlData &data)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    msg.a2dpMsg.stream.addr = bdAddr;
    msg.a2dpMsg.stream.handle = handle;
    msg.a2dpMsg.stream.label = data.startInd.label;

    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    peer->UpdatePeerEdr((uint8_t)data.startInd.mtu);
    return EVT_START_IND;
}

uint8_t A2dpAvdtp::ParseAvdtpSuspendInd(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                        A2dpAvdtMsg &msg, const AvdtCtrlData &data)
{
    LOG_INFO("[A2dpAvdtp] %{public}s role(%u)\n", __func__, role);

    msg.a2dpMsg.stream.addr = bdAddr;
    msg.a2dpMsg.stream.handle = handle;
    msg.a2dpMsg.stream.label = data.suspendInd.label;

    return EVT_SUSPEND_IND;
}

uint8_t A2dpAvdtp::ParseAvdtpDelayReportInd(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                            A2dpAvdtMsg &msg, const AvdtCtrlData &data)
{
    LOG_INFO("[A2dpAvdtp] %{public}s role(%{public}u), delay(%{public}d)\n", __func__, role, data.delayRptInd.delay);

    msg.a2dpMsg.delayReportInfo.addr = bdAddr;
    msg.a2dpMsg.delayReportInfo.handle = handle;
    msg.a2dpMsg.delayReportInfo.delayValue = data.delayRptInd.delay;

    return EVT_DELAY_IND;
}

uint8_t A2dpAvdtp::ParseAvdtpConnectCFM(const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg,
                                        const AvdtCtrlData &data)
{
    LOG_INFO("[A2dpAvdtp] %{public}s errcode(%u)\n", __func__, data.connectCfm.errCode);

    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindOrCreatePeer(bdAddr, role);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    if (data.connectCfm.errCode) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Peer reject the connect req!!\n", __func__);
        peer->SetInitSide(false);
        msg.a2dpMsg.stream.addr = bdAddr;
        msg.a2dpMsg.stream.handle = 0;
        msg.a2dpMsg.stream.errCode = data.connectCfm.errCode;
        return EVT_DISCONNECT_CFM;
    }
    peer->SetCurrentCmd(EVT_DISCOVER_REQ);
    peer->SetSignalingTimer(A2DP_ACCEPT_SIGNALLING_TIMEOUT_MS, false);
    peer->UpdatePeerMtu(data.connectCfm.mtu);

    msg.a2dpMsg.connectInfo.addr = bdAddr;
    msg.a2dpMsg.connectInfo.errCode = data.connectCfm.errCode;

    return EVT_DISCOVER_REQ;
}

uint8_t A2dpAvdtp::ParseAvdtpDisconnectCFM(const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    peer->StopSignalingTimer();
    msg.a2dpMsg.stream.addr = bdAddr;

    return EVT_DISCONNECT_CFM;
}

uint8_t A2dpAvdtp::ParseAvdtpDiscoverCFM(const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg,
                                         const AvdtCtrlData &data)
{
    uint8_t cmd = EVT_PARSE_NONE;
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return cmd;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return cmd;
    }

    peer->StopSignalingTimer();
    peer->SetPeerSepInfo(data.discoverCfm);
    msg.a2dpMsg.stream.addr = bdAddr;
    msg.a2dpMsg.stream.acpSeid = peer->GetCurrentPeerSep().seid;
    peer->UpdateSepIndex();
    peer->SetAcpSeid(msg.a2dpMsg.stream.acpSeid);

    if (peer->GetAvdtpVersion()) {
        cmd = EVT_GET_ALLCAP_REQ;
        peer->SetCurrentCmd(EVT_GET_ALLCAP_REQ);
    } else {
        cmd = EVT_GET_CAP_REQ;
        peer->SetCurrentCmd(EVT_GET_CAP_REQ);
    }
    peer->SetSignalingTimer(A2DP_ACCEPT_SIGNALLING_TIMEOUT_MS, false);

    return cmd;
}

uint8_t A2dpAvdtp::ParseAvdtpGetCapabilityCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                              A2dpAvdtMsg &msg, const AvdtCtrlData &data)
{
    const uint8_t evt = EVT_GET_CAP_REQ;
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    peer->StopSignalingTimer();
    peer->SetPeerCapInfo(handle, peer->GetAcpSeid(), data.getCapCfm.cfg, role);

    msg.a2dpMsg.stream.addr = bdAddr;
    msg.a2dpMsg.stream.acpSeid = peer->GetCurrentPeerSep().seid;
    LOG_INFO("[A2dpAvdtp] %{public}s Get acp seid(%u) \n", __func__, msg.a2dpMsg.stream.acpSeid);

    const bool capabilityComplete = peer->GetPeerCapComplete(role);
    if (msg.a2dpMsg.stream.acpSeid != 0 && !capabilityComplete) {
        peer->UpdateSepIndex();
        peer->SetAcpSeid(msg.a2dpMsg.stream.acpSeid);
        peer->SetSignalingTimer(A2DP_ACCEPT_SIGNALLING_TIMEOUT_MS, false);
        return evt;
    }

    const bool capabilityMatched = peer->JudgeCapabilityMatched(role);
    if (!capabilityMatched) {
        LOG_ERROR("[A2dpAvdtp] %{public}s no matching SEP after capability enumeration, terminate", __func__);
        return EVT_CONNECT_FAILED;
    }

    A2dpCodecFactory *codecConfig = peer->GetCodecConfigure();
    if (codecConfig == nullptr || codecConfig->GetCodecConfig() == nullptr) {
        return HandleCodecConfigNotReady(peer, EVT_GET_CAP_REQ, "GET_CAP", evt);
    }

    peer->ResetGetCapRetry();
    peer->SetConfigure();
    msg.a2dpMsg.configStream = peer->GetConfigure();
    peer->SetCurrentCmd(EVT_SETCONFIG_REQ);
    peer->SetSignalingTimer(A2DP_ACCEPT_SIGNALLING_TIMEOUT_MS, false);

    return EVT_SETCONFIG_REQ;
}

uint8_t A2dpAvdtp::ParseAvdtpGetALLCapCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                          A2dpAvdtMsg &msg, const AvdtCtrlData &data)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    peer->StopSignalingTimer();
    peer->SetPeerCapInfo(handle, peer->GetAcpSeid(), data.getCapCfm.cfg, role);

    msg.a2dpMsg.stream.addr = bdAddr;
    msg.a2dpMsg.stream.acpSeid = peer->GetCurrentPeerSep().seid;

    const bool capabilityComplete = peer->GetPeerCapComplete(role);
    if (msg.a2dpMsg.stream.acpSeid != 0 && !capabilityComplete) {
        peer->UpdateSepIndex();
        peer->SetAcpSeid(msg.a2dpMsg.stream.acpSeid);
        peer->SetCurrentCmd(EVT_GET_ALLCAP_REQ);
        peer->SetSignalingTimer(A2DP_ACCEPT_SIGNALLING_TIMEOUT_MS, false);
        return EVT_GET_ALLCAP_REQ;
    }

    const bool capabilityMatched = peer->JudgeCapabilityMatched(role);
    const bool isInitSide = peer->GetInitSide();
    if (!capabilityMatched) {
        LOG_ERROR("[A2dpAvdtp] %{public}s no matching SEP after capability enumeration, terminate", __func__);
        return EVT_CONNECT_FAILED;
    }
    if (!isInitSide) {
        return EVT_CONNECT_IND;
    }

    A2dpCodecFactory *codecConfig = peer->GetCodecConfigure();
    if (codecConfig == nullptr || codecConfig->GetCodecConfig() == nullptr) {
        return HandleCodecConfigNotReady(peer, EVT_GET_ALLCAP_REQ, "GET_ALLCAP", EVT_CONNECT_IND);
    }

    peer->ResetGetCapRetry();
    peer->SetConfigure();
    msg.a2dpMsg.configStream = peer->GetConfigure();
    peer->SetCurrentCmd(EVT_SETCONFIG_REQ);
    peer->SetSignalingTimer(A2DP_ACCEPT_SIGNALLING_TIMEOUT_MS, false);

    return EVT_SETCONFIG_REQ;
}

uint8_t A2dpAvdtp::ParseAvdtpConfigureCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                          A2dpAvdtMsg &msg, const AvdtCtrlData &data)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    if (role == A2DP_ROLE_SINK) {
        LOG_INFO("[A2dpAvdtp] %{public}s role(%{public}u)  to send delay reporting\n", __func__, role);
        uint8_t label = 0;
        DelayReq(handle, label, 0);
    }

    peer->StopSignalingTimer();
    msg.a2dpMsg.stream.handle = handle;
    msg.a2dpMsg.stream.addr = bdAddr;
    peer->SetIntSeid(handle);
    peer->SetStreamHandle(handle);
    peer->SetCurrentCmd(EVT_OPEN_REQ);
    peer->SetSignalingTimer(A2DP_SIGNALLING_TIMEOUT_MS, false);

    return EVT_OPEN_REQ;
}

uint8_t A2dpAvdtp::ParseAvdtpReconfigureCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                            A2dpAvdtMsg &msg, const AvdtCtrlData &data)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    peer->StopSignalingTimer();
    if (data.reconfigCfm.hdr.errCode) {
        peer->SetRestart(false);
        if (peer->GetReconfigTag()) {
            peer->SetReconfigTag(false);
            return EVT_PARSE_NONE;
        }
        peer->SetReconfigTag(true);
        profile->SetUserCodecConfigure(bdAddr, peer->GetCodecStatus().codecInfo);
        LOG_ERROR("[A2dpAvdtp] %{public}s errCode(0x%x)\n", __func__, data.reconfigCfm.hdr.errCode);
        return EVT_PARSE_NONE;
    }
    if (peer->GetReconfigTag()) {
        peer->SetReconfigTag(false);
    }
    peer->SetIntSeid(handle);
    peer->SetStreamHandle(handle);
    msg.a2dpMsg.stream.addr = bdAddr;
    msg.a2dpMsg.stream.handle = handle;

    return EVT_RECONFIG_CFM;
}

uint8_t A2dpAvdtp::ParseAvdtpOpenCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg,
                                     const AvdtCtrlData &data)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    peer->StopSignalingTimer();
    peer->UpdatePeerMtu(data.connectCfm.mtu);
    msg.a2dpMsg.stream.addr = bdAddr;
    msg.a2dpMsg.stream.handle = handle;
    msg.a2dpMsg.stream.errCode = data.connectCfm.errCode;

    return EVT_OPEN_CFM;
}

uint8_t A2dpAvdtp::ParseAvdtpStartCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg,
                                      const AvdtCtrlData &data)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    peer->StopSignalingTimer();

    peer->ResetStartRetry();
    msg.a2dpMsg.stream.addr = bdAddr;
    msg.a2dpMsg.stream.handle = handle;
    peer->UpdatePeerEdr(static_cast<uint8_t>(data.startCfm.mtu));
    return EVT_START_CFM;
}

uint8_t A2dpAvdtp::ParseAvdtpSuspendCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                        A2dpAvdtMsg &msg, const AvdtCtrlData &data)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    peer->StopSignalingTimer();
    msg.a2dpMsg.stream.addr = bdAddr;
    msg.a2dpMsg.stream.handle = handle;

    return EVT_SUSPEND_CFM;
}

uint8_t A2dpAvdtp::ParseAvdtpStreamCloseCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                            A2dpAvdtMsg &msg, const AvdtCtrlData &data)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    peer->StopSignalingTimer();
    msg.a2dpMsg.stream.addr = bdAddr;
    msg.a2dpMsg.stream.handle = handle;

    return EVT_CLOSE_CFM;
}

uint8_t A2dpAvdtp::ParseAvdtpAbortCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                      const A2dpAvdtMsg &msg, const AvdtCtrlData &data)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    peer->StopSignalingTimer();

    return EVT_ABORT_CFM;
}

uint8_t A2dpAvdtp::ParseAvdtpAbortIND(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                      const A2dpAvdtMsg &msg, const AvdtCtrlData &data)
{
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }

    peer->StopSignalingTimer();

    return EVT_ABORT_IND;
}

uint8_t A2dpAvdtp::ParseAvdtpWriteCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                      const A2dpAvdtMsg &msg, const AvdtCtrlData &data)
{
    LOG_INFO("[A2dpAvdtp] %{public}s role(%u)\n", __func__, role);
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get profile instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(bdAddr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpAvdtp] %{public}s Failed to get peer instance \n", __func__);
        return EVT_PARSE_NONE;
    }
    return EVT_WRITE_CFM;
}

A2dpAvdtMsg *A2dpAvdtp::ParseAvdtpCallbackContent(const uint16_t handle, const BtAddr bdAddr, const uint8_t event,
                                                  const AvdtCtrlData &data, const uint8_t role) const
{
    LOG_INFO("[A2dpAvdtp] %{public}s event(%u) role(%u)\n", __func__, event, role);
    std::unique_ptr<A2dpAvdtMsg> msg = std::make_unique<A2dpAvdtMsg>();
    uint8_t avdtEvent = EVT_CONNECT_IND;

    using AvdtpParseFn = std::function<uint8_t(const AvdtpParseArgs &)>;
    static const std::map<uint8_t, AvdtpParseFn> parseTable = {
        {AVDT_DISCONNECT_IND_EVT, [](const auto &p) { return ParseAvdtpDisconnectInd(p.h, p.a, p.r, p.m); }},
        {AVDT_CONFIG_IND_EVT, [](const auto &p) { return ParseAvdtpConfigureInd(p.h, p.a, p.d, p.r, p.m); }},
        {AVDT_OPEN_IND_EVT, [](const auto &p) { return ParseAvdtpOpenInd(p.h, p.a, p.r, p.m); }},
        {AVDT_START_IND_EVT, [](const auto &p) { return ParseAvdtpStartInd(p.h, p.a, p.r, p.m, p.d); }},
        {AVDT_SUSPEND_IND_EVT, [](const auto &p) { return ParseAvdtpSuspendInd(p.h, p.a, p.r, p.m, p.d); }},
        {AVDT_RECONFIG_IND_EVT, [](const auto &p) { return ParseAvdtpReconfigureInd(p.h, p.a, p.d, p.r, p.m); }},
        {AVDT_CLOSE_IND_EVT, [](const auto &p) { return ParseAvdtpCloseInd(p.h, p.a, p.r, p.m, p.d); }},
        {AVDT_CLOSE_TRANS_IND_EVT, [](const auto &p) { return ParseAvdtpCloseChannelInd(p.a, p.h, p.r, p.m); }},
        {AVDT_DELAY_REPORT_IND_EVT, [](const auto &p) { return ParseAvdtpDelayReportInd(p.h, p.a, p.r, p.m, p.d); }},
        {AVDT_ABORT_IND_EVT, [](const auto &p) { return ParseAvdtpAbortIND(p.h, p.a, p.r, p.m, p.d); }},
        {AVDT_CONNECT_CFM_EVT, [](const auto &p) { return ParseAvdtpConnectCFM(p.a, p.r, p.m, p.d); }},
        {AVDT_DISCONNECT_CFM_EVT, [](const auto &p) { return ParseAvdtpDisconnectCFM(p.a, p.r, p.m); }},
        {AVDT_DISCOVER_CFM_EVT, [](const auto &p) { return ParseAvdtpDiscoverCFM(p.a, p.r, p.m, p.d); }},
        {AVDT_GETCAP_CFM_EVT, [](const auto &p) { return ParseAvdtpGetCapabilityCFM(p.h, p.a, p.r, p.m, p.d); }},
        {AVDT_GET_ALLCAP_CFM_EVT, [](const auto &p) { return ParseAvdtpGetALLCapCFM(p.h, p.a, p.r, p.m, p.d); }},
        {AVDT_CONFIG_CFM_EVT, [](const auto &p) { return ParseAvdtpConfigureCFM(p.h, p.a, p.r, p.m, p.d); }},
        {AVDT_OPEN_CFM_EVT, [](const auto &p) { return ParseAvdtpOpenCFM(p.h, p.a, p.r, p.m, p.d); }},
        {AVDT_START_CFM_EVT, [](const auto &p) {
             LOG_INFO("[StartDiag] AVDT_START_CFM_EVT received, handle[%hu]", p.h);
             return ParseAvdtpStartCFM(p.h, p.a, p.r, p.m, p.d);
         }},
        {AVDT_SUSPEND_CFM_EVT, [](const auto &p) { return ParseAvdtpSuspendCFM(p.h, p.a, p.r, p.m, p.d); }},
        {AVDT_CLOSE_CFM_EVT, [](const auto &p) { return ParseAvdtpStreamCloseCFM(p.h, p.a, p.r, p.m, p.d); }},
        {AVDT_RECONFIG_CFM_EVT, [](const auto &p) { return ParseAvdtpReconfigureCFM(p.h, p.a, p.r, p.m, p.d); }},
        {AVDT_ABORT_CFM_EVT, [](const auto &p) { return ParseAvdtpAbortCFM(p.h, p.a, p.r, p.m, p.d); }},
        {AVDT_WRITE_CFM_EVT, [](const auto &p) { return ParseAvdtpWriteCFM(p.h, p.a, p.r, p.m, p.d); }},
    };

    auto iter = parseTable.find(event);
    if (iter != parseTable.end()) {
        const AvdtpParseArgs args {handle, bdAddr, role, *msg.get(), data};
        avdtEvent = iter->second(args);
    }
    msg->event = avdtEvent;
    if (avdtEvent == EVT_PARSE_NONE) {
        return nullptr;
    } else {
        return msg.release();
    }
}
} // namespace bluetooth
} // namespace OHOS
