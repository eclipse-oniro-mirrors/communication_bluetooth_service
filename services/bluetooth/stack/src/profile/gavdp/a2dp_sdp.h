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

#ifndef A2DP_SDP_H
#define A2DP_SDP_H

#include "a2dp_def.h"
#include "base_def.h"
#include "btstack.h"
#include "sdp.h"
#include <cstdint>

namespace OHOS {
namespace bluetooth {
#define A2DP_SDP_ATTRIBUTE_NUM 3
class GAVDP_LOCAL A2dpSdpManager {
public:

    A2dpSdpManager() {};

    ~A2dpSdpManager() = default;

    void SetProfileRole(uint8_t role);

    int RegisterService();

    int UnregisterService(void);

    int FindSnkService(const BtAddr &addr, void *a2dpInstance,
                       void (*callback)(const BtAddr *addr, const SdpService *serviceArray, uint16_t serviceNum,
                                        void *context)) const;

private:
    uint8_t role_ = A2DP_ROLE_SOURCE;
    uint32_t sdpHandle_ = 0;
};
} // namespace bluetooth
} // namespace OHOS

#endif // A2DP_SDP_H
