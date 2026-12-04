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

#include "btif/core/core_ble_adv_cache.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <mutex>

namespace {
/* A cached payload only has to survive from ADV_IND to its scan response (one
 * advertising event). The timeout also bounds the cache when the scan response
 * is lost, filtered by a peer or never requested. */
constexpr int64_t ADV_CACHE_TIMEOUT_MS = 5000;
/* Discovery sees a handful of peers at a time; a small bound keeps a rotating
 * RPA from growing the cache. */
constexpr size_t ADV_CACHE_MAX_PEERS = 32;
/* Both the HCI advertising report and every AD parser in this module carry the
 * payload length in one octet. */
constexpr size_t ADV_CACHE_MAX_LEN = 255;
constexpr size_t ADV_CACHE_ADDR_LEN = 6;
/* How many advertising reports of one peer may pass without its scan response
 * before the cache gives up waiting and hands the advertising report itself to
 * the caller. Without the retry a peer that never answers SCAN_REQ would never
 * be reported at all. */
constexpr uint8_t ADV_CACHE_ADV_WAIT_MAX = 3;

/* Keyed on (addr_type, addr): the same 48-bit address carried with another
 * address type is a different peer. */
constexpr size_t ADV_CACHE_KEY_LEN = ADV_CACHE_ADDR_LEN + 1;
using AdvCacheKey = std::array<uint8_t, ADV_CACHE_KEY_LEN>;

struct AdvCacheEntry {
    std::vector<uint8_t> data;
    /* Advertising reports seen for this peer since the last scan response. */
    uint8_t advCount = 0;
    int64_t stampMs = 0;
};

/* Leaf lock: no core lock is taken while it is held, so it can be used from the
 * GAP thread (report sink) and from the discovery start/stop paths. */
std::mutex g_advCacheLock;
std::map<AdvCacheKey, AdvCacheEntry> g_advCacheEntries;

int64_t AdvCacheNowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

AdvCacheKey AdvCacheKeyOf(const uint8_t addr[ADV_CACHE_ADDR_LEN], uint8_t addrType)
{
    AdvCacheKey key = {};
    for (size_t i = 0; i < ADV_CACHE_ADDR_LEN; i++) {
        key[i] = addr[i];
    }
    key[ADV_CACHE_ADDR_LEN] = addrType;
    return key;
}

/* Vol 3 Part C section 11: an AD structure length "shall not be zero" while the
 * non-significant part (the padding that fills a fixed-length field) "shall
 * contain all-zero octets", so a zero octet always marks the end of the
 * significant part. It must be removed before a scan response is appended,
 * otherwise the appended data sits behind padding in the middle of the merged
 * buffer. */
uint8_t AdvCacheTrimPayloadLen(const uint8_t *data, uint8_t dataLen)
{
    if (data == nullptr) {
        return 0;
    }
    uint16_t pos = 0;
    while (static_cast<uint16_t>(pos) < dataLen) {
        const uint8_t len = data[pos];
        if (len == 0) {
            return static_cast<uint8_t>(pos);
        }
        if (static_cast<uint16_t>(pos) + 1u + len > dataLen) {
            /* Malformed tail: keep it, the AD walker stops there by itself. */
            return dataLen;
        }
        pos = static_cast<uint16_t>(pos + len + 1);
    }
    return dataLen;
}

/* Caller holds g_advCacheLock. */
void AdvCacheEvictLocked(int64_t nowMs)
{
    for (auto it = g_advCacheEntries.begin(); it != g_advCacheEntries.end();) {
        if (nowMs - it->second.stampMs > ADV_CACHE_TIMEOUT_MS) {
            it = g_advCacheEntries.erase(it);
        } else {
            ++it;
        }
    }
    while (g_advCacheEntries.size() >= ADV_CACHE_MAX_PEERS) {
        auto oldest = g_advCacheEntries.begin();
        for (auto it = g_advCacheEntries.begin(); it != g_advCacheEntries.end(); ++it) {
            if (it->second.stampMs < oldest->second.stampMs) {
                oldest = it;
            }
        }
        g_advCacheEntries.erase(oldest);
    }
}

/* Caller holds g_advCacheLock. */
void AdvCacheAppendLocked(AdvCacheEntry &entry, const uint8_t *data, uint8_t dataLen)
{
    if (data == nullptr || dataLen == 0 || entry.data.size() >= ADV_CACHE_MAX_LEN) {
        return;
    }
    const size_t room = ADV_CACHE_MAX_LEN - entry.data.size();
    const size_t len = std::min<size_t>(room, dataLen);
    entry.data.insert(entry.data.end(), data, data + len);
}
} // namespace

CoreAdvCacheStatus CoreAdvCachePush(const uint8_t addr[6], uint8_t addrType, bool isScanResponse,
    const uint8_t *data, uint8_t dataLen, std::vector<uint8_t> &out)
{
    out.clear();
    if (addr == nullptr) {
        return CORE_ADV_CACHE_DROP;
    }
    const uint8_t payloadLen = AdvCacheTrimPayloadLen(data, dataLen);
    const AdvCacheKey key = AdvCacheKeyOf(addr, addrType);
    std::lock_guard<std::mutex> lock(g_advCacheLock);
    const int64_t nowMs = AdvCacheNowMs();
    AdvCacheEvictLocked(nowMs);
    auto it = g_advCacheEntries.find(key);
    if (!isScanResponse) {
        /* A fresh advertising report supersedes whatever was cached for this
         * peer: the scan response belongs to the newest advertising event. */
        AdvCacheEntry &entry = g_advCacheEntries[key];
        entry.data.clear();
        entry.stampMs = nowMs;
        AdvCacheAppendLocked(entry, data, payloadLen);
        if (entry.advCount < UINT8_MAX) {
            entry.advCount++;
        }
        if (entry.advCount < ADV_CACHE_ADV_WAIT_MAX) {
            /* out stays empty: the caller only needs it when it may report. */
            return CORE_ADV_CACHE_WAIT;
        }
        /* No scan response after several reports: report the advertising
         * payload itself instead of hiding the peer for the rest of the
         * session. */
        out = entry.data;
        (void)g_advCacheEntries.erase(key);
        return CORE_ADV_CACHE_READY;
    }
    if (it == g_advCacheEntries.end()) {
        /* A scan response is only meaningful together with the advertising
         * report it answers. */
        return CORE_ADV_CACHE_DROP;
    }
    AdvCacheAppendLocked(it->second, data, payloadLen);
    out = it->second.data;
    (void)g_advCacheEntries.erase(it);
    return CORE_ADV_CACHE_READY;
}

void CoreAdvCacheClear(const uint8_t addr[6], uint8_t addrType)
{
    if (addr == nullptr) {
        return;
    }
    const AdvCacheKey key = AdvCacheKeyOf(addr, addrType);
    std::lock_guard<std::mutex> lock(g_advCacheLock);
    (void)g_advCacheEntries.erase(key);
}

void CoreAdvCacheReset(void)
{
    std::lock_guard<std::mutex> lock(g_advCacheLock);
    g_advCacheEntries.clear();
}
