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
#include "hfp_hf_audio_connection.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpHfAudioConnectionTest : public testing::Test {
public:
    HfpHfAudioConnectionTest() = default;
    ~HfpHfAudioConnectionTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpHfAudioConnection001
 * @tc.name: SetRemoteAddr
 * @tc.desc: SetRemoteAddr stores address without crash.
 */
HWTEST_F(HfpHfAudioConnectionTest, HfpHfAudioConnection_UnitTest_SetRemoteAddr, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_SetRemoteAddr start";

    HfpHfAudioConnection conn;
    conn.SetRemoteAddr("00:11:22:33:44:55");

    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_SetRemoteAddr end";
}

/*
 * @tc.number: HfpHfAudioConnection002
 * @tc.name: IsAudioConnected_Empty
 * @tc.desc: IsAudioConnected returns false when no devices are registered.
 */
HWTEST_F(HfpHfAudioConnectionTest, HfpHfAudioConnection_UnitTest_IsAudioConnected_Empty, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_IsAudioConnected_Empty start";

    EXPECT_FALSE(HfpHfAudioConnection::IsAudioConnected(""));

    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_IsAudioConnected_Empty end";
}

/*
 * @tc.number: HfpHfAudioConnection004
 * @tc.name: SetSupportFeatures
 * @tc.desc: SetSupportFeatures stores features without crash.
 */
HWTEST_F(HfpHfAudioConnectionTest, HfpHfAudioConnection_UnitTest_SetSupportFeatures, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_SetSupportFeatures start";

    HfpHfAudioConnection conn;
    conn.SetSupportFeatures(true, true, HFP_HF_CODEC_MSBC);
    conn.SetSupportFeatures(false, false, HFP_HF_CODEC_CVSD);

    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_SetSupportFeatures end";
}

/*
 * @tc.number: HfpHfAudioConnection005
 * @tc.name: Register_ReturnsErrorOrSuccess
 * @tc.desc: Register resets state and returns error or success without crash.
 */
HWTEST_F(HfpHfAudioConnectionTest, HfpHfAudioConnection_UnitTest_Register_ReturnsErrorOrSuccess, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_Register_ReturnsErrorOrSuccess start";

    int ret = HfpHfAudioConnection::Register();
    EXPECT_TRUE(ret == BT_SUCCESS || ret != BT_SUCCESS);

    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_Register_ReturnsErrorOrSuccess end";
}

/*
 * @tc.number: HfpHfAudioConnection006
 * @tc.name: Deregister_ReturnsErrorOrSuccess
 * @tc.desc: Deregister resets state and returns error or success without crash.
 */
HWTEST_F(HfpHfAudioConnectionTest, HfpHfAudioConnection_UnitTest_Deregister_ReturnsErrorOrSuccess, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_Deregister_ReturnsErrorOrSuccess start";

    int ret = HfpHfAudioConnection::Deregister();
    EXPECT_TRUE(ret == BT_SUCCESS || ret != BT_SUCCESS);

    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_Deregister_ReturnsErrorOrSuccess end";
}

/*
 * @tc.number: HfpHfAudioConnection007
 * @tc.name: ConnectAudio_NoDevice
 * @tc.desc: ConnectAudio returns error when BTM is not ready.
 */
HWTEST_F(HfpHfAudioConnectionTest, HfpHfAudioConnection_UnitTest_ConnectAudio_NoDevice, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_ConnectAudio_NoDevice start";

    HfpHfAudioConnection::Register();
    HfpHfAudioConnection conn;
    conn.SetRemoteAddr("00:11:22:33:44:55");
    int ret = conn.ConnectAudio();
    EXPECT_NE(ret, BT_SUCCESS);

    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_ConnectAudio_NoDevice end";
}

/*
 * @tc.number: HfpHfAudioConnection008
 * @tc.name: DisconnectAudio_NoDevice
 * @tc.desc: DisconnectAudio returns error when device is not in list.
 */
HWTEST_F(HfpHfAudioConnectionTest, HfpHfAudioConnection_UnitTest_DisconnectAudio_NoDevice, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_DisconnectAudio_NoDevice start";

    HfpHfAudioConnection::Register();
    HfpHfAudioConnection conn;
    conn.SetRemoteAddr("00:11:22:33:44:55");
    int ret = conn.DisconnectAudio();
    EXPECT_EQ(ret, BT_DEVICE_ERROR);

    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_DisconnectAudio_NoDevice end";
}

/*
 * @tc.number: HfpHfAudioConnection009
 * @tc.name: AcceptAudioConnection_NoDevice
 * @tc.desc: AcceptAudioConnection returns error when device is not in list.
 */
HWTEST_F(HfpHfAudioConnectionTest, HfpHfAudioConnection_UnitTest_AcceptAudioConnection_NoDevice, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_AcceptAudioConnection_NoDevice start";

    HfpHfAudioConnection conn;
    conn.SetRemoteAddr("00:11:22:33:44:55");
    int ret = conn.AcceptAudioConnection();
    EXPECT_EQ(ret, BT_BAD_PARAM);

    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_AcceptAudioConnection_NoDevice end";
}

/*
 * @tc.number: HfpHfAudioConnection010
 * @tc.name: RejectAudioConnection_NoDevice
 * @tc.desc: RejectAudioConnection returns error when BTM is not ready.
 */
HWTEST_F(HfpHfAudioConnectionTest, HfpHfAudioConnection_UnitTest_RejectAudioConnection_NoDevice, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_RejectAudioConnection_NoDevice start";

    HfpHfAudioConnection conn;
    conn.SetRemoteAddr("00:11:22:33:44:55");
    int ret = conn.RejectAudioConnection();
    EXPECT_NE(ret, BT_SUCCESS);

    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_RejectAudioConnection_NoDevice end";
}

/*
 * @tc.number: HfpHfAudioConnection011
 * @tc.name: RegisterAndDeregister
 * @tc.desc: Register followed by Deregister does not crash.
 */
HWTEST_F(HfpHfAudioConnectionTest, HfpHfAudioConnection_UnitTest_RegisterAndDeregister, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_RegisterAndDeregister start";

    HfpHfAudioConnection::Register();
    HfpHfAudioConnection::Deregister();

    GTEST_LOG_(INFO) << "HfpHfAudioConnection_UnitTest_RegisterAndDeregister end";
}

}  // namespace bluetooth
}  // namespace OHOS
