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

#include <cstring>

#include "btm.h"
#include "btstack.h"
#include "log.h"
#include "securec.h"

using namespace testing::ext;

namespace OHOS {
namespace Bluetooth {
namespace {
constexpr uint8_t TEST_PEER_ADDR[] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};

BtAddr MakePeerAddr()
{
    BtAddr addr = {
        .addr = {0},
        .type = BT_PUBLIC_DEVICE_ADDRESS,
    };
    if (memcpy_s(addr.addr, BT_ADDRESS_SIZE, TEST_PEER_ADDR, BT_ADDRESS_SIZE) != EOK) {
        LOG_ERROR("[gavdp] memcpy_s failed");
    }
    return addr;
}

class StackBtmAclGetRoleTest : public testing::Test {
public:
    static void SetUpTestCase(void);
    static void TearDownTestCase(void);
};

void StackBtmAclGetRoleTest::SetUpTestCase(void)
{
    ASSERT_EQ(BTM_Initialize(), BT_SUCCESS);
    ASSERT_EQ(BTM_Enable(BREDR_CONTROLLER), BT_SUCCESS);
}

void StackBtmAclGetRoleTest::TearDownTestCase(void)
{
    EXPECT_EQ(BTM_Disable(BREDR_CONTROLLER), BT_SUCCESS);
    EXPECT_EQ(BTM_Close(), BT_SUCCESS);
}
} // namespace

HWTEST_F(StackBtmAclGetRoleTest, StackBtmAclGetRole_NullParam_00100, TestSize.Level1)
{
    uint8_t role = 0xFF;
    BtAddr addr = MakePeerAddr();
    EXPECT_EQ(BTM_GetRole(nullptr, &role), BT_BAD_PARAM);
    EXPECT_EQ(BTM_GetRole(&addr, nullptr), BT_BAD_PARAM);
}

HWTEST_F(StackBtmAclGetRoleTest, StackBtmAclGetRole_NoConnection_00200, TestSize.Level1)
{
    uint8_t role = 0xFF;
    BtAddr addr = MakePeerAddr();
    EXPECT_EQ(BTM_GetRole(&addr, &role), BT_BAD_STATUS);
}

HWTEST_F(StackBtmAclGetRoleTest, StackBtmAclGetRole_InitiatorIsMaster_00300, TestSize.Level1)
{
    uint8_t role = 0xFF;
    BtAddr addr = MakePeerAddr();

    ASSERT_EQ(BTM_AclConnect(&addr), BT_SUCCESS);
    EXPECT_EQ(BTM_GetRole(&addr, &role), BT_SUCCESS);
    EXPECT_EQ(role, BTM_ROLE_MASTER);
}
} // namespace Bluetooth
} // namespace OHOS
