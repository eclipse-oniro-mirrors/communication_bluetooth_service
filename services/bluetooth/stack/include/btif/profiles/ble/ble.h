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

#ifndef BTIF_PROFILES_BLE_BLE_H
#define BTIF_PROFILES_BLE_BLE_H

#include <cstdint>
#include <string>
#include "types/raw_address.h"

#include "hardware/bluetooth.h"
#include "hardware/ble_advertiser.h"


BleAdvertiserInterface *BtifGetBleAdvertiserInstance();

/* Advertising SID is a 4-bit subfield (0-15, gap_le_if.h GapLeExAdvParam.advSid):
 * clamp instead of failing so a misranged request degrades to the in-range value. */
constexpr uint8_t BLE_ADVERTISING_SID_MAX = 0x0F;
inline uint8_t BleAdvertiserClampAdvertisingSid(uint8_t sid)
{
    return (sid > BLE_ADVERTISING_SID_MAX) ? BLE_ADVERTISING_SID_MAX : sid;
}

/* S25 conservative tier: per-advertising-set Advertising SID pass-through channel.
 * The framework AdvertiseParameters carries no SID field yet, so the stack records
 * it per set until the contract tier lands; the default 0 keeps the historical
 * behavior, and an unknown advertiserId is rejected. Returns bt_status_t. */
int BtifBleAdvertiserSetAdvertisingSid(uint8_t advertiserId, uint8_t advertisingSid);

#endif // BTIF_PROFILES_BLE_BLE_H
