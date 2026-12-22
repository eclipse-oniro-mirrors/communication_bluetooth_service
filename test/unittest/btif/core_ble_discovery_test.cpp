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

#include "btif/core/core_ble_discovery.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <string>
#include <vector>

#include "btif/common/btif_constants.h"
#include "btif/core/core_device_store.h"
#include "btif/core/core_sdp_discovery.h"
#include "types/bluetooth/uuid.h"

using namespace testing::ext;

namespace {
const char *STORE_PATH = bluetooth::btif::kDeviceStorePath;
constexpr std::array<uint8_t, RawAddress::kLength> TEST_ADDR = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };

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

DeviceStoreRecord MakeCodRecord(uint32_t cod)
{
    DeviceStoreRecord record;
    record.address = TEST_ADDR;
    record.hasCod = true;
    record.cod = cod;
    return record;
}
}  // namespace

class CoreBleDiscoveryHidTest : public testing::Test {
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

HWTEST_F(CoreBleDiscoveryHidTest, CoreBleDiscovery_HidSeedUnknownDevice_001, TestSize.Level1)
{
    RawAddress address(TEST_ADDR);
    EXPECT_FALSE(CoreBleDiscovery::PublishBondedHidUuids(address));
}

HWTEST_F(CoreBleDiscoveryHidTest, CoreBleDiscovery_HidSeedNonHidClass_002, TestSize.Level1)
{
    ASSERT_TRUE(::CoreDeviceStore::Replace({ MakeCodRecord(0x2400) }));
    RawAddress address(TEST_ADDR);
    EXPECT_FALSE(CoreBleDiscovery::PublishBondedHidUuids(address));

    auto records = ::CoreDeviceStore::Snapshot();
    ASSERT_EQ(records.size(), 1U);
    EXPECT_TRUE(records[0].uuids.empty());
}

HWTEST_F(CoreBleDiscoveryHidTest, CoreBleDiscovery_HidSeedMouseClass_003, TestSize.Level1)
{
    ASSERT_TRUE(::CoreDeviceStore::Replace({ MakeCodRecord(0x0580) }));
    RawAddress address(TEST_ADDR);
    EXPECT_TRUE(CoreBleDiscovery::PublishBondedHidUuids(address));

    auto records = ::CoreDeviceStore::Snapshot();
    ASSERT_EQ(records.size(), 1U);
    ASSERT_EQ(records[0].uuids.size(), 2U);
    constexpr size_t uuidSize = 16;
    std::array<uint8_t, uuidSize> hidUuid = bluetooth::Uuid::From16Bit(0x1124).To128BitBE();
    std::array<uint8_t, uuidSize> hogpUuid = bluetooth::Uuid::From16Bit(0x1812).To128BitBE();
    EXPECT_TRUE(records[0].uuids[0] == hidUuid || records[0].uuids[0] == hogpUuid);
    EXPECT_TRUE(records[0].uuids[1] == hidUuid || records[0].uuids[1] == hogpUuid);
    EXPECT_FALSE(records[0].uuids[0] == records[0].uuids[1]);

    EXPECT_TRUE(CoreBleDiscovery::PublishBondedHidUuids(address));
    records = ::CoreDeviceStore::Snapshot();
    ASSERT_EQ(records.size(), 1U);
    EXPECT_EQ(records[0].uuids.size(), 2U);
}

HWTEST_F(CoreBleDiscoveryHidTest, CoreBleDiscovery_HidSeedKeyboardClass_004, TestSize.Level1)
{
    ASSERT_TRUE(::CoreDeviceStore::Replace({ MakeCodRecord(0x0540) }));
    RawAddress address(TEST_ADDR);
    EXPECT_TRUE(CoreBleDiscovery::PublishBondedHidUuids(address));

    auto records = ::CoreDeviceStore::Snapshot();
    ASSERT_EQ(records.size(), 1U);
    EXPECT_EQ(records[0].uuids.size(), 2U);
}
