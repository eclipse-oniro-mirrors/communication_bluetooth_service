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
#include "hfp_addr_util.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpAddrUtilTest : public testing::Test {
public:
    HfpAddrUtilTest() = default;
    ~HfpAddrUtilTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpAddrUtil001
 * @tc.name: HfpAddrToStr_Normal
 * @tc.desc: Convert BtAddr to HCI line-order string.
 */
HWTEST_F(HfpAddrUtilTest, HfpAddrUtil_UnitTest_AddrToStr_Normal, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_AddrToStr_Normal start";

    BtAddr addr = {{0x00, 0x11, 0x22, 0x33, 0x44, 0x55}, BT_PUBLIC_DEVICE_ADDRESS};
    std::string str = HfpAddrToStr(addr);
    EXPECT_EQ(str, "00:11:22:33:44:55");

    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_AddrToStr_Normal end";
}

/*
 * @tc.number: HfpAddrUtil002
 * @tc.name: HfpAddrToStr_UpperCase
 * @tc.desc: HfpAddrToStr outputs lowercase hex.
 */
HWTEST_F(HfpAddrUtilTest, HfpAddrUtil_UnitTest_AddrToStr_LowerCase, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_AddrToStr_LowerCase start";

    BtAddr addr = {{0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF}, BT_PUBLIC_DEVICE_ADDRESS};
    std::string str = HfpAddrToStr(addr);
    EXPECT_EQ(str, "aa:bb:cc:dd:ee:ff");

    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_AddrToStr_LowerCase end";
}

/*
 * @tc.number: HfpAddrUtil003
 * @tc.name: HfpStrToAddr_Normal
 * @tc.desc: Parse valid address string into BtAddr.
 */
HWTEST_F(HfpAddrUtilTest, HfpAddrUtil_UnitTest_StrToAddr_Normal, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_StrToAddr_Normal start";

    BtAddr addr {};
    bool ret = HfpStrToAddr("00:11:22:33:44:55", addr);
    EXPECT_TRUE(ret);
    EXPECT_EQ(addr.addr[0], 0x00);
    EXPECT_EQ(addr.addr[1], 0x11);
    EXPECT_EQ(addr.addr[5], 0x55);
    EXPECT_EQ(addr.type, BT_PUBLIC_DEVICE_ADDRESS);

    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_StrToAddr_Normal end";
}

/*
 * @tc.number: HfpAddrUtil004
 * @tc.name: HfpStrToAddr_LowerCase
 * @tc.desc: Parse lowercase address string.
 */
HWTEST_F(HfpAddrUtilTest, HfpAddrUtil_UnitTest_StrToAddr_LowerCase, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_StrToAddr_LowerCase start";

    BtAddr addr {};
    bool ret = HfpStrToAddr("aa:bb:cc:dd:ee:ff", addr);
    EXPECT_TRUE(ret);
    EXPECT_EQ(addr.addr[0], 0xAA);
    EXPECT_EQ(addr.addr[5], 0xFF);

    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_StrToAddr_LowerCase end";
}

/*
 * @tc.number: HfpAddrUtil005
 * @tc.name: HfpStrToAddr_InvalidLength
 * @tc.desc: Invalid length string returns false.
 */
HWTEST_F(HfpAddrUtilTest, HfpAddrUtil_UnitTest_StrToAddr_InvalidLength, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_StrToAddr_InvalidLength start";

    BtAddr addr {};
    EXPECT_FALSE(HfpStrToAddr("00:11:22:33:44", addr));
    EXPECT_FALSE(HfpStrToAddr("00:11:22:33:44:55:66", addr));

    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_StrToAddr_InvalidLength end";
}

/*
 * @tc.number: HfpAddrUtil006
 * @tc.name: HfpStrToAddr_InvalidSeparator
 * @tc.desc: String with wrong separator returns false.
 */
HWTEST_F(HfpAddrUtilTest, HfpAddrUtil_UnitTest_StrToAddr_InvalidSeparator, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_StrToAddr_InvalidSeparator start";

    BtAddr addr {};
    EXPECT_FALSE(HfpStrToAddr("00-11-22-33-44-55", addr));

    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_StrToAddr_InvalidSeparator end";
}

/*
 * @tc.number: HfpAddrUtil007
 * @tc.name: HfpStrToAddr_InvalidHex
 * @tc.desc: String with non-hex characters returns false.
 */
HWTEST_F(HfpAddrUtilTest, HfpAddrUtil_UnitTest_StrToAddr_InvalidHex, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_StrToAddr_InvalidHex start";

    BtAddr addr {};
    EXPECT_FALSE(HfpStrToAddr("00:11:22:33:44:GG", addr));

    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_StrToAddr_InvalidHex end";
}

/*
 * @tc.number: HfpAddrUtil008
 * @tc.name: HfpStrToAddr_RoundTrip
 * @tc.desc: Convert to string and back preserves address.
 */
HWTEST_F(HfpAddrUtilTest, HfpAddrUtil_UnitTest_StrToAddr_RoundTrip, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_StrToAddr_RoundTrip start";

    BtAddr original = {{0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC}, BT_PUBLIC_DEVICE_ADDRESS};
    std::string str = HfpAddrToStr(original);
    BtAddr parsed {};
    EXPECT_TRUE(HfpStrToAddr(str, parsed));
    for (size_t i = 0; i < BT_ADDRESS_SIZE; ++i) {
        EXPECT_EQ(original.addr[i], parsed.addr[i]);
    }

    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_StrToAddr_RoundTrip end";
}

/*
 * @tc.number: HfpAddrUtil009
 * @tc.name: FormatConsistency
 * @tc.desc: Output matches the stack-wide address format (lowercase, no byte reversal).
 */
HWTEST_F(HfpAddrUtilTest, HfpAddrUtil_UnitTest_FormatConsistency, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_FormatConsistency start";

    // addr[0] should appear at the leftmost position (no reversal, lowercase)
    BtAddr btAddr = {{0xA4, 0x01, 0x02, 0x03, 0x04, 217}, BT_PUBLIC_DEVICE_ADDRESS};
    std::string hfpStr = HfpAddrToStr(btAddr);
    EXPECT_EQ(hfpStr, "a4:01:02:03:04:d9");

    // Round-trip via HfpStrToAddr should preserve every byte
    BtAddr parsed {};
    EXPECT_TRUE(HfpStrToAddr(hfpStr, parsed));
    for (size_t i = 0; i < BT_ADDRESS_SIZE; ++i) {
        EXPECT_EQ(btAddr.addr[i], parsed.addr[i]);
    }

    GTEST_LOG_(INFO) << "HfpAddrUtil_UnitTest_FormatConsistency end";
}

}  // namespace bluetooth
}  // namespace OHOS
