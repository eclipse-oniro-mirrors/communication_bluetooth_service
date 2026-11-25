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

#ifndef FFMPEG_AAC_DEC_BRIDGE_H
#define FFMPEG_AAC_DEC_BRIDGE_H

#ifdef __cplusplus
#include <cstddef>
#include <cstdint>
#else
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FfmpegAacDecBridge FfmpegAacDecBridge;

FfmpegAacDecBridge *FfmpegAacDecBridgeCreate(void);

void FfmpegAacDecBridgeDestroy(FfmpegAacDecBridge *bridge);

bool FfmpegAacDecBridgeHasLatm(const FfmpegAacDecBridge *bridge);

int FfmpegAacDecBridgeDecode(FfmpegAacDecBridge *bridge, bool useLatm, const uint8_t *hdr, size_t hdrLen,
    const uint8_t *payload, size_t payloadLen, uint8_t *pcm, size_t pcmCap, size_t *written);

#ifdef __cplusplus
}
#endif

#endif  // FFMPEG_AAC_DEC_BRIDGE_H
