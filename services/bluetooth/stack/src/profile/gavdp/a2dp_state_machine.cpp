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

#include "a2dp_state_machine.h"
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include "a2dp_profile.h"
#include "a2dp_stack_env.h"
#include "a2dp_stack_interface.h"
#include "avdtp/avdtp_ctrl.h"
#include "log.h"
#include "log_util.h"
#include "securec.h"

namespace {
void NotifyA2dpPowerStatus(int status, const BtAddr &addr)
{
    auto &inject = OHOS::bluetooth::A2dpStackGetInject();
    if (inject.powerStatusChanged) {
        inject.powerStatusChanged(status, addr);
    }
}
}

namespace OHOS {
namespace bluetooth {
namespace {
std::recursive_mutex g_stateMutex;
}

namespace {
bool IdleTryOutgoingConnect(const BtAddr &addr, uint8_t role)
{
    A2dpAvdtp avdtp(role);
    if (AvdtIsSigAceptor(&addr) != 0) {
        LOG_INFO("peer-initiated AVDTP session, skip AVDT_ConnectReq");
        return false;
    }
    uint16_t ret = avdtp.ConnectReq(addr);
    if (ret == AVDT_SUCCESS) {
        return false;
    }
    LOG_ERROR("[A2dpStateIdle]%{public}s AVDT_ConnectReq failed(%{public}u)\n", __func__, ret);
    uint16_t sigLcid = AvdtGetSigLcidByAddr(&addr);
    if (sigLcid != 0) {
        LOG_WARN("[A2dpStateIdle]%{public}s connectReq failed(%{public}u) but sig lcid(%{public}u) ready, "
            "drive DISCOVER", __func__, ret, sigLcid);
        return true;
    }
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile != nullptr) {
        profile->RecoverFromStaleAvdtChannel(addr);
    }
    return false;
}

A2dpProfile *IdleAcceptIncomingOpen(uint16_t handle, uint8_t label, uint8_t role)
{
    LOG_INFO("[AvdtDiag] Idle incoming OPEN_IND, accept open directly, label[%{public}u]", label);
    uint16_t rspRet = A2dpAvdtp::OpenRsp(handle, label, 0);
    LOG_INFO("[AvdtDiag] Idle open rsp handle(%{public}u) ret(%{public}u)", handle, rspRet);
    A2dpProfile *openProfile = GetProfileInstance(role);
    if (openProfile == nullptr) {
        LOG_ERROR("[A2dpStateIdle]%{public}s profile is null", __func__);
    }
    return openProfile;
}

void NotifyOpenAccepted(A2dpProfile &openProfile, A2dpAvdtMsgData msgData, uint8_t role)
{
    CallbackParameter openParam = {A2DP_ROLE_ACP, false, msgData.stream.handle};
    openProfile.CodecChangedNotify(msgData.stream.addr, nullptr);
    openProfile.ConnectStateChangedNotify(msgData.stream.addr, STREAM_CONNECT,
        static_cast<void *>(&openParam));
    if (role != A2DP_ROLE_SOURCE) {
        return;
    }
    NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_ON, msgData.stream.addr);
    int openStartRet = openProfile.Start(msgData.stream.handle);
    LOG_INFO("[AvdtDiag] Idle accept open, request START handle[%{public}u] ret[%{public}d]",
        msgData.stream.handle, openStartRet);
    if (openStartRet != BT_SUCCESS) {
        LOG_ERROR("[AvdtDiag] Idle accept open, START failed ret[%{public}d], report not-playing", openStartRet);
        uint8_t gavdpRole = A2DP_ROLE_INT;
        openProfile.AudioStateChangedNotify(msgData.stream.addr, A2DP_NOT_PLAYING,
            static_cast<void *>(&gavdpRole));
        return;
    }

    uint8_t gavdpRole = A2DP_ROLE_INT;
    openProfile.AudioStateChangedNotify(msgData.stream.addr, A2DP_IS_PLAYING,
        static_cast<void *>(&gavdpRole));
    LOG_INFO("[AvdtDiag] Idle accept open, notify playing");
}

void IdleSendGetAllCapability(A2dpAvdtMsgData msgData, uint8_t role)
{
    A2dpAvdtp avdtp(role);
    uint8_t label = 0;
    avdtp.GetAllCapabilityReq(msgData.stream.addr, msgData.stream.acpSeid, label);
}

void IdleSendGetCapability(A2dpAvdtMsgData msgData, uint8_t role)
{
    A2dpAvdtp avdtp(role);
    uint8_t label = 0;
    avdtp.GetCapabilityReq(msgData.stream.addr, msgData.stream.acpSeid, label);
}

std::mutex g_startedHandlesMutex;
std::set<uint16_t> g_startedHandles;

bool InsertStartedHandle(uint16_t handle)
{
    std::lock_guard<std::mutex> lock(g_startedHandlesMutex);
    return (handle != 0) && g_startedHandles.insert(handle).second;
}

void EraseStreamStartedHandles(uint16_t handle)
{
    std::lock_guard<std::mutex> lock(g_startedHandlesMutex);
    g_startedHandles.erase(handle);
}

uint16_t ResolveStartHandle(uint8_t role, A2dpAvdtMsgData msgData)
{
    uint16_t startHandle = msgData.stream.handle;
    A2dpProfile *curProfile = GetProfileInstance(role);
    if (curProfile != nullptr) {
        std::shared_ptr<A2dpProfilePeer> curPeer = curProfile->FindPeerByAddress(msgData.stream.addr);
        if (curPeer != nullptr && curPeer->GetStreamHandle() != 0) {
            startHandle = curPeer->GetStreamHandle();
        }
    }
    return startHandle;
}

struct IdleMemberCall {
    void (A2dpStateIdle::*discoverReq)(BtAddr, uint8_t, uint8_t);
    void (A2dpStateIdle::*sdpFailure)(BtAddr, uint8_t) const;
    void (A2dpStateIdle::*disconnectInd)(BtAddr, uint16_t, uint8_t);
    void (A2dpStateIdle::*disconnectReq)(BtAddr, uint8_t);
    void (A2dpStateIdle::*timeout)(BtAddr, uint8_t);
    void (A2dpStateIdle::*setConfigInd)(A2dpAvdtMsgData, uint8_t);
    void (A2dpStateIdle::*setConfigReq)(A2dpAvdtMsgData, uint8_t);
    void (A2dpStateIdle::*disconnectCfm)(BtAddr, uint16_t, uint8_t) const;
    void (A2dpStateIdle::*setStateName)(std::string);
};

using IdleHandler = std::function<void(A2dpStateIdle *, const IdleMemberCall &, A2dpAvdtMsgData, uint8_t)>;

const std::map<int, IdleHandler> g_idleHandlerTable = {
    {EVT_CONNECT_REQ, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        if (IdleTryOutgoingConnect(d.connectInfo.addr, role)) {
            (self->*fn.discoverReq)(d.connectInfo.addr, role, AVDT_SUCCESS);
        }
    }},
    {EVT_DISCOVER_REQ, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        (self->*fn.discoverReq)(d.connectInfo.addr, role, d.connectInfo.errCode);
    }},
    {EVT_CONNECT_IND, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        LOG_INFO("[AvdtDiag] Idle incoming CONNECT_IND, start discover");
        (self->*fn.discoverReq)(d.connectInfo.addr, role, AVDT_SUCCESS);
    }},
    {EVT_CONNECT_FAILED, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        LOG_ERROR("[AvdtDiag] Idle no matching SEP after capability enumeration, terminate connect attempt");
        (self->*fn.sdpFailure)(d.stream.addr, role);
    }},
    {EVT_OPEN_IND, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        A2dpProfile *openProfile = IdleAcceptIncomingOpen(d.stream.handle, d.stream.label, role);
        if (openProfile == nullptr) {
            return;
        }
        (self->*fn.setStateName)(A2DP_PROFILE_OPEN);
        NotifyOpenAccepted(*openProfile, d, role);
    }},
    {EVT_GET_ALLCAP_REQ, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        IdleSendGetAllCapability(d, role);
    }},
    {EVT_GET_CAP_REQ, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        IdleSendGetCapability(d, role);
    }},
    {EVT_SETCONFIG_REQ, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        (self->*fn.setConfigReq)(d, role);
    }},
    {EVT_DISCONNECT_REQ, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        (self->*fn.disconnectReq)(d.connectInfo.addr, role);
    }},
    {EVT_SDP_CFM, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        (self->*fn.sdpFailure)(d.stream.addr, role);
    }},
    {EVT_SETCONFIG_IND, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        (self->*fn.setConfigInd)(d, role);
    }},
    {EVT_DISCONNECT_IND, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        (self->*fn.disconnectInd)(d.stream.addr, d.stream.handle, role);
    }},
    {EVT_DISCONNECT_CFM, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        (self->*fn.disconnectCfm)(d.stream.addr, d.stream.handle, role);
    }},
    {EVT_TIME_OUT, [](A2dpStateIdle *self, const IdleMemberCall &fn, A2dpAvdtMsgData d, uint8_t role) {
        (self->*fn.timeout)(d.stream.addr, role);
    }},
};
} // namespace

void A2dpStateIdle::Entry()
{
}

bool A2dpStateIdle::Dispatch(const utility::Message &msg)
{
    if (msg.arg2_ == nullptr) {
        LOG_ERROR("[A2dpStateIdle]%{public}s input error parameter\n", __func__);
        return false;
    }
    A2dpAvdtMsgData msgData = (static_cast<A2dpAvdtMsg *>(msg.arg2_))->a2dpMsg;
    uint8_t role = (static_cast<A2dpAvdtMsg *>(msg.arg2_))->role;
    LOG_INFO("[AvdtDiag] Idle dispatch event[%{public}u] role[%{public}u]", msg.what_, role);

    static const IdleMemberCall memberCall = {
        &A2dpStateIdle::ProcessDiscoverReq,
        &A2dpStateIdle::ProcessSDPFailure,
        &A2dpStateIdle::ProcessDisconnectInd,
        &A2dpStateIdle::ProcessDisconnectReq,
        &A2dpStateIdle::ProcessTimeout,
        &A2dpStateIdle::ProcessSetConfigInd,
        &A2dpStateIdle::ProcessSetConfigReq,
        &A2dpStateIdle::ProcessDisconnectCfm,
        &A2dpStateIdle::SetStateName,
    };
    auto it = g_idleHandlerTable.find(msg.what_);
    if (it != g_idleHandlerTable.end()) {
        it->second(this, memberCall, msgData, role);
    }
    return true;
}

void A2dpStateIdle::ProcessDisconnectCfm(BtAddr addr, uint16_t handle, uint8_t role) const
{
    LOG_INFO("[A2dpStateIdle]%{public}s\n", __func__);

    CallbackParameter param = {A2DP_ROLE_INT, true, handle};
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateIdle]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_OFF, addr);
    }

    profile->ConnectStateChangedNotify(addr, STREAM_DISCONNECT, (void *)&param);
}

void A2dpStateIdle::SetStateName(std::string state)
{
    std::lock_guard<std::recursive_mutex> lock(g_stateMutex);
    Transition(state);
}

void A2dpStateIdle::ProcessDisconnectReq(BtAddr addr, uint8_t role)
{
    LOG_INFO("[A2dpStateIdle]%{public}s\n", __func__);

    A2dpAvdtp avdtp(role);

    SetStateName(A2DP_PROFILE_CLOSING);
    avdtp.DisconnectReq(addr);

    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateIdle]%{public}s Failed to get profile instance\n", __func__);
        return;
    }
    CallbackParameter param = {role, true, 0};
    profile->ConnectStateChangedNotify(addr, STREAM_DISCONNECT, (void *)&param);
}

void A2dpStateIdle::ProcessTimeout(BtAddr addr, uint8_t role)
{
    LOG_INFO("[A2dpStateIdle]%{public}s\n", __func__);

    A2dpAvdtp avdtp(role);

    SetStateName(A2DP_PROFILE_CLOSING);
    avdtp.DisconnectReq(addr);
}

void A2dpStateIdle::ProcessDisconnectInd(BtAddr addr, uint16_t handle, uint8_t role)
{
    LOG_INFO("[A2dpStateIdle]%{public}s\n", __func__);

    CallbackParameter param = {A2DP_ROLE_ACP, false, handle};
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateIdle]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_OFF, addr);
    }
    profile->ConnectStateChangedNotify(addr, STREAM_DISCONNECT, (void *)&param);
}

void A2dpStateIdle::ProcessSetConfigReq(A2dpAvdtMsgData msgData, uint8_t role)
{
    LOG_INFO("[A2dpStateIdle]%{public}s\n", __func__);

    A2dpAvdtp avdtp(role);
    uint8_t label = 0;

    A2dpProfile *cfgProfile = GetProfileInstance(role);
    if (cfgProfile != nullptr) {
        std::shared_ptr<A2dpProfilePeer> cfgPeer = cfgProfile->FindPeerByAddress(msgData.configStream.addr);
        if (cfgPeer != nullptr) {
            cfgPeer->SaveSentCodecConfig(msgData.configStream.cfg.codecInfo);
        }
    }

    SetStateName(A2DP_PROFILE_CONFIG);
    avdtp.SetConfigureReq(msgData.configStream.addr, msgData.configStream.intSeid, msgData.configStream.acpSeid,
                          msgData.configStream.cfg, label);
}

namespace {
void ProcessSinkSetConfigInd(A2dpCodecFactory &codecFactory, const uint8_t *pCodecInfo, uint8_t *pResultConfig,
                             bool &ret)
{
    A2dpCodecCapability userConfig = {};
    bool reconfig = false;
    if (codecFactory.FindSourceCodec(pCodecInfo) == nullptr ||
        codecFactory.GetIndexedSinkCodecs().empty() ||
        codecFactory.GetIndexedSinkCodecs().front() == nullptr) {
        return;
    }
    if (codecFactory.GetIndexedSinkCodecs().front()->GetCodecIndex() ==
        (codecFactory.FindSourceCodec(pCodecInfo)->GetCodecIndex() + A2DP_SINK_CODEC_INDEX_MIN -
         A2DP_SOURCE_CODEC_INDEX_SBC)) {
        ret = codecFactory.SetSinkCodecConfig(pCodecInfo, pResultConfig);
        LOG_INFO("[A2dpStateIdle]%{public}s SetSinkCodecConfig result(%{public}d)\n", __func__, ret);
    } else {
        userConfig.codecIndex_ = codecFactory.FindSourceCodec(pCodecInfo)->GetCodecIndex();
        userConfig.codecPriority_ = A2DP_CODEC_PRIORITY_HIGHEST;
        ret = codecFactory.SetCodecUserConfig(userConfig, pCodecInfo, pResultConfig, &reconfig);
        LOG_INFO("[A2dpStateIdle]%{public}s SetuserConfig result(%{public}d)\n", __func__, ret);
        if (!ret) {
            LOG_ERROR("[A2dpStateIdle]%{public}s SetCodecUserConfig failed, abort\n", __func__);
            return;
        }
    }
}
} // namespace

void A2dpStateIdle::ProcessSetConfigInd(A2dpAvdtMsgData msgData, uint8_t role)
{
    LOG_INFO("[A2dpStateIdle]%{public}s\n", __func__);
    A2dpProfile *profile = GetProfileInstance(role);
    CallbackParameter param = {A2DP_ROLE_ACP, false, 0};
    A2dpAvdtp avdtp(role);
    std::shared_ptr<A2dpProfilePeer> profilePeer = nullptr;
    uint8_t resultConfig[A2DP_CODEC_SIZE];
    if (memset_s(resultConfig, A2DP_CODEC_SIZE, 0, A2DP_CODEC_SIZE) != EOK) {
        LOG_ERROR("[gavdp] memset_s failed");
    }
    uint8_t *pResultConfig = &resultConfig[0];
    bool ret = false;
    if (profile == nullptr) {
        return;
    }
    profilePeer = profile->FindPeerByAddress(msgData.configRsp.addr);
    A2dpCodecFactory *codecFactory = (profilePeer != nullptr) ? profilePeer->GetCodecConfigure() : nullptr;
    if (codecFactory == nullptr) {
        LOG_ERROR("[A2dpStateIdle]%{public}s peer or codec factory missing, reject SETCONFIG\n", __func__);
        AvdtCategory rejectCategory = {AVDT_ERR_INVALID_CAPABILITIES, 0x00};
        avdtp.SetConfigureRsp(msgData.configRsp.handle, msgData.configRsp.label, rejectCategory);
        return;
    }
    uint8_t *pCodecInfo = msgData.configRsp.codecInfo;
    profilePeer->SaveSentCodecConfig(pCodecInfo);

    if (role == A2DP_ROLE_SOURCE) {
        ret = codecFactory->SetCodecConfig(pCodecInfo, pResultConfig);
        LOG_INFO("[A2dpStateIdle]%{public}s SetConfig result(%{public}d)\n", __func__, ret);
    } else {
        ProcessSinkSetConfigInd(*codecFactory, pCodecInfo, pResultConfig, ret);
    }
    if (!ret) {
        LOG_ERROR("[A2dpStateIdle]%{public}s codec negotiation failed, reject SETCONFIG\n", __func__);
        AvdtCategory rejectCategory = {AVDT_ERR_INVALID_CAPABILITIES, 0x00};
        avdtp.SetConfigureRsp(msgData.configRsp.handle, msgData.configRsp.label, rejectCategory);
        SetStateName(A2DP_PROFILE_IDLE);
        profile->ConnectStateChangedNotify(msgData.configRsp.addr, STREAM_CONNECT_FAILED,
            static_cast<void *>(&param));
        return;
    }

    SetStateName(A2DP_PROFILE_CONFIG);
    avdtp.SetConfigureRsp(msgData.configRsp.handle, msgData.configRsp.label, msgData.configRsp.category);
    profile->ConnectStateChangedNotify(msgData.configRsp.addr, STREAM_CONNECTING, static_cast<void *>(&param));
}

void A2dpStateIdle::ProcessDiscoverReq(BtAddr addr, uint8_t role, uint8_t errCode)
{
    LOG_INFO("[A2dpStateIdle]%{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    CallbackParameter param = {A2DP_ROLE_INT, true, 0};
    A2dpAvdtp avdtp(role);
    uint8_t label = 0;
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateIdle]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(addr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpStateIdle]%{public}s Failed to get profilePeer instance\n", __func__);
        return;
    }
    LOG_INFO("[AvdtDiag]%{public}s role[%{public}u] errCode[%{public}u] disconnectInd[%{public}u]",
        __func__, role, errCode, peer->GetDisconnectIndication() ? 1 : 0);
    if (errCode != AVDT_SUCCESS) {
        profile->ConnectStateChangedNotify(addr, STREAM_CONNECT_FAILED, (void *)&param);
    } else if (peer->GetDisconnectIndication()) {
        ProcessDisconnectReq(addr, role);
        peer->SetDisconnectIndication(false);
    } else if (AvdtIsSigAceptor(&addr) != 0 && !peer->GetInitSide()) {
        LOG_INFO("[AvdtDiag]%{public}s peer is AVDTP initiator (ACP), skip DISCOVER", __func__);
    } else {
        uint16_t discoverRet = avdtp.DiscoverReq(addr, AVDT_NUM_SEPS, label);
        LOG_INFO("[AvdtDiag]%{public}s discover req ret[%{public}u] label[%{public}u]", __func__, discoverRet, label);
    }
}

void A2dpStateIdle::ProcessSDPFailure(BtAddr addr, uint8_t role) const
{
    LOG_INFO("[A2dpStateIdle]%{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    CallbackParameter param = {A2DP_ROLE_INT, true, 0};
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateIdle]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    A2dpAvdtp avdtp(role);
    avdtp.DisconnectReq(addr);
    profile->DeletePeer(addr);
    profile->ConnectStateChangedNotify(addr, STREAM_CONNECT_FAILED, (void *)&param);
}

bool A2dpStateConfigure::Dispatch(const utility::Message &msg)
{
    LOG_INFO("[AvdtDiag] Configure dispatch event[%{public}u]", msg.what_);
    LOG_INFO("[A2dpStateConfigure]%{public}s\n", __func__);
    if (msg.arg2_ == nullptr) {
        LOG_ERROR("[A2dpStateConfigure]%{public}s input error parameter\n", __func__);
        return false;
    }

    uint8_t label = 0;
    A2dpAvdtMsgData msgData = (static_cast<A2dpAvdtMsg *>(msg.arg2_))->a2dpMsg;
    uint8_t role = (static_cast<A2dpAvdtMsg *>(msg.arg2_))->role;
    A2dpAvdtp avdtp(role);

    switch (msg.what_) {
        case EVT_GET_ALLCAP_REQ:
            avdtp.GetAllCapabilityReq(msgData.stream.addr, msgData.stream.acpSeid, label);
            break;
        case EVT_GET_CAP_REQ:
            avdtp.GetCapabilityReq(msgData.stream.addr, msgData.stream.acpSeid, label);
            break;
        case EVT_OPEN_REQ:
            ProcessOpenReq(msgData.stream.addr, msgData.stream.handle, role);
            break;
        case EVT_DISCONNECT_REQ:
            ProcessDisconnectReq(msgData.connectInfo.addr, role);
            break;
        case EVT_SETCONFIG_IND:
            ProcessSetConfigInd(msgData, role);
            break;
        case EVT_OPEN_IND:
            ProcessOpenInd(msgData, role);
            break;
        case EVT_OPEN_CFM:
            ProcessOpenCfm(msgData, role);
            break;
        case EVT_DISCONNECT_IND:
            ProcessDisconnectInd(msgData.stream.addr, msgData.stream.handle, role);
            break;
        case EVT_TIME_OUT:
            avdtp.DisconnectReq(msgData.stream.addr);
            SetStateName(A2DP_PROFILE_CLOSING);
            break;
        case EVT_DELAY_IND:
            ProcessDelayReportInd(msgData, role);
            break;
        default:
            break;
    }
    return true;
}

void A2dpStateConfigure::SetStateName(std::string state)
{
    std::lock_guard<std::recursive_mutex> lock(g_stateMutex);
    Transition(state);
}

void A2dpStateConfigure::ProcessOpenReq(BtAddr addr, uint16_t handle, uint8_t role)
{
    LOG_INFO("[A2dpStateConfigure]%{public}s\n", __func__);

    (void)A2dpStackEnsureMasterRole(addr);

    A2dpAvdtp avdtp(role);
    uint8_t label = 0;

    SetStateName(A2DP_PROFILE_OPENING);
    avdtp.OpenReq(handle, label);
}

void A2dpStateConfigure::ProcessDisconnectReq(BtAddr addr, uint8_t role)
{
    LOG_INFO("[A2dpStateConfigure]%{public}s\n", __func__);

    A2dpAvdtp avdtp(role);

    SetStateName(A2DP_PROFILE_CLOSING);
    avdtp.DisconnectReq(addr);
}

void A2dpStateConfigure::ProcessDisconnectInd(BtAddr addr, uint16_t handle, uint8_t role)
{
    LOG_INFO("[A2dpStateConfigure]%{public}s\n", __func__);

    CallbackParameter param = {A2DP_ROLE_ACP, false, handle};
    A2dpProfile *profile = GetProfileInstance(role);

    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateConfigure]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_OFF, addr);
    }

    SetStateName(A2DP_PROFILE_IDLE);
    profile->ConnectStateChangedNotify(addr, STREAM_DISCONNECT, (void *)&param);
}

void A2dpStateConfigure::ProcessOpenInd(A2dpAvdtMsgData msgData, uint8_t role)
{
    LOG_INFO("[A2dpStateConfigure]%{public}s\n", __func__);

    CallbackParameter param = {A2DP_ROLE_ACP, false, 0};
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateConfigure]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    SetStateName(A2DP_PROFILE_OPEN);
    param.handle = msgData.stream.handle;
    profile->CodecChangedNotify(msgData.stream.addr, nullptr);
    LOG_INFO("[A2dpStateConfigure]%{public}s open handle[%{public}u]\n", __func__, param.handle);
    profile->ConnectStateChangedNotify(msgData.stream.addr, STREAM_CONNECT, static_cast<void *>(&param));

    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_ON, msgData.stream.addr);
        int startRet = profile->Start(msgData.stream.handle);
        LOG_INFO("[A2dpStateConfigure]request START on open handle[%{public}u] ret[%{public}d]",
            msgData.stream.handle, startRet);
        if (startRet != BT_SUCCESS) {
            LOG_ERROR("[A2dpStateConfigure]START request failed ret[%{public}d], do not report playing", startRet);
        } else {
            uint8_t gavdpRole = A2DP_ROLE_INT;
            profile->AudioStateChangedNotify(msgData.stream.addr, A2DP_IS_PLAYING,
                static_cast<void *>(&gavdpRole));
            LOG_INFO("[A2dpStateConfigure]notify PLAYING after open handle[%{public}u]", msgData.stream.handle);
        }

        std::shared_ptr<A2dpProfilePeer> startPeer = profile->FindPeerByAddress(msgData.stream.addr);
        if (startPeer != nullptr) {
            startPeer->ResetStartRetry();
            startPeer->SetSignalingTimer(A2DP_START_RETRY_TIMEOUT_MS, false);
        }
    }
}

void A2dpStateConfigure::ProcessOpenCfm(A2dpAvdtMsgData msgData, uint8_t role)
{
    LOG_INFO("[A2dpStateConfigure]%{public}s\n", __func__);

    CallbackParameter param = {A2DP_ROLE_INT, true, msgData.stream.handle};
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateConfigure]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    if (msgData.stream.errCode != AVDT_SUCCESS) {
        LOG_ERROR("[A2dpStateConfigure]%{public}s [errcode: %{public}u]", __func__, msgData.stream.errCode);
        profile->ConnectStateChangedNotify(msgData.stream.addr, STREAM_CONNECT_FAILED,
            static_cast<void *>(&param));
        SetStateName(A2DP_PROFILE_IDLE);
        return;
    }

    SetStateName(A2DP_PROFILE_OPEN);
    profile->CodecChangedNotify(msgData.stream.addr, nullptr);
    LOG_INFO("[A2dpStateConfigure]%{public}s open handle[%{public}u]\n", __func__, param.handle);
    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_ON, msgData.stream.addr);
    }
    profile->ConnectStateChangedNotify(msgData.stream.addr, STREAM_CONNECT, static_cast<void *>(&param));

    if (role == A2DP_ROLE_SOURCE) {
        int startRet = profile->Start(param.handle);
        LOG_INFO("[A2dpStateConfigure]%{public}s request START on open(cfm) handle[%{public}u] ret[%{public}d]",
            __func__, param.handle, startRet);
        if (startRet != BT_SUCCESS) {
            LOG_ERROR("[A2dpStateConfigure]START request failed ret[%{public}d], do not report playing", startRet);
        } else {
            uint8_t gavdpRole = A2DP_ROLE_INT;
            profile->AudioStateChangedNotify(msgData.stream.addr, A2DP_IS_PLAYING,
                static_cast<void *>(&gavdpRole));
            LOG_INFO("[A2dpStateConfigure]notify PLAYING after open(cfm) handle[%{public}u]", param.handle);
        }
        std::shared_ptr<A2dpProfilePeer> startPeer = profile->FindPeerByAddress(msgData.stream.addr);
        if (startPeer != nullptr) {
            startPeer->ResetStartRetry();
            startPeer->SetSignalingTimer(A2DP_START_RETRY_TIMEOUT_MS, false);
        }
    }
}

namespace {
void RejectSetConfigRsp(A2dpAvdtp &avdtp, A2dpAvdtMsgData msgData)
{
    AvdtCategory rejectCategory = {AVDT_ERR_INVALID_CAPABILITIES, 0x00};
    avdtp.SetConfigureRsp(msgData.configRsp.handle, msgData.configRsp.label, rejectCategory);
}

bool NegotiateSetConfigCodec(uint8_t role, A2dpCodecFactory *codecFactory, uint8_t *pCodecInfo, uint8_t *pResultConfig,
                             A2dpAvdtp &avdtp, A2dpAvdtMsgData msgData, const char *func)
{
    if (role == A2DP_ROLE_SOURCE) {
        if (codecFactory->SetCodecConfig(pCodecInfo, pResultConfig)) {
            return true;
        }
        LOG_ERROR("[A2dpStateConfigure]%{public}s SetCodecConfig failed\n", func);
        RejectSetConfigRsp(avdtp, msgData);
        return false;
    }

    if (codecFactory->GetIndexedSinkCodecs().empty() || codecFactory->GetIndexedSinkCodecs().front() == nullptr ||
        codecFactory->FindSourceCodec(pCodecInfo) == nullptr) {
        LOG_ERROR("[A2dpStateConfigure]%{public}s no codec found, reject SETCONFIG\n", func);
        RejectSetConfigRsp(avdtp, msgData);
        return false;
    }

    if (codecFactory->GetIndexedSinkCodecs().front()->GetCodecIndex() ==
        (codecFactory->FindSourceCodec(pCodecInfo)->GetCodecIndex() + A2DP_SINK_CODEC_INDEX_MIN -
         A2DP_SOURCE_CODEC_INDEX_SBC)) {
        if (codecFactory->SetSinkCodecConfig(pCodecInfo, pResultConfig)) {
            return true;
        }
        LOG_ERROR("[A2dpStateConfigure]%{public}s SetSinkCodecConfig failed\n", func);
        RejectSetConfigRsp(avdtp, msgData);
        return false;
    }

    A2dpCodecCapability userConfig = {};
    bool reconfig = false;
    userConfig.codecIndex_ = codecFactory->FindSourceCodec(pCodecInfo)->GetCodecIndex();
    userConfig.codecPriority_ = A2DP_CODEC_PRIORITY_HIGHEST;
    if (codecFactory->SetCodecUserConfig(userConfig, pCodecInfo, pResultConfig, &reconfig)) {
        return true;
    }
    LOG_ERROR("[A2dpStateConfigure]%{public}s SetCodecUserConfig failed\n", func);
    RejectSetConfigRsp(avdtp, msgData);
    return false;
}
}

void A2dpStateConfigure::ProcessSetConfigInd(A2dpAvdtMsgData msgData, uint8_t role)
{
    LOG_INFO("[A2dpStateConfigure]%{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    A2dpAvdtp avdtp(role);
    std::shared_ptr<A2dpProfilePeer> profilePeer = nullptr;
    uint8_t resultConfig[A2DP_CODEC_SIZE];
    uint8_t *pResultConfig = &resultConfig[0];

    if (memset_s(resultConfig, A2DP_CODEC_SIZE, 0, A2DP_CODEC_SIZE) != EOK) {
        LOG_ERROR("[gavdp] memset_s failed");
    }
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateConfigure]%{public}s Failed to get profile instance\n", __func__);
        return;
    }
    profilePeer = profile->FindPeerByAddress(msgData.configRsp.addr);
    if (profilePeer == nullptr) {
        LOG_ERROR("[A2dpStateConfigure]%{public}s Failed to get profilePeer instance\n", __func__);
        return;
    }

    A2dpCodecFactory *codecFactory = profilePeer->GetCodecConfigure();
    uint8_t *pCodecInfo = msgData.configRsp.codecInfo;

    if (!NegotiateSetConfigCodec(role, codecFactory, pCodecInfo, pResultConfig, avdtp, msgData, __func__)) {
        SetStateName(A2DP_PROFILE_IDLE);
        return;
    }

    avdtp.SetConfigureRsp(msgData.configRsp.handle, msgData.configRsp.label, msgData.configRsp.category);
}

void A2dpStateConfigure::ProcessDelayReportInd(A2dpAvdtMsgData msgData, uint8_t role) const
{
    LOG_INFO("[A2dpStateConfigure]%{public}s\n", __func__);
    if (role == A2DP_ROLE_SINK) {
        LOG_INFO("[A2dpStateConfigure]%{public}s sink role does not handle delay report ind return.", __func__);
        return;
    }

    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateConfigure]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    BtAddr addr = msgData.delayReportInfo.addr;
    uint16_t value = msgData.delayReportInfo.delayValue;
    profile->DelayReportNotify(addr, value);
}

bool A2dpStateOpening::Dispatch(const utility::Message &msg)
{
    LOG_INFO("[AvdtDiag] Opening dispatch event[%{public}u]", msg.what_);
    LOG_INFO("[A2dpStateOpening]%{public}s\n", __func__);
    if (msg.arg2_ == nullptr) {
        LOG_ERROR("[A2dpStateOpening]%{public}s input error parameter\n", __func__);
        return false;
    }

    A2dpAvdtMsgData msgData = (static_cast<A2dpAvdtMsg *>(msg.arg2_))->a2dpMsg;
    uint8_t role = (static_cast<A2dpAvdtMsg *>(msg.arg2_))->role;
    A2dpAvdtp avdtp(role);
    uint8_t label = 0;

    switch (msg.what_) {
        case EVT_GET_ALLCAP_REQ:
            avdtp.GetAllCapabilityReq(msgData.stream.addr, msgData.stream.acpSeid, label);
            break;
        case EVT_GET_CAP_REQ:
            avdtp.GetCapabilityReq(msgData.stream.addr, msgData.stream.acpSeid, label);
            break;
        case EVT_DISCONNECT_REQ:
            ProcessDisconnectReq(msgData.connectInfo.addr, role);
            break;
        case EVT_DISCONNECT_IND:
            ProcessDisconnectInd(msgData.stream.addr, msgData.stream.handle, role);
            break;
        case EVT_OPEN_CFM:
            ProcessOpenCfm(msgData, role);
            break;
        case EVT_TIME_OUT:
            avdtp.DisconnectReq(msgData.stream.addr);
            SetStateName(A2DP_PROFILE_CLOSING);
            break;
        case EVT_DELAY_IND:
            ProcessDelayReportInd(msgData, role);
            break;
        default:
            break;
    }
    return true;
}

void A2dpStateOpening::SetStateName(std::string state)
{
    std::lock_guard<std::recursive_mutex> lock(g_stateMutex);
    Transition(state);
}

void A2dpStateOpening::ProcessOpenCfm(A2dpAvdtMsgData msgData, uint8_t role)
{
    LOG_INFO("[A2dpStateOpening]%{public}s\n", __func__);

    CallbackParameter param = {A2DP_ROLE_INT, true, msgData.stream.handle};
    A2dpAvdtp avdtp(role);
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateOpening]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    if (msgData.stream.errCode != AVDT_SUCCESS) {
        LOG_ERROR("[A2dpStateOpening]%{public}s [errcode: %{public}u]", __func__, msgData.stream.errCode);
        profile->ConnectStateChangedNotify(msgData.stream.addr, STREAM_CONNECT_FAILED, static_cast<void *>(&param));
        SetStateName(A2DP_PROFILE_IDLE);
    } else {
        SetStateName(A2DP_PROFILE_OPEN);
        profile->CodecChangedNotify(msgData.stream.addr, nullptr);
        LOG_INFO("[A2dpStateOpening]%{public}s open handle[%{public}u]\n", __func__, param.handle);
        if (role == A2DP_ROLE_SOURCE) {
            NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_ON, msgData.stream.addr);
        }
        profile->ConnectStateChangedNotify(msgData.stream.addr, STREAM_CONNECT, static_cast<void *>(&param));
        if (role == A2DP_ROLE_SOURCE) {
            int startRet = profile->Start(param.handle);
            LOG_INFO("[A2dpStateOpening]%{public}s request START on open handle[%{public}u] ret[%{public}d]",
                __func__, param.handle, startRet);
            if (startRet != BT_SUCCESS) {
                LOG_ERROR("[A2dpStateOpening]START request failed ret[%{public}d], do not report playing", startRet);
            } else {
                uint8_t gavdpRoleForNotify = A2DP_ROLE_INT;
                profile->AudioStateChangedNotify(msgData.stream.addr, A2DP_IS_PLAYING,
                    static_cast<void *>(&gavdpRoleForNotify));
                LOG_INFO("[A2dpStateOpening]%{public}s notify playing on open\n", __func__);
            }
        }
    }
}

void A2dpStateOpening::ProcessDisconnectReq(BtAddr addr, uint8_t role)
{
    LOG_INFO("[A2dpStateOpening]%{public}s\n", __func__);

    A2dpAvdtp avdtp(role);

    SetStateName(A2DP_PROFILE_CLOSING);
    avdtp.DisconnectReq(addr);
}

void A2dpStateOpening::ProcessDisconnectInd(BtAddr addr, uint16_t handle, uint8_t role)
{
    LOG_INFO("[A2dpStateOpening]%{public}s\n", __func__);

    CallbackParameter param = {A2DP_ROLE_ACP, false, handle};
    A2dpProfile *profile = GetProfileInstance(role);

    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateOpening]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_OFF, addr);
    }
    SetStateName(A2DP_PROFILE_IDLE);
    profile->ConnectStateChangedNotify(addr, STREAM_DISCONNECT, (void *)&param);
}

void A2dpStateOpening::ProcessDelayReportInd(A2dpAvdtMsgData msgData, uint8_t role) const
{
    LOG_INFO("[A2dpStateOpening]%{public}s\n", __func__);
    if (role == A2DP_ROLE_SINK) {
        LOG_INFO("[A2dpStateOpening]%{public}s sink role does not handle delay report ind return.", __func__);
        return;
    }

    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateOpening]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    BtAddr addr = msgData.delayReportInfo.addr;
    uint16_t value = msgData.delayReportInfo.delayValue;
    profile->DelayReportNotify(addr, value);
}

bool A2dpStateOpen::Dispatch(const utility::Message &msg)
{
    LOG_INFO("[AvdtDiag] Open dispatch event[%{public}u]", msg.what_);
    if (msg.arg2_ == nullptr) {
        return false;
    }
    A2dpAvdtMsgData msgData = (static_cast<A2dpAvdtMsg *>(msg.arg2_))->a2dpMsg;
    uint8_t role = (static_cast<A2dpAvdtMsg *>(msg.arg2_))->role;

    switch (msg.what_) {
        case EVT_OPEN_CFM:
            HandleOpenCfmStart(msgData, role);
            break;
        case EVT_START_IND:
            ProcessStartInd(msgData, role);
            break;
        case EVT_CLOSE_IND:
            ProcessCloseInd(msgData, role);
            break;
        case EVT_DISCONNECT_IND:
            ProcessDisconnectInd(msgData.stream.addr, msgData.stream.handle, role);
            break;
        case EVT_RECONFIG_IND:
        case EVT_CLOSE_REQ:
        case EVT_START_REQ:
        case EVT_RECONFIG_REQ:
            HandleOpenAvdtpCmd(msg.what_, msgData, role);
            break;
        case EVT_DISCONNECT_REQ:
            ProcessDisconnectReq(msgData.connectInfo.addr, role);
            break;
        case EVT_RECONFIG_CFM:
            ProcessReconfigCfm(msgData.stream.addr, role, msgData.stream.handle);
            break;
        case EVT_CLOSE_CFM:
            ProcessCloseCfm(msgData.stream.addr, role);
            break;
        case EVT_START_CFM:
            ProcessStartCfm(msgData.stream.addr, role);
            break;
        case EVT_DELAY_IND:
            ProcessDelayReportInd(msgData, role);
            break;
        default:
            ProcessSubOpenState(msgData, role, msg.what_);
            break;
    }
    return true;
}

void A2dpStateOpen::HandleOpenCfmStart(A2dpAvdtMsgData msgData, uint8_t role)
{
    if (role != A2DP_ROLE_SOURCE || msgData.stream.errCode != AVDT_SUCCESS) {
        return;
    }
    A2dpAvdtp avdtp(role);
    const uint16_t startHandle = ResolveStartHandle(role, msgData);
    const bool needStart = InsertStartedHandle(startHandle);
    if (needStart) {
        uint8_t label = 0;
        uint16_t startRet = avdtp.StartReq(startHandle, label);
        LOG_INFO("[StreamHealDiag] open cfm, request START handle[%{public}u] ret[%{public}u]",
            startHandle, startRet);
        if (startRet != AVDT_SUCCESS) {
            EraseStreamStartedHandles(startHandle);
        }
    }
}

namespace {
struct StartRetryEntry {
    std::shared_ptr<utility::Timer> timer;
    bool fired = false;
    uint64_t seq = 0;
};

std::mutex g_startRetryMutex;
std::map<uint16_t, StartRetryEntry> g_startRetryTimers;
uint64_t g_startRetrySeq = 0;
constexpr int START_RETRY_DELAY_MS = 600;
}  // namespace

static void RunStartRetryTask(uint16_t handle)
{
    A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SOURCE);
    if (profile == nullptr) {
        LOG_ERROR("[StreamHealDiag] START retry no profile instance handle[%{public}u]", handle);
        return;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByHandle(handle);
    if (peer == nullptr) {
        LOG_INFO("[StreamHealDiag] START retry peer gone handle[%{public}u]", handle);
        return;
    }
    const std::string stateName = peer->GetStateMachine()->GetStateName();
    if (stateName != A2DP_PROFILE_OPEN) {
        LOG_INFO("[StreamHealDiag] START retry skipped, state(%{public}s) handle[%{public}u]",
            stateName.c_str(), handle);
        return;
    }
    A2dpAvdtp avdtp(A2DP_ROLE_SOURCE);
    uint8_t label = 0;
    uint16_t ret = avdtp.StartReq(handle, label);
    LOG_INFO("[StreamHealDiag] delayed START retry after suppression handle[%{public}u] ret[%{public}u]",
        handle, ret);
}

static void DropStartRetryEntry(uint16_t handle, uint64_t seq, std::shared_ptr<utility::Timer> &timerOut)
{
    std::lock_guard<std::mutex> lock(g_startRetryMutex);
    auto it = g_startRetryTimers.find(handle);
    if (it == g_startRetryTimers.end() || it->second.seq != seq) {
        return;
    }
    timerOut = it->second.timer;
    g_startRetryTimers.erase(it);
}

static void ScheduleStartRetry(uint16_t handle)
{
    std::unique_lock<std::mutex> lock(g_startRetryMutex);
    auto it = g_startRetryTimers.find(handle);
    if (it != g_startRetryTimers.end() && !it->second.fired) {
        LOG_INFO("[StreamHealDiag] START retry already pending handle[%{public}u]", handle);
        return;
    }
    if (it != g_startRetryTimers.end()) {
        std::shared_ptr<utility::Timer> stale = it->second.timer;
        g_startRetryTimers.erase(it);
        lock.unlock();
        stale.reset();
        lock.lock();
    }
    const uint64_t seq = ++g_startRetrySeq;
    auto timer = std::make_shared<utility::Timer>([handle, seq]() {
        {
            std::lock_guard<std::mutex> lock(g_startRetryMutex);
            auto it = g_startRetryTimers.find(handle);
            if (it == g_startRetryTimers.end() || it->second.seq != seq || it->second.fired) {
                return;
            }
            it->second.fired = true;
        }
        auto dispatcher = A2dpStackGetDispatcher();
        if (dispatcher == nullptr) {
            LOG_ERROR("[StreamHealDiag] START retry but dispatcher is not ready handle[%{public}u]", handle);
            return;
        }
        dispatcher->PostTask([handle, seq]() {
            std::shared_ptr<utility::Timer> expired;
            DropStartRetryEntry(handle, seq, expired);
            if (expired == nullptr) {
                return;
            }
            expired.reset();
            RunStartRetryTask(handle);
        });
    });
    g_startRetryTimers[handle] = StartRetryEntry {timer, false, seq};
    if (!timer->Start(START_RETRY_DELAY_MS, false)) {
        LOG_ERROR("[StreamHealDiag] START retry timer start failed handle[%{public}u]", handle);
        std::shared_ptr<utility::Timer> dead = timer;
        g_startRetryTimers.erase(handle);
        lock.unlock();
        dead.reset();
        return;
    }
}

void A2dpStateOpen::HandleOpenAvdtpCmd(int cmd, A2dpAvdtMsgData msgData, uint8_t role)
{
    uint8_t label = 0;
    A2dpAvdtp avdtp(role);
    switch (cmd) {
        case EVT_RECONFIG_IND:
            avdtp.ReconfigureRsp(msgData.configRsp.handle, msgData.configRsp.label, msgData.configRsp.category);
            break;
        case EVT_CLOSE_REQ:
            avdtp.CloseReq(msgData.stream.handle);
            break;
        case EVT_START_REQ: {
            uint16_t startRet = avdtp.StartReq(msgData.stream.handle, label);
            if (startRet != AVDT_SUCCESS) {
                LOG_ERROR("[A2dpStateOpen]%{public}s StartReq failed handle[%{public}u] ret[%{public}u]",
                    __func__, msgData.stream.handle, startRet);
                if (startRet == AVDT_NO_RESOURCES) {
                    ScheduleStartRetry(msgData.stream.handle);
                }
            }
            break;
        }
        case EVT_RECONFIG_REQ:
            avdtp.ReconfigureReq(msgData.configStream.intSeid, msgData.configStream.cfg, label);
            break;
        default:
            break;
    }
}

void A2dpStateOpen::SetStateName(std::string state)
{
    std::lock_guard<std::recursive_mutex> lock(g_stateMutex);
    Transition(state);
}

void A2dpStateOpen::ProcessSubOpenState(A2dpAvdtMsgData msgData, uint8_t role, int cmd)
{
    LOG_INFO("[A2dpStateOpen]%{public}s cmd(%{public}d)\n", __func__, cmd);

    A2dpAvdtp avdtp(role);
    uint8_t label = 0;

    switch (cmd) {
        case EVT_GET_ALLCAP_REQ:
            avdtp.GetAllCapabilityReq(msgData.stream.addr, msgData.stream.acpSeid, label);
            break;
        case EVT_GET_CAP_REQ:
            avdtp.GetCapabilityReq(msgData.stream.addr, msgData.stream.acpSeid, label);
            break;
        case EVT_TIME_OUT:
            ProcessTimeout(msgData.stream.addr, role);
            break;
        case EVT_SUSPEND_REQ:
            ProcessSuspendReq(msgData.stream.handle, role);
            break;
        case EVT_SUSPEND_IND:
            ProcessSuspendInd(msgData, role);
            break;
        case EVT_SUSPEND_CFM:
            ProcessSuspendCfm(msgData, role);
            break;
        default:
            break;
    }
}

void A2dpStateOpen::ProcessCloseInd(A2dpAvdtMsgData msgData, uint8_t role)
{
    LOG_INFO("[A2dpStateOpen]%{public}s\n", __func__);

    A2dpAvdtp avdtp(role);

    SetStateName(A2DP_PROFILE_CLOSING);
    avdtp.CloseRsp(msgData.stream.handle, msgData.stream.label, 0);
}

static void StartPeerDelayReport(const BtAddr &addr, uint8_t role)
{
    if ((role != A2DP_ROLE_SINK) && (role != A2DP_ROLE_SOURCE)) {
        return;
    }
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateStreaming]%{public}s Failed to get profile instance\n", __func__);
        return;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(addr);
    if (peer != nullptr) {
        peer->StartDelayReportTimer();
    }
}

static void StopPeerDelayReport(const BtAddr &addr, uint8_t role)
{
    if ((role != A2DP_ROLE_SINK) && (role != A2DP_ROLE_SOURCE)) {
        return;
    }
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        return;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(addr);
    if (peer != nullptr) {
        peer->StopDelayReportTimer();
    }
}

static void SendDelayReport(A2dpAvdtMsgData msgData, uint8_t role)
{
    if (role != A2DP_ROLE_SINK || msgData.stream.handle == 0) {
        return;
    }
    A2dpAvdtp avdtp(role);
    uint8_t label = 0;
    avdtp.DelayReq(msgData.stream.handle, label, A2DP_DELAY_REPORT_VALUE);
}

void A2dpStateOpen::ProcessStartInd(A2dpAvdtMsgData msgData, uint8_t role)
{
    LOG_INFO("[A2dpStateOpen]%{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    uint8_t gavdpRole = A2DP_ROLE_ACP;
    A2dpAvdtp avdtp(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateOpen]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    if (avdtp.StartRsp(msgData.stream.handle, msgData.stream.label, 0, 0) != AVDT_SUCCESS) {
        SetStateName(A2DP_PROFILE_OPEN);
        profile->AudioStateChangedNotify(msgData.stream.addr, A2DP_NOT_PLAYING, (void *)&gavdpRole);
        StopPeerDelayReport(msgData.stream.addr, role);
        return;
    }
    SetStateName(A2DP_PROFILE_STREAMING);
    profile->AudioStateChangedNotify(msgData.stream.addr, A2DP_IS_PLAYING, (void *)&gavdpRole);
    if (role == A2DP_ROLE_SOURCE) {
        profile->NotifyEncoder(msgData.stream.addr);
    } else {
        profile->NotifyDecoder(msgData.stream.addr);
    }
    StartPeerDelayReport(msgData.stream.addr, role);
}

void A2dpStateOpen::ProcessDisconnectInd(BtAddr addr, uint16_t handle, uint8_t role)
{
    LOG_INFO("[A2dpStateOpen]%{public}s\n", __func__);

    CallbackParameter param = {A2DP_ROLE_ACP, false, handle};
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateOpen]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    EraseStreamStartedHandles(handle);

    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_OFF, addr);
    }

    SetStateName(A2DP_PROFILE_IDLE);
    profile->ConnectStateChangedNotify(addr, STREAM_DISCONNECT, (void *)&param);
}

void A2dpStateOpen::ProcessDisconnectReq(BtAddr addr, uint8_t role)
{
    LOG_INFO("[A2dpStateOpen]%{public}s\n", __func__);

    A2dpAvdtp avdtp(role);

    A2dpProfile *profile = GetProfileInstance(role);
    if (profile != nullptr) {
        std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(addr);
        if (peer != nullptr) {
            EraseStreamStartedHandles(peer->GetStreamHandle());
        }
    }

    SetStateName(A2DP_PROFILE_CLOSING);
    avdtp.DisconnectReq(addr);
}

void A2dpStateOpen::ProcessReconfigCfm(BtAddr addr, uint8_t role, uint16_t handle)
{
    LOG_INFO("[A2dpStateOpen]%{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    A2dpAvdtp avdtp(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateOpen]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(addr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpStateOpen]%{public}s Peer not found for address\n", __func__);
        return;
    }
    peer->SetRestart(false);
    if (A2dpStackGetInject().isRejectAvdtpReconfigure && A2dpStackGetInject().isRejectAvdtpReconfigure(addr)) {
        LOG_ERROR("[A2dpStateOpen]%{public}s The remote device is disable to reconfigure\n", __func__);
        avdtp.CloseReq(handle);
        return;
    }
    profile->CodecChangedNotify(addr, nullptr);

    if (profile->IsActiveDevice(addr)) {
        uint8_t label = 0;
        avdtp.StartReq(handle, label);
    }
}

void A2dpStateOpen::ProcessCloseCfm(BtAddr addr, uint8_t role)
{
    LOG_INFO("[A2dpStateOpen]%{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateOpen]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    SetStateName(A2DP_PROFILE_IDLE);
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(addr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpStateOpen]%{public}s Peer not found for address\n", __func__);
        return;
    }

    EraseStreamStartedHandles(peer->GetStreamHandle());
    if (peer->GetRestart()) {
        peer->UpdateConfigure();
    }
    if (!profile->HasOpen() && profile->GetDisableTag()) {
        profile->Disable();
    }
}

void A2dpStateOpen::ProcessStartCfm(BtAddr addr, uint8_t role)
{
    LOG_INFO("[A2dpStateOpen]%{public}s\n", __func__);
    LOG_INFO("[StartDiag] Open::ProcessStartCfm entered, role[%{public}u]", role);

    A2dpProfile *profile = GetProfileInstance(role);
    uint8_t gavdpRole = A2DP_ROLE_INT;
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateOpen]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    SetStateName(A2DP_PROFILE_STREAMING);
    profile->AudioStateChangedNotify(addr, A2DP_IS_PLAYING, (void *)&gavdpRole);

    if (role == A2DP_ROLE_SOURCE) {
        profile->NotifyEncoder(addr);
    } else {
        profile->NotifyDecoder(addr);
    }
    StartPeerDelayReport(addr, role);
}

void A2dpStateOpen::ProcessDelayReportInd(A2dpAvdtMsgData msgData, uint8_t role) const
{
    LOG_INFO("[A2dpStateOpen]%{public}s\n", __func__);
    if (role == A2DP_ROLE_SINK) {
        LOG_INFO("[A2dpStateOpen]%{public}s sink role does not handle delay report ind return.", __func__);
        return;
    }

    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateOpen]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    BtAddr addr = msgData.delayReportInfo.addr;
    uint16_t value = msgData.delayReportInfo.delayValue;
    profile->DelayReportNotify(addr, value);
}

void A2dpStateOpen::ProcessTimeout(BtAddr addr, uint8_t role)
{
    LOG_INFO("[A2dpStateOpen]%{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    std::shared_ptr<A2dpProfilePeer> peer = (profile != nullptr) ? profile->FindPeerByAddress(addr) : nullptr;
    if ((role == A2DP_ROLE_SOURCE) && (peer != nullptr) && (peer->GetStreamHandle() != 0)) {
        uint8_t retryCount = peer->IncStartRetry();
        if (retryCount <= A2DP_START_RETRY_MAX) {
            A2dpAvdtp retryAvdtp(role);
            uint8_t retryLabel = 0;
            uint16_t ret = retryAvdtp.StartReq(peer->GetStreamHandle(), retryLabel);
            LOG_WARN("[StreamHealDiag] START no response, retry(%{public}u/%{public}u) handle[%{public}u] "
                "ret[%{public}u]",
                retryCount, A2DP_START_RETRY_MAX, peer->GetStreamHandle(), ret);
            peer->SetSignalingTimer(A2DP_START_RETRY_TIMEOUT_MS, false);
            return;
        }
        LOG_ERROR("[StreamHealDiag] START still no response after %{public}u retries handle[%{public}u], disconnect",
            retryCount, peer->GetStreamHandle());
    }

    A2dpAvdtp avdtp(role);

    SetStateName(A2DP_PROFILE_CLOSING);
    avdtp.DisconnectReq(addr);
}

void A2dpStateOpen::ProcessSuspendReq(uint16_t handle, uint8_t role)
{
    uint8_t label = 0;
    LOG_INFO("[A2dpStateOpen]%{public}s role(%{public}u)\n", __func__, role);

    A2dpAvdtp avdtp(role);
    avdtp.SuspendReq(handle, label);
}

void A2dpStateOpen::ProcessSuspendInd(A2dpAvdtMsgData msgData, uint8_t role)
{
    LOG_INFO("[A2dpStateOpen]%{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    uint8_t gavdpRole = A2DP_ROLE_ACP;
    A2dpAvdtp avdtp(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateOpen]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    if (avdtp.SuspendRsp(msgData.stream.handle, msgData.stream.label, 0, 0) == AVDT_SUCCESS) {
        profile->AudioStateChangedNotify(msgData.stream.addr, A2DP_NOT_PLAYING, (void *)&gavdpRole);
    }
}

void A2dpStateOpen::ProcessSuspendCfm(A2dpAvdtMsgData msgData, uint8_t role)
{
    uint8_t label = 0;
    LOG_INFO("[A2dpStateOpen]%{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    uint8_t gavdpRole = A2DP_ROLE_INT;
    A2dpAvdtp avdtp(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateOpen]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_ON, msgData.stream.addr);
    }

    profile->AudioStateChangedNotify(msgData.stream.addr, A2DP_NOT_PLAYING, (void *)&gavdpRole);
    if (!profile->IsActiveDevice(msgData.stream.addr)) {
        std::shared_ptr<A2dpProfilePeer> activePeer = profile->FindPeerByAddress(profile->GetActivePeer());
        if (activePeer != nullptr) {
            profile->Start(activePeer->GetStreamHandle());
        }
    }
    if (profile->GetDisableTag()) {
        profile->CloseAll();
    }

    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(msgData.stream.addr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpStateOpen]%{public}s Peer not found for address\n", __func__);
        return;
    }

    if (peer->GetRestart()) {
        avdtp.ReconfigureReq(msgData.stream.handle, peer->GetReconfig(), label);
    }
}

void A2dpStateStreaming::Entry()
{
    LOG_INFO("[A2dpStateStreaming]%{public}s\n", __func__);
    auto &inject = A2dpStackGetInject();
    if (inject.streamingStarted) {
        inject.streamingStarted();
    }
}

void A2dpStateStreaming::Exit()
{
    LOG_INFO("[A2dpStateStreaming]%{public}s\n", __func__);
    auto &inject = A2dpStackGetInject();
    if (inject.streamingStopped) {
        inject.streamingStopped();
    }
}

bool A2dpStateStreaming::Dispatch(const utility::Message &msg)
{
    LOG_INFO("[AvdtDiag] Streaming dispatch event[%{public}u]", msg.what_);
    LOG_INFO("[A2dpStateStreaming]%{public}s\n", __func__);
    if (msg.arg2_ == nullptr) {
        LOG_ERROR("[A2dpStateStreaming]%{public}s input error parameter\n", __func__);
        return false;
    }
    A2dpAvdtMsgData msgData = (static_cast<A2dpAvdtMsg *>(msg.arg2_))->a2dpMsg;
    uint8_t role = (static_cast<A2dpAvdtMsg *>(msg.arg2_))->role;

    switch (msg.what_) {
        case EVT_GET_ALLCAP_REQ:
        case EVT_GET_CAP_REQ:
        case EVT_CLOSE_IND:
        case EVT_CLOSE_REQ:
            HandleStreamingAvdtpCmd(msg.what_, msgData, role);
            break;
        case EVT_SUSPEND_IND:
            ProcessSuspendInd(msgData, role);
            break;
        case EVT_DISCONNECT_IND:
            ProcessDisconnectInd(msgData.stream.addr, msgData.stream.handle, role);
            break;
        case EVT_DISCONNECT_REQ:
            ProcessDisconnectReq(msgData.connectInfo.addr, role);
            break;
        case EVT_SUSPEND_REQ:
            ProcessSuspendReq(msgData.stream.handle, role);
            break;
        case EVT_CLOSE_CFM:
            ProcessCloseCfm(msgData.stream.addr, role);
            break;
        case EVT_SUSPEND_CFM:
            ProcessSuspendCfm(msgData, role);
            break;
        case EVT_WRITE_CFM:
            ProcessWriteCfm(msgData, role);
            break;
        default:
            ProcessSubStreamingState(msgData, role, msg.what_);
            break;
    }
    return true;
}

void A2dpStateStreaming::HandleStreamingAvdtpCmd(int cmd, A2dpAvdtMsgData msgData, uint8_t role)
{
    A2dpAvdtp avdtp(role);
    uint8_t label = 0;
    switch (cmd) {
        case EVT_GET_ALLCAP_REQ:
            avdtp.GetAllCapabilityReq(msgData.stream.addr, msgData.stream.acpSeid, label);
            break;
        case EVT_GET_CAP_REQ:
            avdtp.GetCapabilityReq(msgData.stream.addr, msgData.stream.acpSeid, label);
            break;
        case EVT_CLOSE_IND:
            StopPeerDelayReport(msgData.stream.addr, role);
            SetStateName(A2DP_PROFILE_IDLE);
            avdtp.CloseRsp(msgData.stream.handle, msgData.stream.label, 0);
            break;
        case EVT_CLOSE_REQ:
            avdtp.CloseReq(msgData.stream.handle);
            break;
        default:
            break;
    }
}

void A2dpStateStreaming::SetStateName(std::string state)
{
    std::lock_guard<std::recursive_mutex> lock(g_stateMutex);
    Transition(state);
}

void A2dpStateStreaming::ProcessSubStreamingState(A2dpAvdtMsgData msgData, uint8_t role, int cmd)
{
    uint8_t label = 0;
    LOG_INFO("[A2dpStateStreaming]%{public}s cmd(%{public}d)\n", __func__, cmd);

    A2dpAvdtp avdtp(role);
    switch (cmd) {
        case EVT_DELAY_IND:
            ProcessDelayReportInd(msgData, role);
            break;
        case EVT_DELAY_REQ:
            if (role == A2DP_ROLE_SOURCE) {
                A2dpProfile *streamProfile = GetProfileInstance(role);
                uint8_t streamRole = A2DP_ROLE_INT;
                if (streamProfile != nullptr) {
                    streamProfile->AudioStateChangedNotify(msgData.stream.addr, A2DP_IS_PLAYING,
                        static_cast<void *>(&streamRole));
                }
            } else {
                SendDelayReport(msgData, role);
            }
            break;
        case EVT_START_REQ:
            LOG_INFO("[A2dpStateStreaming]%{public}s EVT_START_REQ\n", __func__);
            avdtp.StartReq(msgData.stream.handle, label);
            break;
        case EVT_START_IND:
            LOG_INFO("[A2dpStateStreaming]%{public}s EVT_START_IND)\n", __func__);
            ProcessStartInd(msgData, role);
            break;
        case EVT_START_CFM:
            LOG_INFO("[A2dpStateStreaming]%{public}s EVT_START_CFM)\n", __func__);
            ProcessStartCfm(msgData.stream.addr, role);
            break;
        default:
            break;
    }
}

void A2dpStateStreaming::ProcessStartInd(A2dpAvdtMsgData msgData, uint8_t role)
{
    LOG_INFO("[A2dpStateStreaming] ProcessStartInd %{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    uint8_t gavdpRole = A2DP_ROLE_ACP;
    A2dpAvdtp avdtp(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateStreaming]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    if (avdtp.StartRsp(msgData.stream.handle, msgData.stream.label, 0, 0) == AVDT_SUCCESS) {
        profile->AudioStateChangedNotify(msgData.stream.addr, A2DP_IS_PLAYING, (void *)&gavdpRole);
        if (role == A2DP_ROLE_SOURCE) {
            profile->NotifyEncoder(msgData.stream.addr);
        } else {
            profile->NotifyDecoder(msgData.stream.addr);
        }
    } else {
        StopPeerDelayReport(msgData.stream.addr, role);
        SetStateName(A2DP_PROFILE_OPEN);
        profile->AudioStateChangedNotify(msgData.stream.addr, A2DP_NOT_PLAYING, (void *)&gavdpRole);
    }
}

void A2dpStateStreaming::ProcessStartCfm(BtAddr addr, uint8_t role)
{
    LOG_INFO("[A2dpStateStreaming] ProcessStartCfm %{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    uint8_t gavdpRole = A2DP_ROLE_INT;
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateStreaming]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    profile->AudioStateChangedNotify(addr, A2DP_IS_PLAYING, (void *)&gavdpRole);

    if (role == A2DP_ROLE_SOURCE) {
        profile->NotifyEncoder(addr);
    } else {
        profile->NotifyDecoder(addr);
    }
}

void A2dpStateStreaming::ProcessSuspendInd(A2dpAvdtMsgData msgData, uint8_t role)
{
    LOG_INFO("[A2dpStateStreaming]%{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    uint8_t gavdpRole = A2DP_ROLE_ACP;
    A2dpAvdtp avdtp(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateStreaming]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    if (avdtp.SuspendRsp(msgData.stream.handle, msgData.stream.label, 0, 0) == AVDT_SUCCESS) {
        StopPeerDelayReport(msgData.stream.addr, role);
        SetStateName(A2DP_PROFILE_OPEN);
        profile->AudioStateChangedNotify(msgData.stream.addr, A2DP_NOT_PLAYING, (void *)&gavdpRole);
    }
}

void A2dpStateStreaming::ProcessSuspendCfm(A2dpAvdtMsgData msgData, uint8_t role)
{
    uint8_t label = 0;
    LOG_INFO("[A2dpStateStreaming]%{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    uint8_t gavdpRole = A2DP_ROLE_INT;
    A2dpAvdtp avdtp(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateStreaming]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_ON, msgData.stream.addr);
    }
    StopPeerDelayReport(msgData.stream.addr, role);
    SetStateName(A2DP_PROFILE_OPEN);
    profile->AudioStateChangedNotify(msgData.stream.addr, A2DP_NOT_PLAYING, (void *)&gavdpRole);
    if (!profile->IsActiveDevice(msgData.stream.addr)) {
        std::shared_ptr<A2dpProfilePeer> activePeer = profile->FindPeerByAddress(profile->GetActivePeer());
        if (activePeer != nullptr) {
            profile->Start(activePeer->GetStreamHandle());
        }
    }
    if (profile->GetDisableTag()) {
        profile->CloseAll();
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(msgData.stream.addr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpStateStreaming]%{public}s Peer not found for address\n", __func__);
        return;
    }
    if (peer->GetRestart()) {
        avdtp.ReconfigureReq(msgData.stream.handle, peer->GetReconfig(), label);
    }
}

void A2dpStateStreaming::ProcessWriteCfm(A2dpAvdtMsgData msgData, uint8_t role)
{
    LOG_INFO("[A2dpStateStreaming]%{public}s\n", __func__);
    (void)role;
}

void A2dpStateStreaming::ProcessDisconnectReq(BtAddr addr, uint8_t role)
{
    LOG_INFO("[A2dpStateStreaming]%{public}s\n", __func__);

    A2dpAvdtp avdtp(role);

    A2dpProfile *profile = GetProfileInstance(role);
    if (profile != nullptr) {
        std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(addr);
        if (peer != nullptr) {
            EraseStreamStartedHandles(peer->GetStreamHandle());
        }
    }

    StopPeerDelayReport(addr, role);
    SetStateName(A2DP_PROFILE_CLOSING);
    avdtp.DisconnectReq(addr);
    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_IDLE, addr);
    }
}

void A2dpStateStreaming::ProcessSuspendReq(uint16_t handle, uint8_t role)
{
    uint8_t label = 0;
    LOG_INFO("[A2dpStateStreaming]%{public}s role(%{public}u) handle(%{public}u)\n", __func__, role, handle);

    A2dpAvdtp avdtp(role);
    avdtp.SuspendReq(handle, label);
}

void A2dpStateStreaming::ProcessDisconnectInd(BtAddr addr, uint16_t handle, uint8_t role)
{
    LOG_INFO("[A2dpStateStreaming]%{public}s\n", __func__);

    CallbackParameter param = {A2DP_ROLE_ACP, false, handle};
    A2dpProfile *profile = GetProfileInstance(role);
    uint8_t gavdpRole = A2DP_ROLE_ACP;
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateStreaming]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    EraseStreamStartedHandles(handle);

    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_OFF, addr);
    }
    StopPeerDelayReport(addr, role);
    SetStateName(A2DP_PROFILE_IDLE);
    profile->AudioStateChangedNotify(addr, A2DP_NOT_PLAYING, (void *)&gavdpRole);
    profile->ConnectStateChangedNotify(addr, STREAM_DISCONNECT, (void *)&param);
}

void A2dpStateStreaming::ProcessCloseCfm(BtAddr addr, uint8_t role)
{
    LOG_INFO("[A2dpStateStreaming]%{public}s\n", __func__);

    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateStreaming]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_IDLE, addr);
    }

    SetStateName(A2DP_PROFILE_IDLE);
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(addr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpStateStreaming]%{public}s Peer not found for address\n", __func__);
        return;
    }

    EraseStreamStartedHandles(peer->GetStreamHandle());
    peer->StopDelayReportTimer();

    if (peer->GetRestart()) {
        peer->UpdateConfigure();
    }
}

void A2dpStateStreaming::ProcessDelayReportInd(A2dpAvdtMsgData msgData, uint8_t role) const
{
    LOG_INFO("[A2dpStateStreaming]%{public}s\n", __func__);
    if (role == A2DP_ROLE_SINK) {
        LOG_INFO("[A2dpStateStreaming]%{public}s sink role does not handle delay report ind return.", __func__);
        return;
    }

    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateStreaming]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    BtAddr addr = msgData.delayReportInfo.addr;
    uint16_t value = msgData.delayReportInfo.delayValue;
    profile->DelayReportNotify(addr, value);
}

bool A2dpStateClosing::Dispatch(const utility::Message &msg)
{
    LOG_INFO("[AvdtDiag] Closing dispatch event[%{public}u]", msg.what_);
    LOG_INFO("[A2dpStateClosing]%{public}s\n", __func__);

    if (msg.arg2_ == nullptr) {
        LOG_ERROR("[A2dpStateClosing]%{public}s input error parameter\n", __func__);
        return false;
    }

    A2dpAvdtMsgData msgData = (static_cast<A2dpAvdtMsg *>(msg.arg2_))->a2dpMsg;
    uint8_t role = (static_cast<A2dpAvdtMsg *>(msg.arg2_))->role;

    switch (msg.what_) {
        case EVT_DISCONNECT_IND:
            ProcessDisconnectInd(msgData.stream.addr, msgData.stream.handle, role);
            break;
        case EVT_CLOSE_TRANS_IND:
            ProcessCloseStreamInd(msgData.stream.addr, msgData.stream.handle, role);
            break;
        case EVT_CLOSE_IND: {
            A2dpAvdtp avdtp(role);
            StopPeerDelayReport(msgData.stream.addr, role);
            avdtp.CloseRsp(msgData.stream.handle, msgData.stream.label, 0);
            ProcessDisconnectInd(msgData.stream.addr, msgData.stream.handle, role);
            break;
        }
        case EVT_TIME_OUT:
            LOG_WARN("[A2dpStateClosing]%{public}s timeout, force cleanup to idle\n", __func__);
            StopPeerDelayReport(msgData.stream.addr, role);
            ProcessDisconnectInd(msgData.stream.addr, msgData.stream.handle, role);
            break;
        case EVT_DISCONNECT_CFM:
            ProcessDisconnectCfm(msgData.stream.addr, msgData.stream.handle, role);
            break;
        default:
            break;
    }
    return true;
}

void A2dpStateClosing::SetStateName(std::string state)
{
    std::lock_guard<std::recursive_mutex> lock(g_stateMutex);
    Transition(state);
}

void A2dpStateClosing::ProcessCloseStreamInd(BtAddr addr, uint16_t handle, uint8_t role)
{
    LOG_INFO("[A2dpStateClosing]%{public}s\n", __func__);
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateClosing]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    EraseStreamStartedHandles(handle);

    SetStateName(A2DP_PROFILE_IDLE);
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(addr);
    if (peer == nullptr) {
        LOG_INFO("[A2dpStateClosing]%{public}s peer already gone, nothing to re-arm\n", __func__);
        return;
    }
    peer->SetCurrentCmd(EVT_DISCONNECT_IND);
    peer->SetSignalingTimer(A2DP_ACCEPT_SIGNALLING_TIMEOUT_MS, false);
}

void A2dpStateClosing::ProcessDisconnectInd(BtAddr addr, uint16_t handle, uint8_t role)
{
    LOG_INFO("[A2dpStateClosing]%{public}s\n", __func__);

    CallbackParameter param = {A2DP_ROLE_INT, false, handle};
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateClosing]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    EraseStreamStartedHandles(handle);

    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_OFF, addr);
    }

    SetStateName(A2DP_PROFILE_IDLE);
    profile->ConnectStateChangedNotify(addr, STREAM_DISCONNECT, (void *)&param);
}

void A2dpStateClosing::ProcessDisconnectCfm(BtAddr addr, uint16_t handle, uint8_t role)
{
    LOG_INFO("[A2dpStateClosing]%{public}s\n", __func__);

    CallbackParameter param = {A2DP_ROLE_INT, true, handle};
    uint8_t gavdpRole = A2DP_ROLE_INT;
    A2dpProfile *profile = GetProfileInstance(role);
    if (profile == nullptr) {
        LOG_ERROR("[A2dpStateClosing]%{public}s Failed to get profile instance\n", __func__);
        return;
    }

    EraseStreamStartedHandles(handle);

    if (role == A2DP_ROLE_SOURCE) {
        NotifyA2dpPowerStatus(A2DP_POWER_STATUS_CONNECT_OFF, addr);
    }

    SetStateName(A2DP_PROFILE_IDLE);
    profile->AudioStateChangedNotify(addr, A2DP_NOT_PLAYING, (void *)&gavdpRole);
    profile->ConnectStateChangedNotify(addr, STREAM_DISCONNECT, (void *)&param);
}

const std::string A2dpStateMachine::GetStateName(void) const
{
    std::lock_guard<std::recursive_mutex> lock(g_stateMutex);
    return GetState()->Name();
}
} // namespace bluetooth
} // namespace OHOS
