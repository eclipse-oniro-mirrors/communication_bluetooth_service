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

#ifndef BTIF_PROFILES_HID_HID_COMMON_H
#define BTIF_PROFILES_HID_HID_COMMON_H

#include <cstdint>
#include <string>

#include "btstack.h"
#include "types/raw_address.h"

namespace OHOS {
namespace bluetooth {

/* HID profile PSM values (Bluetooth Assigned Numbers). */
constexpr uint16_t HID_CONTROL_PSM = 0x0011;
constexpr uint16_t HID_INTERRUPT_PSM = 0x0013;
constexpr uint16_t HID_DEV_CONTROL_PSM = HID_CONTROL_PSM;
constexpr uint16_t HID_DEV_INTERRUPT_PSM = HID_INTERRUPT_PSM;

/* "AA:BB:CC:DD:EE:FF" plus the terminator. */
constexpr size_t BT_ADDR_STR_BUF_LEN = 18;

/* Return codes shared by the HID Host/Device helpers. */
constexpr int HID_HOST_SUCCESS = 0;
constexpr int HID_HOST_FAILURE = 1;

/* HID device subclass (SDP attribute 0x0202, top two bits). */
constexpr uint8_t HID_DEV_SUBCLASS_KEYBOARD = 0x40;
constexpr uint8_t HID_DEV_SUBCLASS_POINTING = 0x80;
constexpr uint8_t HID_DEV_SUBCLASS_COMBO = 0xC0;

/* Convert a RawAddress into a BtAddr; the default type is public. */
void RawToBtAddr(const RawAddress &in, BtAddr *out);
/* Convert RawAddress to BtAddr with an explicit address type. */
void RawToBtAddr(const RawAddress &in, BtAddr *out, uint8_t addrType);

/* Convert a BtAddr into a RawAddress; returns an empty address on failure. */
RawAddress BtAddrToRaw(const BtAddr &in);

/* Convert a BtAddr into a RawAddress; leaves out untouched on failure. */
void BtAddrToRaw(const BtAddr &in, RawAddress *out);

/* Format a RawAddress as "AA:BB:CC:DD:EE:FF"; empty string on conversion failure. */
std::string RawToAddrString(const RawAddress &in);

}  // namespace bluetooth
}  // namespace OHOS

#endif  // BTIF_PROFILES_HID_HID_COMMON_H
