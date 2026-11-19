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
#include "hfp_ag_profile_event_sender.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpAgProfileEventSenderTest : public testing::Test {
public:
    HfpAgProfileEventSenderTest() = default;
    ~HfpAgProfileEventSenderTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpAgProfileEventSender001
 * @tc.name: GetDispatchterReturnsNullWhenNotInitialized
 * @tc.desc: GetDispatchter returns nullptr before service initialization.
 */
HWTEST_F(HfpAgProfileEventSenderTest,
         HfpAgProfileEventSender_UnitTest_GetDispatchterReturnsNullWhenNotInitialized,
         TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfileEventSender_UnitTest_GetDispatchterReturnsNullWhenNotInitialized start";

    HfpAgProfileEventSender &sender = HfpAgProfileEventSender::GetInstance();
    EXPECT_EQ(sender.GetDispatcher(), nullptr);

    GTEST_LOG_(INFO) << "HfpAgProfileEventSender_UnitTest_GetDispatchterReturnsNullWhenNotInitialized end";
}

}  // namespace bluetooth
}  // namespace OHOS
