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

#include <gtest/gtest.h>

#include "hid_device/BrHidDevice.h"

using namespace testing::ext;
using namespace OHOS::bluetooth;

namespace {
/* BrHidDevice keeps the raw callback pointer until Cleanup(), so it must outlive
 * the test body. Every case starts and ends with Cleanup() to reset the state. */
bthd_callbacks_t g_hidDeviceCallbacks = {};
}  // namespace

class BrHidDeviceProfileTest : public testing::Test {
protected:
    void SetUp() override
    {
        BrHidDevice::GetInstance().Cleanup();
    }

    void TearDown() override
    {
        BrHidDevice::GetInstance().Cleanup();
    }
};

HWTEST_F(BrHidDeviceProfileTest, BrHidDevice_InitNullCallbacks_001, TestSize.Level1)
{
    EXPECT_EQ(BrHidDevice::GetInstance().Init(nullptr), BT_STATUS_PARM_INVALID);
}

HWTEST_F(BrHidDeviceProfileTest, BrHidDevice_InitValidCallbacks_002, TestSize.Level1)
{
    EXPECT_EQ(BrHidDevice::GetInstance().Init(&g_hidDeviceCallbacks), BT_STATUS_SUCCESS);
}

HWTEST_F(BrHidDeviceProfileTest, BrHidDevice_RegisterAppBeforeInit_003, TestSize.Level1)
{
    bthd_app_param_t appParam = {};
    bthd_qos_param_t inQos = {};
    bthd_qos_param_t outQos = {};
    EXPECT_EQ(BrHidDevice::GetInstance().RegisterApp(&appParam, &inQos, &outQos), BT_STATUS_NOT_READY);
}

HWTEST_F(BrHidDeviceProfileTest, BrHidDevice_UnregisterAppNotRegistered_004, TestSize.Level1)
{
    EXPECT_EQ(BrHidDevice::GetInstance().UnregisterApp(), BT_STATUS_NOT_READY);
}

HWTEST_F(BrHidDeviceProfileTest, BrHidDevice_ConnectNullAddr_005, TestSize.Level1)
{
    /* A valid address is not used here: it would start a real ACL connection. */
    EXPECT_EQ(BrHidDevice::GetInstance().Connect(nullptr), BT_STATUS_PARM_INVALID);
}

HWTEST_F(BrHidDeviceProfileTest, BrHidDevice_SendReportNoChannel_006, TestSize.Level1)
{
    uint8_t report[] = { 0x01, 0x00, 0x00 };
    EXPECT_EQ(BrHidDevice::GetInstance().SendReport(BTHD_REPORT_TYPE_INPUT, 0, sizeof(report), report),
        BT_STATUS_NOT_READY);
    EXPECT_EQ(BrHidDevice::GetInstance().SendReport(BTHD_REPORT_TYPE_INPUT, 0, 0, nullptr), BT_STATUS_NOT_READY);
}

HWTEST_F(BrHidDeviceProfileTest, BrHidDevice_ReportErrorWithoutChannel_007, TestSize.Level1)
{
    /* Dispatcher is down: the task cannot be queued. */
    EXPECT_EQ(BrHidDevice::GetInstance().ReportError(0x04), BT_STATUS_NOT_READY);
}

HWTEST_F(BrHidDeviceProfileTest, BrHidDevice_VirtualCableUnplugWithoutLink_008, TestSize.Level1)
{
    EXPECT_EQ(BrHidDevice::GetInstance().VirtualCableUnplug(), BT_STATUS_NOT_READY);
}

HWTEST_F(BrHidDeviceProfileTest, BrHidDevice_DisconnectWithoutLink_009, TestSize.Level1)
{
    EXPECT_EQ(BrHidDevice::GetInstance().Disconnect(), BT_STATUS_NOT_READY);
}

HWTEST_F(BrHidDeviceProfileTest, BrHidDevice_CleanupResetsRegistration_010, TestSize.Level1)
{
    ASSERT_EQ(BrHidDevice::GetInstance().Init(&g_hidDeviceCallbacks), BT_STATUS_SUCCESS);
    BrHidDevice::GetInstance().Cleanup();

    /* After Cleanup the callback table is gone, so RegisterApp must be rejected
     * instead of touching L2CAP/SDP with a stale pointer. */
    bthd_app_param_t appParam = {};
    bthd_qos_param_t inQos = {};
    bthd_qos_param_t outQos = {};
    EXPECT_EQ(BrHidDevice::GetInstance().RegisterApp(&appParam, &inQos, &outQos), BT_STATUS_NOT_READY);
}
