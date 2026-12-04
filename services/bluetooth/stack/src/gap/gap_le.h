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

#ifndef GAP_LE_H
#define GAP_LE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include "btstack.h"
#include "gap_le_if.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief       Initialize LE GAP callback modules.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 * @note        GAP_SUCCESS is defined as BT_SUCCESS, so public GAPIF_* callers may
 *              compare the return value against BT_SUCCESS or GAP_SUCCESS interchangeably.
 */
int GapLeCallbackInit(void);

/**
 * @brief       Deinitialize LE GAP callback modules.
 * @details     This function releases the callback mutexes. The lifecycle mutex is kept alive
 *              so that concurrent registration/lookup paths can observe the deinitialized state
 *              safely. After deinitialization, all LE callback registration and lookup APIs return
 *              @c GAP_ERR_OUT_OF_RES until @ref GapLeCallbackInit is called again.
 * @return      @c GAP_SUCCESS      : Teardown completed successfully.
 *              @c GAP_ERR_*        : Teardown could not be performed.
 */
int GapLeCallbackDeinit(void);

/**
 * @brief       Set BLE Roles
 * @param[in]   role                BLE Roles
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetRole(uint8_t role);

/**
 * @brief       Get local bluetooth address from HCI.
 * @param[out]  addr                Bluetooth address of bluetooth chip.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_GetLocalAddr(BtAddr *addr);

/**
 * @brief       Set Static Identity Address if controller does not have a Public Device Address
 * @param[in/out]  addr             Static Identity Address
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetStaticIdentityAddr(uint8_t addr[BT_ADDRESS_SIZE]);

/**
 * @brief       Generate a local resolvable private address
 * @param[in]   callback            Generate RPA result function
 * @param[in]   context             Generate RPA result function context
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeGenResPriAddrAsync(GenResPriAddrResult callback, void *context);

/**
 * @brief       Read the maximum length of extended advertising data supported by the Controller
 * @param[out]  len                length of extended advertising data or scan response data
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeExAdvGetMaxDataLen(uint16_t *len);

/**
 * @brief       Read the maximum number of advertising sets supported by the advertising Controller at the same time.
 * @param[out]  num                maximum number of advertising sets
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeExAdvGetMaxHandleNum(uint8_t *num);

/**
 * @brief       Register Extended advertising callback function
 * @param[in]   callback            Extended advertising callback structure
 * @param[in]   context             Extended advertising result callback context parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_RegisterExAdvCallback(const GapExAdvCallback *callback, void *context);

/**
 * @brief       Deregister Extended advertising callback function
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_DeregisterExAdvCallback(void);

/**
 * @brief       Register Extended advertising router callback function
 * @param[in]   callback            Extended advertising router callback structure
 * @param[in]   context             Extended advertising router callback context parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_RegisterExAdvRouterCallback(const GapExAdvRouterCallback *callback, void *context);

/**
 * @brief       Deregister Extended advertising router callback function
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_DeregisterExAdvRouterCallback(void);

/**
 * @brief       Set the random device address used by advertising.
 * @param[in]   advHandle           used to identify an advertising set (0x00-0xEF)
 * @param[in]   addr                random device address
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeExAdvSetRandAddr(uint8_t advHandle, const uint8_t addr[BT_ADDRESS_SIZE]);

/**
 * @brief       Set the advertising parameter used by advertising.
 * @param[in]   advHandle           used to identify an advertising set (0x00-0xEF)
 * @param[in]   properties          extended Advertising property (16-bit; BT6.0 DBAF
 *                                  decision-PDU bits 7/8/9 defined in hci_def_le_cmd_6_0.h)
 * @param[in]   txPower            advertising TX power
 * @param[in]   advExParam          advertising parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeExAdvSetParam(uint8_t advHandle, uint16_t properties, int8_t txPower, GapLeExAdvParam advExParam);

// BLUETOOTH SPECIFICATION Version 5.4 | Vol 4, Part E
// 7.8.53 LE Set Extended Advertising Parameters [v2]: like GAP_LeExAdvSetParam
// plus the Advertising Coding Selection options in GapExAdvParamV2
// (gap_le_if.h). Command selection keys only on the Advertising Coding
// Selection Controller support (bit 40): set -> [v2] OCF 0x007F (even with
// options all 0x00), clear -> [v1] with the options ignored. Completion is
// reported through the same exAdvSetParamResult callback as [v1].
int GAP_LeExAdvSetParamV2(const GapExAdvParamV2 *param);

/**
 * @brief       Set the advertising data used by advertising.
 * @param[in]   advHandle           used to identify an advertising set (0x00-0xEF)
 * @param[in]   operation           extended Advertising operation
 * @param[in]   fragmentPreference  fragment preference
 * @param[in]   advDataLength       advertising data length
 * @param[in]   advData             advertising data
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeExAdvSetData(
    uint8_t advHandle, uint8_t operation, uint8_t fragmentPreference, uint8_t advDataLength, const uint8_t *advData);

/**
 * @brief       Set the scan response data used by advertising.
 * @param[in]   advHandle           used to identify an advertising set (0x00-0xEF)
 * @param[in]   operation           extended Advertising operation
 * @param[in]   fragmentPreference  fragment preference
 * @param[in]   scanResponseDataLen scan response data length
 * @param[in]   scanResponseData    scan response data
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeExAdvSetScanRspData(uint8_t advHandle, uint8_t operation, uint8_t fragmentPreference,
    uint8_t scanResponseDataLen, const uint8_t *scanResponseData);

/**
 * @brief       Set the decision data used by an advertising set.
 * @details     Bluetooth 6.0, Vol 4, Part E, 7.8.144 (Decision-Based Advertising
 *              Filtering). May be issued whether advertising on the set is enabled
 *              or disabled. Requires the Controller to support LE Feature Bit 42.
 * @param[in]   advHandle           used to identify an advertising set (0x00-0xEF)
 * @param[in]   decisionTypeFlags   bit 0: a 6-byte Resolvable Tag leads the decision data
 * @param[in]   decisionDataLength  decision data length (0..8)
 * @param[in]   decisionData        decision data octets (see Vol 6, Part B, 2.3.1,11)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeExAdvSetDecisionData(uint8_t advHandle, uint8_t decisionTypeFlags,
    uint8_t decisionDataLength, const uint8_t *decisionData);

/**
 * @brief       Set the advertising enable used by advertising.
 * @param[in]   enable              advertising enable (0x00 is disable, 0x01 is enable)
 * @param[in]   numberOfSet         number of parameter (When disabled, 0 is to disable all)
 * @param[in]   advSet              advertising enable parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeExAdvSetEnable(uint8_t enable, uint8_t numberOfSet, const GapExAdvSet *advSet);

/**
 * @brief       Remove a single advertising set from the Controller.
 * @param[in]   advHandle           advertising handle
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeExAdvRemoveSet(uint8_t advHandle);

/**
 * @brief       Remove all advertising set of advertising.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeExAdvClearHandle(void);

/**
 * @brief       Set periodic advertising parameters of an advertising set.
 * @param[in]   advHandle           advertising set handle (0x00-0xEF)
 * @param[in]   intervalMin         minimum periodic advertising interval
 * @param[in]   intervalMax         maximum periodic advertising interval
 * @param[in]   properties          periodic advertising properties
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePeriodicAdvSetParam(uint8_t advHandle, uint16_t intervalMin, uint16_t intervalMax, uint16_t properties);

/**
 * @brief       Set periodic advertising data of an advertising set.
 * @param[in]   advHandle           advertising set handle (0x00-0xEF)
 * @param[in]   operation           data operation, see @ref GAP_PERIODIC_ADV_DATA_OPERATION_*
 * @param[in]   advDataLength       advertising data length
 * @param[in]   advData             advertising data
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePeriodicAdvSetData(uint8_t advHandle, uint8_t operation, uint8_t advDataLength, const uint8_t *advData);

/**
 * @brief       Enable or disable periodic advertising of an advertising set.
 * @param[in]   enable              0x00 disable, 0x01 enable
 * @param[in]   advHandle           advertising set handle (0x00-0xEF)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePeriodicAdvSetEnable(uint8_t enable, uint8_t advHandle);

/**
 * @brief       Enable periodic advertising of an advertising set with the
 *              5.3 Include ADI option.
 * @param[in]   enable              bit 0: 0x00 disable, 0x01 enable; bit 1:
 *                                  0x02 also include the ADI field in the
 *                                  AUX_SYNC_IND PDUs (Vol 4, Part E, 7.8.63
 *                                  Enable parameter, 5.3; ignored by the
 *                                  controller when bit 0 is 0)
 * @param[in]   advHandle           advertising set handle (0x00-0xEF)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_NOT_SUPPORT: controller lacks bit 36 (Periodic
 *                                  Advertising ADI Support) while bit 1 is set
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePeriodicAdvSetEnableWithAdi(uint8_t enable, uint8_t advHandle);

/**
 * @brief       Register periodic advertising sync callback.
 * @param[in]   callback            periodic advertising sync callback structure
 * @param[in]   context             callback context parameter
 * @return      @c GAP_SUCCESS     : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeRegisterPeriodicAdvSyncCallback(const GapPeriodicAdvSyncCallback *callback, void *context);

/**
 * @brief       Deregister periodic advertising sync callback.
 * @return      @c GAP_SUCCESS     : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeDeregisterPeriodicAdvSyncCallback(void);

/**
 * @brief       Create synchronization with a periodic advertising train.
 * @param[in]   filterPolicy        use periodic advertiser list (0x01) or not (0x00)
 * @param[in]   advSid              advertising SID (0x00-0x0F)
 * @param[in]   advAddr             advertiser address. May be @c NULL when
 *                                   @c filterPolicy is 0x01 (Periodic Advertiser List is used).
 * @param[in]   skip                number of periodic packets that may be skipped (0x0000-0x01F3)
 * @param[in]   syncTimeout         synchronization timeout (0x000A-0x4000)
 * @return      @c GAP_SUCCESS     : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePeriodicAdvCreateSync(
    uint8_t filterPolicy, uint8_t advSid, const BtAddr *advAddr, uint16_t skip, uint16_t syncTimeout);

/**
 * @brief       Cancel the pending periodic advertising create sync command.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePeriodicAdvCreateSyncCancel(void);

/**
 * @brief       Terminate synchronization with a periodic advertising train.
 * @param[in]   syncHandle          handle identifying the periodic advertising train
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePeriodicAdvTerminateSync(uint16_t syncHandle);

/**
 * @brief       Add a device to the periodic advertiser list.
 * @param[in]   addrType            advertiser address type
 * @param[in]   addr                advertiser address
 * @param[in]   advSid              advertising SID (0x00-0x0F)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeAddDeviceToPeriodicAdvertiserList(uint8_t addrType, const BtAddr *addr, uint8_t advSid);

/**
 * @brief       Remove a device from the periodic advertiser list.
 * @param[in]   addrType            advertiser address type
 * @param[in]   addr                advertiser address
 * @param[in]   advSid              advertising SID (0x00-0x0F)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeRemoveDeviceFromPeriodicAdvertiserList(uint8_t addrType, const BtAddr *addr, uint8_t advSid);

/**
 * @brief       Clear the periodic advertiser list.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeClearPeriodicAdvertiserList(void);

/**
 * @brief       Read the periodic advertiser list size.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeReadPeriodicAdvertiserListSize(void);

/**
 * @brief       Set PHY preferences for an LE connection.
 * @param[in]   addr                peer device address
 * @param[in]   allPhys             all PHYs preference
 * @param[in]   txPhys              preferred transmitter PHYs
 * @param[in]   rxPhys              preferred receiver PHYs
 * @param[in]   phyOptions          PHY options
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetPhy(const BtAddr *addr, uint8_t allPhys, uint8_t txPhys, uint8_t rxPhys, uint16_t phyOptions);

/**
 * @brief       Read the current PHY of an LE connection.
 * @param[in]   addr                peer device address
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeReadPhy(const BtAddr *addr);

/**
 * @brief       Set the default PHY preference for new LE connections.
 * @param[in]   allPhys             all PHYs preference
 * @param[in]   txPhys              preferred transmitter PHYs
 * @param[in]   rxPhys              preferred receiver PHYs
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetDefaultPhy(uint8_t allPhys, uint8_t txPhys, uint8_t rxPhys);

/**
 * @brief       Set the preferred data length for an LE connection.
 * @param[in]   addr                peer device address
 * @param[in]   txOctets            preferred maximum number of payload octets
 * @param[in]   txTime              preferred maximum time to transmit
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetDataLength(const BtAddr *addr, uint16_t txOctets, uint16_t txTime);

/**
 * @brief       Negotiate new frame space values for an LE connection (BLE 6.0).
 * @param[in]   addr                peer device address
 * @param[in]   frameSpaceMin       minimum requested frame space value (0x0000-0x2710 us)
 * @param[in]   frameSpaceMax       maximum requested frame space value (0x0000-0x2710 us)
 * @param[in]   phys                PHYS bit mask (bit0 LE 1M, bit1 LE 2M, bit2 LE Coded)
 * @param[in]   spacingTypes        Spacing_Types bit mask (bits 0-4)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeFrameSpaceUpdate(const BtAddr *addr, uint16_t frameSpaceMin, uint16_t frameSpaceMax,
    uint8_t phys, uint16_t spacingTypes);

/**
 * @brief       Read the transmit power level of the local controller on the specified PHY.
 *              The result is reported through the GapLePowerControlCallback::enhancedReadTransmitPowerResult.
 * @param[in]   connectionHandle    connection handle of the LE link
 * @param[in]   phy                 PHY to read: 0x01 LE 1M / 0x02 LE 2M / 0x03 LE Coded S=8 / 0x04 LE Coded S=2
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeEnhancedReadTransmitPowerLevel(uint16_t connectionHandle, uint8_t phy);

/**
 * @brief       Read the transmit power level of the remote controller on the specified PHY.
 *              The result is reported through the GapLePowerControlCallback::transmitPowerReporting
 *              event with reason 0x02 (Read Remote Transmit Power Level).
 * @param[in]   connectionHandle    connection handle of the LE link
 * @param[in]   phy                 PHY to read: 0x01 LE 1M / 0x02 LE 2M / 0x03 LE Coded S=8 / 0x04 LE Coded S=2
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeReadRemoteTransmitPowerLevel(uint16_t connectionHandle, uint8_t phy);

/**
 * @brief       Set the path loss threshold reporting parameters for the connection.
 *              Path loss threshold crossing is reported through the
 *              GapLePowerControlCallback::pathLossThreshold.
 * @param[in]   params              Pointer to the path loss reporting parameters
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetPathLossReportingParameters(const GapLePathLossReportingParams *params);

/**
 * @brief       Enable or disable the path loss reporting for the connection.
 * @param[in]   connectionHandle    connection handle of the LE link
 * @param[in]   enable              0x00 disable / 0x01 enable path loss reporting
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetPathLossReportingEnable(uint16_t connectionHandle, uint8_t enable);

/**
 * @brief       Enable or disable the transmit power reporting for the connection.
 *              The result is reported through the GapLePowerControlCallback::transmitPowerReporting.
 * @param[in]   connectionHandle    connection handle of the LE link
 * @param[in]   localEnable         0x00 disable / 0x01 enable local transmit power reporting
 * @param[in]   remoteEnable        0x00 disable / 0x01 enable remote transmit power reporting
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetTransmitPowerReportingEnable(uint16_t connectionHandle, uint8_t localEnable, uint8_t remoteEnable);

/**
 * @brief       Register LE controller information callback.
 * @param[in]   callback            LE controller callback structure
 * @param[in]   context             callback context parameter
 * @return      @c GAP_SUCCESS     : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeRegisterLeControllerCallback(const GapLeControllerCallback *callback, void *context);

/**
 * @brief       Deregister LE controller information callback.
 * @return      @c GAP_SUCCESS     : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeDeregisterLeControllerCallback(void);

/**
 * @brief       Read the controller's minimum and maximum TX power.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeReadTransmitPower(void);

/**
 * @brief       Read the RF path compensation value.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeReadRfPathCompensation(void);

/**
 * @brief       Write the RF path compensation value.
 * @param[in]   txPathCompensation  TX path compensation value
 * @param[in]   rxPathCompensation  RX path compensation value
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeWriteRfPathCompensation(int16_t txPathCompensation, int16_t rxPathCompensation);

/**
 * @brief       Read the suggested default data length.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeReadSuggestedDefaultDataLength(void);

/**
 * @brief       Write the suggested default data length.
 * @param[in]   suggestedMaxTxOctets  suggested maximum TX octets
 * @param[in]   suggestedMaxTxTime    suggested maximum TX time
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeWriteSuggestedDefaultDataLength(uint16_t suggestedMaxTxOctets, uint16_t suggestedMaxTxTime);

/**
 * @brief       Read the controller's maximum supported data length.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeReadMaximumDataLength(void);

/**
 * @brief       Start an enhanced LE receiver test.
 * @param[in]   rxChannel           RX channel
 * @param[in]   phy                 PHY to use
 * @param[in]   modulationIndex     modulation index
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeEnhancedReceiverTest(uint8_t rxChannel, uint8_t phy, uint8_t modulationIndex);

/**
 * @brief       Start an enhanced LE transmitter test.
 * @param[in]   txChannel           TX channel
 * @param[in]   lengthOfTestData    length of test data
 * @param[in]   packetPayload       packet payload type
 * @param[in]   phy                 PHY to use
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeEnhancedTransmitterTest(uint8_t txChannel, uint8_t lengthOfTestData, uint8_t packetPayload, uint8_t phy);

/**
 * @brief       Register LE 5.1 CTE (Constant Tone Extension) callback.
 * @param[in]   callback            CTE callback structure
 * @param[in]   context             CTE callback context parameter
 * @return      @c GAP_SUCCESS     : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeRegisterCteCallback(const GapLeCteCallback *callback, void *context);

/**
 * @brief       Deregister LE 5.1 CTE callback.
 * @return      @c GAP_SUCCESS     : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeDeregisterCteCallback(void);

/**
 * @brief       Start an LE receiver test with CTE (Bluetooth 5.1, Vol 2, Part E, 7.8.78).
 * @param[in]   param               test parameters (see GapLeReceiverTestV3Param)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeReceiverTestV3(const GapLeReceiverTestV3Param *param);

/**
 * @brief       Start an LE transmitter test with CTE (Bluetooth 5.1, Vol 2, Part E, 7.8.79).
 * @param[in]   param               test parameters (see GapLeTransmitterTestV3Param)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeTransmitterTestV3(const GapLeTransmitterTestV3Param *param);

/**
 * @brief       Set the CTE transmit parameters of an advertising set (7.8.80).
 * @param[in]   param               CTE transmit parameters (see GapLeSetConnectionlessCteTransmitParametersParam)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetConnectionlessCteTransmitParameters(const GapLeSetConnectionlessCteTransmitParametersParam *param);

/**
 * @brief       Enable or disable CTE transmission on an advertising set (7.8.81).
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetConnectionlessCteTransmitEnable(uint8_t advHandle, uint8_t cteEnable);

/**
 * @brief       Enable or disable IQ sampling on a synchronized periodic advertising train (7.8.82).
 * @param[in]   param               IQ sampling parameters (see GapLeSetConnectionlessIqSamplingEnableParam)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetConnectionlessIqSamplingEnable(const GapLeSetConnectionlessIqSamplingEnableParam *param);

/**
 * @brief       Set the CTE receive parameters of a connection (7.8.83).
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetConnectionCteReceiveParameters(uint16_t connectionHandle, uint8_t samplingEnable, uint8_t slotDurations,
    uint8_t lengthOfSwitchingPattern, const uint8_t *antennaIds);

/**
 * @brief       Set the CTE transmit parameters of a connection (7.8.84).
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetConnectionCteTransmitParameters(uint16_t connectionHandle, uint8_t cteTypes,
    uint8_t lengthOfSwitchingPattern, const uint8_t *antennaIds);

/**
 * @brief       Enable or disable CTE requests on a connection (7.8.85).
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeConnectionCteRequestEnable(
    uint16_t connectionHandle, uint8_t enable, uint16_t cteRequestInterval, uint8_t requestedCteLength,
    uint8_t requestedCteType);

/**
 * @brief       Enable or disable CTE responses on a connection (7.8.86).
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeConnectionCteResponseEnable(uint16_t connectionHandle, uint8_t enable);

/**
 * @brief       Read the antenna information of the local controller (7.8.87).
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeReadAntennaInformation(void);

/**
 * @brief       Enable or disable reports of a synchronized periodic advertising train (7.8.88).
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetPeriodicAdvertisingReceiveEnable(uint16_t syncHandle, uint8_t enable);

/**
 * @brief       Transfer a synchronized periodic advertising train to a connected device (7.8.89).
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePeriodicAdvertisingSyncTransfer(uint16_t connectionHandle, uint16_t serviceData, uint16_t syncHandle);

/**
 * @brief       Transfer the periodic advertising set information to a connected device (7.8.90).
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePeriodicAdvertisingSetInfoTransfer(uint16_t connectionHandle, uint16_t serviceData,
    uint8_t advertisingHandle);

/**
 * @brief       Set the PA sync transfer parameters of a connection (7.8.91).
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetPeriodicAdvertisingSyncTransferParameters(
    uint16_t connectionHandle, uint8_t mode, uint16_t skip, uint16_t syncTimeout, uint8_t cteType);

/**
 * @brief       Set the default PA sync transfer parameters (7.8.92).
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetDefaultPeriodicAdvertisingSyncTransferParameters(uint8_t mode, uint16_t skip, uint16_t syncTimeout,
    uint8_t cteType);

/**
 * @brief       Register legacy advertising result callback
 * @param[in]   callback            legacy advertising callback
 * @param[in]   context             legacy advertising callback context parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_RegisterAdvCallback(const GapAdvCallback *callback, void *context);

/**
 * @brief       Deregister legacy advertising result callback
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_DeregisterAdvCallback(void);

/**
 * @brief       Set legacy advertising parameter
 * @param[in]   advType             legacy advertising type
 * @param[in]   advParam            legacy advertising parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeAdvSetParam(uint8_t advType, GapLeAdvParam advParam);

/**
 * @brief       Read legacy advertising TX power
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeAdvReadTxPower(void);

/**
 * @brief       Set legacy advertising data
 * @param[in]   advDataLength       legacy advertising data length
 * @param[in]   advData             legacy advertising data
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeAdvSetData(uint8_t advDataLength, const uint8_t *advData);

/**
 * @brief       Set legacy advertising scan response data
 * @param[in]   advDataLength       legacy advertising scan response data length
 * @param[in]   advData             legacy advertising scan response data
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeAdvSetScanRspData(uint8_t advDataLength, const uint8_t *advData);

/**
 * @brief       Set legacy advertising enable
 * @param[in]   enable              advertising enable (0x00 is disable, 0x01 is enable)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeAdvSetEnable(uint8_t enable);

/**
 * @brief       Register scan result callback
 * @param[in]   callback            scan result callback
 * @param[in]   context             scan result callback context parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_RegisterScanCallback(const GapScanCallback *callback, void *context);

/**
 * @brief       Deregister scan result callback
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_DeregisterScanCallback(void);

/**
 * @brief       Set scan parameter
 * @param[in]   param               scan parameter
 * @param[in]   scanFilterPolity    scan filter policy
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeScanSetParam(GapLeScanParam param, uint8_t scanFilterPolity);

/**
 * @brief       Set scan enable
 * @param[in]   scanEnable          scan enable (0x00 is disable, 0x01 is enable)
 * @param[in]   filterDuplicates    filter duplicates (0x00 is disable, 0x01 is enable)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeScanSetEnable(uint8_t scanEnable, uint8_t filterDuplicates);

/**
 * @brief       Register extended scan result callback
 * @param[in]   callback            extended scan result callback
 * @param[in]   context             extended scan result callback context parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_RegisterExScanCallback(const GapExScanCallback *callback, void *context);

/**
 * @brief       Deregister extended scan result callback
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_DeregisterExScanCallback(void);

/**
 * @brief       Set extended scan parameter
 * @param[in]   scanFilterPolity    scan filter policy
 * @param[in]   scanPhys            scan PHYs
 * @param[in]   param               scan parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeExScanSetParam(uint8_t scanFilterPolity, uint8_t scanPhys, const GapLeScanParam param[]);

/**
 * @brief       Set extended scan parameter
 * @param[in]   scanEnable          scan enable (0x00 is disable, 0x01 is enable)
 * @param[in]   filterDuplicates    filter duplicates (0x00 is disable, 0x01 is enable)
 * @param[in]   duration            (n * 10ms, 0 is scan continuously)
 * @param[in]   period              (n * 1.28s, 0 is periodic scanning disabled)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeExScanSetEnable(uint8_t scanEnable, uint8_t filterDuplicates, uint16_t duration, uint16_t period);

/**
 * @brief       Set the decision instructions used when scanning or initiating.
 * @details     Bluetooth 6.0, Vol 4, Part E, 7.8.145 (Decision-Based Advertising
 *              Filtering). The instructions are Controller-side, session-independent
 *              state: they may be set while scanning or initiating is in progress and
 *              take effect before the Command_Complete event. The Controller must
 *              support at least 8 tests. Requires LE Feature Bit 42.
 * @param[in]   numTests            number of tests (1..14)
 * @param[in]   tests               caller-owned array of numTests test records (18 B each)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetDecisionInstructions(uint8_t numTests, const HciLeDecisionTestParam *tests);

/**
 * @brief       Initiate a decision-based LE connection.
 * @details     Bluetooth 6.0, Vol 4, Part E, 7.8.66 (Decision-Based Advertising
 *              Filtering). Initiator_Filter_Policy must be one of the decision
 *              values 0x02-0x04; the Controller selects the peer from decision
 *              PDUs / the accept list. Requires LE Feature Bit 42.
 * @param[in]   initiatorFilterPolicy    one of 0x02-0x04
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 * @note        With policy 0x03 and an empty accept list the call is skipped (no
 *              HCI command is submitted) yet still returns @c GAP_SUCCESS, like
 *              the whitelist auto-connect; upper layers must not read that return
 *              as "command accepted by the Controller". GAP returns the btm result
 *              unchanged, so @c GAP_ERR_* shares numeric values with @c BT_*.
 */
int GAP_LeExtendedConnectByDecision(uint8_t initiatorFilterPolicy);

/**
 * @brief       Cancel a decision-based LE connection.
 * @details     Bluetooth 6.0, Vol 4, Part E, 7.8.13 (Decision-Based Advertising
 *              Filtering). LE_Create_Connection_Cancel serves both the legacy
 *              and the Extended Create Connection, so this stops the decision
 *              initiator started by GAP_LeExtendedConnectByDecision. Requires
 *              LE Feature Bit 42. GAP returns the btm result unchanged, so
 *              @c GAP_ERR_* shares numeric values with @c BT_*.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeExtendedConnectByDecisionCancel(void);

// Bluetooth 6.0, Vol 6, Part B, 4.6.45: Monitoring Advertisers. The Monitored
// Advertisers List is Controller-private state; GAP keeps no local copy and only
// relays the Command_Complete status and the LE Monitored Advertisers Report
// (Vol 4, Part E, 7.7.65,47). Every command entry requires LE Feature Bit 64
// (page 1); the Controller answers 0x43 when it supports fewer.
/**
 * @brief       Register the LE Monitored Advertisers callback.
 * @param[in]   callback            callback structure, or @c NULL to clear the slot
 * @param[in]   context             callback context parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeRegisterMonitoredAdvertisersCallback(const GapMonitoredAdvertisersCallback *callback, void *context);

/**
 * @brief       Deregister the LE Monitored Advertisers callback.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeDeregisterMonitoredAdvertisersCallback(void);

/**
 * @brief       Add a device to the Monitored Advertisers List.
 * @details     The Controller monitors the device while scanning and reports via
 *              the report callback (Condition below-low past timeout / RSSI >= high).
 * @param[in]   addrType            address type (0x00 public / 0x01 random only)
 * @param[in]   addr                advertiser address; @c addr->type must equal @c addrType
 * @param[in]   rssiThresholdLow    low RSSI threshold (-127..+20 dBm)
 * @param[in]   rssiThresholdHigh   high RSSI threshold (-127..+20 dBm)
 * @param[in]   timeout             loss timeout in seconds (0x01..0xFF; 0x00 reserved)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_INVAL_PARAM  : @c rssiThresholdHigh < @c rssiThresholdLow or
 *                                  @c timeout is 0x00
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeAddDeviceToMonitoredAdvertisersList(
    uint8_t addrType, const BtAddr *addr, int8_t rssiThresholdLow, int8_t rssiThresholdHigh, uint8_t timeout);

/**
 * @brief       Remove a device from the Monitored Advertisers List.
 * @param[in]   addrType            address type (0x00 public / 0x01 random only)
 * @param[in]   addr                advertiser address; @c addr->type must equal @c addrType
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeRemoveDeviceFromMonitoredAdvertisersList(uint8_t addrType, const BtAddr *addr);

/**
 * @brief       Clear the Monitored Advertisers List.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeClearMonitoredAdvertisersList(void);

/**
 * @brief       Read the size of the Monitored Advertisers List.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeReadMonitoredAdvertisersListSize(void);

/**
 * @brief       Enable or disable Monitoring Advertisers.
 * @param[in]   enable              0x00 disable, 0x01 enable/restart monitoring
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeEnableMonitoringAdvertisers(uint8_t enable);

/**
 * @brief       Register link layer control callback
 * @param[in]   callback            link layer control callback
 * @param[in]   context             link layer control callback context parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_RegisterLeConnCallback(const GapLeConnCallback *callback, void *context);

/**
 * @brief       Deregister link layer control callback
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_DeregisterLeConnCallback(void);

/**
 * @brief       Register an additional link layer control callback.
 *              Slot 0 is reserved for the legacy GAP_RegisterLeConnCallback
 *              entry point; Ex slots start at GAP_LE_CONN_CALLBACK_EX_HANDLE_MIN.
 * @param[in]   callback            link layer control callback
 * @param[in]   context             link layer control callback context parameter
 * @param[out]  handle              registration handle for GAP_DeregisterLeConnCallbackEx
 * @return      @c GAP_SUCCESS      : A free slot was allocated.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_RegisterLeConnCallbackEx(const GapLeConnCallback *callback, void *context, uint8_t *handle);

/**
 * @brief       Deregister an Ex link layer control callback.
 * @param[in]   handle              handle returned by GAP_RegisterLeConnCallbackEx
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_DeregisterLeConnCallbackEx(uint8_t handle);

/**
 * @brief       Register the LE power control callback.
 *              Receives the results of the LE power control operations, including the
 *              LE Enhanced Read Transmit Power Level, LE Path Loss Threshold and
 *              LE Transmit Power Reporting.
 * @param[in]   callback            LE power control callback structure
 * @param[in]   context             callback context parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_RegisterLePowerControlCallback(const GapLePowerControlCallback *callback, void *context);

/**
 * @brief       Deregister the LE power control callback.
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_DeregisterLePowerControlCallback(void);

/**
 * @brief       Send Connection parameter update request
 * @param[in]   addr                target device address
 * @param[in]   connParam           connection parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeConnParamUpdate(const BtAddr *addr, const GapLeConnectionParameter *connParam);

/**
 * @brief       Respond Connection parameter update request
 * @param[in]   addr                target device address
 * @param[in]   accept              accept or reject
 * @param[in]   connParam           connection parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeConnectionParameterRsp(const BtAddr *addr, uint8_t accept, const GapLeConnectionParameter *connParam);

/**
 * @brief       specify a channel classification for data channels
 * @param[in]   channelMap          contains 37 bits (0 is bad, 1 is unknown)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetHostChannelClassification(uint64_t channelMap);

/**
 * @brief       Register BLE security callback
 * @param[in]   callback            BLE security callback
 * @param[in]   context             BLE security callback context parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_RegisterLeSecurityCallback(const GapLeSecurityCallback *callback, void *context);

/**
 * @brief       Deregister BLE security callback
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_DeregisterLeSecurityCallback(void);

/**
 * @brief       Deregister BLE security callback by context
 * @param[in]   context             BLE security callback context parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_DeregisterLeSecurityCallbackByContext(void *context);

/**
 * @brief       Respond remote encryption key of target device
 * @param[in]   addr                target device address
 * @param[in]   accept              accept or reject
 * @param[in]   encKey              remote encryption key
 * @param[in]   keyType             remote encryption key type
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeRemoteEncryptionKeyRsp(const BtAddr *addr, uint8_t accept, LeEncKey encKey, uint8_t keyType);

/**
 * @brief       Respond local encryption key of target device
 * @param[in]   addr                target device address
 * @param[in]   accept              accept or reject
 * @param[in]   encKey              local encryption key
 * @param[in]   keyType             local encryption key type
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeLocalEncryptionKeyRsp(const BtAddr *addr, uint8_t accept, LeEncKey encKey, uint8_t keyType);

/**
 * @brief       Respond signing key of target device
 * @param[in]   addr                target device address
 * @param[in]   accept              accept or reject
 * @param[in]   info                signing key info
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_RequestSigningAlgorithmInfoRsp(const BtAddr *addr, uint8_t accept, GapSigningAlgorithmInfo info);

/**
 * @brief       Set BLE bondable mode
 * @param[in]   mode                bondable mode
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetBondMode(uint8_t mode);

/**
 * @brief       Set BLE security mode
 * @param[in]   mode1Level          level of LE security mode 1
 * @param[in]   mode2Level          level of LE security mode 2
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetSecurityMode(GAP_LeSecMode1Level mode1Level, GAP_LeSecMode2Level mode2Level);

/**
 * @brief       Get security status of le connection
 * @param[in]   addr                target device address
 * @param[out]  status              security status of le connection
 * @param[out]  encKeySize          encryption Key Size
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeGetSecurityStatus(const BtAddr *addr, GAP_LeSecurityStatus *status, uint8_t *encKeySize);

/**
 * @brief       Request security of le connection
 * @param[in]   addr                target device address
 * @param[in]   status              security status of le connection
 * @param[in]   callback            result callback
 * @param[in]   context             result callback context parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeRequestSecurity(
    const BtAddr *addr, GAP_LeSecurityStatus status, GapLeRequestSecurityResult callback, void *context);

/**
 * @brief       BLE bonding procedure
 * @param[in]   addr                target device address
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePair(const BtAddr *addr);

/**
 * @brief       Cancel BLE bonding procedure
 * @param[in]   addr                target device address
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeCancelPair(const BtAddr *addr);

/**
 * @brief       Set minimum of Long Term Key size
 * @param[in]   minSize             minimum of Long Term Key size
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeSetMinEncKeySize(uint8_t minSize);

/**
 * @brief       Register BLE pair callback
 * @param[in]   callback            BLE pair callback
 * @param[in]   context             BLE pair callback context parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_RegisterLePairCallback(const GapLePairCallback *callback, void *context);

/**
 * @brief       Deregister BLE pair callback
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_DeregisterLePairCallback(void);

/**
 * @brief       Deregister BLE pair callback by context
 * @param[in]   context             BLE pair callback context parameter
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_DeregisterLePairCallbackByContext(void *context);

/**
 * @brief       Respond BLE pair feature request
 * @param[in]   addr                target device address
 * @param[in]   localFeature        local BLE pair feature
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePairFeatureRsp(const BtAddr *addr, GapLePairFeature localFeature);

/**
 * @brief       Respond BLE pair passkey request
 * @param[in]   addr                target device address
 * @param[in]   accept              accept or reject
 * @param[in]   number              passkey number (000000-999999)
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePairPassKeyRsp(const BtAddr *addr, uint8_t accept, uint32_t number);

/**
 * @brief       Respond BLE legacy OOB data request
 * @param[in]   addr                target device address
 * @param[in]   accept              accept or reject
 * @param[in]   oobData             legacy OOB data
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePairOobRsp(const BtAddr *addr, uint8_t accept, uint8_t oobData[GAP_OOB_DATA_SIZE]);

/**
 * @brief       Respond BLE Secure connection OOB data request
 * @param[in]   addr                target device address
 * @param[in]   accept              accept or reject
 * @param[in]   oobDataC            Secure connection OOB confirm data
 * @param[in]   oobDataR            Secure connection OOB random data
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePairScOobRsp(const BtAddr *addr, uint8_t accept, const uint8_t oobDataC[GAP_OOB_DATA_CONFIRM_SIZE],
    const uint8_t oobDataR[GAP_OOB_DATA_RANDOM_SIZE]);

/**
 * @brief       Respond user confirmation request
 * @param[in]   addr                target device address
 * @param[in]   accept              accept or reject
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LePairScUserConfirmRsp(const BtAddr *addr, uint8_t accept);

/**
 * @brief       generation a data signature
 * @param[in]   addr                target device address
 * @param[in]   dataInfo            data PDU
 * @param[in]   callback            result callback function
 * @param[in]   context             result callback function context
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeDataSignatureGeneration(
    const BtAddr *addr, GapSignatureData dataInfo, GAPSignatureGenerationResult callback, void *context);

/**
 * @brief       Confirmation a data signature
 * @param[in]   addr                target device address
 * @param[in]   dataInfo            data PDU
 * @param[in]   signature           signature data
 * @param[in]   callback            result callback function
 * @param[in]   context             result callback function context
 * @return      @c GAP_SUCCESS      : The function is executed successfully.
 *              @c GAP_ERR_*        : The function is not executed successfully.
 */
int GAP_LeDataSignatureConfirmation(const BtAddr *addr, GapSignatureData dataInfo,
    const uint8_t signature[GAP_SIGNATURE_SIZE], GAPSignatureConfirmationResult callback, void *context);

#ifdef __cplusplus
}
#endif

#endif /* GAP_LE_H */
