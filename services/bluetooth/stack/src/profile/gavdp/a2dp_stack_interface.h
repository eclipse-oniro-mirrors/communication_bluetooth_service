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

#ifndef GAVDP_A2DP_STACK_INTERFACE_H
#define GAVDP_A2DP_STACK_INTERFACE_H

#include "a2dp_codec_status.h"
#include "base_def.h"
#include "btstack.h"
#include <cstdint>

namespace OHOS {
namespace bluetooth {
class A2dpProfileObserver;

enum A2dpMediaPayloadType : uint8_t {
    A2DP_SBC_PAYLOAD_TYPE = 0x60,
};

GAVDP_LOCAL int A2dpStackSrcInit(int maxConnectedDevices);

GAVDP_LOCAL void A2dpStackSrcCleanup();

GAVDP_LOCAL int A2dpStackSrcConnect(const BtAddr &addr);

GAVDP_LOCAL int A2dpStackSrcDisconnect(const BtAddr &addr);

GAVDP_LOCAL int A2dpStackSrcSetActive(const BtAddr &addr, bool isEmpty);

GAVDP_LOCAL int A2dpStackSrcConfigCodec(const BtAddr &addr, const A2dpSrcCodecInfo &info);

GAVDP_LOCAL int A2dpStackSrcFallbackToSbc(const BtAddr &addr);

GAVDP_LOCAL int A2dpStackSrcWriteFrame(const uint8_t *data, uint32_t size, uint32_t timeStamp);

GAVDP_LOCAL bool A2dpStackIsStreaming();

GAVDP_LOCAL uint16_t A2dpStackGetDelayValue();

GAVDP_LOCAL bool A2dpStackEnsureMasterRole(const BtAddr &addr);

GAVDP_LOCAL int A2dpStackSrcGetStreamCodecInfo(const BtAddr &addr, uint8_t *codecInfo, uint32_t len);

GAVDP_LOCAL int A2dpStackSrcGetMediaMtu(const BtAddr &addr);

GAVDP_LOCAL void A2dpStackSrcRegisterObserver(A2dpProfileObserver *observer);

GAVDP_LOCAL int A2dpStackSnkInit(int maxConnectedDevices);

GAVDP_LOCAL void A2dpStackSnkCleanup();

GAVDP_LOCAL int A2dpStackSnkConnect(const BtAddr &addr);

GAVDP_LOCAL int A2dpStackSnkDisconnect(const BtAddr &addr);

GAVDP_LOCAL int A2dpStackSnkSetActive(const BtAddr &addr, bool isEmpty);

GAVDP_LOCAL void A2dpStackSnkRegisterObserver(A2dpProfileObserver *observer);

typedef void (*A2dpStackSinkMediaCb)(uint16_t streamHandle, const uint8_t *data, uint32_t length,
                                     uint32_t timeStamp, uint8_t payloadType, void *context);
GAVDP_LOCAL void A2dpStackSnkSetMediaDataCallback(A2dpStackSinkMediaCb callback, void *context);
} // namespace bluetooth
} // namespace OHOS

#endif // GAVDP_A2DP_STACK_INTERFACE_H
