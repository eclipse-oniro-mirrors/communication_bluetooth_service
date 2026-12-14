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

// BufferMalloc 零长契约单测(S10/F1):零长请求返回合法零长缓冲(裸 PDU 载体),
// 访问器/引用链/包层装配行为。纯主机逻辑,无控制器/对端依赖。

#include <gtest/gtest.h>

#include <cstdint>

#include "buffer.h"
#include "packet.h"

// 零长分配契约:返回非空、尺寸为 0、数据指针非空(不可解引用)、可正常释放。
TEST(BufferZeroLengthTest, MallocZeroYieldsValidZeroSizeBuffer)
{
    Buffer *buf = BufferMalloc(0);
    ASSERT_NE(buf, nullptr);
    EXPECT_EQ(BufferGetSize(buf), 0U);
    EXPECT_NE(BufferPtr(buf), nullptr);
    BufferFree(buf);
}

// 零长缓冲引用链:Ref 后尺寸保持 0,根/引用按序释放无问题。
TEST(BufferZeroLengthTest, RefChainKeepsZeroSize)
{
    Buffer *root = BufferMalloc(0);
    ASSERT_NE(root, nullptr);
    Buffer *ref = BufferRefMalloc(root);
    ASSERT_NE(ref, nullptr);
    EXPECT_EQ(BufferGetSize(ref), 0U);
    EXPECT_NE(BufferPtr(ref), nullptr);
    BufferFree(ref);
    BufferFree(root);
    // 释放顺序反转同样合法(NULL 与零长均可静默释放)。
    Buffer *root2 = BufferMalloc(0);
    ASSERT_NE(root2, nullptr);
    Buffer *ref2 = BufferRefMalloc(root2);
    ASSERT_NE(ref2, nullptr);
    BufferFree(root2);
    BufferFree(ref2);
}

// 裸 PDU 载体语义:零长缓冲挂入包层贡献 0 字节,装配结果 = 定长头部载荷。
TEST(BufferZeroLengthTest, ZeroLengthBufferCarriesBarePdu)
{
    Buffer *zero = BufferMalloc(0);
    ASSERT_NE(zero, nullptr);
    // 模拟 ATT 写请求装配:PacketMalloc(0, 0, opcode1 + handle2)。
    Packet *packet = PacketMalloc(0, 0, sizeof(uint8_t) + sizeof(uint16_t));
    ASSERT_NE(packet, nullptr);
    PacketPayloadAddLast(packet, zero);
    EXPECT_EQ(PacketSize(packet), 3U);
    EXPECT_EQ(PacketPayloadSize(packet), 3U);
    PacketFree(packet);
    BufferFree(zero);
}
