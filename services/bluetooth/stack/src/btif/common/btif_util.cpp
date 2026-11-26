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

#include "btif/common/btif_util.h"

#include <array>
#include <cstddef>
#include <string>

#if defined(IOS_PLATFORM)
#include <regex>
#endif

#include "log.h"

namespace bluetooth {
namespace btif {
namespace {

constexpr int K_ADDRESS_LENGTH = 17;
constexpr int K_START_POS = 6;
constexpr int K_END_POS = 13;
constexpr char K_MASKED_ADDRESS[] = "**:**:**:**:**:**";
constexpr char K_INVALID_ADDRESS_LOG[] = "addr is invalid.";
#if defined(IOS_PLATFORM)
constexpr int K_START_POS_IOS_PLATFORM = 9;
constexpr int K_END_POS_IOS_PLATFORM = 22;
constexpr char K_DEVICE_ID_REGEX_PATTERN[] =
    "^[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}$";
constexpr char K_IOS_MASKED_ADDRESS[] = "********-****-****-****-************";
#endif

} // namespace

std::string GetEncryptAddr(const std::string &addr)
{
#if defined(IOS_PLATFORM)
    const std::regex deviceIdRegex(K_DEVICE_ID_REGEX_PATTERN);
    if (!std::regex_match(addr, deviceIdRegex)) {
        return std::string("");
    }
    std::string tmp(K_IOS_MASKED_ADDRESS);
    std::string out = addr;
    for (int i = K_START_POS_IOS_PLATFORM; i <= K_END_POS_IOS_PLATFORM; i++) {
        out[i] = tmp[i];
    }
    return out;
#else
    if (addr.empty() || addr.length() != K_ADDRESS_LENGTH) {
        HILOGD("%{public}s", K_INVALID_ADDRESS_LOG);
        return std::string("");
    }
    std::string tmp(K_MASKED_ADDRESS);
    std::string out = addr;
    // 00:01:**:**:**:05
    for (int i = K_START_POS; i <= K_END_POS; i++) {
        out[i] = tmp[i];
    }
    return out;
#endif
}

const char *GetEncryptAddrCStr(const std::string &addr)
{
    constexpr size_t kMaskedSlots = 4;
    static thread_local std::array<std::string, kMaskedSlots> slots;
    static thread_local size_t index = 0;
    std::string &slot = slots[index];
    index = (index + 1) % kMaskedSlots;
    slot = GetEncryptAddr(addr);
    return slot.c_str();
}

} // namespace btif
} // namespace bluetooth
