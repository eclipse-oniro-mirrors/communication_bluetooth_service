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

/**
 * @addtogroup Bluetooth
 * @{
 *
 * @brief Generic Access Profile
 *
 */

/**
 * @file gap_le_if.h
 *
 * @brief bluetooth gap interface
 *
 */

#ifndef GAP_LE_IF_H
#define GAP_LE_IF_H

#include "gap_comm.h"
#include "gap_le_if_5_1.h"
#include "gap_le_if_5_3.h"
#include "gap_le_if_constants.h"

#ifdef __cplusplus
extern "C" {
#endif

/// phyOptions parameter used by GAPIF_LeSetPhy when Coded PHY is preferred
#define GAP_LE_PHY_OPTIONS_CODED_NO_PREFERENCE (0x0000)
#define GAP_LE_PHY_OPTIONS_CODED_S2 (0x0001)
#define GAP_LE_PHY_OPTIONS_CODED_S8 (0x0002)

/// Current PHY of a connection reported by lePhyUpdateComplete/leReadPhyResult.
/// GAP_LE_TEST_PHY_CODED_S2 is not valid for connection PHY; it is only used by
/// GAPIF_LeEnhancedTransmitterTest.
#define GAP_LE_PHY_1M (0x01)
#define GAP_LE_PHY_2M (0x02)
#define GAP_LE_PHY_CODED (0x03)
#define GAP_LE_TEST_PHY_CODED_S2 (0x04)

/// LE test channel range (0x00 - 0x27)
#define GAP_LE_TEST_CHANNEL_MAX (0x27)

/// Advertising set handle range (0x00 - 0xEF)
#define GAP_LE_ADV_HANDLE_MAX (0xEF)

/// Advertising SID range (0x00 - 0x0F)
#define GAP_LE_ADV_SID_MAX (0x0F)

/// LE data length range (Vol 6 Part B 4.5.10 / 4.6.6).
#define GAP_LE_DATA_LENGTH_OCTETS_MIN (0x001B)
#define GAP_LE_DATA_LENGTH_OCTETS_MAX (0x00FB)
#define GAP_LE_DATA_LENGTH_TIME_MIN (0x0148)
#define GAP_LE_DATA_LENGTH_TIME_MAX (0x4290)
// Minimum txTime (us) required for a given txOctets value in an LE ACL data packet
// on the LE 1M PHY: preamble(1) + Access Address(4) + LL header(2) + payload(N)
// + MIC(4) + CRC(3) = 14 octets overhead at 8us/octet = 112 + 8*N us. TxOctets
// excludes the MIC, but the controller counts the MIC on the air when computing
// the packet time (Vol 6 Part B 2.1: PDU up to 257 octets incl. MIC; 4.5.10
// Table 4.3: min 328 us = (27+14)*8; Vol 2 Part E 7.8.33: TxTime min 0x0148).
// For LE 2M the coefficient is 4 and the overhead is 56; for LE Coded PHY the
// constants depend on the coding scheme (Vol 6 Part B Table 2.1).
#define GAP_LE_DATA_LENGTH_TIME_PER_OCTET (8)
#define GAP_LE_DATA_LENGTH_TIME_OVERHEAD (112)

/// LE enhanced test modulation index (0x00 - 0x01).
#define GAP_LE_TEST_MODULATION_INDEX_MAX (0x01)
/// LE enhanced transmitter test packet payload type (0x00 - 0x07).
#define GAP_LE_TEST_PACKET_PAYLOAD_MAX (0x07)

/// Periodic advertising create sync filter policy. Use of function GAPIF_LePeriodicAdvCreateSync
#define GAP_PERIODIC_ADV_SYNC_FILTER_POLICY_DISABLED (0x00)
#define GAP_PERIODIC_ADV_SYNC_FILTER_POLICY_ENABLED (0x01)

/// GapPeriodicAdvSyncCallback(struct) --> syncReport(function pointer) -->dataStatus(parameters)
/// Periodic advertising report data status.
#define GAP_PERIODIC_ADV_REPORT_DATA_COMPLETE (0x00)
#define GAP_PERIODIC_ADV_REPORT_DATA_INCOMPLETE_MORE (0x01)
#define GAP_PERIODIC_ADV_REPORT_DATA_INCOMPLETE_TRUNCATED (0x02)

/// fragment preference
#define GAP_CONTROLLER_MAY_FRAGMENT (0x00)
#define GAP_CONTROLLER_SHOULD_NOT_FRAGMENT (0x01)

/**
 * @brief       Extended Advertising enable parameter structure
 */
typedef struct {
    uint8_t advHandle;    /// Extended Advertising handle
    uint16_t duration;    /// Advertising duration (n * 10ms, 0 is no limit)
    uint8_t maxExAdvEvt;  /// maximum number of advertising events (0 is no limit)
} GapExAdvSet;

/**
 * @brief       Extended Advertising callback function structure
 *
 * New fields may be added to the end of this structure in future releases.
 * Callers should use C99 designated initializers (e.g. { .exAdvSetParamResult = ... })
 * or assign each member explicitly. C++11/14/17 callers must use explicit per-member
 * assignment because designated initializers are only available from C++20 onward.
 */
/* Secondary subscriber for the two events the BTIF advertiser needs but the
 * service layer already owns the primary GapExAdvCallback slot. Handle is
 * carried explicitly because the HCI Set Param Complete has no handle field. */
typedef struct {
    void (*exAdvSetParamResult)(uint8_t status, uint8_t advHandle, uint8_t selectTxPower, void *context);
    void (*exAdvTerminatedAdvSet)(
        uint8_t status, uint8_t advHandle, uint16_t connectionHandle, uint8_t completedNumber, void *context);
    /* Delivered when the controller confirms removal of an advertising set.
     * BTIF uses it to recycle the handle only after the command completes. */
    void (*exAdvRemoveHandleResult)(uint8_t status, uint8_t advHandle, void *context);
} GapExAdvRouterCallback;

typedef struct {
    void (*exAdvSetRandAddrResult)(uint8_t status, void *context);
    void (*exAdvSetParamResult)(uint8_t status, uint8_t selectTxPower, void *context);
    void (*exAdvSetDataResult)(uint8_t status, void *context);
    void (*exAdvSetScanRspDataResult)(uint8_t status, void *context);
    void (*exAdvSetEnableResult)(uint8_t status, void *context);
    void (*exAdvRemoveHandleResult)(uint8_t status, void *context);
    void (*exAdvClearHandleResult)(uint8_t status, void *context);
    void (*exAdvScanRequestReceived)(uint8_t advHandle, const BtAddr *scannerAddr, void *context);
    void (*exAdvTerminatedAdvSet)(
        uint8_t status, uint8_t advHandle, uint16_t connectionHandle, uint8_t completedNumber, void *context);
    void (*periodicAdvSetParamResult)(uint8_t status, void *context);
    void (*periodicAdvSetDataResult)(uint8_t status, void *context);
    void (*periodicAdvSetEnableResult)(uint8_t status, void *context);
    void (*exAdvSetDecisionDataResult)(uint8_t status, void *context);
} GapExAdvCallback;

/**
 * @brief       Advertising parameter structure
 */
typedef struct {
    uint16_t advIntervalMin;  /// Minimum advertising interval (0x0020-0x4000)
    uint16_t advIntervalMax;  /// Maximum advertising interval (0x0020-0x4000)
    uint8_t advChannelMap;    /// Used channel of Advertising
    const BtAddr *peerAddr;   /// Target bluetooth address of directed advertising
    uint8_t advFilterPolicy;  /// Advertising filter policy
} GapLeAdvParam;

/**
 * @brief       Extended advertising parameter structure
 */
typedef struct {
    uint32_t advIntervalMin;          /// Minimum advertising interval (0x000020-0xFFFFFF)
    uint32_t advIntervalMax;          /// Maximum advertising interval (0x000020-0xFFFFFF)
    uint8_t advChannelMap;            /// Used channel of Advertising
    const BtAddr *peerAddr;           /// Target bluetooth address of directed advertising
    uint8_t advFilterPolicy;          /// Advertising filter policy
    uint8_t primaryAdvPhy;            /// Primary Advertising PHY
    uint8_t secondaryAdvMaxSkip;      /// Maximum number that can be skipped before the AUX_ADV_IND.
    uint8_t secondaryAdvPhy;          /// Secondary Advertising PHY
    uint8_t advSid;                   /// Value of the Advertising SID subfield in the ADI field of the PDU
    uint8_t scanRequestNotifyEnable;  /// Scan request notifications enabled (0x01 is enabled)
} GapLeExAdvParam;

/// BLE legacy advertising type
#define GAP_ADV_TYPE_CONN_UNDIR 0x00
#define GAP_ADV_TYPE_CONN_DIR_HIGH_DUTY 0x01
#define GAP_ADV_TYPE_SCAN_UNDIR 0x02
#define GAP_ADV_TYPE_NON_CONN_UNDIR 0x03
#define GAP_ADV_TYPE_CONN_DIR_LOW_DUTY 0x04

/**
 * @brief       Legacy advertising callback structure
 */
typedef struct {
    void (*advSetParamResult)(uint8_t status, void *context);
    void (*advReadTxPower)(uint8_t status, int8_t txPower, void *context);
    void (*advSetDataResult)(uint8_t status, void *context);
    void (*advSetScanRspDataResult)(uint8_t status, void *context);
    void (*advSetEnableResult)(uint8_t status, void *context);
} GapAdvCallback;

/// Scan filter policy
#define GAP_SCAN_NOT_USE_WL (0x00)
#define GAP_SCAN_USE_WL (0x01)
#define GAP_SCAN_NOT_USE_WL_AND_IDENTITY (0x02)
#define GAP_SCAN_USE_WL_AND_IDENTITY (0x03)

/// Scan PHYs
#define GAP_EX_SCAN_PHY_1M (1 << 0)
#define GAP_EX_SCAN_PHY_CODED (1 << 2)

/**
 * @brief       BLE scan internal and window parameter structure
 */
typedef struct {
    uint16_t scanInterval;  /// scan internal
    uint16_t scanWindow;    /// scan window
} GapLeScanParameter;

/**
 * @brief       BLE scan parameter structure
 */
typedef struct {
    uint8_t scanType;         /// scan type
    GapLeScanParameter param;  /// scan internal and window parameter
} GapLeScanParam;

/**
 * @brief       Advertising report structure
 */
typedef struct {
    uint8_t dataLen;  /// Advertising data len
    uint8_t *data;    /// Advertising data
    int8_t rssi;      /// RSSI (127 is information not available)
} GapAdvReportParam;

/**
 * @brief       BLE scan result callback
 */
typedef struct {
    void (*advertisingReport)(
        uint8_t advType, const BtAddr *addr, GapAdvReportParam reportParam, const BtAddr *currentAddr, void *context);
    void (*scanSetParamResult)(uint8_t status, void *context);
    void (*scanSetEnableResult)(uint8_t status, void *context);
} GapScanCallback;

/**
 * @brief       Extended advertising report structure
 */
typedef struct {
    uint8_t primaryPhy;            /// Advertiser PHY
    uint8_t secondaryPhy;          /// Secondary advertiser PHY:
    uint8_t advertisingSid;        /// Value of the Advertising SID subfield in the ADI field of the PDU
    int8_t txPower;                /// TX power (127 is information not available)
    int8_t rssi;                   /// RSSI (127 is information not available)
    uint16_t periodicAdvInterval;  /// Periodic advertising interval
    const BtAddr *directAddr;      /// Directed advertising event address
    uint8_t dataLen;               /// Advertising data len
    uint8_t *data;                 /// Advertising data
    /// LE Coded PHY coding knowledge of primaryPhy/secondaryPhy (BLUETOOTH
    /// SPECIFICATION Version 5.4 | Vol 4, Part E, 7.7.65,13): 0x01 when the
    /// local Host has declared the Advertising Coding Selection Host Support
    /// LL feature (bit 41) - the Controller then reports the coding actually
    /// used by value-extension of the PHY fields: primaryPhy/secondaryPhy
    /// 0x04 = LE Coded with S=2, 0x03 = LE Coded with S=8. 0x00 (pre-5.4
    /// declaration): 0x03 = LE Coded with the coding not distinguishable and
    /// 0x04 is reserved and never reported. The semantics depend only on the
    /// reporting (local) side, never on the advertiser's features.
    uint8_t codingSelectionKnown;  /// PHY fields carry the exact S=2/S=8 coding
} GapExAdvReportParam;

/**
 * @brief       Directed advertising report structure
 */
typedef struct {
    const BtAddr *directAddr;  /// Directed advertising event address
    int8_t rssi;               /// RSSI (127 is information not available)
} GapDirectedAdvReportParam;

/**
 * @brief       Extended scan result structure
 */
typedef struct {
    void (*exAdvertisingReport)(
        uint8_t advType, const BtAddr *addr, GapExAdvReportParam reportParam, const BtAddr *currentAddr, void *context);
    void (*directedAdvertisingReport)(uint8_t advType, const BtAddr *addr, GapDirectedAdvReportParam reportParam,
        const BtAddr *currentAddr, void *context);
    void (*scanExSetParamResult)(uint8_t status, void *context);
    void (*scanExSetEnableResult)(uint8_t status, void *context);
    void (*scanTimeoutEvent)(void *context);
    // Set Decision Instructions result (7.8.145). Optional: CC status is reported
    // here (0x12/0x43, or 0xE1 on a send timeout); unregistered slots are skipped.
    void (*scanSetDecisionInstructionsResult)(uint8_t status, void *context);
} GapExScanCallback;

/**
 * @brief       BLE link layer control callback structure
 *
 * New fields may be added to the end of this structure in future releases.
 * Use C99 designated initializers or explicit per-member assignment to keep initialization
 * aligned with the current layout after renames or additions. C++11/14/17 callers must use
 * explicit per-member assignment because designated initializers are only available from C++20.
 * All callbacks in this structure are optional and may be set to NULL.
 * The implementation checks each pointer before invocation.
 * Note: earlier releases used the member names GapleSetHostChannelClassificationResult and
 * GapleReadChannelMapResult; they have been renamed to leSetHostChannelClassificationResult
 * and leReadChannelMapResult. Existing callers must update their initializer/member references.
 * Deprecated aliases are available as the UPPER_CASE macros GAPLE_SET_HOST_CHANNEL_CLASSIFICATION_RESULT
 * and GAPLE_READ_CHANNEL_MAP_RESULT below.
 */
// BLUETOOTH SPECIFICATION Version 6.0 | Vol 6, Part B, 5.1.30 / Vol 4 Part E 7.7.65,48
// Payload of the LE Frame Space Update Complete callback. status is the event status;
// the remaining fields are meaningful only when status is HCI_SUCCESS. On any non-success
// status they are set to 0 and must be ignored by the callback implementation. addr is the
// identity of the ACL whose frame space changed, initiator marks host/local vs peer
// initiated updates, frameSpace is the value now in use, and phys/spacingTypes are the
// non-zero masks describing which PHY/interval pairs the update applies to.
typedef struct {
    uint8_t status;
    BtAddr addr;
    uint8_t initiator;
    uint16_t frameSpace;
    uint8_t phys;
    uint16_t spacingTypes;
} GapLeFrameSpaceUpdateInfo;

// Extended connection callback type added in Bluetooth 6.0 for Frame Space Updates.
// The full event payload is passed in a single @p info structure so the callback
// signature stays small; @p context is the pointer supplied at registration.
typedef void (*GapLeFrameSpaceUpdateComplete)(const GapLeFrameSpaceUpdateInfo *info, void *context);
typedef struct {
    void (*leConnectionParameterReq)(const BtAddr *addr, uint16_t connIntervalMin, uint16_t connIntervalMax,
        uint16_t connLatency, uint16_t timeout, void *context);
    void (*leConnectionUpdateComplete)(uint8_t status, const BtAddr *addr, uint16_t connInterval, uint16_t connLatency,
        uint16_t timeout, void *context);
    void (*leSetHostChannelClassificationResult)(uint8_t result, void *context);
    void (*leReadChannelMapResult)(uint8_t result, const BtAddr *addr, uint64_t channelMap, void *context);
    void (*lePhyUpdateComplete)(
        uint8_t status, const BtAddr *addr, uint8_t txPhy, uint8_t rxPhy, void *context);
    void (*leReadPhyResult)(uint8_t status, const BtAddr *addr, uint8_t txPhy, uint8_t rxPhy, void *context);
    void (*leSetDefaultPhyResult)(uint8_t status, void *context);
    void (*leSetPhyResult)(uint8_t status, void *context);
    void (*leDataLengthChange)(const BtAddr *addr, uint16_t maxTxOctets, uint16_t maxTxTime, uint16_t maxRxOctets,
        uint16_t maxRxTime, void *context);
    void (*leSetDataLengthResult)(uint8_t status, const BtAddr *addr, void *context);
    // BLUETOOTH SPECIFICATION Version 6.0 | Vol 6, Part B, 5.1.30 / Vol 4 Part E 7.7.65,48
    // Delivered on each LE Frame Space Update Complete event for the ACL: host-issued
    // results and autonomous Local Controller / peer changes. A peer or autonomous
    // negotiation that changes no value produces no event. The new frame space value
    // in use is info->frameSpace; read it only when info->status is HCI_SUCCESS.
    GapLeFrameSpaceUpdateComplete leFrameSpaceUpdateComplete;
} GapLeConnCallback;


typedef struct {
    uint16_t connectionHandle;
    uint8_t phy;
    int8_t currentTransmitPowerLevel;
    int8_t maxTransmitPowerLevel;
} GapLeEnhancedReadTxPowerInfo;

typedef struct {
    uint16_t connectionHandle;
    uint8_t currentPathLoss;
    uint8_t zoneEntered;
} GapLePathLossThresholdInfo;

typedef struct {
    uint16_t connectionHandle;
    uint8_t highThreshold;
    uint8_t highHysteresis;
    uint8_t lowThreshold;
    uint8_t lowHysteresis;
    uint16_t minTimeSpent;
} GapLePathLossReportingParams;

typedef struct {
    uint8_t status;
    uint16_t connectionHandle;
    uint8_t reason;
    uint8_t phy;
    int8_t transmitPowerLevel;
    uint8_t transmitPowerLevelFlag;
    int8_t delta;
} GapLeTransmitPowerReportingInfo;

typedef struct {
    uint8_t status;
    uint16_t connectionHandle;
} GapLeStatusHandleInfo;

typedef struct {
    void (*enhancedReadTransmitPowerResult)(uint8_t status, const GapLeEnhancedReadTxPowerInfo *info, void *context);
    void (*setPathLossReportingParamsResult)(uint8_t status, const GapLeStatusHandleInfo *info, void *context);
    void (*setPathLossReportingEnableResult)(uint8_t status, const GapLeStatusHandleInfo *info, void *context);
    void (*setTransmitPowerReportingEnableResult)(uint8_t status, const GapLeStatusHandleInfo *info, void *context);
    void (*pathLossThreshold)(const GapLePathLossThresholdInfo *info, void *context);
    void (*transmitPowerReporting)(const GapLeTransmitPowerReportingInfo *info, void *context);
} GapLePowerControlCallback;

// Deprecated: legacy member names of GapLeConnCallback kept for source compatibility
// with earlier releases. New code must use the renamed members.
#define GAPLE_SET_HOST_CHANNEL_CLASSIFICATION_RESULT leSetHostChannelClassificationResult
#define GAPLE_READ_CHANNEL_MAP_RESULT leReadChannelMapResult

/**
 * @brief       Periodic advertising sync callback function structure
 *
 * New fields may be added to the end of this structure in future releases.
 * Callers should use C99 designated initializers or assign each member explicitly
 * to keep initialization aligned with the current layout after renames or additions.
 * C++11/14/17 callers must use explicit per-member assignment because designated
 * initializers are only available from C++20 onward.
 * All callbacks in this structure are optional and may be set to NULL.
 * The implementation checks each pointer before invocation.
 * The @a context supplied to GAPIF_RegisterPeriodicAdvSyncCallback is passed
 * unchanged to every callback.
 *
 * For @a syncReport, @a data is a temporary copy allocated by the GAP layer and
 * is only valid during the callback; it must not be modified or retained.
 * Copy the data if it is needed later. @a data may be NULL when @a dataLength is zero.
 * @a cteType is the Constant Tone Extension type from the LE Periodic Advertising
 * Report event. It is meaningful only when the peer controller supports Receiving
 * Constant Tone Extensions (Bluetooth 5.1, LE Feature Bit 23); otherwise it is
 * set to HCI_LE_CTE_TYPE_NONE (0xFF).
 */
typedef struct {
    void (*createSyncCancelResult)(uint8_t status, void *context);
    void (*terminateSyncResult)(uint8_t status, void *context);
    void (*syncEstablished)(uint8_t status, uint16_t syncHandle, uint8_t advSid, const BtAddr *advAddr, uint8_t advPhy,
        uint16_t periodicAdvInterval, void *context);
    void (*syncReport)(uint16_t syncHandle, int8_t txPower, int8_t rssi, uint8_t cteType, uint8_t dataStatus,
        uint8_t dataLength, const uint8_t *data, void *context);
    void (*syncLost)(uint16_t syncHandle, void *context);
    void (*addDeviceToPeriodicAdvertiserListResult)(uint8_t status, void *context);
    void (*removeDeviceFromPeriodicAdvertiserListResult)(uint8_t status, void *context);
    void (*clearPeriodicAdvertiserListResult)(uint8_t status, void *context);
    void (*readPeriodicAdvertiserListSizeResult)(uint8_t status, uint8_t listSize, void *context);
} GapPeriodicAdvSyncCallback;

/**
 * @brief       LE Monitored Advertisers callback function structure
 *
 * Bluetooth 6.0, Vol 6, Part B, 4.6.45 (Monitoring Advertisers). Single-slot:
 * registering again replaces the previous callback and context. All members are
 * optional and each is checked before invocation. @a addressType is passed
 * through unchanged from the LE Monitored Advertisers Report (Vol 4, Part E,
 * 7.7.65,47) and may be an identity address type 0x02/0x03 when the Resolving
 * List resolved the RPA. @a addr is a stack-local copy whose @c type carries
 * the same value as @a addressType; match addresses with GapAddrCompare, which
 * treats public/random and their identity forms as equal. It is valid only
 * during the callback, do not retain. C++11/14/17 callers must assign members
 * explicitly (designated initializers are only available from C++20 onward).
 */
typedef struct {
    void (*addDeviceToMonitoredAdvertisersListResult)(uint8_t status, void *context);
    void (*removeDeviceFromMonitoredAdvertisersListResult)(uint8_t status, void *context);
    void (*clearMonitoredAdvertisersListResult)(uint8_t status, void *context);
    void (*readMonitoredAdvertisersListSizeResult)(uint8_t status, uint8_t listSize, void *context);
    void (*enableMonitoringAdvertisersResult)(uint8_t status, void *context);
    void (*monitoredAdvertisersReport)(
        uint8_t addressType, const BtAddr *addr, uint8_t condition, void *context);
} GapMonitoredAdvertisersCallback;

// Condition values of the LE Monitored Advertisers Report (Vol 6, Part B, 4.4.3,8).
#define GAP_MONITORED_ADV_CONDITION_LOSS (0x00)      // below low RSSI past the timeout
#define GAP_MONITORED_ADV_CONDITION_RECOVERED (0x01) // RSSI >= high RSSI threshold

/**
 * @brief       LE controller information callback function structure
 *
 * New fields may be added to the end of this structure in future releases.
 * Callers should use C99 designated initializers (e.g. { .readTransmitPowerResult = ... })
 * or assign each member explicitly to avoid positional misalignment when the layout changes.
 * C++11/14/17 callers must use explicit per-member assignment because designated
 * initializers are only available from C++20 onward.
 * All callbacks in this structure are optional and may be set to NULL.
 * The implementation checks each pointer before invocation.
 */
typedef struct {
    void (*readTransmitPowerResult)(uint8_t status, int8_t minTxPower, int8_t maxTxPower, void *context);
    void (*readRfPathCompensationResult)(
        uint8_t status, int16_t txPathCompensation, int16_t rxPathCompensation, void *context);
    void (*writeRfPathCompensationResult)(uint8_t status, void *context);
    void (*readSuggestedDefaultDataLengthResult)(
        uint8_t status, uint16_t suggestedMaxTxOctets, uint16_t suggestedMaxTxTime, void *context);
    void (*writeSuggestedDefaultDataLengthResult)(uint8_t status, void *context);
    void (*readMaxDataLengthResult)(uint8_t status, uint16_t maxTxOctets, uint16_t maxTxTime, uint16_t maxRxOctets,
        uint16_t maxRxTime, void *context);
    void (*enhancedReceiverTestResult)(uint8_t status, void *context);
    void (*enhancedTransmitterTestResult)(uint8_t status, void *context);
} GapLeControllerCallback;


/**
 * @brief       BLE connection parameter structure
 */
typedef struct {
    uint16_t connIntervalMin;  /// Minimum value for the connection interval(n * 1.25ms 0x0006-0x0c80)
    uint16_t connIntervalMax;  /// Maximum value for the connection interval(n * 1.25ms 0x0006-0x0c80)
    uint16_t connLatency;      /// Slave latency for the connection (0x0000-0x01F3)
    uint16_t timeout;          /// Supervision timeout for the LE Link (n * 10ms 0x000A-0x0C80)
    uint16_t minCeLen;         /// Minimum length of connection event (n * 0.625ms 0x0000-0xFFFF)
    uint16_t maxCeLen;         /// Maximum length of connection event (n * 0.625ms 0x0000-0xFFFF)
} GapLeConnectionParameter;

/// BLE OOB Authentication data present
#define GAP_LE_OOB_DATA_NOT_PRESENT 0x00
#define GAP_LE_OOB_DATA_PRESENT 0x01

/// BLE authentication requirements
#define GAP_LE_AUTH_REQ_BONDING (1 << 0)
#define GAP_LE_AUTH_REQ_BIT_MITM (1 << 2)
#define GAP_LE_AUTH_REQ_BIT_SC (1 << 3)
#define GAP_LE_AUTH_REQ_BIT_KEYPRESS (1 << 4)
#define GAP_LE_AUTH_REQ_BIT_CT2 (1 << 5)

/// BLE key distribution
#define GAP_LE_KEY_DIST_ENC_KEY (1 << 0)
#define GAP_LE_KEY_DIST_ID_KEY (1 << 1)
#define GAP_LE_KEY_DIST_SIGN_KEY (1 << 2)

/**
 * @brief       BLE pair feature structure
 */
typedef struct {
    uint8_t ioCapability;   /// IO Capability
    uint8_t oobDataFlag;    /// OOB Authentication data present
    uint8_t authReq;        /// Authentication requirements
    uint8_t maxEncKeySize;  /// Maximum of Long Term Key size
    uint8_t initKeyDis;     /// Initiator Key Distribution / Generation
    uint8_t respKeyDis;     /// Responder Key Distribution / Generation
} GapLePairFeature;

/**
 * @brief       BLE encryption key structure
 */
typedef struct {
    uint8_t ltk[GAP_LTK_SIZE];  /// Long Term Key
    uint64_t rand;              /// Random Number
    uint16_t ediv;              /// Encrypted Diversifier
    uint8_t keySize;            /// Encryption Key Size
} LeEncKey;

/**
 * @brief       BLE identity key structure
 */
typedef struct {
    BtAddr identityAddr;        /// Identity Address
    uint8_t irk[GAP_IRK_SIZE];  /// Identity Resolving Key
} LeIdKey;

/**
 * @brief       BLE signature key structure
 */
typedef struct {
    uint8_t csrk[GAP_CSRK_SIZE];  /// Connection Signature Resolving Key
    uint32_t counter;             /// SignCounter
} LeSignKey;

/**
 * @brief       BLE SignCounter type
 */
typedef enum {
    LOCAL_SIGN_COUNTER,
    REMOTE_SIGN_COUNTER,
} GAP_SignCounterType;

/**
 * @brief       Signing Algorithm Info structure
 */
typedef struct {
    LeSignKey *localKey;
    LeSignKey *remoteKey;
} GapSigningAlgorithmInfo;

/**
 * @brief       BLE security callback structure
 */
typedef struct {
    void (*encryptionComplete)(uint8_t status, const BtAddr *addr, void *context);
    void (*leLocalEncryptionKeyReqEvent)(const BtAddr *addr, uint64_t rand, uint16_t ediv, void *context);
    void (*leRemoteEncryptionKeyReqEvent)(const BtAddr *addr, void *context);
    void (*GapRequestSigningAlgorithmInfo)(const BtAddr *addr, void *context);
    void (*leSignCounterChangeNotification)(
        const BtAddr *addr, GAP_SignCounterType type, uint32_t counter, void *context);
} GapLeSecurityCallback;

/**
 * @brief       level of LE security mode 1
 */
typedef enum {
    LE_MODE_1_LEVEL_1,
    LE_MODE_1_LEVEL_2,
    LE_MODE_1_LEVEL_3,
    LE_MODE_1_LEVEL_4,
} GAP_LeSecMode1Level;

/**
 * @brief       level of LE security mode 2
 */
typedef enum {
    LE_MODE_2_LEVEL_1,
    LE_MODE_2_LEVEL_2,
} GAP_LeSecMode2Level;

/**
 * @brief       BLE security status of le connection
 */
typedef enum {
    GAP_LE_NO_ENCRYPTION,
    GAP_LE_UNAUTHENTICATED_ENCRYPTION,
    GAP_LE_AUTHENTICATED_ENCRYPTION,
} GAP_LeSecurityStatus;

/**
 * @brief       BLE security result callback
 * @param[in]   addr                target device address
 * @param[in]   result              request result
 * @param[in]   status              security status of le connection
 * @param[in]   context             callback context
 */
typedef void (*GapLeRequestSecurityResult)(
    const BtAddr *addr, uint8_t result, GAP_LeSecurityStatus status, void *context);

typedef struct {
    LeEncKey *remoteEncKey;
    LeIdKey *remoteIdKey;
    LeSignKey *remoteSignKey;
    LeEncKey *localEncKey;
    LeSignKey *localSignKey;
} LePairedKeys;

/**
 * @brief       BLE link key value wrapper used for cross-transport key derivation.
 *              Passing the key by value avoids exposing a pointer to stack or
 *              temporary memory and guarantees the callback receives an independent copy.
 */
typedef struct {
    uint8_t key[GAP_LINKKEY_SIZE];
} GapLeLinkKey;

/**
 * @brief       BLE pair callback structure
 *
 * New fields may be added to the end of this structure in future releases.
 * Use C99 designated initializers or explicit per-member assignment to keep initialization
 * aligned with the current layout after renames or additions. C++11/14/17 callers must use
 * explicit per-member assignment because designated initializers are only available from C++20.
 * All callbacks in this structure are optional and may be set to NULL.
 * The implementation checks each pointer before invocation.
 */
typedef struct {
    void (*lePairFeatureReq)(const BtAddr *addr, bool localPair, void *context);
    void (*lePairFeatureInd)(const BtAddr *addr, GapLePairFeature remoteFrature, void *context);
    void (*lePairMethodNotify)(const BtAddr *addr, uint8_t pairMethod, void *context);
    void (*lePairKeyPressNotification)(const BtAddr *addr, uint8_t pressType, void *context);
    void (*lePairPassKeyReq)(const BtAddr *addr, void *context);
    void (*lePairPassKeyNotification)(const BtAddr *addr, uint32_t number, void *context);
    void (*lePairOobReq)(const BtAddr *addr, void *context);
    void (*lePairScOobReq)(const BtAddr *addr, void *context);
    void (*lePairScOobNotification)(const BtAddr *addr, GapOOBData *oobData, void *context);
    void (*lePairScUserConfirmReq)(const BtAddr *addr, uint32_t number, void *context);
    void (*lePairComplete)(const BtAddr *addr, uint8_t result, uint8_t keyType, void *context);
    void (*lePairKeyNotify)(const BtAddr *addr, LePairedKeys LeKeys, void *context);
    /* NOTE: linkKey is sensitive key material. The callback is invoked synchronously;
     * the value is zeroed immediately after the callback returns. Implementers must
     * copy |linkKey.key| during the callback, must not log or expose it, and must
     * securely erase any local copy when no longer needed. */
    void (*leDerivedLinkKey)(const BtAddr *addr, GapLeLinkKey linkKey, void *context);
} GapLePairCallback;

#define GAP_ENC_KEY_MIN_SIZE 0x07
#define GAP_ENC_KEY_MAX_SIZE 0x10

/**
 * @brief       BLE signature algorithm result
 */
typedef enum {
    GAP_SIGNATURE_OK,
    GAP_SIGNATURE_ERR_EXECUTION,
    GAP_SIGNATURE_ERR_COUNTER,
    GAP_SIGNATURE_ERR_ALGORITHM,
} GAP_SignatureResult;

/**
 * @brief       BLE signature algorithm data PDU
 */
typedef struct {
    const uint8_t *data;
    uint16_t dataLen;
} GapSignatureData;

typedef void (*GAPSignatureGenerationResult)(
    GAP_SignatureResult result, uint8_t signature[GAP_SIGNATURE_SIZE], void *context);

typedef void (*GAPSignatureConfirmationResult)(GAP_SignatureResult result, void *context);

/**
 * @brief       Set BLE Roles
 * @param[in]   role                BLE Roles
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeSetRole(uint8_t role);

/**
 * @brief       Set Static Identity Address if controller does not have a Public Device Address
 * @param[in/out]  addr             Static Identity Address
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeSetStaticIdentityAddr(uint8_t addr[BT_ADDRESS_SIZE]);

/**
 * @brief       Generate a local resolvable private address
 * @param[in]   callback            Generate RPA result function
 * @param[in]   context             Generate RPA result function context
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeGenResPriAddr(GenResPriAddrResult callback, void *context);

/**
 * @brief       Read the maximum length of intended advertising data supported by the Controller
 * @param[out]  len                length of intended advertising data or scan response data
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeExAdvGetMaxDataLen(uint16_t *len);

/**
 * @brief       Read the maximum number of advertising sets supported by the advertising Controller at the same time.
 * @param[out]  num                maximum number of advertising sets
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeExAdvGetMaxHandleNum(uint8_t *num);

/**
 * @brief       Register Extended advertising callback function
 * @param[in]   callback            Extended advertising callback structure
 * @param[in]   context             Extended advertising result callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_RegisterExAdvCallback(const GapExAdvCallback *callback, void *context);

/**
 * @brief       Register the secondary extended-advertising router callback
 * @details     Coexists with GAPIF_RegisterExAdvCallback; both subscribers
 *              receive exAdvSetParamResult / exAdvTerminatedAdvSet.
 */
BTSTACK_API int GAPIF_RegisterExAdvRouterCallback(const GapExAdvRouterCallback *callback, void *context);

/**
 * @brief       Deregister the secondary extended-advertising router callback
 */
BTSTACK_API int GAPIF_DeregisterExAdvRouterCallback(void);

/**
 * @brief       Deregister Extended advertising callback function
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_DeregisterExAdvCallback(void);

/**
 * @brief       Set the random device address used by advertising.
 * @param[in]   advHandle           used to identify an advertising set (0x00-0xEF)
 * @param[in]   addr                random device address
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeExAdvSetRandAddr(uint8_t advHandle, const uint8_t addr[BT_ADDRESS_SIZE]);

/**
 * @brief       Set the advertising parameter used by advertising.
 * @param[in]   advHandle           used to identify an advertising set (0x00-0xEF)
 * @param[in]   properties          intended Advertising property (16-bit; BT6.0 DBAF
 *                                  decision-PDU bits 7/8/9 defined in hci_def_le_cmd_6_0.h)
 * @param[in]   txPower            advertising TX power
 * @param[in]   advExParam          advertising parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeExAdvSetParam(
    uint8_t advHandle, uint16_t properties, int8_t txPower, GapLeExAdvParam advExParam);

/**
 * @brief       Set the advertising data used by advertising.
 * @param[in]   advHandle           used to identify an advertising set (0x00-0xEF)
 * @param[in]   operation           intended Advertising operation
 * @param[in]   fragmentPreference  fragment preference
 * @param[in]   advDataLength       advertising data length
 * @param[in]   advData             advertising data
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeExAdvSetData(
    uint8_t advHandle, uint8_t operation, uint8_t fragmentPreference, uint8_t advDataLength, const uint8_t *advData);

/**
 * @brief       Set the scan response data used by advertising.
 * @param[in]   advHandle           used to identify an advertising set (0x00-0xEF)
 * @param[in]   operation           intended Advertising operation
 * @param[in]   fragmentPreference  fragment preference
 * @param[in]   scanResponseDataLen scan response data length
 * @param[in]   scanResponseData    scan response data
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeExAdvSetScanRspData(uint8_t advHandle, uint8_t operation, uint8_t fragmentPreference,
    uint8_t scanResponseDataLen, const uint8_t *scanResponseData);

/**
 * @brief       Set the decision data for Decision-Based Advertising Filtering.
 * @param[in]   advHandle           advertising handle that receives the decision data (0x00-0xEF)
 * @param[in]   decisionTypeFlags   Decision_Type_Flags (bit 0: Resolvable Tag present)
 * @param[in]   decisionDataLength  length of decisionData (<= 8, >= 6 when Resolvable Tag present)
 * @param[in]   decisionData        decision data (Decision_Type specific content)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeExAdvSetDecisionData(uint8_t advHandle, uint8_t decisionTypeFlags, uint8_t decisionDataLength,
    const uint8_t *decisionData);

/**
 * @brief       Set the advertising enable used by advertising.
 * @param[in]   enable              advertising enable (0x00 is disable, 0x01 is enable)
 * @param[in]   numberOfSet         number of parameter (When disabled, 0 is to disable all)
 * @param[in]   advSet              advertising enable parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeExAdvSetEnable(uint8_t enable, uint8_t numberOfSet, const GapExAdvSet *advSet);

/**
 * @brief       Remove a single advertising set from the Controller.
 * @param[in]   advHandle           advertising handle
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeExAdvRemoveSet(uint8_t advHandle);

/**
 * @brief       Remove all advertising set of advertising.
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeExAdvClearHandle(void);

/**
 * @brief       Set the periodic advertising parameter of an advertising set.
 * @param[in]   advHandle           used to identify an advertising set (0x00-0xEF)
 * @param[in]   intervalMin         minimum periodic advertising interval (N * 1.25ms, 0x0006-0xFFFF)
 * @param[in]   intervalMax         maximum periodic advertising interval (N * 1.25ms, 0x0006-0xFFFF)
 * @param[in]   properties          periodic advertising property
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LePeriodicAdvSetParam(uint8_t advHandle, uint16_t intervalMin, uint16_t intervalMax,
    uint16_t properties);

/**
 * @brief       Set the periodic advertising data of an advertising set.
 * @param[in]   advHandle           used to identify an advertising set (0x00-0xEF)
 * @param[in]   operation           advertising data operation
 * @param[in]   advDataLength       advertising data length
 * @param[in]   advData             advertising data
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LePeriodicAdvSetData(
    uint8_t advHandle, uint8_t operation, uint8_t advDataLength, const uint8_t *advData);

/**
 * @brief       Enable or disable periodic advertising of an advertising set.
 * @param[in]   enable              0x00 disable, 0x01 enable
 * @param[in]   advHandle           used to identify an advertising set (0x00-0xEF)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LePeriodicAdvSetEnable(uint8_t enable, uint8_t advHandle);

/**
 * @brief       Enable or disable periodic advertising of an advertising set,
 *              optionally including the ADI field (5.3).
 * @param[in]   enable              bit 0: 0x00 disable, 0x01 enable; bit 1:
 *                                  0x02 include the ADI field in the
 *                                  AUX_SYNC_IND PDUs (ignored when bit 0 is 0)
 * @param[in]   advHandle           used to identify an advertising set (0x00-0xEF)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 * @note        Requires controller bit 36 (Periodic Advertising ADI Support);
 *              setting bit 1 without that capability returns an error
 *              synchronously instead of relying on the controller's 0x11.
 *              The 5.2 API GAPIF_LePeriodicAdvSetEnable is unchanged and
 *              keeps its 0x00/0x01-only semantics.
 */
BTSTACK_API int GAPIF_LePeriodicAdvSetEnableWithAdi(uint8_t enable, uint8_t advHandle);

/**
 * @brief       Register periodic advertising sync callback function
 * @param[in]   callback            periodic advertising sync callback structure
 * @param[in]   context             periodic advertising sync callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_RegisterPeriodicAdvSyncCallback(const GapPeriodicAdvSyncCallback *callback, void *context);

/**
 * @brief       Deregister periodic advertising sync callback function
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_DeregisterPeriodicAdvSyncCallback(void);

/**
 * @brief       Synchronize with a periodic advertising train of an advertiser.
 * @param[in]   filterPolicy        use the periodic advertiser list or not
 * @param[in]   advSid              advertising SID (0x00-0x0F)
 * @param[in]   advAddr             advertiser address
 * @param[in]   skip                number of periodic advertising packets that may be skipped (0x0000-0x01F3)
 * @param[in]   syncTimeout         synchronization timeout (N * 10ms, 0x000A-0x4000)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LePeriodicAdvCreateSync(
    uint8_t filterPolicy, uint8_t advSid, const BtAddr *advAddr, uint16_t skip, uint16_t syncTimeout);

/**
 * @brief       Cancel the pending periodic advertising create sync.
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LePeriodicAdvCreateSyncCancel(void);

/**
 * @brief       Terminate a synchronized periodic advertising train.
 * @param[in]   syncHandle          handle identifying the periodic advertising train
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LePeriodicAdvTerminateSync(uint16_t syncHandle);

/**
 * @brief       Add a device to the periodic advertiser list.
 * @param[in]   addrType            advertiser address type
 * @param[in]   addr                advertiser address
 * @param[in]   advSid              advertising SID (0x00-0x0F)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeAddDeviceToPeriodicAdvertiserList(uint8_t addrType, const BtAddr *addr, uint8_t advSid);

/**
 * @brief       Remove a device from the periodic advertiser list.
 * @param[in]   addrType            advertiser address type
 * @param[in]   addr                advertiser address
 * @param[in]   advSid              advertising SID (0x00-0x0F)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeRemoveDeviceFromPeriodicAdvertiserList(uint8_t addrType, const BtAddr *addr, uint8_t advSid);

/**
 * @brief       Clear the periodic advertiser list.
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeClearPeriodicAdvertiserList(void);

/**
 * @brief       Read the periodic advertiser list size.
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeReadPeriodicAdvertiserListSize(void);

/**
 * @brief       Register LE Monitored Advertisers callback function
 * @param[in]   callback            LE Monitored Advertisers callback structure
 * @param[in]   context             LE Monitored Advertisers callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c BT_BAD_PARAM    : @a callback is @c NULL; deregister through
 *                                   GAPIF_DeregisterMonitoredAdvertisersCallback.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_RegisterMonitoredAdvertisersCallback(
    const GapMonitoredAdvertisersCallback *callback, void *context);

/**
 * @brief       Deregister LE Monitored Advertisers callback function
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_DeregisterMonitoredAdvertisersCallback(void);

/**
 * @brief       Add a device to the Monitored Advertisers List
 * @param[in]   addrType            advertiser address type (0x00 public / 0x01 random only)
 * @param[in]   addr                advertiser address; @c addr->type must equal @c addrType
 * @param[in]   rssiThresholdLow    low RSSI threshold (-127..+20 dBm)
 * @param[in]   rssiThresholdHigh   high RSSI threshold (-127..+20 dBm), >= rssiThresholdLow
 * @param[in]   timeout             loss timeout in seconds (0x01..0xFF)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeAddDeviceToMonitoredAdvertisersList(
    uint8_t addrType, const BtAddr *addr, int8_t rssiThresholdLow, int8_t rssiThresholdHigh, uint8_t timeout);

/**
 * @brief       Remove a device from the Monitored Advertisers List
 * @param[in]   addrType            advertiser address type (0x00 public / 0x01 random only)
 * @param[in]   addr                advertiser address; @c addr->type must equal @c addrType
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeRemoveDeviceFromMonitoredAdvertisersList(uint8_t addrType, const BtAddr *addr);

/**
 * @brief       Clear the Monitored Advertisers List
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeClearMonitoredAdvertisersList(void);

/**
 * @brief       Read the size (capacity) of the Monitored Advertisers List
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeReadMonitoredAdvertisersListSize(void);

/**
 * @brief       Enable or disable Monitoring Advertisers
 * @param[in]   enable              0x00 disable, 0x01 enable/restart monitoring
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeEnableMonitoringAdvertisers(uint8_t enable);

/**
 * @brief       Register LE controller information callback function
 * @param[in]   callback            LE controller information callback structure
 * @param[in]   context             LE controller information callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_RegisterLeControllerCallback(const GapLeControllerCallback *callback, void *context);

/**
 * @brief       Deregister LE controller information callback function
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_DeregisterLeControllerCallback(void);

/**
 * @brief       Read the minimum and maximum transmit powers supported by the LE controller.
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeReadTransmitPower(void);

/**
 * @brief       Read the RF path compensation values of the LE controller.
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeReadRfPathCompensation(void);

/**
 * @brief       Write the RF path compensation values of the LE controller.
 * @param[in]   txPathCompensation  RF TX path compensation value (0.1dB units)
 * @param[in]   rxPathCompensation  RF RX path compensation value (0.1dB units)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeWriteRfPathCompensation(int16_t txPathCompensation, int16_t rxPathCompensation);

/**
 * @brief       Read the suggested default data length of the LE controller.
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeReadSuggestedDefaultDataLength(void);

/**
 * @brief       Write the suggested default data length of the LE controller.
 * @param[in]   suggestedMaxTxOctets    suggested maximum tx octets
 * @param[in]   suggestedMaxTxTime      suggested maximum tx time
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeWriteSuggestedDefaultDataLength(uint16_t suggestedMaxTxOctets, uint16_t suggestedMaxTxTime);

/**
 * @brief       Read the maximum data length supported by the LE controller.
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeReadMaximumDataLength(void);

/**
 * @brief       Start an enhanced receiver test (BQB certification test only).
 * @param[in]   rxChannel           rx channel (0x00-0x27)
 * @param[in]   phy                 PHY to be tested
 * @param[in]   modulationIndex     modulation index
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeEnhancedReceiverTest(uint8_t rxChannel, uint8_t phy, uint8_t modulationIndex);

/**
 * @brief       Start an enhanced transmitter test (BQB certification test only).
 * @param[in]   txChannel           tx channel (0x00-0x27)
 * @param[in]   lengthOfTestData    length of test data
 * @param[in]   packetPayload       packet payload type
 * @param[in]   phy                 PHY to be tested
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeEnhancedTransmitterTest(
    uint8_t txChannel, uint8_t lengthOfTestData, uint8_t packetPayload, uint8_t phy);


/**
 * @brief       Register legacy advertising result callback
 * @param[in]   callback            legacy advertising callback
 * @param[in]   context             legacy advertising callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_RegisterAdvCallback(const GapAdvCallback *callback, void *context);

/**
 * @brief       Deregister legacy advertising result callback
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_DeregisterAdvCallback(void);

/**
 * @brief       Set legacy advertising parameter
 * @param[in]   advType             legacy advertising type
 * @param[in]   advParam            legacy advertising parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeAdvSetParam(uint8_t advType, GapLeAdvParam advParam);

/**
 * @brief       Read legacy advertising TX power
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeAdvReadTxPower(void);

/**
 * @brief       Set legacy advertising data
 * @param[in]   advDataLength       legacy advertising data length
 * @param[in]   advData             legacy advertising data
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeAdvSetData(uint8_t advDataLength, const uint8_t *advData);

/**
 * @brief       Set legacy advertising scan response data
 * @param[in]   advDataLength       legacy advertising scan response data length
 * @param[in]   advData             legacy advertising scan response data
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeAdvSetScanRspData(uint8_t advDataLength, const uint8_t *advData);

/**
 * @brief       Set legacy advertising enable
 * @param[in]   enable              advertising enable (0x00 is disable, 0x01 is enable)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeAdvSetEnable(uint8_t enable);

/**
 * @brief       Register scan result callback
 * @param[in]   callback            scan result callback
 * @param[in]   context             scan result callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_RegisterScanCallback(const GapScanCallback *callback, void *context);

/**
 * @brief       Deregister scan result callback
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_DeregisterScanCallback(void);

/**
 * @brief       Set scan parameter
 * @param[in]   param               scan parameter
 * @param[in]   scanFilterPolity    scan filter policy
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeScanSetParam(GapLeScanParam param, uint8_t scanFilterPolity);

/**
 * @brief       Set scan enable
 * @param[in]   scanEnable          scan enable (0x00 is disable, 0x01 is enable)
 * @param[in]   filterDuplicates    filter duplicates (0x00 is disable, 0x01 is enable)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeScanSetEnable(uint8_t scanEnable, uint8_t filterDuplicates);

/**
 * @brief       Register extended scan result callback
 * @param[in]   callback            extended scan result callback
 * @param[in]   context             extended scan result callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_RegisterExScanCallback(const GapExScanCallback *callback, void *context);

/**
 * @brief       Deregister extended scan result callback
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_DeregisterExScanCallback(void);

/**
 * @brief       Set extended scan parameter
 * @param[in]   scanFilterPolity    scan filter policy
 * @param[in]   scanPhys            scan PHYs
 * @param[in]   param               scan parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeExScanSetParam(uint8_t scanFilterPolity, uint8_t scanPhys, const GapLeScanParam param[]);

/**
 * @brief       Set extended scan parameter
 * @param[in]   scanEnable          scan enable (0x00 is disable, 0x01 is enable)
 * @param[in]   filterDuplicates    filter duplicates (0x00 is disable, 0x01 is enable)
 * @param[in]   duration            (n * 10ms, 0 is scan continuously)
 * @param[in]   period              (n * 1.28s, 0 is periodic scanning disabled)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeExScanSetEnable(
    uint8_t scanEnable, uint8_t filterDuplicates, uint16_t duration, uint16_t period);

// Forward declaration of the DBAF decision-test record (7.8.145). The full
// definition lives in src/hci/hci_def_le_cmd_6_0.h (stack internal); only a
// pointer to this type crosses the GAPIF boundary, so a tagged forward declaration
// keeps the name visible here without exposing the HCI def header (same pattern as
// the BLE 5.1 event records in gap_le_if_5_1.h).
typedef struct HciLeDecisionTestParamTag HciLeDecisionTestParam;

/**
 * @brief       Set the decision instructions used when scanning or initiating.
 * @details     Bluetooth 6.0, Vol 4, Part E, 7.8.145 (Decision-Based Advertising
 *              Filtering). The instructions are Controller-side, session-independent
 *              state: they may be set while scanning or initiating is in progress and
 *              take effect before the Command_Complete event. The Controller must
 *              support at least 8 tests; a test count above the Controller's actual
 *              support limit is reported asynchronously through scanSetDecisionInstructionsResult.
 * @param[in]   numTests            number of tests (1..14)
 * @param[in]   tests               caller-owned array of numTests test records (18 B each)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeSetDecisionInstructions(uint8_t numTests, const HciLeDecisionTestParam *tests);

/**
 * @brief       Initiate a decision-based LE connection.
 * @details     Bluetooth 6.0, Vol 4, Part E, 7.8.66 (Decision-Based Advertising
 *              Filtering). Initiator_Filter_Policy must be one of the decision
 *              values 0x02-0x04; the Controller selects the peer from decision
 *              PDUs / the accept list. Requires LE Feature Bit 42.
 * @param[in]   initiatorFilterPolicy    one of 0x02-0x04
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 * @note        With policy 0x03 and an empty accept list the call is skipped (no
 *              HCI command is submitted) yet still returns @c BT_SUCCESS, like the
 *              whitelist auto-connect; upper layers must not read that return as
 *              "command accepted by the Controller".
 */
BTSTACK_API int GAPIF_LeExtendedConnectByDecision(uint8_t initiatorFilterPolicy);

/**
 * @brief       Cancel a decision-based LE connection.
 * @details     Bluetooth 6.0, Vol 4, Part E, 7.8.13 (Decision-Based Advertising
 *              Filtering). LE_Create_Connection_Cancel serves both the legacy
 *              and the Extended Create Connection, so this stops the decision
 *              initiator started by GAPIF_LeExtendedConnectByDecision. Requires
 *              LE Feature Bit 42.
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeExtendedConnectByDecisionCancel(void);

/**
 * @brief       Register link layer control callback
 * @param[in]   callback            link layer control callback
 * @param[in]   context             link layer control callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_RegisterLeConnCallback(const GapLeConnCallback *callback, void *context);

/**
 * @brief       Deregister link layer control callback
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_DeregisterLeConnCallback(void);

/* Handle values returned by GAPIF_RegisterLeConnCallbackEx.
 * Slot 0 is reserved for the legacy GAPIF_RegisterLeConnCallback entry point
 * and is never issued by the Ex API. */
#define GAP_LE_CONN_CALLBACK_EX_HANDLE_MIN 1U
#define GAP_LE_CONN_CALLBACK_EX_HANDLE_INVALID 0xFFU

/**
 * @brief       Register an additional link layer control callback.
 *              The stack holds a small fixed number of extra registrations
 *              in addition to the legacy single-slot entry managed by
 *              GAPIF_RegisterLeConnCallback / GAPIF_DeregisterLeConnCallback.
 *              This lets independent modules (GATT client, GATT server)
 *              each subscribe to the same set of HCI / L2CAP events without
 *              overwriting one another.
 * @param[in]   callback            link layer control callback
 * @param[in]   context             link layer control callback context parameter
 * @param[out]  handle              registration handle, used by
 *                                  GAPIF_DeregisterLeConnCallbackEx
 * @return      @c BT_SUCCESS      : A free slot was allocated.
 *              @c BT_NO_MEMORY    : All Ex slots are occupied.
 *              @c BT_BAD_PARAM    : callback or handle is NULL.
 */
BTSTACK_API int GAPIF_RegisterLeConnCallbackEx(const GapLeConnCallback *callback, void *context, uint8_t *handle);

/**
 * @brief       Deregister an Ex link layer control callback.
 * @param[in]   handle              handle returned by GAPIF_RegisterLeConnCallbackEx
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_DeregisterLeConnCallbackEx(uint8_t handle);

/**
 * @brief       Send Connection parameter update request
 * @param[in]   addr                target device address
 * @param[in]   connParam           connection parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeConnParamUpdate(const BtAddr *addr, const GapLeConnectionParameter *connParam);

/**
 * @brief       Respond Connection parameter update request
 * @param[in]   addr                target device address
 * @param[in]   accept              accept or reject
 * @param[in]   connParam           connection parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeConnectionParameterRsp(
    const BtAddr *addr, uint8_t accept, const GapLeConnectionParameter *connParam);

/**
 * @brief       Set the PHY preference of a connection.
 * @param[in]   addr                target device address
 * @param[in]   allPhys             preference of tx/rx PHY (GAP_LE_ALL_PHY_*)
 * @param[in]   txPhys              preferred tx PHY bit mask (GAP_LE_PHY_BIT_*)
 * @param[in]   rxPhys              preferred rx PHY bit mask (GAP_LE_PHY_BIT_*)
 * @param[in]   phyOptions          coding preference when Coded PHY is preferred (GAP_LE_PHY_OPTIONS_*)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeSetPhy(
    const BtAddr *addr, uint8_t allPhys, uint8_t txPhys, uint8_t rxPhys, uint16_t phyOptions);

/**
 * @brief       Read the current PHY of a connection.
 * @param[in]   addr                target device address
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 * @note        Result is delivered asynchronously on the Stack thread (same as the HCI
 *              events); see the registered power control callback struct.
 */
BTSTACK_API int GAPIF_LeReadPhy(const BtAddr *addr);

/**
 * @brief       Read the current and maximum transmit power levels of the local Controller.
 * @param[in]   connectionHandle    ACL connection handle (0x0000-0x0EFF)
 * @param[in]   phy                 0x01 LE 1M / 0x02 LE 2M / 0x03 LE Coded S=8 / 0x04 LE Coded S=2
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 * @note        Result is delivered asynchronously on the Stack thread (same as the HCI
 *              events); see the registered power control callback struct.
 */
BTSTACK_API int GAPIF_LeEnhancedReadTransmitPowerLevel(uint16_t connectionHandle, uint8_t phy);

/**
 * @brief       Read the transmit power level of the remote Controller.
 * @param[in]   connectionHandle    ACL connection handle (0x0000-0x0EFF)
 * @param[in]   phy                 0x01 LE 1M / 0x02 LE 2M / 0x03 LE Coded S=8 / 0x04 LE Coded S=2
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 * @note        Completion is delivered by the transmitPowerReporting callback (Reason 0x02)
 *              asynchronously on the Stack thread.
 */
BTSTACK_API int GAPIF_LeReadRemoteTransmitPowerLevel(uint16_t connectionHandle, uint8_t phy);

/**
 * @brief       Set the path loss reporting parameters for an ACL connection.
 * @param[in]   params              Pointer to the path loss reporting parameters
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 * @note        Result is delivered asynchronously on the Stack thread (same as the HCI
 *              events); see the registered power control callback struct.
 */
BTSTACK_API int GAPIF_LeSetPathLossReportingParameters(const GapLePathLossReportingParams *params);

/**
 * @brief       Enable or disable path loss reporting for an ACL connection.
 * @param[in]   connectionHandle    ACL connection handle (0x0000-0x0EFF)
 * @param[in]   enable              0x00 Reporting disabled / 0x01 Reporting enabled
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 * @note        Result is delivered asynchronously on the Stack thread (same as the HCI
 *              events); see the registered power control callback struct.
 */
BTSTACK_API int GAPIF_LeSetPathLossReportingEnable(uint16_t connectionHandle, uint8_t enable);

/**
 * @brief       Enable or disable transmit power reporting for an ACL connection.
 * @param[in]   connectionHandle    ACL connection handle (0x0000-0x0EFF)
 * @param[in]   localEnable         0x00 Reporting disabled / 0x01 Reporting enabled
 * @param[in]   remoteEnable        0x00 Reporting disabled / 0x01 Reporting enabled
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 * @note        Result is delivered asynchronously on the Stack thread (same as the HCI
 *              events); see the registered power control callback struct.
 */
BTSTACK_API int GAPIF_LeSetTransmitPowerReportingEnable(
    uint16_t connectionHandle, uint8_t localEnable, uint8_t remoteEnable);

/**
 * @brief       Register LE Power Control callback.
 * @param[in]   callback            LE Power Control callback
 * @param[in]   context             callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 * @note        Single-slot registration, the callback structure is copied by value during the
 *              call (stack-local structures are safe); the context pointer is stored and must
 *              stay valid until deregistered. All callbacks run on the Stack thread, the same
 *              thread that processes the HCI events they originate from; callers must not
 *              block inside a callback on a resource owned by the Stack thread.
 */
BTSTACK_API int GAPIF_LeRegisterPowerControlCallback(const GapLePowerControlCallback *callback, void *context);

/**
 * @brief       Deregister LE Power Control callback.
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 * @note        Safe to call from inside a power-control callback (i.e. from within any
 *              member of GapLePowerControlCallback): the implementation detects the
 *              re-entrant call through a thread-local dispatch flag and returns
 *              immediately, skipping the reference-drain wait that would otherwise
 *              block the Stack thread (the dispatch has already copied the callback by
 *              value, so the cleared registration cannot affect the ongoing dispatch).
 *              A non-success return means the deregistration did not complete cleanly
 *              (dispatches were still in flight when the wait window elapsed).
 */
BTSTACK_API int GAPIF_LeDeregisterPowerControlCallback(void);

/**
 * @brief       Set the default PHY preference used for subsequent connections.
 * @param[in]   allPhys             preference of tx/rx PHY (GAP_LE_ALL_PHY_*)
 * @param[in]   txPhys              preferred tx PHY bit mask (GAP_LE_PHY_BIT_*)
 * @param[in]   rxPhys              preferred rx PHY bit mask (GAP_LE_PHY_BIT_*)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeSetDefaultPhy(uint8_t allPhys, uint8_t txPhys, uint8_t rxPhys);

/**
 * @brief       Set the maximum data length of a connection.
 * @param[in]   addr                target device address
 * @param[in]   txOctets            maximum tx octets (0x001B-0x00FB)
 * @param[in]   txTime              maximum tx time (0x0148-0x4290 us)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeSetDataLength(const BtAddr *addr, uint16_t txOctets, uint16_t txTime);

/**
 * @brief       Request new frame space values for an LE connection (BLE 6.0).
 * @param[in]   addr                peer device address (must not be NULL)
 * @param[in]   frameSpaceMin       minimum requested frame space value (0x0000-0x2710 us)
 * @param[in]   frameSpaceMax       maximum requested frame space value (0x0000-0x2710 us)
 * @param[in]   phys                PHYS bit mask (bit0 LE 1M, bit1 LE 2M, bit2 LE Coded)
 * @param[in]   spacingTypes        Spacing_Types bit mask (bits 0-4)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c BT_BAD_PARAM    : @a addr is @c NULL.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeFrameSpaceUpdate(const BtAddr *addr, uint16_t frameSpaceMin,
    uint16_t frameSpaceMax, uint8_t phys, uint16_t spacingTypes);

/**
 * @brief       Register BLE security callback
 * @param[in]   callback            BLE security callback
 * @param[in]   context             BLE security callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_RegisterLeSecurityCallback(const GapLeSecurityCallback *callback, void *context);

/**
 * @brief       Deregister BLE security callback
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_DeregisterLeSecurityCallback(void);

/**
 * @brief       Deregister BLE security callback by context
 * @param[in]   context             BLE security callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_DeregisterLeSecurityCallbackByContext(void *context);

/**
 * @brief       Respond remote encryption key of target device
 * @param[in]   addr                target device address
 * @param[in]   accept              accept or reject
 * @param[in]   remoteEncKey        remote encryption key
 * @param[in]   keyType             remote encryption key type
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeRemoteEncryptionKeyRsp(
    const BtAddr *addr, uint8_t accept, LeEncKey remoteEncKey, uint8_t keyType);

/**
 * @brief       Respond local encryption key of target device
 * @param[in]   addr                target device address
 * @param[in]   accept              accept or reject
 * @param[in]   localEncKey         local encryption key
 * @param[in]   keyType             local encryption key type
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeLocalEncryptionKeyRsp(
    const BtAddr *addr, uint8_t accept, LeEncKey localEncKey, uint8_t keyType);

/**
 * @brief       Respond signing key of target device
 * @param[in]   addr                target device address
 * @param[in]   accept              accept or reject
 * @param[in]   info                signing key info
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_RequestSigningAlgorithmInfoRsp(const BtAddr *addr, uint8_t accept, GapSigningAlgorithmInfo info);

/**
 * @brief       Set BLE bondable mode
 * @param[in]   mode                boneable mode
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeSetBondMode(uint8_t mode);

/**
 * @brief       Set BLE security mode
 * @param[in]   mode1Level          level of LE security mode 1
 * @param[in]   mode2Level          level of LE security mode 2
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeSetSecurityMode(GAP_LeSecMode1Level mode1Level, GAP_LeSecMode2Level mode2Level);

/**
 * @brief       Get security status of le connection
 * @param[in]   addr                target device address
 * @param[out]  status              security status of le connection
 * @param[out]  encKeySize          encryption Key Size
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeGetSecurityStatus(const BtAddr *addr, GAP_LeSecurityStatus *status, uint8_t *encKeySize);

/**
 * @brief       Request security of le connection
 * @param[in]   addr                target device address
 * @param[in]   status              security status of le connection
 * @param[in]   callback            result callback
 * @param[in]   context             result callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeRequestSecurity(
    const BtAddr *addr, GAP_LeSecurityStatus status, GapLeRequestSecurityResult callback, void *context);

/**
 * @brief       BLE bonding procedure
 * @param[in]   addr                target device address
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LePair(const BtAddr *addr);

/**
 * @brief       Cancel BLE bonding procedure
 * @param[in]   addr                target device address
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeCancelPair(const BtAddr *addr);

/**
 * @brief       Set minimum of Long Term Key size
 * @param[in]   minSize             minimum of Long Term Key size
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeSetMinEncKeySize(uint8_t minSize);

/**
 * @brief       Register BLE pair callback
 * @param[in]   callback            BLE pair callback
 * @param[in]   context             BLE pair callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_RegisterLePairCallback(const GapLePairCallback *callback, void *context);

/**
 * @brief       Deregister BLE pair callback
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_DeregisterLePairCallback(void);

/**
 * @brief       Deregister BLE pair callback by context
 * @param[in]   context             BLE pair callback context parameter
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_DeregisterLePairCallbackByContext(void *context);

/**
 * @brief       Respond BLE pair feature request
 * @param[in]   addr                target device address
 * @param[in]   localFrature        local BLE pair feature
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LePairFeatureRsp(const BtAddr *addr, GapLePairFeature localFrature);

/**
 * @brief       Respond BLE pair passkey request
 * @param[in]   addr                target device address
 * @param[in]   accept              accept orr reject
 * @param[in]   number              passkey number (000000-999999)
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LePairPassKeyRsp(const BtAddr *addr, uint8_t accept, uint32_t number);

/**
 * @brief       Respond BLE legacy OOB data request
 * @param[in]   addr                target device address
 * @param[in]   accept              accept orr reject
 * @param[in]   oobData             legacy OOB data
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LePairOobRsp(const BtAddr *addr, uint8_t accept, uint8_t oobData[GAP_OOB_DATA_SIZE]);

/**
 * @brief       Respond BLE Secure connection OOB data request
 * @param[in]   addr                target device address
 * @param[in]   accept              accept orr reject
 * @param[in]   oobDataC            Secure connection OOB confirm data
 * @param[in]   oobDataR            Secure connection OOB random data
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LePairScOobRsp(const BtAddr *addr, uint8_t accept,
    const uint8_t oobDataC[GAP_OOB_DATA_CONFIRM_SIZE], const uint8_t oobDataR[GAP_OOB_DATA_RANDOM_SIZE]);

/**
 * @brief       Respond user confirmation request
 * @param[in]   addr                target device address
 * @param[in]   accept              accept orr reject
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LePairScUserConfirmRsp(const BtAddr *addr, uint8_t accept);

/**
 * @brief       generation a data signature
 * @param[in]   addr                target device address
 * @param[in]   dataInfo            data PDU
 * @param[in]   callback            result callback function
 * @param[in]   context             result callback function context
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeDataSignatureGenerationAsync(
    const BtAddr *addr, GapSignatureData dataInfo, GAPSignatureGenerationResult callback, void *context);

/**
 * @brief       Confirmation a data signature
 * @param[in]   addr                target device address
 * @param[in]   dataInfo            data PDU
 * @param[in]   signature           signature data
 * @param[in]   callback            result callback function
 * @param[in]   context             result callback function context
 * @return      @c BT_SUCCESS      : The function is executed successfully.
 *              @c otherwise        : The function is not executed successfully.
 */
BTSTACK_API int GAPIF_LeDataSignatureConfirmationAsync(const BtAddr *addr, GapSignatureData dataInfo,
    const uint8_t signature[GAP_SIGNATURE_SIZE], GAPSignatureConfirmationResult callback, void *context);

#ifdef __cplusplus
}
#endif

/*
 * gap_le_if_5_4.h embeds the [v1] GapLeExAdvParam above (typedef'd earlier in
 * this file), so it is included last - after every type it depends on.
 */
#include "gap_le_if_5_4.h"

#endif /* GAP_LE_IF_H */
