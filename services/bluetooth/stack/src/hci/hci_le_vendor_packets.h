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

#ifndef HCI_LE_VENDOR_PACKETS_H
#define HCI_LE_VENDOR_PACKETS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hci/hci_le_vendor_capabilities.h"

/* Vendor-specific LE subevent codes handled by this module. */
#define LE_VSE_SUBCODE_THRESHOLD 0x54
#define LE_VSE_SUBCODE_TRACKING  0x56

#ifdef __cplusplus
extern "C" {
#endif

/*
 * LE scan-related vendor HCI packet builders/parsers.
 *
 * These builders/parsers are scoped to the LE scan vendor opcodes:
 *   0xFD56 Batch Scan
 *   0xFD57 APCF (added in M2)
 *   VSE 0x56 Advertising tracking event (added in M3)
 */

/* Batch Scan (0xFD56) helpers. */
#define LE_BATCH_SCAN_OPCODE              0xFD56

#define LE_BATCH_SCAN_SUBCODE_ENABLE             0x01
#define LE_BATCH_SCAN_SUBCODE_SET_STORAGE_PARAMS 0x02
#define LE_BATCH_SCAN_SUBCODE_SET_SCAN_PARAMS    0x03
#define LE_BATCH_SCAN_SUBCODE_READ_RESULT        0x04

#define LE_BATCH_SCAN_FORMAT_TRUNCATED 0x01
#define LE_BATCH_SCAN_FORMAT_FULL      0x02

#define LE_BATCH_SCAN_DISCARD_OLDEST 0x00
#define LE_BATCH_SCAN_DISCARD_WEAKEST_RSSI 0x01

/* Builders: return number of bytes written into buf, or 0 if buf is too small. */
uint8_t HciLeBatchScanBuildEnable(uint8_t *buf, size_t bufSize, uint8_t enable);
uint8_t HciLeBatchScanBuildSetStorageParams(
    uint8_t *buf, size_t bufSize, uint8_t fullMax, uint8_t truncMax, uint8_t notifyThreshold);
uint8_t HciLeBatchScanBuildSetScanParams(
    uint8_t *buf, size_t bufSize, uint8_t fullEnabled, uint8_t truncEnabled,
    uint32_t windowSlots, uint32_t intervalSlots,
    uint8_t ownAddrType, uint8_t discardRule);
uint8_t HciLeBatchScanBuildReadResult(uint8_t *buf, size_t bufSize, uint8_t dataRead);

/* Command Complete parsers: param points to the first return parameter (status). */
uint8_t HciLeBatchScanParseStatus(const void *param);
uint8_t HciLeBatchScanParseSubcode(const void *param);
/* Test-only parser for legacy Batch Scan storage response. */
uint16_t HciLeBatchScanParseStorage(const void *param, uint8_t paramLength);
uint8_t HciLeBatchScanParseDataRead(const void *param);
uint8_t HciLeBatchScanParseNumRecords(const void *param);
const uint8_t *HciLeBatchScanParseRawData(
    const void *param, uint8_t paramLength, uint8_t *outLen);

/* Transitional wrappers around hci_le_vendor_capabilities.
 * They are kept for the existing BtLeScanner state machine and will be
 * removed once the scanner is migrated to HciLeVendorCapabilities* APIs. */
bool HciLeBatchScanIsSupported(void);
uint16_t HciLeBatchScanGetStorageBytes(void);
void HciLeBatchScanClearCapability(void);

#ifdef BT_STACK_TEST
/* Test-only helper that injects a synthetic 0xFD53 response with the given
 * storage byte count. Do not use in production code. */
void HciLeBatchScanSetCapability(uint16_t storageBytes);
#endif

/* APCF (0xFD57) helpers. */
#define LE_ADV_FILTER_OPCODE 0xFD57

#define LE_ADV_FILTER_SUBCODE_ENABLE               0x00
#define LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM  0x01
#define LE_ADV_FILTER_SUBCODE_BROADCASTER_ADDRESS  0x02
#define LE_ADV_FILTER_SUBCODE_SERVICE_UUID         0x03
#define LE_ADV_FILTER_SUBCODE_SERVICE_SOL_UUID     0x04
#define LE_ADV_FILTER_SUBCODE_LOCAL_NAME           0x05
#define LE_ADV_FILTER_SUBCODE_MANUFACTURER_DATA    0x06
#define LE_ADV_FILTER_SUBCODE_SERVICE_DATA         0x07
#define LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES    0xFF

#define LE_ADV_FILTER_ACTION_ADD    0x00
#define LE_ADV_FILTER_ACTION_DELETE 0x01
#define LE_ADV_FILTER_ACTION_CLEAR  0x02

#define LE_ADV_FILTER_DELIVERY_MODE_IMMEDIATE 0x00
#define LE_ADV_FILTER_DELIVERY_MODE_ON_FOUND  0x01
#define LE_ADV_FILTER_DELIVERY_MODE_BATCHED   0x02

/* Builders: return number of bytes written into buf, or 0 on error. */
uint8_t HciLeAdvFilterBuildEnable(uint8_t *buf, size_t bufSize, uint8_t enable);
uint8_t HciLeAdvFilterBuildSetFilteringParameters(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    uint16_t featureSelection, uint16_t listLogicType, uint8_t filterLogicType,
    uint8_t rssiHighThres, uint8_t deliveryMode,
    uint16_t onFoundTimeout, uint8_t onFoundTimeoutCnt,
    uint8_t rssiLowThres, uint16_t onLostTimeout,
    uint16_t numOfTrackingEntries);

uint8_t HciLeAdvFilterBuildBroadcasterAddress(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    const uint8_t *addr);

uint8_t HciLeAdvFilterBuildServiceUuid(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    const uint8_t *uuidData, uint8_t uuidDataLen);
uint8_t HciLeAdvFilterBuildServiceSolicitationUuid(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    const uint8_t *uuidData, uint8_t uuidDataLen);
uint8_t HciLeAdvFilterBuildLocalName(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    const uint8_t *name, uint8_t nameLen);
uint8_t HciLeAdvFilterBuildManufacturerData(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    uint16_t companyId, uint16_t companyIdMask,
    const uint8_t *data, uint8_t dataLen,
    const uint8_t *dataMask, uint8_t dataMaskLen);
uint8_t HciLeAdvFilterBuildServiceData(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    const uint8_t *data, uint8_t dataLen,
    const uint8_t *dataMask, uint8_t dataMaskLen);

uint8_t HciLeAdvFilterBuildReadExtendedFeatures(uint8_t *buf, size_t bufSize);

/* Command Complete parsers: param points to the first return parameter (status). */
uint8_t HciLeAdvFilterParseStatus(const void *param);
uint8_t HciLeAdvFilterParseSubcode(const void *param, uint8_t paramLength);
uint8_t HciLeAdvFilterParseAvailableSpaces(const void *param, uint8_t paramLength);
bool HciLeAdvFilterParseExtendedFeatures(const void *param, uint8_t paramLength,
    bool *tdsSupported, bool *adTypeSupported);

/* VSE 0x56 APCF advertising tracking event parser.
 * Payload points to the bytes after the subevent code. */
typedef struct {
    uint8_t filterIndex;
    uint8_t advertiserState;   /* 0 = found, 1 = lost */
    uint8_t advertiserInfoPresent; /* 0x00 = info present, 0x01 = not present */
    uint8_t addrType;
    uint8_t address[6];        /* little-endian BD_ADDR bytes */
    uint8_t txPower;
    int8_t  rssi;
    uint16_t timeStamp;
    uint8_t advPktLen;
    const uint8_t *advPktData;
    uint8_t scanRspLen;
    const uint8_t *scanRspData;
} HciLeAdvFilterTrackEvent;

bool HciLeAdvFilterParseTrackingEvent(
    const void *payload, uint8_t length,
    HciLeAdvFilterTrackEvent *outEvent);

#ifdef __cplusplus
}
#endif

#endif // HCI_LE_VENDOR_PACKETS_H
