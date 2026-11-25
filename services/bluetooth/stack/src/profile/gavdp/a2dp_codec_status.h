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

#ifndef GAVDP_A2DP_CODEC_STATUS_H
#define GAVDP_A2DP_CODEC_STATUS_H

#include <cstdint>
#include <vector>

namespace OHOS {
namespace bluetooth {
struct A2dpSrcCodecInfo {
    uint32_t codecPriority;

    uint8_t codecType;

    uint32_t sampleRate;

    uint32_t bitsPerSample;

    uint8_t channelMode;

    uint64_t codecSpecific1;

    uint64_t codecSpecific2;

    uint64_t codecSpecific3;

    uint64_t codecSpecific4;
};

struct A2dpSrcCodecStatus {
    A2dpSrcCodecInfo codecInfo{};

    std::vector<A2dpSrcCodecInfo> codecInfoLocalCap{};

    std::vector<A2dpSrcCodecInfo> codecInfoConfirmedCap{};
};
} // namespace bluetooth
} // namespace OHOS

#endif // GAVDP_A2DP_CODEC_STATUS_H
