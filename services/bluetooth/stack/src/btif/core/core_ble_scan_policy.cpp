/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "btif/core/core_ble_scan_policy.h"

#include <algorithm>

namespace bluetooth {
namespace btif {

CoreBleScanPolicy::CoreBleScanPolicy(uint16_t defaultInterval, uint16_t defaultWindow, uint16_t noCallerWindow)
    : defaultInterval_(defaultInterval), noCallerWindow_(noCallerWindow)
{
    gatt_ = { defaultInterval, defaultWindow, true, true };
}

void CoreBleScanPolicy::AddCaller(Caller caller)
{
    callers_ |= static_cast<uint8_t>(caller);
}

void CoreBleScanPolicy::RemoveCaller(Caller caller)
{
    callers_ &= ~static_cast<uint8_t>(caller);
}

bool CoreBleScanPolicy::HasCaller(Caller caller) const
{
    return (callers_ & static_cast<uint8_t>(caller)) != 0;
}

bool CoreBleScanPolicy::NeedScan() const
{
    return callers_ != 0;
}

uint8_t CoreBleScanPolicy::GetCallerMask() const
{
    return callers_;
}

void CoreBleScanPolicy::SetGattParam(const Param &param)
{
    gatt_ = param;
}

CoreBleScanPolicy::OptimalParam CoreBleScanPolicy::GetOptimalParam() const
{
    bool hasGatt = (HasCaller(Caller::GATT) || HasCaller(Caller::FRAMEWORK)) && gatt_.valid;
    if (!hasGatt) {
        return { defaultInterval_, noCallerWindow_, true };
    }

    uint16_t window = std::min(gatt_.window, gatt_.interval);
    return { gatt_.interval, window, gatt_.filterDuplicates };
}

} // namespace btif
} // namespace bluetooth
