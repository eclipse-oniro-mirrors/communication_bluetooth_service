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

#ifndef FFMPEG_AAC_DECODER_H
#define FFMPEG_AAC_DECODER_H

#include <cstddef>
#include <cstdint>
#include <memory>

namespace OHOS {
namespace bluetooth {
class FfmpegAacDecoder {
public:
    FfmpegAacDecoder();
    ~FfmpegAacDecoder();

    FfmpegAacDecoder(const FfmpegAacDecoder &) = delete;
    FfmpegAacDecoder &operator=(const FfmpegAacDecoder &) = delete;

    bool Configure(uint32_t sampleRate, uint8_t channels);

    int DecodeAccessUnit(const uint8_t *au, size_t auLen, uint8_t *pcm, size_t pcmCap, size_t *written);

    int DecodeMediaPacket(const uint8_t *data, size_t length, uint8_t *pcm, size_t pcmCap, size_t *written);

    void Reset();

private:

    int DecodeAuInternal(const uint8_t *au, size_t auLen, uint8_t *pcm, size_t pcmCap, size_t *written);

    int DecodeLatmInternal(const uint8_t *latm, size_t latmLen, uint8_t *pcm, size_t pcmCap, size_t *written);

    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace bluetooth
}  // namespace OHOS

#endif // FFMPEG_AAC_DECODER_H
