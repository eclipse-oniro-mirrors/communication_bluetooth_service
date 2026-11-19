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
#include "hfp_ag_rfcomm_connection.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpAgRfcommConnectionTest : public testing::Test {
public:
    HfpAgRfcommConnectionTest() = default;
    ~HfpAgRfcommConnectionTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override
    {
        HfpAgRfcommConnection::Init();
    }
    void TearDown() override
    {
        HfpAgRfcommConnection::CleanUp();
    }
};

/*
 * @tc.number: HfpAgRfcommConnection001
 * @tc.name: Init_ClearsMap
 * @tc.desc: Init clears the global device map.
 */
HWTEST_F(HfpAgRfcommConnectionTest, HfpAgRfcommConnection_UnitTest_Init_ClearsMap, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_Init_ClearsMap start";

    HfpAgRfcommConnection::AddConnectionDevice(1, "00:11:22:33:44:55");
    HfpAgRfcommConnection::Init();
    EXPECT_EQ(HfpAgRfcommConnection::GetRemoteAddressByHandle(1), "");

    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_Init_ClearsMap end";
}

/*
 * @tc.number: HfpAgRfcommConnection002
 * @tc.name: AddGetRemoveDevice
 * @tc.desc: Add, get and remove connection device from static map.
 */
HWTEST_F(HfpAgRfcommConnectionTest, HfpAgRfcommConnection_UnitTest_AddGetRemoveDevice, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_AddGetRemoveDevice start";

    HfpAgRfcommConnection::AddConnectionDevice(42, "AA:BB:CC:DD:EE:FF");
    EXPECT_EQ(HfpAgRfcommConnection::GetRemoteAddressByHandle(42), "AA:BB:CC:DD:EE:FF");

    HfpAgRfcommConnection::RemoveConnectionDevice(42);
    EXPECT_EQ(HfpAgRfcommConnection::GetRemoteAddressByHandle(42), "");

    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_AddGetRemoveDevice end";
}

/*
 * @tc.number: HfpAgRfcommConnection003
 * @tc.name: GetRemoteAddressByHandle_NotFound
 * @tc.desc: Returns empty string when handle is not in map.
 */
HWTEST_F(HfpAgRfcommConnectionTest, HfpAgRfcommConnection_UnitTest_GetRemoteAddressByHandle_NotFound, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_GetRemoteAddressByHandle_NotFound start";

    EXPECT_EQ(HfpAgRfcommConnection::GetRemoteAddressByHandle(999), "");

    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_GetRemoteAddressByHandle_NotFound end";
}

/*
 * @tc.number: HfpAgRfcommConnection004
 * @tc.name: SetAndGetConnectionHandle
 * @tc.desc: Connection handle getter and setter work correctly.
 */
HWTEST_F(HfpAgRfcommConnectionTest, HfpAgRfcommConnection_UnitTest_SetAndGetConnectionHandle, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_SetAndGetConnectionHandle start";

    HfpAgRfcommConnection conn(nullptr);
    conn.SetConnectionHandle(123);
    EXPECT_EQ(conn.GetConnectionHandle(), 123);

    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_SetAndGetConnectionHandle end";
}

/*
 * @tc.number: HfpAgRfcommConnection005
 * @tc.name: SetAndGetRemoteScn
 * @tc.desc: Remote SCN getter and setter work correctly.
 */
HWTEST_F(HfpAgRfcommConnectionTest, HfpAgRfcommConnection_UnitTest_SetAndGetRemoteScn, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_SetAndGetRemoteScn start";

    HfpAgRfcommConnection conn(nullptr);
    conn.SetRemoteScn(5);
    EXPECT_EQ(conn.GetRemoteScn(), 5);

    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_SetAndGetRemoteScn end";
}

/*
 * @tc.number: HfpAgRfcommConnection006
 * @tc.name: SetRemoteAddr_NoCrash
 * @tc.desc: SetRemoteAddr stores address without crash.
 */
HWTEST_F(HfpAgRfcommConnectionTest, HfpAgRfcommConnection_UnitTest_SetRemoteAddr_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_SetRemoteAddr_NoCrash start";

    HfpAgRfcommConnection conn(nullptr);
    conn.SetRemoteAddr("00:11:22:33:44:55");

    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_SetRemoteAddr_NoCrash end";
}

/*
 * @tc.number: HfpAgRfcommConnection007
 * @tc.name: AddDuplicateHandleOverwrites
 * @tc.desc: Adding a device with duplicate handle overwrites the previous entry.
 */
HWTEST_F(HfpAgRfcommConnectionTest, HfpAgRfcommConnection_UnitTest_AddDuplicateHandleOverwrites, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_AddDuplicateHandleOverwrites start";

    HfpAgRfcommConnection::AddConnectionDevice(10, "00:11:22:33:44:55");
    HfpAgRfcommConnection::AddConnectionDevice(10, "AA:BB:CC:DD:EE:FF");
    EXPECT_EQ(HfpAgRfcommConnection::GetRemoteAddressByHandle(10), "AA:BB:CC:DD:EE:FF");

    GTEST_LOG_(INFO) << "HfpAgRfcommConnection_UnitTest_AddDuplicateHandleOverwrites end";
}

}  // namespace bluetooth
}  // namespace OHOS
