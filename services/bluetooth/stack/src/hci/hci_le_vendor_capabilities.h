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

#ifndef HCI_LE_VENDOR_CAPABILITIES_H
#define HCI_LE_VENDOR_CAPABILITIES_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LE_GET_VENDOR_CAPABILITIES_OPCODE 0xFD53

typedef struct {
    /* true if the 0xFD53 command-complete event is valid and status == 0 */
    bool isSupported;
    uint8_t maxAdvtInstances;
    uint8_t offloadedResolutionOfPrivateAddress;
    uint16_t totalScanResultsStorage;
    uint8_t maxIrkListSize;
    bool filteringSupport;
    uint8_t maxFilter;
    uint8_t energyInfoSupport;
    uint16_t versionSupported;
    uint16_t totalNumOfAdvtTracked;
    bool extendedScanSupport;
    bool debugLoggingSupported;
} HciLeVendorCapabilities;

void HciLeVendorCapabilitiesInit(void);
void HciLeVendorCapabilitiesDeinit(void);
void HciLeVendorCapabilitiesClear(void);
uint8_t HciLeVendorCapabilitiesParseStatus(const void *param);
void HciLeVendorCapabilitiesParse(const void *param, uint8_t paramLength);
/* Test-only: returns a by-value snapshot of the cached capabilities. */
HciLeVendorCapabilities HciLeVendorCapabilitiesGet(void);

/* Returns the cached isSupported field set by HciLeVendorCapabilitiesParse(). */
bool HciLeVendorCapabilitiesIsSupported(void);
bool HciLeVendorCapabilitiesIsBatchScanSupported(void);
bool HciLeVendorCapabilitiesIsApcfSupported(void);
bool HciLeVendorCapabilitiesIsTrackingSupported(void);
uint8_t HciLeVendorCapabilitiesGetMaxFilter(void);
uint16_t HciLeVendorCapabilitiesGetTotalTrackable(void);
uint16_t HciLeVendorCapabilitiesGetBatchScanStorageBytes(void);

#ifdef BT_STACK_TEST
/* Test hook: atomically write the cached capability values. */
void HciLeVendorCapabilitiesSetForTest(const HciLeVendorCapabilities *caps);
#endif

#ifdef __cplusplus
}
#endif

#endif // HCI_LE_VENDOR_CAPABILITIES_H
