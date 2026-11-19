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
#include "hfp_hf_defines.h"
#include "hfp_hf_sdp_server.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpHfSdpServerTest : public testing::Test {
public:
    HfpHfSdpServerTest() = default;
    ~HfpHfSdpServerTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpHfSdpServer001
 * @tc.name: GetInstance
 * @tc.desc: Singleton pattern returns same instance.
 */
HWTEST_F(HfpHfSdpServerTest, HfpHfSdpServer_UnitTest_GetInstance, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfSdpServer_UnitTest_GetInstance start";

    HfpHfSdpServer &instance1 = HfpHfSdpServer::GetInstance();
    HfpHfSdpServer &instance2 = HfpHfSdpServer::GetInstance();
    EXPECT_EQ(&instance1, &instance2);

    GTEST_LOG_(INFO) << "HfpHfSdpServer_UnitTest_GetInstance end";
}

/*
 * @tc.number: HfpHfSdpServer002
 * @tc.name: RegisterSdpService_ZeroScn
 * @tc.desc: RegisterSdpService with scn=0 returns HFP_HF_FAILURE.
 */
HWTEST_F(HfpHfSdpServerTest, HfpHfSdpServer_UnitTest_RegisterSdpService_ZeroScn, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfSdpServer_UnitTest_RegisterSdpService_ZeroScn start";

    int ret = HfpHfSdpServer::GetInstance().RegisterSdpService(0);
    EXPECT_EQ(ret, HFP_HF_FAILURE);

    GTEST_LOG_(INFO) << "HfpHfSdpServer_UnitTest_RegisterSdpService_ZeroScn end";
}

}  // namespace bluetooth
}  // namespace OHOS
