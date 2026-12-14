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

#include "hci/hci_le_vendor_packets.h"

#include "securec.h"

#define BATCH_SCAN_STORAGE_OFFSET 3
#define BATCH_SCAN_STORAGE_MIN_LENGTH 5
#define OCTET_BIT_COUNT 8

#define BATCH_SCAN_READ_RESULT_RAW_OFFSET 4

#define BATCH_SCAN_CAPS_FAKE_LENGTH 8
#define BATCH_SCAN_CAPS_STORAGE_OFFSET 3

static void WriteUint32Le(uint8_t *buf, uint32_t value)
{
    buf[0] = (uint8_t)(value & 0xFF);
    buf[1] = (uint8_t)((value >> 8) & 0xFF);
    buf[2] = (uint8_t)((value >> 16) & 0xFF);
    buf[3] = (uint8_t)((value >> 24) & 0xFF);
}

static void WriteUint16Le(uint8_t *buf, uint16_t value)
{
    buf[0] = (uint8_t)(value & 0xFF);
    buf[1] = (uint8_t)((value >> 8) & 0xFF);
}

bool HciLeBatchScanIsSupported(void)
{
    return HciLeVendorCapabilitiesIsBatchScanSupported();
}

uint16_t HciLeBatchScanGetStorageBytes(void)
{
    return HciLeVendorCapabilitiesGetBatchScanStorageBytes();
}

void HciLeBatchScanClearCapability(void)
{
    HciLeVendorCapabilitiesClear();
}

#ifdef BT_STACK_TEST
void HciLeBatchScanSetCapability(uint16_t storageBytes)
{
    uint8_t param[BATCH_SCAN_CAPS_FAKE_LENGTH] = {0};

    param[BATCH_SCAN_CAPS_STORAGE_OFFSET] = (uint8_t)(storageBytes & 0xFF);
    param[BATCH_SCAN_CAPS_STORAGE_OFFSET + 1] = (uint8_t)((storageBytes >> 8) & 0xFF);
    HciLeVendorCapabilitiesParse(param, BATCH_SCAN_CAPS_FAKE_LENGTH);
}
#endif

uint8_t HciLeBatchScanBuildEnable(uint8_t *buf, size_t bufSize, uint8_t enable)
{
    if (buf == NULL || bufSize < 2) {
        return 0;
    }
    buf[0] = LE_BATCH_SCAN_SUBCODE_ENABLE;
    buf[1] = enable;
    return 2;
}

uint8_t HciLeBatchScanBuildSetStorageParams(
    uint8_t *buf, size_t bufSize, uint8_t fullMax, uint8_t truncMax, uint8_t notifyThreshold)
{
    if (buf == NULL || bufSize < 4) {
        return 0;
    }
    buf[0] = LE_BATCH_SCAN_SUBCODE_SET_STORAGE_PARAMS;
    buf[1] = fullMax;
    buf[2] = truncMax;
    buf[3] = notifyThreshold;
    return 4;
}

uint8_t HciLeBatchScanBuildSetScanParams(
    uint8_t *buf, size_t bufSize, uint8_t fullEnabled, uint8_t truncEnabled,
    uint32_t windowSlots, uint32_t intervalSlots,
    uint8_t ownAddrType, uint8_t discardRule)
{
    if (buf == NULL || bufSize < 12) {
        return 0;
    }
    buf[0] = LE_BATCH_SCAN_SUBCODE_SET_SCAN_PARAMS;
    buf[1] = (truncEnabled & 0x01);
    buf[1] |= (uint8_t)((fullEnabled & 0x01) << 1);
    WriteUint32Le(buf + 2, windowSlots);
    WriteUint32Le(buf + 6, intervalSlots);
    buf[10] = ownAddrType;
    buf[11] = discardRule;
    return 12;
}

uint8_t HciLeBatchScanBuildReadResult(uint8_t *buf, size_t bufSize, uint8_t dataRead)
{
    if (buf == NULL || bufSize < 2) {
        return 0;
    }
    buf[0] = LE_BATCH_SCAN_SUBCODE_READ_RESULT;
    buf[1] = dataRead;
    return 2;
}

uint8_t HciLeBatchScanParseStatus(const void *param)
{
    if (param == NULL) {
        return 0xFF;
    }
    return ((const uint8_t *)param)[0];
}

uint8_t HciLeBatchScanParseSubcode(const void *param)
{
    if (param == NULL) {
        return 0xFF;
    }
    return ((const uint8_t *)param)[1];
}

uint16_t HciLeBatchScanParseStorage(const void *param, uint8_t paramLength)
{
    if (param == NULL || paramLength < BATCH_SCAN_STORAGE_MIN_LENGTH) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)param;
    return (uint16_t)(p[BATCH_SCAN_STORAGE_OFFSET] | (p[BATCH_SCAN_STORAGE_OFFSET + 1] << OCTET_BIT_COUNT));
}

uint8_t HciLeBatchScanParseDataRead(const void *param)
{
    if (param == NULL) {
        return 0xFF;
    }
    return ((const uint8_t *)param)[2];
}

uint8_t HciLeBatchScanParseNumRecords(const void *param)
{
    if (param == NULL) {
        return 0;
    }
    return ((const uint8_t *)param)[3];
}

const uint8_t *HciLeBatchScanParseRawData(
    const void *param, uint8_t paramLength, uint8_t *outLen)
{
    if (param == NULL || outLen == NULL || paramLength <= BATCH_SCAN_READ_RESULT_RAW_OFFSET) {
        if (outLen != NULL) {
            *outLen = 0;
        }
        return NULL;
    }
    *outLen = paramLength - BATCH_SCAN_READ_RESULT_RAW_OFFSET;
    return (const uint8_t *)param + BATCH_SCAN_READ_RESULT_RAW_OFFSET;
}

/* --------------------- APCF (0xFD57) builders/parsers --------------------- */

#define APCF_ENABLE_LEN 2
#define APCF_SET_FILTERING_PARAM_ADD_LEN 18
#define APCF_SET_FILTERING_PARAM_DELETE_LEN 3
#define APCF_SET_FILTERING_PARAM_CLEAR_LEN 2
#define APCF_BROADCASTER_ADDRESS_LEN 10
#define APCF_BROADCASTER_ADDRESS_CLEAR_LEN 3
#define APCF_READ_EXT_FEATURES_LEN 1
#define APCF_CMD_SUBCODE_OFFSET 1
#define APCF_CMD_COMPLETE_ACTION_OFFSET 2
#define APCF_CMD_COMPLETE_AVAIL_SPACES_OFFSET 3
#define APCF_READ_EXT_FEATURES_TDS_OFFSET 2
#define APCF_READ_EXT_FEATURES_AD_TYPE_OFFSET 2

uint8_t HciLeAdvFilterBuildEnable(uint8_t *buf, size_t bufSize, uint8_t enable)
{
    if (buf == NULL || bufSize < APCF_ENABLE_LEN) {
        return 0;
    }
    buf[0] = LE_ADV_FILTER_SUBCODE_ENABLE;
    buf[1] = enable;
    return APCF_ENABLE_LEN;
}

uint8_t HciLeAdvFilterBuildSetFilteringParameters(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    uint16_t featureSelection, uint16_t listLogicType, uint8_t filterLogicType,
    uint8_t rssiHighThres, uint8_t deliveryMode,
    uint16_t onFoundTimeout, uint8_t onFoundTimeoutCnt,
    uint8_t rssiLowThres, uint16_t onLostTimeout,
    uint16_t numOfTrackingEntries)
{
    if (buf == NULL) {
        return 0;
    }
    if (action == LE_ADV_FILTER_ACTION_CLEAR) {
        if (bufSize < APCF_SET_FILTERING_PARAM_CLEAR_LEN) {
            return 0;
        }
        buf[0] = LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM;
        buf[1] = action;
        return APCF_SET_FILTERING_PARAM_CLEAR_LEN;
    }
    if (action == LE_ADV_FILTER_ACTION_DELETE) {
        if (bufSize < APCF_SET_FILTERING_PARAM_DELETE_LEN) {
            return 0;
        }
        buf[0] = LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM;
        buf[1] = action;
        buf[2] = filterIndex;
        return APCF_SET_FILTERING_PARAM_DELETE_LEN;
    }
    if (action != LE_ADV_FILTER_ACTION_ADD) {
        return 0;
    }
    if (bufSize < APCF_SET_FILTERING_PARAM_ADD_LEN) {
        return 0;
    }
    buf[0] = LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM;
    buf[1] = action;
    buf[2] = filterIndex;
    WriteUint16Le(buf + 3, featureSelection);
    WriteUint16Le(buf + 5, listLogicType);
    buf[7] = filterLogicType;
    buf[8] = rssiHighThres;
    buf[9] = deliveryMode;
    WriteUint16Le(buf + 10, onFoundTimeout);
    buf[12] = onFoundTimeoutCnt;
    buf[13] = rssiLowThres;
    WriteUint16Le(buf + 14, onLostTimeout);
    WriteUint16Le(buf + 16, numOfTrackingEntries);
    return APCF_SET_FILTERING_PARAM_ADD_LEN;
}

uint8_t HciLeAdvFilterBuildBroadcasterAddress(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    const uint8_t *addr)
{
    if (buf == NULL) {
        return 0;
    }
    if (action == LE_ADV_FILTER_ACTION_CLEAR) {
        if (bufSize < APCF_BROADCASTER_ADDRESS_CLEAR_LEN) {
            return 0;
        }
        buf[0] = LE_ADV_FILTER_SUBCODE_BROADCASTER_ADDRESS;
        buf[1] = action;
        buf[2] = filterIndex;
        return APCF_BROADCASTER_ADDRESS_CLEAR_LEN;
    }
    if (bufSize < APCF_BROADCASTER_ADDRESS_LEN || addr == NULL) {
        return 0;
    }
    buf[0] = LE_ADV_FILTER_SUBCODE_BROADCASTER_ADDRESS;
    buf[1] = action;
    buf[2] = filterIndex;
    for (uint8_t i = 0; i < 6; i++) {
        buf[3 + i] = addr[i];
    }
    /* Address type NOT_APPLICABLE (0x02) matches resolved identity addresses. */
    buf[9] = 0x02;
    return APCF_BROADCASTER_ADDRESS_LEN;
}

uint8_t HciLeAdvFilterBuildServiceUuid(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    const uint8_t *uuidData, uint8_t uuidDataLen)
{
    if (buf == NULL) {
        return 0;
    }
    if (action == LE_ADV_FILTER_ACTION_CLEAR) {
        if (bufSize < 3) {
            return 0;
        }
        buf[0] = LE_ADV_FILTER_SUBCODE_SERVICE_UUID;
        buf[1] = action;
        buf[2] = filterIndex;
        return 3;
    }
    if (action != LE_ADV_FILTER_ACTION_ADD || uuidData == NULL || uuidDataLen == 0 ||
        (size_t)(3 + uuidDataLen) > UINT8_MAX || bufSize < (size_t)(3 + uuidDataLen)) {
        return 0;
    }
    buf[0] = LE_ADV_FILTER_SUBCODE_SERVICE_UUID;
    buf[1] = action;
    buf[2] = filterIndex;
    for (size_t i = 0; i < uuidDataLen; i++) {
        buf[3 + i] = uuidData[i];
    }
    return (uint8_t)(3 + uuidDataLen);
}

uint8_t HciLeAdvFilterBuildServiceSolicitationUuid(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    const uint8_t *uuidData, uint8_t uuidDataLen)
{
    if (buf == NULL) {
        return 0;
    }
    if (action == LE_ADV_FILTER_ACTION_CLEAR) {
        if (bufSize < 3) {
            return 0;
        }
        buf[0] = LE_ADV_FILTER_SUBCODE_SERVICE_SOL_UUID;
        buf[1] = action;
        buf[2] = filterIndex;
        return 3;
    }
    if (action != LE_ADV_FILTER_ACTION_ADD || uuidData == NULL || uuidDataLen == 0 ||
        (size_t)(3 + uuidDataLen) > UINT8_MAX || bufSize < (size_t)(3 + uuidDataLen)) {
        return 0;
    }
    buf[0] = LE_ADV_FILTER_SUBCODE_SERVICE_SOL_UUID;
    buf[1] = action;
    buf[2] = filterIndex;
    for (size_t i = 0; i < uuidDataLen; i++) {
        buf[3 + i] = uuidData[i];
    }
    return (uint8_t)(3 + uuidDataLen);
}

uint8_t HciLeAdvFilterBuildLocalName(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    const uint8_t *name, uint8_t nameLen)
{
    if (buf == NULL) {
        return 0;
    }
    if (action == LE_ADV_FILTER_ACTION_CLEAR) {
        if (bufSize < 3) {
            return 0;
        }
        buf[0] = LE_ADV_FILTER_SUBCODE_LOCAL_NAME;
        buf[1] = action;
        buf[2] = filterIndex;
        return 3;
    }
    if (action != LE_ADV_FILTER_ACTION_ADD || (name == NULL && nameLen != 0) ||
        (size_t)(3 + nameLen) > UINT8_MAX || bufSize < (size_t)(3 + nameLen)) {
        return 0;
    }
    buf[0] = LE_ADV_FILTER_SUBCODE_LOCAL_NAME;
    buf[1] = action;
    buf[2] = filterIndex;
    for (size_t i = 0; i < nameLen; i++) {
        buf[3 + i] = name[i];
    }
    return (uint8_t)(3 + nameLen);
}

uint8_t HciLeAdvFilterBuildManufacturerData(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    uint16_t companyId, uint16_t companyIdMask,
    const uint8_t *data, uint8_t dataLen,
    const uint8_t *dataMask, uint8_t dataMaskLen)
{
    if (buf == NULL) {
        return 0;
    }
    if (action == LE_ADV_FILTER_ACTION_CLEAR) {
        if (bufSize < 3) {
            return 0;
        }
        buf[0] = LE_ADV_FILTER_SUBCODE_MANUFACTURER_DATA;
        buf[1] = action;
        buf[2] = filterIndex;
        return 3;
    }
    if (action != LE_ADV_FILTER_ACTION_ADD ||
        (data == NULL && dataLen != 0) || (dataMask == NULL && dataMaskLen != 0) ||
        dataLen != dataMaskLen || (size_t)(7 + dataLen + dataMaskLen) > UINT8_MAX ||
        bufSize < (size_t)(7 + dataLen + dataMaskLen)) {
        return 0;
    }
    buf[0] = LE_ADV_FILTER_SUBCODE_MANUFACTURER_DATA;
    buf[1] = action;
    buf[2] = filterIndex;
    WriteUint16Le(buf + 3, companyId);
    for (size_t i = 0; i < dataLen; i++) {
        buf[5 + i] = data[i];
    }
    if (companyIdMask != 0) {
        WriteUint16Le(buf + 5 + dataLen, companyIdMask);
    } else {
        buf[5 + dataLen] = 0xFF;
        buf[6 + dataLen] = 0xFF;
    }
    for (size_t i = 0; i < dataMaskLen; i++) {
        buf[7 + dataLen + i] = dataMask[i];
    }
    return (uint8_t)(7 + dataLen + dataMaskLen);
}

uint8_t HciLeAdvFilterBuildServiceData(
    uint8_t *buf, size_t bufSize, uint8_t action, uint8_t filterIndex,
    const uint8_t *data, uint8_t dataLen,
    const uint8_t *dataMask, uint8_t dataMaskLen)
{
    if (buf == NULL) {
        return 0;
    }
    if (action == LE_ADV_FILTER_ACTION_CLEAR) {
        if (bufSize < 3) {
            return 0;
        }
        buf[0] = LE_ADV_FILTER_SUBCODE_SERVICE_DATA;
        buf[1] = action;
        buf[2] = filterIndex;
        return 3;
    }
    if (action != LE_ADV_FILTER_ACTION_ADD ||
        (data == NULL && dataLen != 0) || (dataMask == NULL && dataMaskLen != 0) ||
        dataLen != dataMaskLen || (size_t)(3 + dataLen + dataMaskLen) > UINT8_MAX ||
        bufSize < (size_t)(3 + dataLen + dataMaskLen)) {
        return 0;
    }
    buf[0] = LE_ADV_FILTER_SUBCODE_SERVICE_DATA;
    buf[1] = action;
    buf[2] = filterIndex;
    for (size_t i = 0; i < dataLen; i++) {
        buf[3 + i] = data[i];
    }
    for (size_t i = 0; i < dataMaskLen; i++) {
        buf[3 + dataLen + i] = dataMask[i];
    }
    return (uint8_t)(3 + dataLen + dataMaskLen);
}

uint8_t HciLeAdvFilterBuildReadExtendedFeatures(uint8_t *buf, size_t bufSize)
{
    if (buf == NULL || bufSize < APCF_READ_EXT_FEATURES_LEN) {
        return 0;
    }
    buf[0] = LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES;
    return APCF_READ_EXT_FEATURES_LEN;
}

uint8_t HciLeAdvFilterParseStatus(const void *param)
{
    if (param == NULL) {
        return 0xFF;
    }
    return ((const uint8_t *)param)[0];
}

uint8_t HciLeAdvFilterParseSubcode(const void *param, uint8_t paramLength)
{
    if (param == NULL || paramLength <= APCF_CMD_SUBCODE_OFFSET) {
        return 0xFF;
    }
    return ((const uint8_t *)param)[APCF_CMD_SUBCODE_OFFSET];
}

uint8_t HciLeAdvFilterParseAvailableSpaces(const void *param, uint8_t paramLength)
{
    if (param == NULL || paramLength <= APCF_CMD_COMPLETE_AVAIL_SPACES_OFFSET) {
        return 0;
    }
    return ((const uint8_t *)param)[APCF_CMD_COMPLETE_AVAIL_SPACES_OFFSET];
}

bool HciLeAdvFilterParseExtendedFeatures(const void *param, uint8_t paramLength,
    bool *tdsSupported, bool *adTypeSupported)
{
    if (param == NULL || tdsSupported == NULL || adTypeSupported == NULL ||
        paramLength < APCF_READ_EXT_FEATURES_TDS_OFFSET + 2) {
        return false;
    }
    const uint8_t *p = (const uint8_t *)param;
    *tdsSupported = (p[APCF_READ_EXT_FEATURES_TDS_OFFSET] & 0x01) != 0;
    *adTypeSupported = (p[APCF_READ_EXT_FEATURES_AD_TYPE_OFFSET] & 0x02) != 0;
    return true;
}

#define TRACKING_EVENT_MIN_LEN 10
#define TRACKING_EVENT_INFO_OFFSET 10

bool HciLeAdvFilterParseTrackingEvent(
    const void *payload, uint8_t length,
    HciLeAdvFilterTrackEvent *outEvent)
{
    if (payload == NULL || outEvent == NULL || length < TRACKING_EVENT_MIN_LEN) {
        return false;
    }

    const uint8_t *p = (const uint8_t *)payload;
    outEvent->filterIndex = p[0];
    outEvent->advertiserState = p[1];
    outEvent->advertiserInfoPresent = p[2];
    if (memcpy_s(outEvent->address, sizeof(outEvent->address), p + 3, 6) != EOK) {
        return false;
    }
    outEvent->addrType = p[9];
    outEvent->txPower = 0;
    outEvent->rssi = 0;
    outEvent->timeStamp = 0;
    outEvent->advPktLen = 0;
    outEvent->advPktData = NULL;
    outEvent->scanRspLen = 0;
    outEvent->scanRspData = NULL;

    /* advertiserInfoPresent == 0 means additional fields are present. */
    if (outEvent->advertiserInfoPresent != 0) {
        return true;
    }

    if (length < TRACKING_EVENT_INFO_OFFSET + 4) {
        return false;
    }
    outEvent->txPower = p[TRACKING_EVENT_INFO_OFFSET];
    outEvent->rssi = (int8_t)p[TRACKING_EVENT_INFO_OFFSET + 1];
    outEvent->timeStamp = (uint16_t)(p[TRACKING_EVENT_INFO_OFFSET + 2] |
        (p[TRACKING_EVENT_INFO_OFFSET + 3] << OCTET_BIT_COUNT));

    size_t remaining = length;
    size_t advLenOffset = TRACKING_EVENT_INFO_OFFSET + 4;
    if (advLenOffset >= remaining) {
        return false;
    }
    size_t advLen = p[advLenOffset];
    if (advLenOffset + 1 + advLen > remaining) {
        return false;
    }
    outEvent->advPktLen = (uint8_t)advLen;
    if (advLen > 0) {
        outEvent->advPktData = p + advLenOffset + 1;
    }

    size_t scanLenOffset = advLenOffset + 1 + advLen;
    if (scanLenOffset >= remaining) {
        return false;
    }
    size_t scanLen = p[scanLenOffset];
    if (scanLenOffset + 1 + scanLen > remaining) {
        return false;
    }
    outEvent->scanRspLen = (uint8_t)scanLen;
    if (scanLen > 0) {
        outEvent->scanRspData = p + scanLenOffset + 1;
    }
    return true;
}
