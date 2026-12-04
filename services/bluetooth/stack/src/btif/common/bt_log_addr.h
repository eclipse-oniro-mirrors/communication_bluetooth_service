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

#ifndef BTIF_COMMON_BT_LOG_ADDR_H
#define BTIF_COMMON_BT_LOG_ADDR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Anonymized Bluetooth address for logs: the leading two and the trailing
 * octet stay visible, the middle three are masked (same masking rule as the
 * service-layer anonymizer). A BT address must not be logged in plaintext. */
#define BT_LOG_ADDR_STR_LEN 18
#define BT_ADDR_OCTET_COUNT 6
/* Colon-separated octet string "XX:XX:XX:XX:XX:XX": slots 2-4 (string
 * positions 6..13, 0-based) are the masked middle. */
#define BT_LOG_ADDR_MASKED_FIRST 6
#define BT_LOG_ADDR_MASKED_LAST 13
/* Slot geometry: one slot is two hex/star chars plus a separator, so adjacent
 * slots start three string positions apart. Slots are walked in reverse octet
 * order; the leading two and the trailing slot stay visible. */
#define BT_LOG_ADDR_OCTET_STRIDE 3
#define BT_LOG_ADDR_MASKED_FIRST_SLOT 2
#define BT_LOG_ADDR_MASKED_LAST_SLOT 4
/* One hex character encodes one 4-bit nibble of the octet. */
#define BT_LOG_ADDR_NIBBLE_SHIFT 4

/* Formats the masked "XX:XX:**:**:**:XX" form into a caller-provided buffer;
 * the buffer is per-call, so the helper is thread-safe by construction.
 * Hand-built from a hex lookup table: no formatted-print function, so no
 * format-string risk in the anonymizer itself. */
static inline void BtLogAnonAddrFormat(char out[BT_LOG_ADDR_STR_LEN], const uint8_t addr[BT_ADDR_OCTET_COUNT])
{
    static const char kHexUpper[] = "0123456789ABCDEF";
    for (size_t i = 0; i < BT_ADDR_OCTET_COUNT; ++i) {
        const uint8_t octet = addr[BT_ADDR_OCTET_COUNT - 1 - i];
        const bool masked = (i >= BT_LOG_ADDR_MASKED_FIRST_SLOT) && (i <= BT_LOG_ADDR_MASKED_LAST_SLOT);
        char *pos = out + i * BT_LOG_ADDR_OCTET_STRIDE;
        *pos++ = masked ? '*' : kHexUpper[(octet >> BT_LOG_ADDR_NIBBLE_SHIFT) & 0x0F];
        *pos++ = masked ? '*' : kHexUpper[octet & 0x0F];
        *pos = (i < BT_ADDR_OCTET_COUNT - 1) ? ':' : '\0';
    }
}

#ifdef __cplusplus
#include <string>

/* Mask a "XX:XX:XX:XX:XX:XX" address string the same way; passthrough for any
 * other shape so a malformed string is logged as-is instead of crashing.
 * Global scope (like the C helper above): callers live both inside and
 * outside namespace OHOS::bluetooth. */
static inline std::string BtLogAnonAddr(const std::string &addr)
{
    static const char kMasked[] = "**:**:**:**:**:**";
    std::string out = addr;
    if (out.size() == (sizeof(kMasked) - 1)) {
        for (size_t i = BT_LOG_ADDR_MASKED_FIRST; i <= BT_LOG_ADDR_MASKED_LAST; ++i) {
            out[i] = kMasked[i];
        }
    }
    return out;
}
#endif

#endif  // BTIF_COMMON_BT_LOG_ADDR_H
