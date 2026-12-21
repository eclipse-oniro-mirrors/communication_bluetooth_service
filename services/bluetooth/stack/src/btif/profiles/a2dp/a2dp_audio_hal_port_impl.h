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

#ifndef BTSTACK_BTIF_PROFILES_A2DP_A2DP_AUDIO_HAL_PORT_IMPL_H
#define BTSTACK_BTIF_PROFILES_A2DP_A2DP_AUDIO_HAL_PORT_IMPL_H

#include "a2dp_audio_hal_port.h"
#include "a2dp_codec_status.h"
#include "btstack.h"

namespace OHOS {
namespace bluetooth {

void A2dpAudioHalPortRegister();

void A2dpAudioHalPortUnregister();

A2dpHalAddr ToA2dpHalAddr(const BtAddr &addr);

A2dpHalCodecInfo ToA2dpHalCodecInfo(const A2dpSrcCodecInfo &info);

BtAddr ToBtAddrFromHal(const A2dpHalAddr &addr);

} // namespace bluetooth
} // namespace OHOS

#endif // BTSTACK_BTIF_PROFILES_A2DP_A2DP_AUDIO_HAL_PORT_IMPL_H
