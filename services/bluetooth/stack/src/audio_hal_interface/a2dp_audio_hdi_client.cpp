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

#include "a2dp_audio_hdi_client.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sched.h>
#include <string>
#include <unistd.h>

#include "a2dp_audio_callback_impl.h"
#include "a2dp_audio_hal_port.h"
#include "idevmgr_hdi.h"
#include "iservmgr_hdi.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {
namespace {
constexpr int PACKET_SEND_SLEEP_MS = 11;
constexpr int64_t SMQ_READ_TIMEOUT_NS = 20 * 1000 * 1000;
constexpr uint8_t SBC_ENCODE_BITPOOL = 40;

constexpr size_t SBC_MAX_FRAME_LEN = 512;
constexpr uint32_t SBC_MAX_FRAMES_PER_PACKET = 4;
constexpr size_t AVDTP_RTP_HEADER_LEN = 12;
constexpr size_t SBC_PAYLOAD_HEADER_LEN = 1;
constexpr int32_t AVDT_DEFAULT_MEDIA_MTU = 672;
constexpr uint32_t K_BAD_PARAM_STREAK_LIMIT = 10;
constexpr uint32_t K_GOOD_SEND_STREAK_RESET = 100;
constexpr uint32_t K_MIN_FRAMES_PER_PACKET = 4;
constexpr uint32_t SBC_SAMPLES_PER_FRAME = 128;
constexpr uint32_t PCM_CALLBACKS_PER_SECOND = 50;
constexpr uint32_t SBC_SAMPLES_PER_CALL_44100 = 882;
constexpr uint32_t MAX_PACKETS_PER_CALL = 3;

constexpr size_t PCM_PACKET_BUFFER_MAX = 4096;
constexpr size_t PCM_ACCUM_MAX_FRAMES = 4096;
constexpr size_t PCM_ACCUM_KEEP_FRAMES = 12;
constexpr size_t SBC_FRAME_LEN_ESTIMATE_DIVISOR = 4;
constexpr size_t MEDIA_QUEUE_FLUSH_CHUNK_BYTES = 1024;
constexpr uint32_t MONO_CHANNELS = 1;
constexpr uint32_t STEREO_CHANNELS = 2;
constexpr uint8_t BITS_TO_BYTES_SHIFT = 3;
constexpr int BITS_PER_BYTE = 8;
constexpr int64_t NS_PER_SECOND = 1000 * 1000 * 1000;
constexpr int64_t UNDERFLOW_LOG_INTERVAL_NS = NS_PER_SECOND;
constexpr int64_t MAX_PACING_DEBT_NS = 40 * 1000 * 1000;
constexpr int MEDIA_QUEUE_FLUSH_MAX_CHUNKS = 1024;
constexpr uint32_t PCM_BITS_PER_SAMPLE_8 = 8;
constexpr uint32_t PCM_BITS_PER_SAMPLE_16 = 16;
constexpr int READ_THREAD_RT_PRIORITY = 2;
constexpr int64_t STALE_SUSPEND_GUARD_NS = 3 * NS_PER_SECOND;
constexpr int MICROSECOND_PER_MILLISECOND = 1000;
constexpr int IDLE_POLL_INTERVAL_US = 2 * MICROSECOND_PER_MILLISECOND;
constexpr int SESSION_PROXY_RETRY_TIMES = 20;
constexpr int64_t SESSION_RETRY_GUARD_NS = 1000 * 1000 * 1000LL;
constexpr int SESSION_PROXY_RETRY_MS = 50;
constexpr int START_SESSION_RETRY_TIMES = 10;

constexpr uint32_t AAC_DEFAULT_BIT_RATE = 256000;
constexpr size_t AAC_MAX_PACKET_LEN = 1500;
constexpr size_t AAC_ACCUM_MAX_FRAMES = 256;
constexpr uint32_t AAC_BIT_RATE_TARGET_PERCENT = 90;
constexpr uint32_t PERCENT_FULL = 100;
constexpr int AAC_BITRATE_HI_BYTE_SHIFT = 16;
constexpr int AAC_BITRATE_MID_BYTE_SHIFT = 8;
constexpr int AAC_MTU_CAP_NUMERATOR = 2;
constexpr int AAC_MTU_CAP_DENOMINATOR = 3;

constexpr int AAC_PACKED_BITRATE_HI_SHIFT = 24;
constexpr int AAC_PACKED_BITRATE_MID_SHIFT = 32;
constexpr int AAC_PACKED_BITRATE_LO_SHIFT = 40;

constexpr int SBC_PACKED_BLOCKS_ALLOC_SHIFT = 8;
constexpr int SBC_PACKED_MIN_BITPOOL_SHIFT = 16;
constexpr int SBC_PACKED_MAX_BITPOOL_SHIFT = 24;

constexpr uint32_t SBC_BLOCK_COUNT_4 = 4;
constexpr uint32_t SBC_BLOCK_COUNT_8 = 8;
constexpr uint32_t SBC_BLOCK_COUNT_12 = 12;
constexpr uint32_t SBC_BLOCK_COUNT_16 = 16;
constexpr uint32_t SBC_SUBBAND_COUNT_4 = 4;
constexpr uint32_t SBC_SUBBAND_COUNT_8 = 8;

constexpr uint64_t FRAME_LOG_INTERVAL = 100;

constexpr size_t SBC_HEADER_BYTE_0 = 0;
constexpr size_t SBC_HEADER_BYTE_1 = 1;
constexpr size_t SBC_HEADER_BYTE_2 = 2;
constexpr size_t SBC_HEADER_BYTE_3 = 3;

constexpr const char *BLUETOOTH_AUDIO_SESSION_SERVICE_NAME = "bluetooth_audio_session_service";
constexpr const char *AUDIO_BLUETOOTH_HDI_SERVICE_NAME = "audio_bluetooth_hdi_service";

int64_t GetMonotonicNowNs()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * NS_PER_SECOND + ts.tv_nsec;
}

constexpr uint32_t PORT_MISSING_LOG_INTERVAL = 100;

void LogPortMissingOnce(const char *api, uint32_t extra)
{
    static std::atomic<uint32_t> missCount {0};
    const uint32_t count = missCount.fetch_add(1) + 1;
    if ((count % PORT_MISSING_LOG_INTERVAL) == 1) {
        A2dpHalLogError("[A2dpAudioHdi] HAL port not registered, %{public}s dropped (extra=%{public}u, "
            "total=%{public}u) -- check SrcInit/port register order", api, extra, count);
    }
}

int32_t HalWriteFrame(const uint8_t *data, uint32_t size, uint32_t timeStamp)
{
    A2dpAudioHalPort *port = A2dpAudioHalPortRegistry::GetInstance();
    if (port == nullptr) {
        LogPortMissingOnce("write frame", size);
        return -1;
    }
    return port->WriteFrame(data, size, timeStamp);
}

bool HalIsStreaming()
{
    A2dpAudioHalPort *port = A2dpAudioHalPortRegistry::GetInstance();
    if (port == nullptr) {
        return true;
    }
    return port->IsStreaming();
}

int32_t HalGetMediaMtu(const A2dpHalAddr &addr)
{
    A2dpAudioHalPort *port = A2dpAudioHalPortRegistry::GetInstance();
    if (port == nullptr) {
        LogPortMissingOnce("get media mtu", 0);
        return -1;
    }
    return port->GetMediaMtu(addr);
}

int32_t HalSetActivePeer(const A2dpHalAddr &addr, bool isEmpty)
{
    A2dpAudioHalPort *port = A2dpAudioHalPortRegistry::GetInstance();
    if (port == nullptr) {
        LogPortMissingOnce("set active peer", static_cast<uint32_t>(isEmpty));
        return -1;
    }
    return port->SetActivePeer(addr, isEmpty);
}

int32_t HalRequestSbcFallback(const A2dpHalAddr &addr)
{
    A2dpAudioHalPort *port = A2dpAudioHalPortRegistry::GetInstance();
    if (port == nullptr) {
        LogPortMissingOnce("request sbc fallback", 0);
        return -1;
    }
    return port->RequestSbcFallback(addr);
}
} // namespace

A2dpAudioHdiClient &A2dpAudioHdiClient::GetInstance()
{
    static A2dpAudioHdiClient instance;
    return instance;
}

int32_t A2dpAudioHdiClient::Init()
{
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    A2dpHalLogInfo("[A2dpAudioHdi] Init");
    if (callback_ == nullptr) {
        callback_ = new A2dpAudioCallbackImpl();
    }
    if (deathRecipient_ == nullptr) {
        deathRecipient_ = new SessionDeathRecipient(this);
    }
    pcmBuffer_.resize(PCM_PACKET_BUFFER_MAX);
    sbcBuffer_.resize(SBC_MAX_FRAME_LEN *SBC_MAX_FRAMES_PER_PACKET + SBC_PAYLOAD_HEADER_LEN + 1);

    aacBuffer_.resize(AAC_MAX_PACKET_LEN);
    UpdateSbcParamLocked();
    return 0;
}

void A2dpAudioHdiClient::DeInit()
{
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    A2dpHalLogInfo("[A2dpAudioHdi] DeInit");
    StopReadThreadLocked(lock);
    lock.unlock();
    StopSessionLocked();
    lock.lock();
    aacMode_ = false;
    aacEncoder_.DeInit();
    callback_ = nullptr;
    hasActivePeer_ = false;
    sessionGeneration_++;
    pendingCodecAddr_ = {};
}

void A2dpAudioHdiClient::OnPeerConnected(const A2dpHalAddr &addr, bool isSource)
{
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    A2dpHalLogInfo("[A2dpAudioHdi] OnPeerConnected");
    bool deferSwitch = false;
    if (hasActivePeer_ && reading_) {
        A2dpHalLogInfo("[A2dpAudioHdi] OnPeerConnected: current peer is playing, defer switch");
        pendingCodecAddr_ = addr;
        hasPendingCodec_ = true;
        auto cached = codecCache_.find(PeerKey(addr));
        if (cached != codecCache_.end()) {
            pendingCodecInfo_ = cached->second;
        }
        deferSwitch = true;
    } else {
        sbcParamNegotiated_ = false;
        peerMediaMtu_ = 0;
        sbcFrameLen_ = 0;
        measuredSbcFrameLen_.store(0);
        sbcFramesPerPacket_ = 1;
        pcmBytesPerPacket_ = pcmBytesPerFrame_;
        aacMode_ = false;
        aacEncoder_.DeInit();
        UpdateSbcParamLocked();
        activePeer_ = addr;
        hasActivePeer_ = true;
        ApplyPendingCodecLocked();
    }
    lock.unlock();
    auto devmgr = OHOS::HDI::DeviceManager::V1_0::IDeviceManager::Get();
    if (devmgr != nullptr) {
        devmgr->LoadDevice(AUDIO_BLUETOOTH_HDI_SERVICE_NAME);
        if (!deferSwitch && isSource) {
            devmgr->LoadDevice(BLUETOOTH_AUDIO_SESSION_SERVICE_NAME);
        }
    }
    if (!deferSwitch && isSource) {
        StartSessionLocked();
    }
}

void A2dpAudioHdiClient::OnPeerDisconnected(const A2dpHalAddr &addr)
{
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    A2dpHalLogInfo("[A2dpAudioHdi] OnPeerDisconnected");
    if (memcmp(&addr, &activePeer_, sizeof(A2dpHalAddr)) != 0) {
        A2dpHalLogInfo("[A2dpAudioHdi] OnPeerDisconnected ignored, not current active peer");
        if (hasPendingCodec_ && memcmp(&addr, &pendingCodecAddr_, sizeof(A2dpHalAddr)) == 0) {
            hasPendingCodec_ = false;
            pendingCodecInfo_ = {};
            pendingCodecAddr_ = {};
            A2dpHalLogInfo("[A2dpAudioHdi] OnPeerDisconnected: cleared pending codec for disconnected peer");
        }
        return;
    }
    StopReadThreadLocked(lock);
    streaming_ = false;
    lock.unlock();
    StopSessionLocked();
    lock.lock();
    ResetPeerMediaStateLocked();
    if (hasPendingCodec_) {
        TakeOverPendingPeerLocked(lock);
    } else {
        hasPendingCodec_ = false;
        pendingCodecInfo_ = {};
        pendingCodecAddr_ = {};
    }
}

void A2dpAudioHdiClient::ResetPeerMediaStateLocked()
{
    hasActivePeer_ = false;
    sessionGeneration_++;
    sbcParamNegotiated_ = false;
    peerMediaMtu_ = 0;
    sbcFrameLen_ = 0;
    measuredSbcFrameLen_.store(0);
    sbcFramesPerPacket_ = 1;
    pcmBytesPerPacket_ = pcmBytesPerFrame_;
    aacMode_ = false;
    sbcHdrLogged_ = false;
    aacEncoder_.DeInit();
    UpdateSbcParamLocked();
    lastSuspendIssuedNs_ = 0;
    lastStartRenderNs_ = 0;
}

void A2dpAudioHdiClient::TakeOverPendingPeerLocked(std::unique_lock<std::recursive_mutex> &lock)
{
    activePeer_ = pendingCodecAddr_;
    hasActivePeer_ = true;
    A2dpHalLogInfo("[A2dpAudioHdi] take over pending peer after current peer disconnected");

    auto it = codecCache_.find(PeerKey(activePeer_));
    if (it != codecCache_.end()) {
        pendingCodecInfo_ = it->second;
        pendingCodecAddr_ = activePeer_;
        ApplyPendingCodecLocked();
        lock.unlock();
        StartSessionLocked();
        lock.lock();
        StartReadThreadLocked();
        hasPendingCodec_ = false;
        pendingCodecInfo_ = {};
        pendingCodecAddr_ = {};
    } else {
        hasPendingCodec_ = false;
        pendingCodecInfo_ = {};
        pendingCodecAddr_ = {};
        lock.unlock();
        StartSessionLocked();
        lock.lock();
    }
}

void A2dpAudioHdiClient::OnCodecChanged(const A2dpHalAddr &addr, const A2dpHalCodecInfo &info)
{
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    A2dpHalLogInfo("[A2dpAudioHdi] OnCodecChanged codecType(%{public}hhu) sampleRate(0x%{public}x) "
        "channelMode(0x%{public}x)",
        info.codecType, info.sampleRate, info.channelMode);
    pendingCodecInfo_ = info;
    pendingCodecAddr_ = addr;
    hasPendingCodec_ = true;
    codecCache_[PeerKey(addr)] = info;
    if (reading_) {
        A2dpHalLogInfo("[A2dpAudioHdi] OnCodecChanged: read thread running, defer config");
        return;
    }
    ApplyPendingCodecLocked();
}

void A2dpAudioHdiClient::SetActivePeer(const A2dpHalAddr &addr)
{
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    A2dpHalLogInfo("[A2dpAudioHdi] SetActivePeer");
    activePeer_ = addr;
    hasActivePeer_ = true;
    auto it = codecCache_.find(PeerKey(addr));
    if (it != codecCache_.end()) {
        pendingCodecInfo_ = it->second;
        pendingCodecAddr_ = addr;
        hasPendingCodec_ = true;
        if (!reading_) {
            ApplyPendingCodecLocked();
        }
    } else {
        aacMode_ = false;
        UpdateSbcParamLocked();
    }
}

void A2dpAudioHdiClient::ApplyPendingCodecLocked()
{
    if (!hasPendingCodec_) {
        return;
    }
    if (memcmp(&pendingCodecAddr_, &activePeer_, sizeof(A2dpHalAddr)) != 0) {
        auto cached = codecCache_.find(PeerKey(activePeer_));
        if (cached == codecCache_.end()) {
            A2dpHalLogInfo("[A2dpAudioHdi] ApplyPendingCodecLocked: pending codec addr mismatch, defer");
            return;
        }
        A2dpHalLogInfo("[A2dpAudioHdi] ApplyPendingCodecLocked: pending codec addr mismatch, "
            "use cached codec of active peer");
        pendingCodecInfo_ = cached->second;
        pendingCodecAddr_ = activePeer_;
    }
    hasPendingCodec_ = false;
    A2dpHalCodecInfo info = pendingCodecInfo_;
    pendingCodecInfo_ = {};
    pendingCodecAddr_ = {};

    if (info.codecType == A2DP_HAL_CODEC_TYPE_AAC) {
        ApplyPendingAacCodecLocked(info);
        return;
    }
    ApplyPendingSbcCodecLocked(info);
}

void A2dpAudioHdiClient::ApplyPendingAacCodecLocked(const A2dpHalCodecInfo &info)
{
    aacMode_ = true;
    pcmSampleRate_ = (info.sampleRate & A2DP_HAL_AAC_SAMPLE_RATE_OCTET2_48000) ?
        SAMPLE_RATE_48000 : SAMPLE_RATE_44100;

    pcmChannelMode_ = ((info.channelMode & A2DP_HAL_AAC_CHANNEL_MODE_MSK) == A2DP_HAL_AAC_CHANNEL_MODE_SINGLE) ?
        MONO_CHANNELS : STEREO_CHANNELS;
    ApplyNegotiatedAacInfoLocked(info.codecSpecific1);
    UpdateSbcParamLocked();
    aacEncoder_.DeInit();
    aacPcmAccum_.clear();
    if (pcmBitsPerSample_ == PCM_BITS_PER_SAMPLE_8) {
        A2dpHalLogWarn("[A2dpAudioHdi] ApplyPendingAacCodecLocked: aac requires 16-bit pcm, force 16 instead of 8");
        pcmBitsPerSample_ = PCM_BITS_PER_SAMPLE_16;
    }
    bool aacReady = aacEncoder_.Init(pcmSampleRate_, pcmChannelMode_, aacBitRate_);
    if (!aacReady) {
        aacReady = RetryAacInitWithFallbackBitratesLocked();
    }
    if (!aacReady) {
        aacEncoder_.DeInit();
        aacMode_ = false;
        UpdateSbcParamLocked();
        A2dpHalLogError("[A2dpAudioHdi] ApplyPendingCodecLocked: aac unavailable, fallback to sbc, "
            "rate(%{public}u) channels(%{public}u)", pcmSampleRate_, pcmChannelMode_);
    }
    A2dpHalLogInfo("[A2dpAudioHdi] ApplyPendingCodecLocked: aac mode, "
        "rate(%{public}u) channels(%{public}u) bitRate(%{public}u) encoderReady(%{public}d) aacMode(%{public}d)",
        pcmSampleRate_, pcmChannelMode_, aacBitRate_, aacReady, static_cast<int32_t>(aacMode_));
}

bool A2dpAudioHdiClient::RetryAacInitWithFallbackBitratesLocked()
{
    A2dpHalLogError("[A2dpAudioHdi] ApplyPendingCodecLocked: aac encoder init failed at %{public}u bps, retry",
        aacBitRate_);
    static const uint32_t kAacFallbackBitrates[] = {192000, 160000, 128000};
    bool aacReady = false;
    for (uint32_t br : kAacFallbackBitrates) {
        aacEncoder_.DeInit();
        if (aacEncoder_.Init(pcmSampleRate_, pcmChannelMode_, br)) {
            aacBitRate_ = br;
            aacReady = true;
            A2dpHalLogInfo("[A2dpAudioHdi] aac encoder init ok with fallback bitrate(%{public}u)", br);
            break;
        }
    }
    if (!aacReady) {
        A2dpHalLogError("[A2dpAudioHdi] aac encoder unavailable after all fallback bitrates, "
            "stream stays silent");
    }
    return aacReady;
}

void A2dpAudioHdiClient::ApplyPendingSbcCodecLocked(const A2dpHalCodecInfo &info)
{
    aacMode_ = false;
    sbcHdrLogged_ = false;
    aacEncoder_.DeInit();
    if (info.sampleRate & A2DP_HAL_SBC_SAMPLE_RATE_48000) {
        sbcParam_.frequency = sbc::SBC_FREQ_48000;
        pcmSampleRate_ = SAMPLE_RATE_48000;
    } else {
        sbcParam_.frequency = sbc::SBC_FREQ_44100;
        pcmSampleRate_ = SAMPLE_RATE_44100;
    }

    ApplySbcChannelModeLocked(info.channelMode);
    if (info.codecSpecific1 != 0) {
        ApplyNegotiatedSbcInfoLocked(info.codecSpecific1);
    }
    UpdateSbcParamLocked();
}

void A2dpAudioHdiClient::ApplySbcChannelModeLocked(uint8_t channelMode)
{
    switch (channelMode) {
        case A2DP_HAL_SBC_CHANNEL_MODE_MONO:
            sbcParam_.channelMode = sbc::SBC_CHANNEL_MODE_MONO;
            pcmChannelMode_ = MONO_CHANNELS;
            break;
        case A2DP_HAL_SBC_CHANNEL_MODE_DUAL:
            sbcParam_.channelMode = sbc::SBC_CHANNEL_MODE_DUAL_CHANNEL;
            pcmChannelMode_ = STEREO_CHANNELS;
            break;
        case A2DP_HAL_SBC_CHANNEL_MODE_STEREO:
            sbcParam_.channelMode = sbc::SBC_CHANNEL_MODE_STEREO;
            pcmChannelMode_ = STEREO_CHANNELS;
            break;
        case A2DP_HAL_SBC_CHANNEL_MODE_JOINT_STEREO:
            sbcParam_.channelMode = sbc::SBC_CHANNEL_MODE_JOINT_STEREO;
            pcmChannelMode_ = STEREO_CHANNELS;
            break;
        default: {
            if ((channelMode & A2DP_HAL_SBC_CHANNEL_MODE_STEREO) != 0) {
                sbcParam_.channelMode = sbc::SBC_CHANNEL_MODE_STEREO;
                pcmChannelMode_ = STEREO_CHANNELS;
            } else if ((channelMode & A2DP_HAL_SBC_CHANNEL_MODE_JOINT_STEREO) != 0) {
                sbcParam_.channelMode = sbc::SBC_CHANNEL_MODE_JOINT_STEREO;
                pcmChannelMode_ = STEREO_CHANNELS;
            } else if ((channelMode & A2DP_HAL_SBC_CHANNEL_MODE_DUAL) != 0) {
                sbcParam_.channelMode = sbc::SBC_CHANNEL_MODE_DUAL_CHANNEL;
                pcmChannelMode_ = STEREO_CHANNELS;
            } else {
                sbcParam_.channelMode = sbc::SBC_CHANNEL_MODE_MONO;
                pcmChannelMode_ = MONO_CHANNELS;
            }
            break;
        }
    }
    A2dpHalLogInfo("[A2dpAudioHdi] SBC channelMode negotiated(0x%{public}x) -> "
        "encoder(%{public}u) channels(%{public}u)",
        static_cast<uint32_t>(channelMode), static_cast<uint32_t>(sbcParam_.channelMode), pcmChannelMode_);
}

void A2dpAudioHdiClient::ApplyNegotiatedAacInfoLocked(uint64_t packedAacInfo)
{
    uint32_t negotiatedBitRate = 0;
    if (packedAacInfo != 0) {
        negotiatedBitRate =
            (static_cast<uint32_t>((packedAacInfo >> AAC_PACKED_BITRATE_HI_SHIFT) & 0x7F) <<
                AAC_BITRATE_HI_BYTE_SHIFT) |
            (static_cast<uint32_t>((packedAacInfo >> AAC_PACKED_BITRATE_MID_SHIFT) & 0xFF) <<
                AAC_BITRATE_MID_BYTE_SHIFT) |
            static_cast<uint32_t>((packedAacInfo >> AAC_PACKED_BITRATE_LO_SHIFT) & 0xFF);
    }
    if (negotiatedBitRate == 0 || negotiatedBitRate > AAC_DEFAULT_BIT_RATE) {
        aacBitRate_ = AAC_DEFAULT_BIT_RATE;
    } else {
        aacBitRate_ = negotiatedBitRate;
    }
    aacBitRate_ = aacBitRate_ * AAC_BIT_RATE_TARGET_PERCENT / PERCENT_FULL;
    A2dpHalLogInfo("[A2dpAudioHdi] negotiated AAC: negotiatedBitRate(%{public}u) applied(%{public}u)",
        negotiatedBitRate, aacBitRate_);
}

void A2dpAudioHdiClient::ClampAacBitRateByMtuLocked()
{
    if (!aacMode_) {
        return;
    }
    int peerMtu = HalGetMediaMtu(activePeer_);
    if (peerMtu <= 0) {
        return;
    }
    uint64_t maxFrameBytes = (peerMtu > AVDTP_RTP_HEADER_LEN) ? (peerMtu - AVDTP_RTP_HEADER_LEN) : peerMtu;
    uint64_t mtuCap = maxFrameBytes * BITS_PER_BYTE * pcmSampleRate_ / A2dpAacEncoder::aacFrameSamples *
        AAC_MTU_CAP_NUMERATOR / AAC_MTU_CAP_DENOMINATOR;
    if (mtuCap != 0 && aacBitRate_ > mtuCap) {
        A2dpHalLogInfo("[A2dpAudioHdi] clamp aac bitRate %{public}u -> %{public}" PRIu64 " by peer media mtu "
            "%{public}d", aacBitRate_, mtuCap, peerMtu);
        const uint32_t clampedBitRate = static_cast<uint32_t>(mtuCap);
        const uint32_t prevBitRate = aacBitRate_;
        aacBitRate_ = clampedBitRate;
        aacEncoder_.DeInit();
        if (aacEncoder_.Init(pcmSampleRate_, pcmChannelMode_, aacBitRate_)) {
            return;
        }
        A2dpHalLogWarn("[A2dpAudioHdi] clamp aac bitRate: reinit failed, rollback to %{public}u", prevBitRate);
        aacBitRate_ = prevBitRate;
        aacEncoder_.DeInit();
        if (aacEncoder_.Init(pcmSampleRate_, pcmChannelMode_, aacBitRate_) ||
            RetryAacInitWithFallbackBitratesLocked()) {
            return;
        }
        FallbackToSbcLocked("clamp aac bitRate: aac encoder reinit failed");
    }
}

void A2dpAudioHdiClient::FallbackToSbcLocked(const char *reason)
{
    aacEncoder_.DeInit();
    aacPcmAccum_.clear();
    aacMode_ = false;
    sbcHdrLogged_ = false;
    UpdateSbcParamLocked();
    A2dpHalLogError("[A2dpAudioHdi] %{public}s, fallback to sbc and request renegotiation", reason);
    const int32_t ret = HalRequestSbcFallback(activePeer_);
    A2dpHalLogInfo("[A2dpAudioHdi] request sbc renegotiation ret(%{public}d)", ret);
}

void A2dpAudioHdiClient::ApplyNegotiatedSbcInfoLocked(uint64_t packedSbcInfo)
{
    uint8_t blocksAllocByte = static_cast<uint8_t>((packedSbcInfo >> SBC_PACKED_BLOCKS_ALLOC_SHIFT) & 0xFF);
    uint8_t minBitpool = static_cast<uint8_t>((packedSbcInfo >> SBC_PACKED_MIN_BITPOOL_SHIFT) & 0xFF);
    uint8_t maxBitpool = static_cast<uint8_t>((packedSbcInfo >> SBC_PACKED_MAX_BITPOOL_SHIFT) & 0xFF);

    switch (blocksAllocByte & A2DP_HAL_SBC_BLOCKS_MSK) {
        case A2DP_HAL_SBC_BLOCKS_4:
            sbcParam_.blocks = sbc::SBC_BLOCK4;
            break;
        case A2DP_HAL_SBC_BLOCKS_8:
            sbcParam_.blocks = sbc::SBC_BLOCK8;
            break;
        case A2DP_HAL_SBC_BLOCKS_12:
            sbcParam_.blocks = sbc::SBC_BLOCK12;
            break;
        case A2DP_HAL_SBC_BLOCKS_16:
        default:
            sbcParam_.blocks = sbc::SBC_BLOCK16;
            break;
    }
    const bool useSubband4 = ((blocksAllocByte & A2DP_HAL_SBC_SUBBAND_MSK) == A2DP_HAL_SBC_SUBBAND_4);
    sbcParam_.subbands = useSubband4 ? sbc::SBC_SUBBAND4 : sbc::SBC_SUBBAND8;
    sbcParam_.allocation = ((blocksAllocByte & A2DP_HAL_SBC_ALLOC_MODE_MSK) == A2DP_HAL_SBC_ALLOC_MODE_S)
                               ? sbc::SBC_ALLOCATION_SNR
                               : sbc::SBC_ALLOCATION_LOUDNESS;
    uint8_t bitpool = (maxBitpool > SBC_ENCODE_BITPOOL) ? SBC_ENCODE_BITPOOL : maxBitpool;
    if (bitpool < minBitpool) {
        bitpool = minBitpool;
    }
    if (bitpool >= A2DP_HAL_SBC_MIN_BITPOOL) {
        sbcParam_.bitpool = bitpool;
    }
    A2dpHalLogInfo("[A2dpAudioHdi] SBC negotiated: blocks(%{public}u) subbands(%{public}u) bitpool(%{public}u) "
        "channelMode(%{public}u) peerMinBitpool(%{public}u) peerMaxBitpool(%{public}u)",
        static_cast<uint32_t>(sbcParam_.blocks), static_cast<uint32_t>(sbcParam_.subbands),
        static_cast<uint32_t>(sbcParam_.bitpool), static_cast<uint32_t>(sbcParam_.channelMode),
        static_cast<uint32_t>(minBitpool), static_cast<uint32_t>(maxBitpool));
    sbcParamNegotiated_ = true;
}

void A2dpAudioHdiClient::OnAudioPlaying(bool playing)
{
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    A2dpHalLogInfo("[A2dpAudioHdi] OnAudioPlaying playing(%{public}d) sessionStarted(%{public}d)",
        playing, sessionStarted_);
    if (playing) {
        streaming_ = true;
        if (aacMode_) {
            ClampAacBitRateByMtuLocked();
        }
        if (sessionStarted_) {
            StartReadThreadLocked();
        } else {
            lock.unlock();
            int32_t startRet = StartSessionLocked();
            lock.lock();
            if (startRet == 0) {
                StartReadThreadLocked();
            } else {
                A2dpHalLogError("[A2dpAudioHdi] OnAudioPlaying start session failed");
            }
        }
    } else {
        streaming_ = false;
        int64_t nowNs = GetMonotonicNowNs();
        bool staleSuspend = lastStartRenderNs_ > lastSuspendIssuedNs_ &&
                            nowNs - lastStartRenderNs_ < STALE_SUSPEND_GUARD_NS;
        if (!staleSuspend) {
            StopReadThreadLocked(lock);
        }
    }
}

int32_t A2dpAudioHdiClient::OnStartRender()
{
    A2dpHalLogInfo("[A2dpAudioHdi] OnStartRender");
    A2dpHalAddr activePeer = {};
    bool reportStartFailure = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (!hasActivePeer_) {
            A2dpHalLogError("[A2dpAudioHdi] OnStartRender no active peer");
            reportStartFailure = true;
        } else {
            lastStartRenderNs_ = GetMonotonicNowNs();
            activePeer = activePeer_;
        }
    }
    if (reportStartFailure) {
        ReportOperationResult(HDI::Bluetooth::A2dp::V2_0::START_RENDER, HDI::Bluetooth::A2dp::V2_0::FAILURE);
        return -1;
    }
    (void)EnsureSessionStartedLocked(true);
    {
        std::unique_lock<std::recursive_mutex> lock(mutex_);

        StartReadThreadLocked();
    }
    int ret = HalSetActivePeer(activePeer, false);
    ReportOperationResult(HDI::Bluetooth::A2dp::V2_0::START_RENDER,
                          (ret == 0) ? HDI::Bluetooth::A2dp::V2_0::SUCCESS : HDI::Bluetooth::A2dp::V2_0::FAILURE);
    return ret;
}

int32_t A2dpAudioHdiClient::OnSuspendRender()
{
    A2dpHalLogInfo("[A2dpAudioHdi] OnSuspendRender");
    streaming_ = false;
    {
        std::unique_lock<std::recursive_mutex> lock(mutex_);
        StopReadThreadLocked(lock);
        lastSuspendIssuedNs_ = GetMonotonicNowNs();
    }
    A2dpHalAddr emptyAddr = {};
    int ret = HalSetActivePeer(emptyAddr, true);
    ReportOperationResult(HDI::Bluetooth::A2dp::V2_0::SUSPEND_RENDER,
                          (ret == 0) ? HDI::Bluetooth::A2dp::V2_0::SUCCESS : HDI::Bluetooth::A2dp::V2_0::FAILURE);
    return ret;
}

int32_t A2dpAudioHdiClient::OnStopRender()
{
    A2dpHalLogInfo("[A2dpAudioHdi] OnStopRender");
    streaming_ = false;
    {
        std::unique_lock<std::recursive_mutex> lock(mutex_);
        StopReadThreadLocked(lock);
        lastSuspendIssuedNs_ = GetMonotonicNowNs();
    }
    A2dpHalAddr emptyAddr = {};
    int ret = HalSetActivePeer(emptyAddr, true);
    ReportOperationResult(HDI::Bluetooth::A2dp::V2_0::SUSPEND_RENDER,
                          (ret == 0) ? HDI::Bluetooth::A2dp::V2_0::SUCCESS : HDI::Bluetooth::A2dp::V2_0::FAILURE);
    return ret;
}

int32_t A2dpAudioHdiClient::OnChangeCodec(const HDI::Bluetooth::A2dp::V2_0::CodecParam &codecParam)
{
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    A2dpHalLogInfo("[A2dpAudioHdi] OnChangeCodec sampleRate(%{public}u) bits(%{public}u) "
        "channelMode(%{public}u)", codecParam.sampleRate, codecParam.bitsPerSample, codecParam.channelMode);

    bool geometryChanged = ApplyCodecSampleRateLocked(codecParam.sampleRate);
    if (ApplyCodecBitsPerSampleLocked(codecParam.bitsPerSample)) {
        geometryChanged = true;
    }
    if (ApplyCodecChannelModeLocked(codecParam.channelMode)) {
        geometryChanged = true;
    }
    if (geometryChanged && !aacMode_) {
        UpdateSbcGeometryFromPcmLocked();
    }
    if (geometryChanged && aacMode_) {
        ReinitAacForGeometryLocked();
    }
    UpdateSbcParamLocked();
    if (geometryChanged && sessionStarted_) {
        RestartSessionForGeometryLocked(lock);
    }
    return 0;
}

void A2dpAudioHdiClient::RestartSessionForGeometryLocked(std::unique_lock<std::recursive_mutex> &lock)
{
    A2dpHalLogInfo("[A2dpAudioHdi] codec geometry changed, reissue session params");
    const bool wasReading = reading_.load();
    const A2dpHalAddr restartPeer = activePeer_;
    const uint32_t restartGeneration = sessionGeneration_;
    StopReadThreadLocked(lock);
    lock.unlock();
    StopSessionLocked();
    int32_t startRet = StartSessionLocked();
    lock.lock();
    if (startRet != 0) {
        A2dpHalLogError("[A2dpAudioHdi] reissue session params failed, will retry on next render callback");
        return;
    }
    if (sessionGeneration_ != restartGeneration || !hasActivePeer_ ||
        memcmp(&activePeer_, &restartPeer, sizeof(A2dpHalAddr)) != 0) {
        A2dpHalLogWarn("[A2dpAudioHdi] peer/generation changed during session restart, keep session");
        return;
    }
    if (wasReading) {
        StartReadThreadLocked();
    }
}

bool A2dpAudioHdiClient::ApplyCodecSampleRateLocked(uint32_t sampleRate)
{
    if (sampleRate == 0 || sampleRate == pcmSampleRate_) {
        return false;
    }
    pcmSampleRate_ = sampleRate;
    return true;
}

bool A2dpAudioHdiClient::ApplyCodecBitsPerSampleLocked(uint32_t bitsPerSample)
{
    bool geometryChanged = false;
    if (bitsPerSample != 0 && bitsPerSample != pcmBitsPerSample_) {
        if (bitsPerSample == PCM_BITS_PER_SAMPLE_8 || bitsPerSample == PCM_BITS_PER_SAMPLE_16) {
            pcmBitsPerSample_ = bitsPerSample;
            geometryChanged = true;
        } else {
            A2dpHalLogWarn("[A2dpAudioHdi] OnChangeCodec: unsupported bitsPerSample(%{public}u), keep %{public}u",
                bitsPerSample, pcmBitsPerSample_);
        }
    }
    if (aacMode_ && pcmBitsPerSample_ == PCM_BITS_PER_SAMPLE_8) {
        A2dpHalLogWarn("[A2dpAudioHdi] OnChangeCodec: aac requires 16-bit pcm, force 16 instead of 8");
        pcmBitsPerSample_ = PCM_BITS_PER_SAMPLE_16;
        geometryChanged = true;
    }
    return geometryChanged;
}

bool A2dpAudioHdiClient::ApplyCodecChannelModeLocked(uint32_t channelMode)
{
    if (channelMode == 0 || channelMode == pcmChannelMode_) {
        return false;
    }
    pcmChannelMode_ = channelMode;
    return true;
}

void A2dpAudioHdiClient::UpdateSbcGeometryFromPcmLocked()
{
    if (pcmSampleRate_ == SAMPLE_RATE_48000) {
        sbcParam_.frequency = sbc::SBC_FREQ_48000;
    } else if (pcmSampleRate_ == SAMPLE_RATE_44100) {
        sbcParam_.frequency = sbc::SBC_FREQ_44100;
    } else {
        A2dpHalLogWarn("[A2dpAudioHdi] OnChangeCodec: unsupported sbc sampleRate(%{public}u), keep %{public}u",
            pcmSampleRate_, (sbcParam_.frequency == sbc::SBC_FREQ_48000) ? SAMPLE_RATE_48000 : SAMPLE_RATE_44100);
    }
    sbcParam_.channelMode = (pcmChannelMode_ == MONO_CHANNELS) ? sbc::SBC_CHANNEL_MODE_MONO :
        sbc::SBC_CHANNEL_MODE_JOINT_STEREO;
    A2dpHalLogInfo("[A2dpAudioHdi] OnChangeCodec: sbc geometry now rate(%{public}u) channels(%{public}u)",
        pcmSampleRate_, pcmChannelMode_);
}

void A2dpAudioHdiClient::ReinitAacForGeometryLocked()
{
    aacEncoder_.DeInit();
    aacPcmAccum_.clear();
    bool aacReady = aacEncoder_.Init(pcmSampleRate_, pcmChannelMode_, aacBitRate_);
    if (!aacReady) {
        aacReady = RetryAacInitWithFallbackBitratesLocked();
    }
    if (!aacReady) {
        aacEncoder_.DeInit();
        FallbackToSbcLocked("OnChangeCodec: aac reinit failed");
    }
    A2dpHalLogInfo("[A2dpAudioHdi] OnChangeCodec: aac geometry rate(%{public}u) channels(%{public}u) "
        "ready(%{public}d)", pcmSampleRate_, pcmChannelMode_, aacReady);
}

int32_t A2dpAudioHdiClient::OnGetRenderPosition(uint64_t &latencyNs, uint64_t &frames,
                                                HDI::Bluetooth::A2dp::V2_0::BluetoothTimeStamp &time)
{
    (void)EnsureSessionStartedLocked(false);

    uint32_t channels;
    uint32_t bitsPerSample;
    uint32_t sampleRate;
    uint64_t pendingPcmBytes = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (!sessionStarted_) {
            A2dpHalLogWarn("[A2dpAudioHdi] OnGetRenderPosition: session not started, unsupported");
            return -1;
        }
        channels = (pcmChannelMode_ == MONO_CHANNELS) ? MONO_CHANNELS : STEREO_CHANNELS;
        bitsPerSample = pcmBitsPerSample_;
        sampleRate = pcmSampleRate_;
        pendingPcmBytes = pcmAccum_.size() + aacPcmAccum_.size();
    }
    uint32_t bytesPerSample = (bitsPerSample >> BITS_TO_BYTES_SHIFT) * channels;
    if (bytesPerSample == 0) {
        A2dpHalLogWarn("[A2dpAudioHdi] OnGetRenderPosition: invalid sample geometry, "
            "bits(%{public}u) channels(%{public}u)", bitsPerSample, channels);
        return -1;
    }
    const uint64_t consumedBytes = consumedPcmBytes_.load();
    frames = consumedBytes / bytesPerSample;
    uint64_t bytesPerSecond = static_cast<uint64_t>(sampleRate) * bytesPerSample;
    latencyNs = (bytesPerSecond != 0) ? (pendingPcmBytes * NS_PER_SECOND) / bytesPerSecond : 0;

    auto now = std::chrono::system_clock::now().time_since_epoch();
    auto sec = std::chrono::duration_cast<std::chrono::seconds>(now);
    time.tvSec = sec.count();
    time.tvNSec = std::chrono::duration_cast<std::chrono::nanoseconds>(now - sec).count();
    return 0;
}

void A2dpAudioHdiClient::SessionDeathRecipient::OnRemoteDied(const OHOS::wptr<OHOS::IRemoteObject> &object)
{
    (void)object;
    if (client_ != nullptr) {
        client_->OnSessionServiceDied();
    }
}

void A2dpAudioHdiClient::OnSessionServiceDied()
{
    std::lock_guard<std::mutex> opLock(sessionOpMutex_);
    std::unique_lock<std::recursive_mutex> lock(mutex_);
    A2dpHalLogWarn("[A2dpAudioHdi] session service died, reset session state");
    sessionStarted_ = false;
    session_ = nullptr;
    sessionRemote_ = nullptr;
    mediaQueue_.reset();
    StopReadThreadLocked(lock);
}

int32_t A2dpAudioHdiClient::StartSessionLocked()
{
    std::lock_guard<std::mutex> opLock(sessionOpMutex_);
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (sessionStarted_) {
            return 0;
        }
        if (callback_ == nullptr) {
            A2dpHalLogWarn("[A2dpAudioHdi] StartSession skipped: callback not initialized");
            return -1;
        }
        if (!hasActivePeer_) {
            A2dpHalLogWarn("[A2dpAudioHdi] StartSession skipped: no active peer");
            return -1;
        }
    }
    auto devmgr = OHOS::HDI::DeviceManager::V1_0::IDeviceManager::Get();
    if (devmgr != nullptr) {
        devmgr->LoadDevice(BLUETOOTH_AUDIO_SESSION_SERVICE_NAME);
    }
    if (!WaitSessionProxyLocked()) {
        return -1;
    }
    HDI::Bluetooth::A2dp::V2_0::StartSessionParams params = {};
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        params.sessionType = HDI::Bluetooth::A2dp::V2_0::SOFTWARE_ENCODING;
        params.codecParam.sampleRate = pcmSampleRate_;
        params.codecParam.bitsPerSample = pcmBitsPerSample_;
        params.codecParam.channelMode = pcmChannelMode_;
    }
    if (!StartAudioSessionLocked(params)) {
        return -1;
    }
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sessionStarted_ = true;
    A2dpHalLogInfo("[A2dpAudioHdi] StartSession success, mediaQueue ready");
    return 0;
}

bool A2dpAudioHdiClient::EnsureSessionStartedLocked(bool blocking)
{
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (sessionStarted_) {
            return true;
        }
    }
    if (!blocking) {
        const int64_t nowNs = GetMonotonicNowNs();
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (lastSessionRetryNs_ != 0 && nowNs - lastSessionRetryNs_ < SESSION_RETRY_GUARD_NS) {
            return false;
        }
        lastSessionRetryNs_ = nowNs;
    }
    A2dpHalLogInfo("[A2dpAudioHdi] EnsureSessionStarted enter, blocking(%{public}d)", static_cast<int>(blocking));
    if (!blocking) {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (!HasSessionProxyLocked()) {
            A2dpHalLogWarn("[A2dpAudioHdi] EnsureSessionStarted: session proxy not ready, skip");
            return false;
        }
    }
    int32_t ret = StartSessionLocked();
    if (ret == 0) {
        return true;
    }
    A2dpHalLogError("[A2dpAudioHdi] EnsureSessionStarted failed ret(%{public}d), will retry on next callback", ret);
    return false;
}

bool A2dpAudioHdiClient::HasSessionProxyLocked()
{
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return session_ != nullptr;
}

bool A2dpAudioHdiClient::TryRefreshSessionProxy(int attempt)
{
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    session_ = HDI::Bluetooth::A2dp::V2_0::IBluetoothAudioSession::Get();
    if (session_ == nullptr) {
        return false;
    }
    if (attempt > 0) {
        A2dpHalLogInfo("[A2dpAudioHdi] session proxy ready after %{public}d ms",
            attempt * SESSION_PROXY_RETRY_MS);
    }
    return true;
}

bool A2dpAudioHdiClient::WaitSessionProxyLocked()
{
    if (HasSessionProxyLocked()) {
        return true;
    }
    for (int attempt = 0; attempt < SESSION_PROXY_RETRY_TIMES; attempt++) {
        if (TryRefreshSessionProxy(attempt)) {
            return true;
        }
        if (attempt + 1 < SESSION_PROXY_RETRY_TIMES) {
            usleep(SESSION_PROXY_RETRY_MS * MICROSECOND_PER_MILLISECOND);
        }
    }
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    A2dpHalLogError("[A2dpAudioHdi] StartSession get session proxy failed after %{public}d ms",
        SESSION_PROXY_RETRY_TIMES * SESSION_PROXY_RETRY_MS);
    return false;
}

bool A2dpAudioHdiClient::TryStartSessionOnce(
    const HDI::Bluetooth::A2dp::V2_0::StartSessionParams &params, int attempt, int32_t &ret, bool &aborted)
{
    aborted = false;
    sptr<HDI::Bluetooth::A2dp::V2_0::IBluetoothAudioSession> sessionLocal;
    sptr<A2dpAudioCallbackImpl> callbackLocal;
    std::shared_ptr<HDI::Base::SharedMemQueue<uint8_t>> queueLocal;
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (session_ == nullptr) {
            aborted = true;
            return false;
        }
        sessionLocal = session_;
        callbackLocal = callback_;
        queueLocal = mediaQueue_;
    }
    ret = sessionLocal->StartSessionWithParams(params, callbackLocal, queueLocal);
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    mediaQueue_ = queueLocal;
    if (ret == 0 && mediaQueue_ != nullptr) {
        return true;
    }
    A2dpHalLogWarn("[A2dpAudioHdi] StartSessionWithParams retry %{public}d ret(%{public}d) "
        "queue(%{public}d)", attempt + 1, ret, mediaQueue_ != nullptr);
    session_ = nullptr;
    mediaQueue_ = nullptr;
    return false;
}

void A2dpAudioHdiClient::RegisterSessionDeathRecipientLocked()
{
    if (deathRecipient_ == nullptr) {
        deathRecipient_ = new SessionDeathRecipient(this);
    }
    if (sessionRemote_ == nullptr) {
        auto servMgr = OHOS::HDI::ServiceManager::V1_0::IServiceManager::Get();
        if (servMgr != nullptr) {
            sessionRemote_ = servMgr->GetService(BLUETOOTH_AUDIO_SESSION_SERVICE_NAME);
        }
    }
    if (sessionRemote_ == nullptr) {
        A2dpHalLogWarn("[A2dpAudioHdi] get session remote object for death recipient failed");
    } else if (!sessionRemote_->AddDeathRecipient(deathRecipient_)) {
        A2dpHalLogWarn("[A2dpAudioHdi] AddDeathRecipient for session service failed");
    }
}

bool A2dpAudioHdiClient::StartAudioSessionLocked(
    const HDI::Bluetooth::A2dp::V2_0::StartSessionParams &params)
{
    int32_t ret = -1;
    bool sessionOk = false;
    for (int attempt = 0; attempt < START_SESSION_RETRY_TIMES; attempt++) {
        bool aborted = false;
        if (TryStartSessionOnce(params, attempt, ret, aborted)) {
            sessionOk = true;
            break;
        }
        if (aborted) {
            break;
        }
        if (attempt + 1 < START_SESSION_RETRY_TIMES) {
            usleep(SESSION_PROXY_RETRY_MS * MICROSECOND_PER_MILLISECOND);

            std::lock_guard<std::recursive_mutex> lock(mutex_);
            session_ = HDI::Bluetooth::A2dp::V2_0::IBluetoothAudioSession::Get();
        }
    }
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!sessionOk) {
        A2dpHalLogError("[A2dpAudioHdi] StartSessionWithParams failed ret(%{public}d) queue(%{public}d)", ret,
            mediaQueue_ != nullptr);
        session_ = nullptr;
        mediaQueue_ = nullptr;
        return false;
    }

    RegisterSessionDeathRecipientLocked();
    return true;
}

int32_t A2dpAudioHdiClient::StopSessionLocked()
{
    std::lock_guard<std::mutex> opLock(sessionOpMutex_);
    sptr<HDI::Bluetooth::A2dp::V2_0::IBluetoothAudioSession> sessionLocal;
    sptr<OHOS::IRemoteObject> remoteLocal;
    sptr<OHOS::IRemoteObject::DeathRecipient> recipientLocal;
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (!sessionStarted_) {
            return 0;
        }
        sessionLocal = session_;
        remoteLocal = sessionRemote_;
        recipientLocal = deathRecipient_;
        sessionStarted_ = false;
        streaming_ = false;
        session_ = nullptr;
        sessionRemote_ = nullptr;
        mediaQueue_ = nullptr;
    }
    if (sessionLocal != nullptr) {
        sessionLocal->StopSession(HDI::Bluetooth::A2dp::V2_0::SOFTWARE_ENCODING);
    }
    if (remoteLocal != nullptr && recipientLocal != nullptr) {
        remoteLocal->RemoveDeathRecipient(recipientLocal);
    }
    A2dpHalLogInfo("[A2dpAudioHdi] StopSession done");
    return 0;
}

void A2dpAudioHdiClient::StartReadThreadLocked()
{
    if (reading_) {
        return;
    }
    if (readThread_.joinable()) {
        readThread_.join();
    }
    ApplyPendingCodecLocked();
    if (mediaQueue_ == nullptr) {
        A2dpHalLogError("[A2dpAudioHdi] StartReadThread no media queue");
        return;
    }
    reading_ = true;
    sentBytes_ = 0;
    consumedPcmBytes_ = 0;
    encodeFrameCount_ = 0;
    readThread_ = std::thread([this]() { ReadLoop(); });
    A2dpHalLogInfo("[A2dpAudioHdi] read thread started");
}

void A2dpAudioHdiClient::StopReadThreadLocked(std::unique_lock<std::recursive_mutex> &lock)
{
    if (reading_ || readThread_.joinable()) {
        reading_ = false;
        if (readThread_.joinable()) {
            std::thread localThread = std::move(readThread_);
            lock.unlock();
            localThread.join();
            lock.lock();
        }
        A2dpHalLogInfo("[A2dpAudioHdi] read thread stopped");
    }
    FlushMediaQueueLocked();
    ApplyPendingCodecLocked();
}

void A2dpAudioHdiClient::FlushMediaQueueLocked()
{
    if (mediaQueue_ == nullptr) {
        return;
    }
    uint8_t buf[MEDIA_QUEUE_FLUSH_CHUNK_BYTES];
    size_t dropped = 0;
    int guard = MEDIA_QUEUE_FLUSH_MAX_CHUNKS;
    while (guard-- > 0) {
        size_t avail = mediaQueue_->GetAvalidReadSize();
        if (avail == 0) {
            break;
        }
        size_t chunk = (avail < sizeof(buf)) ? avail : sizeof(buf);
        if (mediaQueue_->ReadNonBlocking(buf, chunk) != 0) {
            break;
        }
        dropped += chunk;
    }
    if (dropped > 0) {
        A2dpHalLogInfo("[A2dpAudioHdi] flush media queue dropped(%{public}zu)", dropped);
    }
}

void A2dpAudioHdiClient::DrainMediaQueueWhileIdle(
    const std::shared_ptr<HDI::Base::SharedMemQueue<uint8_t>> &queue, int64_t &lastIdleLogNs, int64_t &nextSendNs)
{
    size_t avail = queue->GetAvalidReadSize();
    if (avail > 0) {
        size_t chunk = (avail < pcmBuffer_.size()) ? avail : pcmBuffer_.size();
        if (queue->ReadNonBlocking(pcmBuffer_.data(), chunk) == 0) {
            idleDroppedBytes_ += chunk;
        }
    }
    struct timespec idleNow;
    clock_gettime(CLOCK_MONOTONIC, &idleNow);
    int64_t idleNowNs = static_cast<int64_t>(idleNow.tv_sec) * NS_PER_SECOND + idleNow.tv_nsec;
    if ((idleNowNs - lastIdleLogNs) >= UNDERFLOW_LOG_INTERVAL_NS) {
        A2dpHalLogWarn("[A2dpRender] idle: A2DP not streaming(playing=%{public}d peer=%{public}d), "
            "dropped bytes(%{public}llu)",
            static_cast<int>(streaming_.load()), static_cast<int>(HalIsStreaming()),
            static_cast<unsigned long long>(idleDroppedBytes_.load()));
        lastIdleLogNs = idleNowNs;
    }
    nextSendNs = 0;
    usleep(IDLE_POLL_INTERVAL_US);
}

void A2dpAudioHdiClient::HandlePcmUnderflow(size_t packetBytes, int64_t &underflowPackets,
    int64_t &lastUnderflowLogNs, int64_t &nextSendNs)
{
    if (keepStreamOnPause_) {
        (void)memset_s(pcmBuffer_.data(), pcmBuffer_.size(), 0, packetBytes);
        EncodeAndSend(pcmBuffer_.data(), packetBytes);
    }
    underflowPackets++;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    int64_t nowNs = static_cast<int64_t>(now.tv_sec) * NS_PER_SECOND + now.tv_nsec;
    if ((nowNs - lastUnderflowLogNs) >= UNDERFLOW_LOG_INTERVAL_NS) {
        A2dpHalLogInfo("[A2dpAudioHdi] pcm underflow, %{public}lld packets since last report",
            static_cast<long long>(underflowPackets));
        underflowPackets = 0;
        lastUnderflowLogNs = nowNs;
    }
    nextSendNs = 0;
}

void A2dpAudioHdiClient::ReadLoop()
{
    struct sched_param rtParam = {.sched_priority = READ_THREAD_RT_PRIORITY};
    if (sched_setscheduler(0, SCHED_FIFO, &rtParam) != 0) {
        A2dpHalLogWarn("[A2dpAudioHdi] ReadLoop set fifo scheduling failed, errno(%{public}d)", errno);
    }
    int64_t nextSendNs = 0;
    int64_t underflowPackets = 0;
    int64_t lastUnderflowLogNs = 0;
    int64_t lastIdleLogNs = 0;
    while (reading_) {
        std::shared_ptr<HDI::Base::SharedMemQueue<uint8_t>> queue;
        size_t packetBytes = 0;
        int64_t packetDurationNs = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            queue = mediaQueue_;
            if (queue == nullptr) {
                break;
            }

            RefreshMediaGeometryLocked();
            packetBytes = pcmBytesPerPacket_;
            packetDurationNs = packetDurationNs_;
        }
        PaceNextFrame(nextSendNs, packetDurationNs);
        if (!reading_) {
            break;
        }

        if (!streaming_ || !HalIsStreaming()) {
            DrainMediaQueueWhileIdle(queue, lastIdleLogNs, nextSendNs);
            continue;
        }

        bool packetReady = (queue->GetAvalidReadSize() >= packetBytes);
        int ret = packetReady ?
            queue->Read(pcmBuffer_.data(), packetBytes, SMQ_READ_TIMEOUT_NS) : -1;
        if (ret != 0) {
            HandlePcmUnderflow(packetBytes, underflowPackets, lastUnderflowLogNs, nextSendNs);
            continue;
        }
        consumedPcmBytes_.fetch_add(packetBytes);
        EncodeAndSend(pcmBuffer_.data(), packetBytes);
    }
    reading_ = false;
    A2dpHalLogInfo("[A2dpAudioHdi] read loop exit");
}

void A2dpAudioHdiClient::PaceNextFrame(int64_t &nextSendNs, int64_t packetDurationNs) const
{
    if (packetDurationNs <= 0) {
        return;
    }
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    int64_t nowNs = static_cast<int64_t>(now.tv_sec) * NS_PER_SECOND + now.tv_nsec;
    if (nextSendNs == 0 || nowNs - nextSendNs > MAX_PACING_DEBT_NS) {
        nextSendNs = nowNs;
    }
    nextSendNs += packetDurationNs;
    int64_t sleepNs = nextSendNs - nowNs;
    if (sleepNs <= 0) {
        return;
    }
    struct timespec deadline;
    deadline.tv_sec = nextSendNs / NS_PER_SECOND;
    deadline.tv_nsec = nextSendNs % NS_PER_SECOND;
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, nullptr);
}

bool A2dpAudioHdiClient::EncodeAndSend(const uint8_t *pcm, size_t pcmLen)
{
    std::unique_lock<std::recursive_mutex> encodeLock(mutex_);
    if (aacMode_) {
        return EncodeAacAndSend(pcm, pcmLen);
    }
    if (pcmBytesPerFrame_ == 0) {
        return false;
    }

    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);

        const size_t maxAccumBytes = pcmBytesPerFrame_ * PCM_ACCUM_MAX_FRAMES;
        if (pcmAccum_.size() + pcmLen > maxAccumBytes) {
            const size_t keepBytes = pcmBytesPerFrame_ * PCM_ACCUM_KEEP_FRAMES;
            if (pcmAccum_.size() > keepBytes) {
                pcmAccum_.erase(pcmAccum_.begin(), pcmAccum_.end() - keepBytes);
            }
        }
        pcmAccum_.insert(pcmAccum_.end(), pcm, pcm + pcmLen);
    }
    const uint32_t packetFrames = ComputePacketFramesLocked();
    if (packetFrames == 0) {
        return true;
    }

    int32_t lastRet = 0;
    const uint32_t maxPacketsPerCall = ComputeMaxPacketsPerCall(packetFrames);
    for (uint32_t pkt = 0; pkt < maxPacketsPerCall; pkt++) {
        if (pkt > 0 && (pcmAccum_.size() / pcmBytesPerFrame_) >= packetFrames) {
            encodeLock.unlock();
            std::this_thread::sleep_for(std::chrono::milliseconds(PACKET_SEND_SLEEP_MS));
            encodeLock.lock();
        }
        bool encodeOk = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            if ((pcmAccum_.size() / pcmBytesPerFrame_) < packetFrames) {
                break;
            }
        }
        lastRet = SendOneSbcPacketLocked(packetFrames, encodeOk);
        if (!encodeOk) {
            return false;
        }
        if (lastRet != 0) {
            A2dpHalLogError("[A2dpAudioHdi] A2dpStackSrcWriteFrame failed ret(%{public}d)", lastRet);
            break;
        }
    }
    return lastRet == 0;
}

uint32_t A2dpAudioHdiClient::ComputePacketFramesLocked()
{
    uint32_t packetFrames = static_cast<uint32_t>(pcmAccum_.size() / pcmBytesPerFrame_);
    const uint32_t framesLimit = SBC_MAX_FRAMES_PER_PACKET;
    if (packetFrames > framesLimit) {
        packetFrames = framesLimit;
    }

    if (framesCap_ != 0 && packetFrames > framesCap_) {
        packetFrames = framesCap_;
    }
    if (packetFrames == 0) {
        return 0;
    }

    const size_t measuredFrameLen = measuredSbcFrameLen_.load();
    const size_t frameLenEstimate = (measuredFrameLen != 0) ? measuredFrameLen :
        (SBC_MAX_FRAME_LEN / SBC_FRAME_LEN_ESTIMATE_DIVISOR);
    constexpr size_t avdtMediaHeaderLen = AVDTP_RTP_HEADER_LEN;
    if (peerMediaMtu_ > static_cast<int32_t>(SBC_PAYLOAD_HEADER_LEN + avdtMediaHeaderLen) &&
        frameLenEstimate != 0) {
        const uint32_t maxFramesByMtu = static_cast<uint32_t>(
            (static_cast<size_t>(peerMediaMtu_) - SBC_PAYLOAD_HEADER_LEN - avdtMediaHeaderLen) /
            frameLenEstimate);
        if (maxFramesByMtu != 0 && packetFrames > maxFramesByMtu) {
            packetFrames = maxFramesByMtu;
        }
    }
    return packetFrames;
}

uint32_t A2dpAudioHdiClient::ComputeMaxPacketsPerCall(uint32_t framesPerPacket) const
{
    const uint32_t framesPerPacketEff = (framesPerPacket != 0) ? framesPerPacket : SBC_MAX_FRAMES_PER_PACKET;
    const uint32_t samplesPerCall = (pcmSampleRate_ != 0) ?
        (pcmSampleRate_ / PCM_CALLBACKS_PER_SECOND) : SBC_SAMPLES_PER_CALL_44100;
    const uint32_t framesNeededPerCall = (samplesPerCall / SBC_SAMPLES_PER_FRAME) + 1;
    uint32_t maxPacketsPerCall = (framesPerPacketEff != 0) ?
        ((framesNeededPerCall + framesPerPacketEff - 1) / framesPerPacketEff) : 1U;
    if (maxPacketsPerCall > MAX_PACKETS_PER_CALL) {
        maxPacketsPerCall = MAX_PACKETS_PER_CALL;
    }
    if (maxPacketsPerCall == 0) {
        maxPacketsPerCall = 1;
    }
    return maxPacketsPerCall;
}

int32_t A2dpAudioHdiClient::SendOneSbcPacketLocked(uint32_t packetFrames, bool &encodeOk)
{
    encodeOk = false;
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const uint8_t *pcmBase = pcmAccum_.data();
    const uint32_t channels = (pcmChannelMode_ == MONO_CHANNELS) ? MONO_CHANNELS : STEREO_CHANNELS;
    const uint32_t bytesPerSampleFrame = (pcmBitsPerSample_ >> BITS_TO_BYTES_SHIFT) * channels;
    if (bytesPerSampleFrame == 0) {
        A2dpHalLogError("[A2dpAudioHdi] SendOneSbcPacketLocked invalid bytesPerSampleFrame, "
            "bits(%{public}u) channels(%{public}u)", pcmBitsPerSample_, channels);
        return -1;
    }
    uint32_t timeStamp = static_cast<uint32_t>(sentBytes_.load() / bytesPerSampleFrame);
    size_t sbcUsed = 0;
    const size_t hdrLen = SBC_PAYLOAD_HEADER_LEN;
    uint32_t encodedFrames = 0;
    for (uint32_t i = 0; i < packetFrames; i++) {
        size_t written = 0;
        const size_t remain = sbcBuffer_.size() - hdrLen - sbcUsed;
        ssize_t consumed =
            sbcEncoder_.SBCEncode(sbcParam_, pcmBase + i * pcmBytesPerFrame_, pcmBytesPerFrame_,
                                  sbcBuffer_.data() + hdrLen + sbcUsed, remain, &written);
        if (consumed <= 0 || written == 0 || written > remain) {
            A2dpHalLogWarn("[A2dpAudioHdi] SBCEncode failed frame(%{public}u) consumed(%{public}zd) "
                "written(%{public}zu) remain(%{public}zu)", i, consumed, written, remain);
            return -1;
        }
        sbcUsed += written;
        encodedFrames++;
        sentBytes_ += static_cast<uint64_t>(consumed);
    }
    encodeOk = true;
    if (encodedFrames != 0) {
        measuredSbcFrameLen_.store(sbcUsed / encodedFrames);
        LogEncodedSbcHeaderOnceLocked(hdrLen, sbcUsed / encodedFrames);
    }

    sbcBuffer_[hdrLen - 1] = 0x00;
    int32_t lastRet = HalWriteFrame(sbcBuffer_.data(), sbcUsed + hdrLen, timeStamp);
    UpdateSendStatsLocked(lastRet, packetFrames);
    const size_t consumedBytes = static_cast<size_t>(packetFrames) * pcmBytesPerFrame_;
    if (consumedBytes <= pcmAccum_.size()) {
        pcmAccum_.erase(pcmAccum_.begin(), pcmAccum_.begin() + consumedBytes);
    }
    encodeFrameCount_++;
    if (encodeFrameCount_ % FRAME_LOG_INTERVAL == 1) {
        A2dpHalLogInfo("[A2dpAudioHdi] encoded frames(%{public}llu) codec(%{public}s) framesPerPacket(%{public}u) "
            "packetBytes(%{public}zu) peerMtu(%{public}d)", static_cast<unsigned long long>(encodeFrameCount_),
            aacMode_ ? "aac" : "sbc", encodedFrames, sbcUsed + SBC_PAYLOAD_HEADER_LEN, peerMediaMtu_);
    }
    return lastRet;
}

void A2dpAudioHdiClient::LogEncodedSbcHeaderOnceLocked(size_t hdrLen, size_t frameLen)
{
    if (sbcHdrLogged_) {
        return;
    }
    sbcHdrLogged_ = true;
    const uint8_t *f = sbcBuffer_.data() + hdrLen;
    A2dpHalLogInfo("[A2dpAudioHdi] sbc param: freq(%{public}u) blocks(%{public}u) subbands(%{public}u) "
        "channelMode(%{public}u) alloc(%{public}u) bitpool(%{public}u) frameLen(%{public}u) "
        "hdr(%{public}u %{public}u %{public}u %{public}u)",
        static_cast<uint32_t>(sbcParam_.frequency), static_cast<uint32_t>(sbcParam_.blocks),
        static_cast<uint32_t>(sbcParam_.subbands), static_cast<uint32_t>(sbcParam_.channelMode),
        static_cast<uint32_t>(sbcParam_.allocation), static_cast<uint32_t>(sbcParam_.bitpool),
        static_cast<uint32_t>(frameLen),
        static_cast<uint32_t>(f[SBC_HEADER_BYTE_0]), static_cast<uint32_t>(f[SBC_HEADER_BYTE_1]),
        static_cast<uint32_t>(f[SBC_HEADER_BYTE_2]), static_cast<uint32_t>(f[SBC_HEADER_BYTE_3]));
}

void A2dpAudioHdiClient::UpdateSendStatsLocked(int32_t sendResult, uint32_t packetFrames)
{
    if (sendResult < 0) {
        badParamStreak_++;
        goodSendStreak_ = 0;
        if (badParamStreak_ >= K_BAD_PARAM_STREAK_LIMIT) {
            badParamStreak_ = 0;
            const uint32_t floorFrames = K_MIN_FRAMES_PER_PACKET;
            uint32_t currentCap = (framesCap_ == 0) ? packetFrames : framesCap_;
            if (currentCap > floorFrames) {
                framesCap_ = currentCap - 1;
                A2dpHalLogWarn("[A2dpAudioHdi] send failed repeatedly, downgrade frames per packet to %{public}u",
                    framesCap_);
            } else {
                A2dpHalLogError("[A2dpAudioHdi] send keeps failing at minimum frames(%{public}u), check link/mtu",
                    currentCap);
            }
        }
    } else {
        goodSendStreak_++;
        badParamStreak_ = 0;
        if (goodSendStreak_ >= K_GOOD_SEND_STREAK_RESET && framesCap_ != 0) {
            goodSendStreak_ = 0;
            framesCap_ = 0;
            A2dpHalLogInfo("[A2dpAudioHdi] send stable again, clear frames-per-packet cap");
        }
    }
}

bool A2dpAudioHdiClient::EncodeAacAndSend(const uint8_t *pcm, size_t pcmLen)
{
    encodeFrameCount_++;
    if (pcm == nullptr || pcmLen == 0) {
        return false;
    }

    const uint32_t channels = (pcmChannelMode_ == MONO_CHANNELS) ? MONO_CHANNELS : STEREO_CHANNELS;
    const uint32_t bytesPerSampleFrame = (pcmBitsPerSample_ >> BITS_TO_BYTES_SHIFT) * channels;
    if (bytesPerSampleFrame == 0) {
        A2dpHalLogError("[A2dpAudioHdi] EncodeAacAndSend invalid bytesPerSampleFrame, "
            "bits(%{public}u) channels(%{public}u)", pcmBitsPerSample_, channels);
        return false;
    }
    const size_t aacFrameBytes = static_cast<size_t>(A2dpAacEncoder::aacFrameSamples) * bytesPerSampleFrame;

    const size_t maxAccumBytes = aacFrameBytes * AAC_ACCUM_MAX_FRAMES;
    if (aacPcmAccum_.size() + pcmLen > maxAccumBytes) {
        const size_t excessBytes = aacPcmAccum_.size() + pcmLen - maxAccumBytes;
        size_t dropBytes = ((excessBytes + aacFrameBytes - 1) / aacFrameBytes) * aacFrameBytes;
        const size_t maxDropBytes = (aacPcmAccum_.size() / aacFrameBytes) * aacFrameBytes;
        if (dropBytes > maxDropBytes) {
            dropBytes = maxDropBytes;
        }
        if (dropBytes > 0) {
            aacPcmAccum_.erase(aacPcmAccum_.begin(), aacPcmAccum_.begin() + dropBytes);
        }
    }

    aacPcmAccum_.insert(aacPcmAccum_.end(), pcm, pcm + pcmLen);

    bool allSent = true;
    while (aacPcmAccum_.size() >= aacFrameBytes) {
        bool encodeFailed = false;
        if (!SendOneAacFrameLocked(aacFrameBytes, encodeFailed)) {
            allSent = false;
            if (encodeFailed) {
                break;
            }
        }
    }
    return allSent;
}

bool A2dpAudioHdiClient::SendOneAacFrameLocked(size_t aacFrameBytes, bool &encodeFailed)
{
    encodeFailed = false;
    const uint32_t channels = (pcmChannelMode_ == MONO_CHANNELS) ? MONO_CHANNELS : STEREO_CHANNELS;
    const uint32_t bytesPerSampleFrame = (pcmBitsPerSample_ >> BITS_TO_BYTES_SHIFT) * channels;
    if (bytesPerSampleFrame == 0) {
        A2dpHalLogError("[A2dpAudioHdi] SendOneAacFrameLocked invalid bytesPerSampleFrame, "
            "bits(%{public}u) channels(%{public}u)", pcmBitsPerSample_, channels);
        encodeFailed = true;
        return false;
    }
    ssize_t aacLen = aacEncoder_.EncodeFrame(aacPcmAccum_.data(), aacFrameBytes,
        aacBuffer_.data(), aacBuffer_.size());
    if (aacLen < 0) {
        encodeFailed = true;
        if (encodeFrameCount_ % FRAME_LOG_INTERVAL == 1) {
            A2dpHalLogWarn("[A2dpAudioHdi] EncodeAacAndSend: encode failed, frame(%{public}" PRIu64 ")",
                encodeFrameCount_);
        }
        return false;
    }

    uint32_t timeStamp = static_cast<uint32_t>(sentBytes_.load() / bytesPerSampleFrame);
    sentBytes_ += static_cast<uint64_t>(aacFrameBytes);
    if (aacLen > 0) {
        int ret = HalWriteFrame(aacBuffer_.data(), static_cast<uint32_t>(aacLen), timeStamp);
        if (ret != 0) {
            if (encodeFrameCount_ % FRAME_LOG_INTERVAL == 1) {
                A2dpHalLogWarn("[A2dpAudioHdi] EncodeAacAndSend: A2dpStackSrcWriteFrame failed "
                    "ret(%{public}d) frame(%{public}" PRIu64 ")", ret, encodeFrameCount_);
            }
            aacPcmAccum_.erase(aacPcmAccum_.begin(), aacPcmAccum_.begin() + aacFrameBytes);
            return false;
        }
    }
    aacPcmAccum_.erase(aacPcmAccum_.begin(), aacPcmAccum_.begin() + aacFrameBytes);
    return true;
}

void A2dpAudioHdiClient::ReportOperationResult(HDI::Bluetooth::A2dp::V2_0::Operation operation,
                                               HDI::Bluetooth::A2dp::V2_0::Status status)
{
    sptr<HDI::Bluetooth::A2dp::V2_0::IBluetoothAudioSession> sessionLocal;
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        sessionLocal = session_;
    }
    if (sessionLocal == nullptr) {
        A2dpHalLogWarn("[A2dpAudioHdi] ReportOperationResult no session");
        return;
    }
    int32_t ret = sessionLocal->RenderOperationResult(operation, status);
    A2dpHalLogInfo("[A2dpAudioHdi] ReportOperationResult operation(%{public}d) status(%{public}d) "
        "ret(%{public}d)", operation, status, ret);
}

void A2dpAudioHdiClient::RefreshMediaGeometryLocked()
{
    int mtu = HalGetMediaMtu(activePeer_);
    if (mtu <= 0) {
        mtu = AVDT_DEFAULT_MEDIA_MTU;
        if (mtu != peerMediaMtu_) {
            A2dpHalLogInfo("[A2dpAudioHdi] peer media mtu unknown, fallback to %{public}d", mtu);
        }
    }
    if (mtu > 0 && mtu != peerMediaMtu_) {
        peerMediaMtu_ = mtu;
    }
    size_t measuredFrameLen = measuredSbcFrameLen_.load();
    if (measuredFrameLen != 0 && measuredFrameLen != sbcFrameLen_) {
        sbcFrameLen_ = measuredFrameLen;
    }
    if (aacMode_) {
        return;
    }
    RecomputePacketGeometryLocked();
}

void A2dpAudioHdiClient::RecomputePacketGeometryLocked()
{
    const size_t overhead = AVDTP_RTP_HEADER_LEN + SBC_PAYLOAD_HEADER_LEN;
    uint32_t framesPerPacket = 1;
    if (sbcFrameLen_ > 0 && peerMediaMtu_ > 0) {
        size_t budget = (static_cast<size_t>(peerMediaMtu_) > overhead)
            ? (static_cast<size_t>(peerMediaMtu_) - overhead) : 0;
        size_t fits = budget / sbcFrameLen_;
        if (fits == 0) {
            framesPerPacket = 1;
        } else if (fits > SBC_MAX_FRAMES_PER_PACKET) {
            framesPerPacket = SBC_MAX_FRAMES_PER_PACKET;
        } else {
            framesPerPacket = static_cast<uint32_t>(fits);
        }
    }
    bool changed = (framesPerPacket != sbcFramesPerPacket_) ||
        (pcmBytesPerFrame_ * framesPerPacket != pcmBytesPerPacket_);
    sbcFramesPerPacket_ = framesPerPacket;
    pcmBytesPerPacket_ = pcmBytesPerFrame_ * framesPerPacket;
    pcmBytesPerPacket_ = std::min(pcmBytesPerPacket_, PCM_PACKET_BUFFER_MAX);
    packetDurationNs_ = frameDurationNs_ * framesPerPacket;
    if (changed) {
        A2dpHalLogInfo("[A2dpAudioHdi] media packet geometry: peerMtu(%{public}d) sbcFrameLen(%{public}zu) "
            "framesPerPacket(%{public}u) packetBytes(%{public}zu) pcmBytesPerPacket(%{public}zu)",
            peerMediaMtu_, sbcFrameLen_, sbcFramesPerPacket_,
            sbcFrameLen_ * framesPerPacket + overhead, pcmBytesPerPacket_);
    }
}

void A2dpAudioHdiClient::UpdateSbcParamLocked()
{
    if (aacMode_) {
        uint32_t channels = (pcmChannelMode_ == MONO_CHANNELS) ? MONO_CHANNELS : STEREO_CHANNELS;
        pcmBytesPerFrame_ =
            A2dpAacEncoder::aacFrameSamples * channels * (pcmBitsPerSample_ >> BITS_TO_BYTES_SHIFT);

        pcmBytesPerPacket_ = pcmBytesPerFrame_;
        pcmBytesPerPacket_ = std::min(pcmBytesPerPacket_, PCM_PACKET_BUFFER_MAX);
        uint32_t bytesPerSecond = pcmSampleRate_ * channels * (pcmBitsPerSample_ >> BITS_TO_BYTES_SHIFT);
        frameDurationNs_ = (bytesPerSecond != 0)
            ? static_cast<int64_t>(pcmBytesPerFrame_) * NS_PER_SECOND / bytesPerSecond : 0;
        packetDurationNs_ = frameDurationNs_;
        aacBuffer_.resize(AAC_MAX_PACKET_LEN);
        return;
    }
    if (!sbcParamNegotiated_) {
        sbcParam_.blocks = sbc::SBC_BLOCK16;
        sbcParam_.subbands = sbc::SBC_SUBBAND8;
        sbcParam_.allocation = sbc::SBC_ALLOCATION_LOUDNESS;
        sbcParam_.bitpool = SBC_ENCODE_BITPOOL;
        sbcParam_.endian = sbc::SBC_ENDIANESS_LE;
    }
    if (sbcParam_.frequency == 0) {
        sbcParam_.frequency = sbc::SBC_FREQ_44100;
        sbcParam_.channelMode = sbc::SBC_CHANNEL_MODE_JOINT_STEREO;
    }

    uint32_t channels = (sbcParam_.channelMode == sbc::SBC_CHANNEL_MODE_MONO) ? MONO_CHANNELS : STEREO_CHANNELS;
    uint32_t blocks;
    switch (sbcParam_.blocks) {
        case sbc::SBC_BLOCK4:
            blocks = SBC_BLOCK_COUNT_4;
            break;
        case sbc::SBC_BLOCK8:
            blocks = SBC_BLOCK_COUNT_8;
            break;
        case sbc::SBC_BLOCK12:
            blocks = SBC_BLOCK_COUNT_12;
            break;
        case sbc::SBC_BLOCK16:
        default:
            blocks = SBC_BLOCK_COUNT_16;
            break;
    }
    uint32_t subbands = (sbcParam_.subbands == sbc::SBC_SUBBAND4) ? SBC_SUBBAND_COUNT_4 : SBC_SUBBAND_COUNT_8;
    pcmBytesPerFrame_ = subbands * blocks * channels * (pcmBitsPerSample_ >> BITS_TO_BYTES_SHIFT);

    uint32_t bytesPerSecond = pcmSampleRate_ * channels * (pcmBitsPerSample_ >> BITS_TO_BYTES_SHIFT);
    frameDurationNs_ =
        (bytesPerSecond != 0) ? static_cast<int64_t>(pcmBytesPerFrame_) * NS_PER_SECOND / bytesPerSecond : 0;
    RefreshMediaGeometryLocked();
}
} // namespace bluetooth
} // namespace OHOS
