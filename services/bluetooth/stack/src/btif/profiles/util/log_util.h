/**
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

#ifndef BT_PROFILES_UTIL_LOG_UTIL_H
#define BT_PROFILES_UTIL_LOG_UTIL_H

#include <string>

#include "btif/common/btif_util.h"
#include "btstack.h"
#include "log.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {

constexpr int LOG_UTIL_ADDRESS_LENGTH = 17;
constexpr int BT_ADDR_BYTE_0 = 0;
constexpr int BT_ADDR_BYTE_1 = 1;
constexpr int BT_ADDR_BYTE_2 = 2;
constexpr int BT_ADDR_BYTE_3 = 3;
constexpr int BT_ADDR_BYTE_4 = 4;
constexpr int BT_ADDR_BYTE_5 = 5;

inline std::string GetEncryptAddr(const std::string &addr)
{
    return ::bluetooth::btif::GetEncryptAddr(addr);
}

inline std::string BtAddrToString(const BtAddr &addr)
{
    char str[LOG_UTIL_ADDRESS_LENGTH + 1] = {0};
    int ret = snprintf_s(str, sizeof(str), sizeof(str), "%02X:%02X:%02X:%02X:%02X:%02X",
        addr.addr[BT_ADDR_BYTE_0], addr.addr[BT_ADDR_BYTE_1], addr.addr[BT_ADDR_BYTE_2],
        addr.addr[BT_ADDR_BYTE_3], addr.addr[BT_ADDR_BYTE_4], addr.addr[BT_ADDR_BYTE_5]);
    if (ret < 0) {
        HILOGE("BtAddrToString: snprintf_s failed, ret(%{public}d)", ret);
    }
    return std::string(str);
}

} // namespace bluetooth
} // namespace OHOS

#endif // BT_PROFILES_UTIL_LOG_UTIL_H
