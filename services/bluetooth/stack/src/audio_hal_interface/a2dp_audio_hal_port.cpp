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

#include "a2dp_audio_hal_port.h"

#include <atomic>

namespace OHOS {
namespace bluetooth {
namespace {
std::atomic<A2dpAudioHalPort *> g_halPort {nullptr};
} // namespace

void A2dpAudioHalPortRegistry::SetInstance(A2dpAudioHalPort *port)
{
    g_halPort.store(port, std::memory_order_release);
}

A2dpAudioHalPort *A2dpAudioHalPortRegistry::GetInstance()
{
    return g_halPort.load(std::memory_order_acquire);
}
} // namespace bluetooth
} // namespace OHOS
