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

#include "btif/core/core_device_store.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "btif/common/btif_constants.h"
#include "btif/common/bt_log_addr.h"
#include "gap_if.h"
#include "log.h"
#include "securec.h"

namespace bluetooth {
namespace btif {
namespace {

constexpr char DEVICE_STORE_MAGIC[4] = {'B', 'T', 'D', 'S'};
constexpr uint8_t DEVICE_STORE_VERSION_V1 = 1;
constexpr uint8_t DEVICE_STORE_VERSION_V2 = 2;
constexpr uint8_t DEVICE_STORE_VERSION_V3 = 3;
constexpr uint8_t DEVICE_STORE_VERSION_V4 = 4;
constexpr uint8_t DEVICE_STORE_VERSION_V5 = 5;
/* v3 adds the identity block, v4 the LE encryption parameters, v5 the
 * synthesized class of device, v6 the PnP ID; each new block is gated by
 * the version byte and its own flag. Older files decode unchanged. */
constexpr uint8_t DEVICE_STORE_VERSION_V6 = 6;
constexpr uint8_t DEVICE_STORE_VERSION = DEVICE_STORE_VERSION_V6;
constexpr size_t DEVICE_STORE_HEADER_SIZE = 4 + 1 + 2;
constexpr uint8_t FLAG_PAIRED = 0x01;
constexpr uint8_t FLAG_BOND = 0x02;
constexpr uint8_t FLAG_NAME = 0x04;
constexpr uint8_t FLAG_UUIDS = 0x08;
constexpr uint8_t FLAG_IDENTITY = 0x10;
constexpr uint8_t FLAG_ENC_PARAMS = 0x20;
constexpr uint8_t FLAG_COD = 0x40;
/* v6 tail: a second flags byte precedes the PnP block at the record tail so
 * v5 and older files keep their fixed layout. */
constexpr uint8_t FLAG_PNP = 0x01;
constexpr uint8_t FLAG_BONDED_SEQ = 0x02;
/* Bit-only flag, no payload bytes: older readers ignore the bit and keep the
 * zero default, so the record layout stays v6-compatible. */
constexpr uint8_t FLAG_AUTHENTICATED = 0x04;

}  // namespace
}  // namespace btif
}  // namespace bluetooth

struct StoreState {
    std::mutex mutex;
    std::map<std::string, bluetooth::btif::DeviceStoreRecord> records;
    /* In-memory recency per record for store eviction order. */
    std::map<std::string, uint64_t> recordSeqs;
    uint64_t nextRecordSeq = 0;
    bool loaded = false;
};

struct CoreDeviceStore::State {
    StoreState store;
    std::mutex remoteNameMutex;
    std::map<std::string, std::string> remoteNames;
    bool remoteNamesLoaded = false;
};

CoreDeviceStore::CoreDeviceStore() : state_(std::make_unique<State>())
{
}

CoreDeviceStore::~CoreDeviceStore() = default;

CoreDeviceStore &::CoreDeviceStore::GetInstance()
{
    static CoreDeviceStore instance;
    return instance;
}

CoreDeviceStore::State &CoreDeviceStore::GetState()
{
    return *state_;
}

namespace bluetooth {
namespace btif {
namespace {

std::string AddressKey(const std::array<uint8_t, BTIF_DEVICE_ADDRESS_SIZE> &address)
{
    return std::string(reinterpret_cast<const char *>(address.data()), address.size());
}

bool ReadAll(const char *path, std::vector<uint8_t> &data)
{
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return false;
    }
    data.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return true;
}

void SyncPath(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd >= 0) {
        (void)fsync(fd);
        close(fd);
    }

    std::string dir(path);
    size_t separator = dir.find_last_of('/');
    if (separator != std::string::npos) {
        dir.resize(separator);
        int dirFd = open(dir.c_str(), O_RDONLY);
        if (dirFd >= 0) {
            (void)fsync(dirFd);
            close(dirFd);
        }
    }
}

void Put16(std::vector<uint8_t> &data, uint16_t value)
{
    data.push_back(static_cast<uint8_t>(value & bluetooth::btif::kByteMask));
    data.push_back(static_cast<uint8_t>((value >> bluetooth::btif::kBitsPerByte) & bluetooth::btif::kByteMask));
}

uint16_t Get16(const std::vector<uint8_t> &data, size_t offset)
{
    return static_cast<uint16_t>(data[offset]) |
           (static_cast<uint16_t>(data[offset + 1]) << bluetooth::btif::kBitsPerByte);
}

constexpr size_t K_UINT8_SIZE = sizeof(uint8_t);
constexpr size_t K_UINT16_SIZE = sizeof(uint16_t);
constexpr size_t K_UINT64_SIZE = sizeof(uint64_t);
/* The v6 tail PnP ID carries vendor, product and version. */
constexpr size_t PNP_ID_FIELD_COUNT = 3;

void Put32(std::vector<uint8_t> &data, uint32_t value)
{
    for (size_t index = 0; index < kUint32Size; index++) {
        data.push_back(static_cast<uint8_t>((value >> (index * bluetooth::btif::kBitsPerByte)) &
            bluetooth::btif::kByteMask));
    }
}

uint32_t Get32(const std::vector<uint8_t> &data, size_t offset)
{
    uint32_t value = 0;
    for (size_t index = 0; index < kUint32Size; index++) {
        value |= static_cast<uint32_t>(data[offset + index]) << (index * bluetooth::btif::kBitsPerByte);
    }
    return value;
}

void Put64(std::vector<uint8_t> &data, uint64_t value)
{
    for (size_t index = 0; index < K_UINT64_SIZE; index++) {
        data.push_back(static_cast<uint8_t>((value >> (index * bluetooth::btif::kBitsPerByte)) &
            bluetooth::btif::kByteMask));
    }
}

uint64_t Get64(const std::vector<uint8_t> &data, size_t offset)
{
    uint64_t value = 0;
    for (size_t index = 0; index < K_UINT64_SIZE; index++) {
        value |= static_cast<uint64_t>(data[offset + index]) << (index * bluetooth::btif::kBitsPerByte);
    }
    return value;
}

uint8_t BuildRecordFlags(const DeviceStoreRecord &record)
{
    uint8_t flags = 0;
    if (record.paired) {
        flags |= FLAG_PAIRED;
    }
    if (record.hasBond) {
        flags |= FLAG_BOND;
    }
    if (!record.name.empty()) {
        flags |= FLAG_NAME;
    }
    if (!record.uuids.empty()) {
        flags |= FLAG_UUIDS;
    }
    if (record.hasIdentity) {
        flags |= FLAG_IDENTITY;
    }
    if (record.hasEncParams) {
        flags |= FLAG_ENC_PARAMS;
    }
    if (record.hasCod) {
        flags |= FLAG_COD;
    }
    return flags;
}

void EncodeRecordHeader(const DeviceStoreRecord &record, uint8_t flags, std::vector<uint8_t> &data)
{
    data.insert(data.end(), record.address.begin(), record.address.end());
    data.push_back(flags);
    data.push_back(record.transport);
    data.push_back(record.addressType);
    data.push_back(record.keyType);
    if (record.hasBond) {
        data.insert(data.end(), record.linkKey.begin(), record.linkKey.end());
    }
    if (record.hasEncParams) {
        Put16(data, record.ediv);
        Put64(data, record.rand);
    }
    if (record.hasCod) {
        Put32(data, record.cod);
    }
    if (record.hasIdentity) {
        data.insert(data.end(), record.irk.begin(), record.irk.end());
        data.insert(data.end(), record.identityAddr.begin(), record.identityAddr.end());
        data.push_back(record.identityAddrType);
    }
}

void EncodeRecordNameAndUuids(const DeviceStoreRecord &record, std::vector<uint8_t> &data)
{
    if (!record.name.empty()) {
        uint8_t nameLength = static_cast<uint8_t>(std::min(record.name.size(), BTIF_DEVICE_MAX_NAME));
        data.push_back(nameLength);
        data.insert(data.end(), record.name.begin(), record.name.begin() + nameLength);
    }

    uint8_t uuidCount = static_cast<uint8_t>(std::min(record.uuids.size(), BTIF_DEVICE_MAX_UUIDS));
    data.push_back(uuidCount);
    for (size_t index = 0; index < uuidCount; index++) {
        data.insert(data.end(), record.uuids[index].begin(), record.uuids[index].end());
    }
}

void EncodeRecordTail(const DeviceStoreRecord &record, std::vector<uint8_t> &data)
{
    uint8_t flags2 = 0;
    if (record.hasPnp) {
        flags2 |= FLAG_PNP;
    }
    if (record.bondedSeq != 0) {
        flags2 |= FLAG_BONDED_SEQ;
    }
    if (record.authenticated) {
        flags2 |= FLAG_AUTHENTICATED;
    }
    data.push_back(flags2);
    if (record.hasPnp) {
        Put16(data, record.pnpVendor);
        Put16(data, record.pnpProduct);
        Put16(data, record.pnpVersion);
    }
    if (record.bondedSeq != 0) {
        Put32(data, record.bondedSeq);
    }
}

void EncodeRecord(const DeviceStoreRecord &record, std::vector<uint8_t> &data)
{
    EncodeRecordHeader(record, BuildRecordFlags(record), data);
    EncodeRecordNameAndUuids(record, data);
    EncodeRecordTail(record, data);
}

std::vector<uint8_t> Encode(const std::vector<DeviceStoreRecord> &records)
{
    std::vector<uint8_t> data;
    data.insert(data.end(), DEVICE_STORE_MAGIC, DEVICE_STORE_MAGIC + sizeof(DEVICE_STORE_MAGIC));
    data.push_back(DEVICE_STORE_VERSION);
    Put16(data, static_cast<uint16_t>(records.size()));

    for (const auto &record : records) {
        EncodeRecord(record, data);
    }
    return data;
}

/* v4 encryption parameters (ediv/rand); on encode they are written
 * immediately after the link key and before the identity block, so they
 * are decoded here in the same position. Older files carry neither flag
 * nor bytes and keep the zero-initialised defaults. */
bool DecodeEncParams(const std::vector<uint8_t> &data, size_t &offset, DeviceStoreRecord &record)
{
    if (offset + K_UINT16_SIZE + K_UINT64_SIZE > data.size()) {
        return false;
    }
    record.ediv = Get16(data, offset);
    offset += K_UINT16_SIZE;
    record.rand = Get64(data, offset);
    offset += K_UINT64_SIZE;
    record.hasEncParams = true;
    return true;
}

/* v5 synthesized class of device; on encode it is written after the
 * encryption parameters and before the identity block, so it is decoded
 * in the same position below. Older files carry neither flag nor bytes. */
bool DecodeCod(const std::vector<uint8_t> &data, size_t &offset, DeviceStoreRecord &record)
{
    if (offset + kUint32Size > data.size()) {
        return false;
    }
    record.cod = Get32(data, offset);
    offset += kUint32Size;
    record.hasCod = true;
    return true;
}

/* v3 identity block; v2 and older records simply carry no identity. */
bool DecodeIdentity(const std::vector<uint8_t> &data, size_t &offset, DeviceStoreRecord &record)
{
    if (offset + BTIF_DEVICE_LINK_KEY_SIZE + BTIF_DEVICE_ADDRESS_SIZE + K_UINT8_SIZE > data.size()) {
        return false;
    }
    if (memcpy_s(record.irk.data(), record.irk.size(), data.data() + offset, BTIF_DEVICE_LINK_KEY_SIZE) != EOK) {
        return false;
    }
    offset += BTIF_DEVICE_LINK_KEY_SIZE;
    if (memcpy_s(record.identityAddr.data(), record.identityAddr.size(), data.data() + offset,
        BTIF_DEVICE_ADDRESS_SIZE) != EOK) {
        return false;
    }
    offset += BTIF_DEVICE_ADDRESS_SIZE;
    record.identityAddrType = data[offset++];
    record.hasIdentity = true;
    return true;
}

bool DecodeRecordHeader(
    const std::vector<uint8_t> &data, size_t &offset, uint8_t version, uint8_t &flags, DeviceStoreRecord &record)
{
    if (offset + BTIF_DEVICE_ADDRESS_SIZE + bluetooth::btif::kUint32Size > data.size()) {
        return false;
    }
    if (memcpy_s(record.address.data(), record.address.size(), data.data() + offset, BTIF_DEVICE_ADDRESS_SIZE) != EOK) {
        return false;
    }
    offset += BTIF_DEVICE_ADDRESS_SIZE;
    flags = data[offset++];
    record.paired = (flags & FLAG_PAIRED) != 0;
    record.hasBond = (flags & FLAG_BOND) != 0;
    record.transport = data[offset++];
    record.addressType = data[offset++];
    record.keyType = data[offset++];
    if (record.hasBond) {
        if (offset + BTIF_DEVICE_LINK_KEY_SIZE > data.size()) {
            return false;
        }
        if (memcpy_s(record.linkKey.data(), record.linkKey.size(), data.data() + offset, BTIF_DEVICE_LINK_KEY_SIZE) !=
            EOK) {
            return false;
        }
        offset += BTIF_DEVICE_LINK_KEY_SIZE;
    }
    if (version >= DEVICE_STORE_VERSION_V4 && (flags & FLAG_ENC_PARAMS) != 0 &&
        !DecodeEncParams(data, offset, record)) {
        return false;
    }
    if (version >= DEVICE_STORE_VERSION_V5 && (flags & FLAG_COD) != 0 && !DecodeCod(data, offset, record)) {
        return false;
    }
    if (version >= DEVICE_STORE_VERSION_V3 && (flags & FLAG_IDENTITY) != 0 &&
        !DecodeIdentity(data, offset, record)) {
        return false;
    }
    return true;
}

bool DecodeName(const std::vector<uint8_t> &data, size_t &offset, DeviceStoreRecord &record)
{
    if (offset >= data.size()) {
        return false;
    }
    uint8_t nameLength = data[offset++];
    if (nameLength > BTIF_DEVICE_MAX_NAME || offset + nameLength > data.size()) {
        return false;
    }
    record.name.assign(reinterpret_cast<const char *>(data.data() + offset), nameLength);
    offset += nameLength;
    return true;
}

bool DecodeUuids(const std::vector<uint8_t> &data, size_t &offset, DeviceStoreRecord &record)
{
    if (offset >= data.size()) {
        return false;
    }
    uint8_t uuidCount = data[offset++];
    if (uuidCount > BTIF_DEVICE_MAX_UUIDS ||
        offset + static_cast<size_t>(uuidCount) * BTIF_DEVICE_UUID_SIZE > data.size()) {
        return false;
    }
    for (size_t uuidIndex = 0; uuidIndex < uuidCount; uuidIndex++) {
        std::array<uint8_t, BTIF_DEVICE_UUID_SIZE> uuid = {};
        if (memcpy_s(uuid.data(), uuid.size(), data.data() + offset, BTIF_DEVICE_UUID_SIZE) != EOK) {
            return false;
        }
        offset += BTIF_DEVICE_UUID_SIZE;
        record.uuids.push_back(uuid);
    }
    return true;
}

/* v6 PnP ID behind the tail flags byte; older files end at the uuids. */
bool DecodeRecordTail(const std::vector<uint8_t> &data, size_t &offset, DeviceStoreRecord &record)
{
    if (offset >= data.size()) {
        return false;
    }
    uint8_t flags2 = data[offset++];
    if ((flags2 & FLAG_PNP) != 0) {
        if (offset + K_UINT16_SIZE * PNP_ID_FIELD_COUNT > data.size()) {
            return false;
        }
        record.pnpVendor = Get16(data, offset);
        offset += K_UINT16_SIZE;
        record.pnpProduct = Get16(data, offset);
        offset += K_UINT16_SIZE;
        record.pnpVersion = Get16(data, offset);
        offset += K_UINT16_SIZE;
        record.hasPnp = true;
    }
    if ((flags2 & FLAG_BONDED_SEQ) != 0) {
        if (offset + kUint32Size > data.size()) {
            return false;
        }
        record.bondedSeq = Get32(data, offset);
        offset += kUint32Size;
    }
    record.authenticated = (flags2 & FLAG_AUTHENTICATED) != 0;
    return true;
}

bool DecodeRecordBody(
    const std::vector<uint8_t> &data, uint8_t version, uint8_t flags, size_t &offset, DeviceStoreRecord &record)
{
    if (version == DEVICE_STORE_VERSION_V1 || (flags & FLAG_NAME) != 0) {
        if (!DecodeName(data, offset, record)) {
            return false;
        }
    }

    if (!DecodeUuids(data, offset, record)) {
        return false;
    }

    if (version >= DEVICE_STORE_VERSION_V6 && !DecodeRecordTail(data, offset, record)) {
        return false;
    }
    return true;
}

bool Decode(const std::vector<uint8_t> &data, std::vector<DeviceStoreRecord> &records)
{
    if (data.size() < DEVICE_STORE_HEADER_SIZE ||
        std::memcmp(data.data(), DEVICE_STORE_MAGIC, sizeof(DEVICE_STORE_MAGIC)) != 0) {
        return false;
    }
    const uint8_t version = data[4];
    if (version != DEVICE_STORE_VERSION_V1 && version != DEVICE_STORE_VERSION_V2 &&
        version != DEVICE_STORE_VERSION_V3 && version != DEVICE_STORE_VERSION_V4 &&
        version != DEVICE_STORE_VERSION_V5 && version != DEVICE_STORE_VERSION) {
        return false;
    }

    size_t count = Get16(data, 5);
    if (count > BTIF_DEVICE_MAX_RECORDS) {
        return false;
    }

    size_t offset = DEVICE_STORE_HEADER_SIZE;
    for (size_t index = 0; index < count; index++) {
        DeviceStoreRecord record;
        uint8_t flags = 0;
        if (!DecodeRecordHeader(data, offset, version, flags, record)) {
            return false;
        }
        if (!DecodeRecordBody(data, version, flags, offset, record)) {
            return false;
        }
        records.push_back(record);
    }
    return offset == data.size();
}

std::vector<DeviceStoreRecord> SortedRecords(const std::map<std::string, DeviceStoreRecord> &records)
{
    std::vector<DeviceStoreRecord> result;
    result.reserve(records.size());
    for (const auto &entry : records) {
        result.push_back(entry.second);
    }
    std::sort(result.begin(), result.end(), [](const DeviceStoreRecord &left, const DeviceStoreRecord &right) {
        return AddressKey(left.address) < AddressKey(right.address);
    });
    return result;
}

bool SaveLocked()
{
    std::vector<DeviceStoreRecord> records = SortedRecords(::CoreDeviceStore::GetInstance().GetState().store.records);
    if (records.empty()) {
        HILOGD("device store empty, remove store file");
        (void)std::remove(bluetooth::btif::kDeviceStoreTmpPath);
        (void)std::remove(bluetooth::btif::kDeviceStorePath);
        return true;
    }

    std::vector<uint8_t> data = Encode(records);
    std::ofstream file(bluetooth::btif::kDeviceStoreTmpPath, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        HILOGE("open device store temp failed path=%{public}s", bluetooth::btif::kDeviceStoreTmpPath);
        return false;
    }
    file.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    file.close();
    if (std::rename(bluetooth::btif::kDeviceStoreTmpPath, bluetooth::btif::kDeviceStorePath) != 0) {
        HILOGE("rename device store failed errno=%{public}d", errno);
        return false;
    }
    SyncPath(bluetooth::btif::kDeviceStorePath);
    HILOGI("device store saved count=%{public}d", static_cast<int>(records.size()));
    return true;
}

bool IsNameOnly(const DeviceStoreRecord &record)
{
    return !record.paired && !record.hasBond && !record.hasIdentity && !record.hasEncParams && !record.hasCod &&
        !record.hasPnp && record.uuids.empty();
}

/* Structured binding fails to compile on new fields, forcing SameRecord updates. */
auto RecordFields(const DeviceStoreRecord &record)
{
    const auto &[address, paired, hasBond, keyType, linkKey, name, uuids, transport, addressType,
        hasIdentity, irk, identityAddr, identityAddrType, hasEncParams, ediv, rand, hasCod, cod,
        hasPnp, pnpVendor, pnpProduct, pnpVersion, bondedSeq, authenticated] = record;
    return std::forward_as_tuple(address, paired, hasBond, keyType, linkKey, name, uuids, transport,
        addressType, hasIdentity, irk, identityAddr, identityAddrType, hasEncParams, ediv, rand,
        hasCod, cod, hasPnp, pnpVendor, pnpProduct, pnpVersion, bondedSeq, authenticated);
}

bool SameRecord(const DeviceStoreRecord &a, const DeviceStoreRecord &b)
{
    return RecordFields(a) == RecordFields(b);
}

bool IsBondedRecord(const DeviceStoreRecord &record)
{
    return record.hasBond || record.paired;
}

bool IsPreferredRecord(
    const DeviceStoreRecord &a, const DeviceStoreRecord &b, const std::map<std::string, uint64_t> &newSeqs)
{
    bool aNameOnly = IsNameOnly(a);
    bool bNameOnly = IsNameOnly(b);
    if (aNameOnly != bNameOnly) {
        return !aNameOnly;
    }
    bool aBonded = IsBondedRecord(a);
    bool bBonded = IsBondedRecord(b);
    if (aBonded != bBonded) {
        return aBonded;
    }
    if (aBonded && a.bondedSeq != b.bondedSeq) {
        return a.bondedSeq > b.bondedSeq;
    }
    uint64_t aSeq = newSeqs.at(AddressKey(a.address));
    uint64_t bSeq = newSeqs.at(AddressKey(b.address));
    if (aSeq != bSeq) {
        return aSeq > bSeq;
    }
    return AddressKey(a.address) < AddressKey(b.address);
}

void AssignRecordSeqs(const std::vector<DeviceStoreRecord> &records, StoreState &store,
    std::map<std::string, uint64_t> &newSeqs)
{
    for (const auto &record : records) {
        std::string key = AddressKey(record.address);
        auto existing = store.records.find(key);
        auto oldSeq = store.recordSeqs.find(key);
        bool unchanged = existing != store.records.end() && SameRecord(record, existing->second);
        uint64_t seq = (unchanged && oldSeq != store.recordSeqs.end())
            ? oldSeq->second
            : ++store.nextRecordSeq;
        newSeqs[key] = seq;
    }
}

void ReplaceLocked(std::vector<DeviceStoreRecord> records, NameUpdatePolicy namePolicy)
{
    auto &store = ::CoreDeviceStore::GetInstance().GetState().store;
    for (auto &record : records) {
        auto existing = store.records.find(AddressKey(record.address));
        if (existing == store.records.end()) {
            continue;
        }
        if (namePolicy == NameUpdatePolicy::kPreserve || record.name.empty()) {
            record.name = existing->second.name;
        }
    }

    std::map<std::string, uint64_t> newSeqs;
    AssignRecordSeqs(records, store, newSeqs);
    if (records.size() > BTIF_DEVICE_MAX_RECORDS) {
        std::stable_sort(records.begin(), records.end(),
            [&newSeqs](const DeviceStoreRecord &a, const DeviceStoreRecord &b) {
                return IsPreferredRecord(a, b, newSeqs);
            });
        records.resize(BTIF_DEVICE_MAX_RECORDS);
    }

    store.records.clear();
    store.recordSeqs.clear();
    for (const auto &record : records) {
        std::string key = AddressKey(record.address);
        store.records[key] = record;
        store.recordSeqs[key] = newSeqs[key];
    }
}

void LoadLocked()
{
    if (::CoreDeviceStore::GetInstance().GetState().store.loaded) {
        return;
    }
    ::CoreDeviceStore::GetInstance().GetState().store.loaded = true;

    std::vector<uint8_t> data;
    if (ReadAll(bluetooth::btif::kDeviceStorePath, data)) {
        std::vector<DeviceStoreRecord> records;
        if (!Decode(data, records)) {
            HILOGE("decode device store failed size=%{public}d", static_cast<int>(data.size()));
            return;
        }
        HILOGD("device store file decoded size=%{public}d", static_cast<int>(data.size()));
        for (const auto &record : records) {
            std::string key = AddressKey(record.address);
            ::CoreDeviceStore::GetInstance().GetState().store.records[key] = record;
            ::CoreDeviceStore::GetInstance().GetState().store.recordSeqs[key] = 0;
        }
        HILOGI("device store loaded count=%{public}d", static_cast<int>(records.size()));
        return;
    }
}

}  // namespace

static void CoreDeviceStoreLoad()
{
    std::lock_guard<std::mutex> lock(::CoreDeviceStore::GetInstance().GetState().store.mutex);
    LoadLocked();
}

static std::vector<DeviceStoreRecord> CoreDeviceStoreSnapshot()
{
    CoreDeviceStoreLoad();
    std::lock_guard<std::mutex> lock(::CoreDeviceStore::GetInstance().GetState().store.mutex);
    return SortedRecords(::CoreDeviceStore::GetInstance().GetState().store.records);
}

static bool CoreDeviceStoreReplace(const std::vector<DeviceStoreRecord> &records, NameUpdatePolicy namePolicy)
{
    CoreDeviceStoreLoad();
    std::lock_guard<std::mutex> lock(::CoreDeviceStore::GetInstance().GetState().store.mutex);
    ReplaceLocked(records, namePolicy);
    return SaveLocked();
}

static bool CoreDeviceStoreUpdate(
    const std::function<void(std::vector<DeviceStoreRecord> &)> &updater, NameUpdatePolicy namePolicy)
{
    if (!updater) {
        return false;
    }
    CoreDeviceStoreLoad();
    std::lock_guard<std::mutex> lock(::CoreDeviceStore::GetInstance().GetState().store.mutex);
    std::vector<DeviceStoreRecord> records = SortedRecords(::CoreDeviceStore::GetInstance().GetState().store.records);
    updater(records);
    ReplaceLocked(std::move(records), namePolicy);
    return SaveLocked();
}

static void CoreDeviceStoreRemove(const std::array<uint8_t, BTIF_DEVICE_ADDRESS_SIZE> &address)
{
    CoreDeviceStoreLoad();
    std::lock_guard<std::mutex> lock(::CoreDeviceStore::GetInstance().GetState().store.mutex);
    HILOGD("remove device store record, current=%{public}zu",
        ::CoreDeviceStore::GetInstance().GetState().store.records.size());
    std::string key = AddressKey(address);
    if (::CoreDeviceStore::GetInstance().GetState().store.records.erase(key) > 0) {
        ::CoreDeviceStore::GetInstance().GetState().store.recordSeqs.erase(key);
        (void)SaveLocked();
    }
}

}  // namespace btif
}  // namespace bluetooth

namespace {

void LoadRemoteNamesLocked()
{
    if (::CoreDeviceStore::GetInstance().GetState().remoteNamesLoaded) {
        return;
    }
    ::CoreDeviceStore::GetInstance().GetState().remoteNamesLoaded = true;
    auto records = bluetooth::btif::CoreDeviceStoreSnapshot();
    int count = 0;
    for (const auto &record : records) {
        if (record.name.empty()) {
            continue;
        }
        std::string key(reinterpret_cast<const char *>(record.address.data()), RawAddress::kLength);
        ::CoreDeviceStore::GetInstance().GetState().remoteNames[key] = record.name;
        count++;
    }
    HILOGI("remote name store loaded count=%{public}d source=unified", count);
}

void SaveRemoteNames(const std::map<std::string, std::string> &names)
{
    (void)bluetooth::btif::CoreDeviceStoreUpdate(
        [names](std::vector<bluetooth::btif::DeviceStoreRecord> &records) {
            std::set<std::string> existing;
            for (auto &record : records) {
                std::string key(reinterpret_cast<const char *>(record.address.data()), RawAddress::kLength);
                existing.insert(key);
                auto iter = names.find(key);
                if (iter != names.end()) {
                    record.name = iter->second;
                }
            }
            for (const auto &entry : names) {
                if (existing.find(entry.first) != existing.end() || entry.first.size() != RawAddress::kLength) {
                    continue;
                }
                bluetooth::btif::DeviceStoreRecord record;
                if (memcpy_s(record.address.data(), record.address.size(), entry.first.data(), RawAddress::kLength) !=
                    EOK) {
                    HILOGE("copy device store address failed");
                    continue;
                }
                record.name = entry.second;
                records.push_back(record);
            }
        },
        bluetooth::btif::NameUpdatePolicy::kUpdateIfNonEmpty);
}

}  // namespace

static void CoreForgetRemoteName(const RawAddress &address)
{
    std::string key(reinterpret_cast<const char *>(address.address), RawAddress::kLength);
    std::lock_guard<std::mutex> lock(::CoreDeviceStore::GetInstance().GetState().remoteNameMutex);
    LoadRemoteNamesLocked();
    ::CoreDeviceStore::GetInstance().GetState().remoteNames.erase(key);
}

static void CoreRememberRemoteName(const RawAddress &address, const uint8_t *name, size_t length)
{
    if (name == nullptr || length == 0) {
        return;
    }
    size_t actualLength = 0;
    while (actualLength < length && actualLength < GAP_NAME_SIZE_MAX && name[actualLength] != 0) {
        actualLength++;
    }
    if (actualLength == 0 || actualLength > GAP_NAME_SIZE_MAX) {
        return;
    }
    std::string key(reinterpret_cast<const char *>(address.address), RawAddress::kLength);
    std::string value(reinterpret_cast<const char *>(name), actualLength);
    std::map<std::string, std::string> names;
    {
        std::lock_guard<std::mutex> lock(::CoreDeviceStore::GetInstance().GetState().remoteNameMutex);
        LoadRemoteNamesLocked();
        auto iter = ::CoreDeviceStore::GetInstance().GetState().remoteNames.find(key);
        if (iter != ::CoreDeviceStore::GetInstance().GetState().remoteNames.end() && iter->second == value) {
            return;
        }
        ::CoreDeviceStore::GetInstance().GetState().remoteNames[key] = value;
        names = ::CoreDeviceStore::GetInstance().GetState().remoteNames;
    }
    SaveRemoteNames(names);
}

static bool CoreGetRemoteName(const RawAddress &address, std::string &name)
{
    std::string key(reinterpret_cast<const char *>(address.address), RawAddress::kLength);
    std::lock_guard<std::mutex> lock(::CoreDeviceStore::GetInstance().GetState().remoteNameMutex);
    LoadRemoteNamesLocked();
    auto iter = ::CoreDeviceStore::GetInstance().GetState().remoteNames.find(key);
    if (iter == ::CoreDeviceStore::GetInstance().GetState().remoteNames.end() || iter->second.empty()) {
        return false;
    }
    name = iter->second;
    return true;
}
using bluetooth::btif::CoreDeviceStoreLoad;
using bluetooth::btif::CoreDeviceStoreRemove;
using bluetooth::btif::CoreDeviceStoreReplace;
using bluetooth::btif::CoreDeviceStoreSnapshot;
using bluetooth::btif::CoreDeviceStoreUpdate;

void CoreDeviceStore::Load()
{
    CoreDeviceStoreLoad();
}
std::vector<DeviceStoreRecord> CoreDeviceStore::Snapshot()
{
    return CoreDeviceStoreSnapshot();
}
bool CoreDeviceStore::Replace(const std::vector<DeviceStoreRecord> &records, NameUpdatePolicy namePolicy)
{
    return CoreDeviceStoreReplace(records, namePolicy);
}
bool CoreDeviceStore::Update(
    const std::function<void(std::vector<DeviceStoreRecord> &)> &updater, NameUpdatePolicy namePolicy)
{
    return CoreDeviceStoreUpdate(updater, namePolicy);
}
void CoreDeviceStore::Remove(const std::array<uint8_t, BTIF_DEVICE_ADDRESS_SIZE> &address)
{
    CoreDeviceStoreRemove(address);
}
void CoreDeviceStore::RememberName(const RawAddress &address, const uint8_t *name, size_t length)
{
    CoreRememberRemoteName(address, name, length);
}
bool CoreDeviceStore::GetName(const RawAddress &address, std::string &name)
{
    return CoreGetRemoteName(address, name);
}
void CoreDeviceStore::ForgetName(const RawAddress &address)
{
    CoreForgetRemoteName(address);
}

/* Returns true when the cached class was added or updated. */
static bool ApplyRemoteClass(
    std::vector<bluetooth::btif::DeviceStoreRecord> &records, const RawAddress &address, uint32_t cod)
{
    for (auto &record : records) {
        if (std::equal(record.address.begin(), record.address.end(), address.address)) {
            if (!record.hasCod || record.cod != cod) {
                record.hasCod = true;
                record.cod = cod;
                return true;
            }
            return false;
        }
    }
    bluetooth::btif::DeviceStoreRecord record;
    if (memcpy_s(record.address.data(), record.address.size(), address.address, RawAddress::kLength) != EOK) {
        return false;
    }
    record.hasCod = true;
    record.cod = cod;
    records.push_back(record);
    return true;
}

bool CoreDeviceStore::GetRemoteClass(const RawAddress &address, uint32_t &cod)
{
    std::array<uint8_t, BTIF_DEVICE_ADDRESS_SIZE> key = {};
    if (memcpy_s(key.data(), key.size(), address.address, RawAddress::kLength) != EOK) {
        return false;
    }
    CoreDeviceStoreLoad();
    std::lock_guard<std::mutex> lock(::CoreDeviceStore::GetInstance().GetState().store.mutex);
    auto it = ::CoreDeviceStore::GetInstance().GetState().store.records.find(bluetooth::btif::AddressKey(key));
    if (it == ::CoreDeviceStore::GetInstance().GetState().store.records.end() || !it->second.hasCod) {
        return false;
    }
    cod = it->second.cod;
    return true;
}

void CoreDeviceStore::CacheRemoteClass(const RawAddress &address, uint32_t cod)
{
    if (cod == 0) {
        return;
    }
    /* Front gate: a merged broadcast report repeats the peer's class on every
     * advertisement; a single locked lookup replaces the full-table Snapshot
     * copy this gate used to pay on the broadcast hot path. */
    uint32_t cachedCod = 0;
    if (GetRemoteClass(address, cachedCod) && cachedCod == cod) {
        HILOGD("remote class unchanged, skip store update");
        return;
    }
    bool changed = false;
    (void)Update([&address, cod, &changed](std::vector<DeviceStoreRecord> &records) {
        changed = ApplyRemoteClass(records, address, cod);
    });
    if (changed) {
        HILOGI("cached remote class addr=%{public}s cod=0x%{public}x",
            BtLogAnonAddr(address.ToString()).c_str(), cod);
    }
}

std::vector<DeviceStoreRecord> CoreDeviceStore::FindByPnp(uint16_t vendor, uint16_t product, bool leBond)
{
    std::vector<DeviceStoreRecord> matches;
    auto records = Snapshot();
    for (const auto &record : records) {
        if (!record.hasBond || !record.hasPnp || record.pnpVendor != vendor || record.pnpProduct != product) {
            continue;
        }
        /* Same effective-transport rule as FindByPnp above: a dual-mode peer
         * keeps one record per transport even with an identical PnP ID. */
        if (record.hasIdentity != leBond) {
            continue;
        }
        matches.push_back(record);
    }
    return matches;
}
