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
#include "hfp_hf_rfcomm_connection_server.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpHfRfcommConnectionServerTest : public testing::Test {
public:
    HfpHfRfcommConnectionServerTest() = default;
    ~HfpHfRfcommConnectionServerTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpHfRfcommConnectionServer001
 * @tc.name: DefaultScnIsZero
 * @tc.desc: Default local SCN is zero before assignment.
 */
HWTEST_F(HfpHfRfcommConnectionServerTest, HfpHfRfcommConnectionServer_UnitTest_DefaultScnIsZero, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfRfcommConnectionServer_UnitTest_DefaultScnIsZero start";

    HfpHfRfcommConnectionServer server;
    EXPECT_EQ(server.GetLocalScn(), 0U);

    GTEST_LOG_(INFO) << "HfpHfRfcommConnectionServer_UnitTest_DefaultScnIsZero end";
}

}  // namespace bluetooth
}  // namespace OHOS
