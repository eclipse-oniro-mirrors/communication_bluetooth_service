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
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "hfp_hf_profile.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpHfProfileTest : public testing::Test {
public:
    HfpHfProfileTest() = default;
    ~HfpHfProfileTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpHfProfile001
 * @tc.name: ConstructorAndGetters
 * @tc.desc: Construct profile and verify getters.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_ConstructorAndGetters, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_ConstructorAndGetters start";

    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.GetProto(), BtProfileProto::HFP);
    EXPECT_EQ(profile.GetAddress(), "00:11:22:33:44:55");
    EXPECT_EQ(profile.GetRemoteFeatures(), 0U);
    EXPECT_EQ(profile.GetRemoteChldFeatures(), 0U);

    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_ConstructorAndGetters end";
}

/*
 * @tc.number: HfpHfProfile002
 * @tc.name: InitDoesNotCrash
 * @tc.desc: Init sets remote addresses and command processor without crash.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_InitDoesNotCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_InitDoesNotCrash start";

    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.Init();

    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_InitDoesNotCrash end";
}

/*
 * @tc.number: HfpHfProfile003
 * @tc.name: EstablishAudioConnectionNoCrash
 * @tc.desc: EstablishAudioConnection does not crash.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_EstablishAudioConnection_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_EstablishAudioConnection_NoCrash start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.EstablishAudioConnection();
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_EstablishAudioConnection_NoCrash end";
}

/*
 * @tc.number: HfpHfProfile004
 * @tc.name: ReleaseAudioConnectionNoCrash
 * @tc.desc: ReleaseAudioConnection does not crash.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_ReleaseAudioConnection_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_ReleaseAudioConnection_NoCrash start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ReleaseAudioConnection();
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_ReleaseAudioConnection_NoCrash end";
}

/*
 * @tc.number: HfpHfProfile005
 * @tc.name: AcceptAudioConnectionNoCrash
 * @tc.desc: AcceptAudioConnection does not crash.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_AcceptAudioConnection_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_AcceptAudioConnection_NoCrash start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.AcceptAudioConnection();
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_AcceptAudioConnection_NoCrash end";
}

/*
 * @tc.number: HfpHfProfile006
 * @tc.name: RejectAudioConnectionNoCrash
 * @tc.desc: RejectAudioConnection does not crash.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_RejectAudioConnection_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_RejectAudioConnection_NoCrash start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.RejectAudioConnection();
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_RejectAudioConnection_NoCrash end";
}

/*
 * @tc.number: HfpHfProfile007
 * @tc.name: QueryCurrentCallsNotConnected
 * @tc.desc: QueryCurrentCalls returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_QueryCurrentCalls_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_QueryCurrentCalls_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.QueryCurrentCalls(), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_QueryCurrentCalls_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile008
 * @tc.name: QueryOperatorNameNotConnected
 * @tc.desc: QueryOperatorName returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_QueryOperatorName_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_QueryOperatorName_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.QueryOperatorName(true), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_QueryOperatorName_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile009
 * @tc.name: QuerySubscriberInfoNotConnected
 * @tc.desc: QuerySubscriberInfo returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_QuerySubscriberInfo_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_QuerySubscriberInfo_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.QuerySubscriberInfo(), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_QuerySubscriberInfo_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile010
 * @tc.name: SendDtmfNotConnected
 * @tc.desc: SendDtmf returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_SendDtmf_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendDtmf_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.SendDtmf('1'), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendDtmf_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile011
 * @tc.name: SetHfVolumeNotConnected
 * @tc.desc: SetHfVolume returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_SetHfVolume_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SetHfVolume_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.SetHfVolume(5, 0), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SetHfVolume_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile012
 * @tc.name: SetHfVolumeInvalidType
 * @tc.desc: SetHfVolume with invalid type does not crash.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_SetHfVolume_InvalidType, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SetHfVolume_InvalidType start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.SetHfVolume(5, 99);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SetHfVolume_InvalidType end";
}

/*
 * @tc.number: HfpHfProfile013
 * @tc.name: OpenVoiceRecognitionNotConnected
 * @tc.desc: OpenVoiceRecognition returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_OpenVoiceRecognition_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_OpenVoiceRecognition_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.OpenVoiceRecognition(), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_OpenVoiceRecognition_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile014
 * @tc.name: CloseVoiceRecognitionNotConnected
 * @tc.desc: CloseVoiceRecognition returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_CloseVoiceRecognition_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_CloseVoiceRecognition_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.CloseVoiceRecognition(), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_CloseVoiceRecognition_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile015
 * @tc.name: DialOutCallNotConnected
 * @tc.desc: DialOutCall returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_DialOutCall_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_DialOutCall_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.DialOutCall("1234567890"), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_DialOutCall_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile016
 * @tc.name: DialOutCallEmptyNumber
 * @tc.desc: DialOutCall with empty number does not crash.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_DialOutCall_EmptyNumber, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_DialOutCall_EmptyNumber start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.DialOutCall("");
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_DialOutCall_EmptyNumber end";
}

/*
 * @tc.number: HfpHfProfile017
 * @tc.name: DialMemoryNotConnected
 * @tc.desc: DialMemory returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_DialMemory_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_DialMemory_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.DialMemory(1), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_DialMemory_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile018
 * @tc.name: SendVoiceTagNotConnected
 * @tc.desc: SendVoiceTag returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_SendVoiceTag_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendVoiceTag_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.SendVoiceTag(1), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendVoiceTag_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile019
 * @tc.name: SendKeyPressedNotConnected
 * @tc.desc: SendKeyPressed returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_SendKeyPressed_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendKeyPressed_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.SendKeyPressed(), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendKeyPressed_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile020
 * @tc.name: SendAtaNotConnected
 * @tc.desc: SendAta returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_SendAta_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendAta_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.SendAta(), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendAta_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile021
 * @tc.name: SendChldNotConnected
 * @tc.desc: SendChld returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_SendChld_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendChld_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.SendChld(0), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendChld_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile022
 * @tc.name: SendChupNotConnected
 * @tc.desc: SendChup returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_SendChup_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendChup_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.SendChup(), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendChup_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile023
 * @tc.name: SendBtrhNotConnected
 * @tc.desc: SendBtrh returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_SendBtrh_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendBtrh_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.SendBtrh(0), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendBtrh_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile024
 * @tc.name: SendBccNotConnected
 * @tc.desc: SendBcc returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_SendBcc_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendBcc_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.SendBcc(), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SendBcc_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile025
 * @tc.name: CallLastDialedNumberNotConnected
 * @tc.desc: CallLastDialedNumber returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_CallLastDialedNumber_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_CallLastDialedNumber_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.CallLastDialedNumber(), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_CallLastDialedNumber_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile026
 * @tc.name: CloseRemoteNrecNotConnected
 * @tc.desc: CloseRemoteNrec returns false when SLC not connected.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_CloseRemoteNrec_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_CloseRemoteNrec_NotConnected start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.CloseRemoteNrec(), false);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_CloseRemoteNrec_NotConnected end";
}

/*
 * @tc.number: HfpHfProfile027
 * @tc.name: ReportBatteryLevelNoCrash
 * @tc.desc: ReportBatteryLevel does not crash.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_ReportBatteryLevel_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_ReportBatteryLevel_NoCrash start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ReportBatteryLevel(0);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_ReportBatteryLevel_NoCrash end";
}

/*
 * @tc.number: HfpHfProfile028
 * @tc.name: ReportDriverSafetyNoCrash
 * @tc.desc: ReportDriverSafety does not crash.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_ReportDriverSafety_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_ReportDriverSafety_NoCrash start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ReportDriverSafety(0);
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_ReportDriverSafety_NoCrash end";
}

/*
 * @tc.number: HfpHfProfile029
 * @tc.name: SetupCodecConnectionNoCrash
 * @tc.desc: SetupCodecConnection does not crash.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_SetupCodecConnection_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SetupCodecConnection_NoCrash start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.SetupCodecConnection();
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_SetupCodecConnection_NoCrash end";
}

/*
 * @tc.number: HfpHfProfile030
 * @tc.name: ProcessSlcEstablishedNoCrash
 * @tc.desc: ProcessSlcEstablished does not crash.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_ProcessSlcEstablished_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_ProcessSlcEstablished_NoCrash start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ProcessSlcEstablished();
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_ProcessSlcEstablished_NoCrash end";
}

/*
 * @tc.number: HfpHfProfile031
 * @tc.name: ProcessAudioConnectRequestNoCrash
 * @tc.desc: ProcessAudioConnectRequest does not crash.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_ProcessAudioConnectRequest_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_ProcessAudioConnectRequest_NoCrash start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ProcessAudioConnectRequest();
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_ProcessAudioConnectRequest_NoCrash end";
}

/*
 * @tc.number: HfpHfProfile032
 * @tc.name: RestorCodecSetupRoleNoCrash
 * @tc.desc: RestorCodecSetupRole does not crash.
 */
HWTEST_F(HfpHfProfileTest, HfpHfProfile_UnitTest_RestorCodecSetupRole_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_RestorCodecSetupRole_NoCrash start";
    HfpHfProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.RestoreCodecSetupRole();
    GTEST_LOG_(INFO) << "HfpHfProfile_UnitTest_RestorCodecSetupRole_NoCrash end";
}

}  // namespace bluetooth
}  // namespace OHOS
