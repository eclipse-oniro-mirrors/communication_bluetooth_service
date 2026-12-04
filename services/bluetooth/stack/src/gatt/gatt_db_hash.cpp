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
#ifndef LOG_TAG
#define LOG_TAG "gatt_server_manager"
#endif

#include "gatt_server_manager.h"

#include <algorithm>
#include <utility>
#include <vector>

#include <openssl/aes.h>
#include <securec.h>

#include "log.h"

namespace OHOS {
namespace bluetooth {

/* ATT field sizes shared with the server manager (Core v5.2 Vol3 Part F). */
constexpr size_t UUID128_BYTE_LEN = 16;
constexpr uint8_t BITS_PER_BYTE = 8;

/* AES-CMAC (RFC-4493) used for the GATT Database Hash (Core v5.2 Vol3 Part G 7.3.1). */
constexpr size_t AES_CMAC_BLOCK_BYTE_LEN = 16;
constexpr uint8_t AES_CMAC_MSB_MASK = 0x80;
constexpr uint8_t AES_CMAC_RB_CONSTANT = 0x87;

/* AES-CMAC uses the raw AES-128 block cipher directly (RFC-4493 uses the block
 * encryption primitive, not any mode of operation). AES-128 is mandated by the
 * Bluetooth specification for the GATT Database Hash. */
static bool AesCmacEncryptBlock(const uint8_t key[AES_CMAC_BLOCK_BYTE_LEN],
    const uint8_t in[AES_CMAC_BLOCK_BYTE_LEN], uint8_t out[AES_CMAC_BLOCK_BYTE_LEN])
{
    AES_KEY aesKey;
    if (AES_set_encrypt_key(key, AES_CMAC_BLOCK_BYTE_LEN * BITS_PER_BYTE, &aesKey) != 0) {
        if (memset_s(out, AES_CMAC_BLOCK_BYTE_LEN, 0, AES_CMAC_BLOCK_BYTE_LEN) != EOK) {
            HILOGE("AesCmacEncryptBlock: wipe output block failed");
        }
        return false;
    }
    AES_encrypt(in, out, &aesKey);
    return true;
}

static void AesCmacXor(const uint8_t a[AES_CMAC_BLOCK_BYTE_LEN],
    const uint8_t b[AES_CMAC_BLOCK_BYTE_LEN], uint8_t out[AES_CMAC_BLOCK_BYTE_LEN])
{
    for (size_t i = 0; i < AES_CMAC_BLOCK_BYTE_LEN; ++i) {
        out[i] = a[i] ^ b[i];
    }
}

static void AesCmacShiftLeftOne(const uint8_t in[AES_CMAC_BLOCK_BYTE_LEN],
    uint8_t out[AES_CMAC_BLOCK_BYTE_LEN])
{
    int carry = 0;
    for (int i = static_cast<int>(AES_CMAC_BLOCK_BYTE_LEN) - 1; i >= 0; --i) {
        int v = in[i];
        out[i] = static_cast<uint8_t>((v << 1) | carry);
        carry = (v & AES_CMAC_MSB_MASK) ? 1 : 0;
    }
}

static bool AesCmacSubKey(const uint8_t key[AES_CMAC_BLOCK_BYTE_LEN],
    uint8_t k1[AES_CMAC_BLOCK_BYTE_LEN], uint8_t k2[AES_CMAC_BLOCK_BYTE_LEN])
{
    uint8_t l[AES_CMAC_BLOCK_BYTE_LEN] = {0};
    if (!AesCmacEncryptBlock(key, l, l)) {
        return false;
    }
    if (l[0] & AES_CMAC_MSB_MASK) {
        AesCmacShiftLeftOne(l, k1);
        k1[AES_CMAC_BLOCK_BYTE_LEN - 1] ^= AES_CMAC_RB_CONSTANT;
    } else {
        AesCmacShiftLeftOne(l, k1);
    }
    if (k1[0] & AES_CMAC_MSB_MASK) {
        AesCmacShiftLeftOne(k1, k2);
        k2[AES_CMAC_BLOCK_BYTE_LEN - 1] ^= AES_CMAC_RB_CONSTANT;
    } else {
        AesCmacShiftLeftOne(k1, k2);
    }
    return true;
}

/* Build the final CMAC block: a complete last block is masked with k1, an
 * incomplete one (or an empty message) is 10-padded and masked with k2
 * (RFC-4493 2.4). */
static bool AesCmacLastBlock(const uint8_t *msg, size_t offset, size_t rem, bool messageEmpty,
    const uint8_t k1[AES_CMAC_BLOCK_BYTE_LEN], const uint8_t k2[AES_CMAC_BLOCK_BYTE_LEN],
    uint8_t out[AES_CMAC_BLOCK_BYTE_LEN])
{
    if (rem == 0 && !messageEmpty) {
        if (memcpy_s(out, AES_CMAC_BLOCK_BYTE_LEN, msg + offset, AES_CMAC_BLOCK_BYTE_LEN) != EOK) {
            return false;
        }
        AesCmacXor(out, k1, out);
        return true;
    }
    if (memset_s(out, AES_CMAC_BLOCK_BYTE_LEN, 0, AES_CMAC_BLOCK_BYTE_LEN) != EOK) {
        return false;
    }
    if (rem != 0 && memcpy_s(out, AES_CMAC_BLOCK_BYTE_LEN, msg + offset, rem) != EOK) {
        return false;
    }
    out[rem] = 0x80;
    AesCmacXor(out, k2, out);
    return true;
}

static bool AesCmac(const uint8_t key[AES_CMAC_BLOCK_BYTE_LEN], const uint8_t *msg, size_t len,
    uint8_t mac[AES_CMAC_BLOCK_BYTE_LEN])
{
    uint8_t k1[AES_CMAC_BLOCK_BYTE_LEN] = {0};
    uint8_t k2[AES_CMAC_BLOCK_BYTE_LEN] = {0};
    if (!AesCmacSubKey(key, k1, k2)) {
        return false;
    }

    size_t rem = len % AES_CMAC_BLOCK_BYTE_LEN;
    size_t nBlocks = len / AES_CMAC_BLOCK_BYTE_LEN;
    size_t n = (rem != 0) ? (nBlocks + 1) : ((len == 0) ? 1 : nBlocks);

    uint8_t x[AES_CMAC_BLOCK_BYTE_LEN] = {0};
    uint8_t y[AES_CMAC_BLOCK_BYTE_LEN] = {0};
    for (size_t i = 0; i < n; ++i) {
        uint8_t mBlock[AES_CMAC_BLOCK_BYTE_LEN] = {0};
        if (i == n - 1) {
            if (!AesCmacLastBlock(msg, i * AES_CMAC_BLOCK_BYTE_LEN, rem, len == 0, k1, k2, mBlock)) {
                return false;
            }
        } else if (memcpy_s(mBlock, sizeof(mBlock), msg + i * AES_CMAC_BLOCK_BYTE_LEN,
                AES_CMAC_BLOCK_BYTE_LEN) != EOK) {
            return false;
        }
        AesCmacXor(x, mBlock, y);
        if (!AesCmacEncryptBlock(key, y, x)) {
            return false;
        }
    }
    return memcpy_s(mac, AES_CMAC_BLOCK_BYTE_LEN, x, AES_CMAC_BLOCK_BYTE_LEN) == EOK;
}

static void DbHashAppendU16(std::vector<uint8_t> &out, uint16_t v)
{
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> BITS_PER_BYTE) & 0xFF));
}

static void DbHashAppendUuid(std::vector<uint8_t> &out, const ::bluetooth::Uuid &uuid)
{
    if (uuid.Is16Bit()) {
        DbHashAppendU16(out, uuid.As16Bit());
    } else {
        auto u128 = uuid.To128BitLE();
        out.insert(out.end(), u128.begin(), u128.end());
    }
}

// Map an attribute to its database-hash record type; returns false when the
// attribute does not take part in the hash.
static bool DbHashResolveType(const GattServerAttribute &a, uint16_t &type, bool &includeValue)
{
    switch (a.type) {
        case BTGATT_DB_PRIMARY_SERVICE:
            type = 0x2800;
            includeValue = true;
            break;
        case BTGATT_DB_SECONDARY_SERVICE:
            type = 0x2801;
            includeValue = true;
            break;
        case BTGATT_DB_INCLUDED_SERVICE:
            type = 0x2802;
            includeValue = true;
            break;
        case BTGATT_DB_CHARACTERISTIC:
            type = 0x2803;
            includeValue = true;
            break;
        case BTGATT_DB_DESCRIPTOR: {
            uint16_t du = a.uuid.Is16Bit() ? a.uuid.As16Bit() : 0;
            if (du == 0x2900) {
                type = 0x2900;
                includeValue = true;
            } else if (du >= 0x2901 && du <= 0x2905) {
                type = du;
            } else {
                return false;
            }
            break;
        }
        default:
            return false;
    }
    return true;
}

/* Append the declaration value octets for one record (Core v5.2 Vol3 Part G
 * 7.3.1); the attribute handle prefix is prepended by the caller. */
static void DbHashAppendRecordValue(const GattServerAttribute &a, std::vector<uint8_t> &rec, bool includeValue)
{
    if (a.type == BTGATT_DB_INCLUDED_SERVICE) {
        // Included Service declaration value = {start handle, end handle, UUID}.
        DbHashAppendU16(rec, a.includedHandle);
        DbHashAppendU16(rec, a.includedEndHandle);
        DbHashAppendUuid(rec, a.uuid);
        return;
    }
    if (a.type == BTGATT_DB_CHARACTERISTIC) {
        rec.push_back(a.properties);
        DbHashAppendU16(rec, (a.valueHandle != 0) ? a.valueHandle : a.handle);
        DbHashAppendUuid(rec, a.uuid);
    } else if (a.type == BTGATT_DB_DESCRIPTOR) {
        // Characteristic Extended Properties (0x2900) value.
        rec.insert(rec.end(), a.value.begin(), a.value.end());
    } else if (includeValue) {
        // Service declaration value = service UUID.
        DbHashAppendUuid(rec, a.uuid);
    }
}

static bool DbHashBuildRecord(const GattServerAttribute &a, std::vector<uint8_t> &rec)
{
    uint16_t type = 0;
    bool includeValue = false;
    if (!DbHashResolveType(a, type, includeValue)) {
        return false;
    }
    DbHashAppendU16(rec, type);
    DbHashAppendRecordValue(a, rec, includeValue);
    return true;
}

/* Core v5.2 Vol3 Part G 7.3.1: m concatenates in ascending attribute-handle order
 * the record of every participating attribute; fields are little-endian.
 * The record snapshot is taken under mutex_; the AES-CMAC runs lock-free. */
bool GattServerManager::ComputeDatabaseHash(std::vector<uint8_t> &hash)
{
    std::vector<std::pair<uint16_t, std::vector<uint8_t>>> records;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto &s : services_) {
            for (auto &a : s.attributes) {
                std::vector<uint8_t> rec;
                if (!DbHashBuildRecord(a, rec)) {
                    continue;
                }
                std::vector<uint8_t> rec2;
                DbHashAppendU16(rec2, a.handle);
                rec2.insert(rec2.end(), rec.begin(), rec.end());
                records.emplace_back(a.handle, std::move(rec2));
            }
        }
    }

    std::sort(records.begin(), records.end(),
        [](const std::pair<uint16_t, std::vector<uint8_t>> &x,
            const std::pair<uint16_t, std::vector<uint8_t>> &y) { return x.first < y.first; });

    std::vector<uint8_t> data;
    for (auto &e : records) {
        data.insert(data.end(), e.second.begin(), e.second.end());
    }

    /* Empty database: still compute the CMAC of the empty message instead of
     * publishing an all-zero hash (AesCmac has the RFC-4493 len==0 path). */
    hash.assign(AES_CMAC_BLOCK_BYTE_LEN, 0);
    uint8_t zeroKey[AES_CMAC_BLOCK_BYTE_LEN] = {0};
    if (!AesCmac(zeroKey, data.data(), data.size(), hash.data())) {
        HILOGE("ComputeDatabaseHash: AES-CMAC failed, keep the previous hash");
        return false;
    }
    return true;
}

void GattServerManager::UpdateDatabaseHash()
{
    std::vector<uint8_t> hash;
    if (!ComputeDatabaseHash(hash)) {
        /* A local crypto failure must not publish an all-zero hash to peers;
         * the characteristic keeps its previous value. */
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto &s : services_) {
        for (auto &a : s.attributes) {
            if (a.uuid.Is16Bit() && a.uuid.As16Bit() == 0x2B2A &&
                a.type == BTGATT_DB_CHARACTERISTIC && !a.value.empty() &&
                a.value.size() == UUID128_BYTE_LEN) {
                a.value = hash;
            }
        }
    }
    HILOGI("UpdateDatabaseHash: hash=%02x%02x...", hash[0], hash[1]);
}

}  // namespace bluetooth
}  // namespace OHOS
