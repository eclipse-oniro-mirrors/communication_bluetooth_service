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

#include "hci/hci_le_vendor_capabilities.h"

#include "log.h"
#include "platform/include/mutex.h"
#include "securec.h"

#define VENDOR_CAPS_MIN_LENGTH 8
#define VENDOR_CAPS_STATUS_OFFSET 0
#define VENDOR_CAPS_MAX_ADVT_OFFSET 1
#define VENDOR_CAPS_OFFLOADED_RPA_OFFSET 2
#define VENDOR_CAPS_STORAGE_OFFSET 3
#define VENDOR_CAPS_IRK_LIST_OFFSET 5
#define VENDOR_CAPS_FILTERING_OFFSET 6
#define VENDOR_CAPS_MAX_FILTER_OFFSET 7
#define VENDOR_CAPS_ENERGY_INFO_OFFSET 8
#define VENDOR_CAPS_VERSION_OFFSET 9
#define VENDOR_CAPS_TRACKABLE_OFFSET 11
#define VENDOR_CAPS_EXTENDED_SCAN_OFFSET 13
#define VENDOR_CAPS_DEBUG_LOGGING_OFFSET 14
#define OCTET_BIT_COUNT 8

static HciLeVendorCapabilities g_caps;
static Mutex *g_capsLock = NULL;

static uint16_t ReadUint16Le(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << OCTET_BIT_COUNT));
}

static void StoreCaps(const HciLeVendorCapabilities *caps)
{
    if (g_capsLock == NULL) {
        LOG_ERROR("%{public}s: capability mutex not initialized", __FUNCTION__);
        return;
    }
    MutexLock(g_capsLock);
    g_caps = *caps;
    MutexUnlock(g_capsLock);
}

void HciLeVendorCapabilitiesInit(void)
{
    if (g_capsLock == NULL) {
        g_capsLock = MutexCreate();
        if (g_capsLock == NULL) {
            LOG_ERROR("%{public}s: create mutex error", __FUNCTION__);
            return;
        }
    }
    HciLeVendorCapabilitiesClear();
}

void HciLeVendorCapabilitiesDeinit(void)
{
    /* Clear the cache while the lock still exists: a teardown-time query from
     * another thread must not MutexLock an already-deleted mutex. */
    if (g_capsLock != NULL) {
        MutexLock(g_capsLock);
        (void)memset_s(&g_caps, sizeof(g_caps), 0, sizeof(g_caps));
        MutexUnlock(g_capsLock);
        MutexDelete(g_capsLock);
        g_capsLock = NULL;
    } else {
        (void)memset_s(&g_caps, sizeof(g_caps), 0, sizeof(g_caps));
    }
}

void HciLeVendorCapabilitiesClear(void)
{
    int wipe;
    if (g_capsLock != NULL) {
        MutexLock(g_capsLock);
        wipe = memset_s(&g_caps, sizeof(g_caps), 0, sizeof(g_caps));
        MutexUnlock(g_capsLock);
    } else {
        wipe = memset_s(&g_caps, sizeof(g_caps), 0, sizeof(g_caps));
    }
    if (wipe != EOK) {
        LOG_ERROR("%{public}s: clear capabilities failed", __FUNCTION__);
    }
}

uint8_t HciLeVendorCapabilitiesParseStatus(const void *param)
{
    if (param == NULL) {
        return 0xFF;
    }
    return ((const uint8_t *)param)[VENDOR_CAPS_STATUS_OFFSET];
}

void HciLeVendorCapabilitiesParse(const void *param, uint8_t paramLength)
{
    HciLeVendorCapabilities caps = {0};

    if (param == NULL || paramLength < VENDOR_CAPS_MIN_LENGTH ||
        HciLeVendorCapabilitiesParseStatus(param) != 0) {
        StoreCaps(&caps);
        return;
    }

    const uint8_t *p = (const uint8_t *)param;
    caps.isSupported = true;
    caps.maxAdvtInstances = p[VENDOR_CAPS_MAX_ADVT_OFFSET];
    caps.offloadedResolutionOfPrivateAddress = p[VENDOR_CAPS_OFFLOADED_RPA_OFFSET];
    caps.totalScanResultsStorage = ReadUint16Le(p + VENDOR_CAPS_STORAGE_OFFSET);
    caps.maxIrkListSize = p[VENDOR_CAPS_IRK_LIST_OFFSET];
    caps.filteringSupport = (p[VENDOR_CAPS_FILTERING_OFFSET] == 0x01);
    caps.maxFilter = p[VENDOR_CAPS_MAX_FILTER_OFFSET];

    if (paramLength > VENDOR_CAPS_ENERGY_INFO_OFFSET) {
        caps.energyInfoSupport = p[VENDOR_CAPS_ENERGY_INFO_OFFSET];
    }
    if (paramLength > VENDOR_CAPS_VERSION_OFFSET + 1) {
        caps.versionSupported = ReadUint16Le(p + VENDOR_CAPS_VERSION_OFFSET);
    }
    if (paramLength > VENDOR_CAPS_TRACKABLE_OFFSET + 1) {
        caps.totalNumOfAdvtTracked = ReadUint16Le(p + VENDOR_CAPS_TRACKABLE_OFFSET);
    }
    if (paramLength > VENDOR_CAPS_EXTENDED_SCAN_OFFSET) {
        caps.extendedScanSupport = (p[VENDOR_CAPS_EXTENDED_SCAN_OFFSET] != 0);
    }
    if (paramLength > VENDOR_CAPS_DEBUG_LOGGING_OFFSET) {
        caps.debugLoggingSupported = (p[VENDOR_CAPS_DEBUG_LOGGING_OFFSET] != 0);
    }

    StoreCaps(&caps);
}

HciLeVendorCapabilities HciLeVendorCapabilitiesGet(void)
{
    HciLeVendorCapabilities caps = {0};
    if (g_capsLock == NULL) {
        return caps;
    }
    MutexLock(g_capsLock);
    caps = g_caps;
    MutexUnlock(g_capsLock);
    return caps;
}

bool HciLeVendorCapabilitiesIsSupported(void)
{
    bool supported = false;
    if (g_capsLock == NULL) {
        return supported;
    }
    MutexLock(g_capsLock);
    supported = g_caps.isSupported;
    MutexUnlock(g_capsLock);
    return supported;
}

bool HciLeVendorCapabilitiesIsBatchScanSupported(void)
{
    bool supported = false;
    if (g_capsLock == NULL) {
        return supported;
    }
    MutexLock(g_capsLock);
    supported = g_caps.isSupported && (g_caps.totalScanResultsStorage > 0);
    MutexUnlock(g_capsLock);
    return supported;
}

bool HciLeVendorCapabilitiesIsApcfSupported(void)
{
    bool supported = false;
    if (g_capsLock == NULL) {
        return supported;
    }
    MutexLock(g_capsLock);
    supported = g_caps.isSupported && g_caps.filteringSupport;
    MutexUnlock(g_capsLock);
    return supported;
}

bool HciLeVendorCapabilitiesIsTrackingSupported(void)
{
    bool supported = false;
    if (g_capsLock == NULL) {
        return supported;
    }
    MutexLock(g_capsLock);
    supported = g_caps.isSupported && g_caps.filteringSupport && (g_caps.totalNumOfAdvtTracked > 0);
    MutexUnlock(g_capsLock);
    return supported;
}

uint8_t HciLeVendorCapabilitiesGetMaxFilter(void)
{
    uint8_t maxFilter = 0;
    if (g_capsLock == NULL) {
        return maxFilter;
    }
    MutexLock(g_capsLock);
    maxFilter = g_caps.isSupported ? g_caps.maxFilter : 0;
    MutexUnlock(g_capsLock);
    return maxFilter;
}

uint16_t HciLeVendorCapabilitiesGetTotalTrackable(void)
{
    uint16_t trackable = 0;
    if (g_capsLock == NULL) {
        return trackable;
    }
    MutexLock(g_capsLock);
    trackable = g_caps.isSupported ? g_caps.totalNumOfAdvtTracked : 0;
    MutexUnlock(g_capsLock);
    return trackable;
}

uint16_t HciLeVendorCapabilitiesGetBatchScanStorageBytes(void)
{
    uint16_t storage = 0;
    if (g_capsLock == NULL) {
        return storage;
    }
    MutexLock(g_capsLock);
    storage = g_caps.isSupported ? g_caps.totalScanResultsStorage : 0;
    MutexUnlock(g_capsLock);
    return storage;
}

#ifdef BT_STACK_TEST
void HciLeVendorCapabilitiesSetForTest(const HciLeVendorCapabilities *caps)
{
    if (caps == NULL) {
        HciLeVendorCapabilitiesClear();
        return;
    }
    StoreCaps(caps);
}
#endif
