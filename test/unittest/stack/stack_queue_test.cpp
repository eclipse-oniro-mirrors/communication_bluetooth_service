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

#include <gtest/gtest.h>

#include "queue.h"

using namespace testing::ext;

namespace OHOS {
namespace Bluetooth {
namespace {

/**
 * @tc.number: StackQueue_QueueEnqueue_Normal_00100
 * @tc.name: QueueEnqueue returns true on normal enqueue
 * @tc.desc: Verify the new bool return value of QueueEnqueue
 */
HWTEST(StackQueueTest, StackQueue_QueueEnqueue_Normal_00100, TestSize.Level1)
{
    Queue *queue = QueueCreate(10);
    ASSERT_NE(queue, nullptr);

    int data = 42;
    EXPECT_TRUE(QueueEnqueue(queue, &data));
    EXPECT_EQ(QueueGetSize(queue), 1);

    void *dequeued = QueueDequeue(queue);
    EXPECT_EQ(dequeued, &data);

    QueueDelete(queue, nullptr);
}

/**
 * @tc.number: StackQueue_QueueDelete_WithCallback_00100
 * @tc.name: QueueDelete with callback frees all node data
 * @tc.desc: Verify QueueDelete invokes the callback for each remaining node
 */
HWTEST(StackQueueTest, StackQueue_QueueDelete_WithCallback_00100, TestSize.Level1)
{
    Queue *queue = QueueCreate(10);
    ASSERT_NE(queue, nullptr);

    int data1 = 1;
    int data2 = 2;
    EXPECT_TRUE(QueueEnqueue(queue, &data1));
    EXPECT_TRUE(QueueEnqueue(queue, &data2));

    static int freedCount = 0;
    freedCount = 0;
    auto freeCb = [](void *data) { (void)data; freedCount++; };
    QueueDelete(queue, freeCb);
    EXPECT_EQ(freedCount, 2);
}

} // namespace
} // namespace Bluetooth
} // namespace OHOS
