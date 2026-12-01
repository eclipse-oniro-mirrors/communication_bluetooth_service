/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "btif/common/btif_task_scheduler.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace testing::ext;
using namespace bluetooth::btif;

namespace {
constexpr auto WAIT_TIMEOUT = std::chrono::seconds(3);

class BlockerReleaseGuard {
public:
    BlockerReleaseGuard(std::mutex &mutex, std::condition_variable &condition, bool &release)
        : mutex_(mutex), condition_(condition), release_(release)
    {
    }

    ~BlockerReleaseGuard()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        release_ = true;
        condition_.notify_all();
    }

private:
    std::mutex &mutex_;
    std::condition_variable &condition_;
    bool &release_;
};
}

class TaskSchedulerTest : public testing::Test {};

HWTEST_F(TaskSchedulerTest, TaskScheduler_PostToBothLanes_001, TestSize.Level1)
{
    std::atomic<int> callbackCount = 0;
    std::atomic<int> controlCount = 0;
    std::mutex mutex;
    std::condition_variable condition;
    auto done = [&mutex, &condition]() {
        std::lock_guard<std::mutex> lock(mutex);
        condition.notify_all();
    };

    ASSERT_TRUE(TaskScheduler::Post(BtifTaskLane::CALLBACK, [&]() {
        callbackCount++;
        done();
    }));
    ASSERT_TRUE(TaskScheduler::Post(BtifTaskLane::CONTROL, [&]() {
        controlCount++;
        done();
    }));

    std::unique_lock<std::mutex> lock(mutex);
    EXPECT_TRUE(condition.wait_for(lock, WAIT_TIMEOUT, [&]() {
        return callbackCount.load() == 1 && controlCount.load() == 1;
    }));
    EXPECT_EQ(callbackCount.load(), 1);
    EXPECT_EQ(controlCount.load(), 1);
}

HWTEST_F(TaskSchedulerTest, TaskScheduler_ControlLaneFifo_002, TestSize.Level1)
{
    struct FifoState {
        std::mutex mutex;
        std::condition_variable condition;
        std::vector<int> order;
    };
    auto state = std::make_shared<FifoState>();
    for (int index = 0; index < 5; index++) {
        ASSERT_TRUE(TaskScheduler::Post(BtifTaskLane::CONTROL, [state, index]() {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->order.push_back(index);
            if (state->order.size() == 5) {
                state->condition.notify_one();
            }
        }));
    }

    std::unique_lock<std::mutex> lock(state->mutex);
    EXPECT_TRUE(state->condition.wait_for(lock, WAIT_TIMEOUT, [state]() { return state->order.size() == 5; }));
    EXPECT_EQ(state->order, (std::vector<int>{0, 1, 2, 3, 4}));
}

HWTEST_F(TaskSchedulerTest, TaskScheduler_CoalesceByKey_003, TestSize.Level1)
{
    struct SharedState {
        std::mutex mutex;
        std::condition_variable condition;
        bool blockerStarted = false;
        bool releaseBlocker = false;
        int lastValue = 0;
    };
    auto state = std::make_shared<SharedState>();
    BlockerReleaseGuard releaseGuard(state->mutex, state->condition, state->releaseBlocker);

    ASSERT_TRUE(TaskScheduler::Post(BtifTaskLane::CONTROL, [state]() {
        std::unique_lock<std::mutex> lock(state->mutex);
        state->blockerStarted = true;
        state->condition.notify_all();
        state->condition.wait(lock, [state]() { return state->releaseBlocker; });
    }));

    {
        std::unique_lock<std::mutex> lock(state->mutex);
        ASSERT_TRUE(state->condition.wait_for(lock, WAIT_TIMEOUT, [state]() { return state->blockerStarted; }));
    }

    ASSERT_TRUE(TaskScheduler::Post(
        BtifTaskLane::CONTROL, [state]() { state->lastValue = 1; }, BtifTaskPolicy::COALESCE_BY_KEY, "scan-mode"));
    ASSERT_TRUE(TaskScheduler::Post(
        BtifTaskLane::CONTROL, [state]() { state->lastValue = 2; }, BtifTaskPolicy::COALESCE_BY_KEY, "scan-mode"));
    ASSERT_TRUE(TaskScheduler::Post(
        BtifTaskLane::CONTROL,
        [state]() {
            std::lock_guard<std::mutex> taskLock(state->mutex);
            state->lastValue = 3;
            state->condition.notify_all();
        },
        BtifTaskPolicy::COALESCE_BY_KEY, "scan-mode"));

    {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->releaseBlocker = true;
        state->condition.notify_all();
    }

    std::unique_lock<std::mutex> lock(state->mutex);
    EXPECT_TRUE(state->condition.wait_for(lock, WAIT_TIMEOUT, [state]() { return state->lastValue == 3; }));
    EXPECT_EQ(state->lastValue, 3);
}

HWTEST_F(TaskSchedulerTest, TaskScheduler_NullTaskRejected_004, TestSize.Level1)
{
    EXPECT_FALSE(TaskScheduler::Post(BtifTaskLane::CONTROL, std::function<void()>()));
}
