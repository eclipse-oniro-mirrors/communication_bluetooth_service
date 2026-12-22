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

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "hid_common.h"
#include "log_util.h"
#include "hid_device/BleHidDevice.h"
#include "hid_host/hid_host_ble.h"
#include "hid_host/hid_host_profile.h"
#include "platform/include/alarm.h"

using namespace testing::ext;
using namespace OHOS::bluetooth;

namespace {
constexpr uint8_t TEST_ADDR_BYTES[BT_ADDRESS_SIZE] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
constexpr char TEST_ADDR_STR[] = "11:22:33:44:55:66";

BtAddr MakeTestAddr()
{
    BtAddr addr = {};
    addr.type = BT_PUBLIC_DEVICE_ADDRESS;
    for (size_t i = 0; i < BT_ADDRESS_SIZE; ++i) {
        addr.addr[i] = TEST_ADDR_BYTES[i];
    }
    return addr;
}

class AlarmTestEnvironment : public testing::Environment {
public:
    void SetUp() override
    {
        EXPECT_EQ(AlarmModuleInit(), 0);
    }
};

static testing::Environment *const g_alarmEnvironment = testing::AddGlobalTestEnvironment(new AlarmTestEnvironment());
}  // namespace

/* Prerequisite: BleHidDevice's singleton must stay uninitialized for the whole
 * test binary; adding an Init-success test here would break the NOT_READY cases. */
class BleHidDeviceTest : public testing::Test {
};

HWTEST_F(BleHidDeviceTest, BleHidDevice_InitNullCallbacks_001, TestSize.Level1)
{
    EXPECT_EQ(BleHidDevice::GetInstance().Init(nullptr), BT_STATUS_PARM_INVALID);
}

HWTEST_F(BleHidDeviceTest, BleHidDevice_RegisterAppBeforeInit_002, TestSize.Level1)
{
    bthd_app_param_t appParam = {};
    bthd_qos_param_t inQos = {};
    bthd_qos_param_t outQos = {};
    EXPECT_EQ(BleHidDevice::GetInstance().RegisterApp(&appParam, &inQos, &outQos), BT_STATUS_NOT_READY);
}

HWTEST_F(BleHidDeviceTest, BleHidDevice_ConnectInvalidState_003, TestSize.Level1)
{
    RawAddress addr(std::array<uint8_t, RawAddress::kLength>{ 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 });
    EXPECT_EQ(BleHidDevice::GetInstance().Connect(nullptr), BT_STATUS_PARM_INVALID);
    EXPECT_EQ(BleHidDevice::GetInstance().Connect(&addr), BT_STATUS_NOT_READY);
}

HWTEST_F(BleHidDeviceTest, BleHidDevice_SendReportNotConnected_004, TestSize.Level1)
{
    uint8_t report[] = { 0x01, 0x00, 0x00 };
    EXPECT_EQ(BleHidDevice::GetInstance().SendReport(
                  BTHD_REPORT_TYPE_INPUT, 0, sizeof(report), report),
        BT_STATUS_NOT_READY);
    EXPECT_EQ(BleHidDevice::GetInstance().SendReport(BTHD_REPORT_TYPE_INPUT, 0, 0, nullptr), BT_STATUS_NOT_READY);
}

HWTEST_F(BleHidDeviceTest, BleHidDevice_DisconnectAndUnregisterWithoutConnection_005, TestSize.Level1)
{
    EXPECT_EQ(BleHidDevice::GetInstance().Disconnect(), BT_STATUS_SUCCESS);
    EXPECT_EQ(BleHidDevice::GetInstance().VirtualCableUnplug(), BT_STATUS_SUCCESS);
    /* HOGP has no error data unit. */
    EXPECT_EQ(BleHidDevice::GetInstance().ReportError(0x04), BT_STATUS_UNSUPPORTED);
    EXPECT_EQ(BleHidDevice::GetInstance().UnregisterApp(), BT_STATUS_SUCCESS);
}

HWTEST_F(BleHidDeviceTest, BleHidDevice_SendReportNonZeroIdRejected_006, TestSize.Level1)
{
    /* Single unnumbered input report: non-zero ID must be rejected. */
    uint8_t report[] = { 0x01, 0x00, 0x00 };
    EXPECT_EQ(BleHidDevice::GetInstance().SendReport(
                  BTHD_REPORT_TYPE_INPUT, 1, sizeof(report), report),
        BT_STATUS_PARM_INVALID);
}

class HidHostBleTest : public testing::Test {
protected:
    void SetUp() override
    {
        addr_ = MakeTestAddr();
        HidHostProfile::GetInstance().RemoveBleDeviceIfIdle(TEST_ADDR_STR);
    }

    void TearDown() override
    {
        HidHostProfile::GetInstance().RemoveBleDeviceIfIdle(TEST_ADDR_STR);
    }

    BtAddr addr_ = {};
};

HWTEST_F(HidHostBleTest, HidHostBleDevice_InitialState_001, TestSize.Level1)
{
    HidHostBleDevice device(addr_);
    EXPECT_EQ(device.GetAddrString(), TEST_ADDR_STR);
    EXPECT_TRUE(device.IsIdle());
    EXPECT_FALSE(device.IsReady());
    EXPECT_EQ(device.GetClientIf(), 0);
    EXPECT_EQ(device.GetConnId(), 0);
}

HWTEST_F(HidHostBleTest, HidHostBleDevice_IgnoreCallbacksWhenIdle_002, TestSize.Level1)
{
    HidHostBleDevice device(addr_);
    device.OnClientRegistered(0, 1);
    device.OnOpen(0, 1);
    device.OnSearchComplete(0, 0);
    device.OnGattDb(0, {});
    device.OnReadCharacteristic(0, 0, 0, {});
    device.OnReadDescriptor(0, 0, 0, {});
    device.OnWriteCharacteristic(0, 0, 0);
    device.OnWriteDescriptor(0, 0, 0);
    device.OnNotify(0, 0, { 0x01, 0x00 });
    device.OnClose(0, 0, 0);
    EXPECT_TRUE(device.IsIdle());
    EXPECT_FALSE(device.IsReady());
    EXPECT_EQ(device.GetClientIf(), 0);
    EXPECT_EQ(device.GetConnId(), 0);
}

HWTEST_F(HidHostBleTest, HidHostBleDevice_DisconnectWhenIdle_003, TestSize.Level1)
{
    HidHostBleDevice device(addr_);
    EXPECT_EQ(device.Disconnect(), 0);
    EXPECT_TRUE(device.IsIdle());
}

HWTEST_F(HidHostBleTest, HidHostProfile_BleDeviceReuseAndRemove_004, TestSize.Level1)
{
    HidHostProfile &profile = HidHostProfile::GetInstance();
    HidHostBleDevice *device = profile.GetOrCreateBleDevice(addr_);
    ASSERT_NE(device, nullptr);
    EXPECT_EQ(profile.GetOrCreateBleDevice(addr_), device);
    EXPECT_EQ(profile.FindBleByAddrString(TEST_ADDR_STR), device);
    EXPECT_TRUE(profile.IsLiveBleDevice(device));
    EXPECT_EQ(profile.FindBleByConnId(0x1234), nullptr);

    profile.RemoveBleDeviceIfIdle(TEST_ADDR_STR);
    EXPECT_EQ(profile.FindBleByAddrString(TEST_ADDR_STR), nullptr);
    EXPECT_FALSE(profile.IsLiveBleDevice(device));
}

HWTEST_F(HidHostBleTest, HidHostProfile_BleNotReadyGuards_005, TestSize.Level1)
{
    HidHostProfile &profile = HidHostProfile::GetInstance();
    EXPECT_EQ(profile.ConnectBle(addr_), BT_BAD_STATUS);
    EXPECT_EQ(profile.DisconnectBle(addr_), BT_BAD_STATUS);
    profile.RemoveBleDeviceIfIdle(TEST_ADDR_STR);
    SUCCEED();
}

/* Pure report-map parser cases: no fixture state or profile singleton involved. */
class HidHostBleReportMapParseTest : public testing::Test {
};

HWTEST_F(HidHostBleReportMapParseTest, ParseReportMapSingleReport_006, TestSize.Level1)
{
    /* Usage Page, Report Size 8, Report Count 4, Report ID 1, Input. */
    const std::vector<uint8_t> reportMap = { 0x05, 0x01, 0x75, 0x08, 0x95, 0x04, 0x85, 0x01, 0x81, 0x02 };
    const auto reports = HidHostBleDevice::ParseReportMapEntries(reportMap);
    ASSERT_EQ(reports.size(), 1U);
    EXPECT_EQ(reports[0].id, 0x01);
    EXPECT_EQ(reports[0].dataLen, 4U);
}

HWTEST_F(HidHostBleReportMapParseTest, ParseReportMapMultiReport_007, TestSize.Level1)
{
    /* Same report size, two report IDs: lengths 4 and 3 must stay separate. */
    const std::vector<uint8_t> reportMap = { 0x05, 0x01, 0x75, 0x08, 0x95, 0x04, 0x85, 0x01, 0x81, 0x02,
        0x95, 0x03, 0x85, 0x02, 0x81, 0x02 };
    const auto reports = HidHostBleDevice::ParseReportMapEntries(reportMap);
    ASSERT_EQ(reports.size(), 2U);
    EXPECT_EQ(reports[0].id, 0x01);
    EXPECT_EQ(reports[0].dataLen, 4U);
    EXPECT_EQ(reports[1].id, 0x02);
    EXPECT_EQ(reports[1].dataLen, 3U);
}

HWTEST_F(HidHostBleReportMapParseTest, ParseReportMapSkipsLongItem_008, TestSize.Level1)
{
    /* Long item (tag 0, 3 data bytes) followed by a valid input report. */
    const std::vector<uint8_t> reportMap = { 0xFE, 0x03, 0x00, 0xAA, 0xBB, 0xCC,
        0x75, 0x08, 0x95, 0x04, 0x85, 0x01, 0x81, 0x02 };
    const auto reports = HidHostBleDevice::ParseReportMapEntries(reportMap);
    ASSERT_EQ(reports.size(), 1U);
    EXPECT_EQ(reports[0].id, 0x01);
    EXPECT_EQ(reports[0].dataLen, 4U);
}

HWTEST_F(HidHostBleReportMapParseTest, ParseReportMapMalformed_009, TestSize.Level1)
{
    /* Truncated short item, truncated long item and an input without a report ID. */
    EXPECT_TRUE(HidHostBleDevice::ParseReportMapEntries({ 0x75 }).empty());
    EXPECT_TRUE(HidHostBleDevice::ParseReportMapEntries({ 0xFE }).empty());
    EXPECT_TRUE(HidHostBleDevice::ParseReportMapEntries({ 0x75, 0x08, 0x95, 0x04, 0x81, 0x02 }).empty());
}

HWTEST_F(HidHostBleReportMapParseTest, ParseReportMapRounding_010, TestSize.Level1)
{
    /* 3-bit fields x 3 = 9 bits -> rounded up to 2 bytes. */
    const std::vector<uint8_t> reportMap = { 0x75, 0x03, 0x95, 0x03, 0x85, 0x01, 0x81, 0x02 };
    const auto reports = HidHostBleDevice::ParseReportMapEntries(reportMap);
    ASSERT_EQ(reports.size(), 1U);
    EXPECT_EQ(reports[0].id, 0x01);
    EXPECT_EQ(reports[0].dataLen, 2U);
}

HWTEST_F(HidHostBleReportMapParseTest, ParseReportMapFourByteItem_011, TestSize.Level1)
{
    /* Report Count encoded as a 4-byte short item: 0x97 0x02 0x00 0x00 0x00. */
    const std::vector<uint8_t> reportMap = { 0x97, 0x02, 0x00, 0x00, 0x00,
        0x75, 0x08, 0x85, 0x01, 0x81, 0x02 };
    const auto reports = HidHostBleDevice::ParseReportMapEntries(reportMap);
    ASSERT_EQ(reports.size(), 1U);
    EXPECT_EQ(reports[0].id, 0x01);
    EXPECT_EQ(reports[0].dataLen, 2U);
}

HWTEST_F(HidHostBleReportMapParseTest, ParseReportMapSameIdAccumulates_012, TestSize.Level1)
{
    /* Two Input items with the same report ID merge their bit counts (16 + 8 = 3 bytes). */
    const std::vector<uint8_t> reportMap = { 0x75, 0x08, 0x95, 0x02, 0x85, 0x01, 0x81, 0x02,
        0x95, 0x01, 0x81, 0x03 };
    const auto reports = HidHostBleDevice::ParseReportMapEntries(reportMap);
    ASSERT_EQ(reports.size(), 1U);
    EXPECT_EQ(reports[0].id, 0x01);
    EXPECT_EQ(reports[0].dataLen, 3U);
}

class HidHostBleReportReferenceTest : public testing::Test {
};

HWTEST_F(HidHostBleReportReferenceTest, ParseReportReferenceInput_013, TestSize.Level1)
{
    const auto ref = HidHostBleDevice::ParseReportReference({ 0x02, 0x01 });
    EXPECT_TRUE(ref.valid);
    EXPECT_EQ(ref.id, 0x02);
    EXPECT_EQ(ref.type, 0x01);
}

HWTEST_F(HidHostBleReportReferenceTest, ParseReportReferenceMalformed_014, TestSize.Level1)
{
    EXPECT_FALSE(HidHostBleDevice::ParseReportReference({}).valid);
    EXPECT_FALSE(HidHostBleDevice::ParseReportReference({ 0x01 }).valid);
}

HWTEST_F(HidHostBleReportReferenceTest, ResolveInputReportOrderIndependent_015, TestSize.Level1)
{
    const std::vector<HidHostBleDevice::ReportMapReport> inputs = { { 0x02, 3 }, { 0x01, 4 } };
    HidHostBleDevice::ReportMapReport bound {};
    auto ref = HidHostBleDevice::ParseReportReference({ 0x01, 0x01 });
    ASSERT_TRUE(HidHostBleDevice::ResolveInputReport(ref, inputs, bound));
    EXPECT_EQ(bound.id, 0x01);
    EXPECT_EQ(bound.dataLen, 4U);

    ref = HidHostBleDevice::ParseReportReference({ 0x02, 0x01 });
    ASSERT_TRUE(HidHostBleDevice::ResolveInputReport(ref, inputs, bound));
    EXPECT_EQ(bound.id, 0x02);
    EXPECT_EQ(bound.dataLen, 3U);
}

HWTEST_F(HidHostBleReportReferenceTest, ResolveInputReportRejectsInvalid_016, TestSize.Level1)
{
    const std::vector<HidHostBleDevice::ReportMapReport> inputs = { { 0x01, 4 } };
    HidHostBleDevice::ReportMapReport bound {};
    auto ref = HidHostBleDevice::ParseReportReference({ 0x03, 0x01 });
    EXPECT_FALSE(HidHostBleDevice::ResolveInputReport(ref, inputs, bound));
    /* Report type Output must not bind as an input report. */
    ref = HidHostBleDevice::ParseReportReference({ 0x01, 0x02 });
    EXPECT_FALSE(HidHostBleDevice::ResolveInputReport(ref, inputs, bound));
    HidHostBleDevice::ReportReferenceInfo invalid {};
    EXPECT_FALSE(HidHostBleDevice::ResolveInputReport(invalid, inputs, bound));
}

class HidCommonAddressTest : public testing::Test {
};

HWTEST_F(HidCommonAddressTest, RawToBtAddrDefaultAndExplicitType, TestSize.Level1)
{
    const RawAddress raw(std::array<uint8_t, RawAddress::kLength>{ 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 });
    BtAddr addr = {};
    RawToBtAddr(raw, &addr);
    EXPECT_EQ(addr.type, BT_PUBLIC_DEVICE_ADDRESS);
    EXPECT_EQ(memcmp(addr.addr, TEST_ADDR_BYTES, BT_ADDRESS_SIZE), 0);
    EXPECT_EQ(BtAddrToString(addr), TEST_ADDR_STR);
    EXPECT_EQ(RawToAddrString(raw), TEST_ADDR_STR);

    BtAddr randomAddr = {};
    RawToBtAddr(raw, &randomAddr, BT_RANDOM_DEVICE_ADDRESS);
    EXPECT_EQ(randomAddr.type, BT_RANDOM_DEVICE_ADDRESS);
    EXPECT_EQ(memcmp(randomAddr.addr, TEST_ADDR_BYTES, BT_ADDRESS_SIZE), 0);

    /* Null output must be ignored instead of dereferenced. */
    RawToBtAddr(raw, nullptr);
}

HWTEST_F(HidCommonAddressTest, BtAddrToRawRoundTrip, TestSize.Level1)
{
    const BtAddr addr = MakeTestAddr();
    const RawAddress raw = BtAddrToRaw(addr);
    EXPECT_EQ(memcmp(raw.address, TEST_ADDR_BYTES, BT_ADDRESS_SIZE), 0);

    RawAddress out(std::array<uint8_t, RawAddress::kLength>{});
    BtAddrToRaw(addr, &out);
    EXPECT_EQ(memcmp(out.address, TEST_ADDR_BYTES, BT_ADDRESS_SIZE), 0);

    /* Null output must be ignored instead of dereferenced. */
    BtAddrToRaw(addr, nullptr);
}

HWTEST_F(HidCommonAddressTest, ZeroAddressString, TestSize.Level1)
{
    const BtAddr zero = {};
    EXPECT_EQ(BtAddrToString(zero), "00:00:00:00:00:00");
}
