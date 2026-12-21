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

// W31 回归：断连不得取消在途签名请求，迟到完成事件应归属旧请求而非新连接请求。
// 与 gap_le_sec.c 按 BT_STACK_TEST island 模式编入测试二进制，不依赖 SMP/HCI。

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>

#include "btm.h"
#include "btstack.h"
#include "gap/gap_internal.h"
#include "securec.h"
#include "smp/smp.h"

using namespace testing::ext;

namespace OHOS {
namespace Bluetooth {
namespace {

constexpr uint16_t OLD_HANDLE = 0x0040;
constexpr uint16_t NEW_HANDLE = 0x0041;
constexpr uint32_t SIGN_COUNTER = 3;
constexpr uint8_t OLD_ADDR_BYTES[BT_ADDRESS_SIZE] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};

constexpr uint8_t OLD_SIGNATURE[GAP_SIGNATURE_SIZE] = {
    0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xAB, 0xAC,
};
constexpr uint8_t NEW_SIGNATURE[GAP_SIGNATURE_SIZE] = {
    0xB1, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xBB, 0xBC,
};

struct SignCallbackRecord {
    uint32_t calls;
    GAP_SignatureResult result;
    uint8_t signature[GAP_SIGNATURE_SIZE];
};

SignCallbackRecord MakeEmptyRecord()
{
    SignCallbackRecord record = {};
    record.result = GAP_SIGNATURE_ERR_EXECUTION;
    return record;
}

void OnGenerationResult(GAP_SignatureResult result, uint8_t signature[GAP_SIGNATURE_SIZE], void *context)
{
    auto *record = static_cast<SignCallbackRecord *>(context);
    if (record == nullptr) {
        return;
    }
    record->calls++;
    record->result = result;
    if (signature != nullptr) {
        (void)memcpy_s(record->signature, sizeof(record->signature), signature, GAP_SIGNATURE_SIZE);
    }
}

LeDeviceInfo MakeDeviceInfo(uint16_t handle)
{
    LeDeviceInfo deviceInfo = {};
    deviceInfo.handle = handle;
    deviceInfo.addr.type = BT_PUBLIC_DEVICE_ADDRESS;
    (void)memcpy_s(deviceInfo.addr.addr, BT_ADDRESS_SIZE, OLD_ADDR_BYTES, BT_ADDRESS_SIZE);
    return deviceInfo;
}

class GapLeSignatureDisconnectTest : public testing::Test {
public:
    static void SetUpTestCase(void);
    static void TearDownTestCase(void);
    void SetUp() override;
    void TearDown() override;
};

void GapLeSignatureDisconnectTest::SetUpTestCase(void)
{
    ASSERT_EQ(BTM_Initialize(), BT_SUCCESS);
}

void GapLeSignatureDisconnectTest::TearDownTestCase(void)
{
    EXPECT_EQ(BTM_Close(), BT_SUCCESS);
}

void GapLeSignatureDisconnectTest::SetUp()
{
    GapLeSignatureClearPendingForTest();
}

void GapLeSignatureDisconnectTest::TearDown()
{
    GapLeSignatureClearPendingForTest();
}

// 旧连接在途请求断连后保留，迟到完成事件归属旧请求。
HWTEST_F(GapLeSignatureDisconnectTest,
    DisconnectSkipsProcessingRequestAndLateCompletionBindsToOld_00100, TestSize.Level1)
{
    SignCallbackRecord oldRecord = MakeEmptyRecord();
    SignCallbackRecord newRecord = MakeEmptyRecord();
    LeDeviceInfo oldDevice = MakeDeviceInfo(OLD_HANDLE);

    ASSERT_TRUE(GapLeSignatureAddGenerationRequestForTest(
        OLD_HANDLE, SIGN_COUNTER, true, OnGenerationResult, &oldRecord));
    ASSERT_EQ(GapLeSignaturePendingCountForTest(), 1u);

    GapLeSecurityDisconnectCleanup(&oldDevice);
    EXPECT_EQ(oldRecord.calls, 0u);
    EXPECT_EQ(GapLeSignaturePendingCountForTest(), 1u);

    ASSERT_TRUE(GapLeSignatureAddGenerationRequestForTest(
        NEW_HANDLE, SIGN_COUNTER, true, OnGenerationResult, &newRecord));
    ASSERT_EQ(GapLeSignaturePendingCountForTest(), 2u);

    GapLeGenerateSignatureResult(SMP_GENERATE_SIGN_STATUS_SUCCESS, OLD_SIGNATURE);
    EXPECT_EQ(oldRecord.calls, 1u);
    EXPECT_EQ(oldRecord.result, GAP_SIGNATURE_OK);
    EXPECT_EQ(memcmp(oldRecord.signature, OLD_SIGNATURE, GAP_SIGNATURE_SIZE), 0);
    EXPECT_EQ(newRecord.calls, 0u);
    EXPECT_EQ(GapLeSignaturePendingCountForTest(), 1u);

    GapLeGenerateSignatureResult(SMP_GENERATE_SIGN_STATUS_SUCCESS, NEW_SIGNATURE);
    EXPECT_EQ(newRecord.calls, 1u);
    EXPECT_EQ(newRecord.result, GAP_SIGNATURE_OK);
    EXPECT_EQ(memcmp(newRecord.signature, NEW_SIGNATURE, GAP_SIGNATURE_SIZE), 0);
    EXPECT_EQ(GapLeSignaturePendingCountForTest(), 0u);
}

// 断连仍失败同 handle 的排队请求，且不影响其他 handle。
HWTEST_F(GapLeSignatureDisconnectTest, DisconnectFailsOnlyQueuedRequestOfSameHandle_00200, TestSize.Level1)
{
    SignCallbackRecord oldRecord = MakeEmptyRecord();
    SignCallbackRecord otherRecord = MakeEmptyRecord();
    LeDeviceInfo oldDevice = MakeDeviceInfo(OLD_HANDLE);

    ASSERT_TRUE(GapLeSignatureAddGenerationRequestForTest(
        OLD_HANDLE, SIGN_COUNTER, false, OnGenerationResult, &oldRecord));
    ASSERT_TRUE(GapLeSignatureAddGenerationRequestForTest(
        NEW_HANDLE, SIGN_COUNTER, false, OnGenerationResult, &otherRecord));
    ASSERT_EQ(GapLeSignaturePendingCountForTest(), 2u);

    GapLeSecurityDisconnectCleanup(&oldDevice);
    EXPECT_EQ(oldRecord.calls, 1u);
    EXPECT_EQ(oldRecord.result, GAP_SIGNATURE_ERR_EXECUTION);
    EXPECT_EQ(otherRecord.calls, 0u);
    EXPECT_EQ(GapLeSignaturePendingCountForTest(), 1u);

    GapLeSignatureClearPendingForTest();
    EXPECT_EQ(GapLeSignaturePendingCountForTest(), 0u);
}

} // namespace
} // namespace Bluetooth
} // namespace OHOS
