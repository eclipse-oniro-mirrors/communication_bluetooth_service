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

#ifndef LOG_TAG
#define LOG_TAG "av_common"
#endif

#include "btif/profiles/a2dp/av_common.h"

#include <map>
#include <mutex>
#include <vector>

#include "log.h"
#include "securec.h"

#include "a2dp_codec_status.h"
#include "a2dp_def.h"
#include "a2dp_stack_env.h"
#include "bt_def.h"

namespace bluetooth {
namespace btif_av {
namespace {

using OHOS::bluetooth::A2dpStackGetInject;

constexpr int CODEC_PRIORITY_RANK_HIGHEST = 2;
constexpr int CODEC_PRIORITY_RANK_NORMAL = 1;
constexpr int CODEC_PRIORITY_RANK_DISABLED = -2;

std::mutex &CodecPriorityMapMutex()
{
    static std::mutex mtx;
    return mtx;
}

std::map<int, int> &CodecPriorityMap()
{
    static std::map<int, int> priorities;
    return priorities;
}
}  // namespace

std::mutex g_lock;
std::mutex g_audioSharedMutex;

void RawToBtAddr(const RawAddress &in, BtAddr *out)
{
    if (out == nullptr) {
        return;
    }
    if (memcpy_s(out->addr, sizeof(out->addr), in.address, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("[btif_av] RawToBtAddr: memcpy_s failed");
        return;
    }
    out->type = BT_PUBLIC_DEVICE_ADDRESS;
}

void BtAddrToRaw(const BtAddr &in, RawAddress *out)
{
    if (out == nullptr) {
        return;
    }
    if (memcpy_s(out->address, sizeof(out->address), in.addr, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("[btif_av] BtAddrToRaw: memcpy_s failed");
        return;
    }
}

btav_connection_state_t ToBtavConnState(int state)
{
    switch (state) {
        case OHOS::bluetooth::STREAM_CONNECTING:
            return BTAV_CONNECTION_STATE_CONNECTING;
        case OHOS::bluetooth::STREAM_CONNECT:
            return BTAV_CONNECTION_STATE_CONNECTED;
        case OHOS::bluetooth::STREAM_DISCONNECTING:
            return BTAV_CONNECTION_STATE_DISCONNECTING;
        default:
            return BTAV_CONNECTION_STATE_DISCONNECTED;
    }
}

btav_audio_state_t ToBtavAudioState(int state)
{
    return (state == OHOS::bluetooth::A2DP_IS_PLAYING) ? BTAV_AUDIO_STATE_STARTED : BTAV_AUDIO_STATE_STOPPED;
}

void InstallCodecInjection()
{
    auto &inject = A2dpStackGetInject();
    inject.isCodecSupported = [](int codecIndex) {
        std::lock_guard<std::mutex> lock(CodecPriorityMapMutex());
        const auto &priorities = CodecPriorityMap();
        auto it = priorities.find(codecIndex);
        if (it == priorities.end()) {
            return true;
        }
        return it->second >= 0;
    };
    inject.getCodecPriority = [](int codecIndex) -> int {
        std::lock_guard<std::mutex> lock(CodecPriorityMapMutex());
        const auto &priorities = CodecPriorityMap();
        auto it = priorities.find(codecIndex);
        if (it == priorities.end()) {
            return -1;
        }
        return it->second;
    };
}

void ApplyCodecPriorities(const std::vector<btav_a2dp_codec_config_t> &codecPriorities, bool sourceRole)
{
    auto &priorities = CodecPriorityMap();
    std::lock_guard<std::mutex> lock(CodecPriorityMapMutex());
    for (const auto &cfg : codecPriorities) {
        int index = -1;
        if (cfg.codec_type == BTAV_A2DP_CODEC_INDEX_SOURCE_SBC) {
            index = A2DP_SOURCE_CODEC_INDEX_SBC;
        } else if (cfg.codec_type == BTAV_A2DP_CODEC_INDEX_SOURCE_AAC) {
            index = A2DP_SOURCE_CODEC_INDEX_AAC;
        } else if (cfg.codec_type == BTAV_A2DP_CODEC_INDEX_SINK_SBC) {
            index = A2DP_SINK_CODEC_INDEX_SBC;
        } else if (cfg.codec_type == BTAV_A2DP_CODEC_INDEX_SINK_AAC) {
            index = A2DP_SINK_CODEC_INDEX_AAC;
        }
        if (index < 0) {
            continue;
        }
        const bool isSourceIndex =
            (index == A2DP_SOURCE_CODEC_INDEX_SBC || index == A2DP_SOURCE_CODEC_INDEX_AAC);
        if (isSourceIndex != sourceRole) {
            LOG_WARN("[btif_av] %{public}s: skip codec index(%{public}d) for wrong role, sourceRole(%{public}d)",
                __func__, index, static_cast<int32_t>(sourceRole));
            continue;
        }
        if (cfg.codec_priority == BTAV_A2DP_CODEC_PRIORITY_DISABLED) {
            priorities[index] = CODEC_PRIORITY_RANK_DISABLED;
        } else {
            priorities[index] = (cfg.codec_priority == BTAV_A2DP_CODEC_PRIORITY_HIGHEST)
            ? CODEC_PRIORITY_RANK_HIGHEST : CODEC_PRIORITY_RANK_NORMAL;
        }
    }
    InstallCodecInjection();
}

void SetupCodecInjection(const std::vector<btav_a2dp_codec_config_t> &codecPriorities, bool sourceRole)
{
    ApplyCodecPriorities(codecPriorities, sourceRole);
}

bt_status_t ApplySinkCodecPriorities(const std::vector<btav_a2dp_codec_config_t> &codecPriorities)
{
    ApplyCodecPriorities(codecPriorities, false);
    LOG_INFO("[btif_av] sink codec priorities applied, entries(%{public}zu)", codecPriorities.size());
    return BT_STATUS_SUCCESS;
}
}  // namespace btif_av
}  // namespace bluetooth
