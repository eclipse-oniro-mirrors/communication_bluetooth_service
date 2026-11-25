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

#ifndef BTSTACK_PROFILE_AVRCP_AVRCP_TG_SDP_H
#define BTSTACK_PROFILE_AVRCP_AVRCP_TG_SDP_H

#include <cstdint>

namespace bluetooth {
namespace avrcp {
namespace tg {
int RegisterServiceSecurity(void);
void UnregisterServiceSecurity(void);

int RegisterTgSdpRecord(uint32_t features, uint16_t imagePsm);
void UnregisterTgSdpRecord(void);
}  // namespace tg
}  // namespace avrcp
}  // namespace bluetooth

#endif  // BTSTACK_PROFILE_AVRCP_AVRCP_TG_SDP_H
