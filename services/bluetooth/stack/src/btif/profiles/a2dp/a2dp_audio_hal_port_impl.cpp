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

#include "btif/profiles/a2dp/a2dp_audio_hal_port_impl.h"

#include <cstring>

#include "a2dp_stack_interface.h"
#include "log.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {
namespace {
class A2dpStackAudioHalPort final : public A2dpAudioHalPort {
public:
    int32_t WriteFrame(const uint8_t *data, uint32_t size, uint32_t timeStamp) override
    {
        return A2dpStackSrcWriteFrame(data, size, timeStamp);
    }

    int32_t GetMediaMtu(const A2dpHalAddr &addr) override
    {
        BtAddr btAddr = ToBtAddrFromHal(addr);
        return A2dpStackSrcGetMediaMtu(btAddr);
    }

    int32_t SetActivePeer(const A2dpHalAddr &addr, bool isEmpty) override
    {
        BtAddr btAddr = ToBtAddrFromHal(addr);
        return A2dpStackSrcSetActive(btAddr, isEmpty);
    }

    int32_t RequestSbcFallback(const A2dpHalAddr &addr) override
    {
        BtAddr btAddr = ToBtAddrFromHal(addr);
        return A2dpStackSrcFallbackToSbc(btAddr);
    }

    bool IsStreaming() override
    {
        return A2dpStackIsStreaming();
    }
};

A2dpStackAudioHalPort g_audioHalPort;
} // namespace

A2dpHalAddr ToA2dpHalAddr(const BtAddr &addr)
{
    A2dpHalAddr halAddr {};
    (void)memcpy_s(halAddr.addr, sizeof(halAddr.addr), addr.addr, sizeof(addr.addr));
    halAddr.type = addr.type;
    return halAddr;
}

A2dpHalCodecInfo ToA2dpHalCodecInfo(const A2dpSrcCodecInfo &info)
{
    A2dpHalCodecInfo halInfo {};
    halInfo.codecPriority = info.codecPriority;
    halInfo.codecType = info.codecType;
    halInfo.sampleRate = info.sampleRate;
    halInfo.bitsPerSample = info.bitsPerSample;
    halInfo.channelMode = info.channelMode;
    halInfo.codecSpecific1 = info.codecSpecific1;
    halInfo.codecSpecific2 = info.codecSpecific2;
    halInfo.codecSpecific3 = info.codecSpecific3;
    halInfo.codecSpecific4 = info.codecSpecific4;
    return halInfo;
}

BtAddr ToBtAddrFromHal(const A2dpHalAddr &addr)
{
    BtAddr btAddr {};
    (void)memcpy_s(btAddr.addr, sizeof(btAddr.addr), addr.addr, sizeof(addr.addr));
    btAddr.type = addr.type;
    return btAddr;
}

void A2dpAudioHalPortRegister()
{
    A2dpAudioHalPortRegistry::SetInstance(&g_audioHalPort);
    LOG_INFO("[BTIF][SRC] A2DP audio HAL port registered, port(%{public}p)", static_cast<void *>(&g_audioHalPort));
}

void A2dpAudioHalPortUnregister()
{
    A2dpAudioHalPortRegistry::SetInstance(nullptr);
    LOG_INFO("[BTIF][SRC] A2DP audio HAL port unregistered, HAL write path closed");
}
} // namespace bluetooth
} // namespace OHOS
