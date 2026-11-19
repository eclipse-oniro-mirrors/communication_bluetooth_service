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

#ifndef HFP_ADDR_UTIL_H
#define HFP_ADDR_UTIL_H

#include <cstdint>
#include <string>

#include "btstack.h"

namespace OHOS {
namespace bluetooth {

// Shared formatting constants (used by both AG and HF side)
constexpr size_t HFP_ADDR_STR_LEN = 17;
constexpr size_t HFP_ADDR_BYTE_STRIDE = 3;
constexpr int HEX_RADIX = 16;
constexpr size_t HFP_ADDR_BYTE_COUNT = 6;
constexpr char HFP_ADDR_SEPARATOR = ':';

/**
 * @brief Convert BtAddr to lowercase colon-separated string.
 *
 * Implementation delegates to ::RawAddress::FromOctets() +
 * ::RawAddress::ToString() to guarantee identical byte-order and
 * formatting with the rest of the stack.
 */
std::string HfpAddrToStr(const BtAddr &addr);

/**
 * @brief Parse a colon-separated address string into BtAddr.
 *
 * Implementation delegates to ::RawAddress::FromString() to guarantee
 * identical byte-order and formatting with the rest of the stack.
 *
 * @param str  Length-17 "xx:xx:xx:xx:xx:xx", case-insensitive.
 * @param addr Output. Unchanged on failure.
 * @return true on success.
 */
bool HfpStrToAddr(const std::string &str, BtAddr &addr);

}  // namespace bluetooth
}  // namespace OHOS
#endif  // HFP_ADDR_UTIL_H
