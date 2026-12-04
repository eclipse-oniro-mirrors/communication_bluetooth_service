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

#include <cstdint>
#include <vector>

#include "hci/hci_le_vendor_capabilities.h"
#include "hci/hci_le_vendor_packets.h"

using namespace testing::ext;

namespace OHOS {
namespace Bluetooth {
namespace {

/* ------------------------------------------------------------------ *
 * LE vendor capabilities parsing
 * ------------------------------------------------------------------ */

class HciLeVendorCapabilitiesTest : public testing::Test {
protected:
    void SetUp() override
    {
        /* Parse/SetForTest store through StoreCaps, which requires the caps
         * mutex created here; without Init they silently drop the state. */
        HciLeVendorCapabilitiesInit();
    }

    void TearDown() override
    {
        HciLeVendorCapabilitiesDeinit();
    }
};

HWTEST_F(HciLeVendorCapabilitiesTest, Parse_BaseOnly, TestSize.Level1)
{
    /* status + max_advt + offloaded_rpa + storage(LE) + irk + filtering + max_filter */
    uint8_t param[] = {0x00, 0x01, 0x01, 0x34, 0x12, 0x10, 0x01, 0x10};
    HciLeVendorCapabilitiesParse(param, sizeof(param));

    EXPECT_TRUE(HciLeVendorCapabilitiesIsSupported());
    EXPECT_TRUE(HciLeVendorCapabilitiesIsApcfSupported());
    EXPECT_TRUE(HciLeVendorCapabilitiesIsBatchScanSupported());
    EXPECT_FALSE(HciLeVendorCapabilitiesIsTrackingSupported());
    EXPECT_EQ(HciLeVendorCapabilitiesGetMaxFilter(), 0x10);
    EXPECT_EQ(HciLeVendorCapabilitiesGetBatchScanStorageBytes(), 0x1234);
    EXPECT_EQ(HciLeVendorCapabilitiesGetTotalTrackable(), 0);
}

HWTEST_F(HciLeVendorCapabilitiesTest, Parse_V095, TestSize.Level1)
{
    /* Extend to version(LE) and total_trackable(LE). */
    uint8_t param[] = {0x00, 0x01, 0x01, 0x34, 0x12, 0x10, 0x01, 0x10,
                       0x00, 0x95, 0x00, 0x00, 0x01};
    HciLeVendorCapabilitiesParse(param, sizeof(param));

    EXPECT_TRUE(HciLeVendorCapabilitiesIsSupported());
    EXPECT_EQ(HciLeVendorCapabilitiesGetMaxFilter(), 0x10);
    EXPECT_EQ(HciLeVendorCapabilitiesGetTotalTrackable(), 256);
}

HWTEST_F(HciLeVendorCapabilitiesTest, Parse_V096Plus, TestSize.Level1)
{
    /* Full 15-byte response with extended_scan and debug_logging. */
    uint8_t param[] = {0x00, 0x01, 0x01, 0x34, 0x12, 0x10, 0x01, 0x10,
                       0x00, 0x96, 0x00, 0x00, 0x01, 0x01, 0x01};
    HciLeVendorCapabilities caps = HciLeVendorCapabilitiesGet();
    HciLeVendorCapabilitiesParse(param, sizeof(param));

    caps = HciLeVendorCapabilitiesGet();
    EXPECT_TRUE(HciLeVendorCapabilitiesIsSupported());
    EXPECT_TRUE(HciLeVendorCapabilitiesIsTrackingSupported());
    EXPECT_EQ(caps.versionSupported, 0x96);
    EXPECT_EQ(caps.extendedScanSupport, true);
    EXPECT_EQ(caps.debugLoggingSupported, true);
}

HWTEST_F(HciLeVendorCapabilitiesTest, Parse_ShortPayload, TestSize.Level1)
{
    uint8_t param[] = {0x00, 0x01, 0x01, 0x34, 0x12, 0x10, 0x01};
    HciLeVendorCapabilitiesParse(param, sizeof(param));

    EXPECT_FALSE(HciLeVendorCapabilitiesIsSupported());
    EXPECT_FALSE(HciLeVendorCapabilitiesIsApcfSupported());
    EXPECT_FALSE(HciLeVendorCapabilitiesIsBatchScanSupported());
    EXPECT_EQ(HciLeVendorCapabilitiesGetMaxFilter(), 0);
    EXPECT_EQ(HciLeVendorCapabilitiesGetBatchScanStorageBytes(), 0);
}

HWTEST_F(HciLeVendorCapabilitiesTest, Parse_StatusNonZero, TestSize.Level1)
{
    uint8_t param[] = {0x01, 0x01, 0x01, 0x34, 0x12, 0x10, 0x01, 0x10};
    HciLeVendorCapabilitiesParse(param, sizeof(param));

    EXPECT_FALSE(HciLeVendorCapabilitiesIsSupported());
    EXPECT_EQ(HciLeVendorCapabilitiesParseStatus(param), 0x01);
}

HWTEST_F(HciLeVendorCapabilitiesTest, SetForTest, TestSize.Level1)
{
    HciLeVendorCapabilities caps = {0};
    caps.isSupported = true;
    caps.filteringSupport = true;
    caps.maxFilter = 8;
    caps.totalNumOfAdvtTracked = 32;
    caps.totalScanResultsStorage = 0xABCD;
    HciLeVendorCapabilitiesSetForTest(&caps);

    EXPECT_TRUE(HciLeVendorCapabilitiesIsApcfSupported());
    EXPECT_TRUE(HciLeVendorCapabilitiesIsTrackingSupported());
    EXPECT_EQ(HciLeVendorCapabilitiesGetMaxFilter(), 8);
    EXPECT_EQ(HciLeVendorCapabilitiesGetTotalTrackable(), 32);
    EXPECT_EQ(HciLeVendorCapabilitiesGetBatchScanStorageBytes(), 0xABCD);
}

/* ------------------------------------------------------------------ *
 * APCF (0xFD53) command builders and parsers
 * ------------------------------------------------------------------ */

class HciLeAdvFilterTest : public testing::Test {};

HWTEST_F(HciLeAdvFilterTest, BuildEnable, TestSize.Level1)
{
    uint8_t buf[2] = {};
    uint8_t len = HciLeAdvFilterBuildEnable(buf, sizeof(buf), 1);
    EXPECT_EQ(len, 2);
    EXPECT_EQ(buf[0], LE_ADV_FILTER_SUBCODE_ENABLE);
    EXPECT_EQ(buf[1], 1);
}

HWTEST_F(HciLeAdvFilterTest, BuildSetFilteringParametersAdd, TestSize.Level1)
{
    uint8_t buf[32] = {};
    uint8_t len = HciLeAdvFilterBuildSetFilteringParameters(
        buf, sizeof(buf), LE_ADV_FILTER_ACTION_ADD, 5,
        0x0001, 0x0002, 0x00,
        0x80, LE_ADV_FILTER_DELIVERY_MODE_ON_FOUND,
        0x03E8, 1,
        0x40, 0x07D0,
        0x0064);
    EXPECT_EQ(len, 18);
    EXPECT_EQ(buf[0], LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM);
    EXPECT_EQ(buf[1], LE_ADV_FILTER_ACTION_ADD);
    EXPECT_EQ(buf[2], 5);
    EXPECT_EQ(buf[3], 0x01); /* feature_selection LE */
    EXPECT_EQ(buf[5], 0x02); /* list_logic_type LE */
    EXPECT_EQ(buf[7], 0x00); /* filter_logic_type */
    EXPECT_EQ(buf[8], 0x80); /* rssi_high_thresh */
    EXPECT_EQ(buf[9], LE_ADV_FILTER_DELIVERY_MODE_ON_FOUND);
    EXPECT_EQ(buf[10], 0xE8); /* onfound_timeout LE */
    EXPECT_EQ(buf[12], 1);    /* onfound_timeout_cnt */
    EXPECT_EQ(buf[13], 0x40); /* rssi_low_thresh */
    EXPECT_EQ(buf[16], 0x64); /* num_of_tracking_entries LE */
}

HWTEST_F(HciLeAdvFilterTest, BuildSetFilteringParametersDeleteAndClear, TestSize.Level1)
{
    uint8_t buf[8] = {};
    uint8_t lenDel = HciLeAdvFilterBuildSetFilteringParameters(
        buf, sizeof(buf), LE_ADV_FILTER_ACTION_DELETE, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    EXPECT_EQ(lenDel, 3);
    EXPECT_EQ(buf[0], LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM);
    EXPECT_EQ(buf[1], LE_ADV_FILTER_ACTION_DELETE);
    EXPECT_EQ(buf[2], 3);

    uint8_t lenClr = HciLeAdvFilterBuildSetFilteringParameters(
        buf, sizeof(buf), LE_ADV_FILTER_ACTION_CLEAR, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    EXPECT_EQ(lenClr, 2);
    EXPECT_EQ(buf[0], LE_ADV_FILTER_SUBCODE_SET_FILTERING_PARAM);
    EXPECT_EQ(buf[1], LE_ADV_FILTER_ACTION_CLEAR);
}

HWTEST_F(HciLeAdvFilterTest, BuildBroadcasterAddress, TestSize.Level1)
{
    uint8_t addr[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    uint8_t buf[16] = {};
    uint8_t len = HciLeAdvFilterBuildBroadcasterAddress(
        buf, sizeof(buf), LE_ADV_FILTER_ACTION_ADD, 4, addr);
    EXPECT_EQ(len, 10);
    EXPECT_EQ(buf[0], LE_ADV_FILTER_SUBCODE_BROADCASTER_ADDRESS);
    EXPECT_EQ(buf[1], LE_ADV_FILTER_ACTION_ADD);
    EXPECT_EQ(buf[2], 4);
    EXPECT_EQ(memcmp(buf + 3, addr, sizeof(addr)), 0);
    EXPECT_EQ(buf[9], 0x02); /* NOT_APPLICABLE to match resolved identity */
}

HWTEST_F(HciLeAdvFilterTest, BuildServiceUuid, TestSize.Level1)
{
    /* 16-bit UUID 0x180D -> 2 bytes payload after header. */
    uint8_t uuid[] = {0x0D, 0x18};
    uint8_t buf[16] = {};
    uint8_t len = HciLeAdvFilterBuildServiceUuid(
        buf, sizeof(buf), LE_ADV_FILTER_ACTION_ADD, 4, uuid, sizeof(uuid));
    EXPECT_EQ(len, 5);
    EXPECT_EQ(buf[0], LE_ADV_FILTER_SUBCODE_SERVICE_UUID);
    EXPECT_EQ(buf[1], LE_ADV_FILTER_ACTION_ADD);
    EXPECT_EQ(buf[2], 4);
    EXPECT_EQ(memcmp(buf + 3, uuid, sizeof(uuid)), 0);
}

HWTEST_F(HciLeAdvFilterTest, BuildManufacturerData, TestSize.Level1)
{
    uint8_t data[] = {0x01, 0x02};
    uint8_t dataMask[] = {0xFF, 0xFF};
    uint8_t buf[32] = {};
    uint8_t len = HciLeAdvFilterBuildManufacturerData(
        buf, sizeof(buf), LE_ADV_FILTER_ACTION_ADD, 4,
        0x004C, 0xFFFF, data, sizeof(data), dataMask, sizeof(dataMask));
    EXPECT_EQ(len, 3 + 2 + sizeof(data) + 2 + sizeof(dataMask)); /* 11 */
    EXPECT_EQ(buf[0], LE_ADV_FILTER_SUBCODE_MANUFACTURER_DATA);
    EXPECT_EQ(buf[1], LE_ADV_FILTER_ACTION_ADD);
    EXPECT_EQ(buf[2], 4);
    EXPECT_EQ(buf[3], 0x4C); /* company_id LE */
    EXPECT_EQ(buf[4], 0x00);
    EXPECT_EQ(memcmp(buf + 5, data, sizeof(data)), 0);
    EXPECT_EQ(buf[7], 0xFF); /* company_id_mask LE */
    EXPECT_EQ(buf[8], 0xFF);
    EXPECT_EQ(memcmp(buf + 9, dataMask, sizeof(dataMask)), 0);
}

HWTEST_F(HciLeAdvFilterTest, BuildServiceData, TestSize.Level1)
{
    uint8_t data[] = {0x0D, 0x18, 0x01};
    uint8_t mask[] = {0xFF, 0xFF, 0xFF};
    uint8_t buf[16] = {};
    uint8_t len = HciLeAdvFilterBuildServiceData(
        buf, sizeof(buf), LE_ADV_FILTER_ACTION_ADD, 4, data, sizeof(data), mask, sizeof(mask));
    EXPECT_EQ(len, 3 + sizeof(data) + sizeof(mask));
    EXPECT_EQ(buf[0], LE_ADV_FILTER_SUBCODE_SERVICE_DATA);
    EXPECT_EQ(memcmp(buf + 3, data, sizeof(data)), 0);
    EXPECT_EQ(memcmp(buf + 3 + sizeof(data), mask, sizeof(mask)), 0);
}

HWTEST_F(HciLeAdvFilterTest, ParseExtendedFeatures, TestSize.Level1)
{
    /* status + subcode + features(LE) */
    uint8_t param[] = {0x00, LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES, 0x03, 0x00};
    bool tds = false;
    bool adType = false;
    EXPECT_TRUE(HciLeAdvFilterParseExtendedFeatures(param, sizeof(param), &tds, &adType));
    EXPECT_TRUE(tds);
    EXPECT_TRUE(adType);
    EXPECT_EQ(HciLeAdvFilterParseSubcode(param, sizeof(param)), LE_ADV_FILTER_SUBCODE_READ_EXT_FEATURES);
}

HWTEST_F(HciLeAdvFilterTest, ParseTrackingEvent_FoundWithInfo, TestSize.Level1)
{
    uint8_t addr[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    uint8_t adv[] = {0x02, 0x01, 0x06};
    uint8_t scan[] = {0x03, 0x03, 0x18, 0x18};
    std::vector<uint8_t> payload;
    payload.push_back(5);                      /* filter_index */
    payload.push_back(0);                      /* advertiser_state: found */
    payload.push_back(0);                      /* advertiser_info_present */
    payload.insert(payload.end(), addr, addr + sizeof(addr));
    payload.push_back(0x00);                   /* advertiser_address_type */
    payload.push_back(0xC3);                   /* tx_power */
    payload.push_back(static_cast<uint8_t>(-45)); /* rssi */
    payload.push_back(0x34);                   /* timestamp LE low */
    payload.push_back(0x12);                   /* timestamp LE high */
    payload.push_back(static_cast<uint8_t>(sizeof(adv)));
    payload.insert(payload.end(), adv, adv + sizeof(adv));
    payload.push_back(static_cast<uint8_t>(sizeof(scan)));
    payload.insert(payload.end(), scan, scan + sizeof(scan));

    HciLeAdvFilterTrackEvent ev = {};
    EXPECT_TRUE(HciLeAdvFilterParseTrackingEvent(
        payload.data(), static_cast<uint8_t>(payload.size()), &ev));
    EXPECT_EQ(ev.filterIndex, 5);
    EXPECT_EQ(ev.advertiserState, 0);
    EXPECT_EQ(ev.advertiserInfoPresent, 0);
    EXPECT_EQ(memcmp(ev.address, addr, sizeof(addr)), 0);
    EXPECT_EQ(ev.addrType, 0);
    EXPECT_EQ(ev.txPower, 0xC3);
    EXPECT_EQ(ev.rssi, -45);
    EXPECT_EQ(ev.timeStamp, 0x1234);
    EXPECT_EQ(ev.advPktLen, sizeof(adv));
    EXPECT_NE(ev.advPktData, nullptr);
    EXPECT_EQ(memcmp(ev.advPktData, adv, sizeof(adv)), 0);
    EXPECT_EQ(ev.scanRspLen, sizeof(scan));
    EXPECT_NE(ev.scanRspData, nullptr);
    EXPECT_EQ(memcmp(ev.scanRspData, scan, sizeof(scan)), 0);
}

HWTEST_F(HciLeAdvFilterTest, ParseTrackingEvent_LostNoInfo, TestSize.Level1)
{
    uint8_t addr[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    std::vector<uint8_t> payload;
    payload.push_back(3);                      /* filter_index */
    payload.push_back(1);                      /* advertiser_state: lost */
    payload.push_back(1);                      /* advertiser_info_present: not present */
    payload.insert(payload.end(), addr, addr + sizeof(addr));
    payload.push_back(0x01);                   /* advertiser_address_type */

    HciLeAdvFilterTrackEvent ev = {};
    EXPECT_TRUE(HciLeAdvFilterParseTrackingEvent(
        payload.data(), static_cast<uint8_t>(payload.size()), &ev));
    EXPECT_EQ(ev.filterIndex, 3);
    EXPECT_EQ(ev.advertiserState, 1);
    EXPECT_EQ(ev.advertiserInfoPresent, 1);
    EXPECT_EQ(memcmp(ev.address, addr, sizeof(addr)), 0);
    EXPECT_EQ(ev.addrType, 0x01);
    EXPECT_EQ(ev.txPower, 0);
    EXPECT_EQ(ev.rssi, 0);
    EXPECT_EQ(ev.timeStamp, 0);
    EXPECT_EQ(ev.advPktLen, 0);
    EXPECT_EQ(ev.advPktData, nullptr);
    EXPECT_EQ(ev.scanRspLen, 0);
    EXPECT_EQ(ev.scanRspData, nullptr);
}

HWTEST_F(HciLeAdvFilterTest, ParseTrackingEvent_Malformed, TestSize.Level1)
{
    uint8_t payload[] = {5, 0, 0, 0, 0, 0, 0, 0, 0}; /* 9 bytes, min is 10 */
    HciLeAdvFilterTrackEvent ev = {};
    EXPECT_FALSE(HciLeAdvFilterParseTrackingEvent(payload, sizeof(payload), &ev));
}

/* Inner length field larger than the remaining outer buffer must be rejected:
 * adv data length byte claims more bytes than the payload carries. */
HWTEST_F(HciLeAdvFilterTest, ParseTrackingEvent_AdvLenExceedsPayload, TestSize.Level1)
{
    std::vector<uint8_t> payload;
    payload.push_back(5);                      /* filter_index */
    payload.push_back(0);                      /* advertiser_state: found */
    payload.push_back(0);                      /* advertiser_info_present: present */
    payload.insert(payload.end(), 6, 0xAA);    /* address */
    payload.push_back(0x00);                   /* advertiser_address_type */
    payload.push_back(0xC3);                   /* tx_power */
    payload.push_back(static_cast<uint8_t>(-45)); /* rssi */
    payload.push_back(0x34);                   /* timestamp LE low */
    payload.push_back(0x12);                   /* timestamp LE high */
    payload.push_back(0x20);                   /* adv_len: claims 32 bytes ... */
    payload.insert(payload.end(), 4, 0x5A);    /* ... but only 4 follow */

    HciLeAdvFilterTrackEvent ev = {};
    EXPECT_FALSE(HciLeAdvFilterParseTrackingEvent(
        payload.data(), static_cast<uint8_t>(payload.size()), &ev));
}

/* Same guard on the scan response section: a valid adv block followed by a
 * scan_rsp length byte that overruns the payload tail. */
HWTEST_F(HciLeAdvFilterTest, ParseTrackingEvent_ScanLenExceedsPayload, TestSize.Level1)
{
    std::vector<uint8_t> payload;
    payload.push_back(5);                      /* filter_index */
    payload.push_back(0);                      /* advertiser_state: found */
    payload.push_back(0);                      /* advertiser_info_present: present */
    payload.insert(payload.end(), 6, 0xAA);    /* address */
    payload.push_back(0x00);                   /* advertiser_address_type */
    payload.push_back(0xC3);                   /* tx_power */
    payload.push_back(static_cast<uint8_t>(-45)); /* rssi */
    payload.push_back(0x34);                   /* timestamp LE low */
    payload.push_back(0x12);                   /* timestamp LE high */
    payload.push_back(0x02);                   /* adv_len */
    payload.insert(payload.end(), 2, 0x5A);    /* adv data */
    payload.push_back(0x10);                   /* scan_rsp_len: claims 16 bytes ... */
    payload.insert(payload.end(), 3, 0xA5);    /* ... but only 3 follow */

    HciLeAdvFilterTrackEvent ev = {};
    EXPECT_FALSE(HciLeAdvFilterParseTrackingEvent(
        payload.data(), static_cast<uint8_t>(payload.size()), &ev));
}

}  // namespace
}  // namespace Bluetooth
}  // namespace OHOS
