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

// core_ble_adv_parse.h 字段遍历单测:纯头文件内联函数,无控制器/对端依赖。
// 覆盖 BtAdFieldParse 边界(零长终止/截断结构)与 BtAdForEachField 遍历语义
// (正常多字段、提前停止、截断报告终止)。补齐该头文件改动的零覆盖缺口。

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "btif/core/core_ble_adv_parse.h"

namespace {
constexpr uint8_t AD_TYPE_FLAGS = 0x01;
constexpr uint8_t AD_TYPE_COMPLETE_NAME = 0x09;
}  // namespace

// 正常两字段负载:[02 01 06][05 09 41 42 43 44],遍历应依次见到两个字段。
TEST(AdvParseTest, WalkTwoFields)
{
    const uint8_t data[] = {0x02, AD_TYPE_FLAGS, 0x06, 0x05, AD_TYPE_COMPLETE_NAME, 'A', 'B', 'C', 'D'};
    std::vector<BtAdField> seen;
    BtAdForEachField(data, sizeof(data), [&seen](const BtAdField &field) {
        seen.push_back(field);
        return true;
    });
    ASSERT_EQ(seen.size(), 2U);
    EXPECT_EQ(seen[0].type, AD_TYPE_FLAGS);
    EXPECT_EQ(seen[0].valueLen, 1U);
    EXPECT_EQ(seen[0].value[0], 0x06);
    EXPECT_EQ(seen[1].type, AD_TYPE_COMPLETE_NAME);
    EXPECT_EQ(seen[1].valueLen, 4U);
}

// 零长 octet 终止:[02 01 06][00] 之后再有数据也不可见。
TEST(AdvParseTest, ZeroLengthTerminates)
{
    const uint8_t data[] = {0x02, AD_TYPE_FLAGS, 0x06, 0x00, 0x02, AD_TYPE_FLAGS, 0x01};
    uint32_t count = 0;
    BtAdForEachField(data, sizeof(data), [&count](const BtAdField &) {
        count++;
        return true;
    });
    EXPECT_EQ(count, 1U);
}

// 截断结构(len 越过 payload 尾部)终止遍历,不越界读。
TEST(AdvParseTest, TruncatedStructureTerminates)
{
    const uint8_t data[] = {0x02, AD_TYPE_FLAGS, 0x06, 0x07, AD_TYPE_COMPLETE_NAME, 'A', 'B'};
    uint32_t count = 0;
    BtAdForEachField(data, sizeof(data), [&count](const BtAdField &) {
        count++;
        return true;
    });
    EXPECT_EQ(count, 1U);
}

// 回调返回 false 提前停止,后续字段不再访问。
TEST(AdvParseTest, EarlyStop)
{
    const uint8_t data[] = {0x02, AD_TYPE_FLAGS, 0x06, 0x02, AD_TYPE_FLAGS, 0x02};
    uint32_t count = 0;
    BtAdForEachField(data, sizeof(data), [&count](const BtAdField &) {
        count++;
        return false;
    });
    EXPECT_EQ(count, 1U);
}

// BtAdFieldParse 直接语义:截断结构返回 false,合法结构推进 nextPos。
TEST(AdvParseTest, ParseBoundary)
{
    const uint8_t data[] = {0x02, AD_TYPE_FLAGS, 0x06};
    BtAdField field = {};
    uint16_t nextPos = 0;
    EXPECT_TRUE(BtAdFieldParse(data, sizeof(data), 0, &field, &nextPos));
    EXPECT_EQ(nextPos, 3U);
    // 尾部再来一个声明 4 字节但只剩 2 字节的结构:截断,false。
    const uint8_t truncated[] = {0x02, AD_TYPE_FLAGS, 0x06, 0x04, AD_TYPE_FLAGS, 0x01};
    EXPECT_FALSE(BtAdFieldParse(truncated, sizeof(truncated), 3, &field, &nextPos));
}
