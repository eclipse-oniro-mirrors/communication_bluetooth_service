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

#ifndef CORE_BLE_ADV_CACHE_H
#define CORE_BLE_ADV_CACHE_H

#include <stdint.h>

#include <vector>

/* Per-peer cache of the LE advertising payload, merged with the scan response:
 * a non-scan-response report replaces the cached payload, a scan response
 * appends to it, and the AD parsers then run on the merged buffer.
 *
 * The scan result sink is invoked once per PDU. A scannable advertiser reports
 * its payload in ADV_IND and its Local Name in the scan response, so a HID
 * peripheral that splits the two is otherwise parsed from the scan response
 * alone: the name is there, the Appearance (0x19) and the HID UUID (0x1812)
 * are not, and its synthesized class collapses to "unknown".
 *
 * Two behaviours are fixed here on purpose:
 * - The trailing zero padding ("non-significant part", Vol 3 Part C section
 *   11) of every payload is trimmed before caching; without that, appending
 *   the scan response would bury it behind padding that ends the AD list
 *   early.
 * - The cache is keyed on (address type, address): the same 48-bit address
 *   carried with another address type is a different peer.
 *
 * One behaviour is deliberately forgiving: a scannable peer that never answers
 * SCAN_REQ is reported from its advertising report after
 * ADV_CACHE_ADV_WAIT_MAX reports instead of never being reported at all.
 */
typedef enum {
    /* The merged payload is ready in out; the per-peer entry has been released. */
    CORE_ADV_CACHE_READY = 0,
    /* Scan response without a matching advertising report (or an empty payload):
     * the caller must not report this PDU. */
    CORE_ADV_CACHE_DROP = 1,
    /* Scannable advertising report cached while waiting for its scan response:
     * the caller must not report this PDU yet. */
    CORE_ADV_CACHE_WAIT = 2,
} CoreAdvCacheStatus;

/* Feed one advertising report into the cache. Call only for scannable
 * advertising reports (ADV_IND / ADV_SCAN_IND) and scan responses.
 * addr: 6-octet advertiser address; addrType: HCI address type of the report.
 * isScanResponse: true for a scan response PDU.
 * data/dataLen: AD payload of this PDU (either may be empty; trailing zero
 *      padding is trimmed here).
 * out: merged payload when the result is CORE_ADV_CACHE_READY, capped to the
 *      one-octet payload length every AD parser in this module uses. */
CoreAdvCacheStatus CoreAdvCachePush(const uint8_t addr[6], uint8_t addrType, bool isScanResponse,
    const uint8_t *data, uint8_t dataLen, std::vector<uint8_t> &out);

/* Release the cached payload of one peer once its report has been consumed.
 * CoreAdvCachePush already releases the entry when it returns READY; this is
 * for callers that abandon a peer without consuming the result. */
void CoreAdvCacheClear(const uint8_t addr[6], uint8_t addrType);

/* Release every cached payload (discovery session start/stop, adapter reset). */
void CoreAdvCacheReset(void);

#endif /* CORE_BLE_ADV_CACHE_H */
