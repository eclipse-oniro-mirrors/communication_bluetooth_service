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

#include <cstddef>

#include <gtest/gtest.h>

#include "hid_host/hid_host_profile.h"

using namespace testing::ext;
using namespace OHOS::bluetooth;

namespace {
/* Test device address. HidHostProfile keys its session map with the upper-case
 * hex form below, so the byte array and the key string must stay in sync. */
constexpr uint8_t TEST_ADDR_BYTES[BT_ADDRESS_SIZE] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
constexpr char TEST_ADDR_STR[] = "11:22:33:44:55:66";
/* Dynamic channel identifier (PSM 0x0011 range) that no fresh session owns. */
constexpr uint16_t TEST_LCID = 0x0040;

BtAddr MakeTestAddr()
{
    BtAddr addr = {};
    addr.type = BT_PUBLIC_DEVICE_ADDRESS;
    for (size_t i = 0; i < BT_ADDRESS_SIZE; ++i) {
        addr.addr[i] = TEST_ADDR_BYTES[i];
    }
    return addr;
}
}  // namespace

/* The profile is never Init()-ed here: these cases cover the session map and the
 * not-ready guards, no stack, L2CAP channel or real device is involved. */
class HidHostProfileTest : public testing::Test {
protected:
    void SetUp() override
    {
        addr_ = MakeTestAddr();
        HidHostProfile::GetInstance().RemoveDevice(TEST_ADDR_STR);
    }

    void TearDown() override
    {
        HidHostProfile::GetInstance().RemoveDevice(TEST_ADDR_STR);
    }

    BtAddr addr_ = {};
};

HWTEST_F(HidHostProfileTest, HidHostProfile_NotReadyBeforeInit_001, TestSize.Level1)
{
    HidHostProfile &profile = HidHostProfile::GetInstance();
    EXPECT_FALSE(profile.IsReady());
    EXPECT_EQ(profile.Connect(addr_), BT_BAD_STATUS);
    EXPECT_EQ(profile.Disconnect(addr_), BT_BAD_STATUS);
}

HWTEST_F(HidHostProfileTest, HidHostProfile_GetOrCreateDeviceReusesEntry_002, TestSize.Level1)
{
    HidHostProfile &profile = HidHostProfile::GetInstance();
    HidHostDevice *device = profile.GetOrCreateDevice(addr_);
    ASSERT_NE(device, nullptr);
    EXPECT_EQ(profile.GetOrCreateDevice(addr_), device);
    EXPECT_EQ(profile.FindByAddr(addr_), device);
    EXPECT_EQ(profile.FindByAddrString(TEST_ADDR_STR), device);
}

HWTEST_F(HidHostProfileTest, HidHostProfile_FindUnknownReturnsNull_003, TestSize.Level1)
{
    HidHostProfile &profile = HidHostProfile::GetInstance();
    EXPECT_EQ(profile.FindByAddr(addr_), nullptr);
    EXPECT_EQ(profile.FindByAddrString(TEST_ADDR_STR), nullptr);
    EXPECT_EQ(profile.FindByLcid(TEST_LCID, nullptr), nullptr);
}

HWTEST_F(HidHostProfileTest, HidHostProfile_FindByLcidWithoutChannel_004, TestSize.Level1)
{
    HidHostProfile &profile = HidHostProfile::GetInstance();
    ASSERT_NE(profile.GetOrCreateDevice(addr_), nullptr);
    /* No L2CAP channel is configured on a fresh session, so no lcid matches. */
    bool isControl = false;
    EXPECT_EQ(profile.FindByLcid(TEST_LCID, &isControl), nullptr);
    EXPECT_FALSE(isControl);
}

HWTEST_F(HidHostProfileTest, HidHostProfile_RemoveDevice_005, TestSize.Level1)
{
    HidHostProfile &profile = HidHostProfile::GetInstance();
    ASSERT_NE(profile.GetOrCreateDevice(addr_), nullptr);
    profile.RemoveDevice(TEST_ADDR_STR);
    EXPECT_EQ(profile.FindByAddrString(TEST_ADDR_STR), nullptr);
    EXPECT_EQ(profile.FindByAddr(addr_), nullptr);
}

HWTEST_F(HidHostProfileTest, HidHostProfile_PostTaskWithoutDispatcher_006, TestSize.Level1)
{
    bool ran = false;
    HidHostProfile::GetInstance().PostTask([&ran]() {
        ran = true;
    });
    /* Not started yet: the task must be dropped, not run inline. */
    EXPECT_FALSE(ran);
}

HWTEST_F(HidHostProfileTest, HidHostProfile_NotifyConnStateWithoutCallback_007, TestSize.Level1)
{
    HidHostProfile &profile = HidHostProfile::GetInstance();
    /* No callback registered before Init; the duplicate call exercises the
     * "report each state once" path and must not crash either. */
    profile.NotifyConnState(addr_, HidHostConnState::CONNECTED);
    profile.NotifyConnState(addr_, HidHostConnState::CONNECTED);
    profile.NotifyConnState(addr_, HidHostConnState::DISCONNECTED);
}
