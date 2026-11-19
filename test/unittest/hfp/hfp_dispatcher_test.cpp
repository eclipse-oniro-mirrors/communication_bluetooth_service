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
#include "dispatcher.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

constexpr unsigned int K_WAIT_TIME_US = 10000;

class DispatcherTest : public testing::Test {
public:
    DispatcherTest() = default;
    ~DispatcherTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: Dispatcher001
 * @tc.name: Name
 * @tc.desc: Dispatcher returns correct name.
 */
HWTEST_F(DispatcherTest, Dispatcher_UnitTest_Name, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "Dispatcher_UnitTest_Name start";

    utility::Dispatcher dispatcher("bt-test-dispatcher");
    EXPECT_EQ(dispatcher.Name(), "bt-test-dispatcher");

    GTEST_LOG_(INFO) << "Dispatcher_UnitTest_Name end";
}

/*
 * @tc.number: Dispatcher002
 * @tc.name: InitializeUninitialize
 * @tc.desc: Dispatcher can be initialized and uninitialized repeatedly.
 */
HWTEST_F(DispatcherTest, Dispatcher_UnitTest_InitializeUninitialize, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "Dispatcher_UnitTest_InitializeUninitialize start";

    utility::Dispatcher dispatcher("bt-test-dispatcher");
    dispatcher.Initialize();
    dispatcher.Uninitialize();
    dispatcher.Initialize();
    dispatcher.Uninitialize();

    GTEST_LOG_(INFO) << "Dispatcher_UnitTest_InitializeUninitialize end";
}

/*
 * @tc.number: Dispatcher003
 * @tc.name: PostTask_Executes
 * @tc.desc: Posted task is executed by dispatcher thread.
 */
HWTEST_F(DispatcherTest, Dispatcher_UnitTest_PostTask_Executes, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "Dispatcher_UnitTest_PostTask_Executes start";

    utility::Dispatcher dispatcher("bt-test-dispatcher");
    dispatcher.Initialize();

    std::promise<int> promise;
    auto future = promise.get_future();
    dispatcher.PostTask([&promise]() {
        promise.set_value(42);
    });

    EXPECT_EQ(future.get(), 42);
    dispatcher.Uninitialize();

    GTEST_LOG_(INFO) << "Dispatcher_UnitTest_PostTask_Executes end";
}

/*
 * @tc.number: Dispatcher004
 * @tc.name: PostTask_MultipleTasks
 * @tc.desc: Multiple posted tasks are executed in order.
 */
HWTEST_F(DispatcherTest, Dispatcher_UnitTest_PostTask_MultipleTasks, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "Dispatcher_UnitTest_PostTask_MultipleTasks start";

    utility::Dispatcher dispatcher("bt-test-dispatcher");
    dispatcher.Initialize();

    std::atomic<int> counter(0);
    std::promise<int> promise;
    auto future = promise.get_future();

    dispatcher.PostTask([&counter]() { counter.store(1); });
    dispatcher.PostTask([&counter]() { counter.store(2); });
    dispatcher.PostTask([&counter, &promise]() {
        promise.set_value(counter.load());
    });

    EXPECT_EQ(future.get(), 2);
    dispatcher.Uninitialize();

    GTEST_LOG_(INFO) << "Dispatcher_UnitTest_PostTask_MultipleTasks end";
}

/*
 * @tc.number: Dispatcher005
 * @tc.name: PostTask_AfterUninitializeIgnored
 * @tc.desc: Tasks posted after Uninitialize are ignored.
 */
HWTEST_F(DispatcherTest, Dispatcher_UnitTest_PostTask_AfterUninitialize, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "Dispatcher_UnitTest_PostTask_AfterUninitialize start";

    utility::Dispatcher dispatcher("bt-test-dispatcher");
    dispatcher.Initialize();
    dispatcher.Uninitialize();

    std::atomic<bool> executed(false);
    dispatcher.PostTask([&executed]() { executed.store(true); });

    // Give a short time to ensure task is not executed
    usleep(K_WAIT_TIME_US);
    EXPECT_FALSE(executed.load());

    GTEST_LOG_(INFO) << "Dispatcher_UnitTest_PostTask_AfterUninitialize end";
}

}  // namespace bluetooth
}  // namespace OHOS
