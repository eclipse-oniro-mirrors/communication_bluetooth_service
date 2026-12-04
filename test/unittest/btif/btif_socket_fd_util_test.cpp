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

#include "btif/profiles/socket/socket_fd_util.h"

#include <gtest/gtest.h>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cstring>
#include "securec.h"

#include "types/raw_address.h"

using namespace testing::ext;
using namespace btif_sock_util;

namespace {
constexpr int TEST_WAIT_TIMEOUT_MS = 100;

class SocketFdUtilTest : public testing::Test {
public:
    static void SetUpTestCase();
    static void TearDownTestCase();
    void SetUp() override;
    void TearDown() override;
};

void SocketFdUtilTest::SetUpTestCase()
{
}

void SocketFdUtilTest::TearDownTestCase()
{
}

void SocketFdUtilTest::SetUp()
{
}

void SocketFdUtilTest::TearDown()
{
}

int32_t CreatePair(int fds[2])
{
    fds[0] = -1;
    fds[1] = -1;
    return socketpair(AF_UNIX, SOCK_STREAM, 0, fds);
}

void ClosePair(int fds[2])
{
    if (fds[0] >= 0) {
        close(fds[0]);
        fds[0] = -1;
    }
    if (fds[1] >= 0) {
        close(fds[1]);
        fds[1] = -1;
    }
}
} // namespace

HWTEST_F(SocketFdUtilTest, SocketFdUtil_SendBytes_001, TestSize.Level1)
{
    int fds[2] = {-1, -1};
    ASSERT_EQ(CreatePair(fds), 0);
    const char payload[] = "opp-send-bytes";
    const size_t payloadLen = sizeof(payload) - 1;

    int ret = SendBytes(fds[0], reinterpret_cast<const uint8_t *>(payload), payloadLen);
    EXPECT_EQ(ret, static_cast<int>(payloadLen));

    char buffer[32] = {0};
    EXPECT_EQ(read(fds[1], buffer, sizeof(buffer)), static_cast<ssize_t>(payloadLen));
    EXPECT_EQ(memcmp(buffer, payload, payloadLen), 0);
    ClosePair(fds);
}

HWTEST_F(SocketFdUtilTest, SocketFdUtil_SendBytes_002, TestSize.Level1)
{
    int fds[2] = {-1, -1};
    ASSERT_EQ(CreatePair(fds), 0);
    const uint8_t byte = 0x5A;

    EXPECT_EQ(SendBytes(-1, &byte, 1), -1);
    EXPECT_EQ(SendBytes(fds[0], nullptr, 1), -1);
    ClosePair(fds);
}

HWTEST_F(SocketFdUtilTest, SocketFdUtil_WriteFully_003, TestSize.Level1)
{
    int fds[2] = {-1, -1};
    ASSERT_EQ(CreatePair(fds), 0);
    const char payload[] = "write-fully";
    const size_t payloadLen = sizeof(payload) - 1;

    EXPECT_TRUE(WriteFully(fds[0], payload, payloadLen));
    char buffer[32] = {0};
    EXPECT_EQ(read(fds[1], buffer, sizeof(buffer)), static_cast<ssize_t>(payloadLen));
    EXPECT_EQ(memcmp(buffer, payload, payloadLen), 0);

    EXPECT_FALSE(WriteFully(-1, payload, payloadLen));
    ClosePair(fds);
}

HWTEST_F(SocketFdUtilTest, SocketFdUtil_SendFdMsg_004, TestSize.Level1)
{
    int fds[2] = {-1, -1};
    int pipeFds[2] = {-1, -1};
    ASSERT_EQ(CreatePair(fds), 0);
    ASSERT_EQ(pipe(pipeFds), 0);

    const uint8_t tag = 0x31;
    EXPECT_EQ(SendFdMsg(fds[0], &tag, 1, pipeFds[1]), 1);

    uint8_t recvTag = 0;
    char control[CMSG_SPACE(sizeof(int))] = {0};
    struct iovec iov = {&recvTag, 1};
    struct msghdr msg = {};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof(control);
    ASSERT_EQ(recvmsg(fds[1], &msg, 0), 1);
    EXPECT_EQ(recvTag, tag);

    struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
    ASSERT_NE(cmsg, nullptr);
    int32_t recvFd = -1;
    errno_t ret = memcpy_s(&recvFd, sizeof(recvFd), CMSG_DATA(cmsg), sizeof(int32_t));
    ASSERT_EQ(ret, EOK);
    EXPECT_GE(recvFd, 0);
    if (recvFd >= 0) {
        EXPECT_EQ(write(recvFd, "x", 1), 1);
        close(recvFd);
    }
    ClosePair(fds);
    close(pipeFds[0]);
    close(pipeFds[1]);
}

HWTEST_F(SocketFdUtilTest, SocketFdUtil_SendFdMsg_005, TestSize.Level1)
{
    int fds[2] = {-1, -1};
    ASSERT_EQ(CreatePair(fds), 0);
    const uint8_t tag = 0x32;

    EXPECT_EQ(SendFdMsg(fds[0], &tag, 1, -1), -1);
    EXPECT_EQ(SendFdMsg(-1, &tag, 1, fds[1]), -1);
    EXPECT_EQ(SendFdMsg(fds[0], nullptr, 1, fds[1]), -1);
    ClosePair(fds);
}

HWTEST_F(SocketFdUtilTest, SocketFdUtil_WaitSocketWritable_006, TestSize.Level1)
{
    int fds[2] = {-1, -1};
    ASSERT_EQ(CreatePair(fds), 0);

    EXPECT_GT(WaitSocketWritable(fds[0], TEST_WAIT_TIMEOUT_MS), 0);
    EXPECT_EQ(WaitSocketWritable(-1, TEST_WAIT_TIMEOUT_MS), -1);
    ClosePair(fds);
}

HWTEST_F(SocketFdUtilTest, SocketFdUtil_SetSocketSendTimeout_007, TestSize.Level1)
{
    int fds[2] = {-1, -1};
    ASSERT_EQ(CreatePair(fds), 0);

    SetSocketSendTimeout(fds[0]);
    struct timeval tv = {};
    socklen_t len = sizeof(tv);
    ASSERT_EQ(getsockopt(fds[0], SOL_SOCKET, SO_SNDTIMEO, &tv, &len), 0);
    EXPECT_EQ(tv.tv_sec, 3);
    EXPECT_EQ(tv.tv_usec, 0);

    SetSocketSendTimeout(-1);
    ClosePair(fds);
}

HWTEST_F(SocketFdUtilTest, SocketFdUtil_SetNonBlocking_008, TestSize.Level1)
{
    int fds[2] = {-1, -1};
    ASSERT_EQ(CreatePair(fds), 0);

    EXPECT_TRUE(SetNonBlocking(fds[0]));
    int flags = fcntl(fds[0], F_GETFL, 0);
    ASSERT_GE(flags, 0);
    EXPECT_NE((flags & O_NONBLOCK), 0);
    EXPECT_FALSE(SetNonBlocking(-1));
    ClosePair(fds);
}

HWTEST_F(SocketFdUtilTest, SocketFdUtil_SendChannel_009, TestSize.Level1)
{
    int fds[2] = {-1, -1};
    ASSERT_EQ(CreatePair(fds), 0);
    constexpr int channel = 12;

    EXPECT_TRUE(SendChannel(fds[0], channel));
    int32_t recvChannel = 0;
    EXPECT_EQ(read(fds[1], &recvChannel, sizeof(recvChannel)), static_cast<ssize_t>(sizeof(recvChannel)));
    EXPECT_EQ(recvChannel, channel);
    ClosePair(fds);
}

HWTEST_F(SocketFdUtilTest, SocketFdUtil_RawAddressConvert_010, TestSize.Level1)
{
    const uint8_t addr[RawAddress::kLength] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    const RawAddress raw(addr);
    BtAddr btAddr = {};
    RawToBtAddr(raw, &btAddr);
    EXPECT_EQ(btAddr.type, BT_PUBLIC_DEVICE_ADDRESS);
    EXPECT_EQ(memcmp(btAddr.addr, addr, RawAddress::kLength), 0);

    RawAddress back {};
    BtAddrToRaw(&btAddr, &back);
    EXPECT_EQ(memcmp(back.address, addr, RawAddress::kLength), 0);
}

HWTEST_F(SocketFdUtilTest, SocketFdUtil_BuildConnectSignal_011, TestSize.Level1)
{
    const uint8_t addr[RawAddress::kLength] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    const RawAddress raw(addr);
    sock_connect_signal_t signal = {};
    constexpr int channel = 12;
    constexpr uint16_t txMtu = 0x0400;
    constexpr uint16_t rxMtu = 0x0400;

    BuildConnectSignal(&signal, raw, channel, txMtu, rxMtu);
    EXPECT_EQ(signal.size, static_cast<short>(sizeof(sock_connect_signal_t)));
    EXPECT_EQ(signal.channel, channel);
    EXPECT_EQ(signal.max_tx_packet_size, txMtu);
    EXPECT_EQ(signal.max_rx_packet_size, rxMtu);
    EXPECT_EQ(memcmp(signal.bd_addr.address, addr, RawAddress::kLength), 0);
}
