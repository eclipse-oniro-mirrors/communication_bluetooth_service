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
#include "fixed_queue.h"
#include "semaphore_utils.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class FixedQueueTest : public testing::Test {
public:
    FixedQueueTest() = default;
    ~FixedQueueTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: FixedQueue001
 * @tc.name: PushPop_Normal
 * @tc.desc: Push and pop elements in FIFO order.
 */
HWTEST_F(FixedQueueTest, FixedQueue_UnitTest_PushPop_Normal, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "FixedQueue_UnitTest_PushPop_Normal start";

    utility::FixedQueue<int> queue(3);
    queue.Push(10);
    queue.Push(20);
    queue.Push(30);

    int val = 0;
    queue.Pop(val);
    EXPECT_EQ(val, 10);
    queue.Pop(val);
    EXPECT_EQ(val, 20);
    queue.Pop(val);
    EXPECT_EQ(val, 30);

    GTEST_LOG_(INFO) << "FixedQueue_UnitTest_PushPop_Normal end";
}

/*
 * @tc.number: FixedQueue002
 * @tc.name: TryPush_FullReturnsFalse
 * @tc.desc: TryPush returns false when queue is at capacity.
 */
HWTEST_F(FixedQueueTest, FixedQueue_UnitTest_TryPush_Full, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "FixedQueue_UnitTest_TryPush_Full start";

    utility::FixedQueue<int> queue(1);
    EXPECT_TRUE(queue.TryPush(100));
    EXPECT_FALSE(queue.TryPush(200));

    GTEST_LOG_(INFO) << "FixedQueue_UnitTest_TryPush_Full end";
}

/*
 * @tc.number: FixedQueue003
 * @tc.name: TryPop_EmptyReturnsFalse
 * @tc.desc: TryPop returns false when queue is empty.
 */
HWTEST_F(FixedQueueTest, FixedQueue_UnitTest_TryPop_Empty, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "FixedQueue_UnitTest_TryPop_Empty start";

    utility::FixedQueue<int> queue(2);
    int val = 0;
    EXPECT_FALSE(queue.TryPop(val));

    GTEST_LOG_(INFO) << "FixedQueue_UnitTest_TryPop_Empty end";
}

/*
 * @tc.number: FixedQueue004
 * @tc.name: PushPop_StringType
 * @tc.desc: FixedQueue works with std::string type.
 */
HWTEST_F(FixedQueueTest, FixedQueue_UnitTest_PushPop_StringType, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "FixedQueue_UnitTest_PushPop_StringType start";

    utility::FixedQueue<std::string> queue(2);
    queue.Push("hello");
    queue.Push("world");

    std::string val;
    queue.Pop(val);
    EXPECT_EQ(val, "hello");
    queue.Pop(val);
    EXPECT_EQ(val, "world");

    GTEST_LOG_(INFO) << "FixedQueue_UnitTest_PushPop_StringType end";
}

class SemaphoreTest : public testing::Test {
public:
    SemaphoreTest() = default;
    ~SemaphoreTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: Semaphore001
 * @tc.name: PostWait
 * @tc.desc: Post increases semaphore and Wait decreases it.
 */
HWTEST_F(SemaphoreTest, Semaphore_UnitTest_PostWait, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "Semaphore_UnitTest_PostWait start";

    utility::Semaphore sem(0);
    sem.Post();
    sem.Wait();

    GTEST_LOG_(INFO) << "Semaphore_UnitTest_PostWait end";
}

/*
 * @tc.number: Semaphore002
 * @tc.name: TryWait_SuccessAndFail
 * @tc.desc: TryWait returns true when semaphore is available, false otherwise.
 */
HWTEST_F(SemaphoreTest, Semaphore_UnitTest_TryWait, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "Semaphore_UnitTest_TryWait start";

    utility::Semaphore sem(0);
    EXPECT_FALSE(sem.TryWait());
    sem.Post();
    EXPECT_TRUE(sem.TryWait());
    EXPECT_FALSE(sem.TryWait());

    GTEST_LOG_(INFO) << "Semaphore_UnitTest_TryWait end";
}

/*
 * @tc.number: Semaphore003
 * @tc.name: InitialValue
 * @tc.desc: Semaphore initialized with positive value can be waited without post.
 */
HWTEST_F(SemaphoreTest, Semaphore_UnitTest_InitialValue, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "Semaphore_UnitTest_InitialValue start";

    utility::Semaphore sem(2);
    EXPECT_TRUE(sem.TryWait());
    EXPECT_TRUE(sem.TryWait());
    EXPECT_FALSE(sem.TryWait());

    GTEST_LOG_(INFO) << "Semaphore_UnitTest_InitialValue end";
}

}  // namespace bluetooth
}  // namespace OHOS
