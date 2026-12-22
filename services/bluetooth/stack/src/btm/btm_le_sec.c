/*
 * Copyright (C) 2021 Huawei Device Co., Ltd.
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

#include "btm_le_sec.h"

#include "btif/common/bt_log_addr.h"
#include "hci/hci.h"
#include "platform/include/allocator.h"
#include "platform/include/list.h"
#include "platform/include/mutex.h"
#include "smp/smp.h"

#include "btm.h"
#include "btm_acl.h"
#include "btm_controller.h"
#include "btm_wl.h"

#include "log.h"

#define STATUS_NONE 0
#define STATUS_INITIALIZED 1

#define IS_INITIALIZED() (g_status == STATUS_INITIALIZED)

typedef struct {
    BtmLePairedDevice pairedInfo;
    BtAddr currentAddr;
    bool inResolvingList;
    /* Set after an identity-form create wedged and the plain-form retry
     * connected: skip the identity upgrade for this bond from then on. */
    bool plainConnectOnly;
} BtmLePairedDeviceBlock;

static BtmKey g_localIdentityResolvingKey;
static List *g_lePairedDevices = NULL;
/* Lock hierarchy: this is a TOP-level lock. It nests outward into
 * g_autoConnectLock (BtmStop/StartAutoConnection) and g_whiteListLock (7885
 * W1/F2 FAL edits) - both fine. Never take it under those locks: the
 * conn-complete handlers do bond lookups before taking g_autoConnectLock. */
static Mutex *g_lePairedDevicesLock = NULL;
static uint8_t g_resolvingListSize = 0;
static uint8_t g_deviceCountInResolvingList = 0;
static Mutex *g_ownAddressTypeLock = NULL;
static uint8_t g_ownAddressType = OWN_ADDRESS_TYPE_PUBLIC;
static BtAddr g_randomAddress;
static Mutex *g_randomAddressLock = NULL;

static uint8_t g_status = STATUS_NONE;

static BtmLePairedDeviceBlock *BtmAllocLePairedDeviceBlock(const BtmLePairedDevice *device)
{
    BtmLePairedDeviceBlock *block = MEM_MALLOC.alloc(sizeof(BtmLePairedDeviceBlock));
    if (block != NULL) {
        block->pairedInfo = *device;
        block->currentAddr = device->addr;
        block->inResolvingList = false;
        block->plainConnectOnly = false;
    }
    return block;
}

static void BtmFreeLePairedDeviceBlock(void *device)
{
    MEM_MALLOC.free(device);
}

static void BtmEnableAddressResolution()
{
    HciLeSetAddressResolutionEnableParam hciParam = {
        .addressResolutionEnable = ADDRESS_RESOLUTION_IN_CONTROLLER_ENABLEED,
    };
    HCI_LeSetAddressResolutionEnable(&hciParam);
}

static void BtmDisableAddressResolution()
{
    HciLeSetAddressResolutionEnableParam hciParam = {
        .addressResolutionEnable = ADDRESS_RESOLUTION_IN_CONTROLLER_DISABLED,
    };
    HCI_LeSetAddressResolutionEnable(&hciParam);
}

static void BtmAddToResolvingList(const BtmLePairedDevice *device)
{
    uint8_t peerIdentityAddrType = HCI_PEER_IDENTITY_ADDRESS_TYPE_PUBLIC;
    if (device->remoteIdentityAddress.type == BT_RANDOM_DEVICE_ADDRESS ||
        device->remoteIdentityAddress.type == BT_RANDOM_IDENTITY_ADDRESS) {
        peerIdentityAddrType = HCI_PEER_IDENTITY_ADDRESS_TYPE_RANDOM;
    }

    HciLeAddDeviceToResolvingListParam param = {
        .peerIdentityAddrType = peerIdentityAddrType,
        .peerIdentityAddress = {.raw = {0}},
        .peerIrk = {0},
        .localIrk = {0},
    };
    (void)memcpy_s(param.peerIdentityAddress.raw, BT_ADDRESS_SIZE, device->remoteIdentityAddress.addr, BT_ADDRESS_SIZE);
    (void)memcpy_s(param.peerIrk, KEY_SIZE, device->remoteIdentityResolvingKey.key, KEY_SIZE);
    (void)memcpy_s(param.localIrk, KEY_SIZE, g_localIdentityResolvingKey.key, KEY_SIZE);
    HCI_LeAddDeviceToResolvingList(&param);
}

static void BtmSetPrivacyMode(const BtmLePairedDevice *device)
{
    uint8_t peerIdentityAddressType = HCI_PEER_ADDR_TYPE_PUBLIC;
    if (device->remoteIdentityAddress.type == BT_RANDOM_DEVICE_ADDRESS ||
        device->remoteIdentityAddress.type == BT_RANDOM_IDENTITY_ADDRESS) {
        peerIdentityAddressType = HCI_PEER_ADDR_TYPE_RANDOM;
    }

    HciLeSetPrivacyModeParam param = {
        .peerIdentityAddressType = peerIdentityAddressType,
        .peerIdentityAddress = {.raw = {0}},
        .privacyMode = HCI_DEVICE_PRIVACY_MODE,
    };
    (void)memcpy_s(param.peerIdentityAddress.raw, BT_ADDRESS_SIZE, device->remoteIdentityAddress.addr, BT_ADDRESS_SIZE);

    HCI_LeSetPrivacyMode(&param);
}

static void BtmRemoveFromResolvingList(const BtmLePairedDevice *device)
{
    uint8_t peerIdentityAddrType = HCI_PEER_IDENTITY_ADDRESS_TYPE_PUBLIC;
    if (device->remoteIdentityAddress.type == BT_RANDOM_DEVICE_ADDRESS ||
        device->remoteIdentityAddress.type == BT_RANDOM_IDENTITY_ADDRESS) {
        peerIdentityAddrType = HCI_PEER_IDENTITY_ADDRESS_TYPE_RANDOM;
    }
    HciLeRemoveDeviceFromResolvingListParam param = {
        .peerIdentityAddrType = peerIdentityAddrType,
        .peerIdentityAddress = {.raw = {0}},
    };
    (void)memcpy_s(param.peerIdentityAddress.raw, BT_ADDRESS_SIZE, device->remoteIdentityAddress.addr, BT_ADDRESS_SIZE);
    HCI_LeRemoveDeviceFromResolvingList(&param);
}

static bool IsSameBtAddr(const BtAddr *addr1, const BtAddr *addr2)
{
    bool isSame = true;

    for (uint8_t i = 0; i < BT_ADDRESS_SIZE; i++) {
        if (addr1->addr[i] != addr2->addr[i]) {
            isSame = false;
            break;
        }
    }

    return isSame;
}

static bool IsZeroAddress(const uint8_t addr[BT_ADDRESS_SIZE])
{
    bool isZeroAddress = true;
    for (uint8_t i = 0; i < BT_ADDRESS_SIZE; i++) {
        if (addr[i] != 0) {
            isZeroAddress = false;
            break;
        }
    }
    return isZeroAddress;
}

static BtmLePairedDeviceBlock *BtmFindLePairedDeviceBlockByAddress(const BtAddr *addr)
{
    BtmLePairedDeviceBlock *block = NULL;

    ListNode *node = ListGetFirstNode(g_lePairedDevices);
    while (node != NULL) {
        block = ListGetNodeData(node);
        if (IsSameBtAddr(&block->pairedInfo.addr, addr)) {
            break;
        } else {
            block = NULL;
        }

        node = ListGetNextNode(node);
    }

    return block;
}

static BtmLePairedDeviceBlock *BtmFindLePairedDeviceBlockByRemoteIdentityAddress(const BtAddr *addr)
{
    BtmLePairedDeviceBlock *block = NULL;

    ListNode *node = ListGetFirstNode(g_lePairedDevices);
    while (node != NULL) {
        block = ListGetNodeData(node);
        if (IsSameBtAddr(&block->pairedInfo.remoteIdentityAddress, addr)) {
            break;
        } else {
            block = NULL;
        }

        node = ListGetNextNode(node);
    }

    return block;
}

void BtmInitLeSecurity()
{
    g_lePairedDevices = ListCreate(BtmFreeLePairedDeviceBlock);
    g_lePairedDevicesLock = MutexCreate();

    g_ownAddressTypeLock = MutexCreate();
    g_randomAddressLock = MutexCreate();

    g_ownAddressType = OWN_ADDRESS_TYPE_PUBLIC;

    g_status = STATUS_INITIALIZED;
}

void BtmCloseLeSecurity()
{
    g_status = STATUS_NONE;

    if (g_lePairedDevices != NULL) {
        ListDelete(g_lePairedDevices);
        g_lePairedDevices = NULL;
    }

    if (g_lePairedDevicesLock != NULL) {
        MutexDelete(g_lePairedDevicesLock);
        g_lePairedDevicesLock = NULL;
    }

    if (g_ownAddressTypeLock != NULL) {
        MutexDelete(g_ownAddressTypeLock);
        g_ownAddressTypeLock = NULL;
    }

    if (g_randomAddressLock != NULL) {
        MutexDelete(g_randomAddressLock);
        g_randomAddressLock = NULL;
    }
}

void BtmStartLeSecurity()
{
    /* Precondition: BtmStopLeSecurity has released every paired-device block, so
     * the record list is empty here; record state such as inResolvingList never
     * survives a disable/enable cycle. */
    g_resolvingListSize = 0;
    if (BTM_IsControllerSupportLlPrivacy()) {
        uint8_t resolvingListSize = 0;
        int result = BtmGetResolvingListSize(&resolvingListSize);
        if (result == BT_SUCCESS) {
            g_resolvingListSize = resolvingListSize;
        }

        HCI_LeClearResolvingList();
        g_deviceCountInResolvingList = 0;
        BtmEnableAddressResolution();
    }

    g_ownAddressType = OWN_ADDRESS_TYPE_PUBLIC;
}

void BtmStopLeSecurity()
{
    MutexLock(g_lePairedDevicesLock);
    ListClear(g_lePairedDevices);
    MutexUnlock(g_lePairedDevicesLock);
}

static void BtmAddOrMergeLePairedDeviceLocked(const BtmLePairedDevice *device);

void BTM_SetLePairedDevices(const BtmLePairedDevice *pairedDevices, uint16_t count)
{
    if (!IS_INITIALIZED()) {
        return;
    }

    MutexLock(g_lePairedDevicesLock);

    BtmStopAutoConnection();

    ListClear(g_lePairedDevices);
    g_deviceCountInResolvingList = 0;

    if (BTM_IsControllerSupportLlPrivacy()) {
        BtmDisableAddressResolution();
        HCI_LeClearResolvingList();
    }

    /* Batch-rebuild symmetric with the single-delete path (7885 F2/W1): the
     * Filter Accept List is a persistent table programmed at bond time, so a
     * rebuild must clear it before the merge loop re-adds each kept bond's
     * entry; otherwise deleted bonds leave ghost auto-connect entries. */
    BtmClearWhiteList();

    for (uint16_t i = 0; i < count; i++) {
        BtmAddOrMergeLePairedDeviceLocked(pairedDevices + i);
    }

    if (BTM_IsControllerSupportLlPrivacy()) {
        BtmEnableAddressResolution();
    }

    BtmStartAutoConnection();

    MutexUnlock(g_lePairedDevicesLock);
}

/* Unit 1 merge core (7885): identity-keyed dedup shared by BTM_AddLePairedDevice
 * and BTM_SetLePairedDevices. Caller holds g_lePairedDevicesLock and owns the
 * batch stop/start and address-resolution toggles. Never notifies bond state -
 * merges must stay silent (duplicated ghost records collapse into one block). */
static void BtmAddOrMergeLePairedDeviceLocked(const BtmLePairedDevice *device)
{
    BtmLePairedDeviceBlock *block = NULL;
    bool identityHit = false;
    bool addrHit = false;
    bool isNew = false;

    if (!IsZeroAddress(device->remoteIdentityAddress.addr)) {
        block = BtmFindLePairedDeviceBlockByRemoteIdentityAddress(&device->remoteIdentityAddress);
        if (block != NULL) {
            identityHit = true;
        } else {
            block = BtmFindLePairedDeviceBlockByAddress(&device->addr);
            addrHit = (block != NULL);
        }
    } else {
        block = BtmFindLePairedDeviceBlockByAddress(&device->addr);
        addrHit = (block != NULL);
    }

    if (block == NULL) {
        block = BtmAllocLePairedDeviceBlock(device);
        if (block == NULL) {
            return;
        }
        ListAddLast(g_lePairedDevices, block);
        isNew = true;
    } else {
        bool inResolvingList = block->inResolvingList;
        /* A re-pair that rotates the identity address or IRK must first drop the
         * controller-side entries of the old identity (FAL/RL key by peer
         * identity, HCI 7.8.17/7.8.39); the refresh below then reprograms the
         * new identity through the normal add paths. */
        bool identityChanged = !IsZeroAddress(block->pairedInfo.remoteIdentityAddress.addr) &&
            (memcmp(block->pairedInfo.remoteIdentityAddress.addr, device->remoteIdentityAddress.addr,
                BT_ADDRESS_SIZE) != 0 ||
            block->pairedInfo.remoteIdentityAddress.type != device->remoteIdentityAddress.type ||
            memcmp(block->pairedInfo.remoteIdentityResolvingKey.key, device->remoteIdentityResolvingKey.key,
                sizeof(BtmKey)) != 0);
        if (identityChanged) {
            if (block->inResolvingList) {
                BtmRemoveFromResolvingList(&block->pairedInfo);
                g_deviceCountInResolvingList--;
            }
            BtAddr oldFal = block->pairedInfo.addr;
            if (!IsZeroAddress(block->pairedInfo.remoteIdentityAddress.addr)) {
                oldFal = block->pairedInfo.remoteIdentityAddress;
            }
            uint8_t oldFalType = (oldFal.type == BT_PUBLIC_DEVICE_ADDRESS) ? WHITE_LIST_ADDRESS_TYPE_PUBLIC
                                                                          : WHITE_LIST_ADDRESS_TYPE_RANDOM;
            BtmRemoveDeviceFromWhiteList(oldFalType, &oldFal);
        }
        /* Full refresh (latest address, IRK, keys). */
        block->pairedInfo = *device;
        block->currentAddr = device->addr;
        block->inResolvingList = identityChanged ? false : inResolvingList;
    }

    /* 7885 W1: mirror the bond into the Filter Accept List for auto reconnect.
     * FAL carries the identity address (LL privacy pairing, Core 6.0 Vol 6
     * Part B 4.3.4): the controller resolves the peer RPA before FAL match.
     * Duplicate (BT_BAD_STATUS) is the idempotent-success case; a full FAL
     * (BT_OPERATION_FAILED) degrades this device to directed reconnect. */
    BtAddr falAddress = block->pairedInfo.addr;
    if (!IsZeroAddress(block->pairedInfo.remoteIdentityAddress.addr)) {
        falAddress = block->pairedInfo.remoteIdentityAddress;
    }
    uint8_t falAddressType =
        (falAddress.type == BT_PUBLIC_DEVICE_ADDRESS) ? WHITE_LIST_ADDRESS_TYPE_PUBLIC : WHITE_LIST_ADDRESS_TYPE_RANDOM;
    int falResult = BtmAddDeviceToWhiteList(falAddressType, &falAddress);
    if (falResult == BT_OPERATION_FAILED) {
        char anonAddr[BT_LOG_ADDR_STR_LEN];
        BtLogAnonAddrFormat(anonAddr, falAddress.addr);
        LOG_WARN("7885 FAL full, device degrades to directed reconnect addr=%{public}s",
            anonAddr);
    }

    if (IsZeroAddress(block->pairedInfo.remoteIdentityAddress.addr)) {
        block->inResolvingList = false;
        return;
    }
    if (block->inResolvingList) {
        return;
    }
    if (!BTM_IsControllerSupportLlPrivacy() || g_deviceCountInResolvingList >= g_resolvingListSize) {
        return;
    }
    BtmAddToResolvingList(&block->pairedInfo);
    block->inResolvingList = true;
    g_deviceCountInResolvingList++;
    if (BtmIsControllerSupportedLeSetPrivacyMode()) {
        BtmSetPrivacyMode(&block->pairedInfo);
    }
}

void BTM_AddLePairedDevice(const BtmLePairedDevice *device)
{
    if (device == NULL) {
        return;
    }

    if (!IS_INITIALIZED()) {
        return;
    }

    /* Lock order: g_aclListLock before g_lePairedDevicesLock. */
    uint16_t connectedHandle = 0;
    bool peerConnected = BtmGetLeAclHandleByAddress(&device->addr, &connectedHandle) == BT_SUCCESS;
    if (!peerConnected && !IsZeroAddress(device->remoteIdentityAddress.addr)) {
        peerConnected =
            BtmGetLeAclHandleByAddress(&device->remoteIdentityAddress, &connectedHandle) == BT_SUCCESS;
    }

    MutexLock(g_lePairedDevicesLock);

    BtmStopAutoConnection();
    if (BTM_IsControllerSupportLlPrivacy()) {
        BtmDisableAddressResolution();
    }

    int devicesBefore = ListGetSize(g_lePairedDevices);
    BtmAddOrMergeLePairedDeviceLocked(device);

    if (BTM_IsControllerSupportLlPrivacy()) {
        BtmEnableAddressResolution();
    }
    /* Skip only when the connected peer is the sole whitelist entry. */
    if (!peerConnected || BtmGetDeviceCountInWhiteList() > 1) {
        BtmStartAutoConnection();
    }

    char anonAddr[BT_LOG_ADDR_STR_LEN];
    BtLogAnonAddrFormat(anonAddr, device->addr.addr);
    LOG_WARN("add-paired merged=%{public}d devices=%{public}u resolvingUsed=%{public}u/%{public}u "
             "addr=%{public}s",
        (ListGetSize(g_lePairedDevices) == devicesBefore) ? 1 : 0,
        ListGetSize(g_lePairedDevices), g_deviceCountInResolvingList, g_resolvingListSize,
        anonAddr);

    MutexUnlock(g_lePairedDevicesLock);
}

void BTM_RemoveLePairedDevice(const BtAddr *addr)
{
    if (addr == NULL) {
        return;
    }

    if (!IS_INITIALIZED()) {
        return;
    }

    MutexLock(g_lePairedDevicesLock);

    /* 7885 F2/W1-symmetric FAL removal. The stop/start pair mirrors the Add and
     * Set paths: HCI 7.8.16 forbids FAL edits while an initiator filter policy
     * using the FAL has a create pending. */
    BtmStopAutoConnection();
    if (BTM_IsControllerSupportLlPrivacy()) {
        BtmDisableAddressResolution();
    }

    BtmLePairedDeviceBlock *block = BtmFindLePairedDeviceBlockByAddress(addr);
    if (block != NULL) {
        if (block->inResolvingList) {
            BtmRemoveFromResolvingList(&block->pairedInfo);
            g_deviceCountInResolvingList--;
        }
        BtAddr falAddress = block->pairedInfo.addr;
        if (!IsZeroAddress(block->pairedInfo.remoteIdentityAddress.addr)) {
            falAddress = block->pairedInfo.remoteIdentityAddress;
        }
        uint8_t falAddressType = (falAddress.type == BT_PUBLIC_DEVICE_ADDRESS) ? WHITE_LIST_ADDRESS_TYPE_PUBLIC
                                                                               : WHITE_LIST_ADDRESS_TYPE_RANDOM;
        BtmRemoveDeviceFromWhiteList(falAddressType, &falAddress);
        ListRemoveNode(g_lePairedDevices, block);
    }

    if (BTM_IsControllerSupportLlPrivacy()) {
        BtmEnableAddressResolution();
    }
    BtmStartAutoConnection();

    MutexUnlock(g_lePairedDevicesLock);
}

void BTM_SetLocalIdentityResolvingKey(const BtmKey *key)
{
    if (key == NULL) {
        return;
    }

    if (!IS_INITIALIZED()) {
        return;
    }

    g_localIdentityResolvingKey = *key;
}

int BTM_GetLocalIdentityResolvingKey(BtmKey *irk)
{
    if (irk == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    *irk = g_localIdentityResolvingKey;
    return BT_SUCCESS;
}

int BTM_GetRemoteIdentityResolvingKey(const BtAddr *addr, BtmKey *irk)
{
    if (addr == NULL || irk == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    int result = BT_SUCCESS;
    MutexLock(g_lePairedDevicesLock);

    BtmLePairedDeviceBlock *block = BtmFindLePairedDeviceBlockByAddress(addr);
    if (block != NULL) {
        *irk = block->pairedInfo.remoteIdentityResolvingKey;
    } else {
        result = BT_BAD_STATUS;
    }

    MutexUnlock(g_lePairedDevicesLock);
    return result;
}

int BTM_GetAllRemoteIdentityResolvingKey(BtmIdentityResolvingKey **irks, uint16_t *count)
{
    if (irks == NULL || count == 0) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    MutexLock(g_lePairedDevicesLock);

    uint8_t devCount = ListGetSize(g_lePairedDevices);
    if (devCount) {
        BtmIdentityResolvingKey *devIrks = MEM_MALLOC.alloc(sizeof(BtmIdentityResolvingKey) * devCount);
        if (devIrks != NULL) {
            uint16_t index = 0;
            BtmLePairedDeviceBlock *block = NULL;
            ListNode *node = ListGetFirstNode(g_lePairedDevices);
            while (node != NULL) {
                block = ListGetNodeData(node);
                devIrks[index].addr = block->pairedInfo.addr;
                devIrks[index].irk = block->pairedInfo.remoteIdentityResolvingKey;
                node = ListGetNextNode(node);
                index++;
            }

            *irks = devIrks;
            *count = devCount;
        }
    } else {
        *irks = NULL;
        *count = 0;
    }

    MutexUnlock(g_lePairedDevicesLock);
    return BT_SUCCESS;
}

int BTM_GetAllPairedDevices(BtmLePairedDevice **devices, uint16_t *count)
{
    if ((devices == NULL) || (count == NULL)) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    MutexLock(g_lePairedDevicesLock);

    uint8_t devCount = ListGetSize(g_lePairedDevices);
    if (devCount) {
        BtmLePairedDevice *devices_ = MEM_MALLOC.alloc(sizeof(BtmLePairedDevice) * devCount);
        if (devices_ != NULL) {
            uint16_t index = 0;
            BtmLePairedDeviceBlock *block = NULL;
            ListNode *node = ListGetFirstNode(g_lePairedDevices);
            while (node != NULL) {
                block = ListGetNodeData(node);
                devices_[index] = block->pairedInfo;
                node = ListGetNextNode(node);
                index++;
            }

            *devices = devices_;
            *count = devCount;
        }
    } else {
        *devices = NULL;
        *count = 0;
    }

    MutexUnlock(g_lePairedDevicesLock);

    return BT_SUCCESS;
}

int BTM_UpdateCurrentRemoteAddress(const BtAddr *pairedAddr, const BtAddr *currentAddr)
{
    if (pairedAddr == NULL || currentAddr == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    int result = BT_SUCCESS;

    MutexLock(g_lePairedDevicesLock);

    BtmLePairedDeviceBlock *block = BtmFindLePairedDeviceBlockByAddress(pairedAddr);
    if (block != NULL) {
        block->currentAddr = *currentAddr;
    } else {
        result = BT_BAD_STATUS;
    }

    MutexUnlock(g_lePairedDevicesLock);

    return result;
}

int BTM_GetCurrentRemoteAddress(const BtAddr *pairedAddr, BtAddr *currentAddr)
{
    if (pairedAddr == NULL || currentAddr == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    int result = BT_SUCCESS;

    MutexLock(g_lePairedDevicesLock);

    BtmLePairedDeviceBlock *block = BtmFindLePairedDeviceBlockByAddress(pairedAddr);
    if (block != NULL) {
        *currentAddr = block->currentAddr;
    } else {
        result = BT_BAD_STATUS;
    }

    MutexUnlock(g_lePairedDevicesLock);

    return result;
}

void BTM_SetOwnAddressType(uint32_t ownAddressType)
{
    MutexLock(g_ownAddressTypeLock);
    g_ownAddressType = ownAddressType;
    MutexUnlock(g_ownAddressTypeLock);
}

uint8_t BTM_GetOwnAddressType()
{
    MutexLock(g_ownAddressTypeLock);
    uint8_t type = g_ownAddressType;
    MutexUnlock(g_ownAddressTypeLock);
    return type;
}

int BTM_GetRemoteIdentityAddress(const BtAddr *addr, BtAddr *identityAddress)
{
    if (addr == NULL && identityAddress == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    int result = BT_SUCCESS;

    MutexLock(g_lePairedDevicesLock);

    BtmLePairedDeviceBlock *block = BtmFindLePairedDeviceBlockByAddress(addr);
    if (block != NULL) {
        *identityAddress = block->pairedInfo.remoteIdentityAddress;
    } else {
        result = BT_BAD_STATUS;
    }

    MutexUnlock(g_lePairedDevicesLock);

    return result;
}

int BTM_GetPairdAddressFromRemoteIdentityAddress(const BtAddr *identityAddress, BtAddr *addr)
{
    if (addr == NULL || identityAddress == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    int result = BT_SUCCESS;

    MutexLock(g_lePairedDevicesLock);

    BtmLePairedDeviceBlock *block = BtmFindLePairedDeviceBlockByRemoteIdentityAddress(identityAddress);
    if (block != NULL) {
        *addr = block->pairedInfo.addr;
    } else {
        result = BT_BAD_STATUS;
    }

    MutexUnlock(g_lePairedDevicesLock);

    return result;
}

bool BTM_IsDeviceInResolvingList(const BtAddr *addr)
{
    if (addr == NULL) {
        return false;
    }

    if (!IS_INITIALIZED()) {
        return false;
    }

    bool inResolvingList = false;

    MutexLock(g_lePairedDevicesLock);

    BtmLePairedDeviceBlock *block = BtmFindLePairedDeviceBlockByAddress(addr);
    if (block != NULL) {
        inResolvingList = block->inResolvingList;
    }

    MutexUnlock(g_lePairedDevicesLock);

    return inResolvingList;
}

bool BtmIsLeBondIdentityAddress(const BtAddr *addr)
{
    if (addr == NULL || !IS_INITIALIZED()) {
        return false;
    }

    MutexLock(g_lePairedDevicesLock);

    BtmLePairedDeviceBlock *block = BtmFindLePairedDeviceBlockByAddress(addr);
    if (block == NULL) {
        block = BtmFindLePairedDeviceBlockByRemoteIdentityAddress(addr);
    }
    /* A bond that already fell back to the plain form stays plain: the
     * identity-form create is known to wedge for this peer. */
    bool isIdentity = (block != NULL) && !block->plainConnectOnly &&
                      !IsZeroAddress(block->pairedInfo.remoteIdentityAddress.addr) &&
                      block->inResolvingList;

    MutexUnlock(g_lePairedDevicesLock);

    return isIdentity;
}

void BtmMarkLeBondPlainConnectOnly(const BtAddr *addr)
{
    if (addr == NULL || !IS_INITIALIZED()) {
        return;
    }

    MutexLock(g_lePairedDevicesLock);

    BtmLePairedDeviceBlock *block = BtmFindLePairedDeviceBlockByAddress(addr);
    if (block == NULL) {
        block = BtmFindLePairedDeviceBlockByRemoteIdentityAddress(addr);
    }
    if (block != NULL) {
        block->plainConnectOnly = true;
    }

    MutexUnlock(g_lePairedDevicesLock);
}

bool BtmIsLeBondedDevice(const BtAddr *addr)
{
    if (addr == NULL || !IS_INITIALIZED()) {
        return false;
    }

    MutexLock(g_lePairedDevicesLock);

    BtmLePairedDeviceBlock *block = BtmFindLePairedDeviceBlockByAddress(addr);
    if (block == NULL) {
        block = BtmFindLePairedDeviceBlockByRemoteIdentityAddress(addr);
    }
    bool bonded = (block != NULL);

    MutexUnlock(g_lePairedDevicesLock);

    return bonded;
}

int BTM_ConvertToPairedAddress(const BtAddr *addr, BtAddr *pairedAddress)
{
    if (addr == NULL || pairedAddress == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    int result = BT_BAD_STATUS;

    MutexLock(g_lePairedDevicesLock);

    BtmLePairedDeviceBlock *block = NULL;

    ListNode *node = ListGetFirstNode(g_lePairedDevices);
    while (node != NULL) {
        block = ListGetNodeData(node);
        if (IsSameBtAddr(&block->currentAddr, addr)) {
            *pairedAddress = block->pairedInfo.addr;
            result = BT_SUCCESS;
            break;
        } else if (IsSameBtAddr(&block->pairedInfo.remoteIdentityAddress, addr)) {
            *pairedAddress = block->pairedInfo.addr;
            result = BT_SUCCESS;
            break;
        } else if (SMP_ResolveRPA(addr->addr, block->pairedInfo.remoteIdentityResolvingKey.key) ==
                   SMP_RESOLVE_RPA_RESULT_YES) {
            *pairedAddress = block->pairedInfo.addr;
            result = BT_SUCCESS;
            break;
        }

        node = ListGetNextNode(node);
    }

    MutexUnlock(g_lePairedDevicesLock);

    return result;
}

int BTM_SetLeRandomAddress(const BtAddr *addr)
{
    if (addr == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    BtmStopAutoConnection();

    HciLeSetRandomAddressParam param = {
        .randomAddress = {0},
    };
    (void)memcpy_s(param.randomAddress, BT_ADDRESS_SIZE, addr->addr, BT_ADDRESS_SIZE);

    int result = HCI_LeSetRandomAddress(&param);
    if (result == BT_SUCCESS) {
        MutexLock(g_randomAddressLock);
        g_randomAddress = *addr;
        MutexUnlock(g_randomAddressLock);
    }

    BtmStartAutoConnection();
    return result;
}

int BTM_GetLeRandomAddress(BtAddr *addr)
{
    if (addr == NULL) {
        return BT_BAD_PARAM;
    }

    if (!IS_INITIALIZED()) {
        return BT_BAD_STATUS;
    }

    MutexLock(g_randomAddressLock);
    *addr = g_randomAddress;
    MutexUnlock(g_randomAddressLock);
    return BT_SUCCESS;
}
