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

#ifndef BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AUDIO_CALLBACK_IMPL_H
#define BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AUDIO_CALLBACK_IMPL_H

#include "bluetooth/a2dp/v2_0/ibluetooth_audio_callback.h"

namespace OHOS {
namespace bluetooth {
class A2dpAudioCallbackImpl : public HDI::Bluetooth::A2dp::V2_0::IBluetoothAudioCallback {
public:
    A2dpAudioCallbackImpl() = default;
    ~A2dpAudioCallbackImpl() override = default;

    int32_t StartRender() override;
    int32_t SuspendRender() override;
    int32_t StopRender() override;
    int32_t ChangeCodec(const HDI::Bluetooth::A2dp::V2_0::CodecParam &codecParam) override;
    int32_t GetRenderPosition(uint64_t &latencyNs, uint64_t &frames,
                              HDI::Bluetooth::A2dp::V2_0::BluetoothTimeStamp &time) override;
};
} // namespace bluetooth
} // namespace OHOS

#endif // BTSTACK_AUDIO_HAL_INTERFACE_A2DP_AUDIO_CALLBACK_IMPL_H
