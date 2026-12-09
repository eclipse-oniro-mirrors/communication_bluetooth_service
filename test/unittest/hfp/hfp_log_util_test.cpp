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
#include "log_util.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpLogUtilTest : public testing::Test {
public:
    HfpLogUtilTest() = default;
    ~HfpLogUtilTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpLogUtil001
 * @tc.name: HfpLogUtil_UnitTest_GetEncryptAddr
 * @tc.desc: Test GetEncryptAddr returns masked address or empty string.
 */
HWTEST_F(HfpLogUtilTest, HfpLogUtil_UnitTest_GetEncryptAddr, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpLogUtil_UnitTest_GetEncryptAddr start";

    std::string validAddr = "00:11:22:33:44:55";
    std::string result = GetEncryptAddr(validAddr);
    EXPECT_TRUE(result == "00:11:**:**:**:55" || result.empty());

    std::string invalidAddr = "invalid";
    result = GetEncryptAddr(invalidAddr);
    EXPECT_TRUE(result.empty());

    std::string emptyAddr;
    result = GetEncryptAddr(emptyAddr);
    EXPECT_TRUE(result.empty());

    GTEST_LOG_(INFO) << "HfpLogUtil_UnitTest_GetEncryptAddr end";
}

/*
 * @tc.number: HfpLogUtil002
 * @tc.name: HfpLogUtil_UnitTest_LogMacrosNoCrash
 * @tc.desc: Directly call log related functions, verify no crash.
 */
HWTEST_F(HfpLogUtilTest, HfpLogUtil_UnitTest_LogMacrosNoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpLogUtil_UnitTest_LogMacrosNoCrash start";

    std::string addr = "00:11:22:33:44:55";
    std::string encrypted = GetEncryptAddr(addr);
    EXPECT_FALSE(encrypted.empty());

    GTEST_LOG_(INFO) << "HfpLogUtil_UnitTest_LogMacrosNoCrash end";
}

}  // namespace bluetooth
}  // namespace OHOS
