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
 * @file btm.h
 *
 * @brief BTMNG module.
 *
 */

#ifndef BTM_H
#define BTM_H

#include <stdint.h>
#include <stdbool.h>

#include "btstack.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize function for bluetooth stack.
 *
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_Initialize();

/**
 * @brief Close function for bluetooth stack.
 *
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_Close();

#define BREDR_CONTROLLER 1
#define LE_CONTROLLER 2

/**
 * @brief Enable BR/EDR controller or LE controller
 *
 * @param controller <b>BREDR_CONTROLLER</b> or <b>LE_CONTROLLER</b>.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_Enable(int controller);

/**
 * @brief Disable BR/EDR controller or LE controller
 *
 * @param controller <b>BREDR_CONTROLLER</b> or <b>LE_CONTROLLER</b>.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_Disable(int controller);

/**
 * @brief Get current state for BR/EDR controller or LE controller
 *
 * @param controller <b>BREDR_CONTROLLER</b> or <b>LE_CONTROLLER</b>.
 * @return Returns <b>true</b> if the controller is enabled; returns <b>false</b> if the controller is disabled.
 */
bool BTSTACK_API BTM_IsEnabled(int controller);

/**
 * @brief Check whether any LE connection attempt is in progress.
 *
 * @return Returns <b>true</b> while an LE create connection is outstanding.
 */
bool BTSTACK_API BTM_IsLeConnectionPending(void);

/**
 * @brief Suspend the whitelist auto-reconnect while a scan demand is active,
 * so a controller that cannot run scan and initiator concurrently is never
 * asked to. Refcounted: a start request issued during the suspension is
 * deferred and re-armed by the last BTM_ResumeLeAutoConnect.
 */
/* Reserved for the scan-arbiter integration: suspend/resume the whitelist
 * auto-reconnect while a coexistent scanner owns the initiator slot. In-repo
 * consumers arrive with that integration; until then these are intentionally
 * inert public entry points. */
int BTSTACK_API BTM_SuspendLeAutoConnect(void);
int BTSTACK_API BTM_ResumeLeAutoConnect(void);
/**
 * @brief Check whether the whitelist auto-reconnect has a create connection
 * in flight.
 *
 * @return Returns <b>true</b> while the auto-reconnect create is outstanding.
 */
bool BTSTACK_API BTM_IsLeAutoConnectPending(void);

typedef struct {
    void (*hciFailure)(void *context);
} BtmCallbacks;

/**
 * @brief Register callback functions.
 *
 * @param callbacks Point to <b>BtmCallbacks</b> struct, the struct must be available before calling to
 *                  <b>BTM_DeregisterCallbacks</b>.
 * @param context The context for callback functions.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_RegisterCallbacks(const BtmCallbacks *callbacks, void *context);

/**
 * @brief Deregister callback functions.
 *
 * @param callbacks Point to <b>BtmCallbacks</b> struct.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_DeregisterCallbacks(const BtmCallbacks *callbacks);

/**
 * ACL
 */

/**
 * @brief Create ACL connection to BR/EDR device.
 *
 * @param addr The address of BR/EDR device.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_AclConnect(const BtAddr *addr);

/**
 * @brief Cancel the connect operation to BR/EDR device.
 *
 * @param addr The address of BR/EDR device.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_AclCancelConnect(const BtAddr *addr);

/**
 * @brief Create ACL connection to LE device.
 *
 * @param addr The address of LE device.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_LeConnect(const BtAddr *addr);

/**
 * @brief Create an ACL connection to a synchronized device from a local PAwR
 *        train (BLUETOOTH SPECIFICATION Version 5.4, Vol 4, Part E 7.8.66,
 *        LE Extended Create Connection [v2]).
 *
 * The local device runs the periodic advertising train identified by
 * @p advertisingHandle. The Controller transmits an AUX_CONNECT_REQ PDU
 * instead of the AUX_SYNC_SUBEVENT_IND PDU of subevent @p subevent of that
 * train, with the InitA field set to the address of the local device and the
 * AdvA field set to @p addr (Vol 6, Part B, 4.4.2.12.2); the synchronized
 * device replies with an AUX_CONNECT_RSP and the connection is created with
 * the local device in the Central role. Connection parameters default to the
 * values of the legacy connect path (see BTM_LeConnect).
 *
 * When both @p advertisingHandle and @p subevent are 0xFF the pair is not
 * used and the call behaves exactly like @c BTM_LeConnect (address-based
 * connect via the Filter Accept List machinery); a 0xFF on exactly one of
 * the two parameters is invalid.
 *
 * The outcome of the attempt - success, or failure with an HCI status such
 * as 0x3E (Connection Failed to be Established) when the synchronized device
 * misses the AUX_CONNECT_REQ or the periodic advertiser misses the
 * AUX_CONNECT_RSP - is reported through the same connection-complete
 * notification path as @c BTM_LeConnect (no new callback). A peer that has
 * already established the connection while the advertiser missed the reply
 * is disconnected by the Controller after six connection events
 * (Disconnection Complete, Reason 0x3E), also through the existing path.
 * The connection record carries the PAwR handles of the train afterwards -
 * once the connection-complete notification of the attempt has been
 * delivered, the association is written while the completion event is
 * processed, i.e. after the callback chain - queryable through
 * BTM_GetLeConnectionPawrAssociation.
 *
 * The controller must support the Periodic Advertising Advertiser role
 * (LL feature bit 43) for a PAwR connect; the attempt is refused with
 * @c BT_NOT_SUPPORT otherwise. Only one recorded LE connect attempt can be
 * pending at a time; the call returns @c BT_BAD_STATUS while another
 * recorded attempt (including an address-based one) is in progress.
 * A background auto-connect attempt (Filter Accept List auto-connection,
 * which keeps no connection record) is not part of that check: overlapping
 * such an attempt is arbitrated by the Controller and any command rejection
 * is surfaced through the ordinary failure callbacks.
 *
 * @param addr               The address of the synchronized LE device to
 *                           connect to (the AdvA of the AUX_CONNECT_REQ).
 * @param advertisingHandle  Handle of the local PAwR train: 0x00-0xEF,
 *                           0xFF when not used.
 * @param subevent           Subevent the connection request is initiated
 *                           from: 0x00-0x7F, 0xFF when not used.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns
 *         others if the operation fails.
 */
int BTSTACK_API BTM_LeConnectFromPawr(const BtAddr *addr, uint8_t advertisingHandle, uint8_t subevent);

/**
 * @brief Query the PAwR association of an established LE connection.
 *
 * Filled in by the LE Enhanced Connection Complete [v2] event (0x29) on a
 * 5.4 controller: Advertising_Handle (valid when the local device is the
 * Central of a connection established from periodic advertising with
 * responses) and Sync_Handle (valid when the local device is the Peripheral
 * and the connection was established from a train it synchronized to,
 * Vol 4, Part E 7.7.65,10). Connections not established from periodic
 * advertising with responses report No Advertising_Handle (0xFF) and No
 * Sync_Handle (0xFFFF).
 *
 * @param connectionHandle   Handle of the established LE connection.
 * @param advertisingHandle  Out: the PAwR advertising handle (0xFF = none).
 * @param syncHandle         Out: the PAwR sync handle (0xFFFF = none).
 * @return Returns <b>BT_SUCCESS</b> if the connection exists and the handles
 *         were filled in; returns others if the operation fails.
 */
int BTSTACK_API BTM_GetLeConnectionPawrAssociation(
    uint16_t connectionHandle, uint8_t *advertisingHandle, uint16_t *syncHandle);

/**
 * @brief Cancel the connect operation to LE device.
 *
 * @param addr The address of LE device.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_LeCancelConnect(const BtAddr *addr);

/**
 * @brief Create a decision-based LE connection (BT6.0, Vol 4 Part E 7.8.66).
 *
 * @param initiatorFilterPolicy One of the decision values 0x02-0x04.
 * @return Returns <b>BT_SUCCESS</b> if the command is submitted, or if policy 0x03
 *         has an empty accept list and the call is skipped without submitting a
 *         command (mirroring the whitelist auto-connect flow); <b>BT_BAD_PARAM</b>
 *         for a non-decision policy; <b>BT_NOT_SUPPORT</b> if the controller lacks
 *         LE Feature Bit 42; <b>BT_BAD_STATUS</b> if the stack is not initialized;
 *         <b>BT_NO_MEMORY</b> if the connection parameter buffer cannot be allocated.
 */
int BTSTACK_API BtmLeExtendedConnectByDecision(uint8_t initiatorFilterPolicy);

/**
 * @brief Cancel a decision-based LE connection (BT6.0, Vol 4 Part E 7.8.13).
 *
 * LE_Create_Connection_Cancel serves both the legacy and the Extended Create
 * Connection, so this stops the decision initiator started by
 * BtmLeExtendedConnectByDecision. It issues 0x000E regardless of the accept list
 * because a decision initiator has no BtAddr and no CONNECTING ACL record, so
 * neither BTM_LeCancelConnect nor BtmStopAutoConnection can reach it.
 * @return Returns <b>BT_SUCCESS</b> if 0x000E is submitted. If no initiator is
 *         pending the Controller rejects the cancel with Command Disallowed
 *         (0x0C); its completion event has no registrant here and is silently
 *         dropped, so that case still yields <b>BT_SUCCESS</b>.
 *         <b>BT_NOT_SUPPORT</b> if the controller lacks LE Feature Bit 42;
 *         <b>BT_BAD_STATUS</b> if the stack is not initialized.
 */
int BTSTACK_API BtmLeExtendedConnectByDecisionCancel(void);

/**
 * @brief Set LE connection mode to fast.
 *
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_SetLeConnectionModeToFast();

/**
 * @brief Set LE connection mode to slow.
 *
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_SetLeConnectionModeToSlow();

/**
 * @brief Disconnect an ACL connection.
 *
 * @param connectionHandle The connection handle.
 * @param reason The reason for peer device.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_AclDisconnect(uint16_t connectionHandle, uint8_t reason);

/**
 * @brief Add a reference to the ACL connection.
 *
 * @param connectionHandle The connection handle.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_AclAddRef(uint16_t connectionHandle);

/**
 * @brief Release the reference to the ACL connection.
 *
 * @param connectionHandle The connection handle.
 */
void BTSTACK_API BTM_AclRelease(uint16_t connectionHandle);

/**
 * @brief Get the transpot type of the ACL connection.
 *
 * @param connectionHandle The connection handle.
 * @return <b>TRANSPORT_BREDR</b> or <b>TRANSPORT_LE</b>.
 */
uint8_t BTSTACK_API BTM_GetAclTranspot(uint16_t connectionHandle);

/**
 * @brief Get the RSSI value of remote LE device.
 *
 * @param addr The address of remote LE device.
 * @return The RSSI value.
 */
int BTSTACK_API BTM_ReadRssi(const BtAddr *addr);

#define BTM_ROLE_MASTER 0x00
#define BTM_ROLE_SLAVE 0x01

/**
 * @brief Get the role of a BR/EDR connection.
 *
 * @param addr The address of the remote device.
 * @param role Output role of the local device, BTM_ROLE_MASTER or BTM_ROLE_SLAVE.
 * @return Returns <b>BT_SUCCESS</b> if the role is returned, otherwise the operation fails.
 */
int BTSTACK_API BTM_GetRole(const BtAddr *addr, uint8_t *role);

/**
 * @brief Switch role for a BR/EDR connection.
 *
 * @param addr The address device.
 * @param role <b>BTM_ROLE_MASTER</b> or <b>BTM_ROLE_SLAVE</b>.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_SwitchRole(const BtAddr *addr, uint8_t role);

/**
 * @brief Determine whether the connection is a secure connection.
 *
 * @param addr The address device.
 * @return Returns <b>true</b> if it's a secure connection; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsSecureConnection(const BtAddr *addr);

typedef void (*BTMRemoteDeviceSupportCallback)(const BtAddr *addr, bool support);

/**
 * @brief Query whether a remote device supports a feature (asynchronous).
 *
 * The result is delivered exactly once through callback on the Stack thread. The
 * callback fires only if the remote feature query completes: if the connection is
 * disconnected before the query completes, the queued request is dropped with the
 * link and the callback never fires. A caller that blocks its own thread waiting
 * for the callback therefore hangs on such a disconnect.
 */
void BTSTACK_API BTM_IsRemoteDeviceSupportHostSecureSimplePairing(
    const BtAddr *addr, BTMRemoteDeviceSupportCallback callback);
void BTSTACK_API BTM_IsRemoteDeviceSupportConnectionParametersRequest(
    const BtAddr *addr, BTMRemoteDeviceSupportCallback callback);
void BTSTACK_API BTM_IsRemoteDeviceSupportEdrAcl2MbMode(const BtAddr *addr, BTMRemoteDeviceSupportCallback callback);
void BTSTACK_API BTM_IsRemoteDeviceSupportEdrAcl3MbMode(const BtAddr *addr, BTMRemoteDeviceSupportCallback callback);

#define LE_CONNECTION_ROLE_MASTER 0x00
#define LE_CONNECTION_ROLE_SLAVE 0x01

typedef struct {
    uint8_t status;
    uint16_t connectionHandle;
    const BtAddr *addr;
    uint8_t classOfDevice[3];
    bool encyptionEnabled;
} BtmAclConnectCompleteParam;

typedef struct {
    void (*connectionComplete)(const BtmAclConnectCompleteParam *param, void *context);

    void (*disconnectionComplete)(uint8_t status, uint16_t connectionHandle, uint8_t reason, void *context);

    void (*leConnectionComplete)(
        uint8_t status, uint16_t connectionHandle, const BtAddr *addr, uint8_t role, void *context);

    void (*leDisconnectionComplete)(uint8_t status, uint16_t connectionHandle, uint8_t reason, void *context);

    void (*readRssiComplete)(uint8_t status, const BtAddr *addr, int8_t rssi, void *context);

    void (*roleChange)(uint8_t status, const BtAddr *addr, uint8_t newRole, void *context);
} BtmAclCallbacks;

/**
 * @brief Register callback functions for ACL features.
 *
 * @param callbacks Point to <b>BtmAclCallbacks</b> struct, the struct must be available before calling to
 *                  <b>BTM_DeregisterAclCallbacks</b>.
 * @param context The context for callback functions.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_RegisterAclCallbacks(const BtmAclCallbacks *callbacks, void *context);

/**
 * @brief Deregister callback functions for ACL features.
 *
 * @param callbacks Point to <b>BtmAclCallbacks</b> struct.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_DeregisterAclCallbacks(const BtmAclCallbacks *callbacks);

/**
 * @brief Get local address and peer address for LE connection.
 *
 * @param connectionHandle The connection handle.
 * @param localAddr Point to the local address struct.
 * @param peerAddr Point to the peer address struct.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_GetLeConnectionAddress(uint16_t connectionHandle, BtAddr *localAddr, BtAddr *peerAddr);

#define BTM_LINK_POLICY_DISABLE_All 0x0000
#define BTM_LINK_POLICY_ENABLE_ROLE_SWITCH 0x0001
#define BTM_LINK_POLICY_ENABLE_HOLD_MODE 0x0002
#define BTM_LINK_POLICY_ENABLE_SNIFF_MODE 0x0004

/**
 * @brief Set default Link Policy Settings.
 *
 * @param linkPolicySettings The default Link Policy Settings.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_SetDefaultLinkPolicySettings(uint16_t linkPolicySettings);

/**
 * @brief Set Link Policy Settings for BR/EDR connection.
 *
 * @param addr Point to the remote address struct.
 * @param linkPolicySettings The default Link Policy Settings.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_SetLinkPolicySettings(const BtAddr *addr, uint16_t linkPolicySettings);

#define BTM_ACL_PACKET_TYPE_NO_2_DH1 0x0002
#define BTM_ACL_PACKET_TYPE_NO_3_DH1 0x0004
#define BTM_ACL_PACKET_TYPE_DM1 0x0008
#define BTM_ACL_PACKET_TYPE_DH1 0x0010
#define BTM_ACL_PACKET_TYPE_NO_2_DH3 0x0100
#define BTM_ACL_PACKET_TYPE_NO_3_DH3 0x0200
#define BTM_ACL_PACKET_TYPE_DM3 0x0400
#define BTM_ACL_PACKET_TYPE_DH3 0x0800
#define BTM_ACL_PACKET_TYPE_NO_2_DH5 0x1000
#define BTM_ACL_PACKET_TYPE_NO_3_DH5 0x2000
#define BTM_ACL_PACKET_TYPE_DM5 0x4000
#define BTM_ACL_PACKET_TYPE_DH5 0x8000

#define BTM_ACL_PACKET_TYPE_DEFAULT                                                                          \
    (BTM_ACL_PACKET_TYPE_DM1 | BTM_ACL_PACKET_TYPE_DH1 | BTM_ACL_PACKET_TYPE_DM3 | BTM_ACL_PACKET_TYPE_DH3 | \
        BTM_ACL_PACKET_TYPE_DM5 | BTM_ACL_PACKET_TYPE_DH5)

/**
 * @brief Change packet types for BR/EDR connection.
 *
 * @param addr Point to the remote address struct.
 * @param packetType The packet types.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_ChangeConnectionPacketType(const BtAddr *addr, uint16_t packetType);

/**
 * Controller
 */

/**
 * @brief Determine whether the local controller supports BR/EDR.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportBrEdr();

/**
 * @brief Determine whether the local controller supports LE.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLe();

/**
 * @brief Determine whether the local controller supports RSSI Inquiry Response.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportRssiInquiryResponse();

/**
 * @brief Determine whether the local controller supports EIR Inquiry Response.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportEirInquiryResponse();

/**
 * @brief Determine whether the local controller supports Role Switch.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportRoleSwitch();

/**
 * @brief Determine whether the local controller supports Hold Mode.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportHoldMode();

/**
 * @brief Determine whether the local controller supports Sniff Mode.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportSniffMode();

/**
 * @brief Determine whether the local controller supports eSCO.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportEsco();

/**
 * @brief Determine whether the local controller supports Secure Simple Pairing.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportSecureSimplePairing();

/**
 * @brief Determine whether the local controller supports Secure Connections.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportSecureConnections();

/**
 * @brief Determine whether the local controller supports Non-flushable Packet Boundary Flag.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportNonFlushablePacketBoundaryFlag();

/**
 * @brief Determine whether the local controller supports Connection Parameters Request Procedure.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportConnectionParametersRequestProcedure();

/**
 * @brief Determine whether the local controller supports LE Ping.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLePing();

/**
 * @brief Determine whether the local controller supports LE Data Packet Length Extension.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeDataPacketLengthExtension();

/**
 * @brief Determine whether the local controller supports LL Privacy.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLlPrivacy();

/**
 * @brief Determine whether the local controller supports LE 2M PHY.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLe2MPhy();

/**
 * @brief Determine whether the local controller supports LE Coded PHY.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeCodedPhy();

/**
 * @brief Determine whether the local controller supports LE Read PHY command.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeReadPhy();

/**
 * @brief Determine whether the local controller supports LE Extended Advertising.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeExtendedAdvertising();

/**
 * @brief Determine whether the local controller supports LE Extended Create
 * Connection (0x2043, Supported Commands octet 37 bit 7).
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeExtendedCreateConnection();

/**
 * @brief Determine whether the local controller supports LE Periodic Advertising.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLePeriodicAdvertising();

/**
 * @brief Determine whether the local controller supports Channel Selection Algorithm #2.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportChannelSelectionAlgorithm2();

/**
 * @brief Determine whether the local controller supports LE Read Transmit Power.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeReadTransmitPower();

/**
 * @brief Determine whether the local controller supports LE Power Control (LE Feature Bit 52).
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 *
 * @note No locking: the result is populated by the BTM setup path (Read Local
 *       Supported Features) and only read afterwards. Must be called after
 *       BTM_Setup() has completed and before BTM_Close(), never concurrently
 *       with setup or teardown.
 */
bool BTSTACK_API BTM_IsControllerSupportLePowerControl();

/**
 * @brief Determine whether the local controller supports LL Extended Feature Set (LE Feature Bit 63, page 0).
 *
 * Bluetooth 6.0, Vol 6, Part B, 4.6. Read from the 8-byte 0x0003 result; gates the
 * use of LE Read All Local/Remote Supported Features (7.8.128/7.8.129).
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeExtendedFeatureSet();

/**
 * @brief Determine whether the local controller supports Monitoring Advertisers (LE Feature Bit 64, page 1).
 *
 * Bluetooth 6.0, Vol 6, Part B, 4.6. Read from the 248-byte 0x0087 result.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeMonitoringAdvertisers();

/**
 * @brief Determine whether the local controller supports Frame Space Update (LE Feature Bit 65, page 1).
 *
 * Bluetooth 6.0, Vol 6, Part B, 4.6. Read from the 248-byte 0x0087 result.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeFrameSpaceUpdate();

/**
 * @brief Determine whether the local controller supports Decision-Based Advertising
 *        Filtering (LE Feature Bit 42, page 0).
 *
 * Bluetooth 6.0, Vol 6, Part B, 4.6. Read from the 8-byte 0x0003 result (page 0,
 * no 0x0087 dependency); gates LE Set Decision Data / Instructions (7.8.144/7.8.145).
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeDecisionBasedAdvertisingFiltering();

/**
 * @brief Determine whether the local controller supports ISOAL Unsegmented Framed
 *        Mode (LE Feature Bit 45, page 0).
 *
 * Bluetooth 6.0, Vol 6, Part B, 4.6.44. Read from the 8-byte 0x0003 result (page 0,
 * no 0x0087 dependency); gates the Host requesting Framing=0x02 at the iso-layer
 * CIG/BIG assembly entry points (7.8.97/7.8.103/7.8.104). LE Set CIG Parameters
 * Test (7.8.98) has no iso-layer caller yet and reuses the same check once exposed.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeUnsegmentedFramedMode();

/**
 * @brief Determine whether the local controller supports Channel Sounding
 *        (LE Feature Bit 46, page 0).
 *
 * Bluetooth 6.0, Vol 6, Part B, 4.6. Read from the 8-byte 0x0003 result (page 0, no
 * 0x0087 dependency). Host Controlled = N: it only reports the local Controller
 * capability; the Host Support bit (47) that the Host writes back is a separate
 * feature declared via LE Set Host Feature (see BtmLeSetHostFeature), not gated
 * here. Gates LE event-mask bits 43-50 (the CS subevents 0x2C-0x33 of the 7.8.1
 * mask list), the CS commands 0x0089-0x0096, and the bit-47 Host-Support
 * declaration itself.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeChannelSounding();

/**
 * @brief Determine whether the local controller supports LE Read RF Path Compensation.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeReadRfPathCompensation();

/**
 * @brief Determine whether the local controller supports LE Write RF Path Compensation.
 *
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeWriteRfPathCompensation();

/**
 * @brief Determine whether the local controller supports Connection CTE Request (LE Feature Bit 17).
 *
 * Bluetooth 5.1, Vol 6, Part B, 4.6.16.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportConnectionCteRequest();

/**
 * @brief Determine whether the local controller supports Connection CTE Response (LE Feature Bit 18).
 *
 * Bluetooth 5.1, Vol 6, Part B, 4.6.17.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportConnectionCteResponse();

/**
 * @brief Determine whether the local controller supports Connectionless CTE Transmitter (LE Feature Bit 19).
 *
 * Bluetooth 5.1, Vol 6, Part B, 4.6.18.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportConnectionlessCteTransmitter();

/**
 * @brief Determine whether the local controller supports Connectionless CTE Receiver (LE Feature Bit 20).
 *
 * Bluetooth 5.1, Vol 6, Part B, 4.6.19.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportConnectionlessCteReceiver();

/**
 * @brief Determine whether the local controller supports Antenna Switching during CTE Transmission (AoD)
 *        (LE Feature Bit 21).
 *
 * Bluetooth 5.1, Vol 6, Part B, 4.6.20.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportAntennaSwitchingDuringCteTransmissionAod();

/**
 * @brief Determine whether the local controller supports Antenna Switching during CTE Reception (AoA)
 *        (LE Feature Bit 22).
 *
 * Bluetooth 5.1, Vol 6, Part B, 4.6.21.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportAntennaSwitchingDuringCteReceptionAoa();

/**
 * @brief Determine whether the local controller supports Receiving Constant Tone Extensions
 *        (LE Feature Bit 23).
 *
 * Bluetooth 5.1, Vol 6, Part B, 4.6.22. Controllers without this feature omit the
 * CTE_Type byte in LE Periodic Advertising Report events (Vol 2, Part E, 7.7.65,15).
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportReceivingConstantToneExtensions();

/**
 * @brief Determine whether the local controller supports Periodic Advertising Sync Transfer Sender
 *        (LE Feature Bit 24).
 *
 * Bluetooth 5.1, Vol 6, Part B, 4.6.23.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportPeriodicAdvertisingSyncTransferSender();

/**
 * @brief Determine whether the local controller supports Periodic Advertising Sync Transfer Recipient
 *        (LE Feature Bit 25).
 *
 * Bluetooth 5.1, Vol 6, Part B, 4.6.24.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportPeriodicAdvertisingSyncTransferRecipient();

/**
 * @brief Determine whether the local controller supports Sleep Clock Accuracy Updates (LE Feature Bit 26).
 *
 * Bluetooth 5.1, Vol 6, Part B, 4.6.25.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportSleepClockAccuracyUpdates();

/**
 * @brief Determine whether the local controller supports Remote Public Key Validation (LE Feature Bit 27).
 *
 * Bluetooth 5.1, Vol 6, Part B, 4.6.26. When set, the controller validates the
 * remote P-256 public key and rejects invalid keys with error 0x12 and a DHKey
 * of all 0xFF. When clear, cross-transport key derivation must not be performed
 * (Erratum 10734). Note: the Host must validate the remote public key itself
 * regardless of this bit (Vol 3, Part H, 2.3.5.6.1).
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportRemotePublicKeyValidation();

/**
 * @brief Determine whether the local controller supports Connection Subrating (LE Feature Bit 37).
 *
 * Bluetooth 5.3, Vol 6, Part B, 4.6.35. Without this bit the controller only
 * supports a connSubrateFactor of 1. Used to gate the LE Subrate Change event
 * mask (bit 34) and by upper layers before issuing subrate requests.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeConnectionSubrating();

/**
 * @brief Determine whether the local controller supports Periodic Advertising ADI support (LE Feature Bit 36).
 *
 * Bluetooth 5.3, Vol 6, Part B, 4.6.34. The host can enable "Include the ADI
 * field in AUX_SYNC_IND PDUs" (bit 1 of HCI_LE_Set_Periodic_Advertising_Enable
 * Enable) only when this feature is supported; otherwise the controller returns 0x11.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLePeriodicAdvAdiSupport();

/**
 * @brief Determine whether the local controller supports LE Channel Classification (LE Feature Bit 39).
 *
 * Bluetooth 5.3, Vol 6, Part B, 4.6.36. Exposed for upper-layer queries; the
 * LL-side reporting (LL_CHANNEL_REPORTING_IND / LL_CHANNEL_STATUS_IND) is a
 * controller mechanism with no host code in this repo.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeChannelClassification();

/**
 * @brief Determine whether the local controller supports Advertising Coding Selection (LE Feature Bit 40).
 *
 * Bluetooth 5.4, Vol 6, Part B, 4.6.37. A controller with this bit supports
 * host selection of the S=2/S=8 coding scheme used in advertising and reports
 * the coding scheme in LE Extended Advertising Report events. Gates the HCI_LE
 * Set Extended Advertising Parameters [v2] (OCF 0x007F) command selection (a
 * controller without the feature that receives a non-zero option returns
 * Unsupported Feature or Parameter Value, 0x11) and the request of LE Feature
 * Bit 41 (Advertising Coding Selection Host Support) via HCI_LE_Set_Host_
 * Feature. This bit does not gate the PAwR events 0x24-0x29: those are
 * enabled through the LE event-mask bits 35-40, which BtmGetLe54EventMask
 * (btm_controller.c) sets per the PAwR controller features (LL bits 43/44)
 * and a controller version of 5.4 or later.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeAdvCodingSel();

/**
 * @brief Determine whether the local controller reports Advertising Coding Selection Host Support
 * (LE Feature Bit 41).
 *
 * Bluetooth 5.4, Vol 6, Part B, 4.6.33,3. The controller only sets this bit on
 * request from the Host via HCI_LE_Set_Host_Feature (bitNumber 0x29), and only
 * if it supports Advertising Coding Selection (bit 40). Informational only - the
 * features are read during setup before the Set Host Feature round trip, so
 * capability decisions must gate on bit 40
 * (BTM_IsControllerSupportLeAdvCodingSel).
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeAdvCodingSelHost();

/**
 * @brief Determine whether the local controller supports Periodic Advertising with Responses - Advertiser
 * (LE Feature Bit 43).
 *
 * Bluetooth 5.4, Vol 6, Part B, 4.6.38. A controller with this bit can
 * advertise a PAwR train (subevents with response slots). Per 4.6.38 such a
 * controller must also support Periodic Advertising Sync Transfer - Sender
 * (bit 24). Gates the PAwR advertiser subevent/response-slot commands and the
 * Subevent Data Request (0x27) / Response Report (0x28) event handling.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportPawrAdvertiser();

/**
 * @brief Determine whether the local controller supports Periodic Advertising with Responses - Scanner
 * (LE Feature Bit 44).
 *
 * Bluetooth 5.4, Vol 6, Part B, 4.6.39. A controller with this bit can
 * synchronize to the subevents of a PAwR train and send responses. Per 4.6.39
 * such a controller must also support Periodic Advertising Sync Transfer -
 * Recipient (bit 25). Gates the PAwR sync-side commands (Set Periodic Sync
 * Subevent / Set Periodic Advertising Response Data) and the [v2] periodic
 * subevent events on the scanner side.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportPawrScanner();

/**
 * @brief Determine whether the local controller supports LE Extended Scan Parameters
 *        (Supported Commands octet 37 bit 5).
 *
 * Read from the cached HCI_Read_Local_Supported_Commands result populated during
 * BTM setup. Gates the extended-scan fallback when the legacy scan commands are
 * rejected with Command Disallowed.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeSetExtendedScanParameters();

/**
 * @brief Determine whether the local controller supports LE Extended Scan Enable
 *        (Supported Commands octet 37 bit 6).
 *
 * Read from the cached HCI_Read_Local_Supported_Commands result populated during
 * BTM setup. Paired with BTM_IsControllerSupportLeSetExtendedScanParameters() as
 * the extended-scan fallback capability gate.
 * @return Returns <b>true</b> if supported; otherwise returns <b>false</b>.
 */
bool BTSTACK_API BTM_IsControllerSupportLeSetExtendedScanEnable();

/**
 * @brief Get the cached LE Read Antenna Information result (7.8.87).
 *
 * The result is read during controller bring-up when the controller supports
 * antenna switching (Bits 21/22) and cached here. All output parameters are
 * optional and may be NULL to skip individual fields.
 *
 * @param supportedSwitchingSamplingRates Pointer to the cached Supported_Switching_Sampling_Rates.
 * @param numberOfAntennae Pointer to the cached Number_Of_Antennae.
 * @param maxLengthOfSwitchingPattern Pointer to the cached Max_Length_Of_Switching_Pattern.
 * @param maxCteLength Pointer to the cached Max_CTE_Length (in 8 µs units).
 * @return Returns <b>BT_SUCCESS</b> if the cached result is available; otherwise returns <b>BT_BAD_STATUS</b>.
 */
int BTSTACK_API BTM_GetLeAntennaInformation(uint8_t *supportedSwitchingSamplingRates, uint8_t *numberOfAntennae,
    uint8_t *maxLengthOfSwitchingPattern, uint8_t *maxCteLength);

/**
 * @brief Get the maximum data length supported by the local LE controller.
 *
 * If the controller does not support LE Data Packet Length Extension or the HCI
 * read has not yet completed, the returned values fall back to the Bluetooth spec
 * defaults (0x001B octets / 0x0148 microseconds).
 *
 * @param maxTxOctets Pointer to the maximum supported tx octets.
 * @param maxTxTime Pointer to the maximum supported tx time.
 * @param maxRxOctets Pointer to the maximum supported rx octets.
 * @param maxRxTime Pointer to the maximum supported rx time.
 * @return Returns <b>BT_SUCCESS</b> if the output parameters were populated;
 *         returns <b>BT_BAD_PARAM</b> if @p maxTxOctets, @p maxTxTime,
 *         @p maxRxOctets, or @p maxRxTime is NULL.
 */
int BTSTACK_API BTM_GetLeMaxDataLength(uint16_t *maxTxOctets, uint16_t *maxTxTime, uint16_t *maxRxOctets,
    uint16_t *maxRxTime);

/**
 * @brief Get local address.
 *
 * @param addr Point to <b>BtAddr</b> struct.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_GetLocalAddr(BtAddr *addr);

/**
 * @brief Get local supported features.
 *
 * @param features Point to 8 bytes buffer to obtain the supported features.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_GetLocalSupportedFeatures(uint8_t features[8]);

typedef struct {
    uint8_t hciVersion;
    uint16_t hciRevision;
    uint8_t lmpVersion;
    uint16_t manufacturerName;
    uint16_t lmpSubversion;
} BtmLocalVersionInformation;

/**
 * @brief Get local version information.
 *
 * @param localVersion Point to a <b>BtmLocalVersionInformation</b> struct.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_GetLocalVersionInformation(BtmLocalVersionInformation *localVersion);

typedef struct {
    uint16_t companyID;
    uint16_t vendorDefinedCodecID;
} BtmVendorSpecificCodec;

typedef struct {
    uint8_t numberOfSupportedCodecs;
    uint8_t *supportedCodecs;
    uint8_t numberOfSupportedVendorSpecificCodecs;
    BtmVendorSpecificCodec *vendorSpecificCodecs;
} BtmLocalSupportedCodecs;

/**
 * @brief Get local supported codecs.
 *
 * The returned structure is a snapshot deep-copied under an internal lock; it is
 * safe to use after controller teardown has invalidated the cached lists, but it
 * is only valid until the next call to this function. Do not free this pointer or
 * the arrays it references.
 *
 * @param localSupportedCodes Point to a <b>BtmLocalSupportedCodecs</b> pointer. Do not free this pointer.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_GetLocalSupportedCodecs(BtmLocalSupportedCodecs **localSupportedCodes);

/**
 * @brief Get BR/EDR ACL data length.
 *
 * @param aclDataPacketLength Obtain the ACL data length.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_GetAclDataPacketLength(uint16_t *aclDataPacketLength);

/**
 * @brief Get LE ACL data length.
 *
 * @param length Obtain the ACL data length.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_GetLeAclDataPacketLength(uint16_t *length);

/**
 * LE Security
 */

#define KEY_SIZE 16

typedef struct {
    uint8_t key[KEY_SIZE];
} BtmKey;

typedef struct {
    BtmKey key;
    uint64_t rand;
    uint16_t ediv;
} BtmLeEncryptionKey;

typedef struct {
    BtAddr addr;
    BtmKey remoteIdentityResolvingKey;
    BtAddr remoteIdentityAddress;
} BtmLePairedDevice;

/**
 * @brief Set local Identity Resolving Key.
 *
 * @param key The Identity Resolving Key.
 */
void BTSTACK_API BTM_SetLocalIdentityResolvingKey(const BtmKey *key);

/**
 * @brief Set LE Paired Devices.
 *
 * @param pairedDevices The array of LE Paired Devices.
 * @param count The count of array.
 */
void BTSTACK_API BTM_SetLePairedDevices(const BtmLePairedDevice *pairedDevices, uint16_t count);

/**
 * @brief Add a LE Paired Devices.
 *
 * @param device Point to a <b>BtmLePairedDevice</b> struct.
 */
void BTSTACK_API BTM_AddLePairedDevice(const BtmLePairedDevice *device);

/**
 * @brief Remove a LE Paired Devices.
 *
 * @param addr The address of the removing device.
 */
void BTSTACK_API BTM_RemoveLePairedDevice(const BtAddr *addr);

/**
 * @brief Whether the address is a bonded LE identity programmed in the
 * resolving list. Gate for the 7.8.66 Peer_Address_Type identity forms
 * (0x02/0x03): true only when the address matches a paired block (by primary
 * address or by identity) that carries a non-zero identity and is programmed
 * in the controller resolving list.
 *
 * @param addr The address to check.
 * @return true if the address is a bond identity usable as an identity type.
 */
bool BTSTACK_API BtmIsLeBondIdentityAddress(const BtAddr *addr);

/* Remember that the identity-form (0x02/0x03) create wedges for this bond
 * and the plain form connected: the identity upgrade is bypassed for the
 * bond for the rest of the process lifetime. */
void BTSTACK_API BtmMarkLeBondPlainConnectOnly(const BtAddr *addr);

/* 7885 unit 2: true when the address matches a paired block by primary
 * address or by identity (byte compare, type-insensitive). Used by the
 * connection-complete handlers to keep bonded peers in the Filter Accept
 * List for auto reconnect.
 *
 * @param addr The address to check.
 * @return true if a bond record exists for the address (or its identity).
 */
bool BTSTACK_API BtmIsLeBondedDevice(const BtAddr *addr);

#define OWN_ADDRESS_TYPE_PUBLIC 0x00
#define OWN_ADDRESS_TYPE_RANDOM 0x01

/**
 * @brief Set local address type for LE.
 *
 * @param ownAddressType Should be <b>OWN_ADDRESS_TYPE_PUBLIC</b> or <b>OWN_ADDRESS_TYPE_RANDOM</b>.
 */
void BTSTACK_API BTM_SetOwnAddressType(uint32_t ownAddressType);

/**
 * @brief Get local address type for LE.
 *
 * @return Return <b>OWN_ADDRESS_TYPE_PUBLIC</b> or <b>OWN_ADDRESS_TYPE_RANDOM</b>.
 */
uint8_t BTM_GetOwnAddressType();

/**
 * @brief Set LE random address.
 *
 * @param addr The random address.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_SetLeRandomAddress(const BtAddr *addr);

/**
 * @brief Get LE random address.
 *
 * @param addr The random address.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_GetLeRandomAddress(BtAddr *addr);

/**
 * Power Management
 */
typedef struct {
    uint16_t maxInterval;
    uint16_t minInterval;
    uint16_t attempt;
    uint16_t timeout;
} BtmSniffParam;

/**
 * @brief Enter Sniff mode.
 *
 * @param addr The remote device address.
 * @param param The Sniff parameters.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_EnterSniffMode(const BtAddr *addr, const BtmSniffParam *param);

/**
 * @brief Exit Sniff mode.
 *
 * @param addr The remote device address.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_ExitSniffMode(const BtAddr *addr);

typedef struct {
    uint16_t maximumLatency;
    uint16_t minimumRemoteTimeout;
    uint16_t minimumLocalTimeout;
} BtmSniffSubrating;

/**
 * @brief Set Sniff Subrating.
 *
 * @param addr The remote device address.
 * @param subRating The Sniff Subrating parameters.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_SetSniffSubrating(const BtAddr *addr, const BtmSniffSubrating *subRating);

#define BTM_PM_ACTIVE_MODE 0x00
#define BTM_PM_HOLD_MODE 0x01
#define BTM_PM_SNIFF_MODE 0x02

typedef struct {
    void (*modeChange)(uint8_t status, const BtAddr *addr, uint8_t currentMode, uint16_t interval, void *context);
    void (*setSniffSubratingComplete)(uint8_t status, const BtAddr *addr, void *context);
} BtmPmCallbacks;

/**
 * @brief Register callback functions for Power Management features.
 *
 * @param callbacks Point to <b>BtmPmCallbacks</b> struct, the struct must be available before calling to
 *                  <b>BTM_DeregisterPmCallbacks</b>.
 * @param context The context for callback functions.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_RegisterPmCallbacks(const BtmPmCallbacks *callbacks, void *context);

/**
 * @brief Deregister callback functions for Power Management features.
 *
 * @param callbacks Point to <b>BtmPmCallbacks</b> struct.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_DeregisterPmCallbacks(const BtmPmCallbacks *callbacks);

/**
 * SCO
 */
typedef struct {
    BtAddr addr;
    uint32_t transmitBandwidth;
    uint32_t receiveBandwidth;
    uint16_t maxLatency;
    uint16_t voiceSetting;
    uint8_t retransmissionEffort;
    uint16_t packetType;
} BtmCreateScoConnectionParam;

/**
 * @brief Create SCO connection.
 *
 * @param param The parameters of creating a SCO connection.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_CreateScoConnection(const BtmCreateScoConnectionParam *param);

typedef struct {
    uint16_t connectionHandle;
    uint32_t transmitBandwidth;
    uint32_t receiveBandwidth;
    uint16_t maxLatency;
    uint16_t voiceSetting;
    uint8_t retransmissionEffort;
    uint16_t packetType;
} BtmModifyScoConnectionParam;

/**
 * @brief Modify SCO connection.
 *
 * @param param The parameters of modifying SCO connection.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_ModifyScoConnection(const BtmModifyScoConnectionParam *param);

typedef BtmCreateScoConnectionParam BtmAcceptScoConnectionRequestParam;

/**
 * @brief Accept a SCO connection request.
 *
 * @param param The parameters of accepting a SCO connection request.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_AcceptScoConnectionRequest(const BtmAcceptScoConnectionRequestParam *param);

typedef struct {
    BtAddr addr;
    uint8_t reason;
} BtmRejectScoConnectionRequestParam;

/**
 * @brief Reject a SCO connection request.
 *
 * @param param The parameters of rejecting a SCO connection request.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_RejectScoConnectionRequest(const BtmRejectScoConnectionRequestParam *param);

/**
 * @brief Diconnect a SCO/eSco connection request.
 *
 * @param connectionHandle The connection handle.
 * @param reason The disconnect reason for remote device.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_DisconnectScoConnection(uint16_t connectionHandle, uint8_t reason);

/**
 * @brief Get the SCO connection handle for a connected SCO link to the given address.
 *
 * @param addr The remote device address.
 * @param scoHandle Output parameter to receive the SCO handle.
 *
 * @return Returns <b>true</b> if a connected SCO/eSCO link exists for the address
 * and the handle was written; returns <b>false</b> otherwise, including when
 * the SCO module has not been initialized.
 */
bool BTSTACK_API BTM_GetConnectedScoHandle(const BtAddr *addr, uint16_t *scoHandle);

#define CODEC_CVSD 0
#define CODEC_MSBC_T1 1
#define CODEC_MSBC_T2 2

typedef struct {
    BtAddr addr;
    uint32_t transmitBandwidth;
    uint32_t receiveBandwidth;
    uint8_t codec;
    uint16_t maxLatency;
    uint16_t packetType;
    uint8_t retransmissionEffort;
} BtmCreateEscoConnectionParam;

/**
 * @brief Create eSCO connection.
 *
 * @param param The parameters of creating a eSCO connection.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_CreateEscoConnection(const BtmCreateEscoConnectionParam *param);

typedef struct {
    uint16_t connectionHandle;
    uint32_t transmitBandwidth;
    uint32_t receiveBandwidth;
    uint8_t codec;
    uint16_t maxLatency;
    uint16_t packetType;
    uint8_t retransmissionEffort;
} BtmModifyEscoConnectionParam;

/**
 * @brief Modify eSCO connection.
 *
 * @param param The parameters of modifying eSCO connection.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_ModifyEscoConnection(const BtmModifyEscoConnectionParam *param);

typedef BtmCreateEscoConnectionParam BtmAcceptEscoConnectionRequestParam;

/**
 * @brief Accept a eSCO connection request.
 *
 * @param param The parameters of accepting a eSCO connection request.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_AcceptEscoConnectionRequest(const BtmAcceptEscoConnectionRequestParam *param);

#define LINK_TYPE_SCO 0x00
#define LINK_TYPE_ESCO 0x02

typedef struct {
    uint8_t status;
    uint16_t connectionHandle;
    const BtAddr *addr;
} BtmScoConnectionCompleteParam;

typedef struct {
    uint16_t connectionHandle;
    uint8_t transmissionInterval;
    uint8_t retransmissionWindow;
    uint16_t rxPacketLength;
    uint16_t txPacketLength;
} BtmScoConnectionChangedParam;

typedef struct {
    uint8_t status;
    uint16_t connectionHandle;
    uint8_t reason;
} BtmScoDisconnectionCompleteParam;

typedef struct {
    const BtAddr *addr;
    uint8_t linkType;
} BtmScoConnectionRequestParam;

typedef struct {
    void (*scoConnectionComplete)(const BtmScoConnectionCompleteParam *param, void *context);

    void (*scoConnectionChanged)(const BtmScoConnectionChangedParam *param, void *context);

    void (*scoDisconnectionComplete)(const BtmScoDisconnectionCompleteParam *param, void *context);

    void (*scoConnectionRequest)(const BtmScoConnectionRequestParam *param, void *context);

    void (*writeVoiceSettingComplete)(uint8_t status, void *context);
} BtmScoCallbacks;

/**
 * @brief Register callback functions for SCO/eSCO features.
 *
 * @param callbacks Point to <b>BtmScoCallbacks</b> struct, the struct must be available before calling to
 *                  <b>BTM_DeregisterScoCallbacks</b>.
 * @param context The context for callback functions.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_RegisterScoCallbacks(const BtmScoCallbacks *callbacks, void *context);

/**
 * @brief Deregister callback functions for SCO/eSCO features.
 *
 * @param callbacks Point to <b>BtmScoCallbacks</b> struct.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_DeregisterScoCallbacks(const BtmScoCallbacks *callbacks);

/**
 * @brief Write voice setting.
 *
 * @param voiceSetting The value of voice setting.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_WriteVoiceSetting(uint16_t voiceSetting);

/**
 * Snoop
 */

/**
 * @brief Set snoop file output max size.
 *
 * @param maxSize The length of path.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_SetSnoopOutputMaxsize(uint16_t maxSize);

/**
 * @brief Set snoop file output path.
 *
 * @param path Point to the path string.
 * @param length The length of path.
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_SetSnoopFilePath(const char *path, uint16_t length);

/**
 * @brief Enable snoop file output.
 *
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_EnableSnoopFileOutput(bool filter);

/**
 * @brief Disable snoop file output.
 *
 * @return Returns <b>BT_SUCCESS</b> if the operation is successful; returns others if the operation fails.
 */
int BTSTACK_API BTM_DisableSnoopFileOutput();

/**
 * Log
 */
int BTSTACK_API BTM_EnableHciLogOutput(bool filter);
int BTSTACK_API BTM_DisableHciLogOutput();

/**
 * Snoop filter
 */

#define BTM_HCI_LOG_FILTER_MODULE_HFP 0x01
#define BTM_HCI_LOG_FILTER_MODULE_PBAP 0x02
#define BTM_HCI_LOG_FILTER_MODULE_MAP 0x03
#define BTM_HCI_LOG_FILTER_MODULE_RFCOMM 0x04
#define BTM_HCI_LOG_FILTER_MODULE_AVCTP 0x05
#define BTM_HCI_LOG_FILTER_MODULE_AVCTP_BROWSING 0x06
#define BTM_HCI_LOG_FILTER_MODULE_AVDTP 0x07
#define BTM_HCI_LOG_FILTER_MODULE_SPP 0x08
#define BTM_HCI_LOG_FILTER_MODULE_ATT 0x09
#define BTM_HCI_LOG_FILTER_MODULE_SM 0x0A

void BTSTACK_API BTM_AddLocalL2capPsmForLogging(uint8_t module, uint16_t psm);
void BTSTACK_API BTM_AddRemoteL2capPsmForLogging(uint8_t module, uint16_t psm, const BtAddr *remoteAddr);
void BTSTACK_API BTM_RemoveLocalL2capPsmForLogging(uint8_t module, uint16_t psm);
void BTSTACK_API BTM_RemoveRemoteL2capPsmForLogging(uint8_t module, uint16_t psm, const BtAddr *remoteAddr);

void BTSTACK_API BTM_AddLocalRfcommScnForLogging(uint8_t module, uint8_t scn);
void BTSTACK_API BTM_AddRemoteRfcommScnForLogging(uint8_t module, uint8_t scn, const BtAddr *remoteAddr);
void BTSTACK_API BTM_RemoveLocalRfcommScnChannelForLogging(uint8_t module, uint8_t scn);
void BTSTACK_API BTM_RemoveRemoteRfcommScnChannelForLogging(uint8_t module, uint8_t scn, const BtAddr *remoteAddr);

#ifdef __cplusplus
}
#endif

#endif  // BTM_H
