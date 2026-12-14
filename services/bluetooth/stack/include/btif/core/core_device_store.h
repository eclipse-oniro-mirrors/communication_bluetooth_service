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

#ifndef BTIF_CORE_CORE_DEVICE_STORE_H
#define BTIF_CORE_CORE_DEVICE_STORE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "types/raw_address.h"

namespace bluetooth {
namespace btif {

constexpr size_t BTIF_DEVICE_ADDRESS_SIZE = 6;
constexpr size_t BTIF_DEVICE_LINK_KEY_SIZE = 16;
constexpr size_t BTIF_DEVICE_UUID_SIZE = 16;
constexpr size_t BTIF_DEVICE_MAX_RECORDS = 128;
constexpr size_t BTIF_DEVICE_MAX_UUIDS = 32;
constexpr size_t BTIF_DEVICE_MAX_NAME = 248;

struct DeviceStoreRecord {
    std::array<uint8_t, BTIF_DEVICE_ADDRESS_SIZE> address = {};
    bool paired = false;
    bool hasBond = false;
    uint8_t keyType = 0;
    std::array<uint8_t, BTIF_DEVICE_LINK_KEY_SIZE> linkKey = {};
    std::string name;
    std::vector<std::array<uint8_t, BTIF_DEVICE_UUID_SIZE>> uuids;
    uint8_t transport = 0;
    uint8_t addressType = 0;
    /* LE identity material (format v3): without it an RPA-rotating peer becomes a
     * stranger after reboot and no resolving-list/FAL path can recognise it. */
    bool hasIdentity = false;
    std::array<uint8_t, BTIF_DEVICE_LINK_KEY_SIZE> irk = {};
    std::array<uint8_t, BTIF_DEVICE_ADDRESS_SIZE> identityAddr = {};
    uint8_t identityAddrType = 0;
    /* LE encryption parameters (format v4): rand/ediv of the distributed peer
     * LTK. Without them the encryption-key answer on reconnect cannot carry
     * the identifiers the controller asks for. */
    bool hasEncParams = false;
    uint16_t ediv = 0;
    uint64_t rand = 0;
    /* Synthesized class of device (format v5): captured from advertising
     * evidence while bonded, so the paired list can render the device icon
     * and type at boot before any fresh discovery has run. */
    bool hasCod = false;
    uint32_t cod = 0;
    /* PnP ID (format v6): vendor/product from the peer's Device ID record
     * (BR/EDR SDP) or DIS PnP characteristic (LE). Identifies the model, so
     * two units of the same model share it; Version is kept for diagnostics,
     * not for matching. The DIS serial number (0x2A25) is deliberately not
     * used as a key: no other stack does, and many HID devices omit it. */
    bool hasPnp = false;
    uint16_t pnpVendor = 0;
    uint16_t pnpProduct = 0;
    uint16_t pnpVersion = 0;
    /* Bond-completion order (tail block, second flags byte 0x02): the FAL
     * replay feeds most-recently-bonded first so a capacity overflow drops
     * the oldest bond, never the live one (connection-counter shape).
     * Zero = never bonded on this build. */
    uint32_t bondedSeq = 0;
    /* Authenticated (MITM protected) LTK flag (tail flags byte 0x04, no payload):
     * old files lack the bit and decode as unauthenticated, matching the
     * historical hard-coded key type. Drives the encryption-key answer type. */
    bool authenticated = false;
};

enum class NameUpdatePolicy : uint8_t {
    kPreserve,
    kUpdateIfNonEmpty,
};

} // namespace btif
} // namespace bluetooth

// Runtime device name view.


using bluetooth::btif::DeviceStoreRecord;
using bluetooth::btif::NameUpdatePolicy;
using bluetooth::btif::BTIF_DEVICE_ADDRESS_SIZE;

class CoreDeviceStore final {
public:
    struct State;

    CoreDeviceStore();
    ~CoreDeviceStore();
    static CoreDeviceStore &GetInstance();
    State &GetState();

    static void Load();
    static std::vector<DeviceStoreRecord> Snapshot();
    static bool Replace(const std::vector<DeviceStoreRecord> &records,
        NameUpdatePolicy namePolicy = NameUpdatePolicy::kPreserve);
    static bool Update(const std::function<void(std::vector<DeviceStoreRecord> &)> &updater,
        NameUpdatePolicy namePolicy = NameUpdatePolicy::kPreserve);
    static void Remove(const std::array<uint8_t, BTIF_DEVICE_ADDRESS_SIZE> &address);
    static void RememberName(const RawAddress &address, const uint8_t *name, size_t length);
    static bool GetName(const RawAddress &address, std::string &name);
    static void ForgetName(const RawAddress &address);
    /* Record a synthesized class of device for the device keyed by address.
     * Narrow, UUID-cache style write: only the cod field of one record
     * changes; the record is created bare when unknown, mirroring how the
     * UUID cache persists evidence-only entries. No-op when the stored value
     * is already identical. */
    static void CacheRemoteClass(const RawAddress &address, uint32_t cod);
    /* Point lookup for the front gate of CacheRemoteClass: a single locked
     * record read instead of a full-table Snapshot() copy on the broadcast
     * hot path. False when the record or its cod field is absent. */
    static bool GetRemoteClass(const RawAddress &address, uint32_t &cod);
    /* Bonds whose PnP vendor/product match and whose effective transport
     * (derived from the identity block: IRK present = LE, link-key only =
     * BR/EDR) equals leBond. The transport byte of pre-existing records is
     * not trusted, so it is not compared. */
    static std::vector<DeviceStoreRecord> FindByPnp(uint16_t vendor, uint16_t product, bool leBond);

private:
    CoreDeviceStore(const CoreDeviceStore &) = delete;
    CoreDeviceStore &operator=(const CoreDeviceStore &) = delete;
    std::unique_ptr<State> state_;
};

#endif // BTIF_CORE_CORE_DEVICE_STORE_H
