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
#include "hfp_ag_command_parser.h"
#include "hfp_ag_defines.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpAgCommandParserTest : public testing::Test {
public:
    HfpAgCommandParserTest() = default;
    ~HfpAgCommandParserTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpAgCommandParser001
 * @tc.name: GetCommandPosition_ValidAtCommand
 * @tc.desc: Parse valid AT command position correctly.
 */
HWTEST_F(HfpAgCommandParserTest, HfpAgCommandParser_UnitTest_GetCommandPosition_Valid, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_GetCommandPosition_Valid start";

    std::vector<uint8_t> data = {'A', 'T', 'A', '\r', '\n'};
    HfpAgCommandParser::CommandPosition pos {};
    HfpAgCommandParser::GetInstance().GetCommandPosition(data, data.size(), pos);

    EXPECT_TRUE(pos.headValid);
    EXPECT_TRUE(pos.tailValid);
    EXPECT_EQ(pos.startPos, 0);
    EXPECT_EQ(pos.endPos, 3);

    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_GetCommandPosition_Valid end";
}

/*
 * @tc.number: HfpAgCommandParser002
 * @tc.name: GetCommandPosition_InvalidNoHead
 * @tc.desc: Parse invalid data without AT head.
 */
HWTEST_F(HfpAgCommandParserTest, HfpAgCommandParser_UnitTest_GetCommandPosition_InvalidNoHead, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_GetCommandPosition_InvalidNoHead start";

    std::vector<uint8_t> data = {'X', 'Y', 'Z', '\r', '\n'};
    HfpAgCommandParser::CommandPosition pos {};
    HfpAgCommandParser::GetInstance().GetCommandPosition(data, data.size(), pos);

    EXPECT_FALSE(pos.headValid);
    EXPECT_FALSE(pos.tailValid);

    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_GetCommandPosition_InvalidNoHead end";
}

/*
 * @tc.number: HfpAgCommandParser003
 * @tc.name: Extract_ExecCommand
 * @tc.desc: Extract execution command ATA.
 */
HWTEST_F(HfpAgCommandParserTest, HfpAgCommandParser_UnitTest_Extract_Exec, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Extract_Exec start";

    std::vector<uint8_t> data = {'A', 'T', 'A', '\r', '\n'};
    std::string cmd;
    std::string arg;
    size_t cmdLen = 0;
    int type = HfpAgCommandParser::GetInstance().Extract(data, cmd, arg, cmdLen, data.size());

    EXPECT_EQ(type, HFP_AG_CMD_EXEC);
    EXPECT_EQ(cmd, "ATA");
    EXPECT_EQ(arg, "");
    EXPECT_EQ(cmdLen, 4);

    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Extract_Exec end";
}

/*
 * @tc.number: HfpAgCommandParser004
 * @tc.name: Extract_SetCommand
 * @tc.desc: Extract set command AT+VGS=5.
 */
HWTEST_F(HfpAgCommandParserTest, HfpAgCommandParser_UnitTest_Extract_Set, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Extract_Set start";

    std::string raw = "AT+VGS=5\r\n";
    std::vector<uint8_t> data(raw.begin(), raw.end());
    std::string cmd;
    std::string arg;
    size_t cmdLen = 0;
    int type = HfpAgCommandParser::GetInstance().Extract(data, cmd, arg, cmdLen, data.size());

    EXPECT_EQ(type, HFP_AG_CMD_SET);
    EXPECT_EQ(cmd, "AT+VGS");
    EXPECT_EQ(arg, "5");

    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Extract_Set end";
}

/*
 * @tc.number: HfpAgCommandParser005
 * @tc.name: Extract_GetCommand
 * @tc.desc: Extract get command AT+CIND?.
 */
HWTEST_F(HfpAgCommandParserTest, HfpAgCommandParser_UnitTest_Extract_Get, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Extract_Get start";

    std::string raw = "AT+CIND?\r\n";
    std::vector<uint8_t> data(raw.begin(), raw.end());
    std::string cmd;
    std::string arg;
    size_t cmdLen = 0;
    int type = HfpAgCommandParser::GetInstance().Extract(data, cmd, arg, cmdLen, data.size());

    EXPECT_EQ(type, HFP_AG_CMD_GET);
    EXPECT_EQ(cmd, "AT+CIND");
    EXPECT_EQ(arg, "");

    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Extract_Get end";
}

/*
 * @tc.number: HfpAgCommandParser006
 * @tc.name: Extract_TestCommand
 * @tc.desc: Extract test command AT+CHLD=?.
 */
HWTEST_F(HfpAgCommandParserTest, HfpAgCommandParser_UnitTest_Extract_Test, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Extract_Test start";

    std::string raw = "AT+CHLD=?\r\n";
    std::vector<uint8_t> data(raw.begin(), raw.end());
    std::string cmd;
    std::string arg;
    size_t cmdLen = 0;
    int type = HfpAgCommandParser::GetInstance().Extract(data, cmd, arg, cmdLen, data.size());

    EXPECT_EQ(type, HFP_AG_CMD_TEST);
    EXPECT_EQ(cmd, "AT+CHLD");
    EXPECT_EQ(arg, "");

    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Extract_Test end";
}

/*
 * @tc.number: HfpAgCommandParser007
 * @tc.name: Extract_InvalidNoTail
 * @tc.desc: Extract invalid command without tail returns INVALID.
 */
HWTEST_F(HfpAgCommandParserTest, HfpAgCommandParser_UnitTest_Extract_InvalidNoTail, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Extract_InvalidNoTail start";

    std::string raw = "AT+VGS=5";
    std::vector<uint8_t> data(raw.begin(), raw.end());
    std::string cmd;
    std::string arg;
    size_t cmdLen = 0;
    int type = HfpAgCommandParser::GetInstance().Extract(data, cmd, arg, cmdLen, data.size());

    EXPECT_EQ(type, HFP_AG_CMD_INVALID);

    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Extract_InvalidNoTail end";
}

/*
 * @tc.number: HfpAgCommandParser008
 * @tc.name: Extract_ATDCommand
 * @tc.desc: Extract ATD dial command with phone number.
 */
HWTEST_F(HfpAgCommandParserTest, HfpAgCommandParser_UnitTest_Extract_ATD, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Extract_ATD start";

    std::string raw = "ATD1234567\r\n";
    std::vector<uint8_t> data(raw.begin(), raw.end());
    std::string cmd;
    std::string arg;
    size_t cmdLen = 0;
    int type = HfpAgCommandParser::GetInstance().Extract(data, cmd, arg, cmdLen, data.size());

    EXPECT_EQ(type, HFP_AG_CMD_EXEC);
    EXPECT_EQ(cmd, "ATD");
    EXPECT_EQ(arg, "1234567\r");

    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Extract_ATD end";
}

/*
 * @tc.number: HfpAgCommandParser009
 * @tc.name: Extract_EmptyData
 * @tc.desc: Parse empty data buffer does not crash.
 */
HWTEST_F(HfpAgCommandParserTest, HfpAgCommandParser_UnitTest_Parse_EmptyData, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Parse_EmptyData start";

    std::vector<uint8_t> data;
    HfpAgDataConnection dataConn;
    HfpAgCommandParser::GetInstance().Parse(dataConn, data, 0);

    GTEST_LOG_(INFO) << "HfpAgCommandParser_UnitTest_Parse_EmptyData end";
}

}  // namespace bluetooth
}  // namespace OHOS
