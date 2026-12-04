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

#include "btif/core/core_ble_adv_cod.h"

#include "btif/core/core_ble_adv_parse.h"

namespace {
/* Assigned Numbers, Class of Device: major "Peripheral" (0x05) with the minor
 * class of the matching appearance subcategory. */
constexpr uint32_t COD_PERIPHERAL_UNCATEGORIZED = 0x0500;
constexpr uint32_t COD_PERIPHERAL_JOYSTICK = 0x0504;
constexpr uint32_t COD_PERIPHERAL_GAMEPAD = 0x0508;
constexpr uint32_t COD_PERIPHERAL_KEYBOARD = 0x0540;
constexpr uint32_t COD_PERIPHERAL_POINTING_DEVICE = 0x0580;

/* AD field value widths (Assigned Numbers / Vol 3 Part C §12.2). */
constexpr uint8_t UUID16_BYTE_LEN = 2;
constexpr uint8_t OCTET_BIT_WIDTH = 8;

/* What the payload says about the peer being a HID peripheral. */
struct HidAdFacts {
    bool hasAppearance = false;
    uint16_t appearance = 0;
    bool hasHidUuid = false;
};

/* True when the AD field lists the HID service UUID (16-bit entries). */
bool ContainsHidUuid16(const BtAdField &field)
{
    for (uint8_t i = 0; static_cast<uint8_t>(i + 1) < field.valueLen;
        i = static_cast<uint8_t>(i + UUID16_BYTE_LEN)) {
        const uint16_t uuid =
            static_cast<uint16_t>(field.value[i] | (field.value[i + 1] << OCTET_BIT_WIDTH));
        if (uuid == BT_UUID_HID) {
            return true;
        }
    }
    return false;
}

/* One pass over the AD structures: the first well-formed Appearance and the
 * presence of the HID service UUID. Both live behind the same constants so the
 * "is HID" and "which class" decisions cannot drift apart.
 *
 * An Appearance counts only when its value is exactly the 2 octets Vol 3 Part C
 * section 12.2 mandates ("The Appearance characteristic value shall be 2
 * octets"), so the synthesized class is never derived from a malformed value.
 * The lenient "is this a HID peripheral" probe on the report path stays
 * valueLen >= 2 on purpose: it only needs to avoid missing a peer. */
void CollectHidAdFacts(const uint8_t *data, uint8_t dataLen, HidAdFacts &facts)
{
    BtAdForEachField(data, dataLen, [&facts](const BtAdField &field) {
        if (!facts.hasAppearance && field.type == BT_AD_TYPE_APPEARANCE &&
            field.valueLen == BT_APPEARANCE_VALUE_LEN) {
            facts.appearance =
                static_cast<uint16_t>(field.value[0] | (field.value[1] << OCTET_BIT_WIDTH));
            facts.hasAppearance = true;
            return !facts.hasHidUuid;
        }
        if (!facts.hasHidUuid && (field.type == BT_AD_TYPE_UUID16_INCOMPLETE ||
            field.type == BT_AD_TYPE_UUID16_COMPLETE)) {
            facts.hasHidUuid = ContainsHidUuid16(field);
            return !facts.hasAppearance;
        }
        return true;
    });
}

uint32_t HidCodFromAppearance(uint16_t appearance)
{
    switch (appearance) {
        case 0x03C1:
            return COD_PERIPHERAL_KEYBOARD;
        case 0x03C2:
            return COD_PERIPHERAL_POINTING_DEVICE;
        case 0x03C3:
            return COD_PERIPHERAL_JOYSTICK;
        case 0x03C4:
            return COD_PERIPHERAL_GAMEPAD;
        default:
            break;
    }
    if ((appearance & BT_APPEARANCE_CATEGORY_MASK) == BT_APPEARANCE_HID_CATEGORY) {
        return COD_PERIPHERAL_UNCATEGORIZED;
    }
    return 0;
}
} // namespace

uint32_t SynthesizeHidCod(const uint8_t *data, uint8_t dataLen)
{
    /* Vol 3 Part C §3.2.4,3: the UI-level representation of CoD is
     * implementation specific. Fixed lookup order: mapped Appearance -> table
     * value; Appearance present but unmapped -> 0 without the UUID fallback;
     * no Appearance -> 0x1812 -> generic HID; neither -> 0. */
    HidAdFacts facts;
    CollectHidAdFacts(data, dataLen, facts);
    if (facts.hasAppearance) {
        return HidCodFromAppearance(facts.appearance);
    }
    if (facts.hasHidUuid) {
        return COD_PERIPHERAL_UNCATEGORIZED; /* HID over LE: peripheral major, no minor */
    }
    return 0;
}
