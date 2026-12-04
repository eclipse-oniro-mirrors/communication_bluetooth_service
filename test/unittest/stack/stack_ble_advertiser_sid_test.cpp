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

// ble.h 广播器 SID 钳制单测:纯头文件内联函数,无控制器/对端依赖。
// 覆盖 S25 保守档的 in-range 直通、4 位域(0-15)上限钳制与默认 0 兼容语义。

#include <gtest/gtest.h>

#include <cstdint>

#include "btif/profiles/ble/ble.h"

// 默认 SID(未设置/黄区未接入)保持历史行为:0。
TEST(BleAdvertiserSidTest, DefaultZeroUnchanged)
{
    EXPECT_EQ(BleAdvertiserClampAdvertisingSid(0), 0);
}

// 4 位域边界内直通:1 与 15 原样传递。
TEST(BleAdvertiserSidTest, InRangePassThrough)
{
    EXPECT_EQ(BleAdvertiserClampAdvertisingSid(1), 1);
    EXPECT_EQ(BleAdvertiserClampAdvertisingSid(BLE_ADVERTISING_SID_MAX), BLE_ADVERTISING_SID_MAX);
}

// 越界请求不失败,降级到域内最大值(对齐现有"降级不报错"惯例,如 FAL 满)。
TEST(BleAdvertiserSidTest, OutOfRangeClampsToMax)
{
    EXPECT_EQ(BleAdvertiserClampAdvertisingSid(0x10), BLE_ADVERTISING_SID_MAX);
    EXPECT_EQ(BleAdvertiserClampAdvertisingSid(0xFF), BLE_ADVERTISING_SID_MAX);
}
