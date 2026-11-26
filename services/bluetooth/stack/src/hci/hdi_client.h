/*
 * Copyright (C) 2021 Huawei Device Co., Ltd.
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

#ifndef HDI_CLIENT_H
#define HDI_CLIENT_H

#ifdef __cplusplus
#include <cstdint>
using std::uint8_t;
using std::uint32_t;
#else
#include <stdint.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct HdiClient HdiClient;

typedef enum {
    HDI_STATUS_SUCCESS = 0,
    HDI_STATUS_TRANSPORT_ERROR,
    HDI_STATUS_INITIALIZATION_ERROR,
    HDI_STATUS_INVALID_ARGUMENT,
    HDI_STATUS_UNKNOWN,
} HdiStatus;

typedef enum {
    HDI_PACKET_UNKNOWN = 0,
    HDI_PACKET_CMD,
    HDI_PACKET_ACL,
    HDI_PACKET_SCO,
    HDI_PACKET_EVENT,
    HDI_PACKET_ISO,
} HdiPacketType;

typedef struct {
    uint8_t *data;
    uint32_t size;
} HdiPacket;

typedef struct {
    void (*onInited)(HdiStatus status);
    void (*onPacket)(HdiPacketType type, const HdiPacket *packet);
} HdiCallbacks;

HdiClient *HdiClientCreate(void);
void HdiClientDestroy(HdiClient *client);
int HdiClientInit(HdiClient *client, const HdiCallbacks *callbacks);
int HdiClientSendPacket(HdiClient *client, HdiPacketType type, const HdiPacket *packet);
/*
 * HdiClientClose waits for in-flight HDI callbacks and sends to finish. It must
 * not be called from inside an HDI callback or send callback, otherwise the
 * caller waits for itself.
 */
void HdiClientClose(HdiClient *client);

#ifdef __cplusplus
}
#endif

#endif
