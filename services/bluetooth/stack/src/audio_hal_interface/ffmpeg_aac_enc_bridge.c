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
#define LOG_TAG "A2dpAudioHal"
#endif

#include "ffmpeg_aac_enc_bridge.h"

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>

#include "libavcodec/avcodec.h"
#include "libavformat/avformat.h"
#include "libavformat/avio.h"
#include "libavutil/channel_layout.h"
#include "libavutil/dict.h"
#include "libavutil/error.h"
#include "libavutil/frame.h"
#include "libavutil/mathematics.h"
#include "libavutil/mem.h"
#include "libavutil/samplefmt.h"

#include "log.h"
#include "securec.h"

#define AAC_CHANNELS_MONO 1
#define AAC_MAX_CHANNELS 2
#define AAC_STREAM_INDEX 0
#define S16_TO_FLOAT 0x8000
#define AVIO_BUF_SIZE (8 * 1024)
#define LOAS_SYNC_HDR_LEN 3
#define LOAS_SYNC_BYTE0 0x56
#define LOAS_SYNC_BYTE1_MASK 0xE0
#define LOAS_SYNC_BYTE1 0xE0

struct FfmpegAacEncBridge {
    const AVCodec *codec;
    AVCodecContext *ctx;
    AVFrame *frame;
    AVPacket *packet;
    AVFormatContext *fmtCtx;
    AVIOContext *avio;
    uint8_t *avioBuf;
    uint8_t *latmOut;
    size_t latmLen;
    size_t latmCap;
    uint32_t channels;
};

static bool OpenEncoder(FfmpegAacEncBridge *ff, uint32_t sampleRate, uint32_t channels, uint32_t bitRate);
static bool PrepareEncoderFrame(FfmpegAacEncBridge *ff);
static bool AttachStreamExtradata(FfmpegAacEncBridge *ff, AVStream *st);
static bool SetupLatmMuxer(FfmpegAacEncBridge *ff, uint32_t sampleRate, uint32_t channels);
static bool FillFrameWithPcm(FfmpegAacEncBridge *ff, const uint8_t *pcm);
static ssize_t MuxLatmFrame(FfmpegAacEncBridge *ff, uint8_t *out, size_t outLen);

static int AvioWriteToBuffer(void *opaque, const uint8_t *buf, int size)
{
    FfmpegAacEncBridge *ff = (FfmpegAacEncBridge *)opaque;
    if (ff == NULL || buf == NULL || size <= 0) {
        return size;
    }

    const size_t need = ff->latmLen + (size_t)size;
    if (need > ff->latmCap) {
        size_t newCap = (ff->latmCap == 0) ? (size_t)AVIO_BUF_SIZE : ff->latmCap;
        while (newCap < need) {
            newCap *= 2;
        }
        uint8_t *newBuf = (uint8_t *)realloc(ff->latmOut, newCap);
        if (newBuf == NULL) {
            return -1;
        }
        ff->latmOut = newBuf;
        ff->latmCap = newCap;
    }
    if (memcpy_s(ff->latmOut + ff->latmLen, ff->latmCap - ff->latmLen, buf, (size_t)size) != EOK) {
        return -1;
    }
    ff->latmLen = need;
    return size;
}

static bool OpenEncoder(FfmpegAacEncBridge *ff, uint32_t sampleRate, uint32_t channels, uint32_t bitRate)
{
    ff->codec = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (ff->codec == NULL) {
        LOG_ERROR("[A2dpAacEncoder] no aac encoder found");
        return false;
    }
    ff->ctx = avcodec_alloc_context3(ff->codec);
    if (ff->ctx == NULL) {
        LOG_ERROR("[A2dpAacEncoder] alloc context failed");
        return false;
    }
    ff->ctx->sample_fmt = AV_SAMPLE_FMT_FLTP;
    ff->ctx->sample_rate = (int)sampleRate;
    av_channel_layout_default(&ff->ctx->ch_layout, (int)channels);
    ff->ctx->bit_rate = (int64_t)bitRate;
    ff->ctx->profile = FF_PROFILE_AAC_LOW;
    AVDictionary *encOpts = NULL;
    av_dict_set(&encOpts, "aac_pns", "0", 0);
    av_dict_set(&encOpts, "aac_is", "0", 0);
    av_dict_set(&encOpts, "aac_tns", "0", 0);
    av_dict_set(&encOpts, "aac_ms", "0", 0);
    int openRet = avcodec_open2(ff->ctx, ff->codec, &encOpts);
    av_dict_free(&encOpts);
    if (openRet != 0) {
        LOG_ERROR("[A2dpAacEncoder] avcodec_open2 failed");
        avcodec_free_context(&ff->ctx);
        return false;
    }
    return true;
}

static bool PrepareEncoderFrame(FfmpegAacEncBridge *ff)
{
    ff->frame = av_frame_alloc();
    ff->packet = av_packet_alloc();
    if (ff->frame == NULL || ff->packet == NULL) {
        LOG_ERROR("[A2dpAacEncoder] alloc frame/packet failed");
        return false;
    }
    ff->frame->nb_samples = FFMPEG_AAC_ENC_FRAME_SAMPLES;
    ff->frame->format = ff->ctx->sample_fmt;
    ff->frame->sample_rate = ff->ctx->sample_rate;
    if (av_channel_layout_copy(&ff->frame->ch_layout, &ff->ctx->ch_layout) != 0 ||
        av_frame_get_buffer(ff->frame, 0) != 0) {
        LOG_ERROR("[A2dpAacEncoder] frame buffer alloc failed");
        return false;
    }
    return true;
}

static bool AttachStreamExtradata(FfmpegAacEncBridge *ff, AVStream *st)
{
    if (ff->ctx->extradata == NULL || ff->ctx->extradata_size <= 0) {
        return true;
    }
    st->codecpar->extradata = (uint8_t *)av_mallocz((size_t)ff->ctx->extradata_size + AV_INPUT_BUFFER_PADDING_SIZE);
    if (st->codecpar->extradata == NULL) {
        LOG_ERROR("[A2dpAacEncoder] alloc stream extradata failed: %{public}d", ff->ctx->extradata_size);
        return false;
    }
    if (memcpy_s(st->codecpar->extradata, (size_t)ff->ctx->extradata_size,
                 ff->ctx->extradata, (size_t)ff->ctx->extradata_size) != EOK) {
        LOG_ERROR("[A2dpAacEncoder] copy stream extradata failed");
        return false;
    }
    st->codecpar->extradata_size = ff->ctx->extradata_size;
    return true;
}

static bool SetupLatmMuxer(FfmpegAacEncBridge *ff, uint32_t sampleRate, uint32_t channels)
{
    const AVOutputFormat *ofmt = av_guess_format("latm", NULL, NULL);
    if (ofmt == NULL) {
        LOG_ERROR("[A2dpAacEncoder] no latm muxer");
        return false;
    }
    ff->fmtCtx = avformat_alloc_context();
    if (ff->fmtCtx == NULL) {
        return false;
    }
    ff->fmtCtx->oformat = ofmt;
    AVStream *st = avformat_new_stream(ff->fmtCtx, NULL);
    if (st == NULL) {
        return false;
    }
    st->id = AAC_STREAM_INDEX;
    st->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
    st->codecpar->codec_id = AV_CODEC_ID_AAC;
    st->codecpar->sample_rate = (int)sampleRate;
    av_channel_layout_default(&st->codecpar->ch_layout, (int)channels);
    if (!AttachStreamExtradata(ff, st)) {
        return false;
    }
    st->time_base = av_make_q(1, (int)sampleRate);
    ff->avioBuf = (uint8_t *)av_malloc(AVIO_BUF_SIZE);
    if (ff->avioBuf == NULL) {
        return false;
    }
    ff->avio = avio_alloc_context(ff->avioBuf, AVIO_BUF_SIZE, 1, ff, NULL, AvioWriteToBuffer, NULL);
    if (ff->avio == NULL) {
        return false;
    }
    ff->fmtCtx->pb = ff->avio;
    ff->fmtCtx->flags |= AVFMT_FLAG_NOBUFFER;
    AVDictionary *muxOpts = NULL;
    av_dict_set(&muxOpts, "smc-interval", "1", 0);
    int hdrRet = avformat_write_header(ff->fmtCtx, &muxOpts);
    if (av_dict_count(muxOpts) != 0) {
        LOG_WARN("[A2dpAacEncoder] smc-interval option not consumed by muxer");
    }
    av_dict_free(&muxOpts);
    if (hdrRet != 0) {
        LOG_ERROR("[A2dpAacEncoder] latm write_header failed");
        return false;
    }
    return true;
}

static bool FillFrameWithPcm(FfmpegAacEncBridge *ff, const uint8_t *pcm)
{
    if (av_frame_make_writable(ff->frame) != 0) {
        LOG_ERROR("[A2dpAacEncoder] frame make writable failed");
        return false;
    }
    const int16_t *in = (const int16_t *)(const void *)pcm;
    for (uint32_t ch = 0; ch < ff->channels; ch++) {
        float *dst = (float *)(void *)ff->frame->data[ch];
        const int16_t *src = in + ch;
        for (uint32_t i = 0; i < (uint32_t)FFMPEG_AAC_ENC_FRAME_SAMPLES; i++) {
            dst[i] = (float)src[i * ff->channels] / S16_TO_FLOAT;
        }
    }
    return true;
}

static ssize_t MuxLatmFrame(FfmpegAacEncBridge *ff, uint8_t *out, size_t outLen)
{
    ff->latmLen = 0;
    ff->packet->stream_index = AAC_STREAM_INDEX;
    if (av_write_frame(ff->fmtCtx, ff->packet) != 0 || ff->latmLen == 0) {
        LOG_ERROR("[A2dpAacEncoder] latm mux write failed");
        av_packet_unref(ff->packet);
        return -1;
    }
    size_t size = ff->latmLen;
    if (size <= LOAS_SYNC_HDR_LEN || ff->latmOut[0] != LOAS_SYNC_BYTE0 ||
        (ff->latmOut[1] & LOAS_SYNC_BYTE1_MASK) != LOAS_SYNC_BYTE1) {
        LOG_ERROR("[A2dpAacEncoder] unexpected muxer output, no loas sync header");
        av_packet_unref(ff->packet);
        return -1;
    }
    size -= LOAS_SYNC_HDR_LEN;
    if (size > outLen) {
        LOG_ERROR("[A2dpAacEncoder] latm packet too big: %{public}zu > %{public}zu", size, outLen);
        av_packet_unref(ff->packet);
        return -1;
    }
    if (memcpy_s(out, outLen, ff->latmOut + LOAS_SYNC_HDR_LEN, size) != EOK) {
        av_packet_unref(ff->packet);
        return -1;
    }
    av_packet_unref(ff->packet);
    return (ssize_t)size;
}

FfmpegAacEncBridge *FfmpegAacEncBridgeCreate(uint32_t sampleRate, uint32_t channels, uint32_t bitRate)
{
    FfmpegAacEncBridge *ff = (FfmpegAacEncBridge *)calloc(1, sizeof(FfmpegAacEncBridge));
    if (ff == NULL) {
        LOG_ERROR("[A2dpAacEncoder] alloc encoder context failed");
        return NULL;
    }
    ff->channels = channels;

    if (!OpenEncoder(ff, sampleRate, channels, bitRate)) {
        FfmpegAacEncBridgeDestroy(ff);
        return NULL;
    }
    if (!PrepareEncoderFrame(ff)) {
        FfmpegAacEncBridgeDestroy(ff);
        return NULL;
    }
    if (!SetupLatmMuxer(ff, sampleRate, channels)) {
        LOG_ERROR("[A2dpAacEncoder] setup latm muxer failed");
        FfmpegAacEncBridgeDestroy(ff);
        return NULL;
    }
    return ff;
}

void FfmpegAacEncBridgeDestroy(FfmpegAacEncBridge *ff)
{
    if (ff == NULL) {
        return;
    }
    if (ff->packet != NULL) {
        av_packet_free(&ff->packet);
    }
    if (ff->frame != NULL) {
        av_frame_free(&ff->frame);
    }
    if (ff->ctx != NULL) {
        avcodec_free_context(&ff->ctx);
    }
    if (ff->fmtCtx != NULL) {
        avformat_free_context(ff->fmtCtx);
        ff->fmtCtx = NULL;
    }
    if (ff->avio != NULL) {
        avio_context_free(&ff->avio);
    }
    if (ff->avioBuf != NULL) {
        av_freep(&ff->avioBuf);
    }
    free(ff->latmOut);
    free(ff);
}

ssize_t FfmpegAacEncBridgeEncode(FfmpegAacEncBridge *ff, const uint8_t *pcm, size_t pcmLen, uint8_t *out,
    size_t outLen)
{
    if (ff == NULL || pcm == NULL || out == NULL) {
        return -1;
    }
    size_t bytesPerSampleFrame = sizeof(int16_t) * ff->channels;
    size_t samples = (bytesPerSampleFrame != 0) ? pcmLen / bytesPerSampleFrame : 0;
    if (samples != (size_t)FFMPEG_AAC_ENC_FRAME_SAMPLES) {
        LOG_ERROR("[A2dpAacEncoder] EncodeFrame bad pcmLen(%{public}zu)", pcmLen);
        return -1;
    }
    if (!FillFrameWithPcm(ff, pcm)) {
        return -1;
    }
    int ret = avcodec_send_frame(ff->ctx, ff->frame);
    if (ret != 0) {
        LOG_ERROR("[A2dpAacEncoder] send_frame failed: %{public}d", ret);
        return -1;
    }
    ret = avcodec_receive_packet(ff->ctx, ff->packet);
    if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
        return 0;
    }
    if (ret != 0) {
        LOG_ERROR("[A2dpAacEncoder] receive_packet failed: %{public}d", ret);
        return -1;
    }
    return MuxLatmFrame(ff, out, outLen);
}
