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

#include "btm_controller.h"

#include <securec.h>
#include <stdatomic.h>

#include "btstack.h"
#include "hci/hci.h"
#include "hci/hci_le_controller_5_0.h"
#include "hci/hci_le_controller_6_0.h"
#include "hci/hci_def.h"
#include "hci/hci_error.h"
#include "log.h"
#include "platform/include/allocator.h"
#include "platform/include/event.h"
#include "platform/include/mutex.h"

#include "btm.h"

#define WAIT_CMD_TIMEOUT 15000

#define EXTENDED_FEATURES_PAGE_2 2

#define LE_DEFAULT_MAX_TX_OCTETS 0x001B
#define LE_DEFAULT_MAX_TX_TIME 0x0148
#define LE_DEFAULT_MAX_RX_OCTETS 0x001B
#define LE_DEFAULT_MAX_RX_TIME 0x0148

// Core Spec v5.0 valid ranges for LE Read Maximum Data Length (HCI_LE_Read_Maximum_Data_Length).
#define LE_MAX_TX_OCTETS_MAX 0x00FB
#define LE_MAX_TX_TIME_MAX 0x4290
#define LE_MAX_RX_OCTETS_MAX 0x00FB
#define LE_MAX_RX_TIME_MAX 0x4290

#define CHECK_RESULT_BREAK(x) \
    if ((x) != BT_SUCCESS) { \
        break;                \
    }

// Setup Controller
static HciEventCallbacks g_hciEventCallbacks;

static Event *g_waitSetupController = NULL;

static HciResetReturnParam g_hciResetResult;
static HciReadBufferSizeReturnParam g_readBufferSizeResult;
static HciHostBufferSizeReturnParam g_hostBufferSizeResult;
static HciReadLocalVersionInformationReturnParam g_readLocalVersionResult;
static HciReadBdAddrReturnParam g_readBdAddrResult;
static HciReadLocalSupportedCommandsReturnParam g_readLocalSupportedCommandsResult;
static HciReadLocalSupportedFeaturesReturnParam g_readLocalSupportedFeaturesResult;
static HciSetEventMaskReturnParam g_setEventMaskResult;
static HciSetMinEncryptionKeySizeReturnParam g_setMinEncryptionKeySizeResult;
static HciSetEventMaskPage2ReturnParam g_setEventMaskPage2Result;
static uint8_t g_readLocalSupportedCodecsResult;
static BtmLocalSupportedCodecs g_localSupportedCodecs;
// Deep-copy buffers for BTM_GetLocalSupportedCodecs. The getter copies the codec
// lists under g_btmControllerLock so callers never observe pointers that
// BtmCloseController may free concurrently. The copy is only valid until the next
// call to BTM_GetLocalSupportedCodecs. HCI count fields are uint8, so 255 entries
// (UINT8_MAX) bound both lists.
#define BTM_LOCAL_SUPPORTED_CODECS_MAX (255)
static uint8_t g_localSupportedCodecsCopy[BTM_LOCAL_SUPPORTED_CODECS_MAX];
static BtmVendorSpecificCodec g_localVendorSpecificCodecsCopy[BTM_LOCAL_SUPPORTED_CODECS_MAX];
static HciReadLocalExtendedFeaturesReturnParam g_readLocalExtendedFeaturesResult[MAX_EXTENED_FEATURES_PAGE_COUNT];
static HciWriteLeHostSupportReturnParam g_writeLeHostSupportedResult;

static HciLeReadBufferSizeReturnParam g_leReadBufferSizeResult;
static HciLeReadLocalSupportedFeaturesReturnParam g_leReadLocalSupportedFeaturesResult;
// 0x0087 248-byte local feature cache; stays zeroed (pages 1..10 == 0) when
// page 0 bit 63 is clear, so page-1 getters read false like the pre-BT6.0 baseline.
static HciLeReadAllLocalSupportedFeaturesReturnParam g_leReadAllLocalSupportedFeaturesResult;
static HciLeSetEventMaskReturnParam g_leSetEventMaskResult;
static HciLeSetHostFeatureReturnParam g_leSetHostFeatureResult;
// Local monotonic sequence number tagging the setup commands that share g_waitSetupController
// (BtmLeSetEventMask / BtmLeSetHostFeature). Each send captures its own seq; the completion
// callbacks tag the result globals with the seq of the command whose answer the HCI layer
// dispatched (opcode-only, see BtmControllerOnLeSetEventMaskComplete), and the wait loops
// accept a result only when the seq matches the one captured at send time. A wake-up tagged
// with a different seq is a stale completion of a predecessor command and is absorbed (the
// loop keeps waiting) instead of being misattributed to the command in flight.
// Atomics: the seq is written by the service thread (++ at send time) and read by the Stack
// thread's completion callbacks, which tag their result with it; the result seqs are written
// by those callbacks and read by the service thread's wait loops. Plain 32-bit accesses
// would not tear but could see stale values; atomics keep the tag exchange defined.
static _Atomic uint32_t g_setupCmdSeq = 0;
static _Atomic uint32_t g_leSetEventMaskResultSeq = 0;
static _Atomic uint32_t g_leSetHostFeatureResultSeq = 0;
static HciLeReadWhiteListSizeReturnParam g_leReadWhiteListSizeResult;
static HciLeReadResolvingListSizeReturnParam g_leReadResolvingListSizeResult;
// Stores the LE Read Antenna Information result (7.8.87). Written exactly once
// during controller setup (BtmLeReadAntennaInformation, on the Stack thread)
// when the controller supports antenna switching (Bits 21/22); BtmCloseController
// never touches it. The Stack-thread write happens-before any other thread can
// reach the BTM API, so BTM_GetLeAntennaInformation may read it lock-free; it
// returns BT_BAD_STATUS until a successful read fills it.
static HciLeReadAntennaInformationReturnParam g_leReadAntennaInformationResult = {
    .status = HCI_HARDWARE_FAILURE,
};

// Serializes BTM_GetLocalSupportedCodecs against BtmCloseController: both hold
// this lock while touching g_localSupportedCodecs / its copy buffers, so callers
// never read codec lists that BtmCloseController is freeing concurrently.
static Mutex *g_btmControllerLock = NULL;

// Guards the g_leReadMaximumDataLength{Pending,Valid,Result} state so concurrent
// BTM_LeReadMaximumDataLength callers cannot issue duplicate HCI reads or observe
// a half-updated result (see BtmLeReadMaximumDataLength).
static Mutex *g_leReadMaximumDataLengthMutex = NULL;
static bool g_leReadMaximumDataLengthPending = false;
static bool g_leReadMaximumDataLengthValid = false;
// Stores the controller's supported max TX/RX PDU octets and air time.
static HciLeReadMaximumDataLengthReturnParam g_leReadMaximumDataLengthResult = {
    .status = HCI_HARDWARE_FAILURE,
};

static void BtmControllerOnResetComplete(const HciResetReturnParam *returnParam)
{
    g_hciResetResult = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnReadBufferSizeComplete(const HciReadBufferSizeReturnParam *returnParam)
{
    g_readBufferSizeResult = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnHostBufferSizeComplete(const HciHostBufferSizeReturnParam *returnParam)
{
    g_hostBufferSizeResult = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnReadLocalVersionInformationComplete(
    const HciReadLocalVersionInformationReturnParam *returnParam)
{
    g_readLocalVersionResult = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnReadBdAddrComplete(const HciReadBdAddrReturnParam *returnParam)
{
    g_readBdAddrResult = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnReadLocalSupportedCommandsComplete(
    const HciReadLocalSupportedCommandsReturnParam *returnParam)
{
    g_readLocalSupportedCommandsResult = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnReadLocalSupportedFeaturesComplete(
    const HciReadLocalSupportedFeaturesReturnParam *returnParam)
{
    g_readLocalSupportedFeaturesResult = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnReadLocalExtendedFeaturesComplete(const HciReadLocalExtendedFeaturesReturnParam *returnParam)
{
    if (returnParam->pageNumber < MAX_EXTENED_FEATURES_PAGE_COUNT) {
        g_readLocalExtendedFeaturesResult[returnParam->pageNumber] = *returnParam;
    }
    EventSet(g_waitSetupController);
}

static void BtmControllerOnSetEventMaskComplete(const HciSetEventMaskReturnParam *returnParam)
{
    g_setEventMaskResult = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnSetMinEncryptionKeySizeComplete(const HciSetMinEncryptionKeySizeReturnParam *returnParam)
{
    g_setMinEncryptionKeySizeResult = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnSetEventMaskPage2Complete(const HciSetEventMaskPage2ReturnParam *returnParam)
{
    g_setEventMaskPage2Result = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerClearLocalSupportedCodecs(void)
{
    if (g_localSupportedCodecs.supportedCodecs != NULL) {
        MEM_MALLOC.free(g_localSupportedCodecs.supportedCodecs);
        g_localSupportedCodecs.supportedCodecs = NULL;
    }
    if (g_localSupportedCodecs.vendorSpecificCodecs != NULL) {
        MEM_MALLOC.free(g_localSupportedCodecs.vendorSpecificCodecs);
        g_localSupportedCodecs.vendorSpecificCodecs = NULL;
    }
    g_localSupportedCodecs.numberOfSupportedCodecs = 0;
    g_localSupportedCodecs.numberOfSupportedVendorSpecificCodecs = 0;
    g_readLocalSupportedCodecsResult = HCI_HARDWARE_FAILURE;
}

static void BtmControllerCopySupportedCodecs(const HciReadLocalSupportedCodecsReturnParam *returnParam)
{
    if (returnParam == NULL) {
        g_readLocalSupportedCodecsResult = HCI_HARDWARE_FAILURE;
        return;
    }
    if (g_localSupportedCodecs.supportedCodecs != NULL) {
        MEM_MALLOC.free(g_localSupportedCodecs.supportedCodecs);
    }
    g_localSupportedCodecs.supportedCodecs = NULL;
    g_localSupportedCodecs.numberOfSupportedCodecs = 0;

    if (returnParam->numberOfSupportedCodecs == 0) {
        return;
    }

    if (returnParam->supportedCodecs == NULL) {
        g_readLocalSupportedCodecsResult = HCI_HARDWARE_FAILURE;
        return;
    }

    g_localSupportedCodecs.supportedCodecs =
        MEM_MALLOC.alloc(sizeof(uint8_t) * returnParam->numberOfSupportedCodecs);
    if (g_localSupportedCodecs.supportedCodecs == NULL) {
        g_readLocalSupportedCodecsResult = HCI_HARDWARE_FAILURE;
        return;
    }
    g_localSupportedCodecs.numberOfSupportedCodecs = returnParam->numberOfSupportedCodecs;
    for (uint8_t i = 0; i < g_localSupportedCodecs.numberOfSupportedCodecs; i++) {
        g_localSupportedCodecs.supportedCodecs[i] = returnParam->supportedCodecs[i];
    }
}

static void BtmControllerCopyVendorSpecificCodecs(const HciReadLocalSupportedCodecsReturnParam *returnParam)
{
    if (returnParam == NULL) {
        g_readLocalSupportedCodecsResult = HCI_HARDWARE_FAILURE;
        return;
    }
    if (g_localSupportedCodecs.vendorSpecificCodecs != NULL) {
        MEM_MALLOC.free(g_localSupportedCodecs.vendorSpecificCodecs);
    }
    g_localSupportedCodecs.vendorSpecificCodecs = NULL;
    g_localSupportedCodecs.numberOfSupportedVendorSpecificCodecs = 0;

    if (returnParam->numberOfSupportedVendorSpecificCodecs == 0) {
        return;
    }

    if (returnParam->vendorSpecificCodecs == NULL) {
        g_readLocalSupportedCodecsResult = HCI_HARDWARE_FAILURE;
        return;
    }

    g_localSupportedCodecs.vendorSpecificCodecs = MEM_MALLOC.alloc(
        sizeof(BtmVendorSpecificCodec) * returnParam->numberOfSupportedVendorSpecificCodecs);
    if (g_localSupportedCodecs.vendorSpecificCodecs == NULL) {
        g_readLocalSupportedCodecsResult = HCI_HARDWARE_FAILURE;
        return;
    }
    g_localSupportedCodecs.numberOfSupportedVendorSpecificCodecs = returnParam->numberOfSupportedVendorSpecificCodecs;
    for (uint8_t i = 0; i < g_localSupportedCodecs.numberOfSupportedVendorSpecificCodecs; i++) {
        g_localSupportedCodecs.vendorSpecificCodecs[i].companyID =
            returnParam->vendorSpecificCodecs[i].companyID;
        g_localSupportedCodecs.vendorSpecificCodecs[i].vendorDefinedCodecID =
            returnParam->vendorSpecificCodecs[i].vendorDefinedCodecID;
    }
}

static void BtmControllerOnReadLocalSupportedCodecs(const HciReadLocalSupportedCodecsReturnParam *returnParam)
{
    if (g_btmControllerLock != NULL) {
        MutexLock(g_btmControllerLock);
    }

    g_readLocalSupportedCodecsResult = returnParam->status;
    if (g_readLocalSupportedCodecsResult == HCI_SUCCESS) {
        BtmControllerCopySupportedCodecs(returnParam);
        BtmControllerCopyVendorSpecificCodecs(returnParam);
    }

    if (g_btmControllerLock != NULL) {
        MutexUnlock(g_btmControllerLock);
    }

    EventSet(g_waitSetupController);
}

static void BtmControllerOnLeReadBufferSizeComplete(const HciLeReadBufferSizeReturnParam *returnParam)
{
    g_leReadBufferSizeResult = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnLeReadLocalSupportedFeaturesComplete(
    const HciLeReadLocalSupportedFeaturesReturnParam *returnParam)
{
    if (returnParam == NULL) {
        // Wake the bring-up wait loop anyway so a lost completion cannot hang
        // the controller setup.
        EventSet(g_waitSetupController);
        return;
    }
    g_leReadLocalSupportedFeaturesResult = *returnParam;
    if (returnParam->status == HCI_SUCCESS) {
        // BLUETOOTH SPECIFICATION Version 5.4 | Vol 6, Part B, Table 4.7 Sheet 2
        // Log the 5.4 capability state read from the controller once at bring-up.
        // The ACS Host Support bit (LL feature bit 41) is only mirrored into
        // g_leReadLocalSupportedFeaturesResult later, by BtmLeSetHostFeature()
        // after LE Set Host Feature has been issued, so it is not read here.
        LOG_INFO("LE features (5.4): Advertising Coding Selection=%{public}d, "
                 "PAwR Advertiser=%{public}d, PAwR Scanner=%{public}d",
            BTM_IsControllerSupportLeAdvCodingSel(),
            BTM_IsControllerSupportPawrAdvertiser(), BTM_IsControllerSupportPawrScanner());
    }
    EventSet(g_waitSetupController);
}

static void BtmControllerOnLeReadAllLocalSupportedFeaturesComplete(
    const HciLeReadAllLocalSupportedFeaturesReturnParam *returnParam)
{
    // A failed or synthesized-malformed completion keeps pages 1..10 zero, matching
    // the bring-up "degrades to zero" path; only a successful read populates the cache.
    if (returnParam->status == HCI_SUCCESS) {
        g_leReadAllLocalSupportedFeaturesResult = *returnParam;
    }
    EventSet(g_waitSetupController);
}

static void BtmControllerOnLeReadAntennaInformationComplete(
    const HciLeReadAntennaInformationReturnParam *returnParam)
{
    if (returnParam == NULL) {
        return;
    }
    g_leReadAntennaInformationResult = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnLeSetEventMaskComplete(const HciLeSetEventMaskReturnParam *returnParam)
{
    if (returnParam == NULL) {
        return;
    }
    g_leSetEventMaskResult = *returnParam;
    // Tag the result with the seq of the command currently in flight: the HCI layer dispatches
    // the Complete by opcode only, so this seq is the only identity the wait loop can check.
    g_leSetEventMaskResultSeq = g_setupCmdSeq;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnLeSetHostFeatureComplete(const HciLeSetHostFeatureReturnParam *returnParam)
{
    if (returnParam == NULL) {
        return;
    }
    g_leSetHostFeatureResult = *returnParam;
    g_leSetHostFeatureResultSeq = g_setupCmdSeq;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnLeReadMaximumDataLengthComplete(const HciLeReadMaximumDataLengthReturnParam *returnParam)
{
    if (returnParam == NULL) {
        return;
    }

    // Hold the controller lifecycle lock while checking and locking the data mutex
    // so that BtmCloseController cannot delete the mutex between the check and the lock.
    if (g_btmControllerLock == NULL) {
        return;
    }
    MutexLock(g_btmControllerLock);
    if (g_leReadMaximumDataLengthMutex == NULL) {
        MutexUnlock(g_btmControllerLock);
        return;
    }
    MutexLock(g_leReadMaximumDataLengthMutex);
    MutexUnlock(g_btmControllerLock);

    if (!g_leReadMaximumDataLengthPending) {
        MutexUnlock(g_leReadMaximumDataLengthMutex);
        return;
    }
    g_leReadMaximumDataLengthResult = *returnParam;
    g_leReadMaximumDataLengthPending = false;
    g_leReadMaximumDataLengthValid = (returnParam->status == HCI_SUCCESS);
    MutexUnlock(g_leReadMaximumDataLengthMutex);
    EventSet(g_waitSetupController);
}

static void BtmControllerOnLeReadWhiteListSizeComplete(const HciLeReadWhiteListSizeReturnParam *returnParam)
{
    g_leReadWhiteListSizeResult = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnLeReadResolvingListSizeComplete(const HciLeReadResolvingListSizeReturnParam *returnParam)
{
    g_leReadResolvingListSizeResult = *returnParam;
    EventSet(g_waitSetupController);
}

static void BtmControllerOnWriteLeHostSupportedComplete(const HciWriteLeHostSupportReturnParam *returnParam)
{
    g_writeLeHostSupportedResult = *returnParam;
    EventSet(g_waitSetupController);
}

bool BtmIsControllerSupportedReadLocalSupportedCodecsCommand()
{
    return HciSupportReadLocalSupportedCodecs(g_readLocalSupportedCommandsResult.supportedCommands);
}

bool BtmIsControllerSupportedEnhancedSetupSynchronousConnection()
{
    return HciSupportEnhancedSetupSynchronousConnection(g_readLocalSupportedCommandsResult.supportedCommands);
}

bool BtmIsControllerSupportedEnhancedAcceptSynchronousConnection()
{
    return HciSupportEnhancedAcceptSynchronousConnection(g_readLocalSupportedCommandsResult.supportedCommands);
}

static bool BtmIsControllerSupportedLeReadLocalP256PublicKey()
{
    return HciSupportLeReadLocalP256PublicKey(g_readLocalSupportedCommandsResult.supportedCommands);
}

static bool BtmIsControllerSupportedLeGenerateDhKey()
{
    return HciSupportLeGenerateDhKey(g_readLocalSupportedCommandsResult.supportedCommands);
}

bool BtmIsControllerSupportedLeSetPrivacyMode()
{
    return HciSupportLeSetPrivacyMode(g_readLocalSupportedCommandsResult.supportedCommands);
}

// Capability gate for HCI_LE_Request_Peer_SCA (0x006D, octet 43 bit 2 of Local
// Supported Commands). Consumed by the 5.2 end-to-end tests
// (stack_gap_le_5_2_test.cpp) to skip when the controller lacks the command.
bool BtmIsControllerSupportedLeRequestPeerSca()
{
    return HciSupportLeRequestPeerSca(g_readLocalSupportedCommandsResult.supportedCommands);
}

static HciEventCallbacks g_hciEventCallbacks = {
    .resetComplete = BtmControllerOnResetComplete,
    .readBufferSizeComplete = BtmControllerOnReadBufferSizeComplete,
    .hostBufferSizeComplete = BtmControllerOnHostBufferSizeComplete,
    .readLocalVersionInformationComplete = BtmControllerOnReadLocalVersionInformationComplete,
    .readBdAddrComplete = BtmControllerOnReadBdAddrComplete,
    .readLocalSupportedCommandsComplete = BtmControllerOnReadLocalSupportedCommandsComplete,
    .readLocalSupportedFeaturesComplete = BtmControllerOnReadLocalSupportedFeaturesComplete,
    .readLocalExtendedFeaturesComplete = BtmControllerOnReadLocalExtendedFeaturesComplete,
    .setEventMaskComplete = BtmControllerOnSetEventMaskComplete,
    .setMinEncryptionKeySizeComplete = BtmControllerOnSetMinEncryptionKeySizeComplete,
    .setEventMaskPage2Complete = BtmControllerOnSetEventMaskPage2Complete,
    .readLocalSupportedCodecsComplete = BtmControllerOnReadLocalSupportedCodecs,
    .writeLeHostSupportComplete = BtmControllerOnWriteLeHostSupportedComplete,

    .leSetEventMaskComplete = BtmControllerOnLeSetEventMaskComplete,
    .leSetHostFeatureComplete = BtmControllerOnLeSetHostFeatureComplete,
    .leReadBufferSizeComplete = BtmControllerOnLeReadBufferSizeComplete,
    .leReadLocalSupportedFeaturesComplete = BtmControllerOnLeReadLocalSupportedFeaturesComplete,
    .leReadAllLocalSupportedFeaturesComplete = BtmControllerOnLeReadAllLocalSupportedFeaturesComplete,
    .leReadMaximumDataLengthComplete = BtmControllerOnLeReadMaximumDataLengthComplete,
    .leReadWhiteListSizeComplete = BtmControllerOnLeReadWhiteListSizeComplete,
    .leReadResolvingListSizeComplete = BtmControllerOnLeReadResolvingListSizeComplete,
    .leReadAntennaInformationComplete = BtmControllerOnLeReadAntennaInformationComplete,
};

static uint64_t BtmGetLe51EventMask(uint64_t leEventMask);
static uint64_t BtmGetLe54EventMask(uint64_t leEventMask, uint8_t groups);
static uint64_t BtmGetLe6EventMask(uint64_t leEventMask);

// BLUETOOTH SPECIFICATION Version 5.4 | Vol 4, Part E, 7.8.1 (bits 35-40)
// LE_Event_Mask groups of the 5.4 [v2]/new subevents. Each [v2] group replaces
// the [v1] bit of the same event type once enabled (pairs 9<->40, 13<->35,
// 14<->36, 23<->37). Per Vol 4E 4.8 (Versioned Events, p1868) the Controller
// uses the latest version enabled when both bits of a [v1]/[v2] pair are
// unmasked. BtmGetLe54EventMask clears the [v1] bit of those four pairs so that
// exactly one version is unmasked there; the CIS Established pair (24/41) keeps
// both bits set on purpose and lets the Controller pick the latest, because
// clearing 24 would drop that event on a v1-only Controller. Group enablement
// is bound to the implementation stage:
// the [v2] periodic events need the P1 subevent parsing in place (enabling them
// switches every periodic advertising event - PAwR or not - to the [v2] layout),
// the [v2] connection event needs the P5 connection path, and the PAwR data
// events (0x27/0x28) are only produced while a PAwR train with response slots
// actually runs.
typedef enum {
    // 0x24/0x25/0x26 [v2] (bits 35-37): Periodic Advertising Sync Established
    // [v2] / Periodic Advertising Report [v2] / Periodic Advertising Sync
    // Transfer Received [v2].
    BTM_LE54_EVENT_GROUP_PERIODIC_V2 = 0x01,
    // 0x29 [v2] (bit 40): Enhanced Connection Complete [v2], emitted for every
    // LE connection once enabled (Advertising_Handle / Sync_Handle carry 0xFFFF
    // for connections not created from a PAwR train).
    BTM_LE54_EVENT_GROUP_CONNECTION_V2 = 0x02,
    // 0x27/0x28 (bits 38/39): Periodic Advertising Subevent Data Request /
    // Periodic Advertising Response Report. New events, no [v1] counterpart;
    // generated only while the local controller advertises a PAwR train.
    BTM_LE54_EVENT_GROUP_PAWR_DATA = 0x04,
} BtmLe54EventGroup;

// Groups enabled in this build. This is the single knob the milestone stages
// turn: P1 opened PERIODIC_V2 together with the 0x24/0x25/0x26 [v2] event
// parsers and their legacy-flow bridges (on a PAwR-capable controller every
// periodic advertising event is switched to the [v2] layout, PAwR train or
// not), P3 opened PAWR_DATA together with the advertiser-side 0x27/0x28
// handling (gap_le_pawr_adv.c), P5 opens CONNECTION_V2 with the 0x29
// connect-from-PAwR path (btm_acl.c bridges the [v1] prefix to the legacy
// enhanced-connection-complete flow and records the Advertising_Handle /
// Sync_Handle association; the bit engages only on PAwR-capable controllers
// (LL feature bits 43/44, see C.69) at HCI version 5.4 or later and clears
// the [v1] bit 9, see BtmGetLe54EventMask).
#define BTM_LE54_EVENT_GROUPS_ENABLED \
    (BTM_LE54_EVENT_GROUP_PERIODIC_V2 | BTM_LE54_EVENT_GROUP_PAWR_DATA | BTM_LE54_EVENT_GROUP_CONNECTION_V2)

static uint64_t BtmGetLeEventMask(uint8_t le54Groups)
{
    uint64_t leEventMask = LE_EVENT_MASK_DEFAULT;

    // BLUETOOTH SPECIFICATION Version 5.0 | Vol 2, Part E
    // Table 3.2: Bluetooth Controller supporting LE requirements

    // C6
    if (BTM_IsControllerSupportConnectionParametersRequestProcedure()) {
        leEventMask |= LE_EVENT_MASK_LE_REMOTE_CONNECTION_PARAMETER_REQUEST_EVENT;
    }
    // C8
    if (BTM_IsControllerSupportLeDataPacketLengthExtension()) {
        leEventMask |= LE_EVENT_MASK_LE_DATA_LENGTH_CHANGE_EVENT;
    }
    // C9
    if (BTM_IsControllerSupportLlPrivacy()) {
        leEventMask |= LE_EVENT_MASK_LE_DIRECTED_ADVERTISING_REPORT_EVENT;
    }
    // C11
    if (BTM_IsControllerSupportLe2MPhy() || BTM_IsControllerSupportLeCodedPhy()) {
        leEventMask |= LE_EVENT_MASK_LE_PHY_UPDATE_COMPLETE_EVENT;
    }
    // C17
    if (BTM_IsControllerSupportLeExtendedAdvertising()) {
        leEventMask |=
            (LE_EVENT_MASK_LE_SCAN_REQUEST_RECEIVED_EVENT | LE_EVENT_MASK_LE_EXTENDED_ADVERTISING_SET_TERMINATED_EVENT);
    }
    // C19
    if (BTM_IsControllerSupportLeExtendedAdvertising()) {
        leEventMask |=
            (LE_EVENT_MASK_LE_EXTENDED_SCAN_TIMEOUT_EVENT | LE_EVENT_MASK_LE_EXTENDED_ADVERTISING_REPORT_EVENT);
    }
    // C20
    if (BTM_IsControllerSupportLePeriodicAdvertising()) {
        leEventMask |= (LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_REPORT_EVENT |
                        LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_SYNC_ESTABLISHED_EVENT |
                        LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_SYNC_LOST_EVENT);
    }
    // C22
    if (BTM_IsControllerSupportChannelSelectionAlgorithm2()) {
        leEventMask |= LE_EVENT_MASK_LE_CHANNEL_SELECTION_ALGORITHM_EVENT;
    }
    // C23
    if (BTM_IsControllerSupportLlPrivacy() || BTM_IsControllerSupportLeExtendedAdvertising()) {
        leEventMask |= LE_EVENT_MASK_LE_ENHANCED_CONNECTION_COMPLETE_EVENT;
    }
    // Optional
    if (BtmIsControllerSupportedLeReadLocalP256PublicKey()) {
        leEventMask |= LE_EVENT_MASK_LE_READ_LOCAL_P256_PUBLIC_KEY_COMPLETE_EVENT;
    }
    if (BtmIsControllerSupportedLeGenerateDhKey()) {
        leEventMask |= LE_EVENT_MASK_LE_GENERATE_DHKEY_COMPLETE_EVENT;
    }

    // 5.1-5.3 tail, then the 5.4 tail (the [v2] bits clear their [v1] counterparts),
    // then the BT6.0 tail.
    return BtmGetLe6EventMask(BtmGetLe54EventMask(BtmGetLe51EventMask(leEventMask), le54Groups));
}

// BLUETOOTH SPECIFICATION Version 5.1 | Vol 2, Part E
// Table 3.2 (7.8.1 LE Set Event Mask): enable the four 5.1 direction-finding
// and PAST events only when the controller supports the corresponding
// feature bit - the controller shall not generate masked-out events.
static uint64_t BtmGetLe51EventMask(uint64_t leEventMask)
{
    if (BTM_IsControllerSupportConnectionlessCteReceiver()) {                     // Bit 20
        leEventMask |= LE_EVENT_MASK_LE_CONNECTIONLESS_IQ_REPORT_EVENT;           // Subevent 0x15
    }
    if (BTM_IsControllerSupportConnectionCteResponse()) {                         // Bit 18
        leEventMask |= LE_EVENT_MASK_LE_CONNECTION_IQ_REPORT_EVENT;               // Subevent 0x16
    }
    if (BTM_IsControllerSupportConnectionCteRequest()) {                          // Bit 17
        leEventMask |= LE_EVENT_MASK_LE_CTE_REQUEST_FAILED_EVENT;                 // Subevent 0x17
    }
    if (BTM_IsControllerSupportPeriodicAdvertisingSyncTransferRecipient()) {      // Bit 25
        leEventMask |= LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_SYNC_TRANSFER_RECEIVED_EVENT;  // Subevent 0x18
    }

    // BLUETOOTH SPECIFICATION Version 5.2 | Vol 2, Part E
    // LE CIS Established / CIS Request events (bit24 / bit25, 7.8.1)
    // The controller ignores bits it does not support, so gating on LE support is sufficient.
    if (BTM_IsControllerSupportLe()) {
        leEventMask |= (LE_EVENT_MASK_LE_CIS_ESTABLISHED_EVENT | LE_EVENT_MASK_LE_CIS_REQUEST_EVENT);
    }
    // BLUETOOTH SPECIFICATION Version 6.0 | Vol 4, Part E, 7.8.1 (p2484): subevent
    // 0x2A (LE CIS Established [v2]) is mask bit 41. v2 is the same event as v1 with
    // Sub_Interval/Max_SDU/SDU_Interval/Framing appended (7.7.65,25); the two
    // versions have independent mask bits and a Controller implementing v2 sends it
    // when bit 41 is set. Controllers that do not
    // support the bit ignore it, so gating on LE support is sufficient and v1 events
    // keep flowing on older controllers.
    if (BTM_IsControllerSupportLe()) {
        leEventMask |= LE_EVENT_MASK_LE_CIS_ESTABLISHED_V2_EVENT;
    }
    // BLUETOOTH SPECIFICATION Version 5.2 | Vol 2, Part E
    // BIS events: Create BIG Complete / Terminate BIG Complete / BIG Sync Established /
    // BIG Sync Lost / Request Peer SCA Complete / BIGInfo Advertising Report
    // (bit26-30, bit33, 7.8.1)
    if (BTM_IsControllerSupportLe()) {
        leEventMask |= (LE_EVENT_MASK_LE_CREATE_BIG_COMPLETE_EVENT | LE_EVENT_MASK_LE_TERMINATE_BIG_COMPLETE_EVENT |
            LE_EVENT_MASK_LE_BIG_SYNC_ESTABLISHED_EVENT | LE_EVENT_MASK_LE_BIG_SYNC_LOST_EVENT |
            LE_EVENT_MASK_LE_REQUEST_PEER_SCA_COMPLETE_EVENT | LE_EVENT_MASK_LE_BIGINFO_ADVERTISING_REPORT_EVENT);
    }
    // BLUETOOTH SPECIFICATION Version 5.2 | Vol 2, Part E
    // LE Path Loss Threshold / LE Transmit Power Reporting events (bit31 / bit32,
    // 7.8.1). Without these bits the controller never generates the 0x20
    // / 0x21 subevents the LE Power Control feature relies on (Vol 6, Part B, 4.5.6/4.5.7).
    if (BTM_IsControllerSupportLePowerControl()) {
        leEventMask |= (LE_EVENT_MASK_LE_PATH_LOSS_THRESHOLD_EVENT | LE_EVENT_MASK_LE_TRANSMIT_POWER_REPORTING_EVENT);
    }

    // BLUETOOTH SPECIFICATION Version 5.3 | Vol 4, Part E, 7.8.1
    // LE Subrate Change event (bit 34, subevent 0x23). Without Connection
    // Subrating (bit 37) the controller never generates this subevent; gate on
    // the feature bit the same way the 5.1/5.2 blocks above do.
    if (BTM_IsControllerSupportLeConnectionSubrating()) {
        leEventMask |= LE_EVENT_MASK_LE_SUBRATE_CHANGE_EVENT; // Bit 34
    }

    return leEventMask;
}

// BLUETOOTH SPECIFICATION Version 5.4 | Vol 4, Part E, 7.8.1 (bits 35-40)
// Compose the 5.4 tail of the LE event mask from the enabled groups (see
// BtmLe54EventGroup). Runs after the 5.0-5.3 composition so its [v2] bits can
// clear the [v1] counterparts the earlier steps set.
static uint64_t BtmGetLe54EventMask(uint64_t leEventMask, uint8_t groups)
{
    // The [v2] periodic subevent switch (bits 35-37) engages only when the
    // controller supports the PAwR Scanner role (LL feature bit 44): Table 3.1
    // marks 0x24/0x25/0x26 [v2] "mandatory if LE Feature (Periodic Advertising
    // with Responses - Scanner) is supported, otherwise excluded" (C.68), and
    // 7.8.1 has the controller ignore bits for events it does not support. On a
    // controller without bit 44 (plain periodic advertising, or PAwR Advertiser
    // only) the [v2] forms are excluded, so its [v1] bits 13/14/23 must stay
    // set - clearing them here would silence the events entirely.
    if ((groups & BTM_LE54_EVENT_GROUP_PERIODIC_V2) &&
        BTM_IsControllerSupportPawrScanner()) {
        leEventMask |= (LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_SYNC_ESTABLISHED_V2_EVENT | // Bit 35, 0x24
                        LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_REPORT_V2_EVENT |           // Bit 36, 0x25
                        LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_SYNC_TRANSFER_RECEIVED_V2_EVENT); // Bit 37, 0x26
        // Never enable both members of a [v1]/[v2] pair: clear the [v1] bits of
        // the events the [v2] bits above now select (13/14/23).
        leEventMask &= ~(LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_SYNC_ESTABLISHED_EVENT |
                         LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_REPORT_EVENT |
                         LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_SYNC_TRANSFER_RECEIVED_EVENT);
    }

    // 0x27/0x28 (bits 38/39) have no [v1] counterpart: Table 3.1 marks them
    // "mandatory if LE Feature (Periodic Advertising with Responses -
    // Advertiser) is supported, otherwise excluded" (C.67); they are produced
    // only while the local controller advertises a PAwR train with response
    // slots, so they can stay enabled whenever the advertiser PAwR capability
    // is present - no events appear while no PAwR train runs.
    if ((groups & BTM_LE54_EVENT_GROUP_PAWR_DATA) &&
        BTM_IsControllerSupportPawrAdvertiser()) {
        leEventMask |= (LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_SUBEVENT_DATA_REQUEST_EVENT | // Bit 38, 0x27
                        LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_RESPONSE_REPORT_EVENT);        // Bit 39, 0x28
    }

    // 0x29 (bit 40) is available only on PAwR-capable controllers: Table 3.1
    // marks the Enhanced Connection Complete [v2] "mandatory if LE Feature
    // (Periodic Advertising with Responses - Advertiser) or (Periodic
    // Advertising with Responses - Scanner) is supported, otherwise excluded"
    // (C.69). On a controller without the PAwR feature bits the [v2] form is
    // excluded and bit 40 is ignored (7.8.1), so clearing its [v1] bit 9 would
    // silence the event entirely. The HCI version check is kept as a floor for
    // controllers older than 5.4 that treat bit 40 as reserved.
    if ((groups & BTM_LE54_EVENT_GROUP_CONNECTION_V2) &&
        g_readLocalVersionResult.hciVersion >= BLUETOOTH_CORE_SPECIFICATION_5_4 &&
        (BTM_IsControllerSupportPawrAdvertiser() || BTM_IsControllerSupportPawrScanner())) {
        leEventMask |= LE_EVENT_MASK_LE_ENHANCED_CONNECTION_COMPLETE_V2_EVENT; // Bit 40, 0x29
        leEventMask &= ~LE_EVENT_MASK_LE_ENHANCED_CONNECTION_COMPLETE_EVENT;   // Clear [v1] bit 9
    }

    return leEventMask;
}

// BLUETOOTH SPECIFICATION Version 6.0 | Vol 4, Part E
// 7.8.1: subevent 0x2B (LE Read All Remote Features Complete) is
// mask bit 42. Only meaningful when bit 63 (LE Extended Feature Set) makes
// the 0x0088 command usable (7.8.129).
static uint64_t BtmGetLe6EventMask(uint64_t leEventMask)
{
    if (BTM_IsControllerSupportLeExtendedFeatureSet()) {
        leEventMask |= LE_EVENT_MASK_LE_READ_ALL_REMOTE_FEATURES_COMPLETE_EVENT;
    }

    // Vol 4, Part E, 7.8.1: subevent 0x34 (LE Monitored Advertisers
    // Report) is mask bit 51. Feature bit 64 (page 1) gates the feature.
    if (BTM_IsControllerSupportLeMonitoringAdvertisers()) {
        leEventMask |= LE_EVENT_MASK_LE_MONITORED_ADVERTISERS_REPORT_EVENT;
    }

    // Vol 4, Part E, 7.8.1: subevent 0x35 (LE Frame Space Update Complete) is mask
    // bit 52; set only when local bit 65 (page 1) makes the 0x009D command usable.
    if (BTM_IsControllerSupportLeFrameSpaceUpdate()) {
        leEventMask |= LE_EVENT_MASK_LE_FRAME_SPACE_UPDATE_COMPLETE_EVENT;
    }

    // Vol 4, Part E, 7.8.1: subevent 0x2C (LE CS Read Remote Supported
    // Capabilities Complete) is mask bit 43, 0x2D (LE CS Read Remote FAE Table
    // Complete) is mask bit 44 and its read-pair, 0x2E (LE CS Security Enable
    // Complete) is mask bit 45, 0x2F (LE CS Config Complete) is mask bit 46, 0x30 (LE
    // CS Procedure Enable Complete) is mask bit 47, 0x31/0x32 (LE CS Subevent Result /
    // Continue) are mask bits 48/49 and 0x33 (LE CS Test End Complete) is mask bit 50.
    // Set them all when local feature bit 46 (Channel Sounding) makes the
    // 0x0089-0x0096 commands usable.
    if (BTM_IsControllerSupportLeChannelSounding()) {
        leEventMask |= LE_EVENT_MASK_LE_CS_READ_REMOTE_SUPPORTED_CAPABILITIES_COMPLETE_EVENT;
        leEventMask |= LE_EVENT_MASK_LE_CS_READ_REMOTE_FAE_TABLE_COMPLETE_EVENT;
        leEventMask |= LE_EVENT_MASK_LE_CS_SECURITY_ENABLE_COMPLETE_EVENT;
        leEventMask |= LE_EVENT_MASK_LE_CS_CONFIG_COMPLETE_EVENT;
        leEventMask |= LE_EVENT_MASK_LE_CS_PROCEDURE_ENABLE_COMPLETE_EVENT;
        leEventMask |= LE_EVENT_MASK_LE_CS_SUBEVENT_RESULT_EVENT;
        leEventMask |= LE_EVENT_MASK_LE_CS_SUBEVENT_RESULT_CONTINUE_EVENT;
        leEventMask |= LE_EVENT_MASK_LE_CS_TEST_END_COMPLETE_EVENT;
    }

    return leEventMask;
}

static int BtmHciReset()
{
    int result = HCI_Reset();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_Reset failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_hciResetResult.status != HCI_SUCCESS) {
            LOG_ERROR("HCI_Reset status: 0x%02x", g_hciResetResult.status);
            result = BT_OPERATION_FAILED;
        }
    } else {
        LOG_ERROR("HCI_Reset Timeout");
        result = BT_OPERATION_FAILED;
    }

    return result;
}

static int BtmReadBufferSize()
{
    int result = HCI_ReadBufferSize();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_ReadBufferSize failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        switch (g_readBufferSizeResult.status) {
            case HCI_SUCCESS:
            case HCI_UNKNOWN_HCI_COMMAND:
                result = BT_SUCCESS;
                break;
            default:
                LOG_ERROR("HCI_ReadBufferSize status: 0x%02x", g_readBufferSizeResult.status);
                result = BT_OPERATION_FAILED;
                break;
        }
    } else {
        LOG_ERROR("HCI_ReadBufferSize Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmHostBufferSize()
{
    HciHostBufferSizeCmdParam hostBufferSizeParam = {
        .hostAclDataPacketLength = L2CAP_MTU_SIZE,
        .hostSynchronousDataPacketLength = SCO_HOST_BUFFER_SIZE,
        .hostTotalNumAclDataPackets = HOST_ACL_DATA_PACKETS,
        .hostTotalNumSynchronousDataPackets = HOST_SCO_DATA_PACKETS,
    };
    int result = HCI_HostBufferSize(&hostBufferSizeParam);
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_HostBufferSize failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        switch (g_hostBufferSizeResult.status) {
            case HCI_SUCCESS:
            case HCI_UNKNOWN_HCI_COMMAND:
                result = BT_SUCCESS;
                break;
            default:
                LOG_ERROR("HCI_HostBufferSize status: 0x%02x", g_hostBufferSizeResult.status);
                result = BT_OPERATION_FAILED;
                break;
        }
    } else {
        LOG_ERROR("HCI_HostBufferSize Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmReadLocalVersionInformation()
{
    int result = HCI_ReadLocalVersionInformation();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_ReadLocalVersionInformation failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_readLocalVersionResult.status != HCI_SUCCESS) {
            LOG_ERROR("HCI_ReadLocalVersionInformation status: 0x%02x", g_readLocalVersionResult.status);
            result = BT_OPERATION_FAILED;
        }
    } else {
        LOG_ERROR("HCI_ReadLocalVersionInformation Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmReadBdAddr()
{
    int result = HCI_ReadBdAddr();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_ReadBdAddr failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_readBdAddrResult.status != HCI_SUCCESS) {
            LOG_INFO("No public address");
            result = BT_SUCCESS;
        }
    } else {
        LOG_ERROR("HCI_ReadBdAddr Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmReadLocalSupportedCommands()
{
    int result = HCI_ReadLocalSupportedCommands();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_ReadLocalSupportedCommands failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_readLocalSupportedCommandsResult.status != HCI_SUCCESS) {
            LOG_ERROR("HCI_ReadLocalSupportedCommands status: 0x%02x", g_readLocalSupportedCommandsResult.status);
            result = BT_OPERATION_FAILED;
        }
    } else {
        LOG_ERROR("HCI_ReadLocalSupportedCommands Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmReadLocalSupportedFeatures()
{
    int result = HCI_ReadLocalSupportedFeatures();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_ReadLocalSupportedFeatures failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_readLocalSupportedFeaturesResult.status != HCI_SUCCESS) {
            LOG_ERROR("HCI_ReadLocalSupportedFeatures status: 0x%02x", g_readLocalSupportedFeaturesResult.status);
            result = BT_OPERATION_FAILED;
        }
    } else {
        LOG_ERROR("HCI_ReadLocalSupportedFeatures Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmReadLocalExtendedFeatures()
{
    int result;

    HciReadLocalExtendedFeaturesParam readLocalExtendedFeaturesParam = {
        .pageNumber = 0,
    };

    for (uint8_t i = 0; i < MAX_EXTENED_FEATURES_PAGE_COUNT; i++) {
        readLocalExtendedFeaturesParam.pageNumber = i;

        result = HCI_ReadLocalExtendedFeatures(&readLocalExtendedFeaturesParam);
        if (result != BT_SUCCESS) {
            LOG_ERROR("HCI_ReadLocalExtendedFeatures failed: %{public}d", result);
            break;
        }
        if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) != 0) {
            LOG_ERROR("HCI_ReadLocalExtendedFeatures Timeout");
            result = BT_OPERATION_FAILED;
            break;
        }

        switch (g_readLocalExtendedFeaturesResult[i].status) {
            case HCI_SUCCESS:
            case HCI_UNKNOWN_HCI_COMMAND:
                result = BT_SUCCESS;
                break;
            default:
                LOG_ERROR("HCI_ReadLocalExtendedFeatures status: 0x%02x", g_readLocalExtendedFeaturesResult[i].status);
                result = BT_OPERATION_FAILED;
                break;
        }

        if (result != BT_SUCCESS) {
            break;
        }

        if (g_readLocalExtendedFeaturesResult[i].pageNumber >= g_readLocalExtendedFeaturesResult[i].maximunPageNumber) {
            break;
        }
    }

    return result;
}

static int BtmSetEventMask()
{
    HciSetEventMaskParam setEventMaskParam = {
        .eventMask = HCI_EVENT_MASK_CORE_5_0,
    };
    int result = HCI_SetEventMask(&setEventMaskParam);
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_SetEventMask failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_setEventMaskResult.status != HCI_SUCCESS) {
            LOG_ERROR("HCI_SetEventMask status: 0x%02x", g_setEventMaskResult.status);
            result = BT_OPERATION_FAILED;
        }
    } else {
        LOG_ERROR("HCI_SetEventMask Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

// BLUETOOTH SPECIFICATION Version 5.3 | Vol 4, Part E
// 7.3.102 Set Min Encryption Key Size: init-time policy step that declares a
// default minimum BR/EDR encryption key size (16 octets) for subsequent
// connections. The command only constrains future BR/EDR negotiation - existing
// connections and LE keys are unaffected. Best-effort by design: the command is
// skipped when the controller does not advertise it (Supported Commands octet
// 45 bit 7), and any completion status (e.g. 0x11 Unsupported Feature on a
// pre-5.3 controller) is logged and tolerated - a security policy setting must
// not block controller bring-up. Returns BT_SUCCESS when the step is done or
// skipped; a non-success only means the synchronous wait itself failed.
static int BtmSetMinEncryptionKeySize()
{
    if (!HciSupportSetMinEncryptionKeySize(g_readLocalSupportedCommandsResult.supportedCommands)) {
        LOG_WARN("HCI_SetMinEncryptionKeySize unsupported, skipped");
        return BT_SUCCESS;
    }

    // Clear the event before sending and mark the result as unanswered: the
    // completion of a timed-out predecessor command can arrive late and set the
    // shared event (the HCI layer dispatches completions by opcode without
    // matching a pending command), which would wake the wait below immediately
    // on a zero-initialized status and record the 5.3 security policy as applied
    // although its own command never completed. The 0xFF sentinel turns such a
    // stale wake-up into a logged skip instead of a silent success.
    EventClear(g_waitSetupController);
    (void)memset_s(&g_setMinEncryptionKeySizeResult, sizeof(g_setMinEncryptionKeySizeResult), 0xFF,
        sizeof(g_setMinEncryptionKeySizeResult));

    HciSetMinEncryptionKeySizeParam setMinEncryptionKeySizeParam = {
        .minEncryptionKeySize = 0x10,
    };
    int result = HCI_SetMinEncryptionKeySize(&setMinEncryptionKeySizeParam);
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_SetMinEncryptionKeySize failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_setMinEncryptionKeySizeResult.status != HCI_SUCCESS) {
            LOG_WARN("HCI_SetMinEncryptionKeySize status: 0x%{public}02x, skipped",
                g_setMinEncryptionKeySizeResult.status);
        }
    } else {
        LOG_WARN("HCI_SetMinEncryptionKeySize Timeout, skipped");
    }
    return BT_SUCCESS;
}

// 5.3 7.3.69 Set Event Mask Page 2 + 7.7.8 Encryption Change [v2] event
// (0x59): partner step of BtmSetMinEncryptionKeySize. The v2 event (v1 payload
// plus Encryption_Key_Size) is reported only when page-2 bit 25 is set - event
// codes above 0x3F cannot be expressed in the 64-bit page-1 mask. Without this
// step, a 5.3 controller that switches from v1 to v2 after the 0x0084 command
// above would have its encryption-change events dropped by the host-side mask.
// Best-effort like its partner: gated on 0x0084 support (same 5.3 feature), any
// completion status and timeouts are tolerated. Returns BT_SUCCESS when the
// step is done or skipped; a non-success only means the synchronous wait itself
// failed.
#define BTM_EVENT_MASK_ENCRYPTION_CHANGE_V2_BIT 25

static int BtmSetEventMaskPage2()
{
    if (!HciSupportSetMinEncryptionKeySize(g_readLocalSupportedCommandsResult.supportedCommands)) {
        LOG_WARN("HCI_SetEventMaskPage2 unsupported, skipped");
        return BT_SUCCESS;
    }

    // Clear the event before sending and mark the result as unanswered (mirror
    // BtmSetMinEncryptionKeySize): the completion of the preceding 0x0084
    // command may arrive late and set the shared event, which would wake the
    // wait below on a zero-initialized status and record the page-2 mask (the
    // 0x59 Encryption Change v2 event switch) as applied although its own
    // command never completed. The 0xFF sentinel turns such a stale wake-up
    // into a logged skip instead of a silent success. No HCI status is 0xFF.
    EventClear(g_waitSetupController);
    (void)memset_s(&g_setEventMaskPage2Result, sizeof(g_setEventMaskPage2Result), 0xFF,
        sizeof(g_setEventMaskPage2Result));

    HciSetEventMaskPage2Param setEventMaskPage2Param = {
        // 7.3.69 bit 25 -> event code 0x59 (0x40 + 25) Encryption Change [v2].
        .eventMaskPage2 = (1ULL << BTM_EVENT_MASK_ENCRYPTION_CHANGE_V2_BIT),
    };
    int result = HCI_SetEventMaskPage2(&setEventMaskPage2Param);
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_SetEventMaskPage2 failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_setEventMaskPage2Result.status != HCI_SUCCESS) {
            LOG_WARN("HCI_SetEventMaskPage2 status: 0x%{public}02x, skipped",
                g_setEventMaskPage2Result.status);
        }
    } else {
        LOG_WARN("HCI_SetEventMaskPage2 Timeout, skipped");
    }
    return BT_SUCCESS;
}

static int BtmReadLocalSupportedCodecs()
{
    int result = HCI_ReadLocalSupportedCodecs();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_ReadLocalSupportedCodecs failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_readLocalSupportedCodecsResult != HCI_SUCCESS) {
            LOG_ERROR("HCI_ReadLocalSupportedCodecs status: 0x%02x", g_readLocalSupportedCodecsResult);
            result = BT_OPERATION_FAILED;
        }
    } else {
        LOG_ERROR("HCI_ReadLocalSupportedCodecs Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmWriteLeHostSupport()
{
    HciWriteLeHostSupportParam writeLeHostSupportParam = {
        .leSupportedHost = HCI_LE_SUPPORTED_HOST_ENABLED,
        .simultaneousLeHost = HCI_SIMULTANEOUS_LE_HOST_DISABLED,
    };
    int result = HCI_WriteLeHostSupport(&writeLeHostSupportParam);
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_WriteLeHostSupport failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        switch (g_writeLeHostSupportedResult.status) {
            case HCI_SUCCESS:
            case HCI_UNKNOWN_HCI_COMMAND:
                result = BT_SUCCESS;
                break;
            default:
                LOG_ERROR("HCI_WriteLeHostSupport status: 0x%02x", g_writeLeHostSupportedResult.status);
                result = BT_OPERATION_FAILED;
                break;
        }
    } else {
        LOG_ERROR("HCI_WriteLeHostSupport Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmLeReadBufferSize()
{
    int result = HCI_LeReadBufferSize();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_LeReadBufferSize failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_leReadBufferSizeResult.status != HCI_SUCCESS) {
            LOG_ERROR("HCI_LeReadBufferSize status: 0x%02x", g_leReadBufferSizeResult.status);
            result = BT_OPERATION_FAILED;
        }
    } else {
        LOG_ERROR("HCI_LeReadBufferSize Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmLeReadWhiteListSize()
{
    int result = HCI_LeReadWhiteListSize();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_LeReadWhiteListSize failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_leReadWhiteListSizeResult.status != HCI_SUCCESS) {
            LOG_ERROR("HCI_LeReadWhiteListSize status: 0x%02x", g_leReadWhiteListSizeResult.status);
            result = BT_OPERATION_FAILED;
        }
    } else {
        LOG_ERROR("HCI_LeReadWhiteListSize Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmLeReadLocalSupportedFeatures()
{
    int result = HCI_LeReadLocalSupportedFeatures();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_LeReadLocalSupportedFeatures failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_leReadLocalSupportedFeaturesResult.status != HCI_SUCCESS) {
            LOG_ERROR("HCI_LeReadLocalSupportedFeatures status: 0x%02x", g_leReadLocalSupportedFeaturesResult.status);
            result = BT_OPERATION_FAILED;
        }
    } else {
        LOG_ERROR("HCI_LeReadLocalSupportedFeatures Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmLeReadAllLocalSupportedFeatures()
{
    EventClear(g_waitSetupController);

    int result = HCI_LeReadAllLocalSupportedFeatures();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_LeReadAllLocalSupportedFeatures failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_leReadAllLocalSupportedFeaturesResult.status != HCI_SUCCESS) {
            LOG_ERROR("HCI_LeReadAllLocalSupportedFeatures status: 0x%02x",
                g_leReadAllLocalSupportedFeaturesResult.status);
            result = BT_OPERATION_FAILED;
        }
    } else {
        LOG_ERROR("HCI_LeReadAllLocalSupportedFeatures Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static void BtmSetDefaultLeMaximumDataLength(void)
{
    g_leReadMaximumDataLengthResult.supportedMaxTxOctets = LE_DEFAULT_MAX_TX_OCTETS;
    g_leReadMaximumDataLengthResult.supportedMaxTxTime = LE_DEFAULT_MAX_TX_TIME;
    g_leReadMaximumDataLengthResult.supportedMaxRxOctets = LE_DEFAULT_MAX_RX_OCTETS;
    g_leReadMaximumDataLengthResult.supportedMaxRxTime = LE_DEFAULT_MAX_RX_TIME;
    // Caller owns the status field; do not overwrite it here.
}

static int BtmLeReadMaximumDataLength()
{
    if (g_btmControllerLock == NULL || g_leReadMaximumDataLengthMutex == NULL) {
        return BT_OPERATION_FAILED;
    }

    EventClear(g_waitSetupController);

    // Hold the controller lifecycle lock only while checking and locking the data
    // mutex, then release it before EventWait: the HCI complete callback
    // (BtmControllerOnLeReadMaximumDataLengthComplete) must acquire the same
    // controller lock before it can EventSet, so holding it across the wait would
    // block the callback and force a 15s timeout every time.
    MutexLock(g_btmControllerLock);
    MutexLock(g_leReadMaximumDataLengthMutex);
    MutexUnlock(g_btmControllerLock);

    g_leReadMaximumDataLengthResult.status = HCI_HARDWARE_FAILURE;
    g_leReadMaximumDataLengthPending = true;
    g_leReadMaximumDataLengthValid = false;
    MutexUnlock(g_leReadMaximumDataLengthMutex);

    int result = HCI_LeReadMaximumDataLength();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_LeReadMaximumDataLength failed: %{public}d", result);
        MutexLock(g_leReadMaximumDataLengthMutex);
        g_leReadMaximumDataLengthPending = false;
        BtmSetDefaultLeMaximumDataLength();
        MutexUnlock(g_leReadMaximumDataLengthMutex);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        MutexLock(g_leReadMaximumDataLengthMutex);
        if (g_leReadMaximumDataLengthResult.status != HCI_SUCCESS) {
            LOG_ERROR("HCI_LeReadMaximumDataLength status: 0x%02x", g_leReadMaximumDataLengthResult.status);
            // Clear the pending flag like the timeout path: a late completion
            // callback from this command (rk3568 firmware may never deliver one)
            // would otherwise leave the flag set and its EventSet would pollute
            // the next command's EventWait in the init sequence.
            g_leReadMaximumDataLengthPending = false;
            BtmSetDefaultLeMaximumDataLength();
            result = BT_OPERATION_FAILED;
        }
        MutexUnlock(g_leReadMaximumDataLengthMutex);
    } else {
        LOG_ERROR("HCI_LeReadMaximumDataLength Timeout");
        MutexLock(g_leReadMaximumDataLengthMutex);
        if (g_leReadMaximumDataLengthPending) {
            g_leReadMaximumDataLengthPending = false;
            BtmSetDefaultLeMaximumDataLength();
            g_leReadMaximumDataLengthResult.status = HCI_HARDWARE_FAILURE;
        }
        MutexUnlock(g_leReadMaximumDataLengthMutex);
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmLeReadAntennaInformation()
{
    EventClear(g_waitSetupController);

    // Reset the cache before the read so a timeout leaves no stale result.
    g_leReadAntennaInformationResult.status = HCI_HARDWARE_FAILURE;

    int result = HCI_LeReadAntennaInformation();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_LeReadAntennaInformation failed: %{public}d", result);
        return result;
    }

    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_leReadAntennaInformationResult.status != HCI_SUCCESS) {
            LOG_ERROR("HCI_LeReadAntennaInformation status: 0x%02x", g_leReadAntennaInformationResult.status);
            result = BT_OPERATION_FAILED;
        }
    } else {
        LOG_ERROR("HCI_LeReadAntennaInformation Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmLeReadResolvingListSize()
{
    // Clear the event first: a stale signal from a timed-out predecessor command
    // (e.g. BtmLeReadMaximumDataLength) would otherwise make EventWait return
    // immediately and this command would consume a zero-initialized result.
    EventClear(g_waitSetupController);

    int result = HCI_LeReadResolvingListSize();
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_LeReadResolvingListSize failed: %{public}d", result);
        return result;
    }
    if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) == 0) {
        if (g_leReadResolvingListSizeResult.status != HCI_SUCCESS) {
            LOG_ERROR("HCI_LeReadResolvingListSize status: 0x%02x", g_leReadResolvingListSizeResult.status);
            result = BT_OPERATION_FAILED;
        }
    } else {
        LOG_ERROR("HCI_LeReadResolvingListSize Timeout");
        result = BT_OPERATION_FAILED;
    }
    return result;
}

static int BtmLeSetEventMask()
{
    HciLeSetEventMaskParam lsSetEventMaskParam = {
        .leEventMask = BtmGetLeEventMask(BTM_LE54_EVENT_GROUPS_ENABLED),
    };
    // Clear the shared event, then mark the result as unanswered before sending and capture
    // the seq of this send. A Command_Complete of a predecessor command that timed out at the
    // HCI layer may still arrive late while this command is in flight and set the shared
    // event; its callback tags a different result global (and, if it was for the same opcode,
    // a seq captured by an earlier send). The seq comparison below accepts only a result
    // tagged with THIS send's seq; the 0xFF sentinel is kept as a backstop in case a seq
    // match ever arrives without a status write. No HCI status code equals 0xFF.
    EventClear(g_waitSetupController);
    uint32_t mySeq = ++g_setupCmdSeq;
    g_leSetEventMaskResult.status = 0xFF;
    g_leSetEventMaskResultSeq = 0;
    int result = HCI_LeSetEventMask(&lsSetEventMaskParam);
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_LeSetEventMask failed: %{public}d", result);
        return result;
    }
    // Keep waiting until a completion tagged with this send's seq arrives: a wake-up carrying
    // a different seq (or still 0xFF) came from a stale predecessor signal and its status must
    // not be attributed to the command in flight.
    while (g_leSetEventMaskResultSeq != mySeq) {
        if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) != 0) {
            LOG_ERROR("HCI_LeSetEventMask Timeout");
            return BT_OPERATION_FAILED;
        }
        if (g_leSetEventMaskResultSeq != mySeq) {
            LOG_WARN("HCI_LeSetEventMask woken by a stale complete of a predecessor command "
                     "(seq %u != %u), keep waiting", g_leSetEventMaskResultSeq, mySeq);
        }
    }
    if (g_leSetEventMaskResult.status != HCI_SUCCESS) {
        LOG_ERROR("HCI_LeSetEventMask status: 0x%02x", g_leSetEventMaskResult.status);
        result = BT_OPERATION_FAILED;
    } else {
        // 5.4 mask state in the sent value, one readable line per group instead of
        // the raw 64-bit mask (BTM_LE54_EVENT_GROUP_* enable flags above are the
        // requested set; these are what the controller actually received).
        LOG_INFO("LE event mask: [v2] periodic=%{public}d, [v2] connection=%{public}d, PAwR data=%{public}d",
            (lsSetEventMaskParam.leEventMask & LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_SYNC_ESTABLISHED_V2_EVENT) != 0,
            (lsSetEventMaskParam.leEventMask & LE_EVENT_MASK_LE_ENHANCED_CONNECTION_COMPLETE_V2_EVENT) != 0,
            (lsSetEventMaskParam.leEventMask & LE_EVENT_MASK_LE_PERIODIC_ADVERTISING_SUBEVENT_DATA_REQUEST_EVENT) != 0);
    }
    return result;
}

// BLUETOOTH SPECIFICATION Version 5.2 | Vol 2, Part E
// 7.8.115 LE Set Host Feature Command
// Declare LE host features supported by this stack to the controller.
// Bit 32 (0x20) = Isochronous Channels (Host Support): the only FeatureSet bit
// controlled by the Host (Vol 6 Part B, Table 4.6); set by this ISO-enabled stack.
/**
 * @brief check whether a LE Set Host Feature command complete status is tolerated.
 *
 * 7.8.115 is a best-effort declaration: the spec-defined "decline" codes (0x01 unknown
 * command / 0x11 bit not host-controlled / 0x0C ACL established) are expected and
 * tolerated; any other code is treated per Vol 1 Part F, Section 1.3 as Unspecified
 * Error (0x1F): logged loudly but must not block BTM_Enable.
 *
 * @param status Indicates the command complete status code.
 * @return true if the status is one of the tolerated decline codes.
 */
static bool BtmLeSetHostFeatureStatusTolerated(uint8_t status)
{
    return status == HCI_UNKNOWN_HCI_COMMAND ||
        status == HCI_UNSUPPORTED_FEATURE_OR_PARAMETER_VALUE ||
        status == HCI_COMMAND_DISALLOWED;
}

static void BtmLogSetHostFeatureStatus(uint8_t status, uint8_t bit)
{
    if (BtmLeSetHostFeatureStatusTolerated(status)) {
        LOG_WARN("HCI_LeSetHostFeature(bit=%{public}d) status: 0x%{public}02x, skipped", bit, status);
    } else {
        LOG_ERROR("HCI_LeSetHostFeature(bit=%{public}d) status: 0x%{public}02x, skipped", bit, status);
    }
}

// Send one LE Set Host Feature [v1] (0x0074) setting bitNumber (0-255) to 1 and wait
// for its seq-tagged Command_Complete. Shared by the LE 5.x host-feature pass
// (BtmLeSetHostFeature, bits 32/38/41) and the CS Host Support declaration (bit 47).
// The wait tolerates stale wake-ups: a Command_Complete of a predecessor command that
// timed out at the HCI layer can still arrive in flight (HCI dispatches complete events
// by opcode without matching a pending command), so the event is cleared first and the
// result is tagged with this send's seq - only a matching tag is accepted. The 0xFF
// sentinel backstops a tag match with no status write; no HCI status code equals 0xFF.
// Reports the Controller Status (0 = accepted) through *status.
static int BtmSendLeSetHostFeatureAndWait(uint8_t bitNumber, uint8_t *status)
{
    EventClear(g_waitSetupController);
    uint32_t mySeq = ++g_setupCmdSeq;
    g_leSetHostFeatureResult.status = 0xFF;
    g_leSetHostFeatureResultSeq = 0;

    HciLeSetHostFeatureParam param = {
        .bitNumber = bitNumber,
        .bitValue = 0x01,
    };
    int result = HCI_LeSetHostFeature(&param);
    if (result != BT_SUCCESS) {
        LOG_ERROR("HCI_LeSetHostFeature(bit=%{public}d) failed: %{public}d", bitNumber, result);
        return result;
    }

    while (g_leSetHostFeatureResultSeq != mySeq) {
        if (EventWait(g_waitSetupController, WAIT_CMD_TIMEOUT) != 0) {
            LOG_ERROR("HCI_LeSetHostFeature(bit=%{public}d) Timeout", bitNumber);
            return BT_OPERATION_FAILED;
        }
        if (g_leSetHostFeatureResultSeq != mySeq) {
            LOG_WARN("HCI_LeSetHostFeature(bit=%{public}d) woken by a stale complete of a "
                     "predecessor command (seq %u != %u), keep waiting",
                bitNumber, g_leSetHostFeatureResultSeq, mySeq);
        }
    }
    *status = g_leSetHostFeatureResult.status;
    return BT_SUCCESS;
}

// Declare CS Host Support (FeatureSet page-0 bit 47, Host Controlled, Vol 6 Part B
// Table 4.10 p3137). The peer reads the bit during the Feature Exchange
// (Vol 6 Part B 4.6.33,4 p3147) and the 0x0089-0x008C commands draw 0x0C until it
// is set (7.8.130-133 pp2798/2805/2807/2815), so the declaration runs once at init,
// right after bit 46 (Channel Sounding) is known. Bit 47 is sent in the [v1] form
// (0x0074, 1-octet Bit_Number, 7.8.115 p2760) like the bitsToEnable[] pass above;
// the optional [v2] 0x0097 form is intentionally not used (see the CS plan document
// for the decision and the future >255 gate). A status decline only logs
// (0x01/0x11/0x0C are tolerated); a send or timeout failure propagates, unlike the
// best-effort bitsToEnable[] pass above - bit 47 is this unit's deliverable and
// 0x0089-0x008C draw 0x0C without it. The init-time call (BtmInitLeFeature) has no
// connection open, so the 7.8.115 "issued while the Controller has a connection"
// 0x0C path never triggers here.
static int BtmDeclareCsHostSupport()
{
    if (!BTM_IsControllerSupportLeChannelSounding() ||
        !HciSupportLeSetHostFeature(g_readLocalSupportedCommandsResult.supportedCommands)) {
        return BT_SUCCESS;
    }

    uint8_t status = 0xFF;
    int result = BtmSendLeSetHostFeatureAndWait(LE_FEATURE_BIT_CHANNEL_SOUNDING_HOST_SUPPORT, &status);
    if (result != BT_SUCCESS) {
        return result;
    }
    if (status != HCI_SUCCESS) {
        BtmLogSetHostFeatureStatus(status, LE_FEATURE_BIT_CHANNEL_SOUNDING_HOST_SUPPORT);
    }
    return BT_SUCCESS;
}

static int BtmLeSetHostFeature()
{
    // Host-controlled FeatureSet bits (Vol 6, Part B, 4.6.33): bit 32 Connected
    // Isochronous Stream (Host Support, 5.2), bit 38 Connection Subrating (Host
    // Support, 5.3) and bit 41 Advertising Coding Selection (Host Support, 5.4).
    // Each bit is a best-effort, independent declaration (4.6: such a bit "may be
    // set by the Host" and defaults to zero), so a decline or an unanswered
    // command for one bit leaves the others - and the rest of BTM_Enable -
    // unaffected.
    static const uint8_t bitsToEnable[] = { 0x20, 0x26, 0x29 };
    for (size_t i = 0; i < sizeof(bitsToEnable) / sizeof(bitsToEnable[0]); i++) {
        // BLUETOOTH SPECIFICATION Version 5.4 | Vol 6, Part B, 4.6.33,3
        // Bit 41 (0x29) is only set by the controller when it supports Advertising
        // Coding Selection (bit 40); skip the request entirely otherwise.
        if (bitsToEnable[i] == 0x29 && !BTM_IsControllerSupportLeAdvCodingSel()) {
            continue;
        }
        // Skip when the controller does not advertise the command (Supported
        // Commands table, Vol 4, Part E, 6.27).
        if (!HciSupportLeSetHostFeature(g_readLocalSupportedCommandsResult.supportedCommands)) {
            LOG_WARN("HCI_LeSetHostFeature(bit=%{public}d) unsupported, skipped", bitsToEnable[i]);
            continue;
        }
        // Judged here, not in the helper, so a bit that is declined or left
        // unanswered only skips this iteration instead of aborting the pass.
        uint8_t status = 0xFF;
        int result = BtmSendLeSetHostFeatureAndWait(bitsToEnable[i], &status);
        if (result != BT_SUCCESS) {
            // Optional hint (Vol 6 B 4.6: such a bit "may be set by the Host");
            // the helper already logged. Skip this bit only, not the pass.
            continue;
        }
        if (status != HCI_SUCCESS) {
            BtmLogSetHostFeatureStatus(status, bitsToEnable[i]);
            continue;
        }
        if (bitsToEnable[i] == 0x29) {
            // The Controller turns on bit 41 (Advertising Coding Selection Host
            // Support) of its supported features only once the Host has requested
            // it (LL 4.6.33,3) - i.e. after the features read of BtmInitLeFeature
            // - so mirror the state into the cached read: the event-report path
            // (7.7.65,13, PHY field 0x03/0x04 coding indication) keys on this bit
            // through BTM_IsControllerSupportLeAdvCodingSelHost().
            uint8_t *raw = g_leReadLocalSupportedFeaturesResult.leFeatures.raw;
            raw[LE_FEATURE_BIT_ADVERTISING_CODING_SELECTION_HOST_SUPPORT / LE_FEATURE_BITS_PER_BYTE] |=
                (uint8_t)(0x01 <<
                    (LE_FEATURE_BIT_ADVERTISING_CODING_SELECTION_HOST_SUPPORT % LE_FEATURE_BITS_PER_BYTE));
        }
    }

    // Declare CS Host Support (bit 47) last, after the LE 5.x bits above.
    return BtmDeclareCsHostSupport();
}

static void BtmInitLeBufferSize(void)
{
    HCI_SetLeBufferSize(g_leReadBufferSizeResult.hcLeAclDataPacketLength,
        g_leReadBufferSizeResult.hcTotalNumLeDataPackets);
}

// Optional LE capability reads. Each read is gated by the corresponding feature
// bit; a failure is logged and degraded so that controller bring-up continues.
// This function returns void because none of the reads are fatal: the stack
// works with default/zero values when a read fails, and the caller must not
// treat this step as a break condition in the controller setup sequence.
static void BtmInitOptionalLeFeatures(void)
{
    if (BTM_IsControllerSupportLeExtendedFeatureSet()) {
        int result = BtmLeReadAllLocalSupportedFeatures();
        if (result != BT_SUCCESS) {
            LOG_WARN("BtmLeReadAllLocalSupportedFeatures failed, pages 1..10 treated as zero: %{public}d", result);
        }
    }

    if (BTM_IsControllerSupportLeDataPacketLengthExtension()) {
        int result = BtmLeReadMaximumDataLength();
        if (result != BT_SUCCESS) {
            LOG_WARN("BtmLeReadMaximumDataLength failed, using defaults: %{public}d", result);
            MutexLock(g_leReadMaximumDataLengthMutex);
            g_leReadMaximumDataLengthResult.status = HCI_HARDWARE_FAILURE;
            g_leReadMaximumDataLengthValid = false;
            MutexUnlock(g_leReadMaximumDataLengthMutex);
        }
    }

    if (BTM_IsControllerSupportAntennaSwitchingDuringCteTransmissionAod() ||
        BTM_IsControllerSupportAntennaSwitchingDuringCteReceptionAoa()) {
        int result = BtmLeReadAntennaInformation();
        if (result != BT_SUCCESS) {
            LOG_WARN("BtmLeReadAntennaInformation failed, antenna info unavailable: %{public}d", result);
        }
    }
}

static int BtmInitLeFeature()
{
    int result;

    do {
        result = BtmWriteLeHostSupport();
        CHECK_RESULT_BREAK(result);

        result = BtmLeReadBufferSize();
        CHECK_RESULT_BREAK(result);

        BtmInitLeBufferSize();

        result = BtmLeReadWhiteListSize();
        CHECK_RESULT_BREAK(result);

        result = BtmLeReadLocalSupportedFeatures();
        CHECK_RESULT_BREAK(result);

        // Optional feature reads are best-effort: failures are logged and degraded
        // so that controller bring-up continues. The function returns void because
        // a non-success has already been handled inside it.
        BtmInitOptionalLeFeatures();

        if (BTM_IsControllerSupportLlPrivacy()) {
            result = BtmLeReadResolvingListSize();
            CHECK_RESULT_BREAK(result);
        }

        result = BtmLeSetEventMask();
        CHECK_RESULT_BREAK(result);

        result = BtmLeSetHostFeature();
        CHECK_RESULT_BREAK(result);
    } while (0);

    return result;
}

// On a codec read failure, reset the codec state under the controller lock so
// a later success can repopulate it from a clean slate.
static void BtmInitControllerHandleCodecResult(int result)
{
    if (result != BT_SUCCESS) {
        LOG_WARN("%{public}s: BtmReadLocalSupportedCodecs failed, reset codec state: %{public}d",
            __FUNCTION__, result);
        g_readLocalSupportedCodecsResult = HCI_HARDWARE_FAILURE;
        if (g_btmControllerLock != NULL) {
            MutexLock(g_btmControllerLock);
        }
        BtmControllerClearLocalSupportedCodecs();
        if (g_btmControllerLock != NULL) {
            MutexUnlock(g_btmControllerLock);
        }
    }
}

// Run the init-time HCI command sequence. Each step checks its result via
// CHECK_RESULT_BREAK and stops the sequence on the first failure; the final
// step (LE feature init) keeps its result as the sequence outcome.
static int BtmInitControllerCommandSequence(void)
{
    int result;

    do {
        // Reset Command
        result = BtmHciReset();
        CHECK_RESULT_BREAK(result);

        // Read Buffer Size Command
        result = BtmReadBufferSize();
        CHECK_RESULT_BREAK(result);

        HCI_SetBufferSize(
            g_readBufferSizeResult.hcAclDataPacketLength, g_readBufferSizeResult.hcTotalNumAclDataPackets);

        // Host Buffer Size Command
        result = BtmHostBufferSize();
        CHECK_RESULT_BREAK(result);

        // Read Local Version Information Command
        result = BtmReadLocalVersionInformation();
        CHECK_RESULT_BREAK(result);

        // Read BD_ADDR Command
        result = BtmReadBdAddr();
        CHECK_RESULT_BREAK(result);

        // Read Local Supported Commands Command
        result = BtmReadLocalSupportedCommands();
        CHECK_RESULT_BREAK(result);

        // Read Local Supported Features Command
        result = BtmReadLocalSupportedFeatures();
        CHECK_RESULT_BREAK(result);

        // Read Local Extended Features Command
        result = BtmReadLocalExtendedFeatures();
        CHECK_RESULT_BREAK(result);

        // Set Event Mask Command
        result = BtmSetEventMask();
        CHECK_RESULT_BREAK(result);

        if (BtmIsControllerSupportedReadLocalSupportedCodecsCommand()) {
            result = BtmReadLocalSupportedCodecs();
            BtmInitControllerHandleCodecResult(result);
            result = BT_SUCCESS;
        }

        if (BTM_IsControllerSupportLe()) {
            result = BtmInitLeFeature();
        }
        if (result == BT_SUCCESS) {
            // 5.3 policy step (best-effort, never fails the sequence): declare
            // the default minimum BR/EDR encryption key size to the controller.
            (void)BtmSetMinEncryptionKeySize();
            // 5.3 partner step: enable the Encryption Change [v2] event (0x59)
            // that reports the negotiated key size for those connections.
            (void)BtmSetEventMaskPage2();
        }
    } while (0);

    return result;
}

int BtmInitController()
{
    int result;

    if (g_btmControllerLock == NULL) {
        Mutex *newLock = MutexCreate();
        if (newLock == NULL) {
            return BT_NO_MEMORY;
        }
        Mutex *expected = NULL;
        if (!__atomic_compare_exchange_n(
            &g_btmControllerLock, &expected, newLock, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            MutexDelete(newLock);
        }
    }

    if (g_leReadMaximumDataLengthMutex == NULL) {
        Mutex *newLock = MutexCreate();
        if (newLock == NULL) {
            // Do NOT roll back g_btmControllerLock here: another thread may
            // already hold a reference to it after this call's CAS publish,
            // and deleting it would leave that thread locking freed memory
            // (use-after-free). The lock stays valid and is released once by
            // BtmCloseController. A subsequent init attempt will succeed.
            return BT_NO_MEMORY;
        }
        Mutex *expected = NULL;
        if (!__atomic_compare_exchange_n(&g_leReadMaximumDataLengthMutex, &expected, newLock, false,
            __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            MutexDelete(newLock);
        }
    }

    HCI_RegisterEventCallbacks(&g_hciEventCallbacks);

    g_waitSetupController = EventCreate(true);

    result = BtmInitControllerCommandSequence();

    // Deregister BEFORE deleting g_waitSetupController. The event dispatcher invokes
    // callbacks while holding the same lock as HCI_DeregisterEventCallbacks, so once
    // deregister returns no setup callback can still run. Otherwise a late
    // command-complete (e.g. a response to a command whose EventWait timed out) could
    // call EventSet() on the deleted (or NULL) event and crash the stack.
    HCI_DeregisterEventCallbacks(&g_hciEventCallbacks);

    EventDelete(g_waitSetupController);
    g_waitSetupController = NULL;

    if (result != BT_SUCCESS) {
        // The deregister above already removed the callbacks; the deregister inside
        // BtmCloseController is then a harmless no-op.
        BtmCloseController();
    }

    return result;
}

bool BTM_IsControllerSupportBrEdr()
{
    return HCI_SUPPORT_BREDR(g_readLocalSupportedFeaturesResult.lmpFeatures.raw);
}

bool BTM_IsControllerSupportLe()
{
    return HCI_SUPPORT_LE(g_readLocalSupportedFeaturesResult.lmpFeatures.raw);
}

bool BTM_IsControllerSupportRssiInquiryResponse()
{
    return HCI_SUPPORT_RSSI_INQUIRY_RESPONSE(g_readLocalSupportedFeaturesResult.lmpFeatures.raw);
}

bool BTM_IsControllerSupportEirInquiryResponse()
{
    return HCI_SUPPORT_EIR_INQUIRY_RESPONSE(g_readLocalSupportedFeaturesResult.lmpFeatures.raw);
}

bool BTM_IsControllerSupportRoleSwitch()
{
    return HCI_SUPPORT_ROLE_SWITCH(g_readLocalSupportedFeaturesResult.lmpFeatures.raw);
}

bool BTM_IsControllerSupportHoldMode()
{
    return HCI_SUPPORT_HOLD_MODE(g_readLocalSupportedFeaturesResult.lmpFeatures.raw);
}

bool BTM_IsControllerSupportSniffMode()
{
    return HCI_SUPPORT_SNIFF_MODE(g_readLocalSupportedFeaturesResult.lmpFeatures.raw);
}

bool BTM_IsControllerSupportEsco()
{
    return HCI_SUPPORT_ESCO_EV3(g_readLocalSupportedFeaturesResult.lmpFeatures.raw) ||
           HCI_SUPPORT_ESCO_EV4(g_readLocalSupportedFeaturesResult.lmpFeatures.raw) ||
           HCI_SUPPORT_ESCO_EV5(g_readLocalSupportedFeaturesResult.lmpFeatures.raw);
}

bool BTM_IsControllerSupportSecureSimplePairing()
{
    return HCI_SUPPORT_SECURE_SIMPLE_PAIRING(g_readLocalSupportedFeaturesResult.lmpFeatures.raw);
}

bool BTM_IsControllerSupportSecureConnections()
{
    return HCI_SUPPORT_SECURE_CONNECTIONS(
        g_readLocalExtendedFeaturesResult[EXTENDED_FEATURES_PAGE_2].extendedLMPFeatures);
}

bool BTM_IsControllerSupportNonFlushablePacketBoundaryFlag()
{
    return HCI_SUPPORT_NON_FLUSHABLE_PACKET_BONDARY_FLAG(g_readLocalSupportedFeaturesResult.lmpFeatures.raw);
}

bool BTM_IsControllerSupportLePing()
{
    return HciSupportLePing(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportLlPrivacy()
{
    return HciSupportLlPrivacy(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportLe2MPhy()
{
    return HciSupportLe2MPhy(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportLeCodedPhy()
{
    return HciSupportLeCodedPhy(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportLeReadPhy()
{
    return HciSupportLeReadPhy(g_readLocalSupportedCommandsResult.supportedCommands);
}

bool BTM_IsControllerSupportLeExtendedAdvertising()
{
    return HciSupportLeExtendedAdvertising(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportLeSetExtendedScanParameters()
{
    return HciSupportLeSetExtendedScanParameters(g_readLocalSupportedCommandsResult.supportedCommands);
}

bool BTM_IsControllerSupportLeSetExtendedScanEnable()
{
    return HciSupportLeSetExtendedScanEnable(g_readLocalSupportedCommandsResult.supportedCommands);
}

bool BTM_IsControllerSupportLeExtendedCreateConnection()
{
    return HciSupportLeExtendedCreateConnection(g_readLocalSupportedCommandsResult.supportedCommands);
}

bool BTM_IsControllerSupportLeDataPacketLengthExtension()
{
    return HciSupportLeDataPacketLengthExtension(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportChannelSelectionAlgorithm2()
{
    return HciSupportChannelSelectionAlgorithm2(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportLeReadTransmitPower()
{
    return HciSupportLeReadTransmitPower(g_readLocalSupportedCommandsResult.supportedCommands);
}

// Reads the LE features global populated during BTM setup (Read Local Supported Features) with
// no locking: the value is written by the setup path and only read afterwards, so the contract
// is "call after BTM_Setup() completed and before BTM_Close()", never concurrently with setup.
// All in-repo call sites satisfy this; a future caller must too.
bool BTM_IsControllerSupportLePowerControl()
{
    // Bit 33 (LE Power Control Request, Vol 6 Part B 4.6.33) is the spec-correct
    // feature bit for host-side power control (LE Transmit Power Reporting / LE
    // Path Loss Monitoring). The old definition read bit 52, which in the spec is
    // the unrelated bit 52 range of Features (4.6.52+ reserved area); corrected as
    // part of the 5.3 feature-bit audit (M4).
    return HciSupportLePowerControlRequest(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

// BLUETOOTH SPECIFICATION Version 5.3 | Vol 6, Part B, 4.6.34-4.6.36
// Bit 36 Periodic Advertising ADI support / bit 37 Connection Subrating /
// bit 39 Channel Classification. Same read-only contract as the queries above:
// call after BTM_Setup() completed, never concurrently with setup.
bool BTM_IsControllerSupportLeConnectionSubrating()
{
    return HciSupportLeConnectionSubrating(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportLePeriodicAdvAdiSupport()
{
    return HciSupportLePeriodicAdvAdiSupport(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportLeChannelClassification()
{
    return HciSupportLeChannelClassification(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

// BLUETOOTH SPECIFICATION Version 5.4 | Vol 6, Part B, 4.6.33,3 / 4.6.37-4.6.39
// Bit 40 Advertising Coding Selection / bit 41 Advertising Coding Selection (Host
// Support) / bit 43 PAwR - Advertiser / bit 44 PAwR - Scanner. Same read-only
// contract as the queries above: call after BTM_Setup() completed, never
// concurrently with setup.
bool BTM_IsControllerSupportLeAdvCodingSel()
{
    return HciSupportLeAdvCodingSel(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

// Bit 41 is a Host Support bit the controller only sets on request via LE Set
// Host Feature (see HciSupportLeAdvCodingSelHost note). Exposed for informational
// logging only; capability decisions gate on bit 40.
bool BTM_IsControllerSupportLeAdvCodingSelHost()
{
    return HciSupportLeAdvCodingSelHost(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportPawrAdvertiser()
{
    return HciSupportPawrAdvertiser(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportPawrScanner()
{
    return HciSupportPawrScanner(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

// BLUETOOTH SPECIFICATION Version 6.0 | Vol 6, Part B, 4.6 (Table 4.10)
// Reads the local feature caches populated during BTM setup. Bit 63 (page 0) is
// read from the legacy 8-byte 0x0003 result because the init gate for 0x0087
// must not depend on the 248B cache that only 0x0087 fills (self-lock). Bits
// 64/65 (page 1) have no page-1 data in the 8-byte cache and read the 248B
// 0x0087 result; when bit 63 is clear that cache stays zeroed and they read
// false, matching the pre-BT6.0 baseline.
bool BTM_IsControllerSupportLeExtendedFeatureSet()
{
    return HciSupportLeExtendedFeatureSet(&g_leReadLocalSupportedFeaturesResult.leFeatures);
}

bool BTM_IsControllerSupportLeMonitoringAdvertisers()
{
    return HciSupportLeMonitoringAdvertisers(
        &g_leReadAllLocalSupportedFeaturesResult.leFeatures);
}

bool BTM_IsControllerSupportLeFrameSpaceUpdate()
{
    return HciSupportLeFrameSpaceUpdate(
        &g_leReadAllLocalSupportedFeaturesResult.leFeatures);
}

// BLUETOOTH SPECIFICATION Version 6.0 | Vol 6, Part B, 4.6 (Table 4.10)
// Bit 42 (Decision-Based Advertising Filtering) lives on page 0, so it reads the
// legacy 8-byte 0x0003 cache and does not depend on the 0x0087 full-page read.
bool BTM_IsControllerSupportLeDecisionBasedAdvertisingFiltering()
{
    return HciSupportLeDecisionBasedAdvertisingFiltering(
        g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

// BLUETOOTH SPECIFICATION Version 6.0 | Vol 6, Part B, 4.6 (Table 4.10)
// Bit 45 (ISOAL Unsegmented Framed Mode) is a page-0 feature bit: it reads the
// legacy 8-byte 0x0003 cache and does not depend on the 0x0087 full-page read.
bool BTM_IsControllerSupportLeUnsegmentedFramedMode()
{
    return HciSupportLeUnsegmentedFramedMode(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

// BLUETOOTH SPECIFICATION Version 6.0 | Vol 6, Part B, 4.6 (Table 4.10)
// Bit 46 (Channel Sounding) is a page-0 feature bit: it reads the legacy 8-byte
// 0x0003 cache and does not depend on the 0x0087 full-page read. Gates whether the
// local Controller supports CS at all; the Host Support bit (47) is declared later.
bool BTM_IsControllerSupportLeChannelSounding()
{
    return HciSupportLeChannelSounding(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportLeReadRfPathCompensation()
{
    return HciSupportLeReadRfPathCompensation(g_readLocalSupportedCommandsResult.supportedCommands);
}

bool BTM_IsControllerSupportLeWriteRfPathCompensation()
{
    return HciSupportLeWriteRfPathCompensation(g_readLocalSupportedCommandsResult.supportedCommands);
}

bool BTM_IsControllerSupportConnectionParametersRequestProcedure()
{
    return HciSupportConnectionParametersRequestProcedure(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportLePeriodicAdvertising()
{
    return HciSupportLePeriodicAdvertising(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

// BLUETOOTH SPECIFICATION Version 5.1 | Vol 6, Part B
// 4.6.16-4.6.25 FEATURE SUPPORT (Direction Finding / PAST / Sleep Clock Accuracy)
bool BTM_IsControllerSupportConnectionCteRequest()
{
    return HciSupportConnectionCteRequest(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportConnectionCteResponse()
{
    return HciSupportConnectionCteResponse(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportConnectionlessCteTransmitter()
{
    return HciSupportConnectionlessCteTransmitter(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportConnectionlessCteReceiver()
{
    return HciSupportConnectionlessCteReceiver(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportAntennaSwitchingDuringCteTransmissionAod()
{
    return HciSupportAntennaSwitchingDuringCteTransmissionAod(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportAntennaSwitchingDuringCteReceptionAoa()
{
    return HciSupportAntennaSwitchingDuringCteReceptionAoa(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportReceivingConstantToneExtensions()
{
    return HciSupportReceivingConstantToneExtensions(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportPeriodicAdvertisingSyncTransferSender()
{
    return HciSupportPeriodicAdvertisingSyncTransferSender(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportPeriodicAdvertisingSyncTransferRecipient()
{
    return HciSupportPeriodicAdvertisingSyncTransferRecipient(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportSleepClockAccuracyUpdates()
{
    return HciSupportSleepClockAccuracyUpdates(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

bool BTM_IsControllerSupportRemotePublicKeyValidation()
{
    return HciSupportRemotePublicKeyValidation(g_leReadLocalSupportedFeaturesResult.leFeatures.raw);
}

// Returns the cached LE Read Antenna Information (7.8.87) result. Lock-free:
// the result is written once by the init sequence on the Stack thread and never
// modified afterwards, so no reader can observe a torn update; callers must not
// invoke this before controller setup completes (returns BT_BAD_STATUS until a
// successful read fills the cache).
int BTM_GetLeAntennaInformation(uint8_t *supportedSwitchingSamplingRates, uint8_t *numberOfAntennae,
    uint8_t *maxLengthOfSwitchingPattern, uint8_t *maxCteLength)
{
    if (g_leReadAntennaInformationResult.status != HCI_SUCCESS) {
        // Not cached yet: the init sequence only reads it when the controller
        // reports antenna switching support (Bits 21/22), and a failed read
        // leaves the status at HCI_HARDWARE_FAILURE.
        return BT_BAD_STATUS;
    }

    // Output parameters are optional; callers may query individual fields.
    if (supportedSwitchingSamplingRates != NULL) {
        *supportedSwitchingSamplingRates = g_leReadAntennaInformationResult.supportedSwitchingSamplingRates;
    }
    if (numberOfAntennae != NULL) {
        *numberOfAntennae = g_leReadAntennaInformationResult.numberOfAntennae;
    }
    if (maxLengthOfSwitchingPattern != NULL) {
        *maxLengthOfSwitchingPattern = g_leReadAntennaInformationResult.maxLengthOfSwitchingPattern;
    }
    if (maxCteLength != NULL) {
        *maxCteLength = g_leReadAntennaInformationResult.maxCteLength;
    }
    return BT_SUCCESS;
}

int BTM_GetLeMaxDataLength(uint16_t *maxTxOctets, uint16_t *maxTxTime, uint16_t *maxRxOctets, uint16_t *maxRxTime)
{
    if (maxTxOctets == NULL || maxTxTime == NULL || maxRxOctets == NULL || maxRxTime == NULL) {
        return BT_BAD_PARAM;
    }

    if (g_btmControllerLock == NULL || g_leReadMaximumDataLengthMutex == NULL) {
        // Controller has not been initialized yet; return Bluetooth LE default values.
        *maxTxOctets = LE_DEFAULT_MAX_TX_OCTETS;
        *maxTxTime = LE_DEFAULT_MAX_TX_TIME;
        *maxRxOctets = LE_DEFAULT_MAX_RX_OCTETS;
        *maxRxTime = LE_DEFAULT_MAX_RX_TIME;
        return BT_SUCCESS;
    }

    MutexLock(g_btmControllerLock);
    if (g_leReadMaximumDataLengthMutex == NULL) {
        MutexUnlock(g_btmControllerLock);
        *maxTxOctets = LE_DEFAULT_MAX_TX_OCTETS;
        *maxTxTime = LE_DEFAULT_MAX_TX_TIME;
        *maxRxOctets = LE_DEFAULT_MAX_RX_OCTETS;
        *maxRxTime = LE_DEFAULT_MAX_RX_TIME;
        return BT_SUCCESS;
    }

    MutexLock(g_leReadMaximumDataLengthMutex);
    MutexUnlock(g_btmControllerLock);

    if (!BTM_IsControllerSupportLeDataPacketLengthExtension() || !g_leReadMaximumDataLengthValid) {
        *maxTxOctets = LE_DEFAULT_MAX_TX_OCTETS;
        *maxTxTime = LE_DEFAULT_MAX_TX_TIME;
        *maxRxOctets = LE_DEFAULT_MAX_RX_OCTETS;
        *maxRxTime = LE_DEFAULT_MAX_RX_TIME;
    } else {
        *maxTxOctets = g_leReadMaximumDataLengthResult.supportedMaxTxOctets;
        *maxTxTime = g_leReadMaximumDataLengthResult.supportedMaxTxTime;
        *maxRxOctets = g_leReadMaximumDataLengthResult.supportedMaxRxOctets;
        *maxRxTime = g_leReadMaximumDataLengthResult.supportedMaxRxTime;

        if (*maxTxOctets < LE_DEFAULT_MAX_TX_OCTETS || *maxTxOctets > LE_MAX_TX_OCTETS_MAX ||
            *maxTxTime < LE_DEFAULT_MAX_TX_TIME || *maxTxTime > LE_MAX_TX_TIME_MAX ||
            *maxRxOctets < LE_DEFAULT_MAX_RX_OCTETS || *maxRxOctets > LE_MAX_RX_OCTETS_MAX ||
            *maxRxTime < LE_DEFAULT_MAX_RX_TIME || *maxRxTime > LE_MAX_RX_TIME_MAX) {
            LOG_WARN("%{public}s: controller returned out-of-range data length, using defaults", __FUNCTION__);
            *maxTxOctets = LE_DEFAULT_MAX_TX_OCTETS;
            *maxTxTime = LE_DEFAULT_MAX_TX_TIME;
            *maxRxOctets = LE_DEFAULT_MAX_RX_OCTETS;
            *maxRxTime = LE_DEFAULT_MAX_RX_TIME;
        }
    }
    MutexUnlock(g_leReadMaximumDataLengthMutex);

    return BT_SUCCESS;
}

bool BtmGetLocalSupportedFeature(HciLmpFeatures *lmpFeature)
{
    *lmpFeature = g_readLocalSupportedFeaturesResult.lmpFeatures;
    return true;
}

int BTM_GetLocalAddr(BtAddr *addr)
{
    if (addr == NULL) {
        return BT_BAD_PARAM;
    }

    int result = BT_SUCCESS;
    if (g_readBdAddrResult.status != HCI_SUCCESS) {
        result = BT_BAD_STATUS;
    } else {
        errno_t err = memcpy_s(addr->addr, BT_ADDRESS_SIZE, g_readBdAddrResult.bdAddr.raw, BT_ADDRESS_SIZE);
        if (err == EOK) {
            addr->type = BT_PUBLIC_DEVICE_ADDRESS;
        } else {
            result = BT_NO_MEMORY;
        }
    }
    return result;
}

int BTM_GetLocalSupportedFeatures(uint8_t features[8])
{
    int result = BT_SUCCESS;

    if (g_readLocalSupportedFeaturesResult.status == HCI_SUCCESS) {
        errno_t err = memcpy_s(
            features, LMP_FEATURES_SIZE, g_readLocalSupportedFeaturesResult.lmpFeatures.raw, LMP_FEATURES_SIZE);
        if (err != EOK) {
            result = BT_NO_MEMORY;
        }
    } else {
        result = BT_BAD_STATUS;
    }

    return result;
}

int BTM_GetLocalVersionInformation(BtmLocalVersionInformation *localVersion)
{
    if (localVersion == NULL) {
        return BT_BAD_PARAM;
    }

    if (g_readLocalVersionResult.status != HCI_SUCCESS) {
        return BT_OPERATION_FAILED;
    }

    localVersion->hciVersion = g_readLocalVersionResult.hciVersion;
    localVersion->hciRevision = g_readLocalVersionResult.hciRevision;
    localVersion->lmpVersion = g_readLocalVersionResult.lmpVersion;
    localVersion->manufacturerName = g_readLocalVersionResult.manufacturerName;
    localVersion->lmpSubversion = g_readLocalVersionResult.lmpSubversion;

    return BT_SUCCESS;
}

int BtmGetWhiteListSize(uint8_t *whiteListSize)
{
    if (g_leReadWhiteListSizeResult.status != HCI_SUCCESS) {
        return BT_OPERATION_FAILED;
    }

    *whiteListSize = g_leReadWhiteListSizeResult.whiteListSize;

    return BT_SUCCESS;
}

int BtmGetResolvingListSize(uint8_t *resolvingListSize)
{
    if (g_leReadResolvingListSizeResult.status != HCI_SUCCESS) {
        return BT_OPERATION_FAILED;
    }

    *resolvingListSize = g_leReadResolvingListSizeResult.resolvingListSize;

    return BT_SUCCESS;
}

// Validate the codec state and deep-copy the lists into the scratch buffers so
// the returned pointers cannot be freed concurrently by BtmCloseController.
// The caller must hold g_btmControllerLock. Returns BT_SUCCESS and the copied
// counts via out-params, or BT_OPERATION_FAILED when the state cannot be copied.
static int BtmCopyLocalSupportedCodecs(size_t *standardCount, size_t *vendorCount)
{
    if (g_readLocalSupportedCodecsResult != HCI_SUCCESS) {
        return BT_OPERATION_FAILED;
    }

    BtmLocalSupportedCodecs *copy = &g_localSupportedCodecs;
    size_t stdCount = copy->numberOfSupportedCodecs;
    size_t venCount = copy->numberOfSupportedVendorSpecificCodecs;
    if ((stdCount > 0 && copy->supportedCodecs == NULL) ||
        (venCount > 0 && copy->vendorSpecificCodecs == NULL)) {
        return BT_OPERATION_FAILED;
    }
    if (stdCount > 0 &&
        memcpy_s(g_localSupportedCodecsCopy, sizeof(g_localSupportedCodecsCopy), copy->supportedCodecs,
            stdCount) != EOK) {
        return BT_OPERATION_FAILED;
    }
    if (venCount > 0 &&
        memcpy_s(g_localVendorSpecificCodecsCopy, sizeof(g_localVendorSpecificCodecsCopy),
            copy->vendorSpecificCodecs, venCount * sizeof(BtmVendorSpecificCodec)) != EOK) {
        return BT_OPERATION_FAILED;
    }
    *standardCount = stdCount;
    *vendorCount = venCount;
    return BT_SUCCESS;
}

int BTM_GetLocalSupportedCodecs(BtmLocalSupportedCodecs **localSupportedCodes)
{
    if (localSupportedCodes == NULL) {
        return BT_BAD_PARAM;
    }

    if (g_btmControllerLock != NULL) {
        MutexLock(g_btmControllerLock);
    }

    size_t standardCount = 0;
    size_t vendorCount = 0;
    int ret = BtmCopyLocalSupportedCodecs(&standardCount, &vendorCount);
    if (ret != BT_SUCCESS) {
        if (g_btmControllerLock != NULL) {
            MutexUnlock(g_btmControllerLock);
        }
        return ret;
    }

    // Function-local static: one instance shared by all calls, written only under
    // g_btmControllerLock. The returned pointer stays valid until the next call to
    // BTM_GetLocalSupportedCodecs, which is the documented API contract.
    static BtmLocalSupportedCodecs scratch = {
        .supportedCodecs = g_localSupportedCodecsCopy,
        .vendorSpecificCodecs = g_localVendorSpecificCodecsCopy,
    };
    scratch.numberOfSupportedCodecs = (uint8_t)standardCount;
    scratch.numberOfSupportedVendorSpecificCodecs = (uint8_t)vendorCount;

    *localSupportedCodes = &scratch;

    if (g_btmControllerLock != NULL) {
        MutexUnlock(g_btmControllerLock);
    }

    return BT_SUCCESS;
}

int BTM_GetAclDataPacketLength(uint16_t *aclDataPacketLength)
{
    if (g_readBufferSizeResult.status != HCI_SUCCESS) {
        return BT_OPERATION_FAILED;
    }

    *aclDataPacketLength = g_readBufferSizeResult.hcAclDataPacketLength;

    return BT_SUCCESS;
}

int BTM_GetLeAclDataPacketLength(uint16_t *leAclDataPacketLength)
{
    if (g_leReadBufferSizeResult.status != HCI_SUCCESS) {
        return BT_OPERATION_FAILED;
    }

    if (g_leReadBufferSizeResult.hcLeAclDataPacketLength) {
        *leAclDataPacketLength = g_leReadBufferSizeResult.hcLeAclDataPacketLength;
    } else {
        *leAclDataPacketLength = g_readBufferSizeResult.hcAclDataPacketLength;
    }

    return BT_SUCCESS;
}

void BtmCloseController()
{
    // Invalidate the cached DLE state. The mutexes are intentionally left alive
    // (and their global pointers are not cleared) to avoid use-after-free races
    // with API calls or HCI callbacks that may still reference them during teardown.
    if (g_btmControllerLock != NULL) {
        MutexLock(g_btmControllerLock);
    }

    if (g_localSupportedCodecs.supportedCodecs) {
        MEM_MALLOC.free(g_localSupportedCodecs.supportedCodecs);
        g_localSupportedCodecs.supportedCodecs = NULL;
    }
    if (g_localSupportedCodecs.vendorSpecificCodecs) {
        MEM_MALLOC.free(g_localSupportedCodecs.vendorSpecificCodecs);
        g_localSupportedCodecs.vendorSpecificCodecs = NULL;
    }
    g_localSupportedCodecs.numberOfSupportedCodecs = 0;
    g_localSupportedCodecs.numberOfSupportedVendorSpecificCodecs = 0;
    g_readLocalSupportedCodecsResult = HCI_HARDWARE_FAILURE;

    if (g_leReadMaximumDataLengthMutex != NULL) {
        MutexLock(g_leReadMaximumDataLengthMutex);
        g_leReadMaximumDataLengthPending = false;
        g_leReadMaximumDataLengthValid = false;
        g_leReadMaximumDataLengthResult.status = HCI_HARDWARE_FAILURE;
        MutexUnlock(g_leReadMaximumDataLengthMutex);
    }

    if (g_btmControllerLock != NULL) {
        MutexUnlock(g_btmControllerLock);
    }

    // Prevent any in-flight HCI callback from being dispatched after the state is invalidated.
    // Deregister outside g_btmControllerLock to avoid lock-order inversion with the HCI
    // event dispatcher, which holds the callback-list lock while invoking callbacks that
    // acquire g_btmControllerLock.
    HCI_DeregisterEventCallbacks(&g_hciEventCallbacks);
}
