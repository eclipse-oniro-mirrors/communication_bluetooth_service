/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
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

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "btif/core/core_ble_scan_filter_internal.h"
#include "btif/core/core_ble_scan_filter.h"
#include "btif/core/core_ble_scanner.h"
#include "btif/profiles/gatt/gatt.h"
#include "alarm.h"
#include "btm.h"
#include "gap_le_if.h"
#include "hci/hci_error.h"

/* hci_error.h defines HCI_SUCCESS as a macro while the stack_interface header
 * hci_error_code.h declares it as an enum value; drop the macro so both header
 * worlds can coexist in this translation unit. Uses below resolve to the enum.
 */
#undef HCI_SUCCESS

#include "hardware/ble_scanner.h"
#include "hardware/bluetooth.h"
#include "hardware/bt_common_types.h"
#include "hci/hci_le_vendor_capabilities.h"
#include "hci/hci_le_vendor_packets.h"
#include "hci_vendor_if.h"
#include "packet.h"
#include "securec.h"
#include "types/bluetooth/uuid.h"
#include "types/raw_address.h"

using namespace testing::ext;

using bluetooth::soft_filter::FILTER_INDEX_ALL;

/* APCF adv filter type codes, duplicated per test convention: the engine
 * keeps its own copy (constexpr, internal linkage) in core_ble_scan_filter_internal.cpp. */
constexpr uint8_t BTM_BLE_PF_ADDR_FILTER = 0;
constexpr uint8_t BTM_BLE_PF_SRVC_DATA = 1;
constexpr uint8_t BTM_BLE_PF_SRVC_UUID = 2;
constexpr uint8_t BTM_BLE_PF_SRVC_SOL_UUID = 3;
constexpr uint8_t BTM_BLE_PF_LOCAL_NAME = 4;
constexpr uint8_t BTM_BLE_PF_SRVC_DATA_PATTERN = 6;

/* The engine reports through BtifGetGattScannerCallbacks() (the btgatt
 * callback table). The test binary provides its own copy of that symbol
 * (the production one stays hidden inside libbtstack) so fixtures can
 * install a mock table here. */
const btgatt_scanner_callbacks_t *BtifGetGattScannerCallbacks();

/* Poll interval inside WaitForCondition and the shutdown settle window in
 * TearDown: short enough to keep tests fast, long enough to yield the CPU. */
constexpr int K_WAIT_POLL_MS = 5;
constexpr int K_DISABLE_SETTLE_MS = 500;

namespace {

struct MockScannerSink {
    btgatt_track_adv_info_t lastTrack = {};
    std::vector<uint8_t> lastAdvPacket;
    std::vector<uint8_t> lastScanResponse;
    bool trackCalled = false;
    bool batchReportsCalled = false;
    int batchReportsClientIf = 0;
    int batchReportsStatus = -1;
    int batchReportsFormat = -1;
    int batchReportsNumRecords = -1;
    std::vector<uint8_t> batchReportsData;
    bool batchThresholdCalled = false;

    void Reset()
    {
        lastTrack = {};
        lastAdvPacket.clear();
        lastScanResponse.clear();
        trackCalled = false;
        batchReportsCalled = false;
        batchReportsClientIf = 0;
        batchReportsStatus = -1;
        batchReportsFormat = -1;
        batchReportsNumRecords = -1;
        batchReportsData.clear();
        batchThresholdCalled = false;
    }
};

MockScannerSink *g_mockSink = nullptr;

void MockTrackAdvCb(btgatt_track_adv_info_t *info)
{
    if (g_mockSink == nullptr || info == nullptr) {
        return;
    }
    g_mockSink->lastTrack = *info;
    g_mockSink->lastAdvPacket.assign(info->p_adv_pkt_data, info->p_adv_pkt_data + info->adv_pkt_len);
    g_mockSink->lastScanResponse.assign(
        info->p_scan_rsp_data, info->p_scan_rsp_data + info->scan_rsp_len);
    g_mockSink->trackCalled = true;
}

void MockBatchReportsCb(int clientIf, int status, int reportFormat, int numRecords,
    std::vector<uint8_t> data)
{
    if (g_mockSink == nullptr) {
        return;
    }
    g_mockSink->batchReportsCalled = true;
    g_mockSink->batchReportsClientIf = clientIf;
    g_mockSink->batchReportsStatus = status;
    g_mockSink->batchReportsFormat = reportFormat;
    g_mockSink->batchReportsNumRecords = numRecords;
    g_mockSink->batchReportsData = std::move(data);
}

void MockBatchThresholdCb(int /*clientIf*/)
{
    if (g_mockSink != nullptr) {
        g_mockSink->batchThresholdCalled = true;
    }
}

btgatt_scanner_callbacks_t g_mockScannerCallbacks = {
    .scan_result_cb = nullptr,
    .batchscan_reports_cb = MockBatchReportsCb,
    .batchscan_threshold_cb = MockBatchThresholdCb,
    .track_adv_event_cb = MockTrackAdvCb,
};

}  // namespace

/* Test-local definition; the production symbol is hidden in libbtstack. */
const btgatt_scanner_callbacks_t *BtifGetGattScannerCallbacks()
{
    return &g_mockScannerCallbacks;
}

/* ------------------------------------------------------------------ *
 * Scan state machine (core_ble_scanner) mocks.
 * The scanner drives GAPIF/BTM adapter entry points; defining them here
 * interposes over libbtstack.so (same executable-copy model as
 * BtifGetGattScannerCallbacks above) so the test can capture the registered
 * callbacks and script HCI command-complete statuses.
 * ------------------------------------------------------------------ */
static const GapScanCallback *g_scanCb = nullptr;
static const GapExScanCallback *g_exScanCb = nullptr;
static std::atomic<int> g_legacyParamCalls {0};
static std::atomic<int> g_legacyEnableCalls {0};
static std::atomic<int> g_legacyDisableCalls {0};
static std::atomic<int> g_extParamCalls {0};
static std::atomic<int> g_extEnableCalls {0};
static std::atomic<int> g_extDisableCalls {0};

int GAPIF_RegisterScanCallback(const GapScanCallback *callback, void *context)
{
    (void)context;
    g_scanCb = callback;
    return BT_SUCCESS;
}

int GAPIF_RegisterExScanCallback(const GapExScanCallback *callback, void *context)
{
    (void)context;
    g_exScanCb = callback;
    return BT_SUCCESS;
}

int GAPIF_LeSetRole(uint8_t role)
{
    (void)role;
    return BT_SUCCESS;
}

int GAPIF_LeScanSetParam(GapLeScanParam param, uint8_t scanFilterPolity)
{
    (void)param;
    (void)scanFilterPolity;
    ++g_legacyParamCalls;
    return BT_SUCCESS;
}

int GAPIF_LeScanSetEnable(uint8_t scanEnable, uint8_t filterDuplicates)
{
    (void)filterDuplicates;
    if (scanEnable != 0) {
        ++g_legacyEnableCalls;
    } else {
        ++g_legacyDisableCalls;
    }
    return BT_SUCCESS;
}

int GAPIF_LeExScanSetParam(uint8_t scanFilterPolity, uint8_t scanPhys, const GapLeScanParam param[])
{
    (void)scanFilterPolity;
    (void)scanPhys;
    (void)param;
    ++g_extParamCalls;
    return BT_SUCCESS;
}

int GAPIF_LeExScanSetEnable(uint8_t scanEnable, uint8_t filterDuplicates, uint16_t duration, uint16_t period)
{
    (void)filterDuplicates;
    (void)duration;
    (void)period;
    if (scanEnable != 0) {
        ++g_extEnableCalls;
    } else {
        ++g_extDisableCalls;
    }
    return BT_SUCCESS;
}

bool BTM_IsControllerSupportLeSetExtendedScanParameters()
{
    return true;
}

bool BTM_IsControllerSupportLeSetExtendedScanEnable()
{
    return true;
}

namespace OHOS {
namespace Bluetooth {
namespace {

/* ------------------------------------------------------------------ *
 * BtLeScanner APCF integration tests.
 * ------------------------------------------------------------------ */

struct HciSendRecord {
    uint16_t opCode = 0;
    std::vector<uint8_t> param;
};

static std::vector<HciSendRecord> g_sendRecords;
static int g_sendResult = BT_SUCCESS;

static int MockSendCmd(uint16_t opCode, const void *param, size_t paramLength)
{
    HciSendRecord rec;
    rec.opCode = opCode;
    if (param != nullptr && paramLength > 0) {
        rec.param.assign(static_cast<const uint8_t *>(param),
            static_cast<const uint8_t *>(param) + paramLength);
    }
    g_sendRecords.push_back(rec);
    return g_sendResult;
}

class ApcfScannerTest : public testing::Test {
protected:
    static constexpr int clientIf = 7;
    static constexpr uint8_t filterIndex = 5;

    /* Standard service filter parameter values shared by the tests below. */
    static constexpr uint8_t serviceListLogicType = 2;
    static constexpr uint16_t serviceFoundTimeout = 100;
    static constexpr uint16_t serviceLostTimeout = 200;
    static constexpr uint8_t serviceTrackingEntries = 10;

    /* APCF SET_FILTERING_PARAM parameter block layout (18 bytes): subcode(1)
     * action(1) filter index(1) feature selection(2) list logic(2) filter
     * logic(1) rssi high(1) delivery mode(1) found timeout(2) found timeout
     * count(1) rssi low(1) lost timeout(2) tracking entries(2). */
    static constexpr size_t setFilteringParamIndexOffset = 2;
    static constexpr size_t setFilteringParamFeatureOffset = 3;
    static constexpr size_t setFilteringParamListLogicOffset = 5;
    static constexpr size_t setFilteringParamFilterLogicOffset = 7;
    static constexpr size_t setFilteringParamRssiHighOffset = 8;
    static constexpr size_t setFilteringParamDeliveryModeOffset = 9;
    static constexpr size_t setFilteringParamFoundTimeoutOffset = 10;
    static constexpr size_t setFilteringParamFoundTimeoutCntOffset = 12;
    static constexpr size_t setFilteringParamRssiLowOffset = 13;
    static constexpr size_t setFilteringParamLostTimeoutOffset = 14;
    static constexpr size_t setFilteringParamTrackingEntriesOffset = 16;

    MockScannerSink mockSink_;

    void SetUp() override
    {
        HciVendorClose();
        HciVendorInit();
        HciLeVendorCapabilitiesClear();
        bluetooth::core::CoreApcfResetForTest();
        g_sendRecords.clear();
        g_sendResult = BT_SUCCESS;
        HCIVIF_SetSendCmdHook(MockSendCmd);
        g_mockSink = &mockSink_;
        mockSink_.Reset();
    }

    void TearDown() override
    {
        g_mockSink = nullptr;
        HCIVIF_SetSendCmdHook(nullptr);
        HciVendorClose();
    }

    void SimulateVendorCapabilitiesApcf()
    {
        /* status + maxAdvt + rpa + storage(LE) + maxIrk + filtering_support=1 + max_filter=16
         * + act_energy + version(2) + total_trackable(2) */
        uint8_t probeRsp[] = {0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x01, 0x10,
                              0x00, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00};
        HciEventOnVendorCommandComplete(LE_GET_VENDOR_CAPABILITIES_OPCODE, probeRsp, sizeof(probeRsp));
    }

    /* Adds one broadcaster-address content entry and answers its completion,
     * leaving the send-record queue empty (the clear tests start from there). */
    static void AddBroadcasterAddressEntry()
    {
        ApcfCommand cmd {};
        cmd.type = 0; /* BROADCASTER_ADDRESS */
        constexpr size_t kBtAddressSize = 6;
        std::array<uint8_t, kBtAddressSize> addr = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
        ASSERT_EQ(memcpy_s(cmd.address.address, sizeof(cmd.address.address), addr.data(), addr.size()), EOK);
        cmd.addr_type = 0x00;

        bool addCbCalled = false;
        uint8_t addStatus = BT_STATUS_FAIL;
        bluetooth::core::CoreApcfScanFilterAdd(filterIndex, {cmd},
            [&addCbCalled, &addStatus](uint8_t, uint8_t, uint8_t, uint8_t status) {
                addCbCalled = true;
                addStatus = status;
            });
        uint8_t addRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_BROADCASTER_ADDRESS,
            LE_ADV_FILTER_ACTION_ADD, 0x09};
        HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, addRsp, sizeof(addRsp));
        EXPECT_TRUE(addCbCalled);
        EXPECT_EQ(addStatus, BT_STATUS_SUCCESS);
        g_sendRecords.clear();
    }

    /* Answers the ENABLE lamp-off that rides the queue behind a content sweep,
     * so a follow-up operation starts from an idle queue. */
    static void AnswerLampOffTail()
    {
        ASSERT_EQ(g_sendRecords.size(), 8u);
        const HciSendRecord &lampOff = g_sendRecords.back();
        EXPECT_EQ(lampOff.param[0], LE_ADV_FILTER_SUBCODE_ENABLE);
        uint8_t lampOffRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_ENABLE, 0x00};
        HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, lampOffRsp, sizeof(lampOffRsp));
    }

    /* Boots the APCF path to "lamp on, queue drained": enable, caps probe,
     * READ_EXT_FEATURES and ENABLE completions, then clears the records. */
    void BootApcfPath()
    {
        bluetooth::core::CoreApcfScanFilterEnable(true, [](uint8_t, uint8_t) {});
        SimulateVendorCapabilitiesApcf();
        uint8_t readExtRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES, 0x03, 0x00};
        HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, readExtRsp, sizeof(readExtRsp));
        uint8_t enableRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_ENABLE, 0x01};
        HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, enableRsp, sizeof(enableRsp));
        g_sendRecords.clear();
    }

    static std::unique_ptr<btgatt_filt_param_setup_t> MakeServiceFiltParam()
    {
        auto filtParam = std::make_unique<btgatt_filt_param_setup_t>();
        filtParam->feat_seln = 1;
        filtParam->list_logic_type = serviceListLogicType;
        filtParam->filt_logic_type = 0;
        filtParam->rssi_high_thres = 0x80;
        filtParam->dely_mode = LE_ADV_FILTER_DELIVERY_MODE_IMMEDIATE;
        filtParam->found_timeout = serviceFoundTimeout;
        filtParam->found_timeout_cnt = 1;
        filtParam->rssi_low_thres = 0x40;
        filtParam->lost_timeout = serviceLostTimeout;
        filtParam->num_of_tracking_entries = serviceTrackingEntries;
        return filtParam;
    }

    /* VSE tracking event, "found with info" layout: fixed tx power, rssi and
     * timestamp values so the assertions can check the parsed fields. */
    static constexpr int8_t trackingEventTxPowerDbm = -0x3D; /* -61 dBm */
    static constexpr int8_t trackingEventRssiDbm = -45;
    static constexpr uint16_t trackingEventTimestamp = 0x1234;
    static constexpr uint8_t trackingEventTimestampShift = 8;
    static std::vector<uint8_t> BuildFoundTrackingEventPayload(uint8_t index,
        const uint8_t (&addr)[RawAddress::kLength],
        const std::vector<uint8_t> &adv, const std::vector<uint8_t> &scanRsp)
    {
        std::vector<uint8_t> payload;
        payload.push_back(LE_VSE_SUBCODE_TRACKING);
        payload.push_back(index);
        payload.push_back(0); /* advertiser_state: found */
        payload.push_back(0); /* advertiser_info_present */
        payload.insert(payload.end(), addr, addr + RawAddress::kLength);
        payload.push_back(0x00); /* advertiser_address_type */
        payload.push_back(static_cast<uint8_t>(trackingEventTxPowerDbm)); /* tx_power */
        payload.push_back(static_cast<uint8_t>(trackingEventRssiDbm)); /* rssi */
        payload.push_back(static_cast<uint8_t>(trackingEventTimestamp & 0xFF)); /* timestamp LE */
        payload.push_back(static_cast<uint8_t>(trackingEventTimestamp >> trackingEventTimestampShift));
        payload.push_back(static_cast<uint8_t>(adv.size()));
        payload.insert(payload.end(), adv.begin(), adv.end());
        payload.push_back(static_cast<uint8_t>(scanRsp.size()));
        payload.insert(payload.end(), scanRsp.begin(), scanRsp.end());
        return payload;
    }

    static void DispatchVendorEventPayload(const std::vector<uint8_t> &payload)
    {
        Packet *pkt = PacketMalloc(0, 0, static_cast<uint32_t>(payload.size()));
        ASSERT_NE(pkt, nullptr);
        Buffer *buf = PacketContinuousPayload(pkt);
        ASSERT_NE(buf, nullptr);
        uint8_t *p = static_cast<uint8_t *>(BufferPtr(buf));
        ASSERT_NE(p, nullptr);
        ASSERT_EQ(memcpy_s(p, payload.size(), payload.data(), payload.size()), EOK);
        HciEventOnVendorSpecificEvent(pkt);
        PacketFree(pkt);
    }
};

HWTEST_F(ApcfScannerTest, ScanFilterEnable_SelectsApcfPathAndSendsEnable, TestSize.Level1)
{
    bool cbCalled = false;
    uint8_t cbStatus = BT_STATUS_FAIL;
    bluetooth::core::CoreApcfScanFilterEnable(true, [&cbCalled, &cbStatus](uint8_t /*action*/, uint8_t status) {
        cbCalled = true;
        cbStatus = status;
    });

    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].opCode, LE_GET_VENDOR_CAPABILITIES_OPCODE);

    SimulateVendorCapabilitiesApcf();

    ASSERT_EQ(g_sendRecords.size(), 2u);
    EXPECT_EQ(g_sendRecords[1].opCode, LE_ADV_FILTER_OPCODE);
    EXPECT_EQ(g_sendRecords[1].param[0], LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES);

    uint8_t readExtRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES, 0x03, 0x00};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, readExtRsp, sizeof(readExtRsp));

    ASSERT_EQ(g_sendRecords.size(), 3u);
    EXPECT_EQ(g_sendRecords[2].opCode, LE_ADV_FILTER_OPCODE);
    EXPECT_EQ(g_sendRecords[2].param[0], LE_ADV_FILTER_SUBCODE_ENABLE);
    EXPECT_EQ(g_sendRecords[2].param[1], 1);

    uint8_t enableRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_ENABLE, 0x01};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, enableRsp, sizeof(enableRsp));

    EXPECT_TRUE(cbCalled);
    EXPECT_EQ(cbStatus, BT_STATUS_SUCCESS);
}

HWTEST_F(ApcfScannerTest, ScanFilterParamSetupAdd_QueuesSetFilteringParameters, TestSize.Level1)
{
    BootApcfPath();

    auto filtParam = MakeServiceFiltParam();

    bool cbCalled = false;
    bluetooth::core::CoreApcfScanFilterParamSetup(clientIf, LE_ADV_FILTER_ACTION_ADD, filterIndex,
        filtParam.get(), [&cbCalled](uint8_t /*avblSpace*/, uint8_t /*action*/, uint8_t status) {
            cbCalled = true;
            EXPECT_EQ(status, BT_STATUS_SUCCESS);
        });

    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].opCode, LE_ADV_FILTER_OPCODE);
    EXPECT_EQ(g_sendRecords[0].param[0], LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM);
    EXPECT_EQ(g_sendRecords[0].param[1], LE_ADV_FILTER_ACTION_ADD);
    EXPECT_EQ(g_sendRecords[0].param[setFilteringParamIndexOffset], filterIndex);
    EXPECT_EQ(g_sendRecords[0].param.size(), 18u);

    uint8_t rsp[] = {0x00, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        LE_ADV_FILTER_ACTION_ADD, 0x0A};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, rsp, sizeof(rsp));
    EXPECT_TRUE(cbCalled);
}

HWTEST_F(ApcfScannerTest, ParamSetupAdd_RepeatedAttempts_ResyncThenSuccess, TestSize.Level1)
{
    BootApcfPath();

    auto filtParam = MakeServiceFiltParam();

    bool cbCalled = false;
    uint8_t cbStatus = BT_STATUS_FAIL;
    bluetooth::core::CoreApcfScanFilterParamSetup(clientIf, LE_ADV_FILTER_ACTION_ADD, filterIndex,
        filtParam.get(), [&cbCalled, &cbStatus](uint8_t, uint8_t, uint8_t status) {
            cbCalled = true;
            cbStatus = status;
        });

    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].param[1], LE_ADV_FILTER_ACTION_ADD);

    /* Stale entry: firmware rejects the repeated ADD with 0x17, expect compensating DELETE. */
    uint8_t busyRsp[] = {HCI_REPEATED_ATTEMPTS, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        LE_ADV_FILTER_ACTION_ADD};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, busyRsp, sizeof(busyRsp));

    ASSERT_EQ(g_sendRecords.size(), 2u);
    EXPECT_EQ(g_sendRecords[1].opCode, LE_ADV_FILTER_OPCODE);
    EXPECT_EQ(g_sendRecords[1].param[0], LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM);
    EXPECT_EQ(g_sendRecords[1].param[1], LE_ADV_FILTER_ACTION_DELETE);
    EXPECT_EQ(g_sendRecords[1].param[setFilteringParamIndexOffset], filterIndex);
    EXPECT_EQ(g_sendRecords[1].param.size(), 3u);
    EXPECT_FALSE(cbCalled);

    uint8_t deleteRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        LE_ADV_FILTER_ACTION_DELETE, 0x0A};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, deleteRsp, sizeof(deleteRsp));

    /* DELETE accepted: original ADD is re-driven. */
    ASSERT_EQ(g_sendRecords.size(), 3u);
    EXPECT_EQ(g_sendRecords[2].opCode, LE_ADV_FILTER_OPCODE);
    EXPECT_EQ(g_sendRecords[2].param[0], LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM);
    EXPECT_EQ(g_sendRecords[2].param[1], LE_ADV_FILTER_ACTION_ADD);
    EXPECT_EQ(g_sendRecords[2].param[setFilteringParamIndexOffset], filterIndex);
    EXPECT_FALSE(cbCalled);

    uint8_t addRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        LE_ADV_FILTER_ACTION_ADD, 0x0A};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, addRsp, sizeof(addRsp));

    EXPECT_TRUE(cbCalled);
    EXPECT_EQ(cbStatus, BT_STATUS_SUCCESS);
}

HWTEST_F(ApcfScannerTest, ParamSetupAdd_RepeatedAttempts_ResyncDeleteFails, TestSize.Level1)
{
    bluetooth::core::CoreApcfScanFilterEnable(true, [](uint8_t, uint8_t) {});
    SimulateVendorCapabilitiesApcf();
    uint8_t readExtRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES, 0x03, 0x00};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, readExtRsp, sizeof(readExtRsp));
    uint8_t enableRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_ENABLE, 0x01};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, enableRsp, sizeof(enableRsp));
    g_sendRecords.clear();

    auto filtParam = std::make_unique<btgatt_filt_param_setup_t>();
    filtParam->feat_seln = 1;
    filtParam->rssi_high_thres = 0x80;
    filtParam->dely_mode = 0x00; /* IMMEDIATE */

    bool cbCalled = false;
    uint8_t cbStatus = BT_STATUS_SUCCESS;
    bluetooth::core::CoreApcfScanFilterParamSetup(clientIf, LE_ADV_FILTER_ACTION_ADD, filterIndex,
        filtParam.get(), [&cbCalled, &cbStatus](uint8_t, uint8_t, uint8_t status) {
            cbCalled = true;
            cbStatus = status;
        });

    ASSERT_EQ(g_sendRecords.size(), 1u);

    uint8_t busyRsp[] = {HCI_REPEATED_ATTEMPTS, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        LE_ADV_FILTER_ACTION_ADD};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, busyRsp, sizeof(busyRsp));

    ASSERT_EQ(g_sendRecords.size(), 2u);
    EXPECT_EQ(g_sendRecords[1].param[1], LE_ADV_FILTER_ACTION_DELETE);
    EXPECT_FALSE(cbCalled);

    /* Compensating DELETE itself fails: finish with the original 0x17 status. */
    uint8_t deleteFailRsp[] = {0x0C, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        LE_ADV_FILTER_ACTION_DELETE};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, deleteFailRsp, sizeof(deleteFailRsp));

    EXPECT_TRUE(cbCalled);
    EXPECT_EQ(cbStatus, HCI_REPEATED_ATTEMPTS);
}

HWTEST_F(ApcfScannerTest, ParamSetupAdd_RepeatedAttemptsTwice_NoLoop, TestSize.Level1)
{
    bluetooth::core::CoreApcfScanFilterEnable(true, [](uint8_t, uint8_t) {});
    SimulateVendorCapabilitiesApcf();
    uint8_t readExtRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES, 0x03, 0x00};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, readExtRsp, sizeof(readExtRsp));
    uint8_t enableRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_ENABLE, 0x01};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, enableRsp, sizeof(enableRsp));
    g_sendRecords.clear();

    auto filtParam = std::make_unique<btgatt_filt_param_setup_t>();
    filtParam->feat_seln = 1;
    filtParam->rssi_high_thres = 0x80;
    filtParam->dely_mode = 0x00; /* IMMEDIATE */

    bool cbCalled = false;
    uint8_t cbStatus = BT_STATUS_SUCCESS;
    bluetooth::core::CoreApcfScanFilterParamSetup(clientIf, LE_ADV_FILTER_ACTION_ADD, filterIndex,
        filtParam.get(), [&cbCalled, &cbStatus](uint8_t, uint8_t, uint8_t status) {
            cbCalled = true;
            cbStatus = status;
        });

    ASSERT_EQ(g_sendRecords.size(), 1u);

    uint8_t busyRsp[] = {HCI_REPEATED_ATTEMPTS, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        LE_ADV_FILTER_ACTION_ADD};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, busyRsp, sizeof(busyRsp));
    ASSERT_EQ(g_sendRecords.size(), 2u);
    EXPECT_EQ(g_sendRecords[1].param[1], LE_ADV_FILTER_ACTION_DELETE);

    uint8_t deleteRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        LE_ADV_FILTER_ACTION_DELETE, 0x0A};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, deleteRsp, sizeof(deleteRsp));
    ASSERT_EQ(g_sendRecords.size(), 3u);
    EXPECT_EQ(g_sendRecords[2].param[1], LE_ADV_FILTER_ACTION_ADD);

    /* Re-driven ADD hits 0x17 again: one resync per operation, no loop. */
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, busyRsp, sizeof(busyRsp));

    EXPECT_TRUE(cbCalled);
    EXPECT_EQ(cbStatus, HCI_REPEATED_ATTEMPTS);
    EXPECT_EQ(g_sendRecords.size(), 3u);
}

HWTEST_F(ApcfScannerTest, ScanFilterAdd_BroadcasterAddress_SendsApcfCommand, TestSize.Level1)
{
    bluetooth::core::CoreApcfScanFilterEnable(true, [](uint8_t, uint8_t) {});
    SimulateVendorCapabilitiesApcf();
    uint8_t readExtRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES, 0x03, 0x00};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, readExtRsp, sizeof(readExtRsp));
    uint8_t enableRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_ENABLE, 0x01};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, enableRsp, sizeof(enableRsp));
    g_sendRecords.clear();

    ApcfCommand cmd {};
    cmd.type = 0; /* BROADCASTER_ADDRESS */
    constexpr size_t kBtAddressSize = 6;
    std::array<uint8_t, kBtAddressSize> addr = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    ASSERT_EQ(memcpy_s(cmd.address.address, sizeof(cmd.address.address), addr.data(), addr.size()), EOK);
    cmd.addr_type = 0x00;

    bool cbCalled = false;
    bluetooth::core::CoreApcfScanFilterAdd(filterIndex, {cmd}, [&cbCalled](uint8_t, uint8_t, uint8_t, uint8_t status) {
        cbCalled = true;
        EXPECT_EQ(status, BT_STATUS_SUCCESS);
    });

    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].opCode, LE_ADV_FILTER_OPCODE);
    EXPECT_EQ(g_sendRecords[0].param[0], LE_ADV_FILTER_SUBCODE_BROADCASTER_ADDRESS);
    EXPECT_EQ(g_sendRecords[0].param.size(), 10u);

    uint8_t rsp[] = {0x00, LE_ADV_FILTER_SUBCODE_BROADCASTER_ADDRESS,
        LE_ADV_FILTER_ACTION_ADD, 0x09};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, rsp, sizeof(rsp));
    EXPECT_TRUE(cbCalled);
}

HWTEST_F(ApcfScannerTest, ScanFilterAdd_IrkRejected, TestSize.Level1)
{
    bluetooth::core::CoreApcfScanFilterEnable(true, [](uint8_t, uint8_t) {});
    SimulateVendorCapabilitiesApcf();
    uint8_t readExtRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES, 0x03, 0x00};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, readExtRsp, sizeof(readExtRsp));
    uint8_t enableRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_ENABLE, 0x01};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, enableRsp, sizeof(enableRsp));
    g_sendRecords.clear();

    ApcfCommand cmd {};
    cmd.type = 0;
    cmd.irk[0] = 0xAB; /* non-empty IRK triggers UNSUPPORTED in M2 */

    bool cbCalled = false;
    bluetooth::core::CoreApcfScanFilterAdd(filterIndex, {cmd}, [&cbCalled](uint8_t, uint8_t, uint8_t, uint8_t status) {
        cbCalled = true;
        EXPECT_EQ(status, BT_STATUS_UNSUPPORTED);
    });

    EXPECT_TRUE(cbCalled);
    EXPECT_EQ(g_sendRecords.size(), 0u);
}

HWTEST_F(ApcfScannerTest, ScanFilterAdd_EmptyFilters_CallbacksSuccess, TestSize.Level1)
{
    bool cbCalled = false;
    uint8_t cbStatus = BT_STATUS_FAIL;
    bluetooth::core::CoreApcfScanFilterAdd(filterIndex, {},
        [&cbCalled, &cbStatus](uint8_t, uint8_t, uint8_t, uint8_t status) {
            cbCalled = true;
            cbStatus = status;
        });

    EXPECT_TRUE(cbCalled);
    EXPECT_EQ(cbStatus, BT_STATUS_SUCCESS);
    EXPECT_EQ(g_sendRecords.size(), 0u);
}

HWTEST_F(ApcfScannerTest, ScanFilterClear_SingleIndex_SendsDelete, TestSize.Level1)
{
    bluetooth::core::CoreApcfScanFilterEnable(true, [](uint8_t, uint8_t) {});
    SimulateVendorCapabilitiesApcf();
    uint8_t readExtRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES, 0x03, 0x00};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, readExtRsp, sizeof(readExtRsp));
    uint8_t enableRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_ENABLE, 0x01};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, enableRsp, sizeof(enableRsp));
    g_sendRecords.clear();

    bool cbCalled = false;
    bluetooth::core::CoreApcfScanFilterClear(filterIndex, [&cbCalled](uint8_t, uint8_t, uint8_t, uint8_t status) {
        cbCalled = true;
        EXPECT_EQ(status, BT_STATUS_SUCCESS);
    });

    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].opCode, LE_ADV_FILTER_OPCODE);
    EXPECT_EQ(g_sendRecords[0].param[0], LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM);
    EXPECT_EQ(g_sendRecords[0].param[1], LE_ADV_FILTER_ACTION_DELETE);
    EXPECT_EQ(g_sendRecords[0].param[setFilteringParamIndexOffset], filterIndex);
    EXPECT_EQ(g_sendRecords[0].param.size(), 3u);

    uint8_t rsp[] = {0x00, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        LE_ADV_FILTER_ACTION_DELETE, 0x09};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, rsp, sizeof(rsp));
    EXPECT_TRUE(cbCalled);
}

HWTEST_F(ApcfScannerTest, ScanFilterClear_All_SendsClear, TestSize.Level1)
{
    bluetooth::core::CoreApcfScanFilterEnable(true, [](uint8_t, uint8_t) {});
    SimulateVendorCapabilitiesApcf();
    uint8_t readExtRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES, 0x03, 0x00};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, readExtRsp, sizeof(readExtRsp));
    uint8_t enableRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_ENABLE, 0x01};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, enableRsp, sizeof(enableRsp));
    g_sendRecords.clear();

    bool cbCalled = false;
    bluetooth::core::CoreApcfScanFilterClear(FILTER_INDEX_ALL, [&cbCalled](uint8_t, uint8_t, uint8_t, uint8_t status) {
        cbCalled = true;
        EXPECT_EQ(status, BT_STATUS_SUCCESS);
    });

    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].opCode, LE_ADV_FILTER_OPCODE);
    EXPECT_EQ(g_sendRecords[0].param[0], LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM);
    EXPECT_EQ(g_sendRecords[0].param[1], LE_ADV_FILTER_ACTION_CLEAR);
    EXPECT_EQ(g_sendRecords[0].param.size(), 2u);

    uint8_t rsp[] = {0x00, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        LE_ADV_FILTER_ACTION_CLEAR, 0x09};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, rsp, sizeof(rsp));
    EXPECT_TRUE(cbCalled);
}

HWTEST_F(ApcfScannerTest, ScanFilterClear_SweepsSubcodesAfterContentAdd, TestSize.Level1)
{
    BootApcfPath();
    AddBroadcasterAddressEntry();

    bool clearCbCalled = false;
    bluetooth::core::CoreApcfScanFilterClear(filterIndex,
        [&clearCbCalled](uint8_t, uint8_t, uint8_t, uint8_t status) {
            clearCbCalled = true;
            EXPECT_EQ(status, BT_STATUS_SUCCESS);
        });

    /* The queue serializes one command in flight: parameter DELETE first,
     * then one CLEAR per APCF content subcode as each completes. */
    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].param[0], LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM);
    EXPECT_EQ(g_sendRecords[0].param[1], LE_ADV_FILTER_ACTION_DELETE);
    uint8_t delRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        LE_ADV_FILTER_ACTION_DELETE, 0x09};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, delRsp, sizeof(delRsp));
    EXPECT_FALSE(clearCbCalled);
    const uint8_t sweepSubcodes[] = {
        LE_ADV_FILTER_SUBCODE_BROADCASTER_ADDRESS,
        LE_ADV_FILTER_SUBCODE_SERVICE_UUID,
        LE_ADV_FILTER_SUBCODE_SERVICE_SOL_UUID,
        LE_ADV_FILTER_SUBCODE_LOCAL_NAME,
        LE_ADV_FILTER_SUBCODE_MANUFACTURER_DATA,
        LE_ADV_FILTER_SUBCODE_SERVICE_DATA,
    };
    for (size_t i = 0; i < std::size(sweepSubcodes); i++) {
        ASSERT_EQ(g_sendRecords.size(), i + 2);
        EXPECT_EQ(g_sendRecords[i + 1].param.size(), 3u);
        EXPECT_EQ(g_sendRecords[i + 1].param[0], sweepSubcodes[i]);
        EXPECT_EQ(g_sendRecords[i + 1].param[1], LE_ADV_FILTER_ACTION_CLEAR);
        EXPECT_EQ(g_sendRecords[i + 1].param[2], filterIndex);
        uint8_t sweepRsp[] = {0x00, sweepSubcodes[i], 0x09};
        HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, sweepRsp, sizeof(sweepRsp));
    }
    EXPECT_TRUE(clearCbCalled);

    AnswerLampOffTail();

    /* The DELETE completion erased the content bookkeeping: a second clear
     * is minimal again (parameter command only). */
    bluetooth::core::CoreApcfScanFilterClear(filterIndex,
        [](uint8_t, uint8_t, uint8_t, uint8_t) {});
    ASSERT_EQ(g_sendRecords.size(), 9u);
    EXPECT_EQ(g_sendRecords[8].param[0], LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM);
    EXPECT_EQ(g_sendRecords[8].param.size(), 3u);
}

HWTEST_F(ApcfScannerTest, ScanFilterClear_SweepFailureIgnored, TestSize.Level1)
{
    BootApcfPath();

    ApcfCommand cmd {};
    cmd.type = 0; /* BROADCASTER_ADDRESS */
    constexpr size_t kBtAddressSize = 6;
    std::array<uint8_t, kBtAddressSize> addr = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    ASSERT_EQ(memcpy_s(cmd.address.address, sizeof(cmd.address.address), addr.data(), addr.size()), EOK);
    cmd.addr_type = 0x00;

    bluetooth::core::CoreApcfScanFilterAdd(filterIndex, {cmd},
        [](uint8_t, uint8_t, uint8_t, uint8_t) {});
    uint8_t addRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_BROADCASTER_ADDRESS,
        LE_ADV_FILTER_ACTION_ADD, 0x09};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, addRsp, sizeof(addRsp));
    g_sendRecords.clear();

    uint8_t clearCbStatus = BT_STATUS_FAIL;
    bool clearCbCalled = false;
    bluetooth::core::CoreApcfScanFilterClear(filterIndex,
        [&clearCbCalled, &clearCbStatus](uint8_t, uint8_t, uint8_t, uint8_t status) {
            clearCbCalled = true;
            clearCbStatus = status;
        });
    ASSERT_EQ(g_sendRecords.size(), 1u);

    uint8_t delRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        LE_ADV_FILTER_ACTION_DELETE, 0x09};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, delRsp, sizeof(delRsp));
    /* A rejected sweep command is best-effort: the decisive parameter DELETE
     * already succeeded, so the failure is swallowed. */
    ASSERT_EQ(g_sendRecords.size(), 2u);
    uint8_t rejectedSweep[] = {0x11, LE_ADV_FILTER_SUBCODE_BROADCASTER_ADDRESS, 0x09};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, rejectedSweep, sizeof(rejectedSweep));
    const uint8_t restSubcodes[] = {
        LE_ADV_FILTER_SUBCODE_SERVICE_UUID,
        LE_ADV_FILTER_SUBCODE_SERVICE_SOL_UUID,
        LE_ADV_FILTER_SUBCODE_LOCAL_NAME,
        LE_ADV_FILTER_SUBCODE_MANUFACTURER_DATA,
        LE_ADV_FILTER_SUBCODE_SERVICE_DATA,
    };
    for (size_t i = 0; i < std::size(restSubcodes); i++) {
        ASSERT_EQ(g_sendRecords.size(), i + 3);
        uint8_t sweepRsp[] = {0x00, restSubcodes[i], 0x09};
        HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, sweepRsp, sizeof(sweepRsp));
    }
    EXPECT_TRUE(clearCbCalled);
    EXPECT_EQ(clearCbStatus, BT_STATUS_SUCCESS);
}

HWTEST_F(ApcfScannerTest, VseTrackingEvent_RoutesToCallback, TestSize.Level1)
{
    /* Drive the APCF path so the vendor event callback is registered. */
    BootApcfPath();

    /* Map filter index -> scanner id via a SET_FILTERING_PARAM ADD. */
    auto filtParam = MakeServiceFiltParam();
    bool paramCbCalled = false;
    bluetooth::core::CoreApcfScanFilterParamSetup(clientIf, LE_ADV_FILTER_ACTION_ADD, filterIndex,
        filtParam.get(), [&paramCbCalled](uint8_t /*avblSpace*/, uint8_t /*action*/, uint8_t status) {
            paramCbCalled = true;
            EXPECT_EQ(status, BT_STATUS_SUCCESS);
        });

    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].param[0], LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM);
    uint8_t paramRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
        LE_ADV_FILTER_ACTION_ADD, 0x0A};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, paramRsp, sizeof(paramRsp));
    EXPECT_TRUE(paramCbCalled);

    /* Build and dispatch VSE 0x56. */
    const uint8_t addr[RawAddress::kLength] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    const std::vector<uint8_t> adv = {0x02, 0x01, 0x06};
    const std::vector<uint8_t> scan = {0x03, 0x03, 0x18, 0x18};
    DispatchVendorEventPayload(BuildFoundTrackingEventPayload(filterIndex, addr, adv, scan));

    EXPECT_TRUE(mockSink_.trackCalled);
    EXPECT_EQ(mockSink_.lastTrack.client_if, static_cast<uint8_t>(clientIf));
    EXPECT_EQ(mockSink_.lastTrack.filt_index, filterIndex);
    EXPECT_EQ(mockSink_.lastTrack.advertiser_state, 0);
    EXPECT_EQ(mockSink_.lastTrack.advertiser_info_present, 0);
    EXPECT_EQ(mockSink_.lastTrack.addr_type, 0);
    EXPECT_EQ(memcmp(mockSink_.lastTrack.bd_addr.address, addr, sizeof(addr)), 0);
    EXPECT_EQ(mockSink_.lastTrack.tx_power, 0xC3);
    EXPECT_EQ(mockSink_.lastTrack.rssi_value, -45);
    EXPECT_EQ(mockSink_.lastTrack.time_stamp, 0x1234);
    EXPECT_EQ(mockSink_.lastAdvPacket, adv);
    EXPECT_EQ(mockSink_.lastScanResponse, scan);
}

HWTEST_F(ApcfScannerTest, VseTrackingEvent_UnregisteredFilterDropped, TestSize.Level1)
{
    BootApcfPath();

    const std::vector<uint8_t> payload = {LE_VSE_SUBCODE_TRACKING, 0x09, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    DispatchVendorEventPayload(payload);

    EXPECT_FALSE(mockSink_.trackCalled);
}

/* ------------------------------------------------------------------ *
 * APCF lamp governance (P1) + reserved DISCOVERY all-match index (P2).
 * Fixture: APCF path live with the lamp on (service bootstrap), dm
 * demand state clean; DISCOVERY flips driven through the engine demand
 * hook like the production scanner caller.
 * ------------------------------------------------------------------ */

class ApcfDiscoveryFilterTest : public ApcfScannerTest {
protected:
    static constexpr uint8_t kDiscoveryIndex = 2;

    void SetUp() override
    {
        ApcfScannerTest::SetUp();

        /* Bootstrap: lamp on, APCF path resolved, queue drained. */
        BootApcfPath();
    }

    void TearDown() override
    {
        /* Drop a possibly held DISCOVERY demand before the parent tears the
         * vendor channel down. */
        bluetooth::core::CoreApcfOnDiscoveryDemandChanged(false);
        ApcfScannerTest::TearDown();
    }

    void RequestDiscovery()
    {
        bluetooth::core::CoreApcfOnDiscoveryDemandChanged(true);
    }

    void AddServiceFilter(uint8_t index)
    {
        auto filtParam = MakeServiceFiltParam();
        bluetooth::core::CoreApcfScanFilterParamSetup(clientIf, LE_ADV_FILTER_ACTION_ADD, index,
            filtParam.get(), [](uint8_t, uint8_t, uint8_t) {});
    }

    void DriveEnableComplete(uint8_t value)
    {
        uint8_t rsp[] = {0x00, LE_ADV_FILTER_SUBCODE_ENABLE, value};
        HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, rsp, sizeof(rsp));
    }

    /* The complete response carries no index; the handler matches the queued op. */
    void DriveAddComplete(uint8_t /*index*/)
    {
        uint8_t rsp[] = {0x00, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
            LE_ADV_FILTER_ACTION_ADD, 0x0A};
        HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, rsp, sizeof(rsp));
    }

    void DriveDeleteComplete()
    {
        uint8_t rsp[] = {0x00, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
            LE_ADV_FILTER_ACTION_DELETE, 0x09};
        HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, rsp, sizeof(rsp));
    }

    void DriveClearComplete()
    {
        uint8_t rsp[] = {0x00, LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM,
            LE_ADV_FILTER_ACTION_CLEAR, 0x09};
        HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, rsp, sizeof(rsp));
    }

    static void ExpectAddIndex(const HciSendRecord &rec, uint8_t index)
    {
        EXPECT_EQ(rec.opCode, LE_ADV_FILTER_OPCODE);
        ASSERT_EQ(rec.param.size(), 18u);
        EXPECT_EQ(rec.param[0], LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM);
        EXPECT_EQ(rec.param[1], LE_ADV_FILTER_ACTION_ADD);
        EXPECT_EQ(rec.param[setFilteringParamIndexOffset], index);
    }

    /* The reserved entry must carry the service-layer no-condition defaults.
     * A zeroed parameter block gates RSSI >= 0 dBm and drops every real
     * report, which silently disabled the reserved entry on the board. */
    static void ExpectDiscoveryAdd(const HciSendRecord &rec)
    {
        ExpectAddIndex(rec, kDiscoveryIndex);
        EXPECT_EQ(rec.param[setFilteringParamFeatureOffset], 0x00);        // featureSelection = 0x0000
        EXPECT_EQ(rec.param[setFilteringParamFeatureOffset + 1], 0x00);
        EXPECT_EQ(rec.param[setFilteringParamListLogicOffset], 0x11);     // listLogicType = 0x1111
        EXPECT_EQ(rec.param[setFilteringParamListLogicOffset + 1], 0x11);
        EXPECT_EQ(rec.param[setFilteringParamFilterLogicOffset], 0x01);   // filterLogicType = AND
        EXPECT_EQ(rec.param[setFilteringParamRssiHighOffset], 0x80);      // rssiHighThres = -128
        EXPECT_EQ(rec.param[setFilteringParamDeliveryModeOffset], 0x00);  // deliveryMode = immediate
        EXPECT_EQ(rec.param[setFilteringParamFoundTimeoutOffset], 0xF4);  // foundTimeout = 500
        EXPECT_EQ(rec.param[setFilteringParamFoundTimeoutOffset + 1], 0x01);
        EXPECT_EQ(rec.param[setFilteringParamFoundTimeoutCntOffset], 0x80); // foundTimeoutCnt = 128
        EXPECT_EQ(rec.param[setFilteringParamRssiLowOffset], 0x10);       // rssiLowThres
        EXPECT_EQ(rec.param[setFilteringParamLostTimeoutOffset], 0x27);   // lostTimeout = 2599
        EXPECT_EQ(rec.param[setFilteringParamLostTimeoutOffset + 1], 0x0A);
        EXPECT_EQ(rec.param[setFilteringParamTrackingEntriesOffset], 0x00); // numOfTrackingEntries = 0
        EXPECT_EQ(rec.param[setFilteringParamTrackingEntriesOffset + 1], 0x00);
    }

    /* Runs ADD -> CLEAR(ALL) -> ENABLE(0) to completion, leaving the lamp
     * off and every queue drained. Records kept; caller clears if needed. */
    void TurnLampOffViaClearAll()
    {
        AddServiceFilter(filterIndex);
        ASSERT_EQ(g_sendRecords.size(), 1u);
        DriveAddComplete(filterIndex);
        g_sendRecords.clear();

        bluetooth::core::CoreApcfScanFilterClear(FILTER_INDEX_ALL, [](uint8_t, uint8_t, uint8_t, uint8_t) {});
        ASSERT_EQ(g_sendRecords.size(), 1u);
        DriveClearComplete();
        ASSERT_EQ(g_sendRecords.size(), 2u);
        EXPECT_EQ(g_sendRecords[1].param[0], LE_ADV_FILTER_SUBCODE_ENABLE);
        EXPECT_EQ(g_sendRecords[1].param[1], 0);
        DriveEnableComplete(0);
    }
};

/* P2 acquire: demand held + entry not installed -> ADD of the reserved
 * index with an empty condition (featureSelection = 0). Lamp already on,
 * so no ENABLE precedes it. */
HWTEST_F(ApcfDiscoveryFilterTest, DiscoveryDemand_InstallsReservedAllMatchIndex, TestSize.Level1)
{
    RequestDiscovery();
    ASSERT_EQ(g_sendRecords.size(), 1u);
    ExpectDiscoveryAdd(g_sendRecords[0]);
    DriveAddComplete(kDiscoveryIndex);
}

/* P2 acquire with the lamp off: the install operation prepends ENABLE(1)
 * and books it at enqueue time. The queue is serial (one HCI command in
 * flight), so the ADD lands only after the ENABLE completes. */
HWTEST_F(ApcfDiscoveryFilterTest, DiscoveryDemand_LampOffPrependsEnable, TestSize.Level1)
{
    TurnLampOffViaClearAll();
    g_sendRecords.clear();

    RequestDiscovery();
    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].opCode, LE_ADV_FILTER_OPCODE);
    EXPECT_EQ(g_sendRecords[0].param[0], LE_ADV_FILTER_SUBCODE_ENABLE);
    EXPECT_EQ(g_sendRecords[0].param[1], 1);
    DriveEnableComplete(1);
    ASSERT_EQ(g_sendRecords.size(), 2u);
    ExpectDiscoveryAdd(g_sendRecords[1]);
    DriveAddComplete(kDiscoveryIndex);
}

/* P2 release + P1 linkage: demand released -> DELETE of the reserved
 * index, and with the registry then empty the lamp turns off in the same
 * completion. */
HWTEST_F(ApcfDiscoveryFilterTest, DiscoveryRelease_DeletesReservedIndexThenLampOff, TestSize.Level1)
{
    RequestDiscovery();
    DriveAddComplete(kDiscoveryIndex);
    g_sendRecords.clear();

    bluetooth::core::CoreApcfOnDiscoveryDemandChanged(false);
    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].opCode, LE_ADV_FILTER_OPCODE);
    ASSERT_EQ(g_sendRecords[0].param.size(), 3u);
    EXPECT_EQ(g_sendRecords[0].param[0], LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM);
    EXPECT_EQ(g_sendRecords[0].param[1], LE_ADV_FILTER_ACTION_DELETE);
    EXPECT_EQ(g_sendRecords[0].param[setFilteringParamIndexOffset], kDiscoveryIndex);

    DriveDeleteComplete();
    ASSERT_EQ(g_sendRecords.size(), 2u);
    EXPECT_EQ(g_sendRecords[1].param[0], LE_ADV_FILTER_SUBCODE_ENABLE);
    EXPECT_EQ(g_sendRecords[1].param[1], 0);
    DriveEnableComplete(0);
}

/* P1 interlock: the reserved entry still installed counts as occupied,
 * so removing the last service entry must not turn the lamp off while
 * DISCOVERY holds its demand. */
HWTEST_F(ApcfDiscoveryFilterTest, DiscoveryHeld_LampStaysOnWhenServiceFilterRemoved, TestSize.Level1)
{
    RequestDiscovery();
    DriveAddComplete(kDiscoveryIndex);
    AddServiceFilter(filterIndex);
    DriveAddComplete(filterIndex);
    g_sendRecords.clear();

    bluetooth::core::CoreApcfScanFilterClear(filterIndex, [](uint8_t, uint8_t, uint8_t, uint8_t) {});
    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].param[1], LE_ADV_FILTER_ACTION_DELETE);
    DriveDeleteComplete();
    EXPECT_EQ(g_sendRecords.size(), 1u);
}

/* P2 idempotence: re-requesting an already held demand produces no flip
 * and therefore no duplicate ADD. */
HWTEST_F(ApcfDiscoveryFilterTest, DiscoveryRedemand_NoDuplicateAdd, TestSize.Level1)
{
    RequestDiscovery();
    DriveAddComplete(kDiscoveryIndex);
    g_sendRecords.clear();

    bluetooth::core::CoreApcfOnDiscoveryDemandChanged(true);
    EXPECT_TRUE(g_sendRecords.empty());
}

/* P2 CLEAR(0xFF) reinstall: the clear wipes the reserved entry too; with
 * the flag still set the completion re-enqueues the install (lamp on, so
 * no ENABLE prepend). */
HWTEST_F(ApcfDiscoveryFilterTest, ClearAll_ReinstallsReservedIndex, TestSize.Level1)
{
    RequestDiscovery();
    DriveAddComplete(kDiscoveryIndex);
    AddServiceFilter(filterIndex);
    DriveAddComplete(filterIndex);
    g_sendRecords.clear();

    bluetooth::core::CoreApcfScanFilterClear(FILTER_INDEX_ALL, [](uint8_t, uint8_t, uint8_t, uint8_t) {});
    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].param[1], LE_ADV_FILTER_ACTION_CLEAR);
    DriveClearComplete();
    ASSERT_EQ(g_sendRecords.size(), 2u);
    ExpectDiscoveryAdd(g_sendRecords[1]);
    DriveAddComplete(kDiscoveryIndex);
}

/* P2 internal marker: the reserved entry never enters the scanner-id
 * map, so a tracking event on its index is dropped instead of being
 * misdelivered to scanner id 0. */
HWTEST_F(ApcfDiscoveryFilterTest, InternalEntry_NotInScannerIdMap, TestSize.Level1)
{
    RequestDiscovery();
    DriveAddComplete(kDiscoveryIndex);
    mockSink_.Reset();

    const std::vector<uint8_t> payload = {LE_VSE_SUBCODE_TRACKING, kDiscoveryIndex, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    DispatchVendorEventPayload(payload);

    EXPECT_FALSE(mockSink_.trackCalled);
}

/* P1 lamp-off: last entry cleared -> ENABLE(0) enqueued exactly once. */
HWTEST_F(ApcfDiscoveryFilterTest, LastFilterCleared_LampTurnsOff, TestSize.Level1)
{
    AddServiceFilter(filterIndex);
    DriveAddComplete(filterIndex);
    g_sendRecords.clear();

    bluetooth::core::CoreApcfScanFilterClear(FILTER_INDEX_ALL, [](uint8_t, uint8_t, uint8_t, uint8_t) {});
    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].param[1], LE_ADV_FILTER_ACTION_CLEAR);
    DriveClearComplete();
    ASSERT_EQ(g_sendRecords.size(), 2u);
    EXPECT_EQ(g_sendRecords[1].param[0], LE_ADV_FILTER_SUBCODE_ENABLE);
    EXPECT_EQ(g_sendRecords[1].param[1], 0);
    DriveEnableComplete(0);
    EXPECT_EQ(g_sendRecords.size(), 2u);
}

/* P1: one of two entries removed -> registry not empty, lamp stays on. */
HWTEST_F(ApcfDiscoveryFilterTest, DeleteOneOfTwoFilters_LampStaysOn, TestSize.Level1)
{
    constexpr uint8_t kSecondIndex = 6;
    AddServiceFilter(filterIndex);
    DriveAddComplete(filterIndex);
    AddServiceFilter(kSecondIndex);
    DriveAddComplete(kSecondIndex);
    g_sendRecords.clear();

    bluetooth::core::CoreApcfScanFilterClear(filterIndex, [](uint8_t, uint8_t, uint8_t, uint8_t) {});
    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].param[1], LE_ADV_FILTER_ACTION_DELETE);
    DriveDeleteComplete();
    EXPECT_EQ(g_sendRecords.size(), 1u);
}

/* P1 self-heal: with the lamp off, a service ADD prepends ENABLE(1)
 * ahead of its own filter ADD. Serial queue: the ADD lands only after
 * the ENABLE completes. */
HWTEST_F(ApcfDiscoveryFilterTest, LampOffThenAdd_PrependsEnable, TestSize.Level1)
{
    TurnLampOffViaClearAll();
    g_sendRecords.clear();

    AddServiceFilter(filterIndex);
    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].param[0], LE_ADV_FILTER_SUBCODE_ENABLE);
    EXPECT_EQ(g_sendRecords[0].param[1], 1);
    DriveEnableComplete(1);
    ASSERT_EQ(g_sendRecords.size(), 2u);
    ExpectAddIndex(g_sendRecords[1], filterIndex);
    DriveAddComplete(filterIndex);
}

/* M1 registration seeding: the demand is held while the scanner-side state
 * is wiped (the observable boot order is "system scan before any filter
 * API"). The re-registration on the next filter API must seed the held
 * demand, and the caps replay must then install the reserved entry. */
HWTEST_F(ApcfDiscoveryFilterTest, RegistrationSeedsHeldDemand, TestSize.Level1)
{
    RequestDiscovery();

    /* Wipe scanner-side state; the dm observer stays registered and must
     * re-seed from the live demand on the next registration call. */
    bluetooth::core::CoreApcfResetForTest();
    g_sendRecords.clear();

    bluetooth::core::CoreApcfScanFilterEnable(true, [](uint8_t, uint8_t) {});
    /* The vendor callback registration survives ResetForTest (as it survives
     * production adapter resets), so no second probe is sent; the seeded
     * reconcile and the deferred ScanFilterEnable body run on caps replay. */
    EXPECT_TRUE(g_sendRecords.empty());

    SimulateVendorCapabilitiesApcf();
    /* Replay order: caps handler queues READ_EXT_FEATURES first; the deferred
     * service ScanFilterEnable then runs ahead of the reconcile and books the
     * lamp on at exec time, so the reconcile install skips its ENABLE prepend.
     * Serial queue: ENABLE(1) then ADD idx2; end state is lamp on + installed. */
    ASSERT_EQ(g_sendRecords.size(), 1u);
    EXPECT_EQ(g_sendRecords[0].param[0], LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES);
    uint8_t readExtRsp[] = {0x00, LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES, 0x03, 0x00};
    HciEventOnVendorCommandComplete(LE_ADV_FILTER_OPCODE, readExtRsp, sizeof(readExtRsp));
    ASSERT_EQ(g_sendRecords.size(), 2u);
    EXPECT_EQ(g_sendRecords[1].param[0], LE_ADV_FILTER_SUBCODE_ENABLE);
    EXPECT_EQ(g_sendRecords[1].param[1], 1);
    DriveEnableComplete(1);
    ASSERT_EQ(g_sendRecords.size(), 3u);
    ExpectDiscoveryAdd(g_sendRecords[2]);
    DriveAddComplete(kDiscoveryIndex);
    EXPECT_EQ(g_sendRecords.size(), 3u);
}

/* SOFT_FILTER path fixture: controller reports filtering_support = 0, so
 * the scanner resolves the soft-filter path. */
class ApcfSoftFilterPathTest : public ApcfScannerTest {
protected:
    void SetUp() override
    {
        ApcfScannerTest::SetUp();

        bluetooth::core::CoreApcfScanFilterEnable(true, [](uint8_t, uint8_t) {});
        /* Same probe layout as SimulateVendorCapabilitiesApcf with
         * filtering_support (byte 5) = 0. */
        uint8_t probeRsp[] = {0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x10,
                              0x00, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00};
        HciEventOnVendorCommandComplete(LE_GET_VENDOR_CAPABILITIES_OPCODE, probeRsp, sizeof(probeRsp));
        g_sendRecords.clear();
    }

    void TearDown() override
    {
        bluetooth::core::CoreApcfOnDiscoveryDemandChanged(false);

        ApcfScannerTest::TearDown();
    }
};

/* P2/P1 stay silent on the soft-filter path: a DISCOVERY flip and a service
 * filter setup produce zero APCF commands. */
HWTEST_F(ApcfSoftFilterPathTest, SoftFilterPath_ZeroApcfCommands, TestSize.Level1)
{
    bluetooth::core::CoreApcfOnDiscoveryDemandChanged(true);
    EXPECT_TRUE(g_sendRecords.empty());

    auto filtParam = MakeServiceFiltParam();

    bool cbCalled = false;
    bluetooth::core::CoreApcfScanFilterParamSetup(clientIf, LE_ADV_FILTER_ACTION_ADD, filterIndex,
        filtParam.get(), [&cbCalled](uint8_t, uint8_t, uint8_t status) {
            cbCalled = true;
            EXPECT_EQ(status, BT_STATUS_SUCCESS);
        });
    EXPECT_TRUE(cbCalled);
    EXPECT_TRUE(g_sendRecords.empty());
}

/* ------------------------------------------------------------------ *
 * LE BatchScan (0xFD56) command builders and parsers
 * ------------------------------------------------------------------ */

class HciLeBatchScanTest : public testing::Test {
protected:
    void SetUp() override
    {
        /* Same StoreCaps mutex dependency as HciLeVendorCapabilitiesTest:
         * SetCapability routes through HciLeVendorCapabilitiesParse. */
        HciLeVendorCapabilitiesInit();
    }

    void TearDown() override
    {
        HciLeVendorCapabilitiesDeinit();
    }
};

HWTEST_F(HciLeBatchScanTest, BuildEnable, TestSize.Level1)
{
    uint8_t buf[2] = {};
    uint8_t len = HciLeBatchScanBuildEnable(buf, sizeof(buf), 1);
    EXPECT_EQ(len, 2);
    EXPECT_EQ(buf[0], LE_BATCH_SCAN_SUBCODE_ENABLE);
    EXPECT_EQ(buf[1], 1);
}

HWTEST_F(HciLeBatchScanTest, BuildSetStorageParams, TestSize.Level1)
{
    uint8_t buf[4] = {};
    uint8_t len = HciLeBatchScanBuildSetStorageParams(buf, sizeof(buf), 100, 0, 95);
    EXPECT_EQ(len, 4);
    EXPECT_EQ(buf[0], LE_BATCH_SCAN_SUBCODE_SET_STORAGE_PARAMS);
    EXPECT_EQ(buf[1], 100);
    EXPECT_EQ(buf[2], 0);
    EXPECT_EQ(buf[3], 95);
}

HWTEST_F(HciLeBatchScanTest, BuildSetScanParams, TestSize.Level1)
{
    uint8_t buf[12] = {};
    uint8_t len = HciLeBatchScanBuildSetScanParams(
        buf, sizeof(buf), 1, 0, 0x0020, 0x0040, 0, LE_BATCH_SCAN_DISCARD_OLDEST);
    EXPECT_EQ(len, 12);
    EXPECT_EQ(buf[0], LE_BATCH_SCAN_SUBCODE_SET_SCAN_PARAMS);
    /* bit0 = truncated_enabled, bit1 = full_enabled */
    EXPECT_EQ(buf[1] & 0x01, 0);
    EXPECT_EQ((buf[1] >> 1) & 0x01, 1);
    EXPECT_EQ(buf[1] & 0xFC, 0);
    /* window_slots (4 bytes LE) precedes interval_slots */
    EXPECT_EQ(buf[2], 0x20);
    EXPECT_EQ(buf[3], 0x00);
    EXPECT_EQ(buf[4], 0x00);
    EXPECT_EQ(buf[5], 0x00);
    EXPECT_EQ(buf[6], 0x40);
    EXPECT_EQ(buf[7], 0x00);
    EXPECT_EQ(buf[8], 0x00);
    EXPECT_EQ(buf[9], 0x00);
    EXPECT_EQ(buf[10], 0); /* own address type */
    EXPECT_EQ(buf[11], LE_BATCH_SCAN_DISCARD_OLDEST);
}

HWTEST_F(HciLeBatchScanTest, BuildSetScanParamsTruncated, TestSize.Level1)
{
    uint8_t buf[12] = {};
    (void)HciLeBatchScanBuildSetScanParams(
        buf, sizeof(buf), 0, 1, 0x0100, 0x0200, 1, LE_BATCH_SCAN_DISCARD_WEAKEST_RSSI);
    EXPECT_EQ(buf[1] & 0x01, 1);
    EXPECT_EQ((buf[1] >> 1) & 0x01, 0);
    EXPECT_EQ(buf[10], 1); /* random address */
    EXPECT_EQ(buf[11], LE_BATCH_SCAN_DISCARD_WEAKEST_RSSI);
}

HWTEST_F(HciLeBatchScanTest, BuildReadResult, TestSize.Level1)
{
    uint8_t buf[2] = {};
    uint8_t len = HciLeBatchScanBuildReadResult(buf, sizeof(buf), LE_BATCH_SCAN_FORMAT_FULL);
    EXPECT_EQ(len, 2);
    EXPECT_EQ(buf[0], LE_BATCH_SCAN_SUBCODE_READ_RESULT);
    EXPECT_EQ(buf[1], LE_BATCH_SCAN_FORMAT_FULL);
}

HWTEST_F(HciLeBatchScanTest, ParseStorage, TestSize.Level1)
{
    /* status + max_advt_instances + offloaded_rpa + storage(LE) */
    uint8_t param[] = {0x00, 0x01, 0x01, 0x34, 0x12};
    EXPECT_EQ(HciLeBatchScanParseStatus(param), 0);
    EXPECT_EQ(HciLeBatchScanParseStorage(param, sizeof(param)), 0x1234);
    EXPECT_TRUE(HciLeBatchScanIsSupported() == false);
    HciLeBatchScanSetCapability(0x1234);
    EXPECT_TRUE(HciLeBatchScanIsSupported());
    EXPECT_EQ(HciLeBatchScanGetStorageBytes(), 0x1234);
    HciLeBatchScanClearCapability();
    EXPECT_FALSE(HciLeBatchScanIsSupported());
}

HWTEST_F(HciLeBatchScanTest, ParseStorageShort, TestSize.Level1)
{
    uint8_t param[] = {0x00, 0x01, 0x01, 0x34};
    EXPECT_EQ(HciLeBatchScanParseStorage(param, sizeof(param)), 0);
}

HWTEST_F(HciLeBatchScanTest, ParseReadResult, TestSize.Level1)
{
    /* status + subcode + data_read + numRecords + raw[] */
    uint8_t raw[] = {0xAA, 0xBB, 0xCC};
    std::vector<uint8_t> param = {0x00, LE_BATCH_SCAN_SUBCODE_READ_RESULT,
        LE_BATCH_SCAN_FORMAT_FULL, 3};
    param.insert(param.end(), raw, raw + sizeof(raw));

    EXPECT_EQ(HciLeBatchScanParseStatus(param.data()), 0);
    EXPECT_EQ(HciLeBatchScanParseSubcode(param.data()), LE_BATCH_SCAN_SUBCODE_READ_RESULT);
    EXPECT_EQ(HciLeBatchScanParseDataRead(param.data()), LE_BATCH_SCAN_FORMAT_FULL);
    EXPECT_EQ(HciLeBatchScanParseNumRecords(param.data()), 3);

    uint8_t outLen = 0;
    const uint8_t *parsedRaw = HciLeBatchScanParseRawData(param.data(), param.size(), &outLen);
    ASSERT_NE(parsedRaw, nullptr);
    EXPECT_EQ(outLen, sizeof(raw));
    EXPECT_EQ(memcmp(parsedRaw, raw, sizeof(raw)), 0);
}

/* ------------------------------------------------------------------ *
 * State-machine tests for the LE vendor BatchScan feature.
 *
 * These tests drive the singleton BtLeScanner through its public APIs
 * and manually dispatch the corresponding vendor HCI events.  The HCI
 * command path is intercepted via HCIVIF_SetSendCmdHook so that no
 * real controller is required.
 * ------------------------------------------------------------------ */


class BatchScanStateTest : public testing::Test {
protected:
    static constexpr int clientIf = 42;
    static constexpr int batchFullMaxRecords = 100;
    static constexpr int batchNotifyThreshold = 95;

    MockScannerSink cbs_;

    void SetUp() override
    {
        /* Reset the singleton/HCI vendor layer for each test. */
        HciVendorClose();
        HciVendorInit();
        HciLeBatchScanClearCapability();
        bluetooth::core::CoreApcfResetForTest();
        g_sendRecords.clear();
        g_sendResult = BT_SUCCESS;
        HCIVIF_SetSendCmdHook(MockSendCmd);
        g_mockSink = &cbs_;
        cbs_.Reset();
    }

    void TearDown() override
    {
        g_mockSink = nullptr;
        HCIVIF_SetSendCmdHook(nullptr);
        HciVendorClose();
    }

    void SimulateConfigStorageSuccess()
    {
        bool cbCalled = false;
        uint8_t cbStatus = BT_STATUS_FAIL;
        bluetooth::core::CoreApcfBatchscanConfigStorage(
            clientIf, batchFullMaxRecords, 0, batchNotifyThreshold, [&cbCalled, &cbStatus](uint8_t status) {
                cbCalled = true;
                cbStatus = status;
            });

        /* 1. LE_GET_VENDOR_CAPABILITIES_OPCODE probe. */
        ASSERT_EQ(g_sendRecords.size(), 1u);
        EXPECT_EQ(g_sendRecords[0].opCode, LE_GET_VENDOR_CAPABILITIES_OPCODE);
        /* status + maxAdvt + rpa + storage(LE) + maxIrk + filtering_support + max_filter */
        uint8_t probeRsp[] = {0x00, 0x01, 0x01, 0x34, 0x12, 0x00, 0x00, 0x00};
        HciEventOnVendorCommandComplete(LE_GET_VENDOR_CAPABILITIES_OPCODE, probeRsp, sizeof(probeRsp));

        /* 2. ENABLE after probe succeeds. */
        ASSERT_EQ(g_sendRecords.size(), 2u);
        EXPECT_EQ(g_sendRecords[1].opCode, LE_BATCH_SCAN_OPCODE);
        EXPECT_EQ(g_sendRecords[1].param[0], LE_BATCH_SCAN_SUBCODE_ENABLE);
        uint8_t enableRsp[] = {0x00, LE_BATCH_SCAN_SUBCODE_ENABLE};
        HciEventOnVendorCommandComplete(LE_BATCH_SCAN_OPCODE, enableRsp, sizeof(enableRsp));

        /* 3. SET_STORAGE_PARAMS. */
        constexpr size_t setStorageParamsRecord = 2;
        ASSERT_EQ(g_sendRecords.size(), 3u);
        EXPECT_EQ(g_sendRecords[setStorageParamsRecord].opCode, LE_BATCH_SCAN_OPCODE);
        EXPECT_EQ(g_sendRecords[setStorageParamsRecord].param[0], LE_BATCH_SCAN_SUBCODE_SET_STORAGE_PARAMS);
        uint8_t storageRsp[] = {0x00, LE_BATCH_SCAN_SUBCODE_SET_STORAGE_PARAMS};
        HciEventOnVendorCommandComplete(LE_BATCH_SCAN_OPCODE, storageRsp, sizeof(storageRsp));

        EXPECT_TRUE(cbCalled);
        EXPECT_EQ(cbStatus, BT_STATUS_SUCCESS);
    }
};

HWTEST_F(BatchScanStateTest, ConfigStorage_ProbeFail_ReturnsUnsupported, TestSize.Level1)
{
    g_sendResult = BT_NO_MEMORY;

    bool cbCalled = false;
    uint8_t cbStatus = BT_STATUS_SUCCESS;
    bluetooth::core::CoreApcfBatchscanConfigStorage(
        clientIf, batchFullMaxRecords, 0, batchNotifyThreshold, [&cbCalled, &cbStatus](uint8_t status) {
            cbCalled = true;
            cbStatus = status;
        });

    EXPECT_TRUE(cbCalled);
    EXPECT_EQ(cbStatus, BT_STATUS_UNSUPPORTED);
}

HWTEST_F(BatchScanStateTest, ConfigStorage_Success, TestSize.Level1)
{
    SimulateConfigStorageSuccess();
}

HWTEST_F(BatchScanStateTest, ReadReports_PaginationAndFlush, TestSize.Level1)
{
    SimulateConfigStorageSuccess();

    bluetooth::core::CoreApcfBatchscanReadReports(clientIf, LE_BATCH_SCAN_FORMAT_FULL);
    ASSERT_EQ(g_sendRecords.size(), 4u);
    EXPECT_EQ(g_sendRecords[3].opCode, LE_BATCH_SCAN_OPCODE);
    EXPECT_EQ(g_sendRecords[3].param[0], LE_BATCH_SCAN_SUBCODE_READ_RESULT);
    EXPECT_EQ(g_sendRecords[3].param[1], LE_BATCH_SCAN_FORMAT_FULL);

    /* First READ_RESULT response: 2 records with 4 raw bytes. */
    uint8_t raw[] = {0x11, 0x22, 0x33, 0x44};
    std::vector<uint8_t> readRsp1 = {0x00, LE_BATCH_SCAN_SUBCODE_READ_RESULT,
        LE_BATCH_SCAN_FORMAT_FULL, 2};
    readRsp1.insert(readRsp1.end(), raw, raw + sizeof(raw));
    HciEventOnVendorCommandComplete(LE_BATCH_SCAN_OPCODE, readRsp1.data(), readRsp1.size());

    /* Cache not full -> state stays READING and another READ_RESULT is sent. */
    ASSERT_EQ(g_sendRecords.size(), 5u);
    EXPECT_EQ(g_sendRecords[4].param[0], LE_BATCH_SCAN_SUBCODE_READ_RESULT);

    /* Second response: 0 records -> flush cached data. */
    uint8_t readRsp2[] = {0x00, LE_BATCH_SCAN_SUBCODE_READ_RESULT, LE_BATCH_SCAN_FORMAT_FULL, 0};
    HciEventOnVendorCommandComplete(LE_BATCH_SCAN_OPCODE, readRsp2, sizeof(readRsp2));

    EXPECT_TRUE(cbs_.batchReportsCalled);
    EXPECT_EQ(cbs_.batchReportsStatus, BT_STATUS_SUCCESS);
    EXPECT_EQ(cbs_.batchReportsClientIf, clientIf);
    EXPECT_EQ(cbs_.batchReportsFormat, LE_BATCH_SCAN_FORMAT_FULL);
    EXPECT_EQ(cbs_.batchReportsNumRecords, 2);
    EXPECT_EQ(cbs_.batchReportsData.size(), sizeof(raw));
    EXPECT_EQ(memcmp(cbs_.batchReportsData.data(), raw, sizeof(raw)), 0);
}

HWTEST_F(BatchScanStateTest, ReadReports_PendingWhileReading_ReArmsAfterFlush, TestSize.Level1)
{
    SimulateConfigStorageSuccess();

    bluetooth::core::CoreApcfBatchscanReadReports(clientIf, LE_BATCH_SCAN_FORMAT_FULL);
    ASSERT_EQ(g_sendRecords.size(), 4u);

    /* A second read request while READING must not send a new command, only
     * arm the pending-read flag. */
    bluetooth::core::CoreApcfBatchscanReadReports(clientIf, LE_BATCH_SCAN_FORMAT_FULL);
    ASSERT_EQ(g_sendRecords.size(), 4u);

    /* Flush the current page with numRecords == 0.  The pending read must be
     * re-armed automatically, so a new READ_RESULT is sent before returning. */
    uint8_t readRsp[] = {0x00, LE_BATCH_SCAN_SUBCODE_READ_RESULT, LE_BATCH_SCAN_FORMAT_FULL, 0};
    HciEventOnVendorCommandComplete(LE_BATCH_SCAN_OPCODE, readRsp, sizeof(readRsp));

    ASSERT_EQ(g_sendRecords.size(), 5u);
    EXPECT_EQ(g_sendRecords[4].opCode, LE_BATCH_SCAN_OPCODE);
    EXPECT_EQ(g_sendRecords[4].param[0], LE_BATCH_SCAN_SUBCODE_READ_RESULT);
    EXPECT_EQ(g_sendRecords[4].param[1], LE_BATCH_SCAN_FORMAT_FULL);
}

HWTEST_F(BatchScanStateTest, ReadReports_CommandFailed_NotifiesService, TestSize.Level1)
{
    SimulateConfigStorageSuccess();

    bluetooth::core::CoreApcfBatchscanReadReports(clientIf, LE_BATCH_SCAN_FORMAT_FULL);
    ASSERT_EQ(g_sendRecords.size(), 4u);

    HciEventOnVendorCommandFailed(LE_BATCH_SCAN_OPCODE, 0xE1);

    EXPECT_TRUE(cbs_.batchReportsCalled);
    EXPECT_EQ(cbs_.batchReportsStatus, BT_STATUS_FAIL);
    EXPECT_EQ(cbs_.batchReportsClientIf, clientIf);
    EXPECT_EQ(cbs_.batchReportsFormat, LE_BATCH_SCAN_FORMAT_FULL);
    EXPECT_EQ(cbs_.batchReportsNumRecords, 0);
}

HWTEST_F(BatchScanStateTest, Disable_Success, TestSize.Level1)
{
    SimulateConfigStorageSuccess();

    bool cbCalled = false;
    uint8_t cbStatus = BT_STATUS_FAIL;
    bluetooth::core::CoreApcfBatchscanDisable([&cbCalled, &cbStatus](uint8_t status) {
        cbCalled = true;
        cbStatus = status;
    });

    ASSERT_EQ(g_sendRecords.size(), 4u);
    EXPECT_EQ(g_sendRecords[3].opCode, LE_BATCH_SCAN_OPCODE);
    EXPECT_EQ(g_sendRecords[3].param[0], LE_BATCH_SCAN_SUBCODE_SET_SCAN_PARAMS);
    EXPECT_EQ(g_sendRecords[3].param[1], 0); /* full=0, trunc=0 */

    uint8_t disableRsp[] = {0x00, LE_BATCH_SCAN_SUBCODE_SET_SCAN_PARAMS};
    HciEventOnVendorCommandComplete(LE_BATCH_SCAN_OPCODE, disableRsp, sizeof(disableRsp));

    EXPECT_TRUE(cbCalled);
    EXPECT_EQ(cbStatus, BT_STATUS_SUCCESS);
}

/* ------------------------------------------------------------------ *
 * Host soft filter (APCF host fallback) tests
 * ------------------------------------------------------------------ */

using namespace bluetooth::soft_filter;

constexpr uint8_t ADV_TYPE_COMPLETE_UUID16 = 0x03;
constexpr uint8_t ADV_TYPE_COMPLETE_LOCAL_NAME = 0x09;
constexpr uint8_t ADV_TYPE_SOLICITATION_UUID16 = 0x14;
constexpr uint8_t ADV_TYPE_SERVICE_DATA_UUID16 = 0x16;
constexpr uint8_t K_APCF_ADDR_PUBLIC = 0x00;
constexpr uint8_t K_APCF_ADDR_RANDOM = 0x01;

/* AD structure: length byte covers type(1) + data; a bare 16-bit UUID data
 * field is 2 bytes, so its length byte is 1 + 2. UINT8_SHIFT splits a
 * 16-bit value into little-endian AD bytes. */
constexpr uint8_t AD_TYPE_AND_UUID16_FIELD_LEN = 1 + 2;
constexpr uint8_t UINT8_SHIFT = 8;

RawAddress MakeAddr(const uint8_t (&bytes)[RawAddress::kLength])
{
    return RawAddress(bytes);
}

btgatt_filt_param_setup_t MakeFiltParam(uint8_t delyMode, int8_t rssiHighDbm)
{
    btgatt_filt_param_setup_t p {};
    p.dely_mode = delyMode;
    p.rssi_high_thres = static_cast<uint8_t>(rssiHighDbm);
    return p;
}

std::vector<uint8_t> MakeCompleteNameAdv(const std::string &name)
{
    std::vector<uint8_t> adv;
    adv.push_back(static_cast<uint8_t>(1 + name.size()));
    adv.push_back(ADV_TYPE_COMPLETE_LOCAL_NAME);
    adv.insert(adv.end(), name.begin(), name.end());
    return adv;
}

std::vector<uint8_t> MakeUuid16ListAdv(uint16_t uuidLe)
{
    std::vector<uint8_t> adv;
    adv.push_back(AD_TYPE_AND_UUID16_FIELD_LEN);
    adv.push_back(ADV_TYPE_COMPLETE_UUID16);
    adv.push_back(static_cast<uint8_t>(uuidLe & 0xFF));
    adv.push_back(static_cast<uint8_t>((uuidLe >> UINT8_SHIFT) & 0xFF));
    return adv;
}

std::vector<uint8_t> MakeSolicitationUuid16Adv(uint16_t uuidLe)
{
    std::vector<uint8_t> adv;
    adv.push_back(AD_TYPE_AND_UUID16_FIELD_LEN);
    adv.push_back(ADV_TYPE_SOLICITATION_UUID16);
    adv.push_back(static_cast<uint8_t>(uuidLe & 0xFF));
    adv.push_back(static_cast<uint8_t>((uuidLe >> UINT8_SHIFT) & 0xFF));
    return adv;
}

std::vector<uint8_t> MakeServiceData16Adv(uint16_t uuidLe, const std::vector<uint8_t> &payload)
{
    std::vector<uint8_t> adv;
    adv.push_back(static_cast<uint8_t>(AD_TYPE_AND_UUID16_FIELD_LEN + payload.size()));
    adv.push_back(ADV_TYPE_SERVICE_DATA_UUID16);
    adv.push_back(static_cast<uint8_t>(uuidLe & 0xFF));
    adv.push_back(static_cast<uint8_t>((uuidLe >> UINT8_SHIFT) & 0xFF));
    adv.insert(adv.end(), payload.begin(), payload.end());
    return adv;
}

ApcfCommand MakeAddrCmd(const RawAddress &addr, uint8_t addrType)
{
    ApcfCommand cmd {};
    cmd.type = BTM_BLE_PF_ADDR_FILTER;
    cmd.address = addr;
    cmd.addr_type = addrType;
    return cmd;
}

ApcfCommand MakeNameCmd(const std::string &name)
{
    ApcfCommand cmd {};
    cmd.type = BTM_BLE_PF_LOCAL_NAME;
    cmd.name.assign(name.begin(), name.end());
    return cmd;
}

ApcfCommand MakeUuidCmd(uint8_t type, uint16_t uuid16)
{
    ApcfCommand cmd {};
    cmd.type = type;
    cmd.uuid = bluetooth::Uuid::From16Bit(uuid16);
    return cmd;
}

ApcfCommand MakeServiceDataPatternCmd(const std::vector<uint8_t> &data)
{
    ApcfCommand cmd {};
    cmd.type = BTM_BLE_PF_SRVC_DATA_PATTERN;
    cmd.data = data;
    cmd.data_mask.assign(data.size(), 0xFF);
    return cmd;
}

class SoftFilterTest : public testing::Test {
public:
    static void SetUpTestCase() {}
    static void TearDownTestCase() {}
    void SetUp() override
    {
        ClearRpaResolveCache();
    }
    void TearDown() override
    {
        ClearRpaResolveCache();
    }
};

/*
 * @tc.name: SF_ADDR_01_EqualsAllType
 * @tc.desc: Address equals with SOFT_FILTER_ADDR_TYPE_ALL
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_ADDR_01_EqualsAllType, TestSize.Level0)
{
    const uint8_t mac[RawAddress::kLength] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    RawAddress bda = MakeAddr(mac);
    ApcfCommand cmd = MakeAddrCmd(bda, SOFT_FILTER_ADDR_TYPE_ALL);
    EXPECT_TRUE(MatchOneApcfCommand(cmd, bda, K_APCF_ADDR_PUBLIC, nullptr, 0));
}

/*
 * @tc.name: SF_ADDR_02_Mismatch
 * @tc.desc: Wrong MAC does not match
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_ADDR_02_Mismatch, TestSize.Level0)
{
    const uint8_t mac[RawAddress::kLength] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    const uint8_t other[RawAddress::kLength] = {0xAA, 0x22, 0x33, 0x44, 0x55, 0x66};
    ApcfCommand cmd = MakeAddrCmd(MakeAddr(mac), SOFT_FILTER_ADDR_TYPE_ALL);
    EXPECT_FALSE(MatchOneApcfCommand(cmd, MakeAddr(other), K_APCF_ADDR_PUBLIC, nullptr, 0));
}

/*
 * @tc.name: SF_ADDR_03_TypeRestrict
 * @tc.desc: RANDOM filter rejects Public report with same MAC
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_ADDR_03_TypeRestrict, TestSize.Level0)
{
    const uint8_t mac[RawAddress::kLength] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    RawAddress bda = MakeAddr(mac);
    ApcfCommand cmd = MakeAddrCmd(bda, K_APCF_ADDR_RANDOM);
    EXPECT_FALSE(MatchOneApcfCommand(cmd, bda, K_APCF_ADDR_PUBLIC, nullptr, 0));
}

/*
 * @tc.name: SF_ADDR_04_TypeHit
 * @tc.desc: RANDOM filter accepts Random report
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_ADDR_04_TypeHit, TestSize.Level0)
{
    const uint8_t mac[RawAddress::kLength] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    RawAddress bda = MakeAddr(mac);
    ApcfCommand cmd = MakeAddrCmd(bda, K_APCF_ADDR_RANDOM);
    EXPECT_TRUE(MatchOneApcfCommand(cmd, bda, K_APCF_ADDR_RANDOM, nullptr, 0));
}

/*
 * @tc.name: SF_NAME_01_Equals
 * @tc.desc: Local name full equals
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_NAME_01_Equals, TestSize.Level0)
{
    auto adv = MakeCompleteNameAdv("Redmi");
    ApcfCommand cmd = MakeNameCmd("Redmi");
    const uint8_t mac[RawAddress::kLength] = {};
    EXPECT_TRUE(MatchOneApcfCommand(cmd, MakeAddr(mac), K_APCF_ADDR_PUBLIC, adv.data(), adv.size()));
}

/*
 * @tc.name: SF_NAME_02_NotContains
 * @tc.desc: Substring name must not match
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_NAME_02_NotContains, TestSize.Level0)
{
    auto adv = MakeCompleteNameAdv("Redmi");
    ApcfCommand cmd = MakeNameCmd("mi");
    const uint8_t mac[RawAddress::kLength] = {};
    EXPECT_FALSE(MatchOneApcfCommand(cmd, MakeAddr(mac), K_APCF_ADDR_PUBLIC, adv.data(), adv.size()));
}

/*
 * @tc.name: SF_UUID_01_ServiceHit
 * @tc.desc: Service UUID list contains filter UUID
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_UUID_01_ServiceHit, TestSize.Level0)
{
    auto adv = MakeUuid16ListAdv(0x180D);
    ApcfCommand cmd = MakeUuidCmd(BTM_BLE_PF_SRVC_UUID, 0x180D);
    const uint8_t mac[RawAddress::kLength] = {};
    EXPECT_TRUE(MatchOneApcfCommand(cmd, MakeAddr(mac), K_APCF_ADDR_PUBLIC, adv.data(), adv.size()));
}

/*
 * @tc.name: SF_UUID_02_ServiceMiss
 * @tc.desc: Service UUID list without filter UUID
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_UUID_02_ServiceMiss, TestSize.Level0)
{
    auto adv = MakeUuid16ListAdv(0x180F);
    ApcfCommand cmd = MakeUuidCmd(BTM_BLE_PF_SRVC_UUID, 0x180D);
    const uint8_t mac[RawAddress::kLength] = {};
    EXPECT_FALSE(MatchOneApcfCommand(cmd, MakeAddr(mac), K_APCF_ADDR_PUBLIC, adv.data(), adv.size()));
}

/*
 * @tc.name: SF_SOL_01_SolicitationHit
 * @tc.desc: Solicitation UUID matches SOL filter
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_SOL_01_SolicitationHit, TestSize.Level0)
{
    auto adv = MakeSolicitationUuid16Adv(0x180D);
    ApcfCommand cmd = MakeUuidCmd(BTM_BLE_PF_SRVC_SOL_UUID, 0x180D);
    const uint8_t mac[RawAddress::kLength] = {};
    EXPECT_TRUE(MatchOneApcfCommand(cmd, MakeAddr(mac), K_APCF_ADDR_PUBLIC, adv.data(), adv.size()));
}

/*
 * @tc.name: SF_SOL_02_ServiceNotSolicitation
 * @tc.desc: Service UUID AD must not satisfy SOL filter
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_SOL_02_ServiceNotSolicitation, TestSize.Level0)
{
    auto adv = MakeUuid16ListAdv(0x180D);
    ApcfCommand cmd = MakeUuidCmd(BTM_BLE_PF_SRVC_SOL_UUID, 0x180D);
    const uint8_t mac[RawAddress::kLength] = {};
    EXPECT_FALSE(MatchOneApcfCommand(cmd, MakeAddr(mac), K_APCF_ADDR_PUBLIC, adv.data(), adv.size()));
}

/*
 * @tc.name: SF_SD_01_Pass1
 * @tc.desc: Service Data pattern matches full Value (UUID||payload)
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_SD_01_Pass1, TestSize.Level0)
{
    std::vector<uint8_t> payload = {0xF1, 0xF2};
    auto adv = MakeServiceData16Adv(0x180D, payload);
    std::vector<uint8_t> want = {0x0D, 0x18, 0xF1, 0xF2};
    ApcfCommand cmd = MakeServiceDataPatternCmd(want);
    const uint8_t mac[RawAddress::kLength] = {};
    EXPECT_TRUE(MatchOneApcfCommand(cmd, MakeAddr(mac), K_APCF_ADDR_PUBLIC, adv.data(), adv.size()));
}

/*
 * @tc.name: SF_SD_02_Pass2
 * @tc.desc: Service Data pattern matches payload after UUID
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_SD_02_Pass2, TestSize.Level0)
{
    std::vector<uint8_t> payload = {0xF1, 0xF2};
    auto adv = MakeServiceData16Adv(0x180D, payload);
    ApcfCommand cmd = MakeServiceDataPatternCmd(payload);
    const uint8_t mac[RawAddress::kLength] = {};
    EXPECT_TRUE(MatchOneApcfCommand(cmd, MakeAddr(mac), K_APCF_ADDR_PUBLIC, adv.data(), adv.size()));
}

/*
 * @tc.name: SF_SD_03_NotInLocalName
 * @tc.desc: Pattern bytes only in Local Name must not match
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_SD_03_NotInLocalName, TestSize.Level0)
{
    auto adv = MakeCompleteNameAdv("\xF1\xF2");
    std::vector<uint8_t> want = {0xF1, 0xF2};
    ApcfCommand cmd = MakeServiceDataPatternCmd(want);
    const uint8_t mac[RawAddress::kLength] = {};
    EXPECT_FALSE(MatchOneApcfCommand(cmd, MakeAddr(mac), K_APCF_ADDR_PUBLIC, adv.data(), adv.size()));
}

/*
 * @tc.name: SF_AND_01_SameIndex
 * @tc.desc: Same index AND — name ok UUID fail
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_AND_01_SameIndex, TestSize.Level0)
{
    auto advName = MakeCompleteNameAdv("Redmi");
    auto advUuid = MakeUuid16ListAdv(0x180F);
    std::vector<uint8_t> adv = advName;
    adv.insert(adv.end(), advUuid.begin(), advUuid.end());
    std::vector<ApcfCommand> cmds = {MakeNameCmd("Redmi"), MakeUuidCmd(BTM_BLE_PF_SRVC_UUID, 0x180D)};
    const uint8_t mac[RawAddress::kLength] = {};
    EXPECT_FALSE(MatchFilterCommands(cmds, MakeAddr(mac), K_APCF_ADDR_PUBLIC, adv.data(), adv.size()));
}

/*
 * @tc.name: SF_OR_01_CrossIndex
 * @tc.desc: Cross index OR — second index hits
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_OR_01_CrossIndex, TestSize.Level0)
{
    auto adv = MakeCompleteNameAdv("Redmi");
    const uint8_t mac[RawAddress::kLength] = {};
    RawAddress bda = MakeAddr(mac);
    std::map<int, std::vector<ApcfCommand>> filters;
    filters[0] = {MakeNameCmd("Other")};
    filters[1] = {MakeNameCmd("Redmi")};
    std::map<int, btgatt_filt_param_setup_t> params;
    EXPECT_TRUE(PassHostSoftFilterSnapshot(true, filters, params, bda, K_APCF_ADDR_PUBLIC, adv.data(),
        adv.size(), -50));
}

/*
 * @tc.name: SF_EN_01_Disabled
 * @tc.desc: filterEnabled=false always passes
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_EN_01_Disabled, TestSize.Level0)
{
    auto adv = MakeCompleteNameAdv("Redmi");
    const uint8_t mac[RawAddress::kLength] = {};
    std::map<int, std::vector<ApcfCommand>> filters;
    filters[0] = {MakeNameCmd("Nope")};
    std::map<int, btgatt_filt_param_setup_t> params;
    EXPECT_TRUE(PassHostSoftFilterSnapshot(false, filters, params, MakeAddr(mac), K_APCF_ADDR_PUBLIC,
        adv.data(), adv.size(), -50));
}

/*
 * @tc.name: SF_T1_01_ServiceDataChangeIgnored
 * @tc.desc: type1 SRVC_DATA ignored (does not reject)
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_T1_01_ServiceDataChangeIgnored, TestSize.Level0)
{
    ApcfCommand cmd {};
    cmd.type = BTM_BLE_PF_SRVC_DATA;
    const uint8_t mac[RawAddress::kLength] = {};
    EXPECT_TRUE(MatchOneApcfCommand(cmd, MakeAddr(mac), K_APCF_ADDR_PUBLIC, nullptr, 0));
}

/*
 * @tc.name: SF_RSSI_01_Pass
 * @tc.desc: IMMEDIATE rssi above threshold
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_RSSI_01_Pass, TestSize.Level0)
{
    auto param = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -90);
    EXPECT_TRUE(PassRssiHighThres(-85, param));
}

/*
 * @tc.name: SF_RSSI_02_Fail
 * @tc.desc: IMMEDIATE rssi below threshold
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_RSSI_02_Fail, TestSize.Level0)
{
    auto param = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -90);
    EXPECT_FALSE(PassRssiHighThres(-95, param));
}

/*
 * @tc.name: SF_RSSI_03_ParamOnly
 * @tc.desc: RSSI-only index (no content filters)
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_RSSI_03_ParamOnly, TestSize.Level0)
{
    const uint8_t mac[RawAddress::kLength] = {};
    std::map<int, std::vector<ApcfCommand>> filters;
    std::map<int, btgatt_filt_param_setup_t> params;
    params[3] = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -90);
    EXPECT_TRUE(PassHostSoftFilterSnapshot(true, filters, params, MakeAddr(mac), K_APCF_ADDR_PUBLIC,
        nullptr, 0, -85));
    EXPECT_FALSE(PassHostSoftFilterSnapshot(true, filters, params, MakeAddr(mac), K_APCF_ADDR_PUBLIC,
        nullptr, 0, -95));
}

/*
 * @tc.name: SF_RSSI_04_ContentAndRssi
 * @tc.desc: Content hit but RSSI fail => false
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_RSSI_04_ContentAndRssi, TestSize.Level0)
{
    auto adv = MakeCompleteNameAdv("Redmi");
    const uint8_t mac[RawAddress::kLength] = {};
    std::map<int, std::vector<ApcfCommand>> filters;
    filters[3] = {MakeNameCmd("Redmi")};
    std::map<int, btgatt_filt_param_setup_t> params;
    params[3] = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -90);
    EXPECT_FALSE(PassHostSoftFilterSnapshot(true, filters, params, MakeAddr(mac), K_APCF_ADDR_PUBLIC,
        adv.data(), adv.size(), -95));
}

/*
 * @tc.name: SF_RSSI_05_OrOtherIndex
 * @tc.desc: Index0 content fail, index1 RSSI-only pass
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_RSSI_05_OrOtherIndex, TestSize.Level0)
{
    auto adv = MakeCompleteNameAdv("Redmi");
    const uint8_t mac[RawAddress::kLength] = {};
    std::map<int, std::vector<ApcfCommand>> filters;
    filters[0] = {MakeNameCmd("Other")};
    std::map<int, btgatt_filt_param_setup_t> params;
    params[1] = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -90);
    EXPECT_TRUE(PassHostSoftFilterSnapshot(true, filters, params, MakeAddr(mac), K_APCF_ADDR_PUBLIC,
        adv.data(), adv.size(), -85));
}

/*
 * @tc.name: SF_RSSI_06_OnFoundIgnores
 * @tc.desc: PassRssiHighThres ignores ON_FOUND derived threshold
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_RSSI_06_OnFoundIgnores, TestSize.Level0)
{
    auto param = MakeFiltParam(DELIVERY_MODE_ON_FOUND, -80);
    EXPECT_TRUE(PassRssiHighThres(-120, param));
}

/*
 * @tc.name: SF_RSSI_07_BatchedLikeImmediate
 * @tc.desc: BATCHED applies rssi_high_thres the same as IMMEDIATE
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_RSSI_07_BatchedLikeImmediate, TestSize.Level0)
{
    auto param = MakeFiltParam(DELIVERY_MODE_BATCHED, -90);
    EXPECT_TRUE(PassRssiHighThres(-85, param));
    EXPECT_FALSE(PassRssiHighThres(-95, param));
}

/*
 * @tc.name: SF_IRK_01_IdentityEquals
 * @tc.desc: Identity MAC equals without IRK resolve
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_IRK_01_IdentityEquals, TestSize.Level0)
{
    const uint8_t mac[RawAddress::kLength] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    RawAddress bda = MakeAddr(mac);
    ApcfCommand cmd = MakeAddrCmd(bda, SOFT_FILTER_ADDR_TYPE_ALL);
    EXPECT_TRUE(MatchOneApcfCommand(cmd, bda, K_APCF_ADDR_PUBLIC, nullptr, 0));
}

/*
 * @tc.name: SF_IRK_02_EmptyAddrZeroIrk
 * @tc.desc: Empty address and zero IRK => no addr condition
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_IRK_02_EmptyAddrZeroIrk, TestSize.Level0)
{
    ApcfCommand cmd {};
    cmd.type = BTM_BLE_PF_ADDR_FILTER;
    cmd.address = RawAddress::kEmpty;
    cmd.addr_type = SOFT_FILTER_ADDR_TYPE_ALL;
    const uint8_t mac[RawAddress::kLength] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    EXPECT_TRUE(MatchOneApcfCommand(cmd, MakeAddr(mac), K_APCF_ADDR_PUBLIC, nullptr, 0));
}

/*
 * @tc.name: SF_IRK_03_NonRpaWithIrk
 * @tc.desc: Non-RPA report with IRK and no identity match => false
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_IRK_03_NonRpaWithIrk, TestSize.Level0)
{
    ApcfCommand cmd {};
    cmd.type = BTM_BLE_PF_ADDR_FILTER;
    cmd.address = RawAddress::kEmpty;
    cmd.addr_type = SOFT_FILTER_ADDR_TYPE_ALL;
    cmd.irk.fill(0x11);
    const uint8_t mac[RawAddress::kLength] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    EXPECT_FALSE(MatchOneApcfCommand(cmd, MakeAddr(mac), K_APCF_ADDR_PUBLIC, nullptr, 0));
}

/*
 * @tc.name: CF_PARA_01_AddImmediate
 * @tc.desc: ParamSetup ADD IMMEDIATE stores params
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, CF_PARA_01_AddImmediate, TestSize.Level0)
{
    std::map<int, std::vector<ApcfCommand>> filters;
    std::map<int, btgatt_filt_param_setup_t> params;
    std::set<uint8_t> indices;
    bool mutated = false;
    auto p = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -90);
    uint8_t st = ApplyScanFilterParamAction(FILTER_ACTION_ADD, 3, &p, filters, params, indices, mutated);
    EXPECT_EQ(st, BT_STATUS_SUCCESS);
    EXPECT_FALSE(mutated);
    EXPECT_EQ(params.count(3), 1u);
    EXPECT_EQ(indices.count(3), 1u);
}

/*
 * @tc.name: CF_PARA_02_OnFoundUnsupported
 * @tc.desc: ADD ON_FOUND rejected and not stored
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, CF_PARA_02_OnFoundUnsupported, TestSize.Level0)
{
    std::map<int, std::vector<ApcfCommand>> filters;
    std::map<int, btgatt_filt_param_setup_t> params;
    std::set<uint8_t> indices;
    bool mutated = false;
    auto p = MakeFiltParam(DELIVERY_MODE_ON_FOUND, -80);
    uint8_t st = ApplyScanFilterParamAction(FILTER_ACTION_ADD, 3, &p, filters, params, indices, mutated);
    EXPECT_EQ(st, BT_STATUS_UNSUPPORTED);
    EXPECT_TRUE(params.empty());
}

/*
 * @tc.name: CF_PARA_03_AddIndexAll
 * @tc.desc: ADD filtIndex 0xFF rejected without clearing table
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, CF_PARA_03_AddIndexAll, TestSize.Level0)
{
    std::map<int, std::vector<ApcfCommand>> filters;
    std::map<int, btgatt_filt_param_setup_t> params;
    std::set<uint8_t> indices;
    params[1] = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -90);
    indices.insert(1);
    bool mutated = false;
    auto p = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -90);
    uint8_t st =
        ApplyScanFilterParamAction(FILTER_ACTION_ADD, FILTER_INDEX_ALL, &p, filters, params, indices, mutated);
    EXPECT_EQ(st, BT_STATUS_UNSUPPORTED);
    EXPECT_EQ(params.count(1), 1u);
    EXPECT_FALSE(mutated);
}

/*
 * @tc.name: CF_PARA_04_DeleteClearsFilters
 * @tc.desc: DELETE removes params and filters for index
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, CF_PARA_04_DeleteClearsFilters, TestSize.Level0)
{
    std::map<int, std::vector<ApcfCommand>> filters;
    std::map<int, btgatt_filt_param_setup_t> params;
    std::set<uint8_t> indices;
    filters[3] = {MakeNameCmd("Redmi")};
    params[3] = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -90);
    indices.insert(3);
    bool mutated = false;
    uint8_t st =
        ApplyScanFilterParamAction(FILTER_ACTION_DELETE, 3, nullptr, filters, params, indices, mutated);
    EXPECT_EQ(st, BT_STATUS_SUCCESS);
    EXPECT_TRUE(mutated);
    EXPECT_TRUE(filters.empty());
    EXPECT_TRUE(params.empty());
    EXPECT_TRUE(indices.empty());

    auto adv = MakeCompleteNameAdv("Redmi");
    const uint8_t mac[RawAddress::kLength] = {};
    EXPECT_TRUE(PassHostSoftFilterSnapshot(true, filters, params, MakeAddr(mac), K_APCF_ADDR_PUBLIC,
        adv.data(), adv.size(), -50));
}

/*
 * @tc.name: CF_PARA_05_ClearAll
 * @tc.desc: CLEAR empties all tables
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, CF_PARA_05_ClearAll, TestSize.Level0)
{
    std::map<int, std::vector<ApcfCommand>> filters;
    std::map<int, btgatt_filt_param_setup_t> params;
    std::set<uint8_t> indices;
    filters[3] = {MakeNameCmd("Redmi")};
    params[4] = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -90);
    indices.insert(3);
    indices.insert(4);
    bool mutated = false;
    uint8_t st =
        ApplyScanFilterParamAction(FILTER_ACTION_CLEAR, 0, nullptr, filters, params, indices, mutated);
    EXPECT_EQ(st, BT_STATUS_SUCCESS);
    EXPECT_TRUE(mutated);
    EXPECT_TRUE(filters.empty());
    EXPECT_TRUE(params.empty());
}

/*
 * @tc.name: CF_PARA_06_UnknownAction
 * @tc.desc: Unknown action fails without mutate
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, CF_PARA_06_UnknownAction, TestSize.Level0)
{
    std::map<int, std::vector<ApcfCommand>> filters;
    std::map<int, btgatt_filt_param_setup_t> params;
    std::set<uint8_t> indices;
    params[1] = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -90);
    bool mutated = false;
    uint8_t st = ApplyScanFilterParamAction(0x7F, 1, nullptr, filters, params, indices, mutated);
    EXPECT_EQ(st, BT_STATUS_FAIL);
    EXPECT_FALSE(mutated);
    EXPECT_EQ(params.count(1), 1u);
}

/*
 * @tc.name: CF_PARA_08_BatchedAccepted
 * @tc.desc: ADD BATCHED accepted and stored like IMMEDIATE
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, CF_PARA_08_BatchedAccepted, TestSize.Level0)
{
    std::map<int, std::vector<ApcfCommand>> filters;
    std::map<int, btgatt_filt_param_setup_t> params;
    std::set<uint8_t> indices;
    bool mutated = false;
    auto p = MakeFiltParam(DELIVERY_MODE_BATCHED, -90);
    uint8_t st = ApplyScanFilterParamAction(FILTER_ACTION_ADD, 3, &p, filters, params, indices, mutated);
    EXPECT_EQ(st, BT_STATUS_SUCCESS);
    EXPECT_FALSE(mutated);
    EXPECT_EQ(params.count(3), 1u);
    EXPECT_EQ(indices.count(3), 1u);
}

/*
 * @tc.name: CF_ADD_01_Ok
 * @tc.desc: Add stores filters
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, CF_ADD_01_Ok, TestSize.Level0)
{
    std::map<int, std::vector<ApcfCommand>> filters;
    std::set<uint8_t> indices;
    uint8_t st = ApplyScanFilterAdd(3, {MakeNameCmd("Redmi")}, filters, indices);
    EXPECT_EQ(st, BT_STATUS_SUCCESS);
    EXPECT_EQ(filters.count(3), 1u);
}

/*
 * @tc.name: CF_ADD_02_IndexAllFail
 * @tc.desc: Add(0xFF) fails and does not write key 255
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, CF_ADD_02_IndexAllFail, TestSize.Level0)
{
    std::map<int, std::vector<ApcfCommand>> filters;
    std::set<uint8_t> indices;
    uint8_t st = ApplyScanFilterAdd(FILTER_INDEX_ALL, {MakeNameCmd("Redmi")}, filters, indices);
    EXPECT_EQ(st, BT_STATUS_FAIL);
    EXPECT_TRUE(filters.empty());
}

/*
 * @tc.name: CF_ADD_03_EmptyMatchAll
 * @tc.desc: Empty filter vector is stored and lets every report pass
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, CF_ADD_03_EmptyMatchAll, TestSize.Level0)
{
    std::map<int, std::vector<ApcfCommand>> filters;
    std::map<int, btgatt_filt_param_setup_t> params;
    std::set<uint8_t> indices;
    uint8_t st = ApplyScanFilterAdd(3, {}, filters, indices);
    EXPECT_EQ(st, BT_STATUS_SUCCESS);
    EXPECT_EQ(filters.count(3), 1u);
    EXPECT_EQ(indices.count(3), 1u);

    /* No content condition: any report passes the RSSI gate (-128 = always true). */
    params[3] = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -128);
    auto adv = MakeCompleteNameAdv("Anything");
    const uint8_t mac[RawAddress::kLength] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    EXPECT_TRUE(PassHostSoftFilterSnapshot(true, filters, params, MakeAddr(mac), K_APCF_ADDR_PUBLIC,
        adv.data(), adv.size(), -128));

    ApplyScanFilterClear(3, filters, params, indices);
    EXPECT_TRUE(filters.empty());
    EXPECT_TRUE(params.empty());
    EXPECT_TRUE(indices.empty());
}

/*
 * @tc.name: SF_ADD_01_EmptyFiltersMatchAll
 * @tc.desc: Empty content add succeeds and the entry matches all reports
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, SF_ADD_01_EmptyFiltersMatchAll, TestSize.Level0)
{
    std::map<int, std::vector<ApcfCommand>> filters;
    std::map<int, btgatt_filt_param_setup_t> params;
    std::set<uint8_t> indices;
    EXPECT_EQ(ApplyScanFilterAdd(3, {}, filters, indices), BT_STATUS_SUCCESS);

    params[3] = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -128);
    const uint8_t mac[RawAddress::kLength] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    EXPECT_TRUE(PassHostSoftFilterSnapshot(true, filters, params, MakeAddr(mac), K_APCF_ADDR_PUBLIC,
        nullptr, 0, -128));
}

/*
 * @tc.name: CF_CLR_01_Single
 * @tc.desc: Clear single index drops filters and params
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, CF_CLR_01_Single, TestSize.Level0)
{
    std::map<int, std::vector<ApcfCommand>> filters;
    std::map<int, btgatt_filt_param_setup_t> params;
    std::set<uint8_t> indices;
    filters[3] = {MakeNameCmd("Redmi")};
    params[3] = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -90);
    indices.insert(3);
    ApplyScanFilterClear(3, filters, params, indices);
    EXPECT_TRUE(filters.empty());
    EXPECT_TRUE(params.empty());
}

/*
 * @tc.name: CF_CLR_02_All
 * @tc.desc: Clear(0xFF) empties all tables
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, CF_CLR_02_All, TestSize.Level0)
{
    std::map<int, std::vector<ApcfCommand>> filters;
    std::map<int, btgatt_filt_param_setup_t> params;
    std::set<uint8_t> indices;
    filters[3] = {MakeNameCmd("Redmi")};
    params[4] = MakeFiltParam(DELIVERY_MODE_IMMEDIATE, -90);
    indices.insert(3);
    indices.insert(4);
    ApplyScanFilterClear(FILTER_INDEX_ALL, filters, params, indices);
    EXPECT_TRUE(filters.empty());
    EXPECT_TRUE(params.empty());
    EXPECT_TRUE(indices.empty());
}

/*
 * @tc.name: CF_EN_01_DisabledSnapshot
 * @tc.desc: Enable false semantics via PassSnapshot
 * @tc.type: FUNC
 */
HWTEST_F(SoftFilterTest, CF_EN_01_DisabledSnapshot, TestSize.Level0)
{
    auto adv = MakeCompleteNameAdv("Redmi");
    const uint8_t mac[RawAddress::kLength] = {};
    std::map<int, std::vector<ApcfCommand>> filters;
    filters[3] = {MakeNameCmd("Nope")};
    std::map<int, btgatt_filt_param_setup_t> params;
    EXPECT_TRUE(PassHostSoftFilterSnapshot(false, filters, params, MakeAddr(mac), K_APCF_ADDR_PUBLIC,
        adv.data(), adv.size(), -50));
}

/* ------------------------------------------------------------------ *
 * BLE scan state machine (core_ble_scanner 0x0C recovery path).
 * ------------------------------------------------------------------ */

/* Poll `cond`: state machine steps are posted to the btif control lane and
 * complete asynchronously. */
template<typename Cond>
static bool WaitForCondition(Cond cond, std::chrono::milliseconds timeout = std::chrono::milliseconds(3000))
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!cond()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(K_WAIT_POLL_MS));
    }
    return true;
}

class BleScanStateTest : public testing::Test {
protected:
    void SetUp() override
    {
        /* The state machine arms stage timeouts through the platform alarm,
         * whose thread only exists after the module init (production reaches
         * it via the stack startup sequence). Init once per process: the
         * scanner singleton keeps its Alarm registered in the alarm thread's
         * reactor, so the module must outlive it and is never cleaned up. */
        static bool alarmInited = false;
        if (!alarmInited) {
            ASSERT_EQ(AlarmModuleInit(), 0);
            alarmInited = true;
        }
        g_scanCb = nullptr;
        g_exScanCb = nullptr;
        g_legacyParamCalls = 0;
        g_legacyEnableCalls = 0;
        g_legacyDisableCalls = 0;
        g_extParamCalls = 0;
        g_extEnableCalls = 0;
        g_extDisableCalls = 0;
        /* The extended-fallback lock is sticky across sessions by design. */
        CoreBleScanner::ResetExtOnlyForTest();
        CoreBleScanner::GetInstance().Recover();
    }

    void TearDown() override
    {
        BtifSetBleScanCallerActive(BtifBleScanCaller::FRAMEWORK, false);
        (void)WaitForCondition([] { return g_legacyDisableCalls > 0 || g_extDisableCalls > 0; },
            std::chrono::milliseconds(K_DISABLE_SETTLE_MS));
        /* Cancel stage alarms while the alarm thread is still alive; the
         * module itself is intentionally left up for the process lifetime. */
        CoreBleScanner::GetInstance().Recover();
    }
};

/* Legacy scan enable answered with 0x0C (Command Disallowed) must flip the
 * machine to the extended scan path and reach SCANNING there. */
HWTEST_F(BleScanStateTest, LegacyEnableDisallowedFallsBackToExtended, TestSize.Level1)
{
    BtifSetBleScanCallerActive(BtifBleScanCaller::FRAMEWORK, true);
    ASSERT_TRUE(WaitForCondition([] { return g_legacyParamCalls > 0; }));
    ASSERT_NE(g_scanCb, nullptr);
    g_scanCb->scanSetParamResult(BT_SUCCESS, nullptr);
    ASSERT_TRUE(WaitForCondition([] { return g_legacyEnableCalls > 0; }));

    g_scanCb->scanSetEnableResult(HCI_COMMAND_DISALLOWED, nullptr);
    ASSERT_TRUE(WaitForCondition([] { return g_extParamCalls > 0; }));
    ASSERT_NE(g_exScanCb, nullptr);
    g_exScanCb->scanExSetParamResult(BT_SUCCESS, nullptr);
    ASSERT_TRUE(WaitForCondition([] { return g_extEnableCalls > 0; }));
    g_exScanCb->scanExSetEnableResult(BT_SUCCESS, nullptr);

    /* SCANNING is observable only through behaviour: deactivating the caller
     * must issue an extended stop (a stop request from any other state sends
     * nothing). */
    BtifSetBleScanCallerActive(BtifBleScanCaller::FRAMEWORK, false);
    ASSERT_TRUE(WaitForCondition([] { return g_extDisableCalls > 0; }));
    g_exScanCb->scanExSetEnableResult(BT_SUCCESS, nullptr);
}

} // namespace
} // namespace Bluetooth
} // namespace OHOS
