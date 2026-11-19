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
#include "hfp_ag_command_processor.h"
#include "hfp_ag_defines.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpAgCommandProcessorTest : public testing::Test {
public:
    HfpAgCommandProcessorTest() = default;
    ~HfpAgCommandProcessorTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpAgCommandProcessor001
 * @tc.name: GetAtCmdMap_NotEmpty
 * @tc.desc: AT command map is initialized with known commands.
 */
HWTEST_F(HfpAgCommandProcessorTest, HfpAgCommandProcessor_UnitTest_GetAtCmdMap_NotEmpty, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandProcessor_UnitTest_GetAtCmdMap_NotEmpty start";

    auto &map = HfpAgCommandProcessor::GetInstance().GetAtCmdMap();
    EXPECT_FALSE(map.empty());
    EXPECT_NE(map.find("AT+BRSF"), map.end());
    EXPECT_NE(map.find("ATA"), map.end());
    EXPECT_NE(map.find("ATD"), map.end());

    GTEST_LOG_(INFO) << "HfpAgCommandProcessor_UnitTest_GetAtCmdMap_NotEmpty end";
}

/*
 * @tc.number: HfpAgCommandProcessor002
 * @tc.name: UnknownCommandNotInMap
 * @tc.desc: Unknown command is not present in AT command map.
 */
HWTEST_F(HfpAgCommandProcessorTest, HfpAgCommandProcessor_UnitTest_UnknownNotInMap, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandProcessor_UnitTest_UnknownNotInMap start";

    auto &map = HfpAgCommandProcessor::GetInstance().GetAtCmdMap();
    EXPECT_EQ(map.find("AT+UNKNOWN"), map.end());

    GTEST_LOG_(INFO) << "HfpAgCommandProcessor_UnitTest_UnknownNotInMap end";
}

/*
 * @tc.number: HfpAgCommandProcessor003
 * @tc.name: EmptyCommandNotInMap
 * @tc.desc: Empty command string is not present in AT command map.
 */
HWTEST_F(HfpAgCommandProcessorTest, HfpAgCommandProcessor_UnitTest_EmptyNotInMap, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandProcessor_UnitTest_EmptyNotInMap start";

    auto &map = HfpAgCommandProcessor::GetInstance().GetAtCmdMap();
    EXPECT_EQ(map.find(""), map.end());

    GTEST_LOG_(INFO) << "HfpAgCommandProcessor_UnitTest_EmptyNotInMap end";
}

/*
 * @tc.number: HfpAgCommandProcessor004
 * @tc.name: AtEmptyFn_ExistsInMap
 * @tc.desc: AtEmptyFn is registered as the default handler for multiple commands.
 */
HWTEST_F(HfpAgCommandProcessorTest, HfpAgCommandProcessor_UnitTest_AtEmptyFn_ExistsInMap, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandProcessor_UnitTest_AtEmptyFn_ExistsInMap start";

    auto &map = HfpAgCommandProcessor::GetInstance().GetAtCmdMap();
    auto it = map.find("AT+BRSF");
    ASSERT_NE(it, map.end());
    EXPECT_EQ(it->second.setter, &HfpAgCommandProcessor::BrsfSetter);
    EXPECT_EQ(it->second.executer, &HfpAgCommandProcessor::AtEmptyFn);

    GTEST_LOG_(INFO) << "HfpAgCommandProcessor_UnitTest_AtEmptyFn_ExistsInMap end";
}

/*
 * @tc.number: HfpAgCommandProcessor005
 * @tc.name: Handle_GetCmd
 * @tc.desc: Handle invokes getter for a known GET command (AT+CIND) without crash.
 */
HWTEST_F(HfpAgCommandProcessorTest, HfpAgCommandProcessor_UnitTest_Handle_GetCmd, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandProcessor_UnitTest_Handle_GetCmd start";

    HfpAgDataConnection dataConn;
    auto &processor = HfpAgCommandProcessor::GetInstance();
    processor.Handle(dataConn, "AT+CIND", "", HFP_AG_CMD_GET);

    GTEST_LOG_(INFO) << "HfpAgCommandProcessor_UnitTest_Handle_GetCmd end";
}

}  // namespace bluetooth
}  // namespace OHOS
