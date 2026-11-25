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

#include "a2dp_profile_peer.h"
#include "a2dp_avdtp.h"
#include "a2dp_profile.h"
#include "a2dp_stack_env.h"
#include "codec/a2dp_aac_param_ctrl.h"
#include "codec/a2dp_codec_constant.h"
#include "log.h"
#include "log_util.h"
#include "securec.h"
#include <cstdio>
#include <cstring>

namespace OHOS {
namespace bluetooth {
const int CODEC_BIT_MOVE8 = 8;
const int CODEC_BIT_MOVE16 = 16;
const int CODEC_SBC_SAMPLE_INDEX = 3;
const int CODEC_AAC_SAMPLE4 = 4;
const int CODEC_AAC_SAMPLE5 = 5;
const int CODEC_AAC_BIT6 = 6;
const int CODEC_AAC_BIT7 = 7;
const int CODEC_AAC_BIT8 = 8;
const int PRIORITY_DEFAULT = 1000;
const int CODEC_INFO_LEN = 10;
const int SENT_CODEC_LOG_BYTE0 = 0;
const int SENT_CODEC_LOG_BYTE1 = 1;
const int SENT_CODEC_LOG_BYTE2 = 2;
const int SENT_CODEC_LOG_BYTE3 = 3;
namespace {
std::recursive_mutex g_peerMutex;

bool ToSingleChannelMode(uint8_t codecType, uint8_t channelModeMask, uint8_t &singleMode)
{
    singleMode = A2DP_CHANNEL_MODE_NONE;
    if (channelModeMask == A2DP_CHANNEL_MODE_NONE) {
        return true;
    }
    if (codecType == A2DP_CODEC_TYPE_AAC) {
        if ((channelModeMask & static_cast<uint8_t>(~A2DP_AAC_CHANNEL_MODE_OCTET2_MSK)) != 0) {
            return false;
        }
        singleMode = ((channelModeMask & A2DP_AAC_CHANNEL_MODE_OCTET2_DOUBLE) != 0) ?
            A2DP_AAC_CHANNEL_MODE_OCTET2_DOUBLE : A2DP_AAC_CHANNEL_MODE_OCTET2_SINGLE;
        return true;
    }
    if ((channelModeMask & static_cast<uint8_t>(~A2DP_SBC_CHANNEL_MODE_MSK)) != 0) {
        return false;
    }
    if ((channelModeMask & A2DP_SBC_CHANNEL_MODE_JOINT_STEREO) != 0) {
        singleMode = A2DP_SBC_CHANNEL_MODE_JOINT_STEREO;
    } else if ((channelModeMask & A2DP_SBC_CHANNEL_MODE_STEREO) != 0) {
        singleMode = A2DP_SBC_CHANNEL_MODE_STEREO;
    } else if ((channelModeMask & A2DP_SBC_CHANNEL_MODE_DUAL) != 0) {
        singleMode = A2DP_SBC_CHANNEL_MODE_DUAL;
    } else if ((channelModeMask & A2DP_SBC_CHANNEL_MODE_MONO) != 0) {
        singleMode = A2DP_SBC_CHANNEL_MODE_MONO;
    }
    return true;
}
}
A2dpStream::A2dpStream()
{
    LOG_INFO("[A2dpStream] %{public}s\n", __func__);
    if (memset_s(&codecInfo_, sizeof(CodecInfo), 0, sizeof(CodecInfo)) != EOK) {
        LOG_ERROR("[gavdp] memset_s failed");
    }
}

A2dpStream::~A2dpStream()
{
    LOG_INFO("[A2dpStream] %{public}s\n", __func__);
}

void A2dpStream::SetHandle(uint16_t hdl)
{
    LOG_INFO("[A2dpStream] %{public}s handle_(%u)\n", __func__, hdl);
    handle_ = hdl;
}

uint16_t A2dpStream::GetHandle() const
{
    LOG_INFO("[A2dpStream] %{public}s handle_(%u)\n", __func__, handle_);
    return handle_;
}

AvdtSepConfig A2dpStream::GetPeerSEPInformation() const
{
    LOG_INFO("[A2dpStream] %{public}s\n", __func__);
    return peerCapability_;
}

void A2dpStream::SetPeerCapability(AvdtSepConfig cap)
{
    LOG_INFO("[A2dpStream] %{public}s\n", __func__);
    if (memcpy_s(&peerCapability_, sizeof(AvdtSepConfig), &cap, sizeof(AvdtSepConfig)) != EOK) {
        LOG_ERROR("[gavdp] memcpy_s failed");
    }
}

void A2dpStream::SetCodecInfo(CodecInfo data)
{
    LOG_INFO("[A2dpStream] %{public}s index(%u)\n", __func__, data.codecIndex);
    if (memcpy_s(&codecInfo_, sizeof(CodecInfo), &data, sizeof(CodecInfo)) != EOK) {
        LOG_ERROR("[gavdp] memcpy_s failed");
    }
}

CodecInfo A2dpStream::GetCodecInfo() const
{
    LOG_INFO("[A2dpStream] %{public}s index(%u)\n", __func__, codecInfo_.codecIndex);
    return codecInfo_;
}

uint8_t A2dpStream::GetAcpSeid() const
{
    LOG_INFO("[A2dpStream] %{public}s acpseid(%u)\n", __func__, acpSeid_);
    return acpSeid_;
}

void A2dpStream::SetPeerCap(bool value)
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpStream] %{public}s peerCap(%{public}d)\n", __func__, value);
    peerCap_ = value;
}

bool A2dpStream::GetPeerCap() const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpStream] %{public}s peerCap(%{public}d)\n", __func__, peerCap_);
    return peerCap_;
}

void A2dpStream::SetAcpSeid(uint8_t seid)
{
    LOG_INFO("[A2dpStream] %{public}s acpseid(%u)\n", __func__, seid);
    acpSeid_ = seid;
}

void A2dpCodecDecoderObserver::DataAvailable(uint8_t *buf, uint32_t size)
{
    (void)buf;
    (void)size;
    LOG_INFO("[A2dpCodecDecoderObserver] %{public}s sink data path not supported\n", __func__);
}

A2dpProfilePeer::A2dpProfilePeer(const BtAddr &addr, uint8_t localRole)
{
    A2dpProfilePeerInit(addr, localRole);
}

void A2dpProfilePeer::A2dpProfilePeerInit(const BtAddr &addr, const uint8_t localRole)
{
    LOG_INFO("[A2dpProfilePeer] %{public}s localRole(%u)\n", __func__, localRole);

    localRole_ = localRole;
    sourceStreamNum_ = 0;
    sinkStreamNum_ = 0;
    peerAddress_ = addr;
    CreateDefaultCodecPriority();
    RegisterSEPConfigureInfo(addr, localRole);

    auto callbackFunc = std::bind(&A2dpProfilePeer::SignalingTimeoutCallback, this, localRole_);
    signalingTimer_ = std::make_unique<utility::Timer>(callbackFunc);
    auto delayReportCallback = std::bind(&A2dpProfilePeer::DelayReportTimeoutCallback, this);
    delayReportTimer_ = std::make_unique<utility::Timer>(delayReportCallback);
    auto factoryInstance = std::make_unique<A2dpCodecFactory>(defaultCodecPriorities_);
    codecConfig_ = factoryInstance.release();
}

void A2dpProfilePeer::RegisterSEPConfigureInfo(const BtAddr &addr, uint8_t role)
{
    AvdtStreamConfig cfg = {};
    cfg.cfg.mediaType = A2DP_MEDIA_TYPE_AUDIO;
    cfg.cfg.pscMask = static_cast<uint16_t>(AVDT_PSC_MSK_TRANS | AVDT_PSC_MSK_CODEC);
    LOG_INFO("[A2dpProfilePeer] %{public}s pscMask(0x%{public}x)",
        __func__, static_cast<unsigned>(cfg.cfg.pscMask));

    if (role == A2DP_ROLE_SOURCE) {
        RegisterSourceSep(addr, cfg);
    } else {
        RegisterSinkSep(addr, cfg);
    }
    LOG_INFO("[A2dpProfilePeer] %{public}s handle[%u] \n", __func__, GetIntSeid());
}

void A2dpProfilePeer::RegisterSourceSep(const BtAddr &addr, AvdtStreamConfig &cfg)
{
    uint16_t hdl = 0;
    A2dpAvdtp avdtp(A2DP_ROLE_SOURCE);
    CodecInfo codecData = {};
    uint8_t *codecInfo = cfg.cfg.codecInfo;
    if (memset_s(&codecData, sizeof(CodecInfo), 0, sizeof(CodecInfo)) != EOK) {
        LOG_ERROR("[gavdp] memset_s failed");
    }
    auto &inject = A2dpStackGetInject();
    auto isSupported = [&inject](int index) { return inject.isCodecSupported ? inject.isCodecSupported(index) : true; };

    for (int i = A2DP_SOURCE_CODEC_INDEX_SBC; i < A2DP_SOURCE_CODEC_INDEX_MAX; i++) {
        if (i == A2DP_SOURCE_CODEC_INDEX_SBC) {
            LOG_INFO("[A2dpProfilePeer] %{public}s SBC supported[%{public}d] \n", __func__, isSupported(i));
        } else if (i == A2DP_SOURCE_CODEC_INDEX_AAC && codecAACConfig_) {
            LOG_INFO("[A2dpProfilePeer] %{public}s AAC supported[%{public}d] \n", __func__, isSupported(i));
        } else {
            LOG_INFO("[A2dpProfilePeer] %{public}s AAC configure[%{public}d] \n", __func__, codecAACConfig_);
            break;
        }
        if (!isSupported(i)) {
            continue;
        }
        A2dpProfile::BuildCodecInfo(static_cast<A2dpCodecIndex>(i), codecInfo);
        cfg.codecIndex = i;
        uint16_t createRet = avdtp.CreateStream(addr, cfg.codecIndex, hdl);
        if (createRet != AVDT_SUCCESS || hdl == 0) {
            LOG_ERROR("[A2dpProfilePeer] %{public}s CreateStream failed(%u) hdl(%u), skip codec(%d)\n",
                      __func__, createRet, hdl, i);
            continue;
        }
        streamCtrl_[i - 1].SetHandle(hdl);
        codecData.codecIndex = static_cast<A2dpCodecIndex>(i);
        if (memcpy_s(codecData.codecInfo, A2DP_CODEC_SIZE, cfg.cfg.codecInfo, A2DP_CODEC_SIZE) != EOK) {
            LOG_ERROR("[gavdp] memcpy_s failed");
        }
        streamCtrl_[i - 1].SetCodecInfo(codecData);
        sourceStreamNum_++;
    }
}

void A2dpProfilePeer::RegisterSinkSep(const BtAddr &addr, AvdtStreamConfig &cfg)
{
    uint16_t hdl = 0;
    A2dpAvdtp avdtp(A2DP_ROLE_SINK);
    CodecInfo codecData = {};
    uint8_t *codecInfo = cfg.cfg.codecInfo;
    if (memset_s(&codecData, sizeof(CodecInfo), 0, sizeof(CodecInfo)) != EOK) {
        LOG_ERROR("[gavdp] memset_s failed");
    }
    auto &inject = A2dpStackGetInject();
    auto isSupported = [&inject](int index) { return inject.isCodecSupported ? inject.isCodecSupported(index) : true; };

    for (int i = 0; i < (A2DP_CODEC_INDEX_MAX - A2DP_SINK_CODEC_INDEX_MIN); i++) {
        if ((i + A2DP_SINK_CODEC_INDEX_MIN) == A2DP_SINK_CODEC_INDEX_SBC) {
            LOG_INFO("[A2dpProfilePeer] %{public}s sink SBC supported[%{public}d] \n", __func__,
                     isSupported(i + A2DP_SINK_CODEC_INDEX_MIN));
        } else if ((i + A2DP_SINK_CODEC_INDEX_MIN) == A2DP_SINK_CODEC_INDEX_AAC && codecAACConfig_) {
            LOG_INFO("[A2dpProfilePeer] %{public}s sink AAC supported[%{public}d] \n", __func__,
                     isSupported(i + A2DP_SINK_CODEC_INDEX_MIN));
        } else {
            LOG_INFO("[A2dpProfilePeer] %{public}s AAC configure[%{public}d] \n", __func__, codecAACConfig_);
            break;
        }
        if (!isSupported(i + A2DP_SINK_CODEC_INDEX_MIN)) {
            continue;
        }
        A2dpProfile::BuildCodecInfo(static_cast<A2dpCodecIndex>(i + A2DP_SINK_CODEC_INDEX_MIN), codecInfo);
        cfg.codecIndex = i + A2DP_SINK_CODEC_INDEX_MIN;
        uint16_t createRet = avdtp.CreateStream(addr, cfg.codecIndex, hdl);
        if (createRet != AVDT_SUCCESS || hdl == 0) {
            LOG_ERROR("[A2dpProfilePeer] %{public}s CreateStream failed(%u) hdl(%u), skip codec(%d)\n",
                      __func__, createRet, hdl, cfg.codecIndex);
            continue;
        }
        streamCtrl_[i].SetHandle(hdl);
        codecData.codecIndex = static_cast<A2dpCodecIndex>(i + A2DP_SINK_CODEC_INDEX_MIN);
        if (memcpy_s(codecData.codecInfo, A2DP_CODEC_SIZE, cfg.cfg.codecInfo, A2DP_CODEC_SIZE) != EOK) {
            LOG_ERROR("[gavdp] memcpy_s failed");
        }
        streamCtrl_[i].SetCodecInfo(codecData);
        sinkStreamNum_++;
    }
}

A2dpProfilePeer::~A2dpProfilePeer()
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);

    if (codecConfig_ != nullptr) {
        delete codecConfig_;
    }
}

void A2dpProfilePeer::SetPeerSepInfo(AvdtDiscover seps)
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    for (int i = 0; i < seps.numSeps; i++) {
        peerSepInfo_[i].isUsed = (seps.seps[i]).isUsed;
        peerSepInfo_[i].mediaType = (seps.seps[i]).mediaType;
        peerSepInfo_[i].seid = (seps.seps[i]).seid;
        peerSepInfo_[i].sepType = (seps.seps[i]).sepType;
        LOG_INFO("[A2dpProfilePeer]%{public}s i[%{public}d] acpid[%{public}u] sepNum[%{public}u] septype[%{public}u]\n",
            __func__,
            i,
            peerSepInfo_[i].seid,
            seps.numSeps,
            peerSepInfo_[i].sepType);
    }

    peerNumSeps_ = seps.numSeps;
    peerSepIndex_ = 0;
    for (int i = 0; i < (A2DP_CODEC_INDEX_MAX - A2DP_SOURCE_CODEC_INDEX_SBC); i++) {
        streamCtrl_[i].SetPeerCap(false);
    }
    capNumber_ = 0;
}

bool A2dpProfilePeer::SetPeerCapInfo(uint8_t intSeid, uint8_t acpSeid, AvdtSepConfig cap, uint8_t role)
{
    bool ret = false;
    uint8_t *codecInfo = cap.codecInfo;

    if (role == A2DP_ROLE_SOURCE) {
        if (!IsPeerSinkCodecValid(codecInfo)) {
            LOG_ERROR("[A2dpProfilePeer]%{public}s IsPeerSinkCodecValid() failed  \n", __func__);
            return false;
        }
        UpdatePeerCapabilityInfo(acpSeid, cap, role);
        ret = true;
    } else {
        if (!IsPeerSourceCodecValid(codecInfo)) {
            LOG_ERROR("[A2dpProfilePeer]%{public}s IsPeerSourceCodecValid failed\n", __func__);
            return false;
        }
        UpdatePeerCapabilityInfo(acpSeid, cap, role);
        ret = true;
    }
    LOG_INFO("[A2dpProfilePeer]%{public}s SetPeerCapInfo result(%{public}d)\n", __func__, ret);
    return ret;
}

namespace {
void UpdateSourcePeerCapability(A2dpProfilePeer &peer, A2dpStream *streamCtrl, int streamNum, uint8_t acpSeid,
                                const AvdtSepConfig &cap, uint8_t &selectIndex)
{
    const uint8_t *codecInfo = cap.codecInfo;
    for (int i = 0; i < streamNum; i++) {
        LOG_INFO("[A2dpProfilePeer]%{public}s Local codec index(%u), peercapIndex(%u)\n", __func__,
                 streamCtrl[i].GetCodecInfo().codecIndex, GetSinkCodecIndex(codecInfo));
        if (streamCtrl[i].GetCodecInfo().codecIndex == A2DP_SOURCE_CODEC_INDEX_AAC) {
            peer.SetOptionalCodecsSupportState(A2DP_OPTIONAL_SUPPORT);
        }
        if ((streamCtrl[i].GetCodecInfo().codecIndex + A2DP_SINK_CODEC_INDEX_MIN - 1) == GetSinkCodecIndex(codecInfo)) {
            bool isLowerBitrateAac = false;
            if (GetCodecType(codecInfo) == A2DP_CODEC_TYPE_AAC && streamCtrl[i].GetPeerCap()) {
                AvdtSepConfig stored = streamCtrl[i].GetPeerSEPInformation();
                isLowerBitrateAac = GetCodecType(stored.codecInfo) == A2DP_CODEC_TYPE_AAC &&
                    GetBitrateAac(stored.codecInfo) > GetBitrateAac(codecInfo);
            }
            if (isLowerBitrateAac) {
                LOG_INFO("[A2dpProfilePeer]%{public}s keep higher-bitrate aac sep(%{public}u), "
                    "skip lower-bitrate sep(%{public}u)\n", __func__, streamCtrl[i].GetAcpSeid(), acpSeid);
                break;
            }
            streamCtrl[i].SetPeerCapability(cap);
            streamCtrl[i].SetAcpSeid(acpSeid);
            selectIndex = i;
            if (!streamCtrl[i].GetPeerCap()) {
                peer.SetPeerCapComplete();
                streamCtrl[i].SetPeerCap(true);
            }
            break;
        }
    }
}

void UpdateSinkPeerCapability(A2dpProfilePeer &peer, A2dpStream *streamCtrl, int streamNum, uint8_t acpSeid,
                              const AvdtSepConfig &cap, uint8_t &selectIndex)
{
    const uint8_t *codecInfo = cap.codecInfo;
    for (int i = 0; i < streamNum; i++) {
        LOG_INFO("[A2dpProfilePeer]%{public}s Local(source) codec index(%u) peerCapIndex(%u)\n", __func__,
                 streamCtrl[i].GetCodecInfo().codecIndex, GetSourceCodecIndex(codecInfo));
        if (streamCtrl[i].GetCodecInfo().codecIndex == A2DP_SINK_CODEC_INDEX_AAC) {
            peer.SetOptionalCodecsSupportState(A2DP_OPTIONAL_SUPPORT);
        }

        if ((streamCtrl[i].GetCodecInfo().codecIndex + 1 - A2DP_SINK_CODEC_INDEX_MIN) ==
            GetSourceCodecIndex(codecInfo)) {
            streamCtrl[i].SetPeerCapability(cap);
            selectIndex = i;
            streamCtrl[i].SetAcpSeid(acpSeid);
            if (!streamCtrl[i].GetPeerCap()) {
                peer.SetPeerCapComplete();
                streamCtrl[i].SetPeerCap(true);
            }
            break;
        }
    }
}
} // namespace

void A2dpProfilePeer::UpdatePeerCapabilityInfo(uint8_t acpSeid, AvdtSepConfig cap, uint8_t role)
{
    if (role == A2DP_ROLE_SOURCE) {
        UpdateSourcePeerCapability(*this, streamCtrl_, sourceStreamNum_, acpSeid, cap, selectbleStreamIndex_);
    } else {
        UpdateSinkPeerCapability(*this, streamCtrl_, sinkStreamNum_, acpSeid, cap, selectbleStreamIndex_);
    }
}

void A2dpProfilePeer::SetStreamHandle(uint16_t handle)
{
    LOG_INFO("[A2dpProfilePeer] %{public}s handle(%u)\n", __func__, handle);
    streamHandle_ = handle;
}

void A2dpProfilePeer::SetAcpSeid(uint8_t seid)
{
    LOG_INFO("[A2dpProfilePeer] %{public}s seid(%u)\n", __func__, seid);
    acpId_ = seid;
}

void A2dpProfilePeer::SetIntSeid(uint8_t seid)
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    LOG_INFO("[A2dpProfilePeer] %{public}s seid(%u)\n", __func__, seid);
    intId_ = seid;
}

uint8_t A2dpProfilePeer::GetAcpSeid() const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    LOG_INFO("[A2dpProfilePeer] %{public}s acpId_(%u)\n", __func__, acpId_);
    return acpId_;
}

uint8_t A2dpProfilePeer::GetIntSeid() const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpProfilePeer] %{public}s intId_(%u)\n", __func__, intId_);
    return intId_;
}

uint8_t A2dpProfilePeer::GetPeerSepNum() const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpProfilePeer] %{public}s peerNumSeps_(%u)\n", __func__, peerNumSeps_);
    return peerNumSeps_;
}

uint16_t A2dpProfilePeer::GetStreamHandle() const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    LOG_DEBUG("[A2dpProfilePeer] %{public}s streamHandle_(%u)\n", __func__, streamHandle_);
    return streamHandle_;
}

AvdtSepInfo A2dpProfilePeer::GetCurrentPeerSep() const
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    AvdtSepInfo sepDetail = {};
    if (peerSepIndex_ < peerNumSeps_) {
        sepDetail = peerSepInfo_[peerSepIndex_];
    }
    return sepDetail;
}

void A2dpProfilePeer::UpdateSepIndex()
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpProfilePeer] %{public}s peerSepIndex_(%u)\n", __func__, peerSepIndex_);
    peerSepIndex_++;
}

BtAddr A2dpProfilePeer::GetPeerAddress() const
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    return peerAddress_;
}

AvdtSepConfig A2dpProfilePeer::GetPeerCapabilityInfo() const
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    return streamCtrl_[selectbleStreamIndex_].GetPeerSEPInformation();
}

A2dpStateMachine *A2dpProfilePeer::GetStateMachine()
{
    LOG_DEBUG("[A2dpProfilePeer]%{public}s\n", __func__);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    return &stateMachine_;
}

void A2dpProfilePeer::SetSDPServiceCapability(bool value)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    isService_ = value;
}
bool A2dpProfilePeer::GetSDPServiceCapability() const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpProfilePeer]%{public}s isService(%{public}d)\n", __func__, isService_);

    return isService_;
}
void A2dpProfilePeer::SetAvdtpVersion(bool value)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    avdtpVer132_ = value;
}

bool A2dpProfilePeer::GetAvdtpVersion() const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpProfilePeer]%{public}s avdtpVer132(%{public}d)\n", __func__, avdtpVer132_);

    return avdtpVer132_;
}
void A2dpProfilePeer::SetA2dpVersion(bool value)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    a2dpVer132_ = value;
}

bool A2dpProfilePeer::GetA2dpVersion() const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpProfilePeer]%{public}s a2dpVer132(%{public}d)\n", __func__, a2dpVer132_);

    return a2dpVer132_;
}

A2dpCodecFactory *A2dpProfilePeer::GetCodecConfigure() const
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);

    return codecConfig_;
}

bool A2dpProfilePeer::JudgeCapabilityMatched(uint8_t role)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s role(%u)\n", __func__, role);
    bool ret = false;

    if (role == A2DP_ROLE_SOURCE) {
        for (auto config : codecConfig_->GetIndexedSourceCodecs()) {
            if (FindCapabilityMatched(*config, role)) {
                return true;
            }
        }
    } else {
        for (auto config : codecConfig_->GetIndexedSinkCodecs()) {
            if (FindCapabilityMatched(*config, role)) {
                return true;
            }
        }
    }

    return ret;
}

bool A2dpProfilePeer::FindCapabilityMatched(const A2dpCodecConfig &config, const uint8_t role)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s", __func__);
    if (role == A2DP_ROLE_SOURCE) {
        return FindSourceCapabilityMatched(config);
    }
    return FindSinkCapabilityMatched(config);
}

bool A2dpProfilePeer::FindSourceCapabilityMatched(const A2dpCodecConfig &config)
{
    for (int i = 0; i < sourceStreamNum_; i++) {
        LOG_INFO("[A2dpProfilePeer]%{public}s PriorityIndex(%u), streamIndex(%u)\n", __func__,
                 config.GetCodecIndex(), streamCtrl_[i].GetCodecInfo().codecIndex);
        if (config.GetCodecIndex() == streamCtrl_[i].GetCodecInfo().codecIndex &&
            streamCtrl_[i].GetAcpSeid() != 0 && GetInitSide()) {
            uint8_t cap[A2DP_CODEC_SIZE] = {0};
            if (memcpy_s(cap, A2DP_CODEC_SIZE, streamCtrl_[i].GetPeerSEPInformation().codecInfo,
                A2DP_CODEC_SIZE) != EOK) {
                LOG_ERROR("[gavdp] memcpy_s failed");
                continue;
            }
            uint8_t resultConfig[A2DP_CODEC_SIZE] = {0};
            bool ret = codecConfig_->SetCodecConfig(cap, resultConfig);
            LOG_INFO("[A2dpProfilePeer]%{public}s ret(%{public}d)\n", __func__, ret);
            if (ret) {
                selectbleStreamIndex_ = i;
                SetIntSeid(streamCtrl_[i].GetHandle());
                SetAcpSeid(streamCtrl_[i].GetAcpSeid());
                return true;
            }
        } else if (config.GetCodecIndex() == streamCtrl_[i].GetCodecInfo().codecIndex &&
                   streamCtrl_[i].GetAcpSeid() != 0) {
            selectbleStreamIndex_ = i;
            SetIntSeid(streamCtrl_[i].GetHandle());
            SetAcpSeid(streamCtrl_[i].GetAcpSeid());
            return true;
        } else {
            LOG_INFO("[A2dpProfilePeer]%{public}s current capability is not matched. \n", __func__);
        }
    }
    return false;
}

bool A2dpProfilePeer::FindSinkCapabilityMatched(const A2dpCodecConfig &config)
{
    bool ret = false;
    for (int i = 0; i < sinkStreamNum_; i++) {
        if (config.GetCodecIndex() == streamCtrl_[i].GetCodecInfo().codecIndex &&
            streamCtrl_[i].GetAcpSeid() != 0) {
            uint8_t cap[A2DP_CODEC_SIZE] = {0};
            if (memcpy_s(cap, A2DP_CODEC_SIZE, streamCtrl_[i].GetPeerSEPInformation().codecInfo,
                A2DP_CODEC_SIZE) != EOK) {
                LOG_ERROR("[gavdp] memcpy_s failed");
                continue;
            }
            uint8_t resultConfig[A2DP_CODEC_SIZE] = {0};
            ret = codecConfig_->SetSinkCodecConfig(cap, resultConfig);
            LOG_INFO("[A2dpProfilePeer]%{public}s ret(%{public}d) cap(%u)\n", __func__, ret,
                     cap[A2DP_CODEC_TYPE_INDEX]);
            if (ret) {
                selectbleStreamIndex_ = i;
                SetIntSeid(streamCtrl_[i].GetHandle());
                SetAcpSeid(streamCtrl_[i].GetAcpSeid());
                return true;
            }
        }
    }
    return ret;
}

void A2dpProfilePeer::SDPServiceCallback(const BtAddr *addr, const SdpService *serviceArray, const uint16_t serviceNum,
                                         void *context)
{
    uint8_t role = ((A2dpProfile *)context)->GetRole();
    BtAddr address = *addr;
    int result = static_cast<int>(A2DP_SUCCESS);

    LOG_INFO("[A2dpProfilePeer] %{public}s role(%u) serviceNum(%u)\n", __func__, role, serviceNum);

    if (serviceNum == 0) {
        result = A2DP_BADPARAM;
    } else {
        ParseSDPInformation(address, serviceArray, serviceNum, role);
    }

    auto dispatcher = A2dpStackGetDispatcher();
    if (dispatcher == nullptr) {
        LOG_ERROR("[A2dpProfilePeer] %{public}s dispatcher is not ready\n", __func__);
        return;
    }
    dispatcher->PostTask([address, result, role]() {
        A2dpProfile *profile = GetProfileInstance(role);
        if (profile != nullptr) {
            profile->ProcessSDPCallback(address, static_cast<uint8_t>(result));
        }
    });
}

void A2dpProfilePeer::ParseSDPInformation(const BtAddr &addr, const SdpService *serviceArray, uint16_t serviceNum,
                                          uint8_t role)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s serviceNum(%u)\n", __func__, serviceNum);

    A2dpProfile *instance = GetProfileInstance(role);
    if (instance == nullptr) {
        LOG_ERROR("[A2dpProfilePeer]%{public}s profile instance null, role(%u)", __func__, role);
        return;
    }
    std::shared_ptr<A2dpProfilePeer> profilePeer = instance->FindPeerByAddress(addr);
    if (profilePeer == nullptr) {
        LOG_ERROR("[A2dpProfilePeer]%{public}s Not find peer instance", __func__);
        return;
    }

    bool isService = false;
    bool isAvdtpVersion = false;
    bool isA2dpVersion = false;
    for (int i = 0; i < serviceNum; i++) {
        const SdpService &service = serviceArray[i];
        if (service.classId == nullptr || service.classIdNumber == 0) {
            LOG_WARN("[A2dpProfilePeer]%{public}s record(%d) missing class id list\n", __func__, i);
            continue;
        }
        bool isTargetService =
            (role == A2DP_ROLE_SOURCE && service.classId->uuid16 == A2DP_SINK_SERVICE_CLASS_UUID) ||
            (role == A2DP_ROLE_SINK && service.classId->uuid16 == A2DP_SERVICE_CLASS_UUID);
        if (!isTargetService) {
            continue;
        }
        isService = true;
        if (service.descriptor != nullptr && service.descriptorNumber >= A2DP_PROTOCOL_DESCRIPTOR_LIST_NUMBER &&
            service.descriptor[0].parameterNumber > 0 && service.descriptor[1].parameterNumber > 0 &&
            service.descriptor[0].protocolUuid.uuid16 == A2DP_PROTOCOL_UUID_L2CAP &&
            service.descriptor[0].parameter[0].value == A2DP_PROTOCOL_UUID_AVDTP &&
            service.descriptor[1].protocolUuid.uuid16 == A2DP_PROTOCOL_UUID_AVDTP &&
            service.descriptor[1].parameter[0].value >= A2DP_PROFILE_REV_1_3) {
            isAvdtpVersion = true;
        }
        if (service.profileDescriptor != nullptr && service.profileDescriptorNumber > 0 &&
            service.profileDescriptor[0].profileUuid.uuid16 == A2DP_PROFILE_UUID &&
            service.profileDescriptor[0].versionNumber >= A2DP_PROFILE_REV_1_3) {
            isA2dpVersion = true;
        }
        break;
    }
    profilePeer->SetSDPServiceCapability(isService);
    profilePeer->SetAvdtpVersion(isAvdtpVersion);
    profilePeer->SetA2dpVersion(isA2dpVersion);
}

void A2dpProfilePeer::SetSignalingTimer(int ms, bool isPeriodic) const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    if (signalingTimer_ != nullptr) {
        signalingTimer_->Start(ms, isPeriodic);
    }
}

void A2dpProfilePeer::StopSignalingTimer() const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    if (signalingTimer_ != nullptr) {
        signalingTimer_->Stop();
    }
}

void A2dpProfilePeer::ResetStartRetry()
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    startRetryCount_ = 0;
}

uint8_t A2dpProfilePeer::IncStartRetry()
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    if (startRetryCount_ < 0xFF) {
        startRetryCount_++;
    }
    return startRetryCount_;
}

void A2dpProfilePeer::ResetGetCapRetry()
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    getCapRetryCount_ = 0;
}

uint8_t A2dpProfilePeer::IncGetCapRetry()
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    if (getCapRetryCount_ < 0xFF) {
        getCapRetryCount_++;
    }
    return getCapRetryCount_;
}

void A2dpProfilePeer::ProcessSignalingTimeoutCallback()
{
    LOG_INFO("[A2dpProfilePeer]%{public}s failed to cmd(%u)\n", __func__, GetCurrentCmd());

    A2dpAvdtMsg msg = {};
    utility::Message msgData((int)EVT_TIME_OUT, (int)0, &msg);

    msg.a2dpMsg.stream.addr = peerAddress_;
    msg.a2dpMsg.stream.handle = GetStreamHandle();
    msg.role = localRole_;
    msgData.arg2_ = &msg;
    GetStateMachine()->ProcessMessage(msgData);
}

void A2dpProfilePeer::StartDelayReportTimer()
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);
    uint16_t handle = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
        if (localRole_ != A2DP_ROLE_SINK || streamHandle_ == 0) {
            return;
        }
        handle = streamHandle_;
        if (delayReportTimer_ != nullptr) {
            delayReportTimer_->Start(A2DP_DELAY_REPORT_INTERVAL_MS, true);
        }
    }
    A2dpAvdtp avdtp(localRole_);
    uint8_t label = 0;
    avdtp.DelayReq(handle, label, A2DP_DELAY_REPORT_VALUE);
}

void A2dpProfilePeer::StopDelayReportTimer()
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    if (delayReportTimer_ != nullptr) {
        delayReportTimer_->Stop();
    }
}

void A2dpProfilePeer::DelayReportTimeoutCallback()
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);

    auto dispatcher = A2dpStackGetDispatcher();
    if (dispatcher == nullptr) {
        LOG_ERROR("[A2dpProfilePeer] %{public}s dispatcher is not ready\n", __func__);
        return;
    }
    const BtAddr address = peerAddress_;
    const uint16_t handle = streamHandle_;
    const uint8_t role = localRole_;
    dispatcher->PostTask([address, handle, role]() {
        A2dpProfile *profile = GetProfileInstance(role);
        if (profile == nullptr) {
            LOG_ERROR("[A2dpProfilePeer] %{public}s profile is not ready\n", __func__);
            return;
        }
        std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(address);
        if (peer == nullptr) {
            LOG_ERROR("[A2dpProfilePeer] %{public}s peer is not found\n", __func__);
            return;
        }
        A2dpAvdtMsg msg = {};
        msg.a2dpMsg.stream.addr = address;
        msg.a2dpMsg.stream.handle = handle;
        msg.role = role;
        utility::Message msgData((int)EVT_DELAY_REQ, (int)0, &msg);
        msgData.arg2_ = &msg;
        peer->GetStateMachine()->ProcessMessage(msgData);
    });
}

void A2dpProfilePeer::SetCurrentCmd(uint8_t cmd)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s cmd(%u)\n", __func__, cmd);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    currentCmd_ = cmd;
}

uint8_t A2dpProfilePeer::GetCurrentCmd() const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    LOG_INFO("[A2dpProfilePeer]%{public}s currentCmd(%u)\n", __func__, currentCmd_);
    return currentCmd_;
}

int A2dpProfilePeer::SetUserCodecConfigure(const A2dpSrcCodecInfo &info)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);
    int ret;
    A2dpCodecCapability userConfig = {};
    uint8_t capability[A2DP_CODEC_SIZE] = {0};
    uint8_t resultCapability[A2DP_CODEC_SIZE] = {0};
    bool reconfig = false;
    A2dpCodecType preCodecIndex = A2DP_CODEC_TYPE_SBC;
    uint8_t *codecInfo = capability;

    if (codecConfig_->GetCodecConfig() == nullptr) {
        return RET_BAD_PARAM;
    }
    if (codecConfig_->GetCodecConfig()->GetCodecIndex() != A2DP_SOURCE_CODEC_INDEX_SBC) {
        preCodecIndex = A2DP_CODEC_TYPE_AAC;
    }
    uint8_t singleChannelMode = A2DP_CHANNEL_MODE_NONE;
    if (!ToSingleChannelMode(info.codecType, info.channelMode, singleChannelMode)) {
        LOG_ERROR("[A2dpProfilePeer]%{public}s invalid channelMode(%u) codecType(%u)\n", __func__,
            info.channelMode, info.codecType);
        return RET_BAD_PARAM;
    }
    ChangeUserConfigureInfo(userConfig, codecInfo, info, singleChannelMode);

    uint8_t *resultInfo = resultCapability;
    if (codecConfig_->SetCodecUserConfig(userConfig, codecInfo, resultInfo, &reconfig)) {
        LOG_INFO("[A2dpProfilePeer]%{public}s reconfig(%{public}d) \n", __func__, reconfig);
        if (info.codecType == A2DP_CODEC_TYPE_AAC) {
            codecReconfig_.numCodec = A2DP_CODEC_AAC_INFO_LEN;
        } else {
            codecReconfig_.numCodec = A2DP_CODEC_SBC_INFO_LEN;
        }
        if (reconfig && !ApplyUserCodecReconfigure(resultInfo, resultCapability, preCodecIndex)) {
            return RET_BAD_PARAM;
        }
        ret = BT_SUCCESS;
    } else {
        LOG_ERROR("[A2dpProfilePeer]%{public}s Failed to setCodecUserConfig\n", __func__);
        ret = RET_BAD_PARAM;
    }
    return ret;
}

bool A2dpProfilePeer::ApplyUserCodecReconfigure(const uint8_t *resultInfo, const uint8_t *resultCapability,
                                                A2dpCodecType preCodecIndex)
{
    A2dpCodecType codecIndexChanged = A2DP_CODEC_TYPE_SBC;
    if (memcpy_s(codecReconfig_.codecInfo, A2DP_CODEC_SIZE, resultCapability, A2DP_CODEC_SIZE) != EOK) {
        LOG_ERROR("[gavdp] memcpy_s failed");
    }
    codecReconfig_.mediaType = A2DP_MEDIA_TYPE_AUDIO;
    if (codecConfig_->FindSourceCodec(resultInfo) == nullptr) {
        return false;
    }
    if (codecConfig_->FindSourceCodec(resultInfo)->GetCodecIndex() != A2DP_SOURCE_CODEC_INDEX_SBC) {
        codecIndexChanged = A2DP_CODEC_TYPE_AAC;
    }
    bool closeStream = (codecIndexChanged == preCodecIndex) ? false : true;
    if (closeStream) {
        codecReconfig_.pscMask = (AVDT_PSC_MSK_TRANS | AVDT_PSC_MSK_DELAY_RPT | AVDT_PSC_MSK_CODEC);
    } else {
        codecReconfig_.pscMask = AVDT_PSC_MSK_CODEC;
    }
    Reconfigure(closeStream);
    NotifyAudioConfigChanged();
    return true;
}

void A2dpProfilePeer::ChangeUserConfigureInfo(A2dpCodecCapability &userConfig, uint8_t *codecInfo,
                                              const A2dpSrcCodecInfo info, uint8_t channelMode)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);
    A2dpCodecIndex sourceCodecIndex = A2DP_SOURCE_CODEC_INDEX_SBC;

    if (A2DP_CODEC_TYPE_AAC == info.codecType) {
        sourceCodecIndex = A2DP_SOURCE_CODEC_INDEX_AAC;
    }
    userConfig.bitsPerSample = info.bitsPerSample;
    userConfig.channelMode_ = channelMode;
    userConfig.codecIndex_ = sourceCodecIndex;
    userConfig.codecPriority_ = A2DP_CODEC_PRIORITY_HIGHEST;
    userConfig.sampleRate_ = info.sampleRate;

    for (int i = 0; i < sourceStreamNum_; i++) {
        if (sourceCodecIndex == streamCtrl_[i].GetCodecInfo().codecIndex) {
            selectbleStreamIndex_ = i;
            if (memcpy_s(codecInfo, A2DP_CODEC_SIZE, streamCtrl_[i].GetPeerSEPInformation().codecInfo,
                           A2DP_CODEC_SIZE) != EOK) {
                LOG_ERROR("[gavdp] memcpy_s failed");
            }
            if (info.codecType == A2DP_CODEC_TYPE_SBC) {
                *(codecInfo + CODEC_SBC_SAMPLE_INDEX) = (userConfig.sampleRate_ | userConfig.channelMode_);
                LOG_INFO("[A2dpProfilePeer]%{public}s  SBC Freq&chan(%u)\n", __func__,
                         *(codecInfo + CODEC_SBC_SAMPLE_INDEX));
            } else {
                *(codecInfo + CODEC_AAC_SAMPLE4) = userConfig.sampleRate_;
                *(codecInfo + CODEC_AAC_SAMPLE5) =
                    ((userConfig.sampleRate_ >> CODEC_BIT_MOVE8) | userConfig.channelMode_);
                *(codecInfo + CODEC_AAC_BIT6) = userConfig.bitsPerSample >> CODEC_BIT_MOVE16;
                *(codecInfo + CODEC_AAC_BIT7) = userConfig.bitsPerSample >> CODEC_BIT_MOVE8;
                *(codecInfo + CODEC_AAC_BIT8) = userConfig.bitsPerSample;
                LOG_INFO("[A2dpProfilePeer]%{public}s  AAC Freq(%u)\n", __func__, *(codecInfo + CODEC_AAC_SAMPLE4));
                LOG_INFO("[A2dpProfilePeer]%{public}s  AAC Freq&chan(%u)\n", __func__,
                         *(codecInfo + CODEC_AAC_SAMPLE5));
            }
            break;
        }
    }
}

bool A2dpProfilePeer::EnableOptionalCodec(bool value)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s value(%{public}d)\n", __func__, value);
    bool ret = true;
    A2dpCodecCapability userConfig = {};
    bool reconfig = false;
    uint8_t capability[A2DP_CODEC_SIZE] = {0};
    uint8_t resultCapability[A2DP_CODEC_SIZE] = {0};
    uint8_t *capInfo = nullptr;
    uint8_t *resultInfo = nullptr;
    capInfo = capability;
    resultInfo = resultCapability;

    if (value) {
        SelectCodecInfo(userConfig, capInfo, A2DP_SOURCE_CODEC_INDEX_AAC);
    } else {
        SelectCodecInfo(userConfig, capInfo, A2DP_SOURCE_CODEC_INDEX_SBC);
    }
    userConfig.codecPriority_ = A2DP_CODEC_PRIORITY_HIGHEST;
    ret = codecConfig_->SetCodecUserConfig(userConfig, capInfo, resultInfo, &reconfig);
    for (int i = 0; i < CODEC_INFO_LEN; i++) {
        LOG_INFO("[A2dpProfilePeer]%{public}s capInfo(%u)\n", __func__, *(capInfo + i));
        LOG_INFO("[A2dpProfilePeer]%{public}s resultInfo(%u)\n", __func__, *(resultInfo + i));
    }

    if (ret && reconfig) {
        if (memcpy_s(codecReconfig_.codecInfo, A2DP_CODEC_SIZE, resultCapability, A2DP_CODEC_SIZE) != EOK) {
            LOG_ERROR("[gavdp] memcpy_s failed");
        }
        codecReconfig_.mediaType = A2DP_MEDIA_TYPE_AUDIO;
        if (value) {
            codecReconfig_.numCodec = A2DP_CODEC_AAC_INFO_LEN;
        } else {
            codecReconfig_.numCodec = A2DP_CODEC_SBC_INFO_LEN;
        }
        codecReconfig_.pscMask = (AVDT_PSC_MSK_TRANS | AVDT_PSC_MSK_DELAY_RPT | AVDT_PSC_MSK_CODEC);
        Reconfigure(true);
    }
    return ret;
}

void A2dpProfilePeer::SelectCodecInfo(A2dpCodecCapability &userConfig, uint8_t *codecInfo, A2dpCodecIndex index)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s \n", __func__);

    userConfig.codecIndex_ = index;
    for (int i = 0; i < sourceStreamNum_; i++) {
        if (index == streamCtrl_[i].GetCodecInfo().codecIndex) {
            selectbleStreamIndex_ = i;
            if (memcpy_s(codecInfo, A2DP_CODEC_SIZE, streamCtrl_[i].GetPeerSEPInformation().codecInfo,
                           A2DP_CODEC_SIZE) != EOK) {
                LOG_ERROR("[gavdp] memcpy_s failed");
            }
            if (index == A2DP_SOURCE_CODEC_INDEX_SBC) {
                userConfig.bitsPerSample = A2DP_SAMPLE_BITS_16;
                userConfig.channelMode_ = *(codecInfo + CODEC_SBC_SAMPLE_INDEX) & 0x0F;
                userConfig.sampleRate_ = *(codecInfo + CODEC_SBC_SAMPLE_INDEX) & 0xF0;
            } else {
                userConfig.bitsPerSample = A2DP_SAMPLE_BITS_16;
                userConfig.channelMode_ = *(codecInfo + CODEC_AAC_SAMPLE5) & 0x0C;
                userConfig.sampleRate_ = *(codecInfo + CODEC_AAC_SAMPLE5) & 0xF0;
                userConfig.sampleRate_ = (userConfig.sampleRate_ << CODEC_BIT_MOVE8) | *(codecInfo + CODEC_AAC_SAMPLE4);
            }
            break;
        }
    }
}

void A2dpProfilePeer::NotifyEncoder()
{
    LOG_INFO("[A2dpProfilePeer]%{public}s \n", __func__);
    auto &inject = A2dpStackGetInject();
    if (inject.notifyEncoder) {
        inject.notifyEncoder(peerAddress_);
    }
}

void A2dpProfilePeer::NotifyDecoder()
{
    LOG_INFO("[A2dpProfilePeer]%{public}s \n", __func__);
    auto &inject = A2dpStackGetInject();
    if (inject.notifyDecoder) {
        inject.notifyDecoder(peerAddress_);
    }
}

void A2dpProfilePeer::NotifyAudioConfigChanged() const
{
    LOG_INFO("[A2dpProfilePeer]%{public}s \n", __func__);
    auto &inject = A2dpStackGetInject();
    if (inject.notifyAudioConfigChanged) {
        inject.notifyAudioConfigChanged(peerAddress_);
    }
}

void A2dpProfilePeer::UpdateConfigure()
{
    LOG_INFO("[A2dpProfilePeer]%{public}s intId_(%u) acpId_(%u)\n", __func__, GetIntSeid(), GetAcpSeid());

    A2dpAvdtMsg msgData = {};
    msgData.a2dpMsg.configStream.addr = peerAddress_;
    msgData.a2dpMsg.configStream.intSeid = GetIntSeid();
    msgData.a2dpMsg.configStream.acpSeid = GetAcpSeid();
    msgData.role = localRole_;
    if (memcpy_s(&msgData.a2dpMsg.configStream.cfg, sizeof(AvdtSepConfig), &codecReconfig_,
        sizeof(AvdtSepConfig)) != EOK) {
        LOG_ERROR("[gavdp] memcpy_s failed");
    }
    utility::Message msg(EVT_SETCONFIG_REQ, localRole_, &msgData);
    restart_ = false;
    stateMachine_.ProcessMessage(msg);
}

AvdtSepConfig A2dpProfilePeer::GetReconfig() const
{
    LOG_INFO("[A2dpProfilePeer]%{public}s \n", __func__);
    return codecReconfig_;
}

bool A2dpProfilePeer::GetRestart() const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpProfilePeer]%{public}s restart_(%{public}d)\n", __func__, restart_);
    return restart_;
}

void A2dpProfilePeer::SetRestart(bool value)
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpProfilePeer]%{public}s value(%{public}d)\n", __func__, value);
    restart_ = value;
}

bool A2dpProfilePeer::GetReconfigTag() const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpProfilePeer]%{public}s reconfigTag_(%{public}d)\n", __func__, reconfigTag_);
    return reconfigTag_;
}

void A2dpProfilePeer::SetReconfigTag(bool value)
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpProfilePeer]%{public}s value(%{public}d)\n", __func__, value);
    reconfigTag_ = value;
}

ConfigureStream A2dpProfilePeer::GetConfigure() const
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    return configureStream_;
}

void A2dpProfilePeer::SetConfigure()
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    A2dpCodecConfig *curConfig = nullptr;
    uint8_t codecInfo[A2DP_CODEC_SIZE];
    uint8_t *curCodec = codecInfo;
    if (memset_s(codecInfo, A2DP_CODEC_SIZE, 0, A2DP_CODEC_SIZE) != EOK) {
        LOG_ERROR("[gavdp] memset_s failed");
    }
    if (memset_s(&configureStream_, sizeof(ConfigureStream), 0, sizeof(ConfigureStream)) != EOK) {
        LOG_ERROR("[gavdp] memset_s failed");
    }

    curConfig = codecConfig_->GetCodecConfig();
    if (curConfig == nullptr) {
        LOG_ERROR("[A2dpProfilePeer]%{public}s codec config is null\n", __func__);
        return;
    }
    curConfig->CopyOutOtaCodecConfig(curCodec);
    if (memcpy_s(configureStream_.cfg.codecInfo, A2DP_CODEC_SIZE, codecInfo, A2DP_CODEC_SIZE) != EOK) {
        LOG_ERROR("[gavdp] memcpy_s failed");
    }
    configureStream_.cfg.mediaType = streamCtrl_[selectbleStreamIndex_].GetPeerSEPInformation().mediaType;
    configureStream_.cfg.numCodec = streamCtrl_[selectbleStreamIndex_].GetPeerSEPInformation().numCodec;
    configureStream_.cfg.pscMask = streamCtrl_[selectbleStreamIndex_].GetPeerSEPInformation().pscMask;
    configureStream_.intSeid = intId_;
    configureStream_.acpSeid = acpId_;
    configureStream_.addr = peerAddress_;

    LOG_INFO("[A2dpProfilePeer]%{public}s AcpSeid(%u) intseid(%u)\n", __func__, configureStream_.acpSeid,
             configureStream_.intSeid);
}

void A2dpProfilePeer::SaveSentCodecConfig(const uint8_t *codecInfo)
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    if (codecInfo == nullptr) {
        return;
    }
    if (memcpy_s(sentCodecConfig_, A2DP_CODEC_SIZE, codecInfo, A2DP_CODEC_SIZE) != EOK) {
        LOG_ERROR("[gavdp] memcpy_s failed");
    }
    hasSentCodecConfig_ = true;
    LOG_INFO("[A2dpProfilePeer] SaveSentCodecConfig (%{public}02x %{public}02x %{public}02x %{public}02x)",
        sentCodecConfig_[SENT_CODEC_LOG_BYTE0], sentCodecConfig_[SENT_CODEC_LOG_BYTE1],
        sentCodecConfig_[SENT_CODEC_LOG_BYTE2], sentCodecConfig_[SENT_CODEC_LOG_BYTE3]);
}

bool A2dpProfilePeer::GetSentCodecConfig(uint8_t *codecInfo) const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    if (!hasSentCodecConfig_ || codecInfo == nullptr) {
        return false;
    }
    if (memcpy_s(codecInfo, A2DP_CODEC_SIZE, sentCodecConfig_, A2DP_CODEC_SIZE) != EOK) {
        LOG_ERROR("[gavdp] memcpy_s failed");
    }
    return true;
}

void A2dpProfilePeer::SetPeerCapComplete()
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    capNumber_++;
}

void A2dpProfilePeer::UpdatePeerMtu(uint16_t mtu)
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpProfilePeer]%{public}s peer mtu size(%{public}u) mtu_(%{public}u)\n", __func__, mtu, mtu_);
    if (mtu == 0) {
        return;
    }
    if (mtu < A2DP_MAX_AVDTP_MTU_SIZE) {
        mtu_ = mtu;
    } else {
        mtu_ = A2DP_MAX_AVDTP_MTU_SIZE;
    }
    LOG_INFO("[A2dpMtuDiag] update stored mtu_(%{public}u) from(%{public}u)", mtu_, mtu);
}

void A2dpProfilePeer::UpdatePeerEdr(uint8_t edr)
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpProfilePeer]%{public}s peer edr(%u) edr_(%u)\n", __func__, edr, edr_);
    edr_ = edr;
}

bool A2dpProfilePeer::GetPeerCapComplete(uint8_t role) const
{
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);
    LOG_INFO("[A2dpProfilePeer]%{public}s capNumber_(%u)\n", __func__, capNumber_);

    if (role == A2DP_ROLE_SOURCE) {
        if (capNumber_ >= sourceStreamNum_) {
            return true;
        }
    } else {
        if (capNumber_ >= sinkStreamNum_) {
            return true;
        }
    }
    return false;
}

void A2dpProfilePeer::SetInitSide(bool value)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s (%{public}d)\n", __func__, value);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    isInitSide_ = value;
}

bool A2dpProfilePeer::GetInitSide() const
{
    LOG_INFO("[A2dpProfilePeer]%{public}s (%{public}d)\n", __func__, isInitSide_);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    return isInitSide_;
}

void A2dpProfilePeer::SetDisconnectIndication(bool value)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s (%{public}d)\n", __func__, value);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    disconnectInd_ = value;
}

bool A2dpProfilePeer::GetDisconnectIndication() const
{
    LOG_INFO("[A2dpProfilePeer]%{public}s\n", __func__);
    std::lock_guard<std::recursive_mutex> lock(g_peerMutex);

    return disconnectInd_;
}

A2dpSrcCodecStatus A2dpProfilePeer::GetCodecStatus() const
{
    A2dpSrcCodecStatus codecStatus = {};
    A2dpSrcCodecInfo localCap = {};
    auto config = codecConfig_->GetCodecConfig();
    if (config != nullptr) {
        uint8_t codecType = 0;
        LOG_INFO("[A2dpProfilePeer] %{public}s [codecIndex:%u]\n", __func__, config->GetCodecConfig().codecIndex_);
        if (A2DP_SOURCE_CODEC_INDEX_SBC == config->GetCodecConfig().codecIndex_ ||
            A2DP_SINK_CODEC_INDEX_SBC == config->GetCodecConfig().codecIndex_) {
            codecType = A2DP_CODEC_TYPE_SBC;
        } else {
            codecType = A2DP_CODEC_TYPE_AAC;
        }
        codecStatus.codecInfo.bitsPerSample = config->GetCodecConfig().bitsPerSample;

        codecStatus.codecInfo.channelMode = config->GetCodecConfig().channelMode_;
        codecStatus.codecInfo.codecPriority = config->GetCodecConfig().codecPriority_;
        codecStatus.codecInfo.sampleRate = config->GetCodecConfig().sampleRate_;
        codecStatus.codecInfo.codecType = codecType;
        LOG_INFO("[A2dpProfilePeer] %{public}s bitsPerSample(%u) \n", __func__, codecStatus.codecInfo.bitsPerSample);
        LOG_INFO("[A2dpProfilePeer] %{public}s channelMode(%u) \n", __func__, codecStatus.codecInfo.channelMode);
        LOG_INFO("[A2dpProfilePeer] %{public}s sampleRate(%u) \n", __func__, codecStatus.codecInfo.sampleRate);
        LOG_INFO("[A2dpProfilePeer] %{public}s codecType(%u) \n", __func__, codecStatus.codecInfo.codecType);
        LOG_INFO("[A2dpProfilePeer] %{public}s codecPriority(%u) \n", __func__, codecStatus.codecInfo.codecPriority);
        LOG_INFO("[A2dpProfilePeer] %{public}s get local cap info\n", __func__);
        localCap.bitsPerSample = config->GetCodecLocalCapability().bitsPerSample;
        localCap.channelMode = config->GetCodecLocalCapability().channelMode_;
        localCap.codecPriority = config->GetCodecLocalCapability().codecPriority_;
        localCap.sampleRate = config->GetCodecLocalCapability().sampleRate_;
        localCap.codecType = codecType;
        codecStatus.codecInfoLocalCap.push_back(localCap);
        LOG_INFO("[A2dpProfilePeer] %{public}s bitsPerSample(%u) \n", __func__, localCap.bitsPerSample);
        LOG_INFO("[A2dpProfilePeer] %{public}s channelMode(%u) \n", __func__, localCap.channelMode);
        LOG_INFO("[A2dpProfilePeer] %{public}s sampleRate(%u) \n", __func__, localCap.sampleRate);
        LOG_INFO("[A2dpProfilePeer] %{public}s codecType(%u) \n", __func__, localCap.codecType);
        LOG_INFO("[A2dpProfilePeer] %{public}s get peer cap info\n", __func__);
        for (int i = 0; i < sourceStreamNum_; i++) {
            A2dpSrcCodecInfo selectableCap = {};
            if (FindPeerSelectableCapabilityMatched(selectableCap, streamCtrl_[i].GetPeerSEPInformation())) {
                codecStatus.codecInfoConfirmedCap.push_back(selectableCap);
            }
        }
    }

    return codecStatus;
}

bool A2dpProfilePeer::FindPeerSelectableCapabilityMatched(A2dpSrcCodecInfo &selectableCap,
                                                          const AvdtSepConfig &cap)
{
    const uint8_t *codecInfo = cap.codecInfo;

    for (int i = 0; i < CODEC_INFO_LEN; i++) {
        LOG_INFO("[A2dpProfilePeer]%{public}s codec[%u](0x:%x) \n", __func__, i, *(codecInfo + i));
    }
    A2dpSrcCodecInfo result = {};
    uint8_t infoLen = *codecInfo++;
    if (infoLen == A2DP_CODEC_SBC_INFO_LEN) {
        result.codecType = A2DP_CODEC_TYPE_SBC;
        result.bitsPerSample = A2DP_SAMPLE_BITS_16;
        codecInfo++;
        codecInfo++;
        result.sampleRate = *codecInfo & A2DP_SBC_SAMPLE_RATE_MSK;
        result.channelMode = *codecInfo & A2DP_SBC_CHANNEL_MODE_MSK;
    } else if (infoLen == A2DP_CODEC_AAC_INFO_LEN) {
        uint32_t sampleRate = 0;
        result.codecType = A2DP_CODEC_TYPE_AAC;
        result.bitsPerSample = A2DP_SAMPLE_BITS_16;
        codecInfo++;
        codecInfo++;
        codecInfo++;
        sampleRate = (*codecInfo++ & A2DP_AAC_SAMPLE_RATE_OCTET1_MSK);
        LOG_INFO("[A2dpProfilePeer] %{public}s sampleRateLow(0x:%x) \n", __func__, sampleRate);
        result.sampleRate = ((*codecInfo) & A2DP_AAC_SAMPLE_RATE_OCTET2_MSK) << CODEC_BIT_MOVE8;
        LOG_INFO("[A2dpProfilePeer] %{public}s sampleRateHigh(0x:%x) \n", __func__, result.sampleRate);
        result.sampleRate = result.sampleRate | sampleRate;
        result.channelMode = *codecInfo & A2DP_AAC_CHANNEL_MODE_OCTET2_MSK;
    } else {
        LOG_WARN("[A2dpProfilePeer] %{public}s unsupported codec info len(%u) \n", __func__, infoLen);
        return false;
    }
    selectableCap = result;

    LOG_INFO("[A2dpProfilePeer] %{public}s bitsPerSample(0x:%x) \n", __func__, selectableCap.bitsPerSample);
    LOG_INFO("[A2dpProfilePeer] %{public}s channelMode(0x:%x) \n", __func__, selectableCap.channelMode);
    LOG_INFO("[A2dpProfilePeer] %{public}s sampleRate(0x:%x) \n", __func__, selectableCap.sampleRate);
    LOG_INFO("[A2dpProfilePeer] %{public}s codecType(0x:%x) \n", __func__, selectableCap.codecType);
    return true;
}

int A2dpProfilePeer::FindMatchedStreamIndex(A2dpCodecFactory *codecFactory, const uint8_t *codecInfo,
                                            const A2dpStream *streamCtrl, int streamNum)
{
    int matchedStream = -1;
    for (int i = 0; i < streamNum; i++) {
        if (codecFactory->FindSourceCodec(codecInfo) == nullptr) {
            break;
        }
        if (codecFactory->FindSourceCodec(codecInfo)->GetCodecIndex() == streamCtrl[i].GetCodecInfo().codecIndex) {
            matchedStream = i;
            break;
        }
    }
    return matchedStream;
}

void A2dpProfilePeer::Reconfigure(bool close)
{
    LOG_INFO("[A2dpProfilePeer]%{public}s intId_(%u)\n", __func__, GetIntSeid());
    A2dpAvdtMsg msgData = {};
    msgData.role = localRole_;
    const uint8_t *codecInfo = codecReconfig_.codecInfo;
    A2dpStateMachine *stateMachine = GetStateMachine();
    SetRestart(true);
    if (close) {
        msgData.a2dpMsg.stream.handle = GetIntSeid();
        utility::Message msg(EVT_CLOSE_REQ, localRole_, &msgData);
        stateMachine->ProcessMessage(msg);
        SetCurrentCmd(EVT_CLOSE_REQ);
        SetSignalingTimer(A2DP_ACCEPT_SIGNALLING_TIMEOUT_MS, false);
        int matchedStream = FindMatchedStreamIndex(codecConfig_, codecInfo, streamCtrl_, sourceStreamNum_);
        if (matchedStream >= 0) {
            SetIntSeid(streamCtrl_[matchedStream].GetHandle());
            SetAcpSeid(streamCtrl_[matchedStream].GetAcpSeid());
            LOG_INFO("[A2dpProfilePeer]%{public}s intId_(%u)\n", __func__, GetIntSeid());
        } else {
            LOG_ERROR("[A2dpProfilePeer]%{public}s Can't find stream index \n", __func__);
        }
    } else {
        if (strcmp(stateMachine->GetStateName().c_str(), A2DP_PROFILE_OPEN) == 0) {
            msgData.a2dpMsg.configStream.intSeid = GetIntSeid();
            msgData.a2dpMsg.configStream.cfg = codecReconfig_;
            utility::Message msg(EVT_RECONFIG_REQ, localRole_, &msgData);
            SetRestart(false);
            stateMachine->ProcessMessage(msg);
            SetCurrentCmd(EVT_RECONFIG_REQ);
            SetSignalingTimer(A2DP_ACCEPT_SIGNALLING_TIMEOUT_MS, false);
        } else if (strcmp(stateMachine->GetStateName().c_str(), A2DP_PROFILE_STREAMING) == 0) {
            msgData.a2dpMsg.stream.handle = GetIntSeid();
            utility::Message msg(EVT_SUSPEND_REQ, localRole_, &msgData);
            stateMachine->ProcessMessage(msg);
            SetCurrentCmd(EVT_SUSPEND_REQ);
            SetSignalingTimer(A2DP_ACCEPT_SIGNALLING_TIMEOUT_MS, false);
        } else {
            LOG_WARN("[A2dpProfilePeer]%{public}s  The state(%{public}s) is no correct\n", __func__,
                     stateMachine->GetStateName().c_str());
        }
    }
}

void A2dpProfilePeer::SignalingTimeoutCallback(uint8_t role) const
{
    LOG_INFO("[A2dpProfilePeer]%{public}s \n", __func__);
    auto dispatcher = A2dpStackGetDispatcher();
    if (dispatcher == nullptr) {
        LOG_ERROR("[A2dpProfilePeer] %{public}s dispatcher is not ready\n", __func__);
        return;
    }
    BtAddr address = peerAddress_;
    dispatcher->PostTask([address, role]() {
        A2dpProfile *profile = GetProfileInstance(role);
        if (profile != nullptr) {
            profile->ProcessSignalingTimeoutCallback(address);
        }
    });
}

void A2dpProfilePeer::SetOptionalCodecsSupportState(int state) const
{
    LOG_INFO("[A2dpService] %{public}s state(%{public}d)\n", __func__, state);

    auto &inject = A2dpStackGetInject();
    if (inject.saveOptionalCodecState) {
        inject.saveOptionalCodecState(peerAddress_, state);
    }
}

namespace {
using CodecPriorityMap = std::map<A2dpCodecIndex, A2dpCodecPriority>;

int QueryConfiguredCodecPriority(int codecIndex)
{
    auto &inject = A2dpStackGetInject();
    return inject.getCodecPriority ? inject.getCodecPriority(codecIndex) : -1;
}

void InsertSourceSbcPriority(CodecPriorityMap &priorities)
{
    int value = QueryConfiguredCodecPriority(A2DP_SOURCE_CODEC_INDEX_SBC);
    if (value >= 0) {
        priorities.insert(
            std::make_pair(A2DP_SOURCE_CODEC_INDEX_SBC, A2dpCodecPriority(value * PRIORITY_DEFAULT + 1)));
    } else {
        priorities.insert(
            std::make_pair(A2DP_SOURCE_CODEC_INDEX_SBC, A2dpCodecPriority(PRIORITY_DEFAULT + 1)));
    }
}

void InsertSourceAacPriority(CodecPriorityMap &priorities, uint8_t localRole, bool &codecAacConfig)
{
    const int value = QueryConfiguredCodecPriority(A2DP_SOURCE_CODEC_INDEX_AAC);
    if (value < 0) {
        LOG_INFO("[A2dpProfilePeer]%{public}s default policy, keep AAC source SEP unregistered (SBC preferred)",
            __func__);
        return;
    }
    int aacPrio = value * PRIORITY_DEFAULT + 2;
    LOG_INFO("[A2dpProfilePeer]%{public}s AAC source SEP enabled, preferred over SBC (prio=%{public}d)",
        __func__, aacPrio);
    priorities.insert(std::make_pair(A2DP_SOURCE_CODEC_INDEX_AAC, A2dpCodecPriority(aacPrio)));
    if (localRole == A2DP_ROLE_SOURCE) {
        codecAacConfig = true;
    }
}

void InsertSinkSbcPriority(CodecPriorityMap &priorities)
{
    int value = QueryConfiguredCodecPriority(A2DP_SINK_CODEC_INDEX_SBC);
    if (value >= 0) {
        priorities.insert(
            std::make_pair(A2DP_SINK_CODEC_INDEX_SBC, A2dpCodecPriority(value * PRIORITY_DEFAULT + 1)));
    } else {
        priorities.insert(std::make_pair(
            A2DP_SINK_CODEC_INDEX_SBC, A2dpCodecPriority(PRIORITY_DEFAULT *A2DP_SINK_CODEC_INDEX_SBC + 1)));
    }
}

constexpr int A2DP_CODEC_PRIORITY_DISABLED = -2;

bool InsertSinkAacPriority(CodecPriorityMap &priorities, uint8_t localRole, bool &codecAacConfig)
{
    int value = QueryConfiguredCodecPriority(A2DP_SINK_CODEC_INDEX_AAC);
    if (localRole == A2DP_ROLE_SINK) {
        if (value == A2DP_CODEC_PRIORITY_DISABLED) {
            LOG_INFO("[A2dpProfilePeer]%{public}s AAC sink disabled by config", __func__);
            return false;
        }
        if (value < 0) {
            LOG_INFO("[A2dpProfilePeer]%{public}s AAC sink enabled by default (no sink codec list)",
                __func__);
            value = 1;
        }
        codecAacConfig = true;
    }
    if (value >= 0) {
        priorities.insert(
            std::make_pair(A2DP_SINK_CODEC_INDEX_AAC, A2dpCodecPriority(value * PRIORITY_DEFAULT + 1)));
    }
    return true;
}
} // namespace

void A2dpProfilePeer::CreateDefaultCodecPriority()
{
    LOG_INFO("[A2dpProfilePeer]%{public}s  \n", __func__);
    InsertSourceSbcPriority(defaultCodecPriorities_);
    InsertSourceAacPriority(defaultCodecPriorities_, localRole_, codecAACConfig_);

    InsertSinkSbcPriority(defaultCodecPriorities_);
    if (!InsertSinkAacPriority(defaultCodecPriorities_, localRole_, codecAACConfig_)) {
        return;
    }
}

} // namespace bluetooth
} // namespace OHOS
