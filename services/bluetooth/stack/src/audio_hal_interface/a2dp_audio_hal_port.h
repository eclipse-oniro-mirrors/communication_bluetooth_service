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

#ifndef BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AUDIO_HAL_PORT_H
#define BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AUDIO_HAL_PORT_H

#include <cstdint>

#include "a2dp_audio_hal_types.h"

namespace OHOS {
namespace bluetooth {

class A2dpAudioHalPort {
public:
    A2dpAudioHalPort() = default;
    virtual ~A2dpAudioHalPort() = default;

    virtual int32_t WriteFrame(const uint8_t *data, uint32_t size, uint32_t timeStamp) = 0;

    virtual int32_t GetMediaMtu(const A2dpHalAddr &addr) = 0;

    virtual int32_t SetActivePeer(const A2dpHalAddr &addr, bool isEmpty) = 0;

    virtual int32_t RequestSbcFallback(const A2dpHalAddr &addr) = 0;

    virtual bool IsStreaming()
    {
        return true;
    }
};

class A2dpAudioHalPortRegistry final {
public:
    static void SetInstance(A2dpAudioHalPort *port);
    static A2dpAudioHalPort *GetInstance();

private:
    A2dpAudioHalPortRegistry() = delete;
    ~A2dpAudioHalPortRegistry() = delete;
};

} // namespace bluetooth
} // namespace OHOS

#endif
