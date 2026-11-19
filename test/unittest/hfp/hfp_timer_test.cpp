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
#include <future>
#include <atomic>
#include "timer.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

constexpr unsigned int K_STOP_VERIFY_WAIT_US = 100000;
constexpr unsigned int K_PERIODIC_VERIFY_WAIT_US = 150000;

class TimerTest : public testing::Test {
public:
    TimerTest() = default;
    ~TimerTest() override = default;

    static void SetUpTestCase(void)
    {
        utility::InitializeTimerManager();
    }
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: Timer001
 * @tc.name: StartStop
 * @tc.desc: Timer can be started and stopped.
 */
HWTEST_F(TimerTest, Timer_UnitTest_StartStop, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "Timer_UnitTest_StartStop start";

    std::atomic<bool> fired(false);
    utility::Timer timer([&fired]() { fired.store(true); });

    EXPECT_TRUE(timer.Start(50));
    EXPECT_TRUE(timer.Stop());

    // Ensure callback is not fired after stop
    usleep(K_STOP_VERIFY_WAIT_US);
    EXPECT_FALSE(fired.load());

    GTEST_LOG_(INFO) << "Timer_UnitTest_StartStop end";
}

/*
 * @tc.number: Timer002
 * @tc.name: FiresOnce
 * @tc.desc: One-shot timer fires callback after timeout.
 */
HWTEST_F(TimerTest, Timer_UnitTest_FiresOnce, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "Timer_UnitTest_FiresOnce start";

    std::promise<void> promise;
    auto future = promise.get_future();
    utility::Timer timer([&promise]() { promise.set_value(); });

    EXPECT_TRUE(timer.Start(50));
    auto status = future.wait_for(std::chrono::milliseconds(500));
    EXPECT_EQ(status, std::future_status::ready);

    GTEST_LOG_(INFO) << "Timer_UnitTest_FiresOnce end";
}

/*
 * @tc.number: Timer003
 * @tc.name: StartTwiceReturnsTrue
 * @tc.desc: Starting an already running timer returns true (reconfigures timerfd).
 */
HWTEST_F(TimerTest, Timer_UnitTest_StartTwice, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "Timer_UnitTest_StartTwice start";

    utility::Timer timer([]() {});
    EXPECT_TRUE(timer.Start(1000));
    EXPECT_TRUE(timer.Start(1000));
    EXPECT_TRUE(timer.Stop());

    GTEST_LOG_(INFO) << "Timer_UnitTest_StartTwice end";
}

/*
 * @tc.number: Timer004
 * @tc.name: PeriodicTimerFiresMultipleTimes
 * @tc.desc: Periodic timer fires callback multiple times.
 */
HWTEST_F(TimerTest, Timer_UnitTest_Periodic, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "Timer_UnitTest_Periodic start";

    std::atomic<int> counter(0);
    utility::Timer timer([&counter]() { counter.fetch_add(1); });

    EXPECT_TRUE(timer.Start(30, true));
    usleep(K_PERIODIC_VERIFY_WAIT_US);
    EXPECT_TRUE(timer.Stop());
    EXPECT_GE(counter.load(), 2);

    GTEST_LOG_(INFO) << "Timer_UnitTest_Periodic end";
}

}  // namespace bluetooth
}  // namespace OHOS
