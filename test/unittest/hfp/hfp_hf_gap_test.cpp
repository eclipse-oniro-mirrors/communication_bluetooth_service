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
#include "hfp_hf_gap_client.h"
#include "hfp_hf_gap_server.h"
#include "hfp_hf_defines.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpHfGapTest : public testing::Test {
public:
    HfpHfGapTest() = default;
    ~HfpHfGapTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpHfGap001
 * @tc.name: DefaultConstructionValueInit
 * @tc.desc: GapClient default construction value-initialises securityInfo_ to all-zero.
 */
HWTEST_F(HfpHfGapTest, HfpHfGap_UnitTest_DefaultConstruction, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfGap_UnitTest_DefaultConstruction start";

    HfpHfGapClient client;
    EXPECT_TRUE(client.IsSecurityInfoEmpty());

    GTEST_LOG_(INFO) << "HfpHfGap_UnitTest_DefaultConstruction end";
}

}  // namespace bluetooth
}  // namespace OHOS
