/*
 * Copyright (C) 2026 Huawei Device Co., Ltd.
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
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "hfp_hf_rfcomm_connection.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpHfRfcommConnectionTest : public testing::Test {
public:
    HfpHfRfcommConnectionTest() = default;
    ~HfpHfRfcommConnectionTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override
    {
        HfpHfRfcommConnection::Init();
    }
    void TearDown() override
    {
        HfpHfRfcommConnection::CleanUp();
    }
};

/*
 * @tc.number: HfpHfRfcommConnection001
 * @tc.name: Init_ClearsMap
 * @tc.desc: Init clears the global device map.
 */
HWTEST_F(HfpHfRfcommConnectionTest, HfpHfRfcommConnection_UnitTest_Init_ClearsMap, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_Init_ClearsMap start";

    HfpHfRfcommConnection::AddConnectionDevice(1, "00:11:22:33:44:55");
    HfpHfRfcommConnection::Init();
    EXPECT_EQ(HfpHfRfcommConnection::GetRemoteAddressByHandle(1), "");

    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_Init_ClearsMap end";
}

/*
 * @tc.number: HfpHfRfcommConnection002
 * @tc.name: AddGetRemoveDevice
 * @tc.desc: Add, get and remove connection device from static map.
 */
HWTEST_F(HfpHfRfcommConnectionTest, HfpHfRfcommConnection_UnitTest_AddGetRemoveDevice, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_AddGetRemoveDevice start";

    HfpHfRfcommConnection::AddConnectionDevice(42, "AA:BB:CC:DD:EE:FF");
    EXPECT_EQ(HfpHfRfcommConnection::GetRemoteAddressByHandle(42), "AA:BB:CC:DD:EE:FF");

    HfpHfRfcommConnection::RemoveConnectionDevice(42);
    EXPECT_EQ(HfpHfRfcommConnection::GetRemoteAddressByHandle(42), "");

    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_AddGetRemoveDevice end";
}

/*
 * @tc.number: HfpHfRfcommConnection003
 * @tc.name: GetRemoteAddressByHandle_NotFound
 * @tc.desc: Returns empty string when handle is not in map.
 */
HWTEST_F(HfpHfRfcommConnectionTest, HfpHfRfcommConnection_UnitTest_GetRemoteAddressByHandle_NotFound, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_GetRemoteAddressByHandle_NotFound start";

    EXPECT_EQ(HfpHfRfcommConnection::GetRemoteAddressByHandle(999), "");

    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_GetRemoteAddressByHandle_NotFound end";
}

/*
 * @tc.number: HfpHfRfcommConnection004
 * @tc.name: SetAndGetConnectionHandle
 * @tc.desc: Connection handle getter and setter work correctly.
 */
HWTEST_F(HfpHfRfcommConnectionTest, HfpHfRfcommConnection_UnitTest_SetAndGetConnectionHandle, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_SetAndGetConnectionHandle start";

    HfpHfRfcommConnection conn(nullptr);
    conn.SetConnectionHandle(123);
    EXPECT_EQ(conn.GetConnectionHandle(), 123);

    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_SetAndGetConnectionHandle end";
}

/*
 * @tc.number: HfpHfRfcommConnection005
 * @tc.name: SetAndGetRemoteScn
 * @tc.desc: Remote SCN getter and setter work correctly.
 */
HWTEST_F(HfpHfRfcommConnectionTest, HfpHfRfcommConnection_UnitTest_SetAndGetRemoteScn, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_SetAndGetRemoteScn start";

    HfpHfRfcommConnection conn(nullptr);
    conn.SetRemoteScn(5);
    EXPECT_EQ(conn.GetRemoteScn(), 5);

    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_SetAndGetRemoteScn end";
}

/*
 * @tc.number: HfpHfRfcommConnection006
 * @tc.name: SetRemoteAddr_NoCrash
 * @tc.desc: SetRemoteAddr stores address without crash.
 */
HWTEST_F(HfpHfRfcommConnectionTest, HfpHfRfcommConnection_UnitTest_SetRemoteAddr_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_SetRemoteAddr_NoCrash start";

    HfpHfRfcommConnection conn(nullptr);
    conn.SetRemoteAddr("00:11:22:33:44:55");

    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_SetRemoteAddr_NoCrash end";
}

/*
 * @tc.number: HfpHfRfcommConnection007
 * @tc.name: AddDuplicateHandleOverwrites
 * @tc.desc: Adding a device with duplicate handle overwrites the previous entry.
 */
HWTEST_F(HfpHfRfcommConnectionTest, HfpHfRfcommConnection_UnitTest_AddDuplicateHandleOverwrites, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_AddDuplicateHandleOverwrites start";

    HfpHfRfcommConnection::AddConnectionDevice(10, "00:11:22:33:44:55");
    HfpHfRfcommConnection::AddConnectionDevice(10, "AA:BB:CC:DD:EE:FF");
    EXPECT_EQ(HfpHfRfcommConnection::GetRemoteAddressByHandle(10), "AA:BB:CC:DD:EE:FF");

    GTEST_LOG_(INFO) << "HfpHfRfcommConnection_UnitTest_AddDuplicateHandleOverwrites end";
}

}  // namespace bluetooth
}  // namespace OHOS
