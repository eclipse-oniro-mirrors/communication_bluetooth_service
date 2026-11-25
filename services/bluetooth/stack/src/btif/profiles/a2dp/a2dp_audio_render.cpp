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

#include "a2dp_audio_render_interface.h"

#include <mutex>
#include <utility>

namespace OHOS {
namespace bluetooth {
std::shared_ptr<IA2dpAudioRender> IA2dpAudioRender::g_instance = nullptr;
std::mutex IA2dpAudioRender::g_mutex;

void IA2dpAudioRender::SetInstance(std::shared_ptr<IA2dpAudioRender> instance)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_instance = std::move(instance);
}

std::shared_ptr<IA2dpAudioRender> IA2dpAudioRender::GetInstance()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_instance;
}
} // namespace bluetooth
} // namespace OHOS

extern "C" void A2dpAudioRenderSetInstance(std::shared_ptr<OHOS::bluetooth::IA2dpAudioRender> instance)
{
    OHOS::bluetooth::IA2dpAudioRender::SetInstance(std::move(instance));
}
