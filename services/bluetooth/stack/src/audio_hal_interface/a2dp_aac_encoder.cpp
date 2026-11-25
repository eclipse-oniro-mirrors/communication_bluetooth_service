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

#include "a2dp_aac_encoder.h"

#include "a2dp_audio_hal_types.h"
#include "ffmpeg_aac_enc_bridge.h"

namespace OHOS {
namespace bluetooth {
namespace {
constexpr uint32_t AAC_CHANNELS_MONO = 1;
constexpr uint32_t AAC_MAX_CHANNELS = 2;

static_assert(A2dpAacEncoder::aacFrameSamples == FFMPEG_AAC_ENC_FRAME_SAMPLES,
    "aacFrameSamples must match the encoder bridge frame size");
}  // namespace

bool A2dpAacEncoder::Init(uint32_t sampleRate, uint32_t channels, uint32_t bitRate)
{
    DeInit();
    if (channels < AAC_CHANNELS_MONO || channels > AAC_MAX_CHANNELS || sampleRate == 0 || bitRate == 0) {
        A2dpHalLogError("[A2dpAacEncoder] Init bad params: rate(%{public}u) channels(%{public}u) "
            "bitRate(%{public}u)", sampleRate, channels, bitRate);
        return false;
    }
    ff_ = FfmpegAacEncBridgeCreate(sampleRate, channels, bitRate);
    if (ff_ == nullptr) {
        return false;
    }
    inited_ = true;
    A2dpHalLogInfo("[A2dpAacEncoder] init ok: rate(%{public}u) channels(%{public}u) bitRate(%{public}u)",
        sampleRate, channels, bitRate);
    return true;
}

void A2dpAacEncoder::DeInit()
{
    if (ff_ != nullptr) {
        FfmpegAacEncBridgeDestroy(ff_);
        ff_ = nullptr;
    }
    inited_ = false;
}

ssize_t A2dpAacEncoder::EncodeFrame(const uint8_t *pcm, size_t pcmLen, uint8_t *out, size_t outLen)
{
    if (!inited_ || ff_ == nullptr || pcm == nullptr || out == nullptr) {
        return -1;
    }
    return FfmpegAacEncBridgeEncode(ff_, pcm, pcmLen, out, outLen);
}

A2dpAacEncoder::~A2dpAacEncoder()
{
    DeInit();
}
}  // namespace bluetooth
}  // namespace OHOS
