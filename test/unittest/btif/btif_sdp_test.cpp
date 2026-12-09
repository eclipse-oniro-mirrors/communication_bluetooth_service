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
#include "btif/profiles/sdp/sdp.h"

#include <gtest/gtest.h>

#include "btm.h"
#include "hardware/bt_sdp.h"

using namespace testing::ext;

namespace {
constexpr int32_t OPP_RFCOMM_CHANNEL = 12;
constexpr int32_t OPP_L2CAP_PSM = 0x1023;
constexpr int32_t OPP_PROFILE_VERSION = 0x0102;

class SdpTest : public testing::Test {
public:
    static void SetUpTestCase();
    static void TearDownTestCase();
    void SetUp() override;
    void TearDown() override;
};

void SdpTest::SetUpTestCase()
{
    BTM_Initialize();
}

void SdpTest::TearDownTestCase()
{
    BTM_Close();
}

void SdpTest::SetUp()
{
}

void SdpTest::TearDown()
{
}

const btsdp_interface_t *GetSdpInterface()
{
    return static_cast<const btsdp_interface_t *>(ProfileInterfaces::GetSdp());
}

void FillOppRecord(bluetooth_sdp_record &record)
{
    record.ops.hdr.type = SDP_TYPE_OPP_SERVER;
    record.ops.hdr.rfcomm_channel_number = OPP_RFCOMM_CHANNEL;
    record.ops.hdr.l2cap_psm = OPP_L2CAP_PSM;
    record.ops.hdr.profile_version = OPP_PROFILE_VERSION;
    record.ops.supported_formats_list_len = 0;
}

void FillPbapPceRecord(bluetooth_sdp_record &record)
{
    record.pce.hdr.type = SDP_TYPE_PBAP_PCE;
    record.pce.hdr.rfcomm_channel_number = 0;
    record.pce.hdr.l2cap_psm = 0;
    record.pce.hdr.profile_version = OPP_PROFILE_VERSION;
}

/* 校验创建结果与句柄的一致性：成功必须给出可用句柄并可删除；
 * 失败必须不遗留句柄（单测进程未启动 SDP 服务时创建会失败）。 */
void VerifyAndRemoveRecord(const btsdp_interface_t *sdpInterface, bt_status_t createRet, int32_t handle)
{
    if (createRet != BT_STATUS_SUCCESS) {
        EXPECT_EQ(handle, -1);
        return;
    }
    EXPECT_GT(handle, 0);
    if (handle > 0) {
        EXPECT_EQ(sdpInterface->remove_sdp_record(handle), BT_STATUS_SUCCESS);
    }
}
} // namespace

HWTEST_F(SdpTest, Sdp_GetInterface_001, TestSize.Level1)
{
    const btsdp_interface_t *sdpInterface = GetSdpInterface();
    ASSERT_NE(sdpInterface, nullptr);
    EXPECT_EQ(sdpInterface->size, sizeof(btsdp_interface_t));
    EXPECT_NE(sdpInterface->init, nullptr);
    EXPECT_NE(sdpInterface->deinit, nullptr);
    EXPECT_NE(sdpInterface->create_sdp_record, nullptr);
    EXPECT_NE(sdpInterface->remove_sdp_record, nullptr);
}

HWTEST_F(SdpTest, Sdp_CreateRecord_002, TestSize.Level1)
{
    const btsdp_interface_t *sdpInterface = GetSdpInterface();
    ASSERT_NE(sdpInterface, nullptr);
    bluetooth_sdp_record record = {};
    FillOppRecord(record);
    int32_t handle = -1;

    EXPECT_EQ(sdpInterface->create_sdp_record(nullptr, &handle), BT_STATUS_PARM_INVALID);
    EXPECT_EQ(handle, -1);
    EXPECT_EQ(sdpInterface->create_sdp_record(&record, nullptr), BT_STATUS_PARM_INVALID);
}

HWTEST_F(SdpTest, Sdp_CreateOppRecord_003, TestSize.Level1)
{
    const btsdp_interface_t *sdpInterface = GetSdpInterface();
    ASSERT_NE(sdpInterface, nullptr);
    bluetooth_sdp_record record = {};
    FillOppRecord(record);
    int32_t handle = -1;

    bt_status_t ret = sdpInterface->create_sdp_record(&record, &handle);
    VerifyAndRemoveRecord(sdpInterface, ret, handle);
}

HWTEST_F(SdpTest, Sdp_CreatePbapPceRecord_004, TestSize.Level1)
{
    const btsdp_interface_t *sdpInterface = GetSdpInterface();
    ASSERT_NE(sdpInterface, nullptr);
    bluetooth_sdp_record record = {};
    FillPbapPceRecord(record);
    /* PCE 记录按类型推导 UUID，调用方不填 hdr.uuid。 */
    EXPECT_TRUE(record.pce.hdr.uuid.IsEmpty());
    int32_t handle = -1;

    bt_status_t ret = sdpInterface->create_sdp_record(&record, &handle);
    VerifyAndRemoveRecord(sdpInterface, ret, handle);
}

HWTEST_F(SdpTest, Sdp_RemoveRecord_005, TestSize.Level1)
{
    const btsdp_interface_t *sdpInterface = GetSdpInterface();
    ASSERT_NE(sdpInterface, nullptr);

    EXPECT_NE(sdpInterface->remove_sdp_record(0), BT_STATUS_SUCCESS);
}

/* 校验记录类型到服务类 UUID 的映射：PCE 必须是 0x112E（W1），
 * 只填类型的记录也能拿到 profile 描述符 UUID（W2）。 */
HWTEST_F(SdpTest, Sdp_ClassIdForType_006, TestSize.Level1)
{
    uint16_t uuid16 = 0;
    EXPECT_TRUE(bluetooth::btif::sdp::GetClassIdForType(SDP_TYPE_PBAP_PCE, uuid16));
    EXPECT_EQ(uuid16, 0x112E);
    EXPECT_TRUE(bluetooth::btif::sdp::GetClassIdForType(SDP_TYPE_PBAP_PSE, uuid16));
    EXPECT_EQ(uuid16, 0x112F);
    EXPECT_TRUE(bluetooth::btif::sdp::GetClassIdForType(SDP_TYPE_OPP_SERVER, uuid16));
    EXPECT_EQ(uuid16, 0x1105);
    EXPECT_TRUE(bluetooth::btif::sdp::GetClassIdForType(SDP_TYPE_MAP_MAS, uuid16));
    EXPECT_EQ(uuid16, 0x1132);
    EXPECT_TRUE(bluetooth::btif::sdp::GetClassIdForType(SDP_TYPE_MAP_MNS, uuid16));
    EXPECT_EQ(uuid16, 0x1133);
    EXPECT_FALSE(bluetooth::btif::sdp::GetClassIdForType(
        static_cast<bluetooth_sdp_types>(0xFF), uuid16));
}

/**
 * @tc.number: Sdp_CreateRecord_NullParam_007
 * @tc.name: CreateSdpRecord with both null parameters returns BT_STATUS_PARM_INVALID
 * @tc.desc: Verify BtifSdpCreateSdpRecord rejects null record and null handle pointer
 */
HWTEST_F(SdpTest, Sdp_CreateRecord_NullParam_007, TestSize.Level1)
{
    const btsdp_interface_t *sdpInterface = GetSdpInterface();
    ASSERT_NE(sdpInterface, nullptr);

    EXPECT_EQ(sdpInterface->create_sdp_record(nullptr, nullptr), BT_STATUS_PARM_INVALID);
}

/**
 * @tc.number: Sdp_RemoveRecord_InvalidHandle_008
 * @tc.name: RemoveSdpRecord with negative and invalid handles returns error
 * @tc.desc: Verify BtifSdpRemoveSdpRecord rejects invalid handle values
 */
HWTEST_F(SdpTest, Sdp_RemoveRecord_InvalidHandle_008, TestSize.Level1)
{
    const btsdp_interface_t *sdpInterface = GetSdpInterface();
    ASSERT_NE(sdpInterface, nullptr);

    EXPECT_NE(sdpInterface->remove_sdp_record(-1), BT_STATUS_SUCCESS);
    EXPECT_NE(sdpInterface->remove_sdp_record(INT32_MAX), BT_STATUS_SUCCESS);
}
