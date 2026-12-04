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

#ifndef BTIF_PROFILES_GATT_GATT_COMMON_H
#define BTIF_PROFILES_GATT_GATT_COMMON_H

#include <cstddef>
#include <cstdint>

#include "btstack.h"
#include "hardware/bluetooth.h"
#include "types/ble_address_with_type.h"
#include "types/raw_address.h"

/* Shared GATT glue contract: LE peer address resolution, preferred LE
 * connection parameters and the ATT/GATT constants both client and server
 * glue rely on. Restored from the pre-restructure gatt layer so the profile
 * glue keeps the same decision points while the stack API is being wired. */

/* MSB bits that mark an LE Random address (Core Spec Vol 6 Part B 1.3). */
constexpr uint8_t LE_RANDOM_ADDR_MASK = 0xC0;

enum class GattAddrTypeSource : uint8_t {
    STORAGE = 0,
    FALLBACK = 1,
};

const char *GattAddrTypeSourceToStr(GattAddrTypeSource source);

/* Fill `addr` from `bdAddr` and resolve LE Peer_Address_Type: the persisted
 * record first, then the address MSB fallback. Returns false on address copy
 * failure. */
bool GattMakeBtAddr(const RawAddress &bdAddr, BtAddr &addr, GattAddrTypeSource *typeSource = nullptr);

/* Persisted remote address type: the storage backend behind the STORAGE arm
 * above. The symbol is exported for the upper layers; the declaration lives
 * here until the storage interface header is restored. Implemented by
 * btif/common/btif_storage_adapter.cpp (the peer address type registry,
 * self-populated at LE connect complete). */
extern "C" bt_status_t btif_storage_get_remote_addr_type(
    const RawAddress *remoteBdAddr, uint8_t *pRemoteAddrType);
extern "C" void btif_storage_set_remote_addr_type(
    const RawAddress &remoteBdAddr, tBLE_ADDR_TYPE remoteAddrType);
extern "C" void BtifStorageClearRemoteAddrType(void);
/* Per-entry erase for the unbond path: the registry must not outlive the
 * bond it was populated from. */
extern "C" void BtifStorageEraseRemoteAddrType(const RawAddress &remoteBdAddr);
extern "C" bool btif_get_address_type(const RawAddress &remoteBdAddr, tBLE_ADDR_TYPE *pRemoteAddrType);

/* Maximum attribute value length this stack hands to the service layer.
 * Same name/value as the legacy igatt_api.h macro (600); the #ifndef guard
 * keeps the two headers co-includable. */
#ifndef GATT_MAX_ATTR_LEN
#define GATT_MAX_ATTR_LEN 600
#endif

/* ----- GAP LeSetPhy allPhys flag (kept here; gap_le_if_constants not extended) ----- */
constexpr uint8_t GAP_LE_ALL_PHY_USE_REQUESTED = 0x00;

/* ----- Preferred LE connection parameters for GATT-initiated Connect -----
 *
 * Core Spec (Vol 6 Part B / HCI LE Create Connection) defines the *legal range*:
 *   connInterval:        0x0006 .. 0x0C80  (7.5 ms .. 4 s, unit 1.25 ms)
 *   supervisionTimeout:  0x000A .. 0x0C80  (100 ms .. 32 s, unit 10 ms)
 *   and latency / timeout consistency rules.
 *
 * It does *not* mandate a single default for GATT Client or Server Connect.
 * The values below are this stack's preferred Host parameters for a responsive
 * LE link (min interval = spec minimum 7.5 ms, max = 15 ms, timeout = spec
 * max). Client and Server share them so both glue paths stay aligned.
 *
 * Do not confuse with HCI C macros LE_CONN_INTERVAL_* in hci_cmd_le_controller*.c
 * (there MAX is the legal-range ceiling 0x0C80, not this preferred 0x000C).
 */
constexpr uint16_t LE_CONN_INTERVAL_MIN = 0x0006;
constexpr uint16_t LE_CONN_INTERVAL_MAX = 0x000C;
constexpr uint16_t LE_CONN_LATENCY_DEFAULT = 0x0000;
constexpr uint16_t LE_CONN_SUPERVISION_TIMEOUT = 0x0C80;

/* ----- ATT PDU / UUID field sizes and MTU conventions ----- */
constexpr size_t ATT_UUID16_LEN = 2;
constexpr size_t ATT_UUID128_LEN = 16;
constexpr size_t ATT_GROUP_ENTRY_HEADER_LEN = 4;
constexpr size_t ATT_TYPE_ENTRY_HEADER_LEN = 2;
constexpr size_t ATT_CHAR_DECL_HEADER_LEN = 3;

constexpr uint16_t GATT_DEFAULT_MTU = 23;
constexpr uint16_t GATT_MAX_LE_MTU = 517;
constexpr uint16_t GATT_DEFAULT_PAYLOAD = GATT_DEFAULT_MTU - 1;
/* The plain GATT_INVALID_HANDLE / GATT_WRITE_* names belong to the
 * stack_interface boundary header (GattStatus code 0x01 / write-type enum);
 * local names are prefixed to keep both includable in one TU. */
constexpr uint16_t GATT_INVALID_HANDLE_VALUE = 0xFFFF;
constexpr uint16_t GATT_MIN_HANDLE = 0x0001;
constexpr uint16_t GATT_MAX_HANDLE = 0xFFFF;

/* HAL / stack writeType values for GattClient WriteCharacteristic. */
constexpr int GATT_WRITE_TYPE_NO_RSP = 0x01;
constexpr int GATT_WRITE_TYPE_WITH_RSP = 0x02;

/* ATT write request headers: opcode+handle, plus offset on Prepare Write
 * (Core v6.0 Vol 3 Part F §3.4.5,1, §3.4.6,1). */
constexpr uint16_t ATT_WRITE_REQUEST_HEADER_LEN = 3;
constexpr uint16_t ATT_PREPARE_WRITE_HEADER_LEN = 5;

/* Service Changed indication value: [start handle, end handle], 2 x 16 bit
 * (Core Spec Vol 3 Part G 7.1). */
constexpr size_t SERVICE_CHANGED_VALUE_LEN = 4;

/* Client BR/EDR Connect path defaults (Server LE-only Connect does not use). */
constexpr uint16_t GATT_BREDR_DEFAULT_MTU = 48;
constexpr uint16_t BREDR_FLUSH_TIMEOUT = 0xFFFF;

#endif // BTIF_PROFILES_GATT_GATT_COMMON_H
