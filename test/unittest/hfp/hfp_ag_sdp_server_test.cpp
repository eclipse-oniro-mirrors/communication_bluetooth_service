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
#include "hfp_ag_defines.h"
#include "hfp_ag_sdp_server.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpAgSdpServerTest : public testing::Test {
public:
    HfpAgSdpServerTest() = default;
    ~HfpAgSdpServerTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpAgSdpServer001
 * @tc.name: GetInstance
 * @tc.desc: Singleton pattern returns same instance.
 */
HWTEST_F(HfpAgSdpServerTest, HfpAgSdpServer_UnitTest_GetInstance, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgSdpServer_UnitTest_GetInstance start";

    HfpAgSdpServer &instance1 = HfpAgSdpServer::GetInstance();
    HfpAgSdpServer &instance2 = HfpAgSdpServer::GetInstance();
    EXPECT_EQ(&instance1, &instance2);

    GTEST_LOG_(INFO) << "HfpAgSdpServer_UnitTest_GetInstance end";
}

/*
 * @tc.number: HfpAgSdpServer002
 * @tc.name: RegisterSdpService_ZeroScn
 * @tc.desc: RegisterSdpService with scn=0 returns HFP_AG_FAILURE.
 */
HWTEST_F(HfpAgSdpServerTest, HfpAgSdpServer_UnitTest_RegisterSdpService_ZeroScn, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgSdpServer_UnitTest_RegisterSdpService_ZeroScn start";

    int ret = HfpAgSdpServer::GetInstance().RegisterSdpService(0);
    EXPECT_EQ(ret, HFP_AG_FAILURE);

    GTEST_LOG_(INFO) << "HfpAgSdpServer_UnitTest_RegisterSdpService_ZeroScn end";
}

}  // namespace bluetooth
}  // namespace OHOS
