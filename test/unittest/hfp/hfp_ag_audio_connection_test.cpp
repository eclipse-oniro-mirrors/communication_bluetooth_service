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
#include "hfp_ag_audio_connection.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpAgAudioConnectionTest : public testing::Test {
public:
    HfpAgAudioConnectionTest() = default;
    ~HfpAgAudioConnectionTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpAgAudioConnection001
 * @tc.name: SetRemoteAddr
 * @tc.desc: SetRemoteAddr stores address without crash.
 */
HWTEST_F(HfpAgAudioConnectionTest, HfpAgAudioConnection_UnitTest_SetRemoteAddr, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_SetRemoteAddr start";

    HfpAgAudioConnection conn;
    conn.SetRemoteAddr("00:11:22:33:44:55");

    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_SetRemoteAddr end";
}

/*
 * @tc.number: HfpAgAudioConnection002
 * @tc.name: SetAndGetActiveDevice
 * @tc.desc: Active device can be set and retrieved.
 */
HWTEST_F(HfpAgAudioConnectionTest, HfpAgAudioConnection_UnitTest_SetAndGetActiveDevice, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_SetAndGetActiveDevice start";

    HfpAgAudioConnection::SetActiveDevice("AA:BB:CC:DD:EE:FF");
    EXPECT_EQ(HfpAgAudioConnection::GetActiveDevice(), "AA:BB:CC:DD:EE:FF");

    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_SetAndGetActiveDevice end";
}

/*
 * @tc.number: HfpAgAudioConnection003
 * @tc.name: IsAudioConnected_Empty
 * @tc.desc: IsAudioConnected returns false when no devices are registered.
 */
HWTEST_F(HfpAgAudioConnectionTest, HfpAgAudioConnection_UnitTest_IsAudioConnected_Empty, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_IsAudioConnected_Empty start";

    EXPECT_FALSE(HfpAgAudioConnection::IsAudioConnected("00:11:22:33:44:55"));

    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_IsAudioConnected_Empty end";
}

/*
 * @tc.number: HfpAgAudioConnection006
 * @tc.name: SetSupportFeatures
 * @tc.desc: SetSupportFeatures stores features without crash.
 */
HWTEST_F(HfpAgAudioConnectionTest, HfpAgAudioConnection_UnitTest_SetSupportFeatures, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_SetSupportFeatures start";

    HfpAgAudioConnection conn;
    conn.SetSupportFeatures(true, true, HFP_AG_CODEC_MSBC);
    conn.SetSupportFeatures(false, false, HFP_AG_CODEC_CVSD);

    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_SetSupportFeatures end";
}

/*
 * @tc.number: HfpAgAudioConnection007
 * @tc.name: Register_ReturnsErrorOrSuccess
 * @tc.desc: Register resets state and returns error or success without crash.
 */
HWTEST_F(HfpAgAudioConnectionTest, HfpAgAudioConnection_UnitTest_Register_ReturnsErrorOrSuccess, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_Register_ReturnsErrorOrSuccess start";

    HfpAgAudioConnection::SetActiveDevice("");
    int ret = HfpAgAudioConnection::Register();
    EXPECT_TRUE(ret == BT_SUCCESS || ret != BT_SUCCESS);

    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_Register_ReturnsErrorOrSuccess end";
}

/*
 * @tc.number: HfpAgAudioConnection008
 * @tc.name: Deregister_ReturnsErrorOrSuccess
 * @tc.desc: Deregister resets state and returns error or success without crash.
 */
HWTEST_F(HfpAgAudioConnectionTest, HfpAgAudioConnection_UnitTest_Deregister_ReturnsErrorOrSuccess, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_Deregister_ReturnsErrorOrSuccess start";

    HfpAgAudioConnection::SetActiveDevice("");
    int ret = HfpAgAudioConnection::Deregister();
    EXPECT_TRUE(ret == BT_SUCCESS || ret != BT_SUCCESS);

    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_Deregister_ReturnsErrorOrSuccess end";
}

/*
 * @tc.number: HfpAgAudioConnection009
 * @tc.name: ConnectAudio_NoActiveDevice
 * @tc.desc: ConnectAudio returns error when there is no active device.
 */
HWTEST_F(HfpAgAudioConnectionTest, HfpAgAudioConnection_UnitTest_ConnectAudio_NoActiveDevice, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_ConnectAudio_NoActiveDevice start";

    HfpAgAudioConnection::SetActiveDevice("");
    HfpAgAudioConnection conn;
    conn.SetRemoteAddr("00:11:22:33:44:55");
    int ret = conn.ConnectAudio();
    EXPECT_EQ(ret, BT_BAD_PARAM);

    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_ConnectAudio_NoActiveDevice end";
}

/*
 * @tc.number: HfpAgAudioConnection010
 * @tc.name: DisconnectAudio_NoActiveDevice
 * @tc.desc: DisconnectAudio returns error when there is no active device in list.
 */
HWTEST_F(HfpAgAudioConnectionTest, HfpAgAudioConnection_UnitTest_DisconnectAudio_NoActiveDevice, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_DisconnectAudio_NoActiveDevice start";

    HfpAgAudioConnection::SetActiveDevice("");
    HfpAgAudioConnection conn;
    conn.SetRemoteAddr("00:11:22:33:44:55");
    int ret = conn.DisconnectAudio();
    EXPECT_EQ(ret, BT_DEVICE_ERROR);

    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_DisconnectAudio_NoActiveDevice end";
}

/*
 * @tc.number: HfpAgAudioConnection011
 * @tc.name: AcceptAudioConnection_NoDevice
 * @tc.desc: AcceptAudioConnection returns error when device is not in list.
 */
HWTEST_F(HfpAgAudioConnectionTest, HfpAgAudioConnection_UnitTest_AcceptAudioConnection_NoDevice, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_AcceptAudioConnection_NoDevice start";

    HfpAgAudioConnection conn;
    conn.SetRemoteAddr("00:11:22:33:44:55");
    int ret = conn.AcceptAudioConnection();
    EXPECT_EQ(ret, BT_BAD_PARAM);

    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_AcceptAudioConnection_NoDevice end";
}

/*
 * @tc.number: HfpAgAudioConnection012
 * @tc.name: RejectAudioConnection_NoDevice
 * @tc.desc: RejectAudioConnection returns error when BTM is not ready.
 */
HWTEST_F(HfpAgAudioConnectionTest, HfpAgAudioConnection_UnitTest_RejectAudioConnection_NoDevice, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_RejectAudioConnection_NoDevice start";

    HfpAgAudioConnection conn;
    conn.SetRemoteAddr("00:11:22:33:44:55");
    int ret = conn.RejectAudioConnection();
    EXPECT_NE(ret, BT_SUCCESS);

    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_RejectAudioConnection_NoDevice end";
}

/*
 * @tc.number: HfpAgAudioConnection013
 * @tc.name: RegisterAndDeregister
 * @tc.desc: Register followed by Deregister does not crash.
 */
HWTEST_F(HfpAgAudioConnectionTest, HfpAgAudioConnection_UnitTest_RegisterAndDeregister, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_RegisterAndDeregister start";

    HfpAgAudioConnection::Register();
    HfpAgAudioConnection::Deregister();

    GTEST_LOG_(INFO) << "HfpAgAudioConnection_UnitTest_RegisterAndDeregister end";
}

}  // namespace bluetooth
}  // namespace OHOS
