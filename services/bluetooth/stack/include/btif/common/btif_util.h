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

#ifndef BTIF_COMMON_BTIF_UTIL_H
#define BTIF_COMMON_BTIF_UTIL_H

#include <string>

namespace bluetooth {
namespace btif {

// Shared with the bluetooth framework implementation: mask the middle bytes of
// a Bluetooth MAC address before logging.
std::string GetEncryptAddr(const std::string &addr);

// Masked address for logging. The returned buffer stays valid for a few calls
// on the same thread (four rotating slots cover a single log line).
const char *GetEncryptAddrCStr(const std::string &addr);

} // namespace btif
} // namespace bluetooth

#endif // BTIF_COMMON_BTIF_UTIL_H
