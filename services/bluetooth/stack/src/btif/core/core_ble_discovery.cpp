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

#include "btif/core/core_ble_discovery.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "btif/common/btif_constants.h"
#include "btif/common/btif_task_scheduler.h"
#include "btif/common/bt_log_addr.h"
#include "btif/core/core_ble_adv_cache.h"
#include "btif/core/core_ble_adv_cod.h"
#include "btif/core/core_ble_scanner.h"
#include "btif/core/core_callbacks.h"
#include "btif/core/core_device_store.h"
#include "btif/core/core_sdp_discovery.h"
#include "btif/core/core_util.h"
#include "btm/btm_le_sec.h"
#include "btm.h"
#include "gap_comm.h"
#include "hardware/bluetooth.h"
#include "log.h"
#include "securec.h"
#include "types/raw_address.h"

namespace {

constexpr uint8_t K_ADV_REPORT_IND = 0x00;
constexpr uint8_t K_ADV_REPORT_SCAN_IND = 0x02;
constexpr uint8_t K_ADV_REPORT_SCAN_RSP = 0x04;

/* Class of Device major device class bits: 0x05 = Peripheral. */
constexpr uint32_t K_COD_MAJOR_CLASS_MASK = 0x1F00U;
constexpr uint32_t K_COD_MAJOR_CLASS_PERIPHERAL = 0x0500U;
/* HID service UUID and classic HID service class UUID. */
constexpr uint16_t K_HID_SERVICE_UUID = 0x1812;
constexpr uint16_t K_HID_CLASSIC_SERVICE_UUID = 0x1124;

std::mutex g_stateMutex;
bool g_active = false;

std::mutex g_dedupMutex;
std::map<std::string, uint64_t> g_reportTimeMs;

/* Synthesized HID CoD cached until bonding. */
constexpr uint64_t K_PENDING_HID_COD_TTL_MS = 10 * 60 * 1000;
/* Capacity bound for the pending table, matching the adv cache bound. */
constexpr size_t K_PENDING_HID_COD_MAX = 32;
struct PendingHidCod {
    uint32_t cod = 0;
    uint64_t timeMs = 0;
};
std::mutex g_pendingHidCodMutex;
std::map<std::string, PendingHidCod> g_pendingHidCod;

std::string RawAddressKey(const RawAddress &address)
{
    return std::string(reinterpret_cast<const char *>(address.address), RawAddress::kLength);
}

uint64_t SteadyNowMs()
{
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

void RememberPendingHidCod(const RawAddress &address, uint32_t cod)
{
    const uint64_t now = SteadyNowMs();
    const std::string key = RawAddressKey(address);
    std::lock_guard<std::mutex> lock(g_pendingHidCodMutex);
    for (auto iter = g_pendingHidCod.begin(); iter != g_pendingHidCod.end();) {
        if (now - iter->second.timeMs > K_PENDING_HID_COD_TTL_MS) {
            iter = g_pendingHidCod.erase(iter);
        } else {
            ++iter;
        }
    }
    if (g_pendingHidCod.find(key) == g_pendingHidCod.end() && g_pendingHidCod.size() >= K_PENDING_HID_COD_MAX) {
        /* Evict the oldest entry so fresh addresses cannot grow the table without bound. */
        auto oldest = g_pendingHidCod.begin();
        for (auto iter = g_pendingHidCod.begin(); iter != g_pendingHidCod.end(); ++iter) {
            if (iter->second.timeMs < oldest->second.timeMs) {
                oldest = iter;
            }
        }
        g_pendingHidCod.erase(oldest);
    }
    g_pendingHidCod[key] = {cod, now};
}

bool TakePendingHidCod(const RawAddress &address, uint32_t &cod)
{
    const uint64_t now = SteadyNowMs();
    std::lock_guard<std::mutex> lock(g_pendingHidCodMutex);
    auto iter = g_pendingHidCod.find(RawAddressKey(address));
    if (iter == g_pendingHidCod.end()) {
        return false;
    }
    if (now - iter->second.timeMs > K_PENDING_HID_COD_TTL_MS) {
        /* An expired entry must not be written into the device record. */
        g_pendingHidCod.erase(iter);
        return false;
    }
    cod = iter->second.cod;
    g_pendingHidCod.erase(iter);
    return true;
}

void ErasePendingHidCod(const RawAddress &address)
{
    std::lock_guard<std::mutex> lock(g_pendingHidCodMutex);
    g_pendingHidCod.erase(RawAddressKey(address));
}

/* Extract the complete or shortened local name from an AD payload. */
std::string FindAdLocalName(const uint8_t *data, uint8_t length)
{
    size_t offset = 0;
    while (offset < length) {
        uint8_t fieldLength = data[offset];
        if (fieldLength == 0) {
            break;
        }
        if (offset + static_cast<size_t>(fieldLength) + 1 > length) {
            break;
        }
        uint8_t type = data[offset + 1];
        if ((type == bluetooth::btif::kEirTypeCompleteLocalName ||
             type == bluetooth::btif::kEirTypeShortenedLocalName) &&
            fieldLength > 1) {
            return std::string(reinterpret_cast<const char *>(data + offset + 1) + 1, fieldLength - 1);
        }
        offset += static_cast<size_t>(fieldLength) + 1;
    }
    return {};
}

/* Report synthesized HID CoD and HOGP/HID UUIDs once bonded. */
void SeedBondedHidServiceUuids(const BtAddr *address, uint32_t cod)
{
    if (address == nullptr || cod == 0) {
        return;
    }
    BtAddr paired = *address;
    BtAddr converted = {};
    if (BTM_ConvertToPairedAddress(address, &converted) == BT_SUCCESS) {
        paired = converted;
    }
    RawAddress pairedRaw = CoreUtil::ToRawAddress(paired);
    if (!BtmIsLeBondedDevice(&paired)) {
        /* Keep in memory until bonded; pair-complete then publishes UUIDs. */
        RememberPendingHidCod(pairedRaw, cod);
        HILOGI("seed defer until bonded addr=%{public}s cod=0x%{public}x",
            BtLogAnonAddr(pairedRaw.ToString()).c_str(), cod);
        return;
    }
    ErasePendingHidCod(pairedRaw);
    ::CoreDeviceStore::CacheRemoteClass(pairedRaw, cod);
    std::vector<bluetooth::Uuid> uuids = {
        bluetooth::Uuid::From16Bit(K_HID_SERVICE_UUID), bluetooth::Uuid::From16Bit(K_HID_CLASSIC_SERVICE_UUID)};
    bool changed = ::CoreSdpDiscovery::CacheRemoteUuids(pairedRaw, uuids);
    if (changed) {
        ::CoreSdpDiscovery::ReportRemoteUuids(pairedRaw, uuids);
    }
}

bool IsHidPeripheralClass(uint32_t cod)
{
    return (cod & K_COD_MAJOR_CLASS_MASK) == K_COD_MAJOR_CLASS_PERIPHERAL;
}

/* Per-address report suppression inside the discovery dedup window. */
bool DedupWindowAllows(const BtAddr *address)
{
    /* The address type is part of the identity: a public and a random device
     * may share the same 6 octets. */
    std::string key(reinterpret_cast<const char *>(address->addr), RawAddress::kLength);
    key.push_back(static_cast<char>(address->type));
    const auto nowPoint = std::chrono::steady_clock::now().time_since_epoch();
    const uint64_t now =
        static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(nowPoint).count());
    std::lock_guard<std::mutex> lock(g_dedupMutex);
    auto iter = g_reportTimeMs.find(key);
    if (iter != g_reportTimeMs.end() && now - iter->second < bluetooth::btif::kBleDiscoveryDedupMs) {
        return false;
    }
    g_reportTimeMs[key] = now;
    return true;
}

struct BleFoundEvent {
    RawAddress address{};
    bt_bdname_t name = {};
    size_t nameLength = 0;
    uint32_t classOfDevice = 0;
    bool hasClassOfDevice = false;
    bt_device_type_t deviceType = BT_DEVICE_DEVTYPE_BLE;
    int8_t rssi = 0;
};

/* Assemble the device-found property set on the callback lane; the property
 * values point into the posted event copy, which outlives the callback. */
void DispatchDeviceFound(std::shared_ptr<BleFoundEvent> event)
{
    if (event == nullptr || !CoreCallbackRegistry::HasDeviceFound()) {
        return;
    }
    std::array<bt_property_t, bluetooth::btif::kDevicePropertyMax> properties = {};
    int count = 0;
    auto appendProperty = [&properties, &count](bt_property_type_t type, int len, void *val) {
        if (count >= static_cast<int>(properties.size())) {
            return;
        }
        properties[count].type = type;
        properties[count].len = len;
        properties[count].val = val;
        count++;
    };
    appendProperty(BT_PROPERTY_BDADDR, static_cast<int>(sizeof(event->address)), &event->address);
    if (event->nameLength > 0) {
        appendProperty(BT_PROPERTY_BDNAME, static_cast<int>(event->nameLength), &event->name);
    }
    if (event->hasClassOfDevice) {
        appendProperty(BT_PROPERTY_CLASS_OF_DEVICE, static_cast<int>(sizeof(event->classOfDevice)),
            &event->classOfDevice);
    }
    appendProperty(BT_PROPERTY_TYPE_OF_DEVICE, static_cast<int>(sizeof(event->deviceType)), &event->deviceType);
    appendProperty(BT_PROPERTY_REMOTE_RSSI, static_cast<int>(sizeof(event->rssi)), &event->rssi);
    CoreCallbackRegistry::NotifyDeviceFound(count, properties.data());
}

void PostDeviceFound(const BtAddr &address, const std::string &name, int8_t rssi, uint32_t cod)
{
    auto event = std::make_shared<BleFoundEvent>();
    event->address = CoreUtil::ToRawAddress(address);
    event->nameLength = std::min(name.size(), sizeof(event->name.name));
    if (memcpy_s(event->name.name, sizeof(event->name.name), name.data(), event->nameLength) != EOK) {
        HILOGE("copy ble device name to device found event failed");
        return;
    }
    event->classOfDevice = cod;
    event->hasClassOfDevice = (cod != 0);
    event->rssi = rssi;
    if (!bluetooth::btif::TaskScheduler::Post(
        bluetooth::btif::BtifTaskLane::CALLBACK, [event]() { DispatchDeviceFound(event); })) {
        HILOGW("drop ble discovery report: callback lane unavailable");
    }
}

} // namespace

bool CoreBleDiscovery::PublishBondedHidUuids(const RawAddress &address)
{
    uint32_t cod = 0;
    bool hasCod = ::CoreDeviceStore::GetRemoteClass(address, cod);
    if (!hasCod && TakePendingHidCod(address, cod)) {
        hasCod = true;
        ::CoreDeviceStore::CacheRemoteClass(address, cod);
    }
    if (!hasCod || !IsHidPeripheralClass(cod)) {
        return false;
    }
    std::vector<bluetooth::Uuid> uuids = {
        bluetooth::Uuid::From16Bit(K_HID_SERVICE_UUID), bluetooth::Uuid::From16Bit(K_HID_CLASSIC_SERVICE_UUID)};
    bool changed = ::CoreSdpDiscovery::CacheRemoteUuids(address, uuids);
    if (changed) {
        ::CoreSdpDiscovery::ReportRemoteUuids(address, uuids);
    }
    HILOGI("bonded hid seed addr=%{public}s cod=0x%{public}x changed=%{public}d",
        BtLogAnonAddr(address.ToString()).c_str(), cod, changed ? 1 : 0);
    return true;
}

void CoreBleDiscovery::Start()
{
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        if (g_active) {
            return;
        }
        g_active = true;
    }
    BtifSetBleDiscoveryParam(GAP_SCAN_INTERVAL_RANGE_MAX,
        static_cast<uint16_t>(GAP_SCAN_INTERVAL_RANGE_MAX / bluetooth::btif::kScanDutyDenominator));
    BtifSetBleScanCallerActive(BtifBleScanCaller::DISCOVERY, true);
}

void CoreBleDiscovery::Cancel()
{
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        if (!g_active) {
            return;
        }
        g_active = false;
    }
    {
        std::lock_guard<std::mutex> lock(g_dedupMutex);
        g_reportTimeMs.clear();
    }
    CoreAdvCacheReset();
    BtifSetBleScanCallerActive(BtifBleScanCaller::DISCOVERY, false);
}

bool CoreBleDiscovery::IsActive()
{
    std::lock_guard<std::mutex> lock(g_stateMutex);
    return g_active;
}

void CoreBleDiscovery::HandleScanReport(
    uint8_t advType, const BtAddr *address, int8_t rssi, const uint8_t *advData, uint16_t advLen)
{
    if (address == nullptr || !IsActive()) {
        return;
    }
    /* Merge scannable ADV with its SCAN_RSP before parsing: HID peripherals
     * often split Appearance/0x1812 (ADV) and Local Name (SCAN_RSP). */
    const uint8_t *data = advData;
    uint16_t len = advLen;
    std::vector<uint8_t> merged;
    if (advType == K_ADV_REPORT_IND || advType == K_ADV_REPORT_SCAN_IND || advType == K_ADV_REPORT_SCAN_RSP) {
        const bool isScanRsp = (advType == K_ADV_REPORT_SCAN_RSP);
        if (CoreAdvCachePush(address->addr, address->type, isScanRsp, advData, static_cast<uint8_t>(advLen), merged)
            != CORE_ADV_CACHE_READY) {
            return;
        }
        if (!merged.empty()) {
            data = merged.data();
            len = static_cast<uint16_t>(merged.size());
        }
    }
    std::string name;
    if (data != nullptr && len > 0) {
        name = FindAdLocalName(data, static_cast<uint8_t>(len));
    }
    /* Persist before the display gate: a throttled report must still seed the
     * record, else the paired list renders address-only after every BT restart. */
    if (!name.empty()) {
        ::CoreDeviceStore::RememberName(
            CoreUtil::ToRawAddress(*address), reinterpret_cast<const uint8_t *>(name.data()), name.size());
    }
    const uint32_t cod = SynthesizeHidCod(data, static_cast<uint8_t>(len));
    SeedBondedHidServiceUuids(address, cod);
    if (name.empty() || !DedupWindowAllows(address)) {
        return;
    }
    PostDeviceFound(*address, name, rssi, cod);
}
