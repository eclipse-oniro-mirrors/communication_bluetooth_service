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
#include "hfp_ag_sdp_client.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpAgSdpClientTest : public testing::Test {
public:
    HfpAgSdpClientTest() = default;
    ~HfpAgSdpClientTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpAgSdpClient001
 * @tc.name: GetRemoteSdpInfo_Default
 * @tc.desc: Default remote SDP info has zero fields.
 */
HWTEST_F(HfpAgSdpClientTest, HfpAgSdpClient_UnitTest_GetRemoteSdpInfo_Default, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgSdpClient_UnitTest_GetRemoteSdpInfo_Default start";

    HfpAgSdpClient client;
    auto info = client.GetRemoteSdpInfo();
    EXPECT_EQ(info.remoteServerChannelNumber, 0U);
    EXPECT_EQ(info.remoteVersion, 0U);
    EXPECT_EQ(info.remoteFeatures, 0U);
    EXPECT_EQ(info.proto, BtProfileProto::HFP);

    GTEST_LOG_(INFO) << "HfpAgSdpClient_UnitTest_GetRemoteSdpInfo_Default end";
}

}  // namespace bluetooth
}  // namespace OHOS
