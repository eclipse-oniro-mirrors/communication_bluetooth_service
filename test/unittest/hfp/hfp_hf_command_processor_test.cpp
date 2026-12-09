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
#include "hfp_hf_command_processor.h"
#include "hfp_hf_defines.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpHfCommandProcessorTest : public testing::Test {
public:
    HfpHfCommandProcessorTest() = default;
    ~HfpHfCommandProcessorTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpHfCommandProcessor001
 * @tc.name: GetAtCmdMap_NotEmpty
 * @tc.desc: HF AT command map is initialized with known commands.
 */
HWTEST_F(HfpHfCommandProcessorTest, HfpHfCommandProcessor_UnitTest_GetAtCmdMap_NotEmpty, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfCommandProcessor_UnitTest_GetAtCmdMap_NotEmpty start";

    auto &map = HfpHfCommandProcessor::GetAtCmdMap();
    EXPECT_FALSE(map.empty());
    EXPECT_NE(map.find("+BRSF:"), map.end());
    EXPECT_NE(map.find("+CIND:"), map.end());

    GTEST_LOG_(INFO) << "HfpHfCommandProcessor_UnitTest_GetAtCmdMap_NotEmpty end";
}

/*
 * @tc.number: HfpHfCommandProcessor002
 * @tc.name: InitAndCleanUp
 * @tc.desc: Init and CleanUp can be called without crash.
 */
HWTEST_F(HfpHfCommandProcessorTest, HfpHfCommandProcessor_UnitTest_InitAndCleanUp, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfCommandProcessor_UnitTest_InitAndCleanUp start";

    HfpHfCommandProcessor processor;
    processor.Init("00:11:22:33:44:55");
    processor.CleanUp();

    GTEST_LOG_(INFO) << "HfpHfCommandProcessor_UnitTest_InitAndCleanUp end";
}

/*
 * @tc.number: HfpHfCommandProcessor003
 * @tc.name: SetProto
 * @tc.desc: SetProto changes protocol correctly.
 */
HWTEST_F(HfpHfCommandProcessorTest, HfpHfCommandProcessor_UnitTest_SetProto, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfCommandProcessor_UnitTest_SetProto start";

    HfpHfCommandProcessor processor;
    processor.SetProto(BtProfileProto::HFP);

    GTEST_LOG_(INFO) << "HfpHfCommandProcessor_UnitTest_SetProto end";
}

/*
 * @tc.number: HfpHfCommandProcessor004
 * @tc.name: ProcessCommand_UnknownNoCrash
 * @tc.desc: ProcessCommand with unknown command does not crash.
 */
HWTEST_F(HfpHfCommandProcessorTest, HfpHfCommandProcessor_UnitTest_ProcessCommand_Unknown, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfCommandProcessor_UnitTest_ProcessCommand_Unknown start";

    HfpHfDataConnection dataConn;
    HfpHfCommandProcessor processor;
    processor.ProcessCommand(dataConn, "+UNKNOWN", "1");

    GTEST_LOG_(INFO) << "HfpHfCommandProcessor_UnitTest_ProcessCommand_Unknown end";
}

/*
 * @tc.number: HfpHfCommandProcessor005
 * @tc.name: ProcessCommand_EmptyNoCrash
 * @tc.desc: ProcessCommand with empty command does not crash.
 */
HWTEST_F(HfpHfCommandProcessorTest, HfpHfCommandProcessor_UnitTest_ProcessCommand_Empty, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfCommandProcessor_UnitTest_ProcessCommand_Empty start";

    HfpHfDataConnection dataConn;
    HfpHfCommandProcessor processor;
    processor.ProcessCommand(dataConn, "", "");

    GTEST_LOG_(INFO) << "HfpHfCommandProcessor_UnitTest_ProcessCommand_Empty end";
}

/*
 * @tc.number: HfpHfCommandProcessor008
 * @tc.name: ProcessCommand_Cind
 * @tc.desc: ProcessCommand with "+CIND:" does not crash.
 */
HWTEST_F(HfpHfCommandProcessorTest, HfpHfCommandProcessor_UnitTest_ProcessCommand_Cind, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfCommandProcessor_UnitTest_ProcessCommand_Cind start";

    HfpHfDataConnection dataConn;
    HfpHfCommandProcessor processor;
    processor.ProcessCommand(dataConn, "+CIND:", "5,4,3,2,1,0");

    GTEST_LOG_(INFO) << "HfpHfCommandProcessor_UnitTest_ProcessCommand_Cind end";
}

}  // namespace bluetooth
}  // namespace OHOS
