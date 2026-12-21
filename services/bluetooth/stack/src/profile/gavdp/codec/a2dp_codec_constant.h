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

#ifndef A2DP_CODEC_CONSTANT_H
#define A2DP_CODEC_CONSTANT_H

#include <cstddef>
#include <cstdint>

#define A2DP_CODEC_SIZE 20
#define A2DP_MEDIA_TYPE_AUDIO 0
#define A2DP_MEDIA_TYPE_VIDEO 1
#define MAX_BUFFER_SIZE 19200

#define A2DP_CODEC_TYPE_INDEX 2
#define A2DP_CODEC_SBC_INFO_LEN 6
#define A2DP_CODEC_AAC_INFO_LEN 8

#define A2DP_SBC_MIN_BITPOOL 2
#define A2DP_SBC_MAX_BITPOOL 250

#define A2DP_AAC_DEFAULT_BITRATE 320000
#define A2DP_AAC_MIN_BITRATE 64000

#define A2DP_SUCCESS 0
#define A2DP_BADPARAM (-1)

enum A2dpCodecType : uint8_t {
    A2DP_CODEC_TYPE_SBC = 0,
    A2DP_CODEC_TYPE_MPEG1 = 0x01,
    A2DP_CODEC_TYPE_AAC = 0x01 << 1,
    A2DP_CODEC_TYPE_ATRAC = 0x01 << 2,
    A2DP_CODEC_TYPE_NONA2DP = 0xFF
};

enum A2dpCodecIndex : uint8_t {
    A2DP_SOURCE_CODEC_INDEX_SBC = 1,
    A2DP_SOURCE_CODEC_INDEX_AAC,
    A2DP_SOURCE_CODEC_INDEX_MAX,
    A2DP_SINK_CODEC_INDEX_MIN = A2DP_SOURCE_CODEC_INDEX_MAX,
    A2DP_SINK_CODEC_INDEX_SBC = A2DP_SINK_CODEC_INDEX_MIN,
    A2DP_SINK_CODEC_INDEX_AAC,
    A2DP_SINK_CODEC_INDEX_MAX,
    A2DP_CODEC_INDEX_MIN = A2DP_SOURCE_CODEC_INDEX_SBC,
    A2DP_CODEC_INDEX_MAX = A2DP_SINK_CODEC_INDEX_MAX
};

enum A2dpCodecPriority : uint32_t {
    A2DP_CODEC_PRIORITY_DISABLED = 0,
    A2DP_CODEC_PRIORITY_DEFAULT,
    A2DP_CODEC_PRIORITY_HIGHEST = 1000 * 1000,
};

enum A2dpCodecSampleRate : uint32_t {
    A2DP_SAMPLE_RATE_NONE = 0x0,
    A2DP_SBC_SAMPLE_RATE_48000 = 0x1 << 4,
    A2DP_SBC_SAMPLE_RATE_44100 = 0x1 << 5,
    A2DP_SBC_SAMPLE_RATE_32000 = 0x1 << 6,
    A2DP_SBC_SAMPLE_RATE_16000 = 0x1 << 7,
    A2DP_SBC_SAMPLE_RATE_MSK = 0xF0,
    A2DP_AAC_SAMPLE_RATE_OCTET1_44100 = 0x01,
    A2DP_AAC_SAMPLE_RATE_OCTET1_32000 = 0x01 << 1,
    A2DP_AAC_SAMPLE_RATE_OCTET1_24000 = 0x01 << 2,
    A2DP_AAC_SAMPLE_RATE_OCTET1_22050 = 0x01 << 3,
    A2DP_AAC_SAMPLE_RATE_OCTET1_16000 = 0x01 << 4,
    A2DP_AAC_SAMPLE_RATE_OCTET1_12000 = 0x01 << 5,
    A2DP_AAC_SAMPLE_RATE_OCTET1_11025 = 0x01 << 6,
    A2DP_AAC_SAMPLE_RATE_OCTET1_8000 = 0x01 << 7,
    A2DP_AAC_SAMPLE_RATE_OCTET1_MSK = 0xFF,
    A2DP_AAC_SAMPLE_RATE_OCTET2_96000 = 0x01 << 12,
    A2DP_AAC_SAMPLE_RATE_OCTET2_88200 = 0x01 << 13,
    A2DP_AAC_SAMPLE_RATE_OCTET2_64000 = 0x01 << 14,
    A2DP_AAC_SAMPLE_RATE_OCTET2_48000 = 0x01 << 15,
    A2DP_AAC_SAMPLE_RATE_OCTET2_MSK = 0xF0,
};

#define A2DP_CHANNEL_MODE_USER_MONO 0x01
#define A2DP_CHANNEL_MODE_USER_STEREO 0x02
#define A2DP_CHANNEL_MODE_USER_MONO_STEREO 0x03

enum A2dpCodecChannelMode : uint8_t {
    A2DP_CHANNEL_MODE_NONE = 0x0,
    A2DP_SBC_CHANNEL_MODE_JOINT_STEREO = 0x1,
    A2DP_SBC_CHANNEL_MODE_STEREO = 0x1 << 1,
    A2DP_SBC_CHANNEL_MODE_DUAL = 0x1 << 2,
    A2DP_SBC_CHANNEL_MODE_MONO = 0x1 << 3,
    A2DP_SBC_CHANNEL_MODE_MSK = 0x0F,
    A2DP_AAC_CHANNEL_MODE_OCTET2_DOUBLE = 0x01 << 2,
    A2DP_AAC_CHANNEL_MODE_OCTET2_SINGLE = 0x01 << 3,
    A2DP_AAC_CHANNEL_MODE_OCTET2_MSK = 0x0C,
};

enum A2dpCodecBlock : uint8_t {
    A2DP_SBC_BLOCKS_16 = 0x1 << 4,
    A2DP_SBC_BLOCKS_12 = 0x1 << 5,
    A2DP_SBC_BLOCKS_8 = 0x1 << 6,
    A2DP_SBC_BLOCKS_4 = 0x1 << 7,
    A2DP_SBC_BLOCKS_MSK = 0xF0
};

enum A2dpCodecSubBannds : uint8_t {
    A2DP_SBC_SUBBAND_8 = 0x1 << 2,
    A2DP_SBC_SUBBAND_4 = 0x1 << 3,
    A2DP_SBC_SUBBAND_MSK = 0x0C
};

enum A2dpCodecAllocMode : uint8_t {
    A2DP_SBC_ALLOC_MODE_L = 0x1,
    A2DP_SBC_ALLOC_MODE_S = 0x1 << 1,
    A2DP_SBC_ALLOC_MODE_MSK = 0x03
};

enum A2dpCodecBitsPerSample : uint32_t {
    A2DP_SAMPLE_BITS_NONE = 0x0,
    A2DP_SAMPLE_BITS_16 = 0x1 << 0,
    A2DP_SAMPLE_BITS_24 = 0x1 << 1,
    A2DP_SAMPLE_BITS_32 = 0x1 << 2,
    A2DP_SAMPLE_BITS_MSK = 0x07,
    A2DP_AAC_SAMPLE_BITS_OCTET3_BIT0 = 0x01 << 16,
    A2DP_AAC_SAMPLE_BITS_OCTET3_BIT1 = 0x01 << 17,
    A2DP_AAC_SAMPLE_BITS_OCTET3_BIT2 = 0x01 << 18,
    A2DP_AAC_SAMPLE_BITS_OCTET3_BIT3 = 0x01 << 19,
    A2DP_AAC_SAMPLE_BITS_OCTET3_BIT4 = 0x01 << 20,
    A2DP_AAC_SAMPLE_BITS_OCTET3_BIT5 = 0x01 << 21,
    A2DP_AAC_SAMPLE_BITS_OCTET3_BIT6 = 0x01 << 22,
    A2DP_AAC_SAMPLE_BITS_OCTET4_BIT0 = 0x01 << 8,
    A2DP_AAC_SAMPLE_BITS_OCTET4_BIT1 = 0x01 << 9,
    A2DP_AAC_SAMPLE_BITS_OCTET4_BIT2 = 0x01 << 10,
    A2DP_AAC_SAMPLE_BITS_OCTET4_BIT3 = 0x01 << 11,
    A2DP_AAC_SAMPLE_BITS_OCTET4_BIT4 = 0x01 << 12,
    A2DP_AAC_SAMPLE_BITS_OCTET4_BIT5 = 0x01 << 13,
    A2DP_AAC_SAMPLE_BITS_OCTET4_BIT6 = 0x01 << 14,
    A2DP_AAC_SAMPLE_BITS_OCTET4_BIT7 = 0x01 << 15,
    A2DP_AAC_SAMPLE_BITS_OCTET5_BIT0 = 0x01,
    A2DP_AAC_SAMPLE_BITS_OCTET5_BIT1 = 0x01 << 1,
    A2DP_AAC_SAMPLE_BITS_OCTET5_BIT2 = 0x01 << 2,
    A2DP_AAC_SAMPLE_BITS_OCTET5_BIT3 = 0x01 << 3,
    A2DP_AAC_SAMPLE_BITS_OCTET5_BIT4 = 0x01 << 4,
    A2DP_AAC_SAMPLE_BITS_OCTET5_BIT5 = 0x01 << 5,
    A2DP_AAC_SAMPLE_BITS_OCTET5_BIT6 = 0x01 << 6,
    A2DP_AAC_SAMPLE_BITS_OCTET5_BIT7 = 0x01 << 7,
};

enum A2dpCodecObjectType : uint8_t {
    A2DP_AAC_MPEG4_SCALABLE_OBJECT_TYPE = 0x01 << 4,
    A2DP_AAC_MPEG4_LTP_OBJECT_TYPE = 0x01 << 5,
    A2DP_AAC_MPEG4_LC_OBJECT_TYPE = 0x01 << 6,
    A2DP_AAC_MPEG2_OBJECT_TYPE = 0x01 << 7,
};

enum A2dpCodecVBR : uint8_t {
    A2DP_AAC_VARIABLE_BIT_RATE_DISABLED = 0,
    A2DP_AAC_VARIABLE_BIT_RATE_ENABLED = 0x80,
};

struct A2dpSBCCapability {
    uint32_t sampleFreq;
    uint8_t channelMode;
    uint8_t blockLen;
    uint8_t numSubbands;
    uint8_t allocatedMethod;
    uint8_t minBitpool;
    uint8_t maxBitpool;
    uint8_t bitsPerSample;
};

extern const A2dpSBCCapability A2DP_SBC_SOURCE_CAPS;

extern const A2dpSBCCapability A2DP_SBC_SINK_CAPS;

extern const A2dpSBCCapability A2DP_SBC_DEFAULT_CONFIG;

struct A2dpEncoderInitPeerParams {
    bool isPeerEdr;
    bool peerSupports3mbps;
    uint16_t peermtu;
};

struct A2dpAACCapability {
    uint8_t objectType;
    uint32_t sampleFreq;
    uint8_t channelMode;
    uint8_t variableBitRateSupport;
    uint32_t bitRate;
    uint8_t bitsPerSample;
};

extern const A2dpAACCapability A2DP_AAC_SOURCE_CAPS;

extern const A2dpAACCapability A2DP_AAC_SINK_CAPS;

extern const A2dpAACCapability A2DP_AAC_DEFAULT_CONFIG;
#endif // ! A2DP_CODEC_CONSTANT_H
