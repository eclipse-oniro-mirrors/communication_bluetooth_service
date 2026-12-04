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

#ifndef CORE_BLE_ADV_PARSE_H
#define CORE_BLE_ADV_PARSE_H

#include <stdint.h>

/* Single AD (advertising data) structure walker shared by every AD parser in
 * the core layer. Keeping the AD type values and the HID identifiers in one
 * place keeps "is this a HID peripheral" and "which class does this synthesize
 * to" from drifting apart. */

/* Assigned Numbers, AD types. */
constexpr uint8_t BT_AD_TYPE_UUID16_INCOMPLETE = 0x02;
constexpr uint8_t BT_AD_TYPE_UUID16_COMPLETE = 0x03;
constexpr uint8_t BT_AD_TYPE_LOCAL_NAME_SHORTENED = 0x08;
constexpr uint8_t BT_AD_TYPE_LOCAL_NAME_COMPLETE = 0x09;
constexpr uint8_t BT_AD_TYPE_APPEARANCE = 0x19;

/* Vol 3 Part C §12.2: the Appearance characteristic value is 2 octets. */
constexpr uint8_t BT_APPEARANCE_VALUE_LEN = 2;
/* Core Specification Supplement, Part A, 1.12: Appearance category is [15:6],
 * and 0x00F (0x03C0..0x03FF) is "Human Interface Device". Only 0x03C0..0x03CA
 * carry a defined subcategory; the rest of the category is reserved. */
constexpr uint16_t BT_APPEARANCE_CATEGORY_MASK = 0xFFC0;
constexpr uint16_t BT_APPEARANCE_HID_CATEGORY = 0x03C0;

/* Assigned Numbers: Human Interface Device service. */
constexpr uint16_t BT_UUID_HID = 0x1812;

/* One AD structure: type plus the value octets that follow it. */
struct BtAdField {
    uint8_t type;
    const uint8_t *value;
    uint8_t valueLen;
};

/* Parse the AD structure at pos. False means the walk is over (zero length
 * octet or a structure that runs past the payload = truncated report). */
inline bool BtAdFieldParse(const uint8_t *data, uint8_t dataLen, uint16_t pos, BtAdField *field,
    uint16_t *nextPos)
{
    const uint8_t len = data[pos];
    if (len == 0 || static_cast<uint16_t>(pos) + 1u + len > dataLen) {
        return false;
    }
    *field = {data[pos + 1], &data[pos + 2], static_cast<uint8_t>(len - 1)};
    *nextPos = static_cast<uint16_t>(pos + len + 1);
    return true;
}

/* Walk the AD structures of one payload. A zero length octet terminates the
 * list; so does a structure whose length runs past the payload (truncated
 * report). cb returns false to stop the walk early. */
template <typename Cb>
inline void BtAdForEachField(const uint8_t *data, uint8_t dataLen, Cb cb)
{
    if (data == nullptr) {
        return;
    }
    uint16_t pos = 0;
    BtAdField field = {};
    while (static_cast<uint16_t>(pos + 1u) < dataLen && BtAdFieldParse(data, dataLen, pos, &field, &pos)) {
        if (!cb(field)) {
            return;
        }
    }
}

#endif /* CORE_BLE_ADV_PARSE_H */
