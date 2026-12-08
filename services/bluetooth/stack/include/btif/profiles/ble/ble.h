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

// The Controller silently drops an LE create while a link-layer job (an enabled
// advertising set, the tail of a scan window) still holds it: the command is
// answered as accepted and nothing is ever initiated. Take every enabled
// advertising set down before an on-demand create; the desired state is kept
// and restored on LE ACL disconnect, or after a fallback delay if the link
// never comes up so the device does not stay non-discoverable.
void BtifBleAdvertiserSuspendForConnect();
void BtifBleAdvertiserResumeAdvertising();
// The link came up: keep the suspended sets down while it is up and let the ACL
// disconnect callback reinstate them.
void BtifBleAdvertiserOnLeLinkUp();

#endif // BTIF_PROFILES_BLE_BLE_H
