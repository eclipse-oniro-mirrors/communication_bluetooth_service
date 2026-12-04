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

void CoreBleScanPolicy::SetDiscoveryParam(const Param &param)
{
    discovery_ = param;
}

CoreBleScanPolicy::OptimalParam CoreBleScanPolicy::GetOptimalParam() const
{
    bool hasGatt = (HasCaller(Caller::GATT) || HasCaller(Caller::FRAMEWORK)) && gatt_.valid;
    if (!hasGatt && !HasCaller(Caller::DISCOVERY)) {
        return { defaultInterval_, noCallerWindow_, true };
    }

    if (hasGatt) {
        /* A concurrent discovery session needs the scan responses, so the
         * duplicate filter stays off whenever the discovery caller is active. */
        bool filterDuplicates = gatt_.filterDuplicates && !HasCaller(Caller::DISCOVERY);
        return { gatt_.interval, std::min(gatt_.window, gatt_.interval), filterDuplicates };
    }
    /* Discovery-only: low-duty parameters, duplicate filtering off so the
     * scan responses survive for the ADV+SCAN_RSP merge. An invalid discovery
     * param (never set) falls back to the no-caller constants verbatim,
     * except the duplicate filter stays off - reopening it would starve the
     * SCAN_RSP merge the discovery-only contract exists for. */
    if (!discovery_.valid) {
        return { defaultInterval_, noCallerWindow_, false };
    }
    return { discovery_.interval, std::min(discovery_.window, discovery_.interval), false };
}

} // namespace btif
} // namespace bluetooth
