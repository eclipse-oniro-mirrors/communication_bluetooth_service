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

#ifndef FFMPEG_AAC_ENC_BRIDGE_H
#define FFMPEG_AAC_ENC_BRIDGE_H

#ifdef __cplusplus
#include <cstddef>
#include <cstdint>
#else
#include <stddef.h>
#include <stdint.h>
#endif
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FFMPEG_AAC_ENC_FRAME_SAMPLES 1024

typedef struct FfmpegAacEncBridge FfmpegAacEncBridge;

FfmpegAacEncBridge *FfmpegAacEncBridgeCreate(uint32_t sampleRate, uint32_t channels, uint32_t bitRate);

void FfmpegAacEncBridgeDestroy(FfmpegAacEncBridge *bridge);

ssize_t FfmpegAacEncBridgeEncode(FfmpegAacEncBridge *bridge, const uint8_t *pcm, size_t pcmLen, uint8_t *out,
    size_t outLen);

#ifdef __cplusplus
}
#endif

#endif  // FFMPEG_AAC_ENC_BRIDGE_H
