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

#ifndef LOG_TAG
#define LOG_TAG "av_sink"
#endif

#include "btif/profiles/a2dp/av.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <vector>

#include "log.h"
#include "securec.h"
#include "audio_hal_interface/a2dp_audio_hdi_client.h"

#include "a2dp_codec_status.h"
#include "a2dp_def.h"
#include "a2dp_profile.h"
#include "a2dp_stack_env.h"
#include "a2dp_stack_interface.h"
#include "bt_def.h"
#include "log_util.h"

#include "a2dp_audio_render_interface.h"
#include "sbc_decoder.h"
#include "ffmpeg_aac_decoder.h"
#include "audio_hal_interface/a2dp_aac_encoder.h"
#include "btif/profiles/a2dp/a2dp_audio_hal_port_impl.h"
#include "btif/profiles/a2dp/av_common.h"
#include "profile/avrcp/avrcp_tg_service.h"

namespace {
using OHOS::bluetooth::A2dpProfileObserver;
using OHOS::bluetooth::A2dpSrcCodecInfo;
using OHOS::bluetooth::A2dpSrcCodecStatus;
using OHOS::bluetooth::GetEncryptAddr;
using OHOS::bluetooth::IA2dpAudioRender;

using bluetooth::btif_av::ApplySinkCodecPriorities;
using bluetooth::btif_av::BtAddrToRaw;
using bluetooth::btif_av::g_lock;
using bluetooth::btif_av::RawToBtAddr;
using bluetooth::btif_av::ToBtavAudioState;
using bluetooth::btif_av::ToBtavConnState;

constexpr uint32_t SAMPLE_RATE_44100 = 44100;
constexpr uint32_t SNK_WRITE_FAIL_LOG_INTERVAL = 100;
constexpr uint32_t SAMPLE_RATE_8000 = 8000;
constexpr uint32_t SAMPLE_RATE_11025 = 11025;
constexpr uint32_t SAMPLE_RATE_12000 = 12000;
constexpr uint32_t SAMPLE_RATE_16000 = 16000;
constexpr uint32_t SAMPLE_RATE_22050 = 22050;
constexpr uint32_t SAMPLE_RATE_24000 = 24000;
constexpr uint32_t SAMPLE_RATE_32000 = 32000;
constexpr uint32_t SAMPLE_RATE_48000 = 48000;
constexpr uint32_t SAMPLE_RATE_64000 = 64000;
constexpr uint32_t SAMPLE_RATE_88200 = 88200;
constexpr uint32_t SAMPLE_RATE_96000 = 96000;
constexpr uint32_t PCM_BITS_16 = 16;
constexpr uint32_t CHANNELS_MONO = 1;
constexpr uint32_t CHANNELS_STEREO = 2;
constexpr uint32_t HIGH_NIBBLE_SHIFT = 4;
constexpr size_t SNK_AAC_PCM_BUFFER_SIZE = 8192;
constexpr size_t SNK_SBC_PCM_BUFFER_SIZE = 1024;
constexpr uint32_t AAC_FAIL_LOG_INTERVAL_MASK = 0x3FF;
constexpr uint32_t SBC_TRUNC_LOG_INTERVAL_MASK = 0x3FF;

btav_sink_callbacks_t g_snkCbs = {};
bool g_snkInited = false;
BtAddr g_snkActiveAddr = {};
bool g_snkHasActive = false;

std::atomic<bool> g_snkCleaning {false};

std::mutex g_snkLock;
std::shared_mutex g_snkPipeLock;
std::mutex g_snkDecodeLock;
sbc::Decoder g_snkDecoder;
sbc::CodecParam g_snkCodecParam = {};
uint32_t g_snkPcmRate = SAMPLE_RATE_44100;
uint8_t g_snkPcmChannels = CHANNELS_STEREO;
bool g_snkRenderCreated = false;
bool g_snkStreaming = false;
uint8_t g_snkCodecType = A2DP_CODEC_TYPE_SBC;
std::shared_ptr<OHOS::bluetooth::FfmpegAacDecoder> g_snkAacDecoder = nullptr;

constexpr int32_t SINK_GAIN_Q15_SHIFT = 15;
constexpr int32_t SINK_GAIN_UNITY_Q15 = 1 << SINK_GAIN_Q15_SHIFT;
constexpr uint8_t A2DP_ABSOLUTE_VOLUME_MAX = 0x7F;
constexpr uint8_t PCM_LOW_BYTE_MASK = 0xFF;
std::atomic<int32_t> g_snkGainQ15 {SINK_GAIN_UNITY_Q15};
constexpr uint32_t SNK_RENDER_RETRY_BASE_MS = 100;
constexpr uint32_t SNK_RENDER_RETRY_MAX_SHIFT = 5;
constexpr uint32_t SNK_RENDER_RETRY_MAX_MS = 2000;
std::atomic<uint32_t> g_snkRenderFailCount {0};
std::atomic<int64_t> g_snkRenderNextRetryMs {0};

void SnkResetRenderBackoff()
{
    g_snkRenderFailCount.store(0, std::memory_order_relaxed);
    g_snkRenderNextRetryMs.store(0, std::memory_order_relaxed);
}

void SnkNotifyConnState(const RawAddress &bdAddr, btav_connection_state_t state)
{
    btav_connection_state_callback cb = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        cb = g_snkCbs.connection_state_cb;
    }
    if (cb != nullptr) {
        cb(bdAddr, state);
    }
}

void SnkNotifyAudioState(const RawAddress &bdAddr, btav_audio_state_t state)
{
    btav_audio_state_callback cb = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        cb = g_snkCbs.audio_state_cb;
    }
    if (cb != nullptr) {
        cb(bdAddr, state);
    }
}

void SnkEnsureRender(const std::shared_ptr<IA2dpAudioRender> &renderer)
{
    if (renderer == nullptr) {
        return;
    }
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    if (g_snkRenderFailCount.load(std::memory_order_relaxed) > 0 &&
        nowMs < g_snkRenderNextRetryMs.load(std::memory_order_relaxed)) {
        return;
    }
    uint32_t rate = SAMPLE_RATE_44100;
    uint8_t channels = CHANNELS_STEREO;
    {
        std::unique_lock<std::shared_mutex> pipeLock(g_snkPipeLock);
        if (g_snkCleaning.load(std::memory_order_acquire) || g_snkRenderCreated) {
            return;
        }
        rate = g_snkPcmRate;
        channels = g_snkPcmChannels;
        g_snkRenderCreated = true;
    }
    if (renderer->CreateRender(static_cast<int>(rate), PCM_BITS_16, channels)) {
        SnkResetRenderBackoff();
        return;
    }
    {
        std::unique_lock<std::shared_mutex> pipeLock(g_snkPipeLock);
        g_snkRenderCreated = false;
    }
    const uint32_t fails = g_snkRenderFailCount.fetch_add(1, std::memory_order_relaxed) + 1;
    const uint32_t shift = std::min<uint32_t>(fails - 1, SNK_RENDER_RETRY_MAX_SHIFT);
    const uint32_t delayMs = std::min<uint32_t>(SNK_RENDER_RETRY_BASE_MS << shift, SNK_RENDER_RETRY_MAX_MS);
    g_snkRenderNextRetryMs.store(nowMs + delayMs, std::memory_order_relaxed);
}

static uint32_t SnkRateFromSbcMask(uint32_t mask)
{
    static const struct {
        uint32_t bit;
        uint32_t rate;
    } kSbcRates[] = {
        { A2DP_SBC_SAMPLE_RATE_48000, SAMPLE_RATE_48000 },
        { A2DP_SBC_SAMPLE_RATE_44100, SAMPLE_RATE_44100 },
        { A2DP_SBC_SAMPLE_RATE_32000, SAMPLE_RATE_32000 },
        { A2DP_SBC_SAMPLE_RATE_16000, SAMPLE_RATE_16000 },
    };
    for (const auto &entry : kSbcRates) {
        if ((mask & entry.bit) != 0) {
            return entry.rate;
        }
    }
    LOG_WARN("[btif_av] sink: unknown SBC sampleRate mask 0x%{public}x, keep 44100", mask);
    return SAMPLE_RATE_44100;
}

static uint32_t SnkRateFromAacMask(uint32_t mask)
{
    static const struct {
        uint32_t bit;
        uint32_t rate;
    } kAacRates[] = {
        { A2DP_AAC_SAMPLE_RATE_OCTET2_96000, SAMPLE_RATE_96000 },
        { A2DP_AAC_SAMPLE_RATE_OCTET2_88200, SAMPLE_RATE_88200 },
        { A2DP_AAC_SAMPLE_RATE_OCTET2_64000, SAMPLE_RATE_64000 },
        { A2DP_AAC_SAMPLE_RATE_OCTET2_48000, SAMPLE_RATE_48000 },
        { A2DP_AAC_SAMPLE_RATE_OCTET1_44100, SAMPLE_RATE_44100 },
        { A2DP_AAC_SAMPLE_RATE_OCTET1_32000, SAMPLE_RATE_32000 },
        { A2DP_AAC_SAMPLE_RATE_OCTET1_24000, SAMPLE_RATE_24000 },
        { A2DP_AAC_SAMPLE_RATE_OCTET1_22050, SAMPLE_RATE_22050 },
        { A2DP_AAC_SAMPLE_RATE_OCTET1_16000, SAMPLE_RATE_16000 },
        { A2DP_AAC_SAMPLE_RATE_OCTET1_12000, SAMPLE_RATE_12000 },
        { A2DP_AAC_SAMPLE_RATE_OCTET1_11025, SAMPLE_RATE_11025 },
        { A2DP_AAC_SAMPLE_RATE_OCTET1_8000, SAMPLE_RATE_8000 },
    };
    for (const auto &entry : kAacRates) {
        if ((mask & entry.bit) != 0) {
            return entry.rate;
        }
    }
    LOG_WARN("[btif_av] sink: unknown AAC sampleRate mask 0x%{public}x, keep 44100", mask);
    return SAMPLE_RATE_44100;
}

void ResolveSnkCodecParams(const A2dpSrcCodecInfo &info, uint8_t &codecType, uint32_t &rate, uint8_t &channels)
{
    if (info.codecType == A2DP_CODEC_TYPE_SBC) {
        codecType = A2DP_CODEC_TYPE_SBC;
        rate = SnkRateFromSbcMask(info.sampleRate);
        channels = (info.channelMode == A2DP_CHANNEL_MODE_USER_MONO) ? CHANNELS_MONO : CHANNELS_STEREO;
    } else if (info.codecType == A2DP_CODEC_TYPE_AAC) {
        codecType = A2DP_CODEC_TYPE_AAC;
        rate = SnkRateFromAacMask(info.sampleRate);

        channels = (info.channelMode == A2DP_CHANNEL_MODE_USER_MONO) ? CHANNELS_MONO : CHANNELS_STEREO;
    }
}

void UpdateSnkAacDecoderLocked(uint8_t codecType, uint32_t rate, uint8_t channels)
{
    std::lock_guard<std::mutex> decodeLock(g_snkDecodeLock);
    if (codecType == A2DP_CODEC_TYPE_AAC) {
        if (g_snkAacDecoder == nullptr) {
            g_snkAacDecoder = std::make_shared<OHOS::bluetooth::FfmpegAacDecoder>();
        }
        if (!g_snkAacDecoder->Configure(rate, channels)) {
            LOG_WARN("[btif_av] AAC decoder configure failed rate(%{public}u) ch(%{public}u)", rate, channels);
        } else {
            LOG_INFO("[btif_av] AAC decoder configured rate(%{public}u) ch(%{public}u)",
                rate, static_cast<unsigned>(channels));
        }
    } else if (g_snkAacDecoder != nullptr) {
        g_snkAacDecoder.reset();
    }
}

static void SnkSyncHdiPeerState(const BtAddr &addr, int state)
{
    if (state == OHOS::bluetooth::STREAM_CONNECT) {
        OHOS::bluetooth::A2dpAudioHdiClient::GetInstance().OnPeerConnected(OHOS::bluetooth::ToA2dpHalAddr(addr),
            false);
    } else if (state == OHOS::bluetooth::STREAM_DISCONNECT) {
        OHOS::bluetooth::A2dpAudioHdiClient::GetInstance().OnPeerDisconnected(OHOS::bluetooth::ToA2dpHalAddr(addr));
    }
}

static void SnkHandleDisconnect()
{
    bool wasStreaming = false;
    {
        std::unique_lock<std::shared_mutex> pipeLock(g_snkPipeLock);
        std::lock_guard<std::mutex> decodeLock(g_snkDecodeLock);
        wasStreaming = g_snkStreaming;
        g_snkStreaming = false;
        g_snkDecoder = sbc::Decoder();
        g_snkRenderCreated = false;
        g_snkCodecType = A2DP_CODEC_TYPE_SBC;
        g_snkAacDecoder.reset();
    }
    SnkResetRenderBackoff();
    if (wasStreaming) {
        auto renderer = IA2dpAudioRender::GetInstance();
        if (renderer != nullptr) {
            renderer->StopRender();
        }
    }
}

class BtifAvSnkObserver : public A2dpProfileObserver {
public:
    void OnConnectStateChanged(const BtAddr &addr, const int state, void *context) override
    {
        (void)context;
        RawAddress raw = RawAddress::kEmpty;
        BtAddrToRaw(addr, &raw);

        LOG_INFO("[btif_av] SnkObserver: OnConnectStateChanged state=%{public}d addr=%{public}s", state,
            GetEncryptAddr(raw.ToString()).c_str());
        SnkSyncHdiPeerState(addr, state);
        if (state == OHOS::bluetooth::STREAM_CONNECT) {
            std::lock_guard<std::mutex> lock(g_snkLock);
            g_snkActiveAddr = addr;
            g_snkHasActive = true;
        } else if (state == OHOS::bluetooth::STREAM_DISCONNECT) {
            {
                std::lock_guard<std::mutex> lock(g_snkLock);
                g_snkActiveAddr = {};
                g_snkHasActive = false;
            }
            SnkHandleDisconnect();
        }
        SnkNotifyConnState(raw, ToBtavConnState(state));
    }

    void OnAudioStateChanged(const BtAddr &addr, const int state, void *context) override
    {
        (void)context;
        RawAddress raw = RawAddress::kEmpty;
        BtAddrToRaw(addr, &raw);
        bool streaming = false;
        bool cleaning = false;
        std::shared_ptr<IA2dpAudioRender> renderer = nullptr;
        {
            std::unique_lock<std::shared_mutex> pipeLock(g_snkPipeLock);
            cleaning = g_snkCleaning.load(std::memory_order_acquire);
            renderer = IA2dpAudioRender::GetInstance();
            streaming = (state == OHOS::bluetooth::A2DP_IS_PLAYING);
            g_snkStreaming = streaming;
        }
        if (streaming) {
            SnkEnsureRender(renderer);
        }
        if (renderer != nullptr && !cleaning) {
            if (streaming) {
                renderer->StartRender();
            } else {
                renderer->StopRender();
            }
        }
        SnkNotifyAudioState(raw, ToBtavAudioState(state));
    }

    void OnCodecStateChanged(const BtAddr &addr, const A2dpSrcCodecStatus codecInfo, void *context) override
    {
        (void)context;
        RawAddress raw = RawAddress::kEmpty;
        BtAddrToRaw(addr, &raw);
        uint8_t codecType;
        uint32_t rate;
        uint8_t channels;
        {
            std::unique_lock<std::shared_mutex> pipeLock(g_snkPipeLock);
            codecType = g_snkCodecType;
            rate = g_snkPcmRate;
            channels = g_snkPcmChannels;
        }
        ResolveSnkCodecParams(codecInfo.codecInfo, codecType, rate, channels);

        LOG_INFO("[btif_av] sink codec map: type(%{public}u) rawRateMask(0x%{public}x)"
            " rawChannelMode(0x%{public}x) -> rate(%{public}u) channels(%{public}u)",
            static_cast<unsigned>(codecInfo.codecInfo.codecType),
            static_cast<unsigned>(codecInfo.codecInfo.sampleRate),
            static_cast<unsigned>(codecInfo.codecInfo.channelMode), rate,
            static_cast<unsigned>(channels));
        {
            std::unique_lock<std::shared_mutex> pipeLock(g_snkPipeLock);
            g_snkCodecType = codecType;
            g_snkPcmRate = rate;
            g_snkPcmChannels = channels;
            UpdateSnkAacDecoderLocked(codecType, rate, channels);
            g_snkRenderCreated = false;
        }
        SnkResetRenderBackoff();
        btav_audio_sink_config_callback cb = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_lock);
            cb = g_snkCbs.audio_config_cb;
        }
        if (cb != nullptr) {
            cb(raw, rate, channels);
        }
    }
};

BtifAvSnkObserver g_snkObserver;

void SnkApplyGain(uint8_t *pcm, size_t len)
{
    const int32_t gain = g_snkGainQ15.load(std::memory_order_relaxed);
    if (pcm == nullptr || gain >= SINK_GAIN_UNITY_Q15) {
        return;
    }
    const size_t sampleCount = len / sizeof(int16_t);
    auto *samples = reinterpret_cast<int16_t *>(pcm);
    for (size_t i = 0; i < sampleCount; ++i) {
        const int32_t scaled = (static_cast<int32_t>(samples[i]) * gain) >> SINK_GAIN_Q15_SHIFT;
        samples[i] = static_cast<int16_t>(std::clamp(scaled, static_cast<int32_t>(INT16_MIN),
            static_cast<int32_t>(INT16_MAX)));
    }
    if ((len % sizeof(int16_t)) != 0) {
        const size_t tailIdx = len - 1;
        const int16_t tailSample = static_cast<int16_t>(static_cast<uint16_t>(pcm[tailIdx]));
        const int32_t scaled = (static_cast<int32_t>(tailSample) * gain) >> SINK_GAIN_Q15_SHIFT;
        const int16_t scaledSample = static_cast<int16_t>(std::clamp(scaled, static_cast<int32_t>(INT16_MIN),
            static_cast<int32_t>(INT16_MAX)));
        pcm[tailIdx] = static_cast<uint8_t>(static_cast<uint16_t>(scaledSample) & PCM_LOW_BYTE_MASK);
    }
}

void SnkDecodeAac(OHOS::bluetooth::FfmpegAacDecoder *aacDecoder, const uint8_t *data, uint32_t length,
                  uint8_t *out, size_t outLen, size_t *outWritten)
{
    *outWritten = 0;
    if (aacDecoder == nullptr || length == 0 || out == nullptr || outLen == 0) {
        return;
    }
    size_t written = 0;
    if (aacDecoder->DecodeMediaPacket(data, length, out, outLen, &written) == 0 && written > 0) {
        *outWritten = written;
        return;
    }
    static std::atomic<uint32_t> aacFailCounter{0};
    if ((aacFailCounter.fetch_add(1, std::memory_order_relaxed) & AAC_FAIL_LOG_INTERVAL_MASK) == 0) {
        LOG_WARN("[btif_av] AAC media packet failed, pkt len %{public}u", length);
    }
}

void SnkLogSbcTailDropped(uint32_t droppedBytes)
{
    static std::atomic<uint32_t> sbcTruncCounter{0};
    if ((sbcTruncCounter.fetch_add(1, std::memory_order_relaxed) & SBC_TRUNC_LOG_INTERVAL_MASK) == 0) {
        LOG_WARN("[btif_av] SBC output buffer full, %{public}u bytes of tail frames dropped", droppedBytes);
    }
}

void SnkDecodeSbc(sbc::Decoder *decoder, const sbc::CodecParam &codecParam, const uint8_t *data, uint32_t length,
    uint8_t *out, size_t outLen, size_t *outWritten)
{
    *outWritten = 0;
    uint32_t pos = 0;
    // Some sources prepend a padding byte ahead of the SBC frame; a valid SBC sync word (0x9C)
    // has a non-zero high nibble, so skip the leading byte instead of failing the whole packet.
    if (length > 1 && (data[0] >> HIGH_NIBBLE_SHIFT) == 0) {
        static std::atomic<uint32_t> sbcPadSkipCount {0};
        const uint32_t skipped = sbcPadSkipCount.fetch_add(1, std::memory_order_relaxed) + 1;
        if (skipped == 1 || (skipped & SBC_TRUNC_LOG_INTERVAL_MASK) == 0) {
            LOG_WARN("[btif_av] sink: SBC payload head 0x%{public}x is not a sync word, skip 1 byte (count %{public}u)",
                data[0], skipped);
        }
        pos = 1;
    }
    while (pos < length) {
        size_t written = 0;
        ssize_t consumed = decoder->SBCDecode(codecParam, data + pos, length - pos, out + *outWritten,
            outLen - *outWritten, &written);
        if (consumed <= 0) {
            LOG_WARN("[btif_av] sink decode failed at %{public}u consumed %{public}zd", pos, consumed);
            break;
        }
        *outWritten += written;
        pos += static_cast<uint32_t>(consumed);
        if (*outWritten >= outLen) {
            if (pos < length) {
                SnkLogSbcTailDropped(length - pos);
            }
            break;
        }
    }
}

void SnkWritePcm(const std::shared_ptr<IA2dpAudioRender> &renderer, uint8_t codecType, uint8_t *pcm, size_t pcmLen)
{
    SnkApplyGain(pcm, pcmLen);
    static std::atomic<uint32_t> snkWriteFailCount {0};
    const bool ok = renderer->WriteStream(pcm, pcmLen);
    if (!ok) {
        const uint32_t f = snkWriteFailCount.fetch_add(1) + 1;
        if ((f == 1) || ((f % SNK_WRITE_FAIL_LOG_INTERVAL) == 0)) {
            LOG_WARN("[btif_av] WriteStream failed codec(%{public}u) total(%{public}u)",
                static_cast<uint32_t>(codecType), f);
        }
    }
}

void SnkOnMediaData(uint16_t streamHandle, const uint8_t *data, uint32_t length, uint32_t timeStamp,
                    uint8_t payloadType, void *context)
{
    (void)streamHandle;
    (void)timeStamp;
    (void)payloadType;
    (void)context;
    if (data == nullptr || length == 0) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(g_snkLock);
        if (!g_snkInited || !g_snkHasActive || g_snkCleaning.load(std::memory_order_acquire)) {
            return;
        }
    }
    auto renderer = IA2dpAudioRender::GetInstance();
    if (renderer == nullptr) {
        return;
    }

    uint8_t codecType = A2DP_CODEC_TYPE_SBC;
    sbc::CodecParam codecParam = {};
    std::shared_ptr<OHOS::bluetooth::FfmpegAacDecoder> aacDecoder;
    {
        std::unique_lock<std::shared_mutex> pipeLock(g_snkPipeLock);
        if (g_snkCleaning.load(std::memory_order_acquire)) {
            return;
        }
        codecType = g_snkCodecType;
        codecParam = g_snkCodecParam;
        aacDecoder = g_snkAacDecoder;
    }
    SnkEnsureRender(renderer);

    uint8_t pcm[SNK_AAC_PCM_BUFFER_SIZE];
    size_t pcmLen = 0;
    {
        std::lock_guard<std::mutex> decodeLock(g_snkDecodeLock);
        if (codecType == A2DP_CODEC_TYPE_AAC) {
            SnkDecodeAac(aacDecoder.get(), data, length, pcm, sizeof(pcm), &pcmLen);
        } else {
            SnkDecodeSbc(&g_snkDecoder, codecParam, data, length, pcm, SNK_SBC_PCM_BUFFER_SIZE, &pcmLen);
        }
    }
    if (pcmLen == 0 || g_snkCleaning.load(std::memory_order_acquire)) {
        return;
    }
    SnkWritePcm(renderer, codecType, pcm, pcmLen);
}

#ifdef BT_A2DP_CODEC_SELFTEST
constexpr uint32_t PCM_SAMPLE_BYTES_PER_FRAME = 4;
constexpr uint32_t PCM_BYTES_PER_SAMPLE_16 = 2;
constexpr size_t AAC_ENC_OUTPUT_SIZE = 4096;
constexpr int MAX_ENCODE_ATTEMPTS = 4;
constexpr int16_t SELF_TEST_TONE_AMPLITUDE = 8000;
constexpr double SELF_TEST_TONE_PI = 3.14159265358979;
constexpr uint32_t SELF_TEST_TONE_FREQ_HZ = 1000;
constexpr uint32_t SELF_TEST_AAC_BIT_RATE = 128000;

void FillSelfTestTone(int16_t *pcm, uint32_t samples, uint32_t channels, uint32_t rate)
{
    if (rate == 0 || channels == 0 || pcm == nullptr) {
        return;
    }
    for (uint32_t i = 0; i < samples; ++i) {
        int16_t v = static_cast<int16_t>(SELF_TEST_TONE_AMPLITUDE *
            sin(2.0 * SELF_TEST_TONE_PI * SELF_TEST_TONE_FREQ_HZ * i / rate));
        for (uint32_t c = 0; c < channels; ++c) {
            pcm[i * channels + c] = v;
        }
    }
}

void DecodeSelfTestFrame(OHOS::bluetooth::A2dpAacEncoder &encoder, const std::vector<uint8_t> &encOut,
    ssize_t encLen, uint32_t rate, uint32_t channels, uint32_t expectedBytes)
{
    OHOS::bluetooth::FfmpegAacDecoder decoder;
    bool decInit = decoder.Configure(rate, static_cast<uint8_t>(channels));
    std::vector<uint8_t> pcmOut(expectedBytes * PCM_SAMPLE_BYTES_PER_FRAME);
    size_t written = 0;
    int decRet = -1;
    if (decInit) {
        decRet = decoder.DecodeMediaPacket(encOut.data(), static_cast<size_t>(encLen), pcmOut.data(),
            pcmOut.size(), &written);
    }

    int64_t sumSq = 0;
    size_t samples = written / sizeof(int16_t);
    const int16_t *out = reinterpret_cast<const int16_t *>(pcmOut.data());
    for (size_t i = 0; i < samples; ++i) {
        sumSq += static_cast<int64_t>(out[i]) * out[i];
    }
    uint32_t rms = (samples == 0) ? 0 : static_cast<uint32_t>(std::sqrt(static_cast<double>(sumSq) / samples));

    LOG_INFO("[btif_av] AAC-SELFTEST decode: init=%{public}d ret=%{public}d written=%{public}zu rms=%{public}u"
        " (expect written=%{public}u)",
        decInit ? 1 : 0, decRet, written, rms, expectedBytes);
    LOG_INFO("[btif_av] AAC-SELFTEST verdict: %{public}s",
        (decInit && decRet == 0 && written >= expectedBytes && rms > 0) ? "PASS" : "FAIL");
    encoder.DeInit();
}

void AacCodecSelfTest()
{
    constexpr uint32_t kRate = SAMPLE_RATE_44100;
    constexpr uint32_t kChannels = CHANNELS_STEREO;
    constexpr uint32_t kSamples = OHOS::bluetooth::A2dpAacEncoder::aacFrameSamples;
    constexpr uint32_t kPcmBytes = kSamples * kChannels * PCM_BYTES_PER_SAMPLE_16;

    std::vector<int16_t> pcm(kSamples * kChannels);
    FillSelfTestTone(pcm.data(), kSamples, kChannels, kRate);

    OHOS::bluetooth::A2dpAacEncoder encoder;
    bool encInit = encoder.Init(kRate, kChannels, SELF_TEST_AAC_BIT_RATE);
    std::vector<uint8_t> encOut(AAC_ENC_OUTPUT_SIZE);
    ssize_t encLen = -1;
    int encAttempts = 0;
    if (encInit) {
        for (int i = 0; i < MAX_ENCODE_ATTEMPTS && encLen <= 0; ++i) {
            encAttempts++;
            encLen = encoder.EncodeFrame(reinterpret_cast<const uint8_t *>(pcm.data()), kPcmBytes,
                encOut.data(), encOut.size());
        }
    }
    LOG_INFO("[btif_av] AAC-SELFTEST encode: init=%{public}d attempts=%{public}d len=%{public}zd",
        encInit ? 1 : 0, encAttempts, encLen);

    if (encLen <= 0) {
        LOG_ERROR("[btif_av] AAC-SELFTEST encoder produced no frame, decoder test skipped");
        encoder.DeInit();
        return;
    }

    DecodeSelfTestFrame(encoder, encOut, encLen, kRate, kChannels, kPcmBytes);
}
#endif

bt_status_t SnkInit(btav_sink_callbacks_t *callbacks, int maxConnected)
{
    bluetooth::avrcp::tg::AvrcpTgService::GetInstance().SetVolumeFallback(
        [](uint8_t volume) { (void)btif_av_sink_set_volume(volume); });
    if (callbacks == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_snkCbs = *callbacks;
    }
    {
        std::unique_lock<std::shared_mutex> pipeLock(g_snkPipeLock);
        std::lock_guard<std::mutex> decodeLock(g_snkDecodeLock);
        g_snkPcmRate = SAMPLE_RATE_44100;
        g_snkPcmChannels = CHANNELS_STEREO;
        g_snkRenderCreated = false;
        g_snkStreaming = false;
        SnkResetRenderBackoff();
        g_snkCodecParam = {};
        g_snkCodecParam.endian = sbc::SBC_ENDIANESS_LE;
        g_snkDecoder = sbc::Decoder();
        g_snkCodecType = A2DP_CODEC_TYPE_SBC;
        if (g_snkAacDecoder != nullptr) {
            g_snkAacDecoder->Reset();
            g_snkAacDecoder = nullptr;
        }
    }
    if (OHOS::bluetooth::A2dpStackSnkInit(maxConnected) != 0) {
        return BT_STATUS_FAIL;
    }
    OHOS::bluetooth::A2dpStackSnkRegisterObserver(&g_snkObserver);
    OHOS::bluetooth::A2dpStackSnkSetMediaDataCallback(SnkOnMediaData, nullptr);
    {
        std::lock_guard<std::mutex> lock(g_snkLock);
        g_snkCleaning.store(false, std::memory_order_release);
        g_snkInited = true;
    }

    LOG_INFO("[btif_av] sink init done, maxConnected(%{public}d)", maxConnected);

#ifdef BT_A2DP_CODEC_SELFTEST
    AacCodecSelfTest();
#endif
    return BT_STATUS_SUCCESS;
}

bt_status_t SnkConnect(const RawAddress &bdAddr)
{
    {
        std::lock_guard<std::mutex> lock(g_snkLock);
        if (!g_snkInited) {
            return BT_STATUS_NOT_READY;
        }
    }
    SnkNotifyConnState(bdAddr, BTAV_CONNECTION_STATE_CONNECTING);
    BtAddr addr = {};
    RawToBtAddr(bdAddr, &addr);
    int ret = OHOS::bluetooth::A2dpStackSnkConnect(addr);
    return (ret == 0) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

bt_status_t SnkDisconnect(const RawAddress &bdAddr)
{
    {
        std::lock_guard<std::mutex> lock(g_snkLock);
        if (!g_snkInited) {
            return BT_STATUS_NOT_READY;
        }
    }
    SnkNotifyConnState(bdAddr, BTAV_CONNECTION_STATE_DISCONNECTING);
    BtAddr addr = {};
    RawToBtAddr(bdAddr, &addr);
    int ret = OHOS::bluetooth::A2dpStackSnkDisconnect(addr);
    return (ret == 0) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

static void SnkReleaseRenderResources(bool &wasStreaming, bool &renderCreated)
{
    {
        std::unique_lock<std::shared_mutex> pipeLock(g_snkPipeLock);
        std::lock_guard<std::mutex> decodeLock(g_snkDecodeLock);
        wasStreaming = g_snkStreaming;
        renderCreated = g_snkRenderCreated;
        g_snkRenderCreated = false;
        g_snkStreaming = false;
        SnkResetRenderBackoff();
        g_snkDecoder = sbc::Decoder();
        g_snkCodecType = A2DP_CODEC_TYPE_SBC;
        g_snkAacDecoder.reset();
    }
    if (wasStreaming || renderCreated) {
        auto renderer = IA2dpAudioRender::GetInstance();
        if (renderer != nullptr) {
            if (wasStreaming) {
                renderer->StopRender();
            }
            if (renderCreated) {
                renderer->ReleaseRender();
            }
        }
    }
}

static void SnkFinalizeCleanup()
{
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_snkCbs = {};
    }
    {
        std::lock_guard<std::mutex> sharedLock(bluetooth::btif_av::g_audioSharedMutex);
        {
            std::lock_guard<std::mutex> lock(g_snkLock);
            g_snkActiveAddr = {};
            g_snkHasActive = false;
            g_snkInited = false;
            g_snkCleaning.store(false, std::memory_order_release);
        }
        if (!bluetooth::btif_av::BtifAvIsSourceInited()) {
            OHOS::bluetooth::A2dpAudioHdiClient::GetInstance().DeInit();
            OHOS::bluetooth::A2dpAudioHalPortUnregister();
        }
    }
}

void SnkCleanup(void)
{
    {
        std::lock_guard<std::mutex> lock(g_snkLock);
        if (!g_snkInited) {
            return;
        }
        g_snkCleaning.store(true, std::memory_order_release);
    }
    OHOS::bluetooth::A2dpStackSnkSetMediaDataCallback(nullptr, nullptr);
    OHOS::bluetooth::A2dpStackSnkCleanup();
    bool wasStreaming = false;
    bool renderCreated = false;
    SnkReleaseRenderResources(wasStreaming, renderCreated);
    SnkFinalizeCleanup();
}

void SnkSetFocus(int focusState)
{
    LOG_INFO("[btif_av] sink focus state(%{public}d)", focusState);
}

void SnkSetGain(float gain)
{
    const float clamped = std::clamp(gain, 0.0f, 1.0f);
    const int32_t q15 = static_cast<int32_t>(clamped * SINK_GAIN_UNITY_Q15);
    g_snkGainQ15.store(q15, std::memory_order_relaxed);
    LOG_INFO("[btif_av] sink gain(%{public}f) -> q15(%{public}d)", clamped, q15);
}

bt_status_t SnkSetActive(const RawAddress &bdAddr)
{
    {
        std::lock_guard<std::mutex> lock(g_snkLock);
        if (!g_snkInited) {
            return BT_STATUS_NOT_READY;
        }
    }
    bool isEmpty = bdAddr.IsEmpty();
    BtAddr addr = {};
    if (!isEmpty) {
        RawToBtAddr(bdAddr, &addr);
    }
    int ret = OHOS::bluetooth::A2dpStackSnkSetActive(addr, isEmpty);
    return (ret == 0) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

const btav_sink_interface_t g_snkInterface = {
    sizeof(btav_sink_interface_t),
    SnkInit,
    SnkConnect,
    SnkDisconnect,
    SnkCleanup,
    SnkSetFocus,
    SnkSetGain,
    SnkSetActive,
};
} // namespace

bool bluetooth::btif_av::BtifAvIsSinkInited(void)
{
    std::lock_guard<std::mutex> lock(g_snkLock);
    return g_snkInited;
}

const btav_sink_interface_t *btif_av_get_sink_interface(void)
{
    return &g_snkInterface;
}

bt_status_t btif_av_set_sink_codec_priorities(const btav_a2dp_codec_config_t *configs, size_t count)
{
    if (configs == nullptr || count == 0) {
        return BT_STATUS_PARM_INVALID;
    }
    std::vector<btav_a2dp_codec_config_t> priorities(configs, configs + count);
    return ApplySinkCodecPriorities(priorities);
}

bool BtifAvIsStreaming(void)
{
    return OHOS::bluetooth::A2dpStackIsStreaming();
}

uint16_t BtifAvGetDelayValue(void)
{
    return OHOS::bluetooth::A2dpStackGetDelayValue();
}

bt_status_t btif_av_sink_set_volume(uint8_t volume)
{
    if (volume > A2DP_ABSOLUTE_VOLUME_MAX) {
        return BT_STATUS_PARM_INVALID;
    }
    {
        std::lock_guard<std::mutex> lock(g_snkLock);
        if (!g_snkInited) {
            return BT_STATUS_NOT_READY;
        }
    }
    const float gain = static_cast<float>(volume) / static_cast<float>(A2DP_ABSOLUTE_VOLUME_MAX);
    SnkSetGain(gain);
    return BT_STATUS_SUCCESS;
}
