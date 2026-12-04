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

#ifndef BTIF_PROFILES_SDP_SDP_H
#define BTIF_PROFILES_SDP_SDP_H

#include <cstdint>
#include "types/raw_address.h"

#include "hardware/bluetooth.h"
#include "hardware/bt_sdp.h"

namespace bluetooth {
namespace btif {
namespace sdp {

/* 按记录类型推导服务类 UUID（16 bit）。单测用它校验类型与编号的对应关系。 */
bool GetClassIdForType(bluetooth_sdp_types type, uint16_t &uuid16);

}  // namespace sdp
}  // namespace btif
}  // namespace bluetooth

#endif // BTIF_PROFILES_SDP_SDP_H
