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
#include "hfp_hf_data_connection_server.h"
#include "hfp_hf_defines.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpHfDataConnectionServerTest : public testing::Test {
public:
    HfpHfDataConnectionServerTest() = default;
    ~HfpHfDataConnectionServerTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpHfDataConnectionServer001
 * @tc.name: GetInstance
 * @tc.desc: GetInstance returns consistent singleton reference.
 */
HWTEST_F(HfpHfDataConnectionServerTest, HfpHfDataConnectionServer_UnitTest_GetInstance, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfDataConnectionServer_UnitTest_GetInstance start";

    auto &instance1 = HfpHfDataConnectionServer::GetInstance();
    auto &instance2 = HfpHfDataConnectionServer::GetInstance();
    EXPECT_EQ(&instance1, &instance2);

    GTEST_LOG_(INFO) << "HfpHfDataConnectionServer_UnitTest_GetInstance end";
}

}  // namespace bluetooth
}  // namespace OHOS
