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

#include <gtest/gtest.h>

#include "btif/profiles/hid/hid.h"
#include "btif/profiles/profile_interfaces.h"

using namespace testing::ext;

/*
 * The btif HID layer is a thin adapter: it converts RawAddress to BtAddr, keeps
 * the last callback table and forwards to BrHidDevice / HidHostProfile. The
 * profile singletons are never initialized here, so these cases cover the
 * adapter contract (table layout, parameter checks, not-ready guards) without
 * touching the stack or real devices.
 */
namespace {
const bthh_interface_t *HostTable()
{
    return static_cast<const bthh_interface_t *>(ProfileInterfaces::GetHidHost());
}

const bthd_interface_t *DeviceTable()
{
    return static_cast<const bthd_interface_t *>(ProfileInterfaces::GetHidDevice());
}
}  // namespace

class BtifHidProfileTest : public testing::Test {
protected:
    RawAddress addr_ = RawAddress::kEmpty;
};

/* ---- HID Host interface table ---- */

HWTEST_F(BtifHidProfileTest, BtifHid_HostTableLayout_001, TestSize.Level1)
{
    const bthh_interface_t *table = HostTable();
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(table->size, sizeof(bthh_interface_t));
    EXPECT_NE(table->init, nullptr);
    EXPECT_NE(table->connect, nullptr);
    EXPECT_NE(table->disconnect, nullptr);
    EXPECT_NE(table->virtual_unplug, nullptr);
    EXPECT_NE(table->set_info, nullptr);
    EXPECT_NE(table->get_protocol, nullptr);
    EXPECT_NE(table->set_protocol, nullptr);
    EXPECT_NE(table->get_idle_time, nullptr);
    EXPECT_NE(table->set_idle_time, nullptr);
    EXPECT_NE(table->get_report, nullptr);
    EXPECT_NE(table->set_report, nullptr);
    EXPECT_NE(table->send_data, nullptr);
    EXPECT_NE(table->cleanup, nullptr);
}

HWTEST_F(BtifHidProfileTest, BtifHid_HostInitNullCallbacks_002, TestSize.Level1)
{
    ASSERT_NE(HostTable()->init, nullptr);
    EXPECT_EQ(HostTable()->init(nullptr), BT_STATUS_PARM_INVALID);
}

HWTEST_F(BtifHidProfileTest, BtifHid_HostConnectNullAddr_003, TestSize.Level1)
{
    ASSERT_NE(HostTable()->connect, nullptr);
    EXPECT_EQ(HostTable()->connect(nullptr), BT_STATUS_PARM_INVALID);
}

HWTEST_F(BtifHidProfileTest, BtifHid_HostConnectBeforeInit_004, TestSize.Level1)
{
    ASSERT_NE(HostTable()->connect, nullptr);
    EXPECT_EQ(HostTable()->connect(&addr_), BT_STATUS_NOT_READY);
}

HWTEST_F(BtifHidProfileTest, BtifHid_HostDisconnectNullAddr_005, TestSize.Level1)
{
    ASSERT_NE(HostTable()->disconnect, nullptr);
    EXPECT_EQ(HostTable()->disconnect(nullptr), BT_STATUS_PARM_INVALID);
}

HWTEST_F(BtifHidProfileTest, BtifHid_HostDisconnectBeforeInit_006, TestSize.Level1)
{
    ASSERT_NE(HostTable()->disconnect, nullptr);
    EXPECT_EQ(HostTable()->disconnect(&addr_), BT_STATUS_NOT_READY);
}

HWTEST_F(BtifHidProfileTest, BtifHid_HostVirtualUnplugNullAddr_007, TestSize.Level1)
{
    ASSERT_NE(HostTable()->virtual_unplug, nullptr);
    EXPECT_EQ(HostTable()->virtual_unplug(nullptr), BT_STATUS_PARM_INVALID);
}

HWTEST_F(BtifHidProfileTest, BtifHid_HostVirtualUnplugBeforeInit_008, TestSize.Level1)
{
    ASSERT_NE(HostTable()->virtual_unplug, nullptr);
    /* VUP has no profile message yet: it forwards to disconnect, so it inherits its guard. */
    EXPECT_EQ(HostTable()->virtual_unplug(&addr_), BT_STATUS_NOT_READY);
}

HWTEST_F(BtifHidProfileTest, BtifHid_HostPassthroughApis_009, TestSize.Level1)
{
    const bthh_interface_t *table = HostTable();
    ASSERT_NE(table, nullptr);
    /* BR/EDR only port: the host profile has no HIDP request path, so these calls report
     * UNSUPPORTED instead of pretending the transaction went over the air. */
    bthh_hid_info_t hidInfo = {};
    EXPECT_EQ(table->set_info(&addr_, hidInfo), BT_STATUS_UNSUPPORTED);
    EXPECT_EQ(table->get_protocol(&addr_, BTHH_REPORT_MODE), BT_STATUS_UNSUPPORTED);
    EXPECT_EQ(table->set_protocol(&addr_, BTHH_BOOT_MODE), BT_STATUS_UNSUPPORTED);
    EXPECT_EQ(table->get_idle_time(&addr_), BT_STATUS_UNSUPPORTED);
    EXPECT_EQ(table->set_idle_time(&addr_, 0), BT_STATUS_UNSUPPORTED);
    EXPECT_EQ(table->get_report(&addr_, BTHH_INPUT_REPORT, 0, 0), BT_STATUS_UNSUPPORTED);
    EXPECT_EQ(table->set_report(&addr_, BTHH_OUTPUT_REPORT, nullptr), BT_STATUS_UNSUPPORTED);
    EXPECT_EQ(table->send_data(&addr_, nullptr), BT_STATUS_UNSUPPORTED);
}

HWTEST_F(BtifHidProfileTest, BtifHid_HostCleanupIdempotent_010, TestSize.Level1)
{
    ASSERT_NE(HostTable()->cleanup, nullptr);
    /* Cleanup before init must not touch the profile and must keep it not-ready. */
    HostTable()->cleanup();
    EXPECT_EQ(HostTable()->connect(&addr_), BT_STATUS_NOT_READY);
}

/* ---- HID Device interface table ---- */

HWTEST_F(BtifHidProfileTest, BtifHid_DeviceTableLayout_011, TestSize.Level1)
{
    const bthd_interface_t *table = DeviceTable();
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(table->size, sizeof(bthd_interface_t));
    EXPECT_NE(table->init, nullptr);
    EXPECT_NE(table->cleanup, nullptr);
    EXPECT_NE(table->register_app, nullptr);
    EXPECT_NE(table->unregister_app, nullptr);
    EXPECT_NE(table->connect, nullptr);
    EXPECT_NE(table->disconnect, nullptr);
    EXPECT_NE(table->send_report, nullptr);
    EXPECT_NE(table->report_error, nullptr);
    EXPECT_NE(table->virtual_cable_unplug, nullptr);
}

HWTEST_F(BtifHidProfileTest, BtifHid_DeviceInitNullCallbacks_012, TestSize.Level1)
{
    ASSERT_NE(DeviceTable()->init, nullptr);
    EXPECT_EQ(DeviceTable()->init(nullptr), BT_STATUS_PARM_INVALID);
}

HWTEST_F(BtifHidProfileTest, BtifHid_DeviceRegisterAppBeforeInit_013, TestSize.Level1)
{
    ASSERT_NE(DeviceTable()->register_app, nullptr);
    bthd_app_param_t appParam = {};
    bthd_qos_param_t inQos = {};
    bthd_qos_param_t outQos = {};
    EXPECT_EQ(DeviceTable()->register_app(&appParam, &inQos, &outQos), BT_STATUS_NOT_READY);
}

HWTEST_F(BtifHidProfileTest, BtifHid_DeviceUnregisterAppBeforeRegister_014, TestSize.Level1)
{
    ASSERT_NE(DeviceTable()->unregister_app, nullptr);
    EXPECT_EQ(DeviceTable()->unregister_app(), BT_STATUS_NOT_READY);
}

HWTEST_F(BtifHidProfileTest, BtifHid_DeviceConnectNullAddr_015, TestSize.Level1)
{
    ASSERT_NE(DeviceTable()->connect, nullptr);
    /* A valid address is not used here: it would start a real ACL connection. */
    EXPECT_EQ(DeviceTable()->connect(nullptr), BT_STATUS_PARM_INVALID);
}

HWTEST_F(BtifHidProfileTest, BtifHid_DeviceSendReportNoChannel_016, TestSize.Level1)
{
    ASSERT_NE(DeviceTable()->send_report, nullptr);
    uint8_t report[] = { 0x01, 0x00 };
    EXPECT_EQ(DeviceTable()->send_report(BTHD_REPORT_TYPE_INPUT, 0, sizeof(report), report), BT_STATUS_NOT_READY);
}

HWTEST_F(BtifHidProfileTest, BtifHid_DeviceReportErrorForwarded_017, TestSize.Level1)
{
    ASSERT_NE(DeviceTable()->report_error, nullptr);
    /* Not initialized: the task cannot be queued. */
    EXPECT_EQ(DeviceTable()->report_error(0x04), BT_STATUS_NOT_READY);
}

HWTEST_F(BtifHidProfileTest, BtifHid_DeviceVirtualCableUnplugForwarded_018, TestSize.Level1)
{
    ASSERT_NE(DeviceTable()->virtual_cable_unplug, nullptr);
    EXPECT_EQ(DeviceTable()->virtual_cable_unplug(), BT_STATUS_NOT_READY);
}

HWTEST_F(BtifHidProfileTest, BtifHid_DeviceDisconnectWithoutLink_019, TestSize.Level1)
{
    ASSERT_NE(DeviceTable()->disconnect, nullptr);
    EXPECT_EQ(DeviceTable()->disconnect(), BT_STATUS_NOT_READY);
}
