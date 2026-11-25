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

#include "a2dp_profile.h"
#include "a2dp_avdtp.h"
#include "a2dp_source.h"
#include "a2dp_stack_env.h"
#include "avdtp/avdtp_ctrl.h"
#include "log.h"
#include "log_util.h"
#include "packet.h"
#include "securec.h"
#include <cstring>
#include <vector>

namespace OHOS {
namespace bluetooth {
const int BIT_MOVE8 = 8;
bool A2dpProfile::g_registGap = false;
namespace {
std::mutex g_profileMutex;
constexpr int SDP_TIMEOUT_MS = 12000;
constexpr int SDP_MAX_RETRY = 2;
constexpr uint32_t MAX_STALE_RECOVER_TIMES = 1;
constexpr int BRING_UP_INTERVAL_MS = 2000;
constexpr uint32_t BRING_UP_MAX_TRIES = 5;

std::atomic<uint32_t> g_sdpTimeoutSeq{0};

bool IsValidPeerAddr(const BtAddr &addr)
{
    for (size_t i = 0; i < sizeof(addr.addr); i++) {
        if (addr.addr[i] != 0) {
            return true;
        }
    }
    return false;
}
}
void A2dpProfile::SdpTimeoutDropPeer(const BtAddr &addr)
{
    LOG_ERROR("[A2dpSdp] no SDP response after %{public}d retries, drop peer and notify disconnect", SDP_MAX_RETRY);
    StopSdpTimeoutTimer(addr);
    DeletePeer(addr);
    CallbackParameter param = {A2DP_ROLE_INT, true, 0};
    ConnectStateChangedNotify(addr, STREAM_DISCONNECT, (void *)&param);
}

bool A2dpProfile::SdpTimeoutHandleRetryResult(const BtAddr &addr, int retryRet)
{
    int attempts = 0;
    {
        std::lock_guard<std::mutex> lock(sdpTimerMutex_);
        auto it = sdpStates_.find(BtAddrToString(addr));
        if (it != sdpStates_.end()) {
            attempts = it->second->retryAttempts;
        }
    }
    LOG_WARN("[A2dpSdpDiag] no SDP response in %{public}d ms, retry %{public}d/%{public}d ret=%{public}d",
        SDP_TIMEOUT_MS, attempts, SDP_MAX_RETRY, retryRet);
    if (retryRet != BT_SUCCESS) {
        return false;
    }
    StartSdpTimeoutTimer(addr, false);
    return true;
}

int A2dpProfile::RegisterServiceSecurity(GAP_ServiceConnectDirection direction, GAP_Service serviceId,
                                         GAP_SecMultiplexingProtocol protocolId, GapSecChannel channelId,
                                         uint16_t securityMode)
{
    LOG_INFO("[A2dpGap]%{public}s\n", __func__);

    GapServiceSecurityInfo securityInfo = {direction, serviceId, protocolId, channelId};
    int ret = GAPIF_RegisterServiceSecurity(nullptr, &securityInfo, securityMode);

    return ret;
}

int A2dpProfile::DeregisterServiceSecurity(GAP_ServiceConnectDirection direction, GAP_Service serviceId)
{
    LOG_INFO("[A2dpGap]%{public}s\n", __func__);

    GapServiceSecurityInfo securityInfo = {direction, serviceId, SEC_PROTOCOL_L2CAP, {AVDT_PSM}};
    int ret = GAPIF_DeregisterServiceSecurity(nullptr, &securityInfo);

    return ret;
}

A2dpProfile::A2dpProfile(const uint8_t role)
{
    LOG_INFO("[A2dpProfile]%{public}s role(%u)\n", __func__, role);

    role_ = role;
    sdpInstance_.SetProfileRole(role_);

    packetQueue_ = QueueCreate(GAVDP_MAX_PCM_FRAME_NUM_PER_TICK *GAVDP_FRAME_THREE);
    packetQueueUsable_ = (packetQueue_ != nullptr);
    if (!packetQueueUsable_) {
        LOG_ERROR("[A2dpProfile]%{public}s QueueCreate failed, profile is unusable\n", __func__);
    }
}

A2dpProfile::~A2dpProfile()
{
    LOG_INFO("[A2dpProfile]%{public}s\n", __func__);

    StopAllSdpTimeoutTimers();
    StopAllBringUpWatchdogs();

    std::vector<std::shared_ptr<A2dpProfilePeer>> peerList;
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        for (const auto &it : peers_) {
            peerList.push_back(it.second);
        }
        peers_.clear();
    }
    if (packetQueueUsable_ && packetQueue_ != nullptr) {
        QueueDelete(packetQueue_, CleanPacketData);
        packetQueue_ = nullptr;
    }
}

void A2dpProfile::FlushPacketQueue()
{
    if (!packetQueueUsable_ || packetQueue_ == nullptr) {
        return;
    }
    QueueFlush(packetQueue_, CleanPacketData);
}

uint8_t A2dpProfile::GetRole() const
{
    std::lock_guard<std::mutex> lock(g_profileMutex);

    LOG_INFO("[A2dpProfile]%{public}s role(%u)\n", __func__, role_);

    return role_;
}

bool A2dpProfile::GetProfileEnable() const
{
    std::lock_guard<std::mutex> lock(g_profileMutex);

    return enable_;
}

void A2dpProfile::SetProfileEnable(bool value)
{
    std::lock_guard<std::mutex> lock(g_profileMutex);

    LOG_INFO("[A2dpProfile]%{public}s enableValue(%{public}d)\n", __func__, value);

    enable_ = value;
}

void A2dpProfile::SetActivePeer(const BtAddr &peer)
{
    LOG_INFO("[A2dpProfile]%{public}s\n", __func__);
    std::lock_guard<std::mutex> lock(g_profileMutex);
    activePeer_ = peer;
}

BtAddr A2dpProfile::GetActivePeer() const
{
    LOG_INFO("[A2dpProfile]%{public}s\n", __func__);
    std::lock_guard<std::mutex> lock(g_profileMutex);
    return activePeer_;
}

bool A2dpProfile::RegisterGapSecurity()
{
    if (GetGapRegisterInfo()) {
        return true;
    }
    UpdateGapRegisterInfo(true);
    int inRet = RegisterServiceSecurity(INCOMING, GAVDP_ACP, SEC_PROTOCOL_L2CAP, {.l2capPsm = AVDT_PSM},
        GAP_SEC_IN_AUTHENTICATION | GAP_SEC_OUT_AUTHENTICATION);
    int outRet = RegisterServiceSecurity(OUTGOING, GAVDP_INT, SEC_PROTOCOL_L2CAP, {.l2capPsm = AVDT_PSM},
        GAP_SEC_IN_AUTHENTICATION | GAP_SEC_OUT_AUTHENTICATION);
    if (inRet == BT_SUCCESS && outRet == BT_SUCCESS) {
        return true;
    }
    LOG_ERROR("[A2dpProfile]Enable RegisterServiceSecurity failed in(%{public}d) out(%{public}d)", inRet, outRet);
    if (inRet == BT_SUCCESS) {
        DeregisterServiceSecurity(INCOMING, GAVDP_ACP);
    }
    if (outRet == BT_SUCCESS) {
        DeregisterServiceSecurity(OUTGOING, GAVDP_INT);
    }
    UpdateGapRegisterInfo(false);
    return false;
}

void A2dpProfile::Enable()
{
    HILOGI("[A2dpProfile]Enable enter, role=%{public}u", GetRole());
    AvdtRegisterParam avdtRcb = {};
    uint8_t role = GetRole();
    A2dpAvdtp avdtpInstance(role);
    avdtRcb.mtu = A2DP_MAX_AVDTP_MTU_SIZE;
    avdtRcb.role = (role == A2DP_ROLE_SOURCE) ? AVDT_ROLE_SRC : AVDT_ROLE_SNK;
    LOG_INFO("[A2dpProfile]Enable register avdt role=%{public}u avdtRole=%{public}u",
        role, avdtRcb.role);
    if (GetProfileEnable()) {
        return;
    }
    SetDisableTag(false);
    avdtpInstance.RegisterAvdtp(avdtRcb);

    if (!RegisterGapSecurity()) {
        return;
    }

    static bool srcSepRegistered = false;
    static bool snkSepRegistered = false;
    bool &sepRegistered = (role == A2DP_ROLE_SOURCE) ? srcSepRegistered : snkSepRegistered;
    if (!sepRegistered) {
        if (!CreateSEPConfigureInfo(role)) {
            LOG_ERROR("[A2dpProfile]Enable CreateSEPConfigureInfo failed, abort");
            return;
        }
        sepRegistered = true;
        HILOGI("[A2dpProfile]Enable SEP registered for role=%{public}u", role);
    }

    {
        std::lock_guard<std::mutex> lock(g_profileMutex);
        sdpInstance_.RegisterService();
    }
    SetProfileEnable(true);
    HILOGI("[A2dpProfile]Enable done, profileEnable=%{public}d", GetProfileEnable());
}

void A2dpProfile::ProcessAvdtpCallback(const BtAddr &addr, const utility::Message &message)
{
    A2dpAvdtMsg *msg = static_cast<A2dpAvdtMsg *>(message.arg2_);
    uint8_t role = GetRole();
    uint8_t event = msg->event;
    std::shared_ptr<A2dpProfilePeer> peer = FindOrCreatePeer(addr, role);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpService] %{public}s Failed to get peer instance\n", __func__);
        return;
    }
    A2dpAvdtp avdtpInstance(role);
    A2dpAvdtMsg *msgParsed =
        avdtpInstance.ParseAvdtpCallbackContent(msg->handle, addr, msg->event, msg->a2dpMsg.msg, role);

    if (msgParsed != nullptr) {
        msgParsed->role = role;
        utility::Message data(msgParsed->event, 0, msgParsed);
        LOG_INFO("[A2dpProfile] %{public}s cmd(%u)\n", __func__, msgParsed->event);
        peer->GetStateMachine()->ProcessMessage(data);
        delete msgParsed;
        msgParsed = nullptr;
    } else {
        if (event == AVDT_CONNECT_IND_EVT) {
            DeletePeer(addr);
        }
    }
}

bool A2dpProfile::IsSpuriousConnectFailed(const BtAddr &addr)
{
    std::shared_ptr<A2dpProfilePeer> cur = FindPeerByAddress(addr);
    if (cur == nullptr) {
        return false;
    }
    std::string curState = cur->GetStateMachine()->GetStateName();
    if (curState == A2DP_PROFILE_OPEN || curState == A2DP_PROFILE_STREAMING) {
        LOG_WARN("[A2dpProfile] ignore spurious CONNECT_FAILED, peer state=%{public}s",
            curState.c_str());
        return true;
    }
    return false;
}

void A2dpProfile::ConnectStateChangedNotify(const BtAddr &addr, const int state, void *context)
{
    LOG_INFO("[A2dpProfile] %{public}s state(%{public}d)\n", __func__, state);
    switch (state) {
        case STREAM_CONNECT_FAILED:
            if (IsSpuriousConnectFailed(addr)) {
                return;
            }
            ResetDelayValue(addr);
            DeletePeer(addr);
            if (IsActiveDevice(addr)) {
                ClearActiveDevice();
                FlushPacketQueue();
            }
            break;
        case STREAM_DISCONNECT:
            ResetDelayValue(addr);
            DeletePeer(addr);
            if (IsActiveDevice(addr)) {
                ClearActiveDevice();
                FlushPacketQueue();
            }
            break;
        case STREAM_CONNECT:
            SetActivePeer(addr);
            break;
        default:
            break;
    }

    A2dpProfileObserver *callback = a2dpSvcCBack_.load();
    if (callback != nullptr) {
        callback->OnConnectStateChanged(addr, state, context);
    } else {
        LOG_ERROR("[A2dpProfile] %{public}s Can't find observer object \n", __func__);
    }
}

void A2dpProfile::AudioStateChangedNotify(const BtAddr &addr, const int state, void *context) const
{
    LOG_INFO("[A2dpProfile] %{public}s state(%{public}d)\n", __func__, state);
    A2dpProfileObserver *callback = a2dpSvcCBack_.load();
    if (callback != nullptr) {
        callback->OnAudioStateChanged(addr, state, context);
    } else {
        LOG_ERROR("[A2dpProfile] %{public}s Can't find observer object \n", __func__);
    }
}

void A2dpProfile::CodecChangedNotify(const BtAddr &addr, void *context) const
{
    LOG_INFO("[A2dpProfile] %{public}s", __func__);
    std::shared_ptr<A2dpProfilePeer> peer = FindPeerByAddress(addr);

    A2dpProfileObserver *callback = a2dpSvcCBack_.load();
    if (callback != nullptr && peer != nullptr) {
        callback->OnCodecStateChanged(addr, peer->GetCodecStatus(), context);
    } else {
        LOG_ERROR("[A2dpProfile] %{public}s Can't find observer object \n", __func__);
    }
}

int A2dpProfile::SetUserCodecConfigure(const BtAddr &addr, const A2dpSrcCodecInfo &info)
{
    LOG_INFO("[A2dpProfile] %{public}s", __func__);
    int ret;
    std::shared_ptr<A2dpProfilePeer> peer = FindPeerByAddress(addr);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpProfile] %{public}s Can't find the instance of peer\n", __func__);
        ret = RET_BAD_PARAM;
        return ret;
    }

    ret = peer->SetUserCodecConfigure(info);

    return ret;
}

bool A2dpProfile::IsActiveDevice(const BtAddr &addr) const
{
    bool ret = false;
    std::string rawAddress = BtAddrToString(addr);
    std::lock_guard<std::mutex> lock(g_profileMutex);
    std::string activeAddr = BtAddrToString(activePeer_);

    HILOGI("[A2dpProfile] current active address(%{public}s)", GetEncryptAddr(activeAddr).c_str());
    if (strcmp(activeAddr.c_str(), rawAddress.c_str()) == 0) {
        HILOGI("[A2dpProfile] connect address(%{public}s)", GetEncryptAddr(rawAddress).c_str());
        ret = true;
    }
    return ret;
}

void A2dpProfile::ClearActiveDevice()
{
    std::lock_guard<std::mutex> lock(g_profileMutex);

    if (memset_s(&activePeer_, sizeof(BtAddr), 0, sizeof(BtAddr)) != EOK) {
        LOG_ERROR("[gavdp] memset_s failed");
    }
}

bool A2dpProfile::EnableOptionalCodec(const BtAddr &addr, bool value)
{
    LOG_INFO("[A2dpProfile] %{public}s\n", __func__);
    bool ret = true;
    std::shared_ptr<A2dpProfilePeer> peer = FindPeerByAddress(addr);
    if (peer != nullptr) {
        ret = peer->EnableOptionalCodec(value);
    } else {
        LOG_ERROR("[A2dpProfile] %{public}s Can't get the device of peer\n", __func__);
    }

    return ret;
}

void A2dpProfile::NotifyEncoder(const BtAddr &addr) const
{
    LOG_INFO("[A2dpProfile] %{public}s\n", __func__);
    std::shared_ptr<A2dpProfilePeer> peer = FindPeerByAddress(addr);
    if (peer != nullptr) {
        peer->NotifyEncoder();
    } else {
        LOG_ERROR("[A2dpProfile] %{public}s Can't get the device of peer\n", __func__);
    }
}

void A2dpProfile::NotifyDecoder(const BtAddr &addr) const
{
    LOG_INFO("[A2dpProfile] %{public}s\n", __func__);

    std::shared_ptr<A2dpProfilePeer> peer = FindPeerByAddress(addr);
    if (peer != nullptr) {
        peer->NotifyDecoder();
    } else {
        LOG_ERROR("[A2dpProfile] %{public}s Can't get the device of peer\n", __func__);
    }
}

void A2dpProfile::GetRenderPosition(uint32_t &delayValue, uint64_t &sendDataSize, uint32_t &timeStamp)
{
    LOG_INFO("[A2dpProfile] %{public}s\n", __func__);

    delayValue = delayValue_.load();
    auto &inject = A2dpStackGetInject();
    if (inject.getRenderPosition) {
        inject.getRenderPosition(sendDataSize, timeStamp);
    } else {
        sendDataSize = 0;
        timeStamp = 0;
    }
}

bool A2dpProfile::CreateOneSepEntry(AvdtStreamConfig &sepCfg, int codecIndex)
{
    auto &inject = A2dpStackGetInject();
    int value = inject.isCodecSupported ? (inject.isCodecSupported(codecIndex) ? 0x01 : 0x00) : 0x01;
    LOG_INFO("[A2dpProfile] %{public}s codec(%{public}d) value[%{public}d] \n", __func__, codecIndex, value);
    if (!value) {
        return false;
    }
    BuildCodecInfo(static_cast<A2dpCodecIndex>(codecIndex), sepCfg.cfg.codecInfo);
    sepCfg.cfg.numCodec =
        (codecIndex == A2DP_SOURCE_CODEC_INDEX_SBC || codecIndex == A2DP_SINK_CODEC_INDEX_SBC)
        ? A2DP_CODEC_SBC_INFO_LEN
        : A2DP_CODEC_AAC_INFO_LEN;
    sepCfg.codecIndex = codecIndex;
    sepCfg.sinkDataCback = ProcessSinkStream;
    sepCfg.cfg.pscMask = (AVDT_PSC_MSK_TRANS | AVDT_PSC_MSK_DELAY_RPT | AVDT_PSC_MSK_CODEC);
    return true;
}

bool A2dpProfile::CreateSEPConfigureInfo(uint8_t role)
{
    AvdtStreamConfig cfg[AVDT_NUM_SEPS] = {};
    A2dpAvdtp avdtp(role);
    uint8_t number = 0;

    for (int i = A2DP_SOURCE_CODEC_INDEX_SBC; i < A2DP_CODEC_INDEX_MAX; i++) {
        LOG_INFO("[A2dpProfile]%{public}s index (%{public}d)\n", __func__, i);
        cfg[number].sepType = (i < A2DP_SINK_CODEC_INDEX_MIN) ? AVDT_ROLE_SRC : AVDT_ROLE_SNK;
        cfg[number].cfg.mediaType = A2DP_MEDIA_TYPE_AUDIO;
        if (CreateOneSepEntry(cfg[number], i)) {
            number++;
        }
    }
    uint16_t ret = avdtp.RegisterLocalSEP(cfg, number);
    if (ret != AVDT_SUCCESS) {
        LOG_ERROR("[A2dpProfile]%{public}s RegisterLocalSEP failed ret(%{public}u)\n", __func__, ret);
        return false;
    }
    return true;
}

void A2dpProfile::BuildCodecInfo(A2dpCodecIndex index, uint8_t *data)
{
    LOG_INFO("[A2dpProfile]%{public}s index(%u)\n", __func__, index);
    switch (index) {
        case A2DP_SINK_CODEC_INDEX_SBC:
            *data++ = A2DP_CODEC_SBC_INFO_LEN;
            *data++ = A2DP_MEDIA_TYPE_AUDIO;
            *data++ = A2DP_CODEC_TYPE_SBC;
            *data++ = A2DP_SBC_SINK_CAPS.sampleFreq | A2DP_SBC_SINK_CAPS.channelMode;
            *data++ = A2DP_SBC_SINK_CAPS.blockLen | A2DP_SBC_SINK_CAPS.numSubbands | A2DP_SBC_SINK_CAPS.allocatedMethod;
            *data++ = A2DP_SBC_SINK_CAPS.minBitpool;
            *data = A2DP_SBC_SINK_CAPS.maxBitpool;
            break;
        case A2DP_SOURCE_CODEC_INDEX_SBC:
            *data++ = A2DP_CODEC_SBC_INFO_LEN;
            *data++ = A2DP_MEDIA_TYPE_AUDIO;
            *data++ = A2DP_CODEC_TYPE_SBC;
            *data++ = A2DP_SBC_SOURCE_CAPS.sampleFreq | A2DP_SBC_SOURCE_CAPS.channelMode;
            *data++ =
                A2DP_SBC_SOURCE_CAPS.blockLen | A2DP_SBC_SOURCE_CAPS.numSubbands | A2DP_SBC_SOURCE_CAPS.allocatedMethod;
            *data++ = A2DP_SBC_SOURCE_CAPS.minBitpool;
            *data = A2DP_SBC_SOURCE_CAPS.maxBitpool;
            break;
        case A2DP_SINK_CODEC_INDEX_AAC:
        case A2DP_SOURCE_CODEC_INDEX_AAC:
            *data++ = A2DP_CODEC_AAC_INFO_LEN;
            *data++ = A2DP_MEDIA_TYPE_AUDIO;
            *data++ = A2DP_CODEC_TYPE_AAC;
            *data++ = A2DP_AAC_MPEG2_OBJECT_TYPE | A2DP_AAC_MPEG4_LC_OBJECT_TYPE;
            *data++ = A2DP_AAC_SAMPLE_RATE_OCTET1_44100;
            *data++ = (A2DP_AAC_SAMPLE_RATE_OCTET2_48000 >> BIT_MOVE8) | A2DP_AAC_CHANNEL_MODE_OCTET2_DOUBLE |
                      A2DP_AAC_CHANNEL_MODE_OCTET2_SINGLE;
            *data++ = A2DP_AAC_VARIABLE_BIT_RATE_ENABLED;
            *data++ = 0x00;
            *data = A2DP_SAMPLE_BITS_16;
            break;
        default:
            break;
    }
}

void A2dpProfile::Disable()
{
    LOG_INFO("[A2dpProfile]%{public}s enable(%{public}d) role(%u)\n", __func__, GetProfileEnable(), GetRole());

    A2dpAvdtMsg data = {};
    utility::Message msg(EVT_DISCONNECT_REQ, 0, &data);
    uint8_t role = GetRole();

    if (!GetProfileEnable()) {
        return;
    }
    SetProfileEnable(false);
    SetDisableTag(true);

    StopAllBringUpWatchdogs();
    StopAllSdpTimeoutTimers();

    std::vector<std::shared_ptr<A2dpProfilePeer>> peerList;
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        for (const auto &it : peers_) {
            if (it.second != nullptr) {
                peerList.push_back(it.second);
            }
        }
    }

    for (const auto &peer : peerList) {
        if (peer == nullptr) {
            continue;
        }
        data.a2dpMsg.connectInfo.addr = peer->GetPeerAddress();
        data.role = role;
        msg.arg2_ = &data;

        peer->SetCurrentCmd(EVT_DISCONNECT_REQ);
        if (peer->GetStateMachine() != nullptr) {
            peer->GetStateMachine()->ProcessMessage(msg);
        }
    }
    if (GetGapRegisterInfo()) {
        UpdateGapRegisterInfo(false);
        DeregisterServiceSecurity(INCOMING, GAVDP_ACP);
        DeregisterServiceSecurity(OUTGOING, GAVDP_INT);
    }

    {
        std::lock_guard<std::mutex> lock(g_profileMutex);
        sdpInstance_.UnregisterService();
    }
    ClearNumberPeerDevice();

    FlushPacketQueue();
}

A2dpSdpManager &A2dpProfile::GetSDPInstance(void)
{
    std::lock_guard<std::mutex> lock(g_profileMutex);

    return sdpInstance_;
}
ConfigureStream A2dpProfile::GetConfigure() const
{
    LOG_INFO("[A2dpProfile]%{public}s\n", __func__);
    std::lock_guard<std::mutex> lock(g_profileMutex);
    return configureStream_;
}

void A2dpProfile::SetConfigure(const BtAddr &addr)
{
    std::lock_guard<std::mutex> lock(g_profileMutex);

    std::shared_ptr<A2dpProfilePeer> peer = FindPeerByAddress(addr);
    if (peer != nullptr) {
        if (memset_s(&configureStream_, sizeof(ConfigureStream), 0, sizeof(ConfigureStream)) != EOK) {
            LOG_ERROR("[gavdp] memset_s failed");
        }
        configureStream_.cfg = peer->GetPeerCapabilityInfo();
        configureStream_.intSeid = peer->GetIntSeid();
        configureStream_.acpSeid = peer->GetAcpSeid();
        configureStream_.addr = addr;
    }

    LOG_INFO("[A2dpProfile]%{public}s AcpSeid(%u) intseid(%u)\n", __func__, configureStream_.acpSeid,
             configureStream_.intSeid);
}

int A2dpProfile::Connect(const BtAddr &device)
{
    LOG_INFO("[A2dpProfile]%{public}s\n", __func__);

    uint8_t role = GetRole();
    A2dpProfile *a2dpInstance = GetProfileInstance(role);
    if (a2dpInstance == nullptr) {
        LOG_ERROR("[A2dpProfile]%{public}s Can't find the instance of profile\n", __func__);
        return A2DP_BADPARAM;
    }
    if (FindOrCreatePeer(device, role) == nullptr) {
        LOG_ERROR("[A2dpProfile]%{public}s Can't create peer instance\n", __func__);
        return A2DP_BADPARAM;
    }
    int sdpRet = GetSDPInstance().FindSnkService(device, a2dpInstance, A2dpProfilePeer::SDPServiceCallback);
    if (sdpRet != BT_SUCCESS) {
        LOG_WARN("[A2dpProfile]%{public}s SDP_ServiceSearch Error\n", __func__);
        CallbackParameter param = {A2DP_ROLE_INT, true, 0};
        ConnectStateChangedNotify(device, STREAM_CONNECT_FAILED, (void *)&param);
        return A2DP_BADPARAM;
    }
    LOG_INFO("[A2dpTrace]%{public}s issued FindSnkService, sdpRet=%{public}d\n", __func__, sdpRet);
    StartSdpTimeoutTimer(device);
    return A2DP_SUCCESS;
}

void A2dpProfile::ProcessSDPCallback(const BtAddr &addr, uint8_t result)
{
    StopSdpTimeoutTimer(addr);
    if (result != A2DP_SUCCESS) {
        CallbackParameter param = {A2DP_ROLE_INT, true, 0};
        ConnectStateChangedNotify(addr, STREAM_DISCONNECT, (void *)&param);
        LOG_INFO("[A2dpProfile]%{public}s Failed to get SDPresult(%hhu)\n", __func__, result);
        return;
    }

    LOG_INFO("[A2dpTrace]%{public}s SDP result ok\n", __func__);

    {
        std::lock_guard<std::mutex> lock(staleRecoverMutex_);
        if (staleRecoverAddr_ == BtAddrToString(addr)) {
            staleRecoverTimes_ = 0;
        }
    }
    uint8_t role = GetRole();
    A2dpAvdtMsg data = {};
    std::shared_ptr<A2dpProfilePeer> peer = FindOrCreatePeer(addr, role);
    utility::Message msg(EVT_CONNECT_REQ, 0, &data);

    data.a2dpMsg.connectInfo.addr = addr;
    data.role = role;
    msg.arg2_ = &data;
    if (peer == nullptr) {
        LOG_ERROR("[A2dpProfile]%{public}s Not resources, report connect failed", __func__);
        CallbackParameter param = {A2DP_ROLE_INT, true, 0};
        ConnectStateChangedNotify(addr, STREAM_CONNECT_FAILED, (void *)&param);
        return;
    }
    if (!peer->GetSDPServiceCapability()) {
        LOG_ERROR("[A2dpProfile]%{public}s Can't find peer service matched. role(%u)", __func__, data.role);
        utility::Message sdpFailMsg(EVT_SDP_CFM, 0, &data);
        peer->GetStateMachine()->ProcessMessage(sdpFailMsg);
        return;
    }
    peer->SetCurrentCmd(EVT_CONNECT_REQ);
    peer->SetInitSide(true);
    peer->GetStateMachine()->ProcessMessage(msg);
    StartBringUpWatchdog(addr);
}

void A2dpProfile::StartSdpTimeoutTimer(const BtAddr &addr, bool resetRetry)
{
    const std::string key = BtAddrToString(addr);
    std::shared_ptr<SdpTimerState> state;
    uint32_t seq = 0;
    std::unique_ptr<utility::Timer> replacedTimer;
    {
        std::lock_guard<std::mutex> lock(sdpTimerMutex_);
        auto it = sdpStates_.find(key);
        if (it == sdpStates_.end()) {
            state = std::make_shared<SdpTimerState>();
            sdpStates_.emplace(key, state);
        } else {
            state = it->second;
        }
        seq = g_sdpTimeoutSeq.fetch_add(1) + 1;
        state->seq.store(seq);
        if (resetRetry) {
            state->retryAttempts = 0;
        }

        auto timer = std::make_unique<utility::Timer>([this, addr, seq, state]() {
            if (state->seq.load() != seq) {
                return;
            }
            auto dispatcher = A2dpStackGetDispatcher();
            if (dispatcher == nullptr) {
                LOG_ERROR("[A2dpSdp] sdp timeout but dispatcher is not ready");
                return;
            }
            dispatcher->PostTask([this, addr, seq]() { HandleSdpTimeout(addr, seq); });
        });
        timer->Start(SDP_TIMEOUT_MS, false);

        auto old = sdpTimers_.find(key);
        if (old != sdpTimers_.end()) {
            replacedTimer = std::move(old->second);
        }
        sdpTimers_[key] = std::move(timer);
    }
    replacedTimer.reset();
}

void A2dpProfile::HandleSdpTimeout(const BtAddr &addr, uint32_t seq)
{
    if (FindPeerByAddress(addr) == nullptr) {
        return;
    }

    const std::string key = BtAddrToString(addr);
    bool needDrop = false;
    {
        std::lock_guard<std::mutex> lock(sdpTimerMutex_);
        auto it = sdpStates_.find(key);
        if (it == sdpStates_.end() || it->second->seq.load() != seq) {
            return;
        }
        if (it->second->retryAttempts >= SDP_MAX_RETRY) {
            needDrop = true;
        } else {
            it->second->retryAttempts++;
        }
    }
    if (needDrop) {
        SdpTimeoutDropPeer(addr);
        return;
    }
    A2dpProfile *inst = GetProfileInstance(GetRole());
    int retryRet = (inst != nullptr)
        ? GetSDPInstance().FindSnkService(addr, inst, A2dpProfilePeer::SDPServiceCallback) : -1;
    if (!SdpTimeoutHandleRetryResult(addr, retryRet)) {
        SdpTimeoutDropPeer(addr);
    }
}

void A2dpProfile::StopSdpTimeoutTimer(const BtAddr &addr)
{
    const std::string key = BtAddrToString(addr);
    std::unique_ptr<utility::Timer> droppedTimer;
    {
        std::lock_guard<std::mutex> lock(sdpTimerMutex_);
        auto stateIt = sdpStates_.find(key);
        if (stateIt != sdpStates_.end()) {
            stateIt->second->seq.fetch_add(1);
            sdpStates_.erase(stateIt);
        }
        auto timerIt = sdpTimers_.find(key);
        if (timerIt != sdpTimers_.end()) {
            droppedTimer = std::move(timerIt->second);
            sdpTimers_.erase(timerIt);
        }
    }
    if (droppedTimer != nullptr) {
        droppedTimer->Stop();
    }
    droppedTimer.reset();
}

void A2dpProfile::StopAllSdpTimeoutTimers()
{
    std::map<std::string, std::unique_ptr<utility::Timer>> droppedTimers;
    {
        std::lock_guard<std::mutex> lock(sdpTimerMutex_);
        for (auto &it : sdpStates_) {
            it.second->seq.fetch_add(1);
        }
        sdpStates_.clear();
        droppedTimers.swap(sdpTimers_);
    }
    for (auto &it : droppedTimers) {
        if (it.second != nullptr) {
            it.second->Stop();
        }
    }
    droppedTimers.clear();
}

void A2dpProfile::StartBringUpWatchdog(const BtAddr &addr)
{
    if (!IsValidPeerAddr(addr)) {
        return;
    }
    const std::string key = BtAddrToString(addr);
    {
        std::lock_guard<std::mutex> lock(bringUpMutex_);

        std::shared_ptr<BringUpState> state;
        auto it = bringUpStates_.find(key);
        if (it == bringUpStates_.end()) {
            state = std::make_shared<BringUpState>();
            bringUpStates_.emplace(key, state);
        } else {
            state = it->second;
        }
        if (state->running) {
            state->tries = 0;
            return;
        }
        state->seq.fetch_add(1);
        state->tries = 0;
        state->running = true;
        state->target = addr;
        if (bringUpTimer_ == nullptr) {
            bringUpTimer_ = std::make_unique<utility::Timer>([this]() { BringUpTick(); });
        }
        (void)bringUpTimer_->Start(BRING_UP_INTERVAL_MS, true);
    }
    char diag[128] = {0};
    (void)snprintf_s(diag, sizeof(diag), sizeof(diag) - 1, "watchdog start role=%u interval=%dms maxTry=%u",
        GetRole(), BRING_UP_INTERVAL_MS, BRING_UP_MAX_TRIES);
    LOG_INFO("[A2dpBringUpDiag] %{public}s", diag);
}

void A2dpProfile::StopBringUpWatchdog(const BtAddr &addr)
{
    const std::string key = BtAddrToString(addr);
    std::lock_guard<std::mutex> lock(bringUpMutex_);
    auto it = bringUpStates_.find(key);
    if (it == bringUpStates_.end()) {
        return;
    }
    it->second->seq.fetch_add(1);
    it->second->running = false;
    it->second->tries = 0;
    bringUpStates_.erase(it);
    if (bringUpStates_.empty() && bringUpTimer_ != nullptr) {
        (void)bringUpTimer_->Stop();
    }
}

void A2dpProfile::StopAllBringUpWatchdogs()
{
    std::lock_guard<std::mutex> lock(bringUpMutex_);
    for (auto &it : bringUpStates_) {
        it.second->seq.fetch_add(1);
        it.second->running = false;
        it.second->tries = 0;
    }
    bringUpStates_.clear();
    if (bringUpTimer_ != nullptr) {
        (void)bringUpTimer_->Stop();
    }
}

void A2dpProfile::BringUpTick()
{
    std::vector<std::pair<BtAddr, uint32_t>> targets;
    {
        std::lock_guard<std::mutex> lock(bringUpMutex_);
        for (const auto &it : bringUpStates_) {
            if (it.second->running) {
                targets.emplace_back(it.second->target, it.second->seq.load());
            }
        }
    }
    if (targets.empty()) {
        return;
    }
    auto dispatcher = A2dpStackGetDispatcher();
    if (dispatcher == nullptr) {
        LOG_ERROR("[A2dpBringUpDiag] watchdog tick but dispatcher is not ready");
        return;
    }

    for (const auto &target : targets) {
        const BtAddr addr = target.first;
        const uint32_t seq = target.second;
        dispatcher->PostTask([this, addr, seq]() { BringUpStep(addr, seq); });
    }
}

bool A2dpProfile::BringUpShouldStopForState(const std::string &stateName, uint32_t tries, const BtAddr &addr)
{
    if (stateName == A2DP_PROFILE_IDLE) {
        return false;
    }

    char diag[128] = {0};
    int writeRet = snprintf_s(diag, sizeof(diag), sizeof(diag) - 1, "watchdog stop, state=%s tries=%u",
        stateName.c_str(), tries);
    if (writeRet < 0) {
        diag[0] = '\0';
    }
    LOG_INFO("[A2dpBringUpDiag] %{public}s", diag);
    StopBringUpWatchdog(addr);
    return true;
}

bool A2dpProfile::BringUpShouldStopForCmd(uint8_t currentCmd, const BtAddr &addr)
{
    if ((currentCmd == EVT_SDP_DISC) || (currentCmd == EVT_CONNECT_REQ) || (currentCmd == EVT_DISCOVER_REQ)) {
        return false;
    }
    char diag[128] = {0};
    (void)snprintf_s(diag, sizeof(diag), sizeof(diag) - 1, "watchdog stop, cmd=%u already past DISCOVER",
        currentCmd);
    LOG_INFO("[A2dpBringUpDiag] %{public}s", diag);
    StopBringUpWatchdog(addr);
    return true;
}

void A2dpProfile::BringUpStep(const BtAddr &addr, uint32_t seq)
{
    uint32_t tries = 0;
    {
        std::lock_guard<std::mutex> lock(bringUpMutex_);
        auto it = bringUpStates_.find(BtAddrToString(addr));
        if (it == bringUpStates_.end() || !it->second->running || it->second->seq.load() != seq) {
            return;
        }

        tries = it->second->tries;
    }
    if (!GetProfileEnable()) {
        StopBringUpWatchdog(addr);
        return;
    }
    std::shared_ptr<A2dpProfilePeer> peer = FindPeerByAddress(addr);
    if (peer == nullptr) {
        LOG_WARN("[A2dpBringUpDiag] watchdog stop, peer gone");
        StopBringUpWatchdog(addr);
        return;
    }
    if (AvdtIsSigAceptor(&addr) != 0 && !peer->GetInitSide()) {
        LOG_INFO("[A2dpBringUpDiag] watchdog stop, peer is AVDTP initiator (ACP)");
        StopBringUpWatchdog(addr);
        return;
    }
    const std::string stateName = peer->GetStateMachine()->GetStateName();
    if (BringUpShouldStopForState(stateName, tries, addr)) {
        return;
    }
    const uint8_t currentCmd = peer->GetCurrentCmd();
    if (BringUpShouldStopForCmd(currentCmd, addr)) {
        return;
    }
    if (tries >= BRING_UP_MAX_TRIES) {
        char diag[128] = {0};
        (void)snprintf_s(diag, sizeof(diag), sizeof(diag) - 1, "watchdog give up after %u tries, state=%s",
            tries, stateName.c_str());
        LOG_ERROR("[A2dpBringUpDiag] %{public}s", diag);
        ConnectStateChangedNotify(addr, STREAM_CONNECT_FAILED, nullptr);
        StopBringUpWatchdog(addr);
        return;
    }
    BringUpDriveDiscover(addr, peer);
}

void A2dpProfile::BringUpDriveDiscover(const BtAddr &addr, const std::shared_ptr<A2dpProfilePeer> &peer)
{
    const uint16_t sigLcid = AvdtGetSigLcidByAddr(&addr);
    uint32_t tries = 0;
    {
        std::lock_guard<std::mutex> lock(bringUpMutex_);
        auto it = bringUpStates_.find(BtAddrToString(addr));
        if (it == bringUpStates_.end() || !it->second->running) {
            return;
        }
        it->second->tries++;
        tries = it->second->tries;
    }
    if (sigLcid == 0) {
        char diag[112] = {0};
        (void)snprintf_s(diag, sizeof(diag), sizeof(diag) - 1, "no sig channel yet, wait (try=%u/%u)",
            tries, BRING_UP_MAX_TRIES);
        LOG_WARN("[A2dpBringUpDiag] %{public}s", diag);
        return;
    }

    peer->SetCurrentCmd(EVT_DISCOVER_REQ);
    A2dpAvdtMsg msgData = {};
    msgData.a2dpMsg.connectInfo.addr = addr;
    msgData.a2dpMsg.connectInfo.errCode = AVDT_SUCCESS;
    msgData.role = GetRole();
    utility::Message msg(EVT_DISCOVER_REQ, 0, &msgData);
    peer->GetStateMachine()->ProcessMessage(msg);
    char diag[128] = {0};
    (void)snprintf_s(diag, sizeof(diag), sizeof(diag) - 1, "drive DISCOVER try=%u/%u sigLcid=%u",
        tries, BRING_UP_MAX_TRIES, sigLcid);
    LOG_INFO("[A2dpBringUpDiag] %{public}s", diag);
}

void A2dpProfile::EnsureBringUp()
{
    const BtAddr active = GetActivePeer();
    if (!IsValidPeerAddr(active)) {
        LOG_WARN("[A2dpBringUpDiag] ensure bring-up skipped, no active peer");
        return;
    }
    {
        std::lock_guard<std::mutex> lock(bringUpMutex_);
        auto it = bringUpStates_.find(BtAddrToString(active));
        if (it != bringUpStates_.end() && it->second->running) {
            return;
        }
    }
    char diag[128] = {0};
    (void)snprintf_s(diag, sizeof(diag), sizeof(diag) - 1, "ensure bring-up from write path, role=%u", GetRole());
    LOG_INFO("[A2dpBringUpDiag] %{public}s", diag);
    StartBringUpWatchdog(active);
}

void A2dpProfile::RecoverFromStaleAvdtChannel(const BtAddr &addr)
{
    if (AvdtGetSigLcidByAddr(&addr) != 0) {
        LOG_WARN("[A2dpAvdt] sig channel exists, skip stale recovery (peer is ACP)");
        EnsureBringUp();
        return;
    }
    bool giveUp = false;
    {
        std::lock_guard<std::mutex> lock(staleRecoverMutex_);
        const std::string addrStr = BtAddrToString(addr);
        if (staleRecoverAddr_ != addrStr) {
            staleRecoverAddr_ = addrStr;
            staleRecoverTimes_ = 0;
        }
        if (staleRecoverTimes_ >= MAX_STALE_RECOVER_TIMES) {
            giveUp = true;
        } else {
            staleRecoverTimes_++;
        }
    }
    if (giveUp) {
        LOG_ERROR("[A2dpAvdt] stale AVDT channel persists after retry, notify disconnect");
        CallbackParameter param = {A2DP_ROLE_INT, true, 0};
        ConnectStateChangedNotify(addr, STREAM_DISCONNECT, (void *)&param);
        return;
    }
    LOG_WARN("[A2dpAvdt] AVDT_ConnectReq failed, recreate peer and retry once");
    DeletePeer(addr);
    Connect(addr);
}

int A2dpProfile::Disconnect(const BtAddr &device)
{
    int ret = 0;
    std::shared_ptr<A2dpProfilePeer> peer = nullptr;
    A2dpAvdtMsg data = {};
    utility::Message msg(EVT_DISCONNECT_REQ, 0, &data);

    data.a2dpMsg.connectInfo.addr = device;
    data.role = GetRole();
    msg.arg2_ = &data;
    peer = FindPeerByAddress(device);
    if (peer == nullptr) {
        ret = AVDT_NO_RESOURCES;
        LOG_ERROR("[A2dpProfile]%{public}s Not resources", __func__);
    } else {
        if (peer->GetCurrentCmd() != EVT_SDP_DISC && peer->GetCurrentCmd() != EVT_CONNECT_REQ) {
            peer->SetCurrentCmd(EVT_DISCONNECT_REQ);
            if (peer->GetStateMachine() != nullptr) {
                ret = peer->GetStateMachine()->ProcessMessage(msg);
            }
        } else {
            peer->SetDisconnectIndication(true);
        }
    }

    return ret;
}

int A2dpProfile::Stop(const uint16_t handle, const bool suspend)
{
    LOG_INFO("[A2dpProfile]%{public}s handle(%u) suspend(%{public}d)\n", __func__, handle, suspend);
    int ret = BT_SUCCESS;
    std::shared_ptr<A2dpProfilePeer> peer = nullptr;
    A2dpAvdtMsg data = {};
    utility::Message msg(EVT_SUSPEND_REQ, 0, &data);

    data.a2dpMsg.stream.handle = handle;
    data.role = GetRole();
    msg.arg2_ = &data;

    peer = FindPeerByHandle(handle);
    if (peer == nullptr) {
        ret = AVDT_BAD_PARAMS;
        LOG_ERROR("[A2dpProfile]%{public}s invalid handle(%u) suspend(%{public}d)\n", __func__, handle, suspend);
        return ret;
    }

    if ((strcmp(A2DP_PROFILE_OPEN, peer->GetStateMachine()->GetStateName().c_str()) == 0) ||
        (strcmp(A2DP_PROFILE_STREAMING, peer->GetStateMachine()->GetStateName().c_str()) == 0)) {
        LOG_INFO("[A2dpProfile]%{public}s streaming exited now\n", __func__);
        peer->GetStateMachine()->ProcessMessage(msg);
    } else {
        LOG_ERROR("[A2dpProfile]%{public}s Not streaming status now\n", __func__);
        ret = AVDT_ERR_UNSUPPORTED_COMMAND;
    }

    FlushPacketQueue();
    return ret;
}

int A2dpProfile::Start(const uint16_t handle)
{
    LOG_INFO("[A2dpProfile]%{public}s handle(%hu)\n", __func__, handle);

    int ret = BT_SUCCESS;
    uint8_t role = GetRole();
    std::shared_ptr<A2dpProfilePeer> peer = nullptr;
    A2dpAvdtMsg data = {};
    utility::Message msg(EVT_START_REQ, 0, &data);

    data.a2dpMsg.stream.handle = handle;
    data.role = role;
    msg.arg2_ = &data;
    peer = FindPeerByHandle(handle);
    LOG_INFO("[StartPathDiag] %{public}s handle[%hu] peerFound[%d]", __func__, handle, peer != nullptr ? 1 : 0);
    if (peer == nullptr) {
        ret = AVDT_BAD_PARAMS;
        return ret;
    }
    if (strcmp(A2DP_PROFILE_STREAMING, peer->GetStateMachine()->GetStateName().c_str()) == 0) {
        LOG_INFO("[A2dpProfile]%{public}s The state of stream is streaming now\n", __func__);
        if (role == A2DP_ROLE_SOURCE) {
            peer->NotifyEncoder();
        } else if (role == A2DP_ROLE_SINK) {
            peer->NotifyDecoder();
        } else {
            LOG_ERROR("[A2dpProfile]%{public}s Audio data is not ready\n", __func__);
        }
        return BT_SUCCESS;
    }
    if (!JudgeAllowedStreaming()) {
        LOG_WARN("[StartPathDiag] %{public}s JudgeAllowedStreaming false, abort start handle[%hu]",
            __func__, handle);
        return AVDT_NO_RESOURCES;
    }
    peer->GetStateMachine()->ProcessMessage(msg);

    return ret;
}

bool A2dpProfile::JudgeAllowedStreaming() const
{
    std::vector<std::shared_ptr<A2dpProfilePeer>> peerList;
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        for (const auto &it : peers_) {
            if (it.second != nullptr) {
                peerList.push_back(it.second);
            }
        }
    }
    for (auto &peerProfile : peerList) {
        LOG_INFO("[A2dpProfile]%{public}s state(%{public}s)\n", __func__,
                 peerProfile->GetStateMachine()->GetStateName().c_str());
        if (strcmp(A2DP_PROFILE_STREAMING, peerProfile->GetStateMachine()->GetStateName().c_str()) != 0) {
            continue;
        }
        if (!IsActiveDevice(peerProfile->GetPeerAddress())) {
            LOG_INFO("[A2dpProfile]%{public}s streaming peer is not active, allow start during device switch\n",
                     __func__);
            continue;
        }
        LOG_ERROR("[A2dpProfile]%{public}s there is one streaming exited now\n", __func__);
        return false;
    }
    return true;
}

int A2dpProfile::Close(const uint16_t handle)
{
    int ret = BT_SUCCESS;
    std::shared_ptr<A2dpProfilePeer> peer = nullptr;
    A2dpAvdtMsg data = {};
    utility::Message msg(EVT_CLOSE_REQ, 0, &data);

    data.a2dpMsg.stream.handle = handle;
    data.role = GetRole();
    msg.arg2_ = &data;
    peer = FindPeerByHandle(handle);
    if (peer == nullptr) {
        ret = AVDT_BAD_PARAMS;
        return ret;
    }

    if (strcmp(A2DP_PROFILE_OPEN, peer->GetStateMachine()->GetStateName().c_str()) == 0 ||
        strcmp(A2DP_PROFILE_STREAMING, peer->GetStateMachine()->GetStateName().c_str()) == 0) {
        LOG_INFO("[A2dpProfile]%{public}s open/streaming exited now\n", __func__);
        peer->GetStateMachine()->ProcessMessage(msg);
    } else {
        LOG_ERROR("[A2dpProfile]%{public}s Not open/streaming status now\n", __func__);
        ret = AVDT_ERR_UNSUPPORTED_COMMAND;
    }
    return ret;
}

bool A2dpProfile::HasStreaming()
{
    std::shared_ptr<A2dpProfilePeer> peer = nullptr;
    std::lock_guard<std::mutex> lock(peersMutex_);
    for (const auto &it : peers_) {
        LOG_INFO("[A2dpProfile]%{public}s handle(%u)\n", __func__, it.second->GetStreamHandle());
        peer = it.second;
        if (peer != nullptr) {
            if (strcmp(A2DP_PROFILE_STREAMING, peer->GetStateMachine()->GetStateName().c_str()) == 0) {
                LOG_INFO("[A2dpProfile]%{public}s streaming exited now\n", __func__);
                return true;
            }
        }
    }
    return false;
}

bool A2dpProfile::HasOpen()
{
    std::shared_ptr<A2dpProfilePeer> peer = nullptr;
    std::lock_guard<std::mutex> lock(peersMutex_);
    for (const auto &it : peers_) {
        LOG_INFO("[A2dpProfile]%{public}s \n", __func__);
        peer = it.second;
        if (peer != nullptr) {
            if (strcmp(A2DP_PROFILE_OPEN, peer->GetStateMachine()->GetStateName().c_str()) == 0) {
                LOG_INFO("[A2dpProfile]%{public}s open exited now\n", __func__);
                return true;
            }
        }
    }
    return false;
}

void A2dpProfile::SetDisableTag(bool tag)
{
    LOG_INFO("[A2dpProfile]%{public}s isDoDisable(%u)\n", __func__, tag);
    isDoDisable_ = tag;
}

bool A2dpProfile::GetDisableTag()
{
    LOG_INFO("[A2dpProfile]%{public}s isDoDisable(%u)\n", __func__, isDoDisable_);
    return isDoDisable_;
}

void A2dpProfile::CloseAll()
{
    std::vector<uint16_t> handleList;
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        for (const auto &it : peers_) {
            if (it.second == nullptr) {
                continue;
            }
            LOG_INFO("[A2dpProfile]%{public}s handle(%u)\n", __func__, it.second->GetStreamHandle());
            handleList.push_back(it.second->GetStreamHandle());
        }
    }
    for (uint16_t handle : handleList) {
        Close(handle);
    }
}

int A2dpProfile::SendDelay(const uint16_t handle, const uint16_t delayValue)
{
    LOG_INFO("[A2dpProfile]%{public}s handle(%u)\n", __func__, handle);
    A2dpAvdtp avdtp(A2DP_ROLE_SINK);
    uint8_t label = 0;

    int ret = avdtp.DelayReq(handle, label, delayValue);
    return ret;
}

int A2dpProfile::CloseRsp(const uint16_t handle, const uint8_t errorCode) const
{
    LOG_INFO("[A2dpProfile]%{public}s handle(%u) role(%u)\n", __func__, handle, GetRole());
    A2dpAvdtp avdtp(GetRole());
    uint8_t label = 0;

    int ret = avdtp.CloseRsp(handle, label, errorCode);
    return ret;
}

int A2dpProfile::Reconfigure(const uint16_t handle, uint8_t *codecInfo) const
{
    LOG_INFO("[A2dpProfile]%{public}s handle(%u)\n", __func__, handle);

    int ret = BT_SUCCESS;
    std::shared_ptr<A2dpProfilePeer> peer = nullptr;
    A2dpAvdtMsg data = {};
    utility::Message msg(EVT_RECONFIG_REQ, 0, &data);

    peer = FindPeerByHandle(handle);
    if (peer == nullptr) {
        ret = AVDT_BAD_PARAMS;
        LOG_ERROR("[A2dpProfile]%{public}s invalid handle(%u) \n", __func__, handle);
        return ret;
    }

    if (memcpy_s(data.a2dpMsg.configStream.cfg.codecInfo, A2DP_CODEC_SIZE, codecInfo,
        sizeof(data.a2dpMsg.configStream.cfg.codecInfo)) != EOK) {
        LOG_ERROR("[gavdp] memcpy_s failed");
    }
    data.a2dpMsg.configStream.cfg.mediaType = A2DP_MEDIA_TYPE_AUDIO;
    data.a2dpMsg.configStream.cfg.numCodec = A2DP_CODEC_SBC_INFO_LEN;
    data.a2dpMsg.configStream.cfg.pscMask = AVDT_PSC_MSK_CODEC;
    data.a2dpMsg.configStream.intSeid = handle;
    data.role = GetRole();
    msg.arg2_ = &data;

    if (strcmp(A2DP_PROFILE_OPEN, peer->GetStateMachine()->GetStateName().c_str()) == 0) {
        LOG_INFO("[A2dpProfile]%{public}s streaming exited now\n", __func__);
        peer->GetStateMachine()->ProcessMessage(msg);
    } else {
        LOG_ERROR("[A2dpProfile]%{public}s Not open status now\n", __func__);
        ret = AVDT_ERR_UNSUPPORTED_COMMAND;
    }

    return ret;
}

void A2dpProfile::DelayReportNotify(const BtAddr &device, const uint16_t delayValue)
{
    LOG_INFO("[A2dpProfile]%{public}s delayValue(%{public}u)\n", __func__, delayValue);

    std::shared_ptr<A2dpProfilePeer> peer = nullptr;
    peer = FindPeerByAddress(device);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpProfile]%{public}s Not resources", __func__);
        return;
    }

    delayValue_.store(delayValue);
}

void A2dpProfile::ResetDelayValue(const BtAddr &device)
{
    LOG_INFO("[A2dpProfile]%{public}s", __func__);

    std::shared_ptr<A2dpProfilePeer> peer = nullptr;
    peer = FindPeerByAddress(device);
    if (peer == nullptr) {
        LOG_ERROR("[A2dpProfile]%{public}s Not resources", __func__);
        return;
    }
    delayValue_.store(0);
}

void A2dpProfile::RegisterObserver(A2dpProfileObserver *observer)
{
    LOG_INFO("[A2dpProfile]%{public}s\n", __func__);

    a2dpSvcCBack_.store(observer);
    return;
}

void A2dpProfile::DeregisterObserver(A2dpProfileObserver *observer)
{
    LOG_INFO("[A2dpProfile]%{public}s\n", __func__);

    const uint8_t roles[] = {A2DP_ROLE_SOURCE, A2DP_ROLE_SINK};
    for (uint8_t role : roles) {
        A2dpProfile *profile = GetProfileInstance(role);
        if (profile == nullptr) {
            continue;
        }
        A2dpProfileObserver *expected = observer;
        profile->a2dpSvcCBack_.compare_exchange_strong(expected, nullptr);
    }
    return;
}

std::shared_ptr<A2dpProfilePeer> A2dpProfile::FindPeerByAddress(const BtAddr &peerAddress) const
{
    LOG_DEBUG("[A2dpProfile] addr(%{public}s)", GetEncryptAddr(BtAddrToString(peerAddress)).c_str());
    std::shared_ptr<A2dpProfilePeer> peer = nullptr;
    const std::string key = BtAddrToString(peerAddress);

    std::lock_guard<std::mutex> lock(peersMutex_);
    auto it = peers_.find(key);
    if (it != peers_.end()) {
        peer = it->second;
        LOG_DEBUG("[A2dpProfile] matched peers_addr(%{public}s)\n", GetEncryptAddr(it->first).c_str());
    }
    return peer;
}

std::shared_ptr<A2dpProfilePeer> A2dpProfile::FindPeerByHandle(uint16_t handle) const
{
    LOG_INFO("[A2dpProfile]%{public}s handle(%u)\n", __func__, handle);
    std::shared_ptr<A2dpProfilePeer> peer = nullptr;

    std::vector<std::shared_ptr<A2dpProfilePeer>> peerList;
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        for (const auto &it : peers_) {
            peerList.push_back(it.second);
        }
    }
    for (const auto &it : peerList) {
        LOG_INFO("[A2dpProfile]%{public}s handle(%u)\n", __func__, it->GetStreamHandle());
        if (handle == it->GetStreamHandle()) {
            peer = it;
            break;
        }
    }
    return peer;
}

std::shared_ptr<A2dpProfilePeer> A2dpProfile::FindOrCreatePeer(const BtAddr &peerAddress, uint8_t localRole)
{
    std::shared_ptr<A2dpProfilePeer> peer = nullptr;
    std::string addr = BtAddrToString(peerAddress);
    peer = FindPeerByAddress(peerAddress);
    if (peer != nullptr) {
        LOG_DEBUG("[A2dpProfile]%{public}s Peer is exited", __func__);
        return peer;
    }
    if (!UpdateNumberPeerDevice(true)) {
        HILOGE("Connected device is max: %{public}u", GetConnectedPeerDevice());
        return nullptr;
    }
    auto peerInstance = std::make_shared<A2dpProfilePeer>(peerAddress, localRole);
    bool reused = false;
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        auto ret = peers_.insert(std::make_pair(addr, peerInstance));
        if (!ret.second) {
            peer = ret.first->second;
            reused = true;
        } else {
            peer = peerInstance;
            HILOGI("addr: %{public}s", GetEncryptAddr(addr).c_str());
        }
    }
    if (reused) {
        UpdateNumberPeerDevice(false);
    }
    return peer;
}

bool A2dpProfile::DeletePeer(const BtAddr &peerAddress)
{
    bool ret = false;
    std::shared_ptr<A2dpProfilePeer> victim = nullptr;

    if (IsActiveDevice(peerAddress)) {
        auto &inject = A2dpStackGetInject();
        if (inject.releaseDataPath) {
            inject.releaseDataPath(peerAddress);
        }
    }

    const std::string key = BtAddrToString(peerAddress);
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        auto it = peers_.find(key);
        if (it != peers_.end()) {
            victim = it->second;
            peers_.erase(it);
            ret = true;
            HILOGI("[A2dpProfile] matched peers_addr(%{public}s)", GetEncryptAddr(key).c_str());
        }
    }

    if (victim != nullptr) {
        UpdateNumberPeerDevice(false);
        victim.reset();
    }
    if (ret) {
        StopBringUpWatchdog(peerAddress);
        StopSdpTimeoutTimer(peerAddress);
    }

    return ret;
}

bool A2dpProfile::UpdateNumberPeerDevice(bool plus)
{
    std::lock_guard<std::mutex> lock(g_profileMutex);
    LOG_INFO("[A2dpProfile]%{public}s plus(%{public}d)\n", __func__, plus);

    if (plus) {
        if (linkNum_ >= maxConnectedDevices_) {
            LOG_ERROR("[A2dpProfile]%{public}s linkNum(%u) reach limit(%u)\n", __func__, linkNum_,
                maxConnectedDevices_);
            return false;
        }
        linkNum_++;
    } else {
        if (linkNum_ > 0) {
            linkNum_--;
        }
    }
    LOG_INFO("[A2dpProfile]%{public}s linkNum(%u)\n", __func__, linkNum_);
    return true;
}

void A2dpProfile::SetMaxConnectedDevices(int maxDevices)
{
    std::lock_guard<std::mutex> lock(g_profileMutex);
    if (maxDevices <= 0) {
        LOG_WARN("[A2dpProfile]%{public}s invalid maxDevices(%d), keep limit(%u)\n", __func__, maxDevices,
            maxConnectedDevices_);
        return;
    }
    uint8_t limit = (maxDevices > A2DP_CONNECT_NUM_MAX) ? static_cast<uint8_t>(A2DP_CONNECT_NUM_MAX) :
        static_cast<uint8_t>(maxDevices);
    LOG_INFO("[A2dpProfile]%{public}s maxDevices(%d) limit(%u)\n", __func__, maxDevices, limit);
    maxConnectedDevices_ = limit;
}

uint8_t A2dpProfile::GetConnectedPeerDevice()
{
    std::lock_guard<std::mutex> lock(g_profileMutex);
    LOG_INFO("[A2dpProfile]%{public}s \n", __func__);

    return linkNum_;
}

void A2dpProfile::ClearNumberPeerDevice()
{
    std::lock_guard<std::mutex> lock(g_profileMutex);
    LOG_INFO("[A2dpProfile]%{public}s \n", __func__);

    linkNum_ = 0;
}

void A2dpProfile::UpdateGapRegisterInfo(bool value)
{
    std::lock_guard<std::mutex> lock(g_profileMutex);
    LOG_INFO("[A2dpProfile]%{public}s register(%{public}d) \n", __func__, value);

    g_registGap = value;
}

bool A2dpProfile::GetGapRegisterInfo()
{
    std::lock_guard<std::mutex> lock(g_profileMutex);
    LOG_INFO("[A2dpProfile]%{public}s register(%{public}d) \n", __func__, g_registGap);

    return g_registGap;
}

void A2dpProfile::ProcessSignalingTimeoutCallback(const BtAddr &addr) const
{
    LOG_INFO("[A2dpProfile]%{public}s  \n", __func__);

    std::shared_ptr<A2dpProfilePeer> peer = FindPeerByAddress(addr);
    if (peer != nullptr) {
        peer->ProcessSignalingTimeoutCallback();
    }
}

namespace {
std::mutex g_sinkMediaMutex;
A2dpSinkMediaDataCallback g_sinkMediaCallback = nullptr;
void *g_sinkMediaContext = nullptr;
} // namespace

void SetA2dpSinkMediaDataCallback(A2dpSinkMediaDataCallback callback, void *context)
{
    std::lock_guard<std::mutex> lock(g_sinkMediaMutex);
    g_sinkMediaCallback = callback;
    g_sinkMediaContext = context;
}

void ProcessSinkStream(uint16_t handle, Packet *pkt, uint32_t timeStamp, uint8_t pt, uint16_t streamHandle)
{
    if (pkt == nullptr) {
        return;
    }
    A2dpSinkMediaDataCallback callback = nullptr;
    void *context = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_sinkMediaMutex);
        callback = g_sinkMediaCallback;
        context = g_sinkMediaContext;
    }
    if (callback == nullptr) {
        LOG_DEBUG("[A2dpProfile]%{public}s sink not supported, drop packet\n", __func__);
        return;
    }
    uint32_t payloadSize = PacketPayloadSize(pkt);
    if (payloadSize == 0) {
        return;
    }
    std::vector<uint8_t> payload(payloadSize);
    if (PacketPayloadRead(pkt, payload.data(), 0, payloadSize) != payloadSize) {
        LOG_WARN("[A2dpProfile]%{public}s PacketPayloadRead failed size(%u)\n", __func__, payloadSize);
        return;
    }
    (void)handle;
    callback(streamHandle, payload.data(), payloadSize, timeStamp, pt, context);
}

void CleanPacketData(void *data)
{
    PacketData *packetData = (PacketData *)data;
    PacketFree(packetData->packet);
    free(packetData);
}
} // namespace bluetooth
} // namespace OHOS
