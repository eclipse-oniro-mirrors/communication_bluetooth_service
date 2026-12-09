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
#include "hfp_ag_data_connection.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpAgDataConnectionTest : public testing::Test {
public:
    HfpAgDataConnectionTest() = default;
    ~HfpAgDataConnectionTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpAgDataConnection001
 * @tc.name: GetSetRole
 * @tc.desc: Role getter and setter work correctly.
 */
HWTEST_F(HfpAgDataConnectionTest, HfpAgDataConnection_UnitTest_GetSetRole, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_GetSetRole start";

    HfpAgDataConnection conn;
    conn.SetRole(HFP_AG_INITIATOR);
    EXPECT_EQ(conn.GetRole(), HFP_AG_INITIATOR);
    conn.SetRole(HFP_AG_ACCEPTOR);
    EXPECT_EQ(conn.GetRole(), HFP_AG_ACCEPTOR);

    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_GetSetRole end";
}

/*
 * @tc.number: HfpAgDataConnection002
 * @tc.name: GetSetProto
 * @tc.desc: Protocol getter and setter work correctly.
 */
HWTEST_F(HfpAgDataConnectionTest, HfpAgDataConnection_UnitTest_GetSetProto, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_GetSetProto start";

    HfpAgDataConnection conn;
    conn.SetProto(BtProfileProto::HFP);
    EXPECT_EQ(conn.GetProto(), BtProfileProto::HFP);

    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_GetSetProto end";
}

/*
 * @tc.number: HfpAgDataConnection003
 * @tc.name: SetRemoteAddr
 * @tc.desc: SetRemoteAddr stores address without crash.
 */
HWTEST_F(HfpAgDataConnectionTest, HfpAgDataConnection_UnitTest_SetRemoteAddr, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_SetRemoteAddr start";

    HfpAgDataConnection conn;
    conn.SetRemoteAddr("00:11:22:33:44:55");

    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_SetRemoteAddr end";
}

/*
 * @tc.number: HfpAgDataConnection004
 * @tc.name: SetSlcConnectState
 * @tc.desc: SetSlcConnectState does not crash.
 */
HWTEST_F(HfpAgDataConnectionTest, HfpAgDataConnection_UnitTest_SetSlcConnectState, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_SetSlcConnectState start";

    HfpAgDataConnection conn;
    conn.SetSlcConnectState(true);
    conn.SetSlcConnectState(false);

    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_SetSlcConnectState end";
}

/*
 * @tc.number: HfpAgDataConnection005
 * @tc.name: SetSdpInfo
 * @tc.desc: SetSdpInfo stores SDP info without crash.
 */
HWTEST_F(HfpAgDataConnectionTest, HfpAgDataConnection_UnitTest_SetSdpInfo, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_SetSdpInfo start";

    HfpAgDataConnection conn;
    HfpAgRemoteSdpInfo sdpInfo {};
    sdpInfo.remoteServerChannelNumber = 5;
    sdpInfo.proto = BtProfileProto::HFP;
    conn.SetSdpInfo(sdpInfo);

    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_SetSdpInfo end";
}

/*
 * @tc.number: HfpAgDataConnection006
 * @tc.name: GetLocalFeatures
 * @tc.desc: GetLocalFeatures returns default AG features.
 */
HWTEST_F(HfpAgDataConnectionTest, HfpAgDataConnection_UnitTest_GetLocalFeatures, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_GetLocalFeatures start";

    uint32_t features = HfpAgDataConnection::GetLocalFeatures();
    EXPECT_NE(features, 0U);
    EXPECT_TRUE((features & HFP_AG_FEATURES_CODEC_NEGOTIATION) != 0);

    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_GetLocalFeatures end";
}

/*
 * @tc.number: HfpAgDataConnection007
 * @tc.name: IsCodecNegotiationSupportDefault
 * @tc.desc: Default remote features do not support codec negotiation.
 */
HWTEST_F(HfpAgDataConnectionTest, HfpAgDataConnection_UnitTest_IsCodecNegotiationSupportDefault, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_IsCodecNegotiationSupportDefault start";

    HfpAgDataConnection conn;
    EXPECT_FALSE(conn.IsCodecNegotiationSupport());

    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_IsCodecNegotiationSupportDefault end";
}

/*
 * @tc.number: HfpAgDataConnection008
 * @tc.name: IsEscoS4SupportDefault
 * @tc.desc: Default remote features do not support eSCO S4.
 */
HWTEST_F(HfpAgDataConnectionTest, HfpAgDataConnection_UnitTest_IsEscoS4SupportDefault, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_IsEscoS4SupportDefault start";

    HfpAgDataConnection conn;
    EXPECT_FALSE(conn.IsEscoS4Support());

    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_IsEscoS4SupportDefault end";
}

/*
 * @tc.number: HfpAgDataConnection009
 * @tc.name: GetRemoteScnDefault
 * @tc.desc: Default remote SCN is zero before SDP.
 */
HWTEST_F(HfpAgDataConnectionTest, HfpAgDataConnection_UnitTest_GetRemoteScnDefault, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_GetRemoteScnDefault start";

    HfpAgDataConnection conn;
    EXPECT_EQ(conn.GetRemoteScn(), 0U);

    GTEST_LOG_(INFO) << "HfpAgDataConnection_UnitTest_GetRemoteScnDefault end";
}

}  // namespace bluetooth
}  // namespace OHOS
