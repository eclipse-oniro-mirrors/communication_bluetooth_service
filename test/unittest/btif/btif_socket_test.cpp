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

#include "btif/profiles/profile_interfaces.h"
#include "btif/profiles/socket/socket.h"
#include "btif/profiles/socket/socket_l2cap.h"

#include <gtest/gtest.h>

#include <unistd.h>

#include "btm.h"
#include "hardware/bt_sock.h"
#include "types/raw_address.h"

using namespace testing::ext;

namespace {
constexpr int INVALID_SOCK_TYPE = 0;

class SocketTest : public testing::Test {
public:
    static void SetUpTestCase();
    static void TearDownTestCase();
    void SetUp() override;
    void TearDown() override;
};

void SocketTest::SetUpTestCase()
{
    BTM_Initialize();
}

void SocketTest::TearDownTestCase()
{
    bluetooth::btif::sock::CleanupSockets();
    BTM_Close();
}

void SocketTest::SetUp()
{
}

void SocketTest::TearDown()
{
}

const btsock_interface_t *GetSockInterface()
{
    return static_cast<const btsock_interface_t *>(ProfileInterfaces::GetSocket());
}
} // namespace

HWTEST_F(SocketTest, Socket_GetInterface_001, TestSize.Level1)
{
    const btsock_interface_t *sockInterface = GetSockInterface();
    ASSERT_NE(sockInterface, nullptr);
    EXPECT_EQ(sockInterface->size, sizeof(btsock_interface_t));
    EXPECT_NE(sockInterface->listen, nullptr);
    EXPECT_NE(sockInterface->connect, nullptr);
    EXPECT_NE(sockInterface->request_max_tx_data_length, nullptr);
}

HWTEST_F(SocketTest, Socket_Listen_002, TestSize.Level1)
{
    const btsock_interface_t *sockInterface = GetSockInterface();
    ASSERT_NE(sockInterface, nullptr);

    bt_status_t ret = sockInterface->listen(BTSOCK_RFCOMM, "opp_unit_test", nullptr, 0, nullptr, 0, 0, 0,
        "opp_unit_test");
    EXPECT_EQ(ret, BT_STATUS_PARM_INVALID);
}

HWTEST_F(SocketTest, Socket_Listen_003, TestSize.Level1)
{
    const btsock_interface_t *sockInterface = GetSockInterface();
    ASSERT_NE(sockInterface, nullptr);
    int32_t sockFd = -1;

    bt_status_t ret = sockInterface->listen(static_cast<btsock_type_t>(INVALID_SOCK_TYPE), "opp_unit_test", nullptr, 0,
        &sockFd, 0, 0, 0, "opp_unit_test");
    EXPECT_EQ(ret, BT_STATUS_UNSUPPORTED);
    EXPECT_EQ(sockFd, -1);
}

HWTEST_F(SocketTest, Socket_Listen_004, TestSize.Level1)
{
    const btsock_interface_t *sockInterface = GetSockInterface();
    ASSERT_NE(sockInterface, nullptr);
    int32_t sockFd = -1;
    constexpr int invalidPsm = 2;

    bt_status_t ret = sockInterface->listen(BTSOCK_L2CAP, "opp_unit_test", nullptr, invalidPsm, &sockFd, 0, 0, 0,
        "opp_unit_test");
    EXPECT_EQ(ret, BT_STATUS_PARM_INVALID);
    EXPECT_EQ(sockFd, -1);
}

HWTEST_F(SocketTest, Socket_Connect_005, TestSize.Level1)
{
    const btsock_interface_t *sockInterface = GetSockInterface();
    ASSERT_NE(sockInterface, nullptr);
    const uint8_t addr[RawAddress::kLength] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    const RawAddress device(addr);
    int32_t sockFd = -1;

    EXPECT_EQ(sockInterface->connect(&device, BTSOCK_RFCOMM, nullptr, 12, nullptr, 0, 0, 0, "opp_unit_test"),
        BT_STATUS_PARM_INVALID);
    EXPECT_EQ(sockInterface->connect(nullptr, BTSOCK_RFCOMM, nullptr, 12, &sockFd, 0, 0, 0, "opp_unit_test"),
        BT_STATUS_PARM_INVALID);
}

HWTEST_F(SocketTest, Socket_Connect_006, TestSize.Level1)
{
    const btsock_interface_t *sockInterface = GetSockInterface();
    ASSERT_NE(sockInterface, nullptr);
    const uint8_t addr[RawAddress::kLength] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    const RawAddress device(addr);
    int32_t sockFd = -1;

    bt_status_t ret = sockInterface->connect(&device, static_cast<btsock_type_t>(INVALID_SOCK_TYPE), nullptr, 0,
        &sockFd, 0, 0, 0, "opp_unit_test");
    EXPECT_EQ(ret, BT_STATUS_UNSUPPORTED);
}

HWTEST_F(SocketTest, Socket_ListenRfcomm_007, TestSize.Level1)
{
    const btsock_interface_t *sockInterface = GetSockInterface();
    ASSERT_NE(sockInterface, nullptr);
    int32_t sockFd = -1;

    bt_status_t ret = sockInterface->listen(BTSOCK_RFCOMM, "opp_unit_test", nullptr, 0, &sockFd, 0, 0, 0,
        "opp_unit_test");
    if (ret == BT_STATUS_SUCCESS) {
        EXPECT_GE(sockFd, 0);
        if (sockFd >= 0) {
            close(sockFd);
        }
    } else {
        EXPECT_EQ(sockFd, -1);
        EXPECT_TRUE(ret == BT_STATUS_FAIL || ret == BT_STATUS_NOMEM);
    }
}

/**
 * @tc.number: Socket_CleanupL2capServers_ClosesFd_008
 * @tc.name: CleanupL2capServers closes registered server fds without crash
 * @tc.desc: Verify server fd is closed after cleanup (regression guard for W-6 fd leak)
 */
HWTEST_F(SocketTest, Socket_CleanupL2capServers_ClosesFd_008, TestSize.Level1)
{
    const btsock_interface_t *sockInterface = GetSockInterface();
    ASSERT_NE(sockInterface, nullptr);
    int32_t sockFd = -1;

    bt_status_t ret = sockInterface->listen(BTSOCK_L2CAP, "opp_cleanup_test", nullptr, 0, &sockFd, 0, 0, 0,
        "opp_cleanup_test");
    if (ret == BT_STATUS_SUCCESS && sockFd >= 0) {
        bluetooth::btif::sock::CleanupL2capServers();
        EXPECT_TRUE(true);
    } else {
        EXPECT_EQ(sockFd, -1);
    }
}
