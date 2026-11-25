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

#ifndef BTSTACK_BTIF_PROFILES_A2DP_AV_H
#define BTSTACK_BTIF_PROFILES_A2DP_AV_H

#include <hardware/bt_av.h>

#include <cstddef>
#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif

const btav_source_interface_t *btif_av_get_source_interface(void);
const btav_sink_interface_t *btif_av_get_sink_interface(void);

bt_status_t btif_av_write_frame(const uint8_t *data, uint32_t size, uint32_t timeStamp);
bt_status_t btif_av_write_pcm(const uint8_t *pcm, uint32_t size, uint32_t timeStamp);

bt_status_t btif_av_set_sink_codec_priorities(const btav_a2dp_codec_config_t *configs, size_t count);

bool BtifAvIsStreaming(void);

uint16_t BtifAvGetDelayValue(void);

bt_status_t btif_av_sink_set_volume(uint8_t volume);

#ifdef __cplusplus
}
#endif

#endif // BTSTACK_BTIF_PROFILES_A2DP_AV_H
