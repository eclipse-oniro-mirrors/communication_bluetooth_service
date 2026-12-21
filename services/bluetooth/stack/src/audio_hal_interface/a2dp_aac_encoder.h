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

#ifndef BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AAC_ENCODER_H
#define BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AAC_ENCODER_H

#include <cstddef>
#include <cstdint>
#include <sys/types.h>

#include "a2dp_audio_hal_types.h"
#include "ffmpeg_aac_enc_bridge.h"

namespace OHOS {
namespace bluetooth {
class A2dpAacEncoder {
public:
    A2dpAacEncoder() = default;
    ~A2dpAacEncoder();
    A2dpAacEncoder(const A2dpAacEncoder &) = delete;
    A2dpAacEncoder &operator=(const A2dpAacEncoder &) = delete;

    static constexpr uint32_t aacFrameSamples = 1024;

    bool Init(uint32_t sampleRate, uint32_t channels, uint32_t bitRate);
    void DeInit();

    ssize_t EncodeFrame(const uint8_t *pcm, size_t pcmLen, uint8_t *out, size_t outLen);

private:
    FfmpegAacEncBridge *ff_ = nullptr;
    bool inited_ = false;
};
}  // namespace bluetooth
}  // namespace OHOS

#endif // BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AAC_ENCODER_H
