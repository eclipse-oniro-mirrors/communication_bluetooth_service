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

#ifndef GAP_INTERNAL_H
#define GAP_INTERNAL_H

#include "gap_def.h"
#include "gap_le_if.h"

#include "btm.h"
#include "hci/hci.h"
#include "hci/hci_le_controller_5_0.h"
#include "hci/hci_le_controller_6_0.h"
#include "hci/hci_error.h"
#include "l2cap_le_if.h"
#include "smp/smp.h"

// Spec-defined limits for BLE 5.0 periodic advertising, shared across GAP modules.
// Periodic advertising reuses the public advertising-set handle and SID ranges from gap_le_if.h.
#define GAP_PERIODIC_ADV_HANDLE_MAX GAP_LE_ADV_HANDLE_MAX
// Periodic Advertising Sync Handle is a 12-bit value: Range 0x0000-0x0EFF,
// all other values Reserved (Core Spec 5.0, Vol 2, Part E 7.8.69).
#define GAP_PERIODIC_ADV_SYNC_HANDLE_MAX 0x0EFF
#define GAP_PERIODIC_ADV_INTERVAL_MIN 0x0006
#define GAP_PERIODIC_ADV_INTERVAL_MAX 0xFFFF
#define GAP_PERIODIC_ADV_DATA_LENGTH_MAX 0xFC
#define GAP_PERIODIC_ADV_PROPERTIES_MASK 0x0001
#define GAP_PERIODIC_ADV_OPERATION_MAX 0x04
#define GAP_PERIODIC_ADV_SID_MAX GAP_LE_ADV_SID_MAX
#define GAP_PERIODIC_ADV_SKIP_MAX 0x01F3
#define GAP_PERIODIC_ADV_SYNC_TIMEOUT_MIN 0x000A
#define GAP_PERIODIC_ADV_SYNC_TIMEOUT_MAX 0x4000
#define GAP_PERIODIC_ADV_ENABLE_TRUE 0x01
// 5.3 Enable parameter bits of HCI_LE_Set_Periodic_Advertising_Enable
// (Vol 4, Part E, 7.8.63): bit 1 includes the ADI field in AUX_SYNC_IND PDUs.
#define GAP_PERIODIC_ADV_ENABLE_INCLUDE_ADI 0x02
#define GAP_PERIODIC_ADV_ENABLE_TRUE_ADI (GAP_PERIODIC_ADV_ENABLE_TRUE | GAP_PERIODIC_ADV_ENABLE_INCLUDE_ADI)
// Bluetooth 6.0 (Vol 4, Part E, 7.8.149) LE Enable Monitoring Advertisers:
// Enable is 0x00 disable or 0x01 enable/restart; all other values are RFU.
#define GAP_MONITORED_ADV_ENABLE_TRUE 0x01
#define GAP_LE_RF_PATH_COMPENSATION_MIN (-1280)
#define GAP_LE_RF_PATH_COMPENSATION_MAX (1280)
#define GAP_LE_TEST_DATA_LENGTH_MAX 0xFF

// Sync_Handle value reserved for the LE receiver test (Bluetooth 5.1, Vol 2,
// Part E, 7.8.82 Set Connectionless IQ Sampling Enable).
#define GAP_LE_RX_TEST_SYNC_HANDLE 0x0FFF
// Connection handle is a 12-bit value (0x0000-0x0EFF); 0x0FFF is reserved
// (Core Spec 5.1, Vol 2, Part E, 7.8.83-7.8.92).
#define GAP_LE_CONNECTION_HANDLE_MAX 0x0EFF

#ifdef __cplusplus
extern "C" {
#endif

void GapChangeHCIAddr(BtAddr *addr, const HciBdAddr *hciAddr, uint8_t addrType);
bool GapIsEmptyAddr(const uint8_t *addr);
bool GapAddrCompare(const BtAddr *addr1, const BtAddr *addr2);
bool GapCompareChannelID(GAP_SecMultiplexingProtocol protocolID, GapSecChannel channelID1, GapSecChannel channelID2);

void GapRegisterHciEventCallbacks(void);
void GapDeregisterHciEventCallbacks(void);
void GapRegisterBtmAclCallbacks(void);
void GapDeregisterBtmAclCallbacks(void);
void GapIsRemoteDeviceSupportHostSecureSimplePairingAsync(const BtAddr *addr);

void GapRegisterSmCallbacks(void);
void GapDeregisterSmCallbacks(void);
int GapLePeriodicAdvSyncInit(void);
void GapLePeriodicAdvSyncDeinit(void);
// Initialize/destroy LE callback lifecycle mutexes and clear callback state.
// Covers g_leConnUpdateCallback (connection parameter/PHY/data length events),
// g_leControllerCallback (controller info/test events), and the advertising callbacks
// managed by g_leAdvCallback / g_leExAdvCallback.
int GapLeCallbackInit(void);
int GapLeCallbackDeinit(void);
void GapLeAdvCallbackInit(void);
void GapLeAdvCallbackDeinit(void);

void GapRegisterL2capCallbacks(void);
void GapDeregisterL2capCallbacks(void);
int GapLeConnectionParameterUpdateReq(uint16_t aclHandle, const L2capLeConnectionParameter *param);
void GapLeConnectionParameterUpdateRsp(uint16_t aclHandle, uint8_t id, uint16_t result);

#ifdef GAP_BREDR_SUPPORT

bool GapIsBredrEnable(void);
ScanModeBlock *GapGetScanModeBlock(void);
void GapScanModeDisable(void);
void GapScanModeFinalize(void);
int GapUpdateClassOfDeviceForDiscoverable(bool limited);
InquiryBlock *GapGetInquiryBlock(void);
RemoteNameBlock *GapGetRemoteNameBlock(void);
GAP_SecurityMode *GapGetSecurityMode(void);
ProfileSecurityBlock *GapGetProfileSecurityBlock(void);
ConnectionInfoBlock *GapGetConnectionInfoBlock(void);
EncryptionBlock *GapGetEncryptionBlock(void);
bool GapIsBondMode(void);
bool GapFindConnectionDeviceByAddr(void *nodeData, void *param);
bool GapFindConnectionDeviceByHandle(void *nodeData, void *param);
bool GapFindCmpListData(void *nodeData, void *param);
void GapStopUseAclConnection(void *dev);
void GapStartUseAclConnection(DeviceInfo *device, uint64_t timeMs);
int GapReadNewLocalOOBData(void);
bool GapIsKeyMissingRetry(void);

void GapAclConnectionComplete(const BtmAclConnectCompleteParam *param, void *context);
void GapAclDisconnectionComplete(uint8_t status, uint16_t connectionHandle, uint8_t reason, void *context);
void GapWriteScanEnableComplete(const HciWriteScanEnableReturnParam *param);
void GapWriteInquiryScanActivityComplete(const HciWriteInquiryScanActivityReturnParam *param);
void GapWriteInquiryScanTypeComplete(const HciWriteInquiryScanTypeReturnParam *param);
void GapWriteCurrentIACLAPComplete(const HciWriteCurrentIacLapReturnParam *param);
void GapWritePageScanActivityComplete(const HciWritePageScanActivityReturnParam *param);
void GapWritePageScanTypeComplete(const HciWritePageScanTypeReturnParam *param);
void GapWriteClassOfDeviceComplete(const HciWriteClassofDeviceReturnParam *param);
void GapSetExtendedInquiryResponseComplete(const HciWriteExtendedInquiryResponseReturnParam *param);

void GapInquiryCancelComplete(const HciInquiryCancelReturnParam *param);
void GapGetRemoteNameCancelComplete(const HciRemoteNameRequestCancelReturnParam *param);
void GapOnInquiryComplete(const HciInquiryCompleteEventParam *eventParam);
void GapOnInquiryResult(const HciInquiryResultEventParam *eventParam);
void GapOnInquiryResultRssi(const HciInquiryResultWithRssiEventParam *eventParam);
void GapOnEntendedInquiryResult(const HciExtendedInquiryResultEventParam *eventParam);
void GapOnGetRemoteNameComplete(const HciRemoteNameRequestCompleteEventParam *eventParam);

void GapAuthenticationClearInfo(RequestSecInfo *reqInfo);
void GapAuthenticationRetry(DeviceInfo *deviceInfo, RequestSecInfo *reqInfo, uint8_t hciStatus);
void GapRequestSecurityProcess(void);
void GapUpdateSecurityRequest(DeviceInfo *devInfo, enum DeviceSecurityEvent event, uint8_t hciStatus);
void GapRemoteDeviceSupportHostSecureSimplePairingCallback(const BtAddr *addr, bool support);
void GapDoAuthenticationCallback(const void *req);
void GapDoSecurityCallback(void *req);

void GapLinkKeyRequestReplyComplete(const HciLinkKeyRequestReplyReturnParam *param);
void GapLinkKeyRequestNegativeReplyComplete(const HciLinkKeyRequestNegativeReplyReturnParam *param);
void GapPINCodeRequestReplyComplete(const HciPinCodeRequestReplyReturnParam *param);
void GapPINCodeRequestNegativeReplyComplete(const HciPinCodeRequestNegativeReplyReturnParam *param);
void GapIOCapabilityRequestReplyComplete(const HciIOCapabilityRequestReplyReturnParam *param);
void GapIOCapabilityRequestNegativeReplyComplete(const HciIoCapabilityRequestNegativeReplyReturnParam *param);
void GapOnIOCapabilityResponseEvent(const HciIoCapabilityResponseEventParam *eventParam);
void GapUserConfirmationRequestReplyComplete(const HciUserConfirmationRequestReplyReturnParam *param);
void GapUserConfirmationRequestNegativeReplyComplete(const HciUserConfirmationRequestNegativeReplyReturnParam *param);
void GapUserPasskeyRequestReplyComplete(const HciUserPasskeyRequestReplyReturnParam *param);
void GapUserPasskeyRequestNegativeReplyComplete(const HciUserPasskeyRequestNegativeReplyReturnParam *param);
void GapRemoteOOBDataRequestReplyComplete(const HciRemoteOobDataRequestReplyReturnParam *param);
void GapRemoteOOBExtendedDataRequestReplyComplete(const HciRemoteOobExtendedDataRequestReplyReturnParam *param);
void GapRemoteOOBDataRequestNegativeReplyComplete(const HciRemoteOobDataRequestNegativeReplyReturnParam *param);
void GapReadLocalOobDataComplete(const HciReadLocalOOBDataReturnParam *param);
void GapOnSimplePairingComplete(const HciSimplePairingCompleteEventParam *eventParam);
void GapReadLocalOobExtendedDataComplete(const HciReadLocalOobExtendedDataReturnParam *param);
void GapOnAuthenticationComplete(const HciAuthenticationCompleteEventParam *eventParam);
void GapOnEncryptionChangeEvent(const HciEncryptionChangeEventParam *eventParam);
void GapOnEncryptionChangeV2Event(const HciEncryptionChangeV2EventParam *eventParam);
void GapOnPINCodeRequestEvent(const HciPinCodeRequestEventParam *eventParam);
void GapOnLinkKeyRequestEvent(const HciLinkKeyRequestEventParam *eventParam);
void GapOnLinkKeyNotificationEvent(const HciLinkKeyNotificationEventParam *eventParam);
void GapOnEncryptionKeyRefreshComplete(const HciEncryptionKeyRefreshCompleteEventParam *eventParam);
void GapOnIOCapabilityRequestEvent(const HciIoCapabilityRequestEventParam *eventParam);
void GapOnUserConfirmationRequestEvent(const HciUserConfirmationRequestEventParam *eventParam);
void GapOnUserPasskeyRequestEvent(const HciUserPasskeyRequestEventParam *eventParam);
void GapOnRemoteOOBDataRequestEvent(const HciRemoteOobDataRequestEventParam *eventParam);
void GapRemoteOOBDataRequestReplyComplete(const HciRemoteOobDataRequestReplyReturnParam *param);
void GapRemoteOOBExtendedDataRequestReplyComplete(const HciRemoteOobExtendedDataRequestReplyReturnParam *param);
void GapOnUserPasskeyNotificationEvent(const HciUserPasskeyNotificationEventParam *eventParam);
#endif

#ifdef GAP_LE_SUPPORT

bool GapIsLeEnable(void);
bool GapLeRolesCheck(uint8_t role);
void GapFreeLeDeviceInfo(void *data);
void GapFreeLeSignatureRequest(void *data);
void GapFreeReportRPAResolveInfo(void *data);
LeBondBlock *GapGetLeBondBlock(void);
LeConnectionInfoBlock *GapGetLeConnectionInfoBlock(void);
LeSignatureBlock *GapGetLeSignatureBlock(void);
LeRandomAddressBlock *GapGetLeRandomAddressBlock(void);
LeExAdvBlock *GapGetLeExAdvBlock(void);
bool GapIsLeBondableMode(void);
LeLocalInfo *GapGetLeLocalInfo(void);
bool GapAddrIsResolvablePrivateAddress(const BtAddr *addr);
bool GapAddrIsStaticAddress(const BtAddr *addr);
bool GapAddrIsPublicAddress(const BtAddr *addr);
bool GapAddrIsIdentityAddress(const BtAddr *addr);
bool GapFindLeConnectionDeviceByAddr(void *nodeData, void *param);
bool GapFindLeConnectionDeviceByHandle(void *nodeData, void *param);

int GAP_RegisterExAdvRouterCallback(const GapExAdvRouterCallback *callback, void *context);
int GAP_DeregisterExAdvRouterCallback(void);

void GapLeReadMaximumAdvertisingDataLengthComplete(const HciLeReadMaximumAdvertisingDataLengthReturnParam *param);
void GapLeReadNumberofSupportedAdvertisingSetsComplete(
    const HciLeReadNumberofSupportedAdvertisingSetsReturnParam *param);
void GapLeSetAdvertisingSetRandomAddressComplete(const HciLeSetAdvertisingSetRandomAddressReturnParam *param);
void GapLeSetExtendedAdvertisingParametersComplete(const HciLeSetExtendedAdvertisingParametersReturnParam *param);
void GapLeSetExtendedAdvertisingDataComplete(const HciLeSetExtendedAdvertisingDataReturnParam *param);
void GapLeSetExtendedScanResponseDataComplete(const HciLeSetExtendedScanResponseDataReturnParam *param);
void GapLeSetDecisionDataComplete(const HciLeSetDecisionDataReturnParam *param);
void GapLeSetExtendedAdvertisingEnableComplete(const HciLeSetExtendedAdvertisingEnableReturnParam *param);
void GapOnLeScanRequestReceivedEvent(const HciLeScanRequestReceivedEventParam *eventParam);
void GapLeRemoveAdvertisingSetComplete(const HciLeRemoveAdvertisingSetReturnParam *param);
void GapLeClearAdvertisingSetsComplete(const HciLeClearAdvertisingSetsReturnParam *param);
void GapOnLeAdvertisingSetTerminated(const HciLeAdvertisingSetTerminatedEventParam *eventParam);
void GapLeAdvSetParamComplete(const HciLeSetAdvertisingParametersReturnParam *param);
void GapLeAdvReadTxPowerComplete(const HciLeReadAdvertisingChannelTxPowerReturnParam *param);
void GapLeAdvSetDataComplete(const HciLeSetAdvertisingDataReturnParam *param);
void GapLeAdvSetScanRspDataComplete(const HciLeSetScanResponseDataReturnParam *param);
void GapLeAdvSetEnableComplete(const HciLeSetAdvertisingEnableReturnParam *param);

void GapLeScanSetParamComplete(const HciLeSetExtendedScanParametersReturnParam *param);
void GapOnLeAdvertisingReportEvent(const HciLeAdvertisingReportEventParam *eventParam);
void GapLeScanSetEnableComplete(const HciLeSetScanEnableReturnParam *param);
void GapOnLeExtendedAdvertisingReportEvent(const HciLeExtendedAdvertisingReportEventParam *eventParam);
void GapOnLeDirectedAdvertisingReport(const HciLeDirectedAdvertisingReportEventParam *eventParam);
void GapOnLeScanTimeoutEvent(const void *eventParam);
void GapLeSetExtendedScanParametersComplete(const HciLeSetExtendedScanParametersReturnParam *param);
void GapLeSetExtendedScanEnableComplete(const HciLeSetExtendedScanEnableReturnParam *param);
void GapLeSetDecisionInstructionsComplete(const HciLeSetDecisionInstructionsReturnParam *param);
void GapGenerateRPAResult(uint8_t status, const uint8_t *addr);
void GapResolveRPAResult(uint8_t status, bool result, const uint8_t *addr, const uint8_t *irk);

int GapLeRequestSecurityProcess(LeDeviceInfo *deviceInfo);
void GapLeDoPair(const void *addr);
void GapLeAuthenticationRequest(uint16_t handle, uint8_t pairMethod, const uint8_t *displayValue);
void GapLePairResult(uint16_t handle, uint8_t status, const SMP_PairResult *result);
void GapLeRemotePairRequest(uint16_t handle, const SMP_PairParam *param);
void GapLeRemotePairResponse(uint16_t handle, const SMP_PairParam *param);
void GapLeRemoteSecurityRequest(uint16_t handle, uint8_t authReq);
void GapLeLongTermKeyRequest(uint16_t handle, const uint8_t *random, uint16_t ediv);
void GapLeEncryptionComplete(uint16_t handle, uint8_t status);
void GapLeGenerateSignatureResult(uint8_t status, const uint8_t *sign);
int GapRequestSigningAlgorithmInfo(const BtAddr *addr);
void GapClearPairingStatus(const BtAddr *addr);
void GapDoPairResultCallback(const BtAddr *addr, uint8_t status);
void GapLeSecurityDisconnectCleanup(LeDeviceInfo *deviceInfo);
#ifdef BT_STACK_TEST
/* Test-only hooks for signature disconnect/reconnect interleaving tests. */
bool GapLeSignatureAddGenerationRequestForTest(
    uint16_t handle, uint32_t counter, bool processing, GAPSignatureGenerationResult callback, void *context);
uint32_t GapLeSignaturePendingCountForTest(void);
void GapLeSignatureClearPendingForTest(void);
#endif

void GapWriteAuthenticatedPayloadTimeoutComplete(const HciWriteAuthenticatedPayloadTimeoutReturnParam *param);
void GapOnAuthenticatedPayloadTimeoutExpiredEvent(const HciAuthenticatedPayloadTimeoutExpiredEventParam *eventParam);
void GapLeSetHostChannelClassificationComplete(const HciLeSetHostChannelClassificationReturnParam *param);
void GapLeReadChannelMapComplete(const HciLeReadChannelMapReturnParam *param);
void GapLeRemoteConnectionParameterRequestReplyComplete(
    const HciLeRemoteConnectionParameterRequestReplyReturnParam *param);
void GapLeRemoteConnectionParameterRequestNegativeReplyComplete(
    const HciLeRemoteConnectionParameterRequestNegativeReplyReturnParam *param);
void GapOnLeConnectionUpdateCompleteEvent(const HciLeConnectionUpdateCompleteEventParam *eventParam);
void GapOnLeRemoteConnectionParameterRequestEvent(const HciLeRemoteConnectionParameterRequestEventParam *eventParam);
void GapLeReadPhyComplete(const HciLeReadPhyReturnParam *param);
void GapLeSetDefaultPhyComplete(const HciLeSetDefaultPhyReturnParam *param);
void GapLeEnhancedReadTransmitPowerLevelComplete(const HciLeEnhancedReadTransmitPowerLevelReturnParam *param);
void GapLeSetPathLossReportingParametersComplete(const HciLeSetPathLossReportingParametersReturnParam *param);
void GapLeSetPathLossReportingEnableComplete(const HciLeSetPathLossReportingEnableReturnParam *param);
void GapLeSetTransmitPowerReportingEnableComplete(const HciLeSetTransmitPowerReportingEnableReturnParam *param);
void GapLePathLossThresholdEvent(const HciLePathLossThresholdEventParam *eventParam);
void GapLeTransmitPowerReportingEvent(const HciLeTransmitPowerReportingEventParam *eventParam);
// Connection Subrating (5.3, 7.8.123/7.8.124/7.7.65,35) handlers, owned by
// gap_le_subrate.c. Task targets of the gap_hci_receive.c wrappers; they run
// on the Stack thread and dispatch the registered GapLeSubrateCallback.
void GapLeSetDefaultSubrateComplete(const HciLeSetDefaultSubrateReturnParam *param);
void GapLeSubrateRequestComplete(const HciLeSubrateRequestReturnParam *param);
void GapLeSubrateChangeEvent(const HciLeSubrateChangeEventParam *eventParam);
void GapLeSetPhyComplete(const HciLeSetPhyReturnParam *param);
void GapOnLePhyUpdateCompleteEvent(const HciLePhyUpdateCompleteEventParam *eventParam);
void GapLeSetDataLengthComplete(const HciLeSetDataLengthReturnParam *param);
void GapOnLeDataLengthChangeEvent(const HciLeDataLengthChangeEventParam *eventParam);
void GapOnLeFrameSpaceUpdateCompleteEvent(const HciLeFrameSpaceUpdateCompleteEventParam *eventParam);
void GapLeSetPeriodicAdvertisingParametersComplete(
    const HciLeSetPeriodicAdvertisingParametersReturnParam *param);
void GapLeSetPeriodicAdvertisingDataComplete(const HciLeSetPeriodicAdvertisingDataReturnParam *param);
void GapLeSetPeriodicAdvertisingEnableComplete(const HciLeSetPeriodicAdvertisingEnableReturnParam *param);
void GapLePeriodicAdvertisingCreateSyncCancelComplete(
    const HciLePeriodicAdvertisingCreateSyncCancelReturnParam *param);
void GapLePeriodicAdvertisingTerminateSyncComplete(const HciLePeriodicAdvertisingTerminateSyncReturnParam *param);
void GapOnLePeriodicAdvertisingSyncEstablishedEvent(
    const HciLePeriodicAdvertisingSyncEstablishedEventParam *eventParam);
void GapOnLePeriodicAdvertisingReportEvent(const HciLePeriodicAdvertisingReportEventParam *eventParam);
void GapOnLePeriodicAdvertisingSyncLostEvent(const HciLePeriodicAdvertisingSyncLostEventParam *eventParam);
void GapLeAddDeviceToPeriodicAdvertiserListComplete(
    const HciLeAddDeviceToPeriodicAdvertiserListReturnParam *param);
void GapLeRemoveDeviceFromPeriodicAdvertiserListComplete(
    const HciLeRemoveDeviceFromPeriodicAdvertiserListReturnParam *param);
void GapLeClearPeriodicAdvertiserListComplete(const HciLeClearPeriodicAdvertiserListReturnParam *param);
void GapLeReadPeriodicAdvertiserListSizeComplete(const HciLeReadPeriodicAdvertiserListSizeReturnParam *param);
// Bluetooth 6.0 (Vol 4, Part E, 7.8.146-150 / 7.7.65,47) Monitoring Advertisers
// task targets, owned by gap_le_scan.c and dispatched from gap_hci_receive.c.
void GapLeAddDeviceToMonitoredAdvertisersListComplete(
    const HciLeAddDeviceToMonitoredAdvertisersListReturnParam *param);
void GapLeRemoveDeviceFromMonitoredAdvertisersListComplete(
    const HciLeRemoveDeviceFromMonitoredAdvertisersListReturnParam *param);
void GapLeClearMonitoredAdvertisersListComplete(const HciLeClearMonitoredAdvertisersListReturnParam *param);
void GapLeReadMonitoredAdvertisersListSizeComplete(const HciLeReadMonitoredAdvertisersListSizeReturnParam *param);
void GapLeEnableMonitoringAdvertisersComplete(const HciLeEnableMonitoringAdvertisersReturnParam *param);
void GapOnLeMonitoredAdvertisersReportEvent(const HciLeMonitoredAdvertisersReportEventParam *eventParam);
void GapLeReadTransmitPowerComplete(const HciLeReadTransmitPowerReturnParam *param);
void GapLeReadRfPathCompensationComplete(const HciLeReadRfPathCompensationReturnParam *param);
void GapLeWriteRfPathCompensationComplete(const HciLeWriteRfPathCompensationReturnParam *param);
void GapLeReadSuggestedDefaultDataLengthComplete(const HciLeReadSuggestedDefaultDataLengthReturnParam *param);
void GapLeWriteSuggestedDefaultDataLengthComplete(const HciLeWriteSuggestedDefaultDataLengthReturnParam *param);
void GapLeReadMaximumDataLengthComplete(const HciLeReadMaximumDataLengthReturnParam *param);
void GapLeEnhancedReceiverTestComplete(const HciLeEnhancedReceiverTestReturnParam *param);
void GapLeEnhancedTransmitterTestComplete(const HciLeEnhancedTransmitterTestReturnParam *param);

// Bluetooth 5.1 (Vol 2, Part E, 7.8.78-7.8.92) command completion handlers.
// GapLeReceiverTestV3Complete and GapLeTransmitterTestV3Complete live in gap_le_conn.c;
// the connectionless CTE transmit handlers live in gap_le_adv.c; the IQ sampling and
// PA receive enable handlers live in gap_le_scan.c; the rest live in gap_le_conn.c.
void GapLeReceiverTestV3Complete(const HciLeReceiverTestV3ReturnParam *param);
void GapLeTransmitterTestV3Complete(const HciLeTransmitterTestV3ReturnParam *param);
void GapLeSetConnectionlessCteTransmitParametersComplete(
    const HciLeSetConnectionlessCteTransmitParametersReturnParam *param);
void GapLeSetConnectionlessCteTransmitEnableComplete(
    const HciLeSetConnectionlessCteTransmitEnableReturnParam *param);
void GapLeSetConnectionlessIqSamplingEnableComplete(
    const HciLeSetConnectionlessIqSamplingEnableReturnParam *param);
void GapLeSetConnectionCteReceiveParametersComplete(
    const HciLeSetConnectionCteReceiveParametersReturnParam *param);
void GapLeSetConnectionCteTransmitParametersComplete(
    const HciLeSetConnectionCteTransmitParametersReturnParam *param);
void GapLeConnectionCteRequestEnableComplete(const HciLeConnectionCteRequestEnableReturnParam *param);
void GapLeConnectionCteResponseEnableComplete(const HciLeConnectionCteResponseEnableReturnParam *param);
void GapLeReadAntennaInformationComplete(const HciLeReadAntennaInformationReturnParam *param);
void GapLeSetPeriodicAdvertisingReceiveEnableComplete(
    const HciLeSetPeriodicAdvertisingReceiveEnableReturnParam *param);
void GapLePeriodicAdvertisingSyncTransferComplete(
    const HciLePeriodicAdvertisingSyncTransferReturnParam *param);
void GapLePeriodicAdvertisingSetInfoTransferComplete(
    const HciLePeriodicAdvertisingSetInfoTransferReturnParam *param);
void GapLeSetPeriodicAdvertisingSyncTransferParametersComplete(
    const HciLeSetPeriodicAdvertisingSyncTransferParametersReturnParam *param);
void GapLeSetDefaultPeriodicAdvertisingSyncTransferParametersComplete(
    const HciLeSetDefaultPeriodicAdvertisingSyncTransferParametersReturnParam *param);

// Bluetooth 5.1 (Vol 2, Part E, 7.7.65,21-7.7.65,24) event handlers.
void GapOnLeConnectionlessIqReportEvent(const HciLeConnectionlessIqReportEventParam *eventParam);
void GapOnLeConnectionIqReportEvent(const HciLeConnectionIqReportEventParam *eventParam);
void GapOnLeCteRequestFailedEvent(const HciLeCteRequestFailedEventParam *eventParam);
void GapOnLePeriodicAdvertisingSyncTransferReceivedEvent(
    const HciLePeriodicAdvertisingSyncTransferReceivedEventParam *eventParam);

// CTE callback group lifecycle, owned by gap_le_conn.c. Other gap_le_* files
// fetch the registered callback through GapLeCteCallbackGet/Release.
int GapLeCteCallbackInit(void);
void GapLeCteCallbackDeinit(void);
bool GapLeCteCallbackGet(GapLeCteCallback *callback, void **context);
void GapLeCteCallbackRelease(void);

// Power-control callback group lifecycle, owned by gap_le_power.c. The
// registered callback is fetched through GapLePowerControlCallbackGet/Release.
int GapLePowerControlCallbackInit(void);
void GapLePowerControlCallbackDeinit(void);

// Connection Subrating callback group lifecycle, owned by gap_le_subrate.c.
// Same single-slot by-value registration and ref-counted dispatch model as the
// power-control group above.
int GapLeSubrateCallbackInit(void);
void GapLeSubrateCallbackDeinit(void);

// PAwR (periodic advertising with responses) advertiser buffer/callback
// lifecycle, owned by gap_le_pawr_adv.c. The callback is a plain single-slot
// group (GAP-task only) and the per-handle payload buffers are owned by the
// GAP task as well; see the module file comment.
int GapLePawrAdvInit(void);
void GapLePawrAdvDeinit(void);

// Bluetooth 5.4 (Vol 2, Part E, 7.7.65,36/37, 7.8.61 [v2]/7.8.125) PAwR
// advertiser command completions and event handlers, owned by gap_le_pawr_adv.c.
// Task targets of the gap_hci_receive.c wrappers; they run on the GAP task
// and dispatch the registered GapPawrAdvCallback.
void GapLeSetPeriodicAdvertisingParametersV2Complete(
    const HciLeSetPeriodicAdvertisingParametersV2ReturnParam *param);
void GapLeSetPeriodicAdvertisingSubeventDataComplete(
    const HciLeSetPeriodicAdvertisingSubeventDataReturnParam *param);
void GapOnLePeriodicAdvertisingSubeventDataRequestEvent(
    const HciLePeriodicAdvertisingSubeventDataRequestEventParam *eventParam);
void GapOnLePeriodicAdvertisingResponseReportEvent(
    const HciLePeriodicAdvertisingResponseReportEventParam *eventParam);

// PAwR (periodic advertising with responses) sync-side (scanner/observer)
// callback lifecycle, owned by gap_le_pawr_sync.c. Same plain single-slot
// group model as the advertiser side above; see the module file comment.
int GapLePawrSyncInit(void);
void GapLePawrSyncDeinit(void);

// Bluetooth 5.4 (Vol 2, Part E, 7.7.65,14/15/24, 7.8.126/127) PAwR sync-side
// command completions and event handlers, owned by gap_le_pawr_sync.c. Task
// targets of the gap_hci_receive.c wrappers; they run on the GAP task and
// dispatch the registered GapPawrSyncCallback. The event handlers receive
// the full [v2] parameters; the [v1] prefixes of the same events keep being
// consumed by the pre-5.4 handlers in gap_le_scan.c (double dispatch is done
// by the gap_hci_receive.c wrappers).
void GapLeSetPeriodicAdvertisingResponseDataComplete(
    const HciLeSetPeriodicAdvertisingResponseDataReturnParam *param);
void GapLeSetPeriodicSyncSubeventComplete(const HciLeSetPeriodicSyncSubeventReturnParam *param);
void GapOnLePawrSyncEstablishedEvent(const HciLePeriodicAdvertisingSyncEstablishedV2EventParam *eventParam);
void GapOnLePawrSyncReportEvent(const HciLePeriodicAdvertisingReportV2EventParam *eventParam);
void GapOnLePawrSyncTransferReceivedEvent(
    const HciLePeriodicAdvertisingSyncTransferReceivedV2EventParam *eventParam);

// Validates a 5.1 antenna switching pattern: length 0 with NULL antennaIds, or
// length 0x02-0x4B with a non-NULL antennaIds array. Defined in gap_le_adv.c.
int GapLeCteAntennaIdsCheck(uint8_t lengthOfSwitchingPattern, const uint8_t *antennaIds);
bool GapLeDeviceNeedBond(const LeDeviceInfo *deviceInfo);
void GapLeConnectionComplete(
    uint8_t status, uint16_t connectionHandle, const BtAddr *addr, uint8_t role, void *context);
void GapLeDisconnectionComplete(uint8_t status, uint16_t connectionHandle, uint8_t reason, void *context);

void GapReceiveL2capParameterUpdateReq(
    uint16_t aclHandle, uint8_t id, const L2capLeConnectionParameter *param, void *ctx);
void GapReceiveL2capParameterUpdateRsp(uint16_t aclHandle, uint16_t result, void *ctx);

#endif

#ifdef __cplusplus
}
#endif

#endif
