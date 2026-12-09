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
#include "hfp_hf_defines.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpDefinesTest : public testing::Test {
public:
    HfpDefinesTest() = default;
    ~HfpDefinesTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpDefines001
 * @tc.name: NormalizeAddrKey_LowerCase
 * @tc.desc: NormalizeAddrKey converts uppercase address to lowercase.
 */
HWTEST_F(HfpDefinesTest, HfpDefines_UnitTest_NormalizeAddrKey_LowerCase, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpDefines_UnitTest_NormalizeAddrKey_LowerCase start";

    std::string key = NormalizeAddrKey("00:11:22:33:44:AA");
    EXPECT_EQ(key, "00:11:22:33:44:aa");

    GTEST_LOG_(INFO) << "HfpDefines_UnitTest_NormalizeAddrKey_LowerCase end";
}

/*
 * @tc.number: HfpDefines002
 * @tc.name: NormalizeAddrKey_AlreadyLowerCase
 * @tc.desc: NormalizeAddrKey keeps lowercase address unchanged.
 */
HWTEST_F(HfpDefinesTest, HfpDefines_UnitTest_NormalizeAddrKey_AlreadyLowerCase, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpDefines_UnitTest_NormalizeAddrKey_AlreadyLowerCase start";

    std::string key = NormalizeAddrKey("00:11:22:33:44:aa");
    EXPECT_EQ(key, "00:11:22:33:44:aa");

    GTEST_LOG_(INFO) << "HfpDefines_UnitTest_NormalizeAddrKey_AlreadyLowerCase end";
}

/*
 * @tc.number: HfpDefines003
 * @tc.name: NormalizeAddrKey_MixedCase
 * @tc.desc: NormalizeAddrKey converts mixed case address correctly.
 */
HWTEST_F(HfpDefinesTest, HfpDefines_UnitTest_NormalizeAddrKey_MixedCase, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpDefines_UnitTest_NormalizeAddrKey_MixedCase start";

    std::string key = NormalizeAddrKey("Ab:Cd:Ef:12:34:56");
    EXPECT_EQ(key, "ab:cd:ef:12:34:56");

    GTEST_LOG_(INFO) << "HfpDefines_UnitTest_NormalizeAddrKey_MixedCase end";
}

/*
 * @tc.number: HfpDefines004
 * @tc.name: AgFeatureMasks
 * @tc.desc: AG feature masks do not overlap unexpectedly.
 */
HWTEST_F(HfpDefinesTest, HfpDefines_UnitTest_AgFeatureMasks, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpDefines_UnitTest_AgFeatureMasks start";

    EXPECT_NE(HFP_AG_FEATURES_THREE_WAY & HFP_AG_FEATURES_ECNR, HFP_AG_FEATURES_THREE_WAY);
    EXPECT_NE(HFP_AG_FEATURES_VOICE_RECOGNITION & HFP_AG_FEATURES_IN_BAND_RING,
              HFP_AG_FEATURES_VOICE_RECOGNITION);

    GTEST_LOG_(INFO) << "HfpDefines_UnitTest_AgFeatureMasks end";
}

/*
 * @tc.number: HfpDefines005
 * @tc.name: HfFeatureMasks
 * @tc.desc: HF feature masks do not overlap unexpectedly.
 */
HWTEST_F(HfpDefinesTest, HfpDefines_UnitTest_HfFeatureMasks, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpDefines_UnitTest_HfFeatureMasks start";

    EXPECT_NE(HFP_HF_FEATURES_ECNR & HFP_HF_FEATURES_THREE_WAY, HFP_HF_FEATURES_ECNR);
    EXPECT_NE(HFP_HF_FEATURES_CODEC_NEGOTIATION & HFP_HF_FEATURES_ESCO,
              HFP_HF_FEATURES_CODEC_NEGOTIATION);

    GTEST_LOG_(INFO) << "HfpDefines_UnitTest_HfFeatureMasks end";
}

/*
 * @tc.number: HfpDefines006
 * @tc.name: DefaultFeaturesIncludeBasic
 * @tc.desc: Default HF features include basic capabilities.
 */
HWTEST_F(HfpDefinesTest, HfpDefines_UnitTest_DefaultFeaturesIncludeBasic, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpDefines_UnitTest_DefaultFeaturesIncludeBasic start";

    EXPECT_TRUE(HFP_HF_FEATURES_DEFAULT & HFP_HF_FEATURES_ECNR);
    EXPECT_TRUE(HFP_HF_FEATURES_DEFAULT & HFP_HF_FEATURES_THREE_WAY);
    EXPECT_TRUE(HFP_HF_FEATURES_DEFAULT & HFP_HF_FEATURES_CALLING_ID);

    GTEST_LOG_(INFO) << "HfpDefines_UnitTest_DefaultFeaturesIncludeBasic end";
}

}  // namespace bluetooth
}  // namespace OHOS
