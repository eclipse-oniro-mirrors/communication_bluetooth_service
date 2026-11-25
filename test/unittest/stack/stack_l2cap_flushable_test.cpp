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

#include <chrono>
#include <condition_variable>
#include <mutex>

#include "btm.h"
#include "btstack.h"
#include "hci/hci_def_controller_baseband_cmd.h"
#include "l2cap/l2cap.h"
#include "l2cap/l2cap_cmn.h"
#include "l2cap/l2cap_inst.h"
#include "l2cap_if.h"
#include "packet.h"

using namespace testing::ext;

namespace OHOS {
namespace Bluetooth {
namespace {
constexpr int WAIT_CALLBACK_TIMEOUT_MS = 5000;
constexpr uint16_t TEST_ACL_HANDLE = 0x000E;
constexpr uint16_t TEST_AVDTP_PSM = 0x0019;
constexpr uint16_t INVALID_LCID = 0x0081;

struct FlushableResult {
    std::mutex mtx;
    std::condition_variable cv;
    bool received = false;
    uint16_t lcid = 0;
    int result = BT_BAD_STATUS;

    bool Wait()
    {
        std::unique_lock<std::mutex> lock(mtx);
        return cv.wait_for(lock, std::chrono::milliseconds(WAIT_CALLBACK_TIMEOUT_MS),
            [this] { return received; });
    }

    void Reset()
    {
        std::lock_guard<std::mutex> lock(mtx);
        received = false;
        lcid = 0;
        result = BT_BAD_STATUS;
    }

    void Notify(uint16_t outLcid, int outResult)
    {
        {
            std::lock_guard<std::mutex> lock(mtx);
            received = true;
            lcid = outLcid;
            result = outResult;
        }
        cv.notify_all();
    }
};

FlushableResult g_flushableResult;

void OnL2cifSetChannelFlushable(uint16_t lcid, int result)
{
    g_flushableResult.Notify(lcid, result);
}

class StackL2capFlushableTest : public testing::Test {
public:
    static void SetUpTestCase(void);
    static void TearDownTestCase(void);
    void SetUp() override;
    void TearDown() override;

protected:
    L2capConnection *conn_ = nullptr;
    L2capChannel *chan_ = nullptr;
};

void StackL2capFlushableTest::SetUpTestCase(void)
{
    ASSERT_EQ(BTM_Initialize(), BT_SUCCESS);
    ASSERT_EQ(BTM_Enable(BREDR_CONTROLLER), BT_SUCCESS);
}

void StackL2capFlushableTest::TearDownTestCase(void)
{
    EXPECT_EQ(BTM_Disable(BREDR_CONTROLLER), BT_SUCCESS);
    EXPECT_EQ(BTM_Close(), BT_SUCCESS);
}

void StackL2capFlushableTest::SetUp(void)
{
    BtAddr addr = {
        .addr = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66},
        .type = BT_PUBLIC_DEVICE_ADDRESS,
    };
    conn_ = L2capNewConnection(&addr, TEST_ACL_HANDLE);
    ASSERT_NE(conn_, nullptr);
    chan_ = L2capNewChannel(conn_, TEST_AVDTP_PSM, TEST_AVDTP_PSM);
    ASSERT_NE(chan_, nullptr);
    ASSERT_NE(chan_->lcid, 0);
}

void StackL2capFlushableTest::TearDown(void)
{
    L2capDeleteConnection(conn_);
    conn_ = nullptr;
    chan_ = nullptr;
}
} // namespace

HWTEST_F(StackL2capFlushableTest, StackL2capFlushable_TxFlushTimeoutMacro_00100, TestSize.Level1)
{
    L2capChannel chan = {};
    chan.lcfg.flushTimeout = L2CAP_NONE_FLUSH_PACKET;
    EXPECT_EQ(L2capChanTxFlushTimeout(&chan), L2CAP_NONE_FLUSH_PACKET);

    chan.lcfg.flushTimeout = 0x0123;
    EXPECT_EQ(L2capChanTxFlushTimeout(&chan), 0x0123);

    chan.isFlushable = true;
    EXPECT_EQ(L2capChanTxFlushTimeout(&chan), L2CAP_FLUSHABLE_PACKET_FLUSH_TIMEOUT);
    EXPECT_EQ(chan.lcfg.flushTimeout, 0x0123);

    chan.isFlushable = false;
    EXPECT_EQ(L2capChanTxFlushTimeout(&chan), 0x0123);
}

HWTEST_F(StackL2capFlushableTest, StackL2capFlushable_NewChannelDefaultNotFlushable_00200, TestSize.Level1)
{
    ASSERT_NE(chan_, nullptr);
    EXPECT_FALSE(chan_->isFlushable);
}

HWTEST_F(StackL2capFlushableTest, StackL2capFlushable_SetChannelFlushable_00300, TestSize.Level1)
{
    L2capConnection *conn = nullptr;
    L2capChannel *chan = nullptr;

    EXPECT_EQ(L2CAP_SetChannelFlushable(chan_->lcid, 1), BT_SUCCESS);
    L2capGetChannel2(chan_->lcid, &conn, &chan);
    ASSERT_NE(chan, nullptr);
    EXPECT_TRUE(chan->isFlushable);

    EXPECT_EQ(L2CAP_SetChannelFlushable(chan_->lcid, 0xFF), BT_SUCCESS);
    EXPECT_TRUE(chan->isFlushable);

    EXPECT_EQ(L2CAP_SetChannelFlushable(chan_->lcid, 0), BT_SUCCESS);
    EXPECT_FALSE(chan->isFlushable);
}

HWTEST_F(StackL2capFlushableTest, StackL2capFlushable_SetChannelFlushable_InvalidLcid_00400, TestSize.Level1)
{
    EXPECT_EQ(L2CAP_SetChannelFlushable(INVALID_LCID, 1), BT_BAD_PARAM);
    EXPECT_EQ(L2CAP_SetChannelFlushable(0x0000, 1), BT_BAD_PARAM);
    ASSERT_NE(chan_, nullptr);
    EXPECT_FALSE(chan_->isFlushable);
}

HWTEST_F(StackL2capFlushableTest, StackL2capFlushable_FlushChannel_00500, TestSize.Level1)
{
    EXPECT_EQ(HCI_ENHANCED_FLUSH_TYPE_AUTO_FLUSHABLE_ONLY, 0x00);

    EXPECT_EQ(L2CAP_FlushChannel(chan_->lcid), BT_SUCCESS);
    EXPECT_EQ(L2CAP_FlushChannel(INVALID_LCID), BT_BAD_PARAM);
}

HWTEST_F(StackL2capFlushableTest, StackL2capFlushable_L2cifSetChannelFlushable_00600, TestSize.Level1)
{
    g_flushableResult.Reset();
    EXPECT_EQ(L2CIF_SetChannelFlushable(chan_->lcid, 1, OnL2cifSetChannelFlushable), BT_SUCCESS);
    ASSERT_TRUE(g_flushableResult.Wait()) << "L2CIF_SetChannelFlushable callback not received";
    EXPECT_EQ(g_flushableResult.lcid, chan_->lcid);
    EXPECT_EQ(g_flushableResult.result, BT_SUCCESS);

    L2capConnection *conn = nullptr;
    L2capChannel *chan = nullptr;
    L2capGetChannel2(chan_->lcid, &conn, &chan);
    ASSERT_NE(chan, nullptr);
    EXPECT_TRUE(chan->isFlushable);

    g_flushableResult.Reset();
    EXPECT_EQ(L2CIF_SetChannelFlushable(INVALID_LCID, 1, OnL2cifSetChannelFlushable), BT_SUCCESS);
    ASSERT_TRUE(g_flushableResult.Wait()) << "L2CIF_SetChannelFlushable callback not received";
    EXPECT_EQ(g_flushableResult.lcid, INVALID_LCID);
    EXPECT_EQ(g_flushableResult.result, BT_BAD_PARAM);
}

HWTEST_F(StackL2capFlushableTest, StackL2capFlushable_L2cifFlushChannel_00700, TestSize.Level1)
{
    EXPECT_EQ(L2CAP_SetChannelFlushable(chan_->lcid, 1), BT_SUCCESS);

    L2CIF_FlushChannel(chan_->lcid);

    g_flushableResult.Reset();
    EXPECT_EQ(L2CIF_SetChannelFlushable(chan_->lcid, 1, OnL2cifSetChannelFlushable), BT_SUCCESS);
    ASSERT_TRUE(g_flushableResult.Wait()) << "barrier callback not received";
    EXPECT_EQ(g_flushableResult.result, BT_SUCCESS);
    EXPECT_TRUE(chan_->isFlushable);
}

HWTEST_F(StackL2capFlushableTest, StackL2capFlushable_SendDataUnknownPeerMtu_00800, TestSize.Level1)
{
    Packet *pkt = PacketMalloc(0, 0, 200);
    ASSERT_NE(pkt, nullptr);

    EXPECT_EQ(chan_->rcfg.mtu, L2CAP_DEFAULT_MTU);
    EXPECT_NE(L2CAP_SendData(chan_->lcid, pkt), BT_BAD_PARAM);

    chan_->rcfg.mtu = 100;
    EXPECT_EQ(L2CAP_SendData(chan_->lcid, pkt), BT_BAD_PARAM);

    chan_->rcfg.mtu = 1000;
    EXPECT_NE(L2CAP_SendData(chan_->lcid, pkt), BT_BAD_PARAM);

    chan_->rcfg.mtu = 0;
    EXPECT_NE(L2CAP_SendData(chan_->lcid, pkt), BT_BAD_PARAM);

    PacketFree(pkt);
}
} // namespace Bluetooth
} // namespace OHOS
