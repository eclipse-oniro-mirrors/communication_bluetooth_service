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

#ifndef A2DP_PROFILE_PEER_H
#define A2DP_PROFILE_PEER_H

#include <cstdint>
#include <map>
#include <memory>
#include <string>

#include "a2dp_codec_status.h"
#include "a2dp_def.h"
#include "a2dp_sdp.h"
#include "a2dp_state_machine.h"
#include "avdtp.h"
#include "base_def.h"
#include "btstack.h"
#include "codec/a2dp_codec_constant.h"
#include "codec/a2dp_codec_factory.h"
#include "codec/a2dp_codec_wrapper.h"
#include "queue.h"
#include "sdp.h"
#include "timer.h"

namespace OHOS {
namespace bluetooth {
class GAVDP_LOCAL A2dpStream {
public:

    A2dpStream();

    ~A2dpStream();

    void SetHandle(uint16_t hdl);

    uint16_t GetHandle() const;

    AvdtSepConfig GetPeerSEPInformation() const;

    void SetPeerCapability(AvdtSepConfig cap);

    void SetCodecInfo(CodecInfo data);

    CodecInfo GetCodecInfo() const;

    void SetAcpSeid(uint8_t seid);

    uint8_t GetAcpSeid() const;

    bool GetPeerCap() const;

    void SetPeerCap(bool value);

private:
    uint16_t handle_ = 0;
    uint8_t acpSeid_ = 0;
    AvdtSepConfig peerCapability_{};
    CodecInfo codecInfo_{};
    bool peerCap_ = false;
};

class GAVDP_LOCAL A2dpCodecDecoderObserver : public A2dpDecoderObserver {
public:
    ~A2dpCodecDecoderObserver() override = default;
    void DataAvailable(uint8_t *buf, uint32_t size) override;
};

class GAVDP_LOCAL A2dpProfilePeer {
public:

    A2dpProfilePeer(const BtAddr &addr, uint8_t localRole);

    ~A2dpProfilePeer();

    AvdtSepInfo GetCurrentPeerSep() const;

    void UpdateSepIndex();

    void SetPeerSepInfo(AvdtDiscover seps);

    bool SetPeerCapInfo(uint8_t intSeid, uint8_t acpSeid, AvdtSepConfig cap, uint8_t role);

    void SetStreamHandle(uint16_t handle);

    void SetAcpSeid(uint8_t seid);

    void SetIntSeid(uint8_t seid);

    uint8_t GetAcpSeid() const;

    uint8_t GetIntSeid() const;

    uint8_t GetPeerSepNum() const;

    uint16_t GetStreamHandle() const;

    uint16_t GetPeerMtu() const { return mtu_; }

    BtAddr GetPeerAddress() const;

    AvdtSepConfig GetPeerCapabilityInfo() const;

    A2dpStateMachine *GetStateMachine();

    static void SDPServiceCallback(const BtAddr *addr, const SdpService *serviceArray, const uint16_t serviceNum,
                                   void *context);

    void SetSDPServiceCapability(bool value);

    bool GetSDPServiceCapability() const;

    void SetAvdtpVersion(bool value);

    bool GetAvdtpVersion() const;

    void SetA2dpVersion(bool value);

    bool GetA2dpVersion() const;

    A2dpCodecFactory *GetCodecConfigure() const;

    bool JudgeCapabilityMatched(uint8_t role);

    void StopSignalingTimer() const;

    void SetSignalingTimer(int ms, bool isPeriodic) const;

    void ResetStartRetry();

    uint8_t IncStartRetry();

    void ResetGetCapRetry();

    uint8_t IncGetCapRetry();

    void SignalingTimeoutCallback(uint8_t role) const;

    void ProcessSignalingTimeoutCallback();

    void StartDelayReportTimer();

    void StopDelayReportTimer();

    void DelayReportTimeoutCallback();

    void SetCurrentCmd(uint8_t cmd);

    uint8_t GetCurrentCmd() const;

    int SetUserCodecConfigure(const A2dpSrcCodecInfo &info);

    bool EnableOptionalCodec(bool value);

    void NotifyEncoder();

    void NotifyDecoder();

    void NotifyAudioConfigChanged() const;

    void UpdateConfigure();

    AvdtSepConfig GetReconfig() const;

    bool GetRestart() const;

    void SetRestart(bool value);

    bool GetReconfigTag() const;

    void SetReconfigTag(bool value);

    A2dpSrcCodecStatus GetCodecStatus() const;

    void SetOptionalCodecsSupportState(int state) const;

    ConfigureStream GetConfigure() const;

    void SetConfigure();

    void SaveSentCodecConfig(const uint8_t *codecInfo);
    bool GetSentCodecConfig(uint8_t *codecInfo) const;

    void SetInitSide(bool value);

    bool GetInitSide() const;

    void SetDisconnectIndication(bool value);

    bool GetDisconnectIndication() const;

    bool GetPeerCapComplete(uint8_t role) const;

    void SetPeerCapComplete();

    void UpdatePeerMtu(uint16_t mtu);

    void UpdatePeerEdr(uint8_t edr);

private:
    BT_DISALLOW_COPY_AND_ASSIGN(A2dpProfilePeer);

    void Reconfigure(bool close);

    bool ApplyUserCodecReconfigure(const uint8_t *resultInfo, const uint8_t *resultCapability,
                                   A2dpCodecType preCodecIndex);

    void RegisterSEPConfigureInfo(const BtAddr &addr, uint8_t role);

    void RegisterSourceSep(const BtAddr &addr, AvdtStreamConfig &cfg);
    void RegisterSinkSep(const BtAddr &addr, AvdtStreamConfig &cfg);

    void UpdatePeerCapabilityInfo(uint8_t acpSeid, AvdtSepConfig cap, uint8_t role);

    static bool FindPeerSelectableCapabilityMatched(A2dpSrcCodecInfo &selectableCap, const AvdtSepConfig &cap);

    static int FindMatchedStreamIndex(A2dpCodecFactory *codecFactory, const uint8_t *codecInfo,
                                      const A2dpStream *streamCtrl, int streamNum);

    bool FindCapabilityMatched(const A2dpCodecConfig &config, const uint8_t role);

    bool FindSourceCapabilityMatched(const A2dpCodecConfig &config);

    bool FindSinkCapabilityMatched(const A2dpCodecConfig &config);

    void ChangeUserConfigureInfo(A2dpCodecCapability &userConfig, uint8_t *codecInfo, const A2dpSrcCodecInfo info,
                                 uint8_t channelMode);

    void SelectCodecInfo(A2dpCodecCapability &userConfig, uint8_t *codecInfo, A2dpCodecIndex index);

    static void ParseSDPInformation(const BtAddr &addr, const SdpService *serviceArray, uint16_t serviceNum,
                                    uint8_t role);

    void CreateDefaultCodecPriority();

    void A2dpProfilePeerInit(const BtAddr &addr, const uint8_t localRole);

    bool avdtpVer132_ = false;
    bool a2dpVer132_ = false;
    bool isService_ = false;
    bool restart_ = false;
    uint8_t peerSepIndex_ = 0;
    uint8_t selectbleStreamIndex_ = 0;
    uint8_t localRole_ = 0;
    uint8_t acpId_ = 0;
    uint8_t intId_ = 0;
    uint8_t peerNumSeps_ = 0;
    uint8_t currentCmd_ = EVT_SDP_DISC;
    uint8_t sourceStreamNum_ = (A2DP_SOURCE_CODEC_INDEX_MAX - A2DP_SOURCE_CODEC_INDEX_SBC);
    uint8_t sinkStreamNum_ = (A2DP_SINK_CODEC_INDEX_MAX - A2DP_SINK_CODEC_INDEX_MIN);
    uint16_t streamHandle_ = 0;
    uint8_t startRetryCount_ = 0;
    uint8_t getCapRetryCount_ = 0;
    BtAddr peerAddress_{};
    A2dpStream streamCtrl_[A2DP_CODEC_INDEX_MAX - A2DP_SOURCE_CODEC_INDEX_SBC];
    A2dpCodecFactory *codecConfig_ = nullptr;
    std::map<A2dpCodecIndex, A2dpCodecPriority> defaultCodecPriorities_{};
    ConfigureStream configureStream_ = {};
    uint8_t sentCodecConfig_[A2DP_CODEC_SIZE] = {};
    bool hasSentCodecConfig_ = false;
    A2dpStateMachine stateMachine_{};
    AvdtSepInfo peerSepInfo_[AVDT_NUM_SEPS]{};
    AvdtSepConfig codecReconfig_{};
    std::unique_ptr<utility::Timer> signalingTimer_ = nullptr;
    std::unique_ptr<utility::Timer> delayReportTimer_ = nullptr;
    uint16_t mtu_ = 0;
    bool isInitSide_ = false;
    bool disconnectInd_ = false;
    std::unique_ptr<A2dpDecoderObserver> decoderObserver_ = nullptr;
    uint8_t capNumber_ = 0;
    uint8_t edr_ = 0;
    bool codecAACConfig_ = false;
    bool reconfigTag_ = false;
};
} // namespace bluetooth
} // namespace OHOS
#endif // A2DP_PROFILE_PEER_H
