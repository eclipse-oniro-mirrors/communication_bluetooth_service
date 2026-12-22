/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "btif/core/core_sdp_discovery.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <string>
#include <vector>

#include "btif/common/btif_constants.h"
#include "btif/core/core_device_store.h"
#include "types/bluetooth/uuid.h"

using namespace testing::ext;

namespace {
const char *STORE_PATH = bluetooth::btif::kDeviceStorePath;

std::string BackupPath()
{
    return std::string(STORE_PATH) + ".unittest.bak";
}

void BackupStore()
{
    std::remove(BackupPath().c_str());
    (void)std::rename(STORE_PATH, BackupPath().c_str());
}

void RestoreStore()
{
    std::remove(STORE_PATH);
    (void)std::rename(BackupPath().c_str(), STORE_PATH);
}
}  // namespace

class CoreSdpDiscoveryTest : public testing::Test {
   public:
    void SetUp() override
    {
        BackupStore();
        ::CoreSdpDiscovery::Cleanup();
        ::CoreDeviceStore::Replace({});
    }

    void TearDown() override
    {
        ::CoreSdpDiscovery::Cleanup();
        ::CoreDeviceStore::Replace({});
        RestoreStore();
    }
};

HWTEST_F(CoreSdpDiscoveryTest, CoreSdpDiscovery_CleanupIsIdempotent_001, TestSize.Level1)
{
    ::CoreSdpDiscovery::Cleanup();
    ::CoreSdpDiscovery::Cleanup();
    SUCCEED();
}

HWTEST_F(CoreSdpDiscoveryTest, CoreSdpDiscovery_UnpairedEmptyAddress_002, TestSize.Level1)
{
    RawAddress address = {};
    ::CoreSdpDiscovery::OnUnpaired(address);
    SUCCEED();
}

HWTEST_F(CoreSdpDiscoveryTest, CoreSdpDiscovery_CacheRemoteUuidsEmpty_003, TestSize.Level1)
{
    RawAddress address(std::array<uint8_t, RawAddress::kLength>{ 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 });
    EXPECT_FALSE(::CoreSdpDiscovery::CacheRemoteUuids(address, {}));
}

HWTEST_F(CoreSdpDiscoveryTest, CoreSdpDiscovery_CacheRemoteUuidsDedup_004, TestSize.Level1)
{
    const std::array<uint8_t, RawAddress::kLength> addrBytes = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
    RawAddress address(addrBytes);
    std::vector<bluetooth::Uuid> uuids = {
        bluetooth::Uuid::From16Bit(0x1812), bluetooth::Uuid::From16Bit(0x1124)
    };
    EXPECT_TRUE(::CoreSdpDiscovery::CacheRemoteUuids(address, uuids));
    EXPECT_FALSE(::CoreSdpDiscovery::CacheRemoteUuids(address, uuids));

    auto records = ::CoreDeviceStore::Snapshot();
    ASSERT_EQ(records.size(), 1U);
    EXPECT_EQ(records[0].address, addrBytes);
    EXPECT_EQ(records[0].uuids.size(), 2U);
}

HWTEST_F(CoreSdpDiscoveryTest, CoreSdpDiscovery_ReportRemoteUuidsWithoutScheduler_005, TestSize.Level1)
{
    RawAddress address(std::array<uint8_t, RawAddress::kLength>{ 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 });
    std::vector<bluetooth::Uuid> uuids = { bluetooth::Uuid::From16Bit(0x1812) };
    ::CoreSdpDiscovery::ReportRemoteUuids(address, uuids);
    SUCCEED();
}
