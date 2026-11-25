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
#define LOG_TAG "bt_a2dp_aac"
#endif

#include "ffmpeg_aac_decoder.h"

#include <cstring>

#include "ffmpeg_aac_dec_bridge.h"

#include "log.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {
namespace {
constexpr size_t AAC_ADTS_HEADER_LEN = 7;
constexpr size_t AAC_MEDIA_HEADER_LEN = 9;
const uint8_t AAC_SILENT_FRAME[7] = {0x06, 0x21, 0x10, 0x04, 0x60, 0x8c, 0x1c};
constexpr size_t AAC_LEN_FIELD_MAX = 0x1FFF;
constexpr size_t AAC_FRAME_SAMPLES = 1024;
constexpr uint8_t AAC_LEN_PREFIX_CHUNK = 0xFF;
constexpr size_t AAC_RAW1_HEADER_LEN = 1;
constexpr uint8_t AAC_CHANNELS_MONO = 1;
constexpr uint8_t AAC_CHANNELS_STEREO = 2;
constexpr size_t AAC_LOG_HEAD_BYTES = 8;
constexpr size_t LOG_HEAD_BYTE_0 = 0;
constexpr size_t LOG_HEAD_BYTE_1 = 1;
constexpr size_t LOG_HEAD_BYTE_2 = 2;
constexpr size_t LOG_HEAD_BYTE_3 = 3;
constexpr size_t LOG_HEAD_BYTE_4 = 4;
constexpr size_t LOG_HEAD_BYTE_5 = 5;
constexpr size_t LOG_HEAD_BYTE_6 = 6;
constexpr size_t LOG_HEAD_BYTE_7 = 7;
constexpr uint32_t AAC_AU_FAIL_LOG_MASK = 0x1F;
constexpr uint32_t AAC_PKT_FAIL_LOG_MASK = 0x3F;

constexpr int AAC_FMT_UNDECIDED = 0;
constexpr int AAC_FMT_FRAMED = 1;
constexpr int AAC_FMT_RAW0 = 2;
constexpr int AAC_FMT_RAW1 = 3;
constexpr int AAC_FMT_LATM = 4;
constexpr int AAC_DECODE_ORDER_LEN = 4;
constexpr int AAC_DECODE_ORDER[AAC_FMT_LATM + 1][AAC_DECODE_ORDER_LEN] = {
    {AAC_FMT_FRAMED, AAC_FMT_RAW0, AAC_FMT_RAW1, AAC_FMT_LATM},
    {AAC_FMT_FRAMED, AAC_FMT_RAW0, AAC_FMT_RAW1, AAC_FMT_LATM},
    {AAC_FMT_RAW0, AAC_FMT_FRAMED, AAC_FMT_RAW1, AAC_FMT_LATM},
    {AAC_FMT_RAW1, AAC_FMT_FRAMED, AAC_FMT_RAW0, AAC_FMT_LATM},
    {AAC_FMT_LATM, AAC_FMT_FRAMED, AAC_FMT_RAW0, AAC_FMT_RAW1},
};

constexpr uint32_t AAC_SAMPLE_RATE_96000 = 96000;
constexpr uint32_t AAC_SAMPLE_RATE_88200 = 88200;
constexpr uint32_t AAC_SAMPLE_RATE_64000 = 64000;
constexpr uint32_t AAC_SAMPLE_RATE_48000 = 48000;
constexpr uint32_t AAC_SAMPLE_RATE_44100 = 44100;
constexpr uint32_t AAC_SAMPLE_RATE_32000 = 32000;
constexpr uint32_t AAC_SAMPLE_RATE_24000 = 24000;
constexpr uint32_t AAC_SAMPLE_RATE_22050 = 22050;
constexpr uint32_t AAC_SAMPLE_RATE_16000 = 16000;
constexpr uint32_t AAC_SAMPLE_RATE_12000 = 12000;
constexpr uint32_t AAC_SAMPLE_RATE_11025 = 11025;
constexpr uint32_t AAC_SAMPLE_RATE_8000 = 8000;
constexpr int AAC_FREQ_IDX_96000 = 0;
constexpr int AAC_FREQ_IDX_88200 = 1;
constexpr int AAC_FREQ_IDX_64000 = 2;
constexpr int AAC_FREQ_IDX_48000 = 3;
constexpr int AAC_FREQ_IDX_44100 = 4;
constexpr int AAC_FREQ_IDX_32000 = 5;
constexpr int AAC_FREQ_IDX_24000 = 6;
constexpr int AAC_FREQ_IDX_22050 = 7;
constexpr int AAC_FREQ_IDX_16000 = 8;
constexpr int AAC_FREQ_IDX_12000 = 9;
constexpr int AAC_FREQ_IDX_11025 = 10;
constexpr int AAC_FREQ_IDX_8000 = 11;
constexpr int AAC_FREQ_IDX_DEFAULT = AAC_FREQ_IDX_44100;
constexpr int AAC_PROFILE_LC = 1;

constexpr uint8_t ADTS_SYNC_BYTE0 = 0xFF;
constexpr uint8_t ADTS_SYNC_BYTE1 = 0xF1;
constexpr size_t AAC_HDR_BYTE_PROFILE_FREQ = 2;
constexpr int AAC_HDR_PROFILE_SHIFT = 6;
constexpr int AAC_HDR_FREQ_IDX_SHIFT = 2;
constexpr int AAC_HDR_CHAN_CFG_HIGH_SHIFT = 2;
constexpr uint8_t AAC_HDR_CHAN_CFG_HIGH_MASK = 0x1;
constexpr size_t AAC_HDR_BYTE_CHAN_LEN_HIGH = 3;
constexpr int AAC_HDR_CHAN_CFG_LOW_SHIFT = 6;
constexpr uint8_t AAC_HDR_CHAN_CFG_LOW_MASK = 0x3;
constexpr int AAC_HDR_LEN_HIGH_SHIFT = 11;
constexpr uint8_t AAC_HDR_LEN_HIGH_MASK = 0x3;
constexpr size_t AAC_HDR_BYTE_LEN_MID = 4;
constexpr int AAC_HDR_LEN_MID_SHIFT = 3;
constexpr uint8_t AAC_HDR_LEN_MID_MASK = 0xFF;
constexpr size_t AAC_HDR_BYTE_LEN_LOW = 5;
constexpr int AAC_HDR_LEN_LOW_SHIFT = 5;
constexpr uint8_t AAC_HDR_LEN_LOW_MASK = 0x7;
constexpr uint8_t AAC_HDR_FULLNESS_LOW = 0x1F;
constexpr size_t AAC_HDR_BYTE_FULLNESS = 6;
constexpr uint8_t AAC_HDR_FULLNESS_HIGH = 0xFC;

constexpr size_t LOAS_HDR_LEN = 3;
constexpr uint8_t LOAS_SYNC_BYTE0 = 0x56;
constexpr size_t LOAS_HDR_BYTE_LEN_LOW = 2;
constexpr uint8_t LOAS_SYNC_BYTE1_BASE = 0xE0;
constexpr int LOAS_LEN_HIGH_SHIFT = 8;
constexpr uint8_t LOAS_LEN_HIGH_MASK = 0x1F;
constexpr uint8_t LOAS_LEN_LOW_MASK = 0xFF;

constexpr size_t LATM_MIN_PROBE_LEN = 2;
constexpr uint8_t LATM_FIRST_BYTE_MASK = 0x80;

int AdtsFrequencyIndex(uint32_t sampleRate)
{
    switch (sampleRate) {
        case AAC_SAMPLE_RATE_96000:
            return AAC_FREQ_IDX_96000;
        case AAC_SAMPLE_RATE_88200:
            return AAC_FREQ_IDX_88200;
        case AAC_SAMPLE_RATE_64000:
            return AAC_FREQ_IDX_64000;
        case AAC_SAMPLE_RATE_48000:
            return AAC_FREQ_IDX_48000;
        case AAC_SAMPLE_RATE_44100:
            return AAC_FREQ_IDX_44100;
        case AAC_SAMPLE_RATE_32000:
            return AAC_FREQ_IDX_32000;
        case AAC_SAMPLE_RATE_24000:
            return AAC_FREQ_IDX_24000;
        case AAC_SAMPLE_RATE_22050:
            return AAC_FREQ_IDX_22050;
        case AAC_SAMPLE_RATE_16000:
            return AAC_FREQ_IDX_16000;
        case AAC_SAMPLE_RATE_12000:
            return AAC_FREQ_IDX_12000;
        case AAC_SAMPLE_RATE_11025:
            return AAC_FREQ_IDX_11025;
        case AAC_SAMPLE_RATE_8000:
            return AAC_FREQ_IDX_8000;
        default:
            return AAC_FREQ_IDX_DEFAULT;
    }
}

void BuildAdtsHeader(uint8_t *hdr, size_t frameLen, uint32_t sampleRate, uint8_t channels)
{
    const int freqIdx = AdtsFrequencyIndex(sampleRate);
    const int profile = AAC_PROFILE_LC;
    const uint16_t len = static_cast<uint16_t>(frameLen);

    hdr[0] = ADTS_SYNC_BYTE0;
    hdr[1] = ADTS_SYNC_BYTE1;
    hdr[AAC_HDR_BYTE_PROFILE_FREQ] = static_cast<uint8_t>(
        (profile << AAC_HDR_PROFILE_SHIFT) | (freqIdx << AAC_HDR_FREQ_IDX_SHIFT) |
        ((channels >> AAC_HDR_CHAN_CFG_HIGH_SHIFT) & AAC_HDR_CHAN_CFG_HIGH_MASK));
    hdr[AAC_HDR_BYTE_CHAN_LEN_HIGH] = static_cast<uint8_t>(
        ((channels & AAC_HDR_CHAN_CFG_LOW_MASK) << AAC_HDR_CHAN_CFG_LOW_SHIFT) |
        ((len >> AAC_HDR_LEN_HIGH_SHIFT) & AAC_HDR_LEN_HIGH_MASK));
    hdr[AAC_HDR_BYTE_LEN_MID] =
        static_cast<uint8_t>((len >> AAC_HDR_LEN_MID_SHIFT) & AAC_HDR_LEN_MID_MASK);
    hdr[AAC_HDR_BYTE_LEN_LOW] = static_cast<uint8_t>(
        ((len & AAC_HDR_LEN_LOW_MASK) << AAC_HDR_LEN_LOW_SHIFT) | AAC_HDR_FULLNESS_LOW);
    hdr[AAC_HDR_BYTE_FULLNESS] = AAC_HDR_FULLNESS_HIGH;
}

void BuildLoasHeader(uint8_t *hdr, size_t latmLen)
{
    hdr[0] = LOAS_SYNC_BYTE0;
    hdr[1] = static_cast<uint8_t>(
        LOAS_SYNC_BYTE1_BASE | ((latmLen >> LOAS_LEN_HIGH_SHIFT) & LOAS_LEN_HIGH_MASK));
    hdr[LOAS_HDR_BYTE_LEN_LOW] = static_cast<uint8_t>(latmLen & LOAS_LEN_LOW_MASK);
}

bool ParseFramedAu(const uint8_t *data, size_t length, const uint8_t **au, size_t *auLen, bool *isSilent)
{
    *au = nullptr;
    *auLen = 0;
    *isSilent = false;
    if (length <= AAC_MEDIA_HEADER_LEN) {
        return false;
    }
    const uint8_t *b = data + AAC_MEDIA_HEADER_LEN;
    const size_t blen = length - AAC_MEDIA_HEADER_LEN;
    if (blen >= sizeof(AAC_SILENT_FRAME) &&
        std::memcmp(b, AAC_SILENT_FRAME, sizeof(AAC_SILENT_FRAME)) == 0) {
        *au = AAC_SILENT_FRAME;
        *auLen = sizeof(AAC_SILENT_FRAME);
        *isSilent = true;
        return true;
    }
    size_t len = 0;
    size_t i = 0;
    while (i < blen && b[i] == AAC_LEN_PREFIX_CHUNK) {
        len += AAC_LEN_PREFIX_CHUNK;
        i++;
    }
    if (i < blen) {
        len += b[i];
        i++;
        if (len > 0 && i + len <= blen) {
            *au = b + i;
            *auLen = len;
            return true;
        }
    }
    return false;
}

inline bool IsLatmHeader(const uint8_t *data, size_t len)
{
    if (len < LATM_MIN_PROBE_LEN) {
        return false;
    }
    return (data[0] & LATM_FIRST_BYTE_MASK) == 0;
}

void LogMediaPacketDecodeFail(const uint8_t *data, size_t length, bool framedOk,
                              const uint8_t *framedAu, size_t framedLen)
{
    uint8_t head[AAC_LOG_HEAD_BYTES] = {0};
    const uint8_t *src = framedOk ? framedAu : data;
    size_t n = framedOk ? framedLen : (length < sizeof(head) ? length : sizeof(head));

    n = (n < sizeof(head)) ? n : sizeof(head);
    for (size_t k = 0; k < n; k++) {
        head[k] = src[k];
    }
    LOG_WARN("[ffmpeg_aac] media packet decode fail len=%{public}zu head=%{public}02x%{public}02x"
             "%{public}02x%{public}02x%{public}02x%{public}02x%{public}02x%{public}02x",
             length, head[LOG_HEAD_BYTE_0], head[LOG_HEAD_BYTE_1], head[LOG_HEAD_BYTE_2],
             head[LOG_HEAD_BYTE_3], head[LOG_HEAD_BYTE_4], head[LOG_HEAD_BYTE_5],
             head[LOG_HEAD_BYTE_6], head[LOG_HEAD_BYTE_7]);
}

void LogMediaPacketDecodeFailThrottled(const uint8_t *data, size_t length, bool framedOk,
                                       const uint8_t *framedAu, size_t framedLen)
{
    static uint32_t failCounter = 0;
    if ((failCounter++ & AAC_PKT_FAIL_LOG_MASK) == 0) {
        LogMediaPacketDecodeFail(data, length, framedOk, framedAu, framedLen);
    }
}

bool SelectModePayload(int mode, const uint8_t *data, size_t length,
                       const uint8_t *framedAu, size_t framedLen, bool framedOk,
                       const uint8_t **au, size_t *auLen, bool *isLatm)
{
    switch (mode) {
        case AAC_FMT_FRAMED:
            if (!framedOk) {
                return false;
            }
            *au = framedAu;
            *auLen = framedLen;
            return true;
        case AAC_FMT_RAW0:
            *au = data;
            *auLen = length;
            return true;
        case AAC_FMT_RAW1:
            if (length <= AAC_RAW1_HEADER_LEN) {
                return false;
            }
            *au = data + AAC_RAW1_HEADER_LEN;
            *auLen = length - AAC_RAW1_HEADER_LEN;
            return true;
        case AAC_FMT_LATM:
            if (!IsLatmHeader(data, length)) {
                return false;
            }
            *isLatm = true;
            *au = data;
            *auLen = length;
            return true;
        default:
            return false;
    }
}

int WriteSilenceFrame(uint8_t channels, uint8_t *pcm, size_t pcmCap, size_t *written)
{
    const size_t need = AAC_FRAME_SAMPLES * channels * sizeof(int16_t);

    if (need > pcmCap || memset_s(pcm, pcmCap, 0, need) != EOK) {
        return -1;
    }
    *written = need;
    return 0;
}
}  // namespace

struct FfmpegAacDecoder::Impl {
    FfmpegAacDecBridge *dec = nullptr;
    uint32_t sampleRate = 0;
    uint8_t channels = 0;
    bool open = false;

    int frameFormat = AAC_FMT_UNDECIDED;

    void CloseAll()
    {
        if (dec != nullptr) {
            FfmpegAacDecBridgeDestroy(dec);
            dec = nullptr;
        }
        sampleRate = 0;
        channels = 0;
        open = false;
        frameFormat = AAC_FMT_UNDECIDED;
    }
};

FfmpegAacDecoder::FfmpegAacDecoder() : impl_(std::make_unique<Impl>())
{}

FfmpegAacDecoder::~FfmpegAacDecoder() = default;

bool FfmpegAacDecoder::Configure(uint32_t sampleRate, uint8_t channels)
{
    if (sampleRate == 0 || (channels != AAC_CHANNELS_MONO && channels != AAC_CHANNELS_STEREO)) {
        LOG_ERROR("[ffmpeg_aac] invalid params rate=%{public}u ch=%{public}u", sampleRate, channels);
        return false;
    }
    if (impl_->open && impl_->sampleRate == sampleRate && impl_->channels == channels) {
        return true;
    }
    impl_->CloseAll();
    impl_->dec = FfmpegAacDecBridgeCreate();
    if (impl_->dec == nullptr) {
        LOG_ERROR("[ffmpeg_aac] decoder create failed");
        return false;
    }

    impl_->sampleRate = sampleRate;
    impl_->channels = channels;
    impl_->open = true;
    LOG_INFO("[ffmpeg_aac] decoder configured rate=%{public}u ch=%{public}u latmCtx=%{public}d",
             sampleRate, channels, FfmpegAacDecBridgeHasLatm(impl_->dec) ? 1 : 0);
    return true;
}

int FfmpegAacDecoder::DecodeAuInternal(const uint8_t *au, size_t auLen, uint8_t *pcm, size_t pcmCap,
                                       size_t *written)
{
    *written = 0;
    if (!impl_->open || au == nullptr || auLen == 0 || pcm == nullptr) {
        return -1;
    }
    const size_t frameLen = auLen + AAC_ADTS_HEADER_LEN;
    if (frameLen > AAC_LEN_FIELD_MAX) {
        return -1;
    }

    uint8_t adts[AAC_ADTS_HEADER_LEN];
    BuildAdtsHeader(adts, frameLen, impl_->sampleRate, impl_->channels);

    return FfmpegAacDecBridgeDecode(impl_->dec, false, adts, sizeof(adts), au, auLen, pcm, pcmCap, written);
}

int FfmpegAacDecoder::DecodeLatmInternal(const uint8_t *latm, size_t latmLen, uint8_t *pcm, size_t pcmCap,
                                         size_t *written)
{
    *written = 0;
    if (!impl_->open || latm == nullptr || latmLen == 0 || pcm == nullptr) {
        return -1;
    }

    if (latmLen > AAC_LEN_FIELD_MAX) {
        return -1;
    }
    uint8_t loasBuf[LOAS_HDR_LEN];
    BuildLoasHeader(loasBuf, latmLen);

    return FfmpegAacDecBridgeDecode(impl_->dec, true, loasBuf, sizeof(loasBuf), latm, latmLen, pcm, pcmCap,
        written);
}

int FfmpegAacDecoder::DecodeAccessUnit(const uint8_t *au, size_t auLen, uint8_t *pcm, size_t pcmCap,
                                       size_t *written)
{
    int ret = DecodeAuInternal(au, auLen, pcm, pcmCap, written);
    if (ret != 0) {
        static uint32_t failCounter = 0;
        if ((failCounter++ & AAC_AU_FAIL_LOG_MASK) == 0) {
            LOG_WARN("[ffmpeg_aac] access unit decode fail len=%{public}zu", auLen);
        }
    }
    return ret;
}

int FfmpegAacDecoder::DecodeMediaPacket(const uint8_t *data, size_t length, uint8_t *pcm, size_t pcmCap,
                                        size_t *written)
{
    *written = 0;
    if (data == nullptr || pcm == nullptr || length == 0) {
        return -1;
    }

    const uint8_t *framedAu = nullptr;
    size_t framedLen = 0;
    bool framedSilent = false;
    const bool framedOk = ParseFramedAu(data, length, &framedAu, &framedLen, &framedSilent);

    const int mode = impl_->frameFormat;
    const int orderIdx = (mode >= AAC_FMT_UNDECIDED && mode <= AAC_FMT_LATM) ? mode : AAC_FMT_UNDECIDED;
    const int *order = AAC_DECODE_ORDER[orderIdx];

    for (int k = 0; k < AAC_DECODE_ORDER_LEN; k++) {
        const uint8_t *au = nullptr;
        size_t auLen = 0;
        bool isLatm = false;
        if (!SelectModePayload(order[k], data, length, framedAu, framedLen, framedOk,
                               &au, &auLen, &isLatm)) {
            continue;
        }
        const int ret = isLatm ? DecodeLatmInternal(au, auLen, pcm, pcmCap, written)
                               : DecodeAuInternal(au, auLen, pcm, pcmCap, written);
        if (ret != 0 && order[k] == AAC_FMT_FRAMED && framedSilent &&
            WriteSilenceFrame(impl_->channels, pcm, pcmCap, written) == 0) {
            impl_->frameFormat = AAC_FMT_FRAMED;
            return 0;
        }
        if (ret == 0) {
            if (mode != order[k]) {
                LOG_INFO("[ffmpeg_aac] adapt to AAC framing mode %{public}d", order[k]);
            }
            impl_->frameFormat = order[k];
            return 0;
        }
    }

    LogMediaPacketDecodeFailThrottled(data, length, framedOk, framedAu, framedLen);
    return -1;
}

void FfmpegAacDecoder::Reset()
{
    impl_->CloseAll();
}}
}
