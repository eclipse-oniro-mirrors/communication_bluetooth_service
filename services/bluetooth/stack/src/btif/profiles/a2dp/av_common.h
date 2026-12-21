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

#ifndef BTSTACK_BTIF_PROFILES_A2DP_AV_COMMON_H
#define BTSTACK_BTIF_PROFILES_A2DP_AV_COMMON_H

#include <mutex>
#include <vector>

#include "btstack.h"
#include "hardware/bt_av.h"

namespace bluetooth {
namespace btif_av {

extern std::mutex g_lock;
extern std::mutex g_audioSharedMutex;

void RawToBtAddr(const RawAddress &in, BtAddr *out);
void BtAddrToRaw(const BtAddr &in, RawAddress *out);

btav_connection_state_t ToBtavConnState(int state);
btav_audio_state_t ToBtavAudioState(int state);

void ApplyCodecPriorities(const std::vector<btav_a2dp_codec_config_t> &codecPriorities, bool sourceRole);
void SetupCodecInjection(const std::vector<btav_a2dp_codec_config_t> &codecPriorities, bool sourceRole);
bt_status_t ApplySinkCodecPriorities(const std::vector<btav_a2dp_codec_config_t> &codecPriorities);

bool BtifAvIsSinkInited();
bool BtifAvIsSourceInited();

}  // namespace btif_av
}  // namespace bluetooth

#endif  // BTSTACK_BTIF_PROFILES_A2DP_AV_COMMON_H

