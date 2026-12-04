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

#ifndef BTIF_CORE_CORE_UTIL_H
#define BTIF_CORE_CORE_UTIL_H

#include <string>

#include "btm.h"
#include "btstack.h"
#include "gap_if.h"
#include "hardware/bluetooth.h"

// Shared address helpers used by the core units.
class CoreUtil final {
public:
    static BtAddr ToBtAddr(const RawAddress &address);
    static RawAddress ToRawAddress(const BtAddr &address);
    static std::string AddressKey(const RawAddress &address);
};

void CoreBootstrapNotifyDiscoveryState(bt_discovery_state_t state);

/* Local adapter name (persisted by the adapter state).
 * The GATT server uses it to build the default GAP Device Name attribute.
 * CoreGetLocalDeviceName() keeps the historical const char* ABI; callers that
 * need a stable snapshot should use CoreGetLocalDeviceNameCopy(). */
/* Snapshot semantics: the thread_local cache is filled on FIRST call and never
 * refreshed, so a rename on the same thread is not observed here. In-repo has
 * zero callers of this ABI (GATT uses the Copy variant); a future caller that
 * needs the live name must use CoreGetLocalDeviceNameCopy(). */
const char *CoreGetLocalDeviceName();
std::string CoreGetLocalDeviceNameCopy();

#endif // BTIF_CORE_CORE_UTIL_H
