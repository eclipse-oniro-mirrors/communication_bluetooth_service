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
#define LOG_TAG "av_source"
#endif

#include "btif/profiles/a2dp/av.h"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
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

#include "audio_hal_interface/a2dp_aac_encoder.h"
#include "btif/profiles/a2dp/a2dp_audio_hal_port_impl.h"
#include "btif/profiles/a2dp/av_common.h"

namespace {
using OHOS::bluetooth::A2dpProfileObserver;
using OHOS::bluetooth::A2dpSrcCodecInfo;
using OHOS::bluetooth::A2dpSrcCodecStatus;
using OHOS::bluetooth::A2dpStackGetInject;
using OHOS::bluetooth::GetEncryptAddr;

using bluetooth::btif_av::BtAddrToRaw;
using bluetooth::btif_av::g_lock;
using bluetooth::btif_av::RawToBtAddr;
using bluetooth::btif_av::SetupCodecInjection;
using bluetooth::btif_av::ToBtavAudioState;
using bluetooth::btif_av::ToBtavConnState;

btav_source_callbacks_t g_srcCbs = {};
bool g_srcInited = false;
std::atomic<bool> g_srcCleaning {false};

constexpr size_t A2DP_SBC_CFG_FREQ_CHMODE_IDX = 3;
constexpr size_t A2DP_SBC_CFG_BLOCKS_ALLOC_IDX = 4;
constexpr size_t A2DP_SBC_CFG_MIN_BITPOOL_IDX = 5;
constexpr size_t A2DP_SBC_CFG_MAX_BITPOOL_IDX = 6;
constexpr size_t A2DP_AAC_CFG_FIRST_IDX = 3;
constexpr size_t A2DP_AAC_CFG_FIELD_NUM = 6;
constexpr uint32_t BIT_BYTE_SHIFT = 8;
constexpr uint32_t BIT_SHIFT_16 = 16;
constexpr uint32_t BIT_SHIFT_24 = 24;

btav_a2dp_codec_index_t ToBtavCodecIndex(uint8_t codecType)
{
    return (codecType == A2DP_CODEC_TYPE_AAC) ? BTAV_A2DP_CODEC_INDEX_SOURCE_AAC : BTAV_A2DP_CODEC_INDEX_SOURCE_SBC;
}

uint32_t ToBtavSampleRate(const A2dpSrcCodecInfo &info)
{
    uint32_t rate = BTAV_A2DP_CODEC_SAMPLE_RATE_NONE;
    if (info.codecType == A2DP_CODEC_TYPE_AAC) {
        if (info.sampleRate & A2DP_AAC_SAMPLE_RATE_OCTET1_44100) {
            rate |= BTAV_A2DP_CODEC_SAMPLE_RATE_44100;
        }
        if (info.sampleRate & A2DP_AAC_SAMPLE_RATE_OCTET2_48000) {
            rate |= BTAV_A2DP_CODEC_SAMPLE_RATE_48000;
        }
    } else {
        if (info.sampleRate & A2DP_SBC_SAMPLE_RATE_44100) {
            rate |= BTAV_A2DP_CODEC_SAMPLE_RATE_44100;
        }
        if (info.sampleRate & A2DP_SBC_SAMPLE_RATE_48000) {
            rate |= BTAV_A2DP_CODEC_SAMPLE_RATE_48000;
        }
    }
    return rate;
}

uint32_t ToBtavChannelMode(const A2dpSrcCodecInfo &info)
{
    uint32_t mode = BTAV_A2DP_CODEC_CHANNEL_MODE_NONE;
    if (info.codecType == A2DP_CODEC_TYPE_AAC) {
        if (info.channelMode & A2DP_AAC_CHANNEL_MODE_OCTET2_SINGLE) {
            mode |= BTAV_A2DP_CODEC_CHANNEL_MODE_MONO;
        }
        if (info.channelMode & A2DP_AAC_CHANNEL_MODE_OCTET2_DOUBLE) {
            mode |= BTAV_A2DP_CODEC_CHANNEL_MODE_STEREO;
        }
    } else {
        if (info.channelMode & A2DP_SBC_CHANNEL_MODE_MONO) {
            mode |= BTAV_A2DP_CODEC_CHANNEL_MODE_MONO;
        }
        if (info.channelMode &
            (A2DP_SBC_CHANNEL_MODE_STEREO | A2DP_SBC_CHANNEL_MODE_JOINT_STEREO | A2DP_SBC_CHANNEL_MODE_DUAL)) {
            mode |= BTAV_A2DP_CODEC_CHANNEL_MODE_STEREO;
        }
    }
    if (mode == BTAV_A2DP_CODEC_CHANNEL_MODE_NONE) {
        LOG_WARN("[btif_av] channel mode not resolved (raw 0x%{public}x codec %{public}d), default to stereo",
            info.channelMode, info.codecType);
        return BTAV_A2DP_CODEC_CHANNEL_MODE_STEREO;
    }
    return mode;
}

btav_a2dp_codec_config_t ToBtavCodecConfig(const A2dpSrcCodecInfo &info)
{
    btav_a2dp_codec_config_t cfg = {};
    cfg.codec_type = ToBtavCodecIndex(info.codecType);
    switch (info.codecPriority) {
        case A2DP_CODEC_PRIORITY_DISABLED:
            cfg.codec_priority = BTAV_A2DP_CODEC_PRIORITY_DISABLED;
            break;
        case A2DP_CODEC_PRIORITY_HIGHEST:
            cfg.codec_priority = BTAV_A2DP_CODEC_PRIORITY_HIGHEST;
            break;
        default:
            cfg.codec_priority = BTAV_A2DP_CODEC_PRIORITY_DEFAULT;
            break;
    }
    cfg.sample_rate = static_cast<btav_a2dp_codec_sample_rate_t>(ToBtavSampleRate(info));
    uint32_t bitsPerSample =
        (info.bitsPerSample == 0) ? static_cast<uint32_t>(BTAV_A2DP_CODEC_BITS_PER_SAMPLE_16) : info.bitsPerSample;
    cfg.bits_per_sample = static_cast<btav_a2dp_codec_bits_per_sample_t>(bitsPerSample);
    cfg.channel_mode = static_cast<btav_a2dp_codec_channel_mode_t>(ToBtavChannelMode(info));
    cfg.codec_specific_1 = static_cast<int64_t>(info.codecSpecific1);
    cfg.codec_specific_2 = static_cast<int64_t>(info.codecSpecific2);
    cfg.codec_specific_3 = static_cast<int64_t>(info.codecSpecific3);
    cfg.codec_specific_4 = static_cast<int64_t>(info.codecSpecific4);
    return cfg;
}

void PackNegotiatedCodecBytes(uint8_t codecType, const uint8_t *rawCodecInfo, uint64_t &codecSpecific1)
{
    if (codecType == A2DP_CODEC_TYPE_SBC) {
        codecSpecific1 =
            static_cast<uint64_t>(rawCodecInfo[A2DP_SBC_CFG_FREQ_CHMODE_IDX]) |
            (static_cast<uint64_t>(rawCodecInfo[A2DP_SBC_CFG_BLOCKS_ALLOC_IDX]) << BIT_BYTE_SHIFT) |
            (static_cast<uint64_t>(rawCodecInfo[A2DP_SBC_CFG_MIN_BITPOOL_IDX]) << BIT_SHIFT_16) |
            (static_cast<uint64_t>(rawCodecInfo[A2DP_SBC_CFG_MAX_BITPOOL_IDX]) << BIT_SHIFT_24);
    } else {
        uint64_t packed = 0;
        for (size_t i = 0; i < A2DP_AAC_CFG_FIELD_NUM; i++) {
            packed |= static_cast<uint64_t>(rawCodecInfo[A2DP_AAC_CFG_FIRST_IDX + i]) << (BIT_BYTE_SHIFT * i);
        }
        codecSpecific1 = packed;
    }
}

class BtifAvSrcObserver : public A2dpProfileObserver {
public:
    void OnConnectStateChanged(const BtAddr &addr, const int state, void *context) override
    {
        (void)context;
        RawAddress raw = RawAddress::kEmpty;
        BtAddrToRaw(addr, &raw);

        LOG_INFO("[BTIF][SRC] SrcObserver: OnConnectStateChanged state=%{public}d addr=%{public}s", state,
            GetEncryptAddr(raw.ToString()).c_str());
        if (state == OHOS::bluetooth::STREAM_CONNECT) {
            OHOS::bluetooth::A2dpAudioHdiClient::GetInstance().OnPeerConnected(OHOS::bluetooth::ToA2dpHalAddr(addr),
                true);
        } else if (state == OHOS::bluetooth::STREAM_DISCONNECT) {
            OHOS::bluetooth::A2dpAudioHdiClient::GetInstance().OnPeerDisconnected(OHOS::bluetooth::ToA2dpHalAddr(addr));
        }
        btav_connection_state_callback cb = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_lock);
            cb = g_srcCbs.connection_state_cb;
        }
        if (cb != nullptr) {
            cb(raw, ToBtavConnState(state));
        }
    }

    void OnAudioStateChanged(const BtAddr &addr, const int state, void *context) override
    {
        (void)context;
        RawAddress raw = RawAddress::kEmpty;
        BtAddrToRaw(addr, &raw);
        OHOS::bluetooth::A2dpAudioHdiClient::GetInstance().OnAudioPlaying(state == OHOS::bluetooth::A2DP_IS_PLAYING);
        btav_audio_state_callback cb = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_lock);
            cb = g_srcCbs.audio_state_cb;
        }
        LOG_INFO("[A2dpSrcObserver]OnAudioStateChanged state(%{public}d) cb(%{public}d)",
            state, (cb != nullptr) ? 1 : 0);
        if (cb != nullptr) {
            cb(raw, ToBtavAudioState(state));
        }
    }

    void OnCodecStateChanged(const BtAddr &addr, const A2dpSrcCodecStatus codecInfo, void *context) override
    {
        (void)context;
        RawAddress raw = RawAddress::kEmpty;
        BtAddrToRaw(addr, &raw);
        A2dpSrcCodecStatus hdiCodecStatus = codecInfo;
        uint8_t rawCodecInfo[A2DP_CODEC_SIZE] = {};
        bool codecKnown = (codecInfo.codecInfo.codecType == A2DP_CODEC_TYPE_SBC ||
            codecInfo.codecInfo.codecType == A2DP_CODEC_TYPE_AAC);
        if (codecKnown && OHOS::bluetooth::A2dpStackSrcGetStreamCodecInfo(addr, rawCodecInfo,
            sizeof(rawCodecInfo)) == 0) {
            PackNegotiatedCodecBytes(codecInfo.codecInfo.codecType, rawCodecInfo,
                hdiCodecStatus.codecInfo.codecSpecific1);
        }
        LOG_INFO("[BTIF][SRC] codec state changed: addr(%{public}s) codec(%{public}d) sampleRate(0x%{public}x) "
            "bits(%{public}u) channelMode(%{public}u) specific1(0x%{public}" PRIx64 ")",
            GetEncryptAddr(raw.ToString()).c_str(), static_cast<int>(hdiCodecStatus.codecInfo.codecType),
            static_cast<unsigned>(hdiCodecStatus.codecInfo.sampleRate),
            static_cast<unsigned>(hdiCodecStatus.codecInfo.bitsPerSample),
            static_cast<unsigned>(hdiCodecStatus.codecInfo.channelMode), hdiCodecStatus.codecInfo.codecSpecific1);
        OHOS::bluetooth::A2dpAudioHdiClient::GetInstance().OnCodecChanged(OHOS::bluetooth::ToA2dpHalAddr(addr),
            OHOS::bluetooth::ToA2dpHalCodecInfo(hdiCodecStatus.codecInfo));
        btav_audio_source_config_callback cb = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_lock);
            cb = g_srcCbs.audio_config_cb;
        }
        if (cb == nullptr) {
            return;
        }
        btav_a2dp_codec_config_t current = ToBtavCodecConfig(codecInfo.codecInfo);
        std::vector<btav_a2dp_codec_config_t> localCaps;
        for (const auto &cap : codecInfo.codecInfoLocalCap) {
            localCaps.push_back(ToBtavCodecConfig(cap));
        }
        std::vector<btav_a2dp_codec_config_t> selectableCaps;
        for (const auto &cap : codecInfo.codecInfoConfirmedCap) {
            selectableCaps.push_back(ToBtavCodecConfig(cap));
        }
        cb(raw, current, localCaps, selectableCaps);
    }
};

BtifAvSrcObserver g_srcObserver;

bt_status_t SrcInit(btav_source_callbacks_t *callbacks, int maxConnected,
                    const std::vector<btav_a2dp_codec_config_t> &codecPriorities,
                    const std::vector<btav_a2dp_codec_config_t> &offloadingPreference)
{
    (void)offloadingPreference;
    if (callbacks == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_srcCbs = *callbacks;
    }
    SetupCodecInjection(codecPriorities, true);
    LOG_INFO("[BTIF][SRC] SrcInit enter, maxConnected(%{public}d), codecPriorities(%{public}zu)", maxConnected,
        codecPriorities.size());
    OHOS::bluetooth::A2dpAudioHalPortRegister();
    const int32_t halInitRet = OHOS::bluetooth::A2dpAudioHdiClient::GetInstance().Init();
    const int32_t stackInitRet = OHOS::bluetooth::A2dpStackSrcInit(maxConnected);
    if (halInitRet != 0) {
        LOG_ERROR("[BTIF][SRC] A2dpAudioHdiClient::Init failed(%{public}d), audio path may stay silent",
            halInitRet);
    }
    if (stackInitRet != 0) {
        LOG_ERROR("[BTIF][SRC] A2dpStackSrcInit failed(%{public}d)", stackInitRet);
        std::lock_guard<std::mutex> sharedLock(bluetooth::btif_av::g_audioSharedMutex);
        if (!bluetooth::btif_av::BtifAvIsSinkInited()) {
            OHOS::bluetooth::A2dpAudioHdiClient::GetInstance().DeInit();
            OHOS::bluetooth::A2dpAudioHalPortUnregister();
        }
        return BT_STATUS_FAIL;
    }
    OHOS::bluetooth::A2dpStackSrcRegisterObserver(&g_srcObserver);
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_srcInited = true;
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t SrcConnect(const RawAddress &bdAddr)
{
    btav_connection_state_callback cb = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (!g_srcInited || g_srcCleaning.load(std::memory_order_acquire)) {
            return BT_STATUS_NOT_READY;
        }
        cb = g_srcCbs.connection_state_cb;
    }
    if (cb != nullptr) {
        cb(bdAddr, BTAV_CONNECTION_STATE_CONNECTING);
    }
    BtAddr addr = {};
    RawToBtAddr(bdAddr, &addr);
    int ret = OHOS::bluetooth::A2dpStackSrcConnect(addr);
    return (ret == 0) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

bt_status_t SrcDisconnect(const RawAddress &bdAddr)
{
    btav_connection_state_callback cb = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (!g_srcInited || g_srcCleaning.load(std::memory_order_acquire)) {
            return BT_STATUS_NOT_READY;
        }
        cb = g_srcCbs.connection_state_cb;
    }
    if (cb != nullptr) {
        cb(bdAddr, BTAV_CONNECTION_STATE_DISCONNECTING);
    }
    BtAddr addr = {};
    RawToBtAddr(bdAddr, &addr);
    return (OHOS::bluetooth::A2dpStackSrcDisconnect(addr) == 0) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

bt_status_t SrcSetSilence(const RawAddress &bdAddr, bool silence)
{
    LOG_WARN("[BTIF][SRC] %{public}s: silence(%{public}d) is not supported by the source role, addr(%{public}s)",
        __func__, silence ? 1 : 0, GetEncryptAddr(bdAddr.ToString()).c_str());
    return BT_STATUS_UNSUPPORTED;
}

bt_status_t SrcSetActive(const RawAddress &bdAddr)
{
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (!g_srcInited || g_srcCleaning.load(std::memory_order_acquire)) {
            return BT_STATUS_NOT_READY;
        }
    }
    BtAddr addr = {};
    RawToBtAddr(bdAddr, &addr);
    const bool isEmpty = bdAddr.IsEmpty();
    const int ret = OHOS::bluetooth::A2dpStackSrcSetActive(addr, isEmpty);
    LOG_INFO("[BTIF][SRC] SrcSetActive addr(%{public}s) isEmpty(%{public}d) ret(%{public}d)",
        GetEncryptAddr(bdAddr.ToString()).c_str(), static_cast<int>(isEmpty), ret);
    return (ret == 0) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

void MapSrcCodecPreference(const btav_a2dp_codec_config_t &pref, A2dpSrcCodecInfo &info)
{
    if (info.codecType == A2DP_CODEC_TYPE_AAC) {
        if (pref.sample_rate & BTAV_A2DP_CODEC_SAMPLE_RATE_44100) {
            info.sampleRate |= A2DP_AAC_SAMPLE_RATE_OCTET1_44100;
        }
        if (pref.sample_rate & BTAV_A2DP_CODEC_SAMPLE_RATE_48000) {
            info.sampleRate |= A2DP_AAC_SAMPLE_RATE_OCTET2_48000;
        }
        if (pref.channel_mode & BTAV_A2DP_CODEC_CHANNEL_MODE_MONO) {
            info.channelMode |= A2DP_AAC_CHANNEL_MODE_OCTET2_SINGLE;
        }
        if (pref.channel_mode & BTAV_A2DP_CODEC_CHANNEL_MODE_STEREO) {
            info.channelMode |= A2DP_AAC_CHANNEL_MODE_OCTET2_DOUBLE;
        }
    } else {
        if (pref.sample_rate & BTAV_A2DP_CODEC_SAMPLE_RATE_44100) {
            info.sampleRate |= A2DP_SBC_SAMPLE_RATE_44100;
        }
        if (pref.sample_rate & BTAV_A2DP_CODEC_SAMPLE_RATE_48000) {
            info.sampleRate |= A2DP_SBC_SAMPLE_RATE_48000;
        }
        if (pref.channel_mode & BTAV_A2DP_CODEC_CHANNEL_MODE_MONO) {
            info.channelMode |= A2DP_SBC_CHANNEL_MODE_MONO;
        }
        if (pref.channel_mode & BTAV_A2DP_CODEC_CHANNEL_MODE_STEREO) {
            info.channelMode |= A2DP_SBC_CHANNEL_MODE_STEREO;
        }
    }
}

bt_status_t SrcConfigCodec(const RawAddress &bdAddr, std::vector<btav_a2dp_codec_config_t> codecPreferences)
{
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (!g_srcInited || g_srcCleaning.load(std::memory_order_acquire)) {
            return BT_STATUS_NOT_READY;
        }
    }
    if (codecPreferences.empty()) {
        return BT_STATUS_PARM_INVALID;
    }
    BtAddr addr = {};
    RawToBtAddr(bdAddr, &addr);
    bool allApplied = true;
    for (const auto &pref : codecPreferences) {
        A2dpSrcCodecInfo info = {};
        info.codecType =
            (pref.codec_type == BTAV_A2DP_CODEC_INDEX_SOURCE_AAC) ? A2DP_CODEC_TYPE_AAC : A2DP_CODEC_TYPE_SBC;
        MapSrcCodecPreference(pref, info);
        info.bitsPerSample = pref.bits_per_sample;
        info.codecPriority =
            (pref.codec_priority == BTAV_A2DP_CODEC_PRIORITY_DISABLED)
                ? A2DP_CODEC_PRIORITY_DISABLED
                : ((pref.codec_priority == BTAV_A2DP_CODEC_PRIORITY_HIGHEST) ? A2DP_CODEC_PRIORITY_HIGHEST
                                                                             : A2DP_CODEC_PRIORITY_DEFAULT);
        info.codecSpecific1 = static_cast<uint64_t>(pref.codec_specific_1);
        info.codecSpecific2 = static_cast<uint64_t>(pref.codec_specific_2);
        info.codecSpecific3 = static_cast<uint64_t>(pref.codec_specific_3);
        info.codecSpecific4 = static_cast<uint64_t>(pref.codec_specific_4);
        if (OHOS::bluetooth::A2dpStackSrcConfigCodec(addr, info) != 0) {
            LOG_ERROR("[BTIF][SRC] %{public}s: apply codec preference failed, codec(%{public}d)",
                __func__, static_cast<int>(pref.codec_type));
            allApplied = false;
        }
    }
    return allApplied ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

void SrcCleanup(void)
{
    LOG_INFO("[BTIF][SRC] SrcCleanup enter");
    /* Callbacks are cleared only after the stack is torn down: A2dpStackSrcCleanup() drives
     * A2dpProfile::Disable() which synchronously delivers the final DISCONNECTED events to
     * g_srcCbs, mirroring the sink-side ordering (SnkCleanup -> SnkFinalizeCleanup). */
    g_srcCleaning.store(true, std::memory_order_release);
    OHOS::bluetooth::A2dpStackSrcCleanup();
    {
        std::lock_guard<std::mutex> sharedLock(bluetooth::btif_av::g_audioSharedMutex);
        {
            std::lock_guard<std::mutex> lock(g_lock);
            g_srcCbs = {};
            g_srcInited = false;
        }
        if (!bluetooth::btif_av::BtifAvIsSinkInited()) {
            OHOS::bluetooth::A2dpAudioHdiClient::GetInstance().DeInit();
            OHOS::bluetooth::A2dpAudioHalPortUnregister();
            auto &inject = OHOS::bluetooth::A2dpStackGetInject();
            inject.isCodecSupported = nullptr;
            inject.getCodecPriority = nullptr;
        }
    }
    g_srcCleaning.store(false, std::memory_order_release);
}

constexpr uint32_t PCM_FAIL_LOG_INTERVAL = 100;

static bt_status_t SrcWritePcm(const uint8_t *pcm, uint32_t size, uint32_t timeStamp)
{
    (void)timeStamp;
    if (pcm == nullptr || size == 0) {
        LOG_ERROR("[BTIF][SRC] SrcWritePcm bad params, pcmNull(%{public}d) size(%{public}u)",
            static_cast<int>(pcm == nullptr), size);
        return BT_STATUS_FAIL;
    }
    if (OHOS::bluetooth::A2dpAudioHdiClient::GetInstance().EncodeAndSend(pcm, size)) {
        return BT_STATUS_SUCCESS;
    }
    static std::atomic<uint32_t> failCount {0};
    const uint32_t count = failCount.fetch_add(1) + 1;
    if ((count % PCM_FAIL_LOG_INTERVAL) == 1) {
        LOG_ERROR("[BTIF][SRC] SrcWritePcm encode/send failed, size(%{public}u) total(%{public}u)", size, count);
    }
    return BT_STATUS_FAIL;
}

const btav_source_interface_t g_srcInterface = {
    sizeof(btav_source_interface_t),
    SrcInit,
    SrcConnect,
    SrcDisconnect,
    SrcSetSilence,
    SrcSetActive,
    SrcConfigCodec,
    SrcCleanup,
};
} // namespace

const btav_source_interface_t *btif_av_get_source_interface(void)
{
    return &g_srcInterface;
}

bt_status_t btif_av_write_frame(const uint8_t *data, uint32_t size, uint32_t timeStamp)
{
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (!g_srcInited || g_srcCleaning.load(std::memory_order_acquire)) {
            return BT_STATUS_NOT_READY;
        }
    }
    return (OHOS::bluetooth::A2dpStackSrcWriteFrame(data, size, timeStamp) == 0) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

bt_status_t btif_av_write_pcm(const uint8_t *pcm, uint32_t size, uint32_t timeStamp)
{
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (!g_srcInited || g_srcCleaning.load(std::memory_order_acquire)) {
            static std::atomic<uint32_t> notInitedCount {0};
            const uint32_t count = notInitedCount.fetch_add(1) + 1;
            if ((count % PCM_FAIL_LOG_INTERVAL) == 1) {
                LOG_ERROR("[BTIF][SRC] btif_av_write_pcm rejected: src not ready, inited(%{public}d) "
                    "cleaning(%{public}d), size(%{public}u) total(%{public}u)",
                    g_srcInited ? 1 : 0, g_srcCleaning.load(std::memory_order_acquire) ? 1 : 0, size, count);
            }
            return BT_STATUS_NOT_READY;
        }
    }
    return SrcWritePcm(pcm, size, timeStamp);
}

bool bluetooth::btif_av::BtifAvIsSourceInited(void)
{
    std::lock_guard<std::mutex> lock(g_lock);
    return g_srcInited;
}

