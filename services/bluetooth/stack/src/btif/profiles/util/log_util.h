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

#include "btif/common/btif_util.h"

namespace OHOS {
namespace bluetooth {

inline std::string GetEncryptAddr(const std::string &addr)
{
    return ::bluetooth::btif::GetEncryptAddr(addr);
}

} // namespace bluetooth
} // namespace OHOS

#endif // BT_PROFILES_UTIL_LOG_UTIL_H
