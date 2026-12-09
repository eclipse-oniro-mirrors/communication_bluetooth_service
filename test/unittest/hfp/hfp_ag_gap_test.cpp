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
#include "hfp_ag_gap_client.h"
#include "hfp_ag_gap_server.h"
#include "hfp_ag_defines.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpAgGapTest : public testing::Test {
public:
    HfpAgGapTest() = default;
    ~HfpAgGapTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpAgGap001
 * @tc.name: DefaultConstructionValueInit
 * @tc.desc: GapClient default construction value-initialises securityInfo_ to all-zero.
 */
HWTEST_F(HfpAgGapTest, HfpAgGap_UnitTest_DefaultConstruction, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgGap_UnitTest_DefaultConstruction start";

    HfpAgGapClient client;
    EXPECT_TRUE(client.IsSecurityInfoEmpty());

    GTEST_LOG_(INFO) << "HfpAgGap_UnitTest_DefaultConstruction end";
}

}  // namespace bluetooth
}  // namespace OHOS
