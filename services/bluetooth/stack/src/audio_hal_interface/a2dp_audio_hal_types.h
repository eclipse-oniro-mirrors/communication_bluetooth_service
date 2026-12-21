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

#ifndef BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AUDIO_HAL_TYPES_H
#define BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AUDIO_HAL_TYPES_H

#include <cstdarg>
#include <cstdint>

#include "hilog/log.h"

#ifndef A2DP_HAL_LOG_DOMAIN
#define A2DP_HAL_LOG_DOMAIN 0xD000102
#endif

#ifndef A2DP_HAL_LOG_TAG
#define A2DP_HAL_LOG_TAG "A2dpAudioHal"
#endif

extern "C" int HiLogPrintArgs(const LogType type, const LogLevel level, const unsigned int domain, const char *tag,
    const char *fmt, va_list ap);

namespace OHOS {
namespace bluetooth {

inline void A2dpHalLogInfo(const char *fmt, ...) __attribute__((__format__(os_log, 1, 2)));
inline void A2dpHalLogInfo(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    (void)HiLogPrintArgs(LOG_CORE, LOG_INFO, A2DP_HAL_LOG_DOMAIN, A2DP_HAL_LOG_TAG, fmt, ap);
    va_end(ap);
}

inline void A2dpHalLogWarn(const char *fmt, ...) __attribute__((__format__(os_log, 1, 2)));
inline void A2dpHalLogWarn(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    (void)HiLogPrintArgs(LOG_CORE, LOG_WARN, A2DP_HAL_LOG_DOMAIN, A2DP_HAL_LOG_TAG, fmt, ap);
    va_end(ap);
}

inline void A2dpHalLogError(const char *fmt, ...) __attribute__((__format__(os_log, 1, 2)));
inline void A2dpHalLogError(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    (void)HiLogPrintArgs(LOG_CORE, LOG_ERROR, A2DP_HAL_LOG_DOMAIN, A2DP_HAL_LOG_TAG, fmt, ap);
    va_end(ap);
}

constexpr int A2DP_HAL_ADDR_LEN = 6;

struct A2dpHalAddr {
    uint8_t addr[A2DP_HAL_ADDR_LEN];
    uint8_t type;
};

struct A2dpHalCodecInfo {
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

constexpr uint8_t A2DP_HAL_CODEC_TYPE_SBC = 0x00;
constexpr uint8_t A2DP_HAL_CODEC_TYPE_AAC = 0x02;
constexpr uint32_t A2DP_HAL_SBC_SAMPLE_RATE_48000 = 0x01 << 4;
constexpr uint32_t A2DP_HAL_AAC_SAMPLE_RATE_OCTET2_48000 = 0x01 << 15;
constexpr uint8_t A2DP_HAL_SBC_CHANNEL_MODE_JOINT_STEREO = 0x01;
constexpr uint8_t A2DP_HAL_SBC_CHANNEL_MODE_STEREO = 0x01 << 1;
constexpr uint8_t A2DP_HAL_SBC_CHANNEL_MODE_DUAL = 0x01 << 2;
constexpr uint8_t A2DP_HAL_SBC_CHANNEL_MODE_MONO = 0x01 << 3;
constexpr uint8_t A2DP_HAL_SBC_CHANNEL_MODE_MSK = 0x0F;
constexpr uint8_t A2DP_HAL_AAC_CHANNEL_MODE_DOUBLE = 0x01 << 2;
constexpr uint8_t A2DP_HAL_AAC_CHANNEL_MODE_SINGLE = 0x01 << 3;
constexpr uint8_t A2DP_HAL_AAC_CHANNEL_MODE_MSK = 0x0C;

constexpr uint8_t A2DP_HAL_SBC_BLOCKS_16 = 0x01 << 4;
constexpr uint8_t A2DP_HAL_SBC_BLOCKS_12 = 0x01 << 5;
constexpr uint8_t A2DP_HAL_SBC_BLOCKS_8 = 0x01 << 6;
constexpr uint8_t A2DP_HAL_SBC_BLOCKS_4 = 0x01 << 7;
constexpr uint8_t A2DP_HAL_SBC_BLOCKS_MSK = 0xF0;
constexpr uint8_t A2DP_HAL_SBC_SUBBAND_8 = 0x01 << 2;
constexpr uint8_t A2DP_HAL_SBC_SUBBAND_4 = 0x01 << 3;
constexpr uint8_t A2DP_HAL_SBC_SUBBAND_MSK = 0x0C;
constexpr uint8_t A2DP_HAL_SBC_ALLOC_MODE_L = 0x01;
constexpr uint8_t A2DP_HAL_SBC_ALLOC_MODE_S = 0x01 << 1;
constexpr uint8_t A2DP_HAL_SBC_ALLOC_MODE_MSK = 0x03;
constexpr uint8_t A2DP_HAL_SBC_MIN_BITPOOL = 2;

} // namespace bluetooth
} // namespace OHOS

#endif // BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AUDIO_HAL_TYPES_H
