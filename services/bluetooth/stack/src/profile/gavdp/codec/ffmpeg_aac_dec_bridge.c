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

#include "ffmpeg_aac_dec_bridge.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>

#include "libavcodec/avcodec.h"
#include "libavutil/channel_layout.h"
#include "libavutil/frame.h"
#include "libavutil/samplefmt.h"

#include "log.h"
#include "securec.h"

#define BRIDGE_MAX_CHANNELS 2
#define PCM_S16_MAX 32767
#define PCM_S16_MIN (-32768)
#define PCM_S16_SCALE 32768.0f

struct FfmpegAacDecBridge {
    const AVCodec *codec;
    AVCodecContext *ctx;
    const AVCodec *latmCodec;
    AVCodecContext *latmCtx;
    AVFrame *frame;
    AVPacket *pkt;
};

static int16_t FloatToS16(float sample)
{
    if (sample >= 1.0f) {
        return PCM_S16_MAX;
    }
    if (sample <= -1.0f) {
        return PCM_S16_MIN;
    }
    long v = lrintf(sample * PCM_S16_SCALE);
    if (v > PCM_S16_MAX) {
        v = PCM_S16_MAX;
    } else if (v < PCM_S16_MIN) {
        v = PCM_S16_MIN;
    }
    return (int16_t)v;
}

static int ConvertFrameToPcm(AVFrame *frame, uint8_t *pcm, size_t pcmCap, size_t *written)
{
    const int samples = frame->nb_samples;
    const int channels = frame->ch_layout.nb_channels;
    const int fmt = frame->format;
    if (samples <= 0 || channels <= 0 || channels > BRIDGE_MAX_CHANNELS) {
        av_frame_unref(frame);
        return -1;
    }
    const size_t outBytes = (size_t)samples * (size_t)channels * sizeof(int16_t);
    if (outBytes > pcmCap) {
        av_frame_unref(frame);
        return -1;
    }

    if (fmt == AV_SAMPLE_FMT_FLTP) {
        const float *planes[BRIDGE_MAX_CHANNELS] = {NULL, NULL};
        for (int c = 0; c < channels; c++) {
            planes[c] = (const float *)(void *)frame->extended_data[c];
        }
        int16_t *out = (int16_t *)(void *)pcm;
        for (int i = 0; i < samples; i++) {
            for (int c = 0; c < channels; c++) {
                *out++ = FloatToS16(planes[c][i]);
            }
        }
    } else if (fmt == AV_SAMPLE_FMT_S16P) {
        const int16_t *planes[BRIDGE_MAX_CHANNELS] = {NULL, NULL};
        for (int c = 0; c < channels; c++) {
            planes[c] = (const int16_t *)(void *)frame->extended_data[c];
        }
        int16_t *out = (int16_t *)(void *)pcm;
        for (int i = 0; i < samples; i++) {
            for (int c = 0; c < channels; c++) {
                *out++ = planes[c][i];
            }
        }
    } else {
        av_frame_unref(frame);
        return -1;
    }
    *written = outBytes;
    av_frame_unref(frame);
    return 0;
}

static void CloseAll(FfmpegAacDecBridge *bridge)
{
    if (bridge->frame != NULL) {
        av_frame_free(&bridge->frame);
        bridge->frame = NULL;
    }
    if (bridge->pkt != NULL) {
        av_packet_free(&bridge->pkt);
        bridge->pkt = NULL;
    }
    if (bridge->latmCtx != NULL) {
        avcodec_free_context(&bridge->latmCtx);
        bridge->latmCtx = NULL;
    }
    bridge->latmCodec = NULL;
    if (bridge->ctx != NULL) {
        avcodec_free_context(&bridge->ctx);
        bridge->ctx = NULL;
    }
    bridge->codec = NULL;
}

FfmpegAacDecBridge *FfmpegAacDecBridgeCreate(void)
{
    FfmpegAacDecBridge *bridge = (FfmpegAacDecBridge *)calloc(1, sizeof(FfmpegAacDecBridge));
    if (bridge == NULL) {
        LOG_ERROR("[ffmpeg_aac] decoder bridge alloc failed");
        return NULL;
    }

    bridge->codec = avcodec_find_decoder(AV_CODEC_ID_AAC);
    if (bridge->codec == NULL) {
        LOG_ERROR("[ffmpeg_aac] avcodec_find_decoder(AAC) failed");
        FfmpegAacDecBridgeDestroy(bridge);
        return NULL;
    }
    bridge->ctx = avcodec_alloc_context3(bridge->codec);
    if (bridge->ctx == NULL) {
        LOG_ERROR("[ffmpeg_aac] avcodec_alloc_context3 failed");
        FfmpegAacDecBridgeDestroy(bridge);
        return NULL;
    }
    if (avcodec_open2(bridge->ctx, bridge->codec, NULL) < 0) {
        LOG_ERROR("[ffmpeg_aac] avcodec_open2 failed");
        FfmpegAacDecBridgeDestroy(bridge);
        return NULL;
    }
    bridge->frame = av_frame_alloc();
    bridge->pkt = av_packet_alloc();
    if (bridge->frame == NULL || bridge->pkt == NULL) {
        LOG_ERROR("[ffmpeg_aac] frame/packet alloc failed");
        FfmpegAacDecBridgeDestroy(bridge);
        return NULL;
    }

    bridge->latmCodec = avcodec_find_decoder(AV_CODEC_ID_AAC_LATM);
    if (bridge->latmCodec != NULL) {
        bridge->latmCtx = avcodec_alloc_context3(bridge->latmCodec);
        if (bridge->latmCtx != NULL && avcodec_open2(bridge->latmCtx, bridge->latmCodec, NULL) < 0) {
            avcodec_free_context(&bridge->latmCtx);
            bridge->latmCtx = NULL;
        }
    }
    return bridge;
}

void FfmpegAacDecBridgeDestroy(FfmpegAacDecBridge *bridge)
{
    if (bridge == NULL) {
        return;
    }
    CloseAll(bridge);
    free(bridge);
}

bool FfmpegAacDecBridgeHasLatm(const FfmpegAacDecBridge *bridge)
{
    return bridge != NULL && bridge->latmCtx != NULL;
}

int FfmpegAacDecBridgeDecode(FfmpegAacDecBridge *bridge, bool useLatm, const uint8_t *hdr, size_t hdrLen,
    const uint8_t *payload, size_t payloadLen, uint8_t *pcm, size_t pcmCap, size_t *written)
{
    if (written != NULL) {
        *written = 0;
    }
    if (bridge == NULL || hdr == NULL || payload == NULL || pcm == NULL || written == NULL) {
        return -1;
    }

    AVCodecContext *dec = useLatm ? bridge->latmCtx : bridge->ctx;
    if (dec == NULL) {
        return -1;
    }
    if (hdrLen > (size_t)INT_MAX || payloadLen > (size_t)INT_MAX - hdrLen) {
        return -1;
    }
    const int frameLen = (int)(hdrLen + payloadLen);

    AVPacket *pkt = bridge->pkt;
    av_packet_unref(pkt);
    if (av_new_packet(pkt, frameLen) < 0) {
        return -1;
    }
    const int hdrRet = memcpy_s(pkt->data, (size_t)frameLen, hdr, hdrLen);
    const int payloadRet = memcpy_s(pkt->data + hdrLen, payloadLen, payload, payloadLen);
    if (hdrRet != EOK || payloadRet != EOK) {
        LOG_ERROR("[ffmpeg_aac] copy header/payload to packet failed");
        av_packet_unref(pkt);
        return -1;
    }

    int ret = avcodec_send_packet(dec, pkt);
    av_packet_unref(pkt);
    if (ret < 0) {
        return -1;
    }
    ret = avcodec_receive_frame(dec, bridge->frame);
    if (ret < 0) {
        return -1;
    }
    return ConvertFrameToPcm(bridge->frame, pcm, pcmCap, written);
}
