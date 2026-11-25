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

#ifndef GAVDP_A2DP_STACK_ENV_H
#define GAVDP_A2DP_STACK_ENV_H

#include "base_def.h"
#include "btstack.h"
#include "dispatcher.h"
#include <cstdint>
#include <functional>
#include <memory>

namespace OHOS {
namespace bluetooth {
class A2dpProfile;

enum A2dpStackPowerStatus {
    A2DP_POWER_STATUS_IDLE = 0,
    A2DP_POWER_STATUS_CONNECT_ON = 1,
    A2DP_POWER_STATUS_CONNECT_OFF = 2,
    A2DP_POWER_STATUS_BUSY = 3,
};

struct A2dpStackInject {
    std::function<bool(int codecIndex)> isCodecSupported{};
    std::function<int(int codecIndex)> getCodecPriority{};
    std::function<void(const BtAddr &addr, int state)> saveOptionalCodecState{};
    std::function<void(int status, const BtAddr &addr)> powerStatusChanged{};
    std::function<bool(const BtAddr &addr)> isRejectAvdtpReconfigure{};
    std::function<void()> streamingStarted{};
    std::function<void()> streamingStopped{};
    std::function<void(const BtAddr &addr)> notifyEncoder{};
    std::function<void(const BtAddr &addr)> notifyDecoder{};
    std::function<void(const BtAddr &addr)> notifyAudioConfigChanged{};
    std::function<void(uint64_t &sendDataSize, uint32_t &timeStamp)> getRenderPosition{};
    std::function<void(const BtAddr &addr)> releaseDataPath{};
};

GAVDP_LOCAL A2dpStackInject &A2dpStackGetInject();

GAVDP_LOCAL std::shared_ptr<utility::Dispatcher> A2dpStackGetDispatcher();

GAVDP_LOCAL void A2dpStackStartDispatcher(uint8_t role);

GAVDP_LOCAL void A2dpStackStopDispatcher(uint8_t role);

GAVDP_LOCAL A2dpProfile *GetProfileInstance(uint8_t role);
} // namespace bluetooth
} // namespace OHOS

#endif // GAVDP_A2DP_STACK_ENV_H
