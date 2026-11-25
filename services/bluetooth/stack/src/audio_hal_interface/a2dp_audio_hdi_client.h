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

#ifndef BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AUDIO_HDI_CLIENT_H
#define BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AUDIO_HDI_CLIENT_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <iremote_object.h>

#include "base/hdi_smq.h"
#include "bluetooth/a2dp/v2_0/ibluetooth_audio_callback.h"
#include "bluetooth/a2dp/v2_0/ibluetooth_audio_session.h"

#include "a2dp_audio_hal_types.h"
#include "sbc_encoder.h"
#include "a2dp_aac_encoder.h"

namespace OHOS {
namespace bluetooth {
class A2dpAudioCallbackImpl;

class A2dpAudioHdiClient {
public:
    static A2dpAudioHdiClient &GetInstance();

    int32_t Init();

    void DeInit();

    void OnPeerConnected(const A2dpHalAddr &addr, bool isSource);

    void OnPeerDisconnected(const A2dpHalAddr &addr);

    void OnCodecChanged(const A2dpHalAddr &addr, const A2dpHalCodecInfo &info);

    void OnAudioPlaying(bool playing);

    void SetActivePeer(const A2dpHalAddr &addr);

    int32_t OnStartRender();
    int32_t OnSuspendRender();
    int32_t OnStopRender();
    int32_t OnChangeCodec(const HDI::Bluetooth::A2dp::V2_0::CodecParam &codecParam);
    int32_t OnGetRenderPosition(uint64_t &latencyNs, uint64_t &frames,
                                HDI::Bluetooth::A2dp::V2_0::BluetoothTimeStamp &time);

    bool EncodeAndSend(const uint8_t *pcm, size_t pcmLen);

private:
    A2dpAudioHdiClient() = default;
    ~A2dpAudioHdiClient() = default;
    A2dpAudioHdiClient(const A2dpAudioHdiClient &) = delete;
    A2dpAudioHdiClient &operator=(const A2dpAudioHdiClient &) = delete;

    int32_t StartSessionLocked();
    int64_t lastSessionRetryNs_ = 0;
    bool EnsureSessionStartedLocked(bool blocking);
    int32_t StopSessionLocked();
    class SessionDeathRecipient : public OHOS::IRemoteObject::DeathRecipient {
    public:
        explicit SessionDeathRecipient(A2dpAudioHdiClient *client) : client_(client) {}
        void OnRemoteDied(const OHOS::wptr<OHOS::IRemoteObject> &object) override;
    private:
        A2dpAudioHdiClient *client_;
    };
    void OnSessionServiceDied();
    void StartReadThreadLocked();
    void StopReadThreadLocked(std::unique_lock<std::recursive_mutex> &lock);
    void ReadLoop();
    void ReportOperationResult(HDI::Bluetooth::A2dp::V2_0::Operation operation,
                               HDI::Bluetooth::A2dp::V2_0::Status status);
    void UpdateSbcParamLocked();
    void ResetPeerMediaStateLocked();
    void TakeOverPendingPeerLocked(std::unique_lock<std::recursive_mutex> &lock);
    void RefreshMediaGeometryLocked();
    void RecomputePacketGeometryLocked();
    void FlushMediaQueueLocked();
    void PaceNextFrame(int64_t &nextSendNs, int64_t packetDurationNs) const;
    void ApplyPendingCodecLocked();
    void ApplyNegotiatedSbcInfoLocked(uint64_t packedSbcInfo);
    void ApplyNegotiatedAacInfoLocked(uint64_t packedAacInfo);
    void ClampAacBitRateByMtuLocked();
    bool EncodeAacAndSend(const uint8_t *pcm, size_t pcmLen);
    uint32_t ComputePacketFramesLocked();
    uint32_t ComputeMaxPacketsPerCall(uint32_t framesPerPacket) const;
    int32_t SendOneSbcPacketLocked(uint32_t packetFrames, bool &encodeOk);
    void LogEncodedSbcHeaderOnceLocked(size_t hdrLen, size_t frameLen);
    void UpdateSendStatsLocked(int32_t sendResult, uint32_t packetFrames);
    bool SendOneAacFrameLocked(size_t aacFrameBytes, bool &encodeFailed);
    void ApplyPendingAacCodecLocked(const A2dpHalCodecInfo &info);
    bool RetryAacInitWithFallbackBitratesLocked();
    void ApplyPendingSbcCodecLocked(const A2dpHalCodecInfo &info);
    void ApplySbcChannelModeLocked(uint8_t channelMode);
    bool WaitSessionProxyLocked();
    bool HasSessionProxyLocked();
    bool TryRefreshSessionProxy(int attempt);
    bool StartAudioSessionLocked(const HDI::Bluetooth::A2dp::V2_0::StartSessionParams &params);
    bool TryStartSessionOnce(const HDI::Bluetooth::A2dp::V2_0::StartSessionParams &params, int attempt, int32_t &ret,
                             bool &aborted);
    void RegisterSessionDeathRecipientLocked();
    bool ApplyCodecSampleRateLocked(uint32_t sampleRate);
    bool ApplyCodecBitsPerSampleLocked(uint32_t bitsPerSample);
    bool ApplyCodecChannelModeLocked(uint32_t channelMode);
    void UpdateSbcGeometryFromPcmLocked();
    void ReinitAacForGeometryLocked();
    void FallbackToSbcLocked(const char *reason);
    void RestartSessionForGeometryLocked(std::unique_lock<std::recursive_mutex> &lock);
    void DrainMediaQueueWhileIdle(const std::shared_ptr<HDI::Base::SharedMemQueue<uint8_t>> &queue,
                                  int64_t &lastIdleLogNs, int64_t &nextSendNs);
    void HandlePcmUnderflow(size_t packetBytes, int64_t &underflowPackets, int64_t &lastUnderflowLogNs,
                            int64_t &nextSendNs);

    std::mutex sessionOpMutex_;
    mutable std::recursive_mutex mutex_;
    sptr<HDI::Bluetooth::A2dp::V2_0::IBluetoothAudioSession> session_{};
    sptr<A2dpAudioCallbackImpl> callback_{};
    sptr<OHOS::IRemoteObject::DeathRecipient> deathRecipient_{};
    sptr<OHOS::IRemoteObject> sessionRemote_{};
    std::shared_ptr<HDI::Base::SharedMemQueue<uint8_t>> mediaQueue_{};
    bool sessionStarted_ = false;

    std::thread readThread_;
    std::atomic<bool> reading_{false};

    std::atomic<bool> streaming_{false};
    std::atomic<uint64_t> idleDroppedBytes_{0};

    A2dpHalAddr activePeer_ = {};
    bool hasActivePeer_ = false;
    uint32_t sessionGeneration_ = 0;

    static constexpr uint32_t SAMPLE_RATE_44100 = 44100;
    static constexpr uint32_t SAMPLE_RATE_48000 = 48000;
    uint32_t pcmSampleRate_ = SAMPLE_RATE_44100;
    uint32_t pcmBitsPerSample_ = 16;
    uint32_t pcmChannelMode_ = 2;

    sbc::CodecParam sbcParam_{};
    sbc::Encoder sbcEncoder_{};
    size_t pcmBytesPerFrame_ = 512;
    size_t pcmBytesPerPacket_ = 512;
    int64_t frameDurationNs_ = 0;
    int64_t packetDurationNs_ = 0;
    bool sbcParamNegotiated_ = false;
    bool sbcHdrLogged_ = false;
    A2dpHalAddr pendingCodecAddr_ = {};

    bool hasPendingCodec_ = false;
    A2dpHalCodecInfo pendingCodecInfo_ = {};

    uint32_t sbcFramesPerPacket_ = 1;
    size_t sbcFrameLen_ = 0;
    std::atomic<size_t> measuredSbcFrameLen_{0};
    int peerMediaMtu_ = 0;

    uint32_t framesCap_ = 0;
    uint32_t badParamStreak_ = 0;
    uint32_t goodSendStreak_ = 0;

    std::map<uint64_t, A2dpHalCodecInfo> codecCache_ {};
    static constexpr int addrByteCount = A2DP_HAL_ADDR_LEN;
    static constexpr int bitsPerByte = 8;
    static constexpr int addrTypeShift = addrByteCount * bitsPerByte;
    static uint64_t PeerKey(const A2dpHalAddr &addr)
    {
        uint64_t key = 0;
        for (int i = 0; i < addrByteCount; i++) {
            key |= static_cast<uint64_t>(addr.addr[i]) << (bitsPerByte * i);
        }
        key |= static_cast<uint64_t>(addr.type) << addrTypeShift;
        return key;
    }

    bool aacMode_ = false;
    uint32_t aacBitRate_ = 0;
    A2dpAacEncoder aacEncoder_ {};
    std::vector<uint8_t> aacBuffer_ {};

    std::vector<uint8_t> aacPcmAccum_ {};

    int64_t lastSuspendIssuedNs_ = 0;
    int64_t lastStartRenderNs_ = 0;

    std::vector<uint8_t> pcmAccum_{};
    std::vector<uint8_t> pcmBuffer_{};

    bool keepStreamOnPause_ {true};
    std::vector<uint8_t> sbcBuffer_{};

    std::atomic<uint64_t> sentBytes_{0};
    std::atomic<uint64_t> consumedPcmBytes_{0};
    uint64_t encodeFrameCount_ = 0;
};
} // namespace bluetooth
} // namespace OHOS

#endif // BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AUDIO_HDI_CLIENT_H
