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
#include "hfp_hf_command_parser.h"
#include "hfp_hf_defines.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpHfCommandParserTest : public testing::Test {
public:
    HfpHfCommandParserTest() = default;
    ~HfpHfCommandParserTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpHfCommandParser001
 * @tc.name: Parse_EmptyData
 * @tc.desc: Parse empty data buffer does not crash.
 */
HWTEST_F(HfpHfCommandParserTest, HfpHfCommandParser_UnitTest_Parse_EmptyData, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfCommandParser_UnitTest_Parse_EmptyData start";

    std::vector<uint8_t> data;
    HfpHfDataConnection dataConn;
    HfpHfCommandProcessor processor;
    // Empty data should be safely ignored without side effects.
    HfpHfCommandParser::GetInstance().Parse(dataConn, processor, data, 0);
    EXPECT_EQ(dataConn.GetRemoteFeatures(), 0);

    GTEST_LOG_(INFO) << "HfpHfCommandParser_UnitTest_Parse_EmptyData end";
}

/*
 * @tc.number: HfpHfCommandParser002
 * @tc.name: Parse_KnownCommand
 * @tc.desc: Parse known AG response command from buffer.
 */
HWTEST_F(HfpHfCommandParserTest, HfpHfCommandParser_UnitTest_Parse_KnownCommand, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfCommandParser_UnitTest_Parse_KnownCommand start";

    std::string raw = "\r\n+BRSF: 63\r\n";
    std::vector<uint8_t> data(raw.begin(), raw.end());
    HfpHfDataConnection dataConn;
    HfpHfCommandProcessor processor;
    // +BRSF triggers ProcessBrsf which updates remoteFeatures_; connection handle must remain untouched.
    HfpHfCommandParser::GetInstance().Parse(dataConn, processor, data, data.size());
    EXPECT_EQ(dataConn.GetRemoteFeatures(), 63);

    GTEST_LOG_(INFO) << "HfpHfCommandParser_UnitTest_Parse_KnownCommand end";
}

/*
 * @tc.number: HfpHfCommandParser003
 * @tc.name: Parse_UnknownCommand
 * @tc.desc: Parse unknown command does not crash.
 */
HWTEST_F(HfpHfCommandParserTest, HfpHfCommandParser_UnitTest_Parse_UnknownCommand, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfCommandParser_UnitTest_Parse_UnknownCommand start";

    std::string raw = "\r\n+UNKNOWN: 1\r\n";
    std::vector<uint8_t> data(raw.begin(), raw.end());
    HfpHfDataConnection dataConn;
    HfpHfCommandProcessor processor;
    // Unknown commands are ignored; remoteFeatures_ must remain at default value.
    HfpHfCommandParser::GetInstance().Parse(dataConn, processor, data, data.size());
    EXPECT_EQ(dataConn.GetRemoteFeatures(), 0);

    GTEST_LOG_(INFO) << "HfpHfCommandParser_UnitTest_Parse_UnknownCommand end";
}

/*
 * @tc.number: HfpHfCommandParser004
 * @tc.name: Parse_NullBytesSkipped
 * @tc.desc: Null bytes in the buffer are skipped during parsing.
 */
HWTEST_F(HfpHfCommandParserTest, HfpHfCommandParser_UnitTest_Parse_NullBytesSkipped, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfCommandParser_UnitTest_Parse_NullBytesSkipped start";

    // Leading null byte should be skipped, then +BRSF: 63 is parsed normally.
    std::string raw = "\r\n+BRSF: 63\r\n";
    std::vector<uint8_t> data = {0};
    data.insert(data.end(), raw.begin(), raw.end());
    HfpHfDataConnection dataConn;
    HfpHfCommandProcessor processor;
    HfpHfCommandParser::GetInstance().Parse(dataConn, processor, data, data.size());
    EXPECT_EQ(dataConn.GetRemoteFeatures(), 63);

    GTEST_LOG_(INFO) << "HfpHfCommandParser_UnitTest_Parse_NullBytesSkipped end";
}

}  // namespace bluetooth
}  // namespace OHOS
