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

#include "a2dp_audio_callback_impl.h"

#include "a2dp_audio_hdi_client.h"
#include "a2dp_audio_hal_types.h"

namespace OHOS {
namespace bluetooth {
int32_t A2dpAudioCallbackImpl::StartRender()
{
    A2dpHalLogInfo("[A2dpAudioCb] StartRender");
    int32_t ret = A2dpAudioHdiClient::GetInstance().OnStartRender();
    return ret;
}

int32_t A2dpAudioCallbackImpl::SuspendRender()
{
    A2dpHalLogInfo("[A2dpAudioCb] SuspendRender");
    int32_t ret = A2dpAudioHdiClient::GetInstance().OnSuspendRender();
    return ret;
}

int32_t A2dpAudioCallbackImpl::StopRender()
{
    A2dpHalLogInfo("[A2dpAudioCb] StopRender");
    int32_t ret = A2dpAudioHdiClient::GetInstance().OnStopRender();
    return ret;
}

int32_t A2dpAudioCallbackImpl::ChangeCodec(const HDI::Bluetooth::A2dp::V2_0::CodecParam &codecParam)
{
    A2dpHalLogInfo("[A2dpAudioCb] ChangeCodec sampleRate(%{public}u) bits(%{public}u) channelMode(%{public}u)",
        static_cast<unsigned>(codecParam.sampleRate), static_cast<unsigned>(codecParam.bitsPerSample),
        static_cast<unsigned>(codecParam.channelMode));
    return A2dpAudioHdiClient::GetInstance().OnChangeCodec(codecParam);
}

int32_t A2dpAudioCallbackImpl::GetRenderPosition(uint64_t &latencyNs, uint64_t &frames,
                                                 HDI::Bluetooth::A2dp::V2_0::BluetoothTimeStamp &time)
{
    return A2dpAudioHdiClient::GetInstance().OnGetRenderPosition(latencyNs, frames, time);
}
} // namespace bluetooth
} // namespace OHOS
