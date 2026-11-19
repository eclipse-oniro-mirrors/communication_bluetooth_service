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
#include "hfp_ag_profile.h"

using namespace testing;
using namespace testing::ext;

namespace OHOS {
namespace bluetooth {

class HfpAgProfileTest : public testing::Test {
public:
    HfpAgProfileTest() = default;
    ~HfpAgProfileTest() override = default;

    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp() override {}
    void TearDown() override {}
};

/*
 * @tc.number: HfpAgProfile001
 * @tc.name: ConstructorAndGetters
 * @tc.desc: Construct profile and verify getters.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_ConstructorAndGetters, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ConstructorAndGetters start";

    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.GetProto(), BtProfileProto::HFP);
    EXPECT_EQ(profile.GetAddress(), "00:11:22:33:44:55");

    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ConstructorAndGetters end";
}

/*
 * @tc.number: HfpAgProfile002
 * @tc.name: InitDoesNotCrash
 * @tc.desc: Init sets remote addresses without crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_InitDoesNotCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_InitDoesNotCrash start";

    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.Init();

    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_InitDoesNotCrash end";
}

/*
 * @tc.number: HfpAgProfile003
 * @tc.name: GetCurrCodecDefault
 * @tc.desc: Default codec is CVSD (returns 1).
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_GetCurrCodecDefault, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_GetCurrCodecDefault start";

    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.GetCurrCodec(), 1);

    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_GetCurrCodecDefault end";
}

/*
 * @tc.number: HfpAgProfile004
 * @tc.name: IsVoiceRecognitionSupportedDefault
 * @tc.desc: Default remote features do not support voice recognition.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_IsVoiceRecognitionSupportedDefault, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_IsVoiceRecognitionSupportedDefault start";

    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.IsVoiceRecognitionSupported(), HFP_AG_FAILURE);

    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_IsVoiceRecognitionSupportedDefault end";
}

/*
 * @tc.number: HfpAgProfile005
 * @tc.name: StartMockDoesNotCrash
 * @tc.desc: startMock updates internal mock state without crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_StartMockDoesNotCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_StartMockDoesNotCrash start";

    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.StartMock(1);
    profile.StartMock(0);

    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_StartMockDoesNotCrash end";
}

/*
 * @tc.number: HfpAgProfile006
 * @tc.name: SetAndGetActiveDevice
 * @tc.desc: Static active device can be set and retrieved.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_SetAndGetActiveDevice, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetAndGetActiveDevice start";

    HfpAgProfile::SetActiveDevice("AA:BB:CC:DD:EE:FF");
    EXPECT_EQ(HfpAgProfile::GetActiveDevice(), "AA:BB:CC:DD:EE:FF");

    HfpAgProfile::SetActiveDevice("00:11:22:33:44:55");
    EXPECT_EQ(HfpAgProfile::GetActiveDevice(), "00:11:22:33:44:55");

    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetAndGetActiveDevice end";
}

/*
 * @tc.number: HfpAgProfile007
 * @tc.name: EstablishAudioConnectionNoCrash
 * @tc.desc: EstablishAudioConnection does not crash even if underlying returns error.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_EstablishAudioConnection_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_EstablishAudioConnection_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.EstablishAudioConnection();
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_EstablishAudioConnection_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile008
 * @tc.name: ReleaseAudioConnectionNoCrash
 * @tc.desc: ReleaseAudioConnection does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_ReleaseAudioConnection_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReleaseAudioConnection_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ReleaseAudioConnection();
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReleaseAudioConnection_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile009
 * @tc.name: ActivateVoiceRecognitionNotConnected
 * @tc.desc: ActivateVoiceRecognition returns failure when SLC not connected.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_ActivateVoiceRecognition_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ActivateVoiceRecognition_NotConnected start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.ActivateVoiceRecognition(), HFP_AG_FAILURE);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ActivateVoiceRecognition_NotConnected end";
}

/*
 * @tc.number: HfpAgProfile010
 * @tc.name: DeactivateVoiceRecognitionNotConnected
 * @tc.desc: DeactivateVoiceRecognition returns failure when SLC not connected.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_DeactivateVoiceRecognition_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_DeactivateVoiceRecognition_NotConnected start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.DeactivateVoiceRecognition(), HFP_AG_FAILURE);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_DeactivateVoiceRecognition_NotConnected end";
}

/*
 * @tc.number: HfpAgProfile011
 * @tc.name: SetMicrophoneGainNotConnected
 * @tc.desc: SetMicrophoneGain returns failure when SLC not connected.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_SetMicrophoneGain_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetMicrophoneGain_NotConnected start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.SetMicrophoneGain(5), HFP_AG_FAILURE);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetMicrophoneGain_NotConnected end";
}

/*
 * @tc.number: HfpAgProfile012
 * @tc.name: SetSpeakerVolumeNotConnected
 * @tc.desc: SetSpeakerVolume returns failure when SLC not connected.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_SetSpeakerVolume_NotConnected, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetSpeakerVolume_NotConnected start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    EXPECT_EQ(profile.SetSpeakerVolume(5), HFP_AG_FAILURE);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetSpeakerVolume_NotConnected end";
}

/*
 * @tc.number: HfpAgProfile013
 * @tc.name: SetMicrophoneGainClamped
 * @tc.desc: SetMicrophoneGain with high value does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_SetMicrophoneGain_Clamped, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetMicrophoneGain_Clamped start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.SetMicrophoneGain(20);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetMicrophoneGain_Clamped end";
}

/*
 * @tc.number: HfpAgProfile014
 * @tc.name: SetSpeakerVolumeClamped
 * @tc.desc: SetSpeakerVolume with high value does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_SetSpeakerVolume_Clamped, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetSpeakerVolume_Clamped start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.SetSpeakerVolume(20);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetSpeakerVolume_Clamped end";
}

/*
 * @tc.number: HfpAgProfile015
 * @tc.name: SetMicrophoneGainNegative
 * @tc.desc: SetMicrophoneGain with negative value does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_SetMicrophoneGain_Negative, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetMicrophoneGain_Negative start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.SetMicrophoneGain(-5);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetMicrophoneGain_Negative end";
}

/*
 * @tc.number: HfpAgProfile016
 * @tc.name: SetInbandRingToneNoCrash
 * @tc.desc: SetInbandRingTone does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_SetInbandRingTone_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetInbandRingTone_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.SetInbandRingTone(1);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SetInbandRingTone_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile017
 * @tc.name: SendResultCodeNoCrash
 * @tc.desc: SendResultCode does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_SendResultCode_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SendResultCode_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.SendResultCode(0);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_SendResultCode_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile018
 * @tc.name: ReportCallStatusNoCrash
 * @tc.desc: ReportCallStatus does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_ReportCallStatus_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportCallStatus_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ReportCallStatus(0);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportCallStatus_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile019
 * @tc.name: ReportCallsetupStatusNoCrash
 * @tc.desc: ReportCallsetupStatus does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_ReportCallsetupStatus_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportCallsetupStatus_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ReportCallsetupStatus(0);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportCallsetupStatus_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile020
 * @tc.name: ReportCallheldStatusNoCrash
 * @tc.desc: ReportCallheldStatus does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_ReportCallheldStatus_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportCallheldStatus_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ReportCallheldStatus(0);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportCallheldStatus_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile021
 * @tc.name: ReportBatteryLevelNoCrash
 * @tc.desc: ReportBatteryLevel does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_ReportBatteryLevel_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportBatteryLevel_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ReportBatteryLevel(0);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportBatteryLevel_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile022
 * @tc.name: ReportSignalStrengthNoCrash
 * @tc.desc: ReportSignalStrength does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_ReportSignalStrength_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportSignalStrength_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ReportSignalStrength(0);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportSignalStrength_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile023
 * @tc.name: ReportRoamingStateNoCrash
 * @tc.desc: ReportRoamingState does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_ReportRoamingState_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportRoamingState_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ReportRoamingState(0);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportRoamingState_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile024
 * @tc.name: ReportRegistrationStatusNoCrash
 * @tc.desc: ReportRegistrationStatus does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_ReportRegistrationStatus_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportRegistrationStatus_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ReportRegistrationStatus(0);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ReportRegistrationStatus_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile025
 * @tc.name: ProcessBiaNoCrash
 * @tc.desc: ProcessBia does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_ProcessBia_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ProcessBia_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ProcessBia(true, true, true, true);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ProcessBia_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile026
 * @tc.name: RemoveStateMachineNoCrash
 * @tc.desc: RemoveStateMachine does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_RemoveStateMachine_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_RemoveStateMachine_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.RemoveStateMachine();
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_RemoveStateMachine_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile027
 * @tc.name: ResponesOKNoCrash
 * @tc.desc: ResponesOK does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_ResponesOK_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ResponesOK_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    profile.ResponesOK();
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_ResponesOK_NoCrash end";
}

/*
 * @tc.number: HfpAgProfile028
 * @tc.name: IsAudioConnectedStatic
 * @tc.desc: Static IsAudioConnected can be called without crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_IsAudioConnectedStatic, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_IsAudioConnectedStatic start";
    bool ret = HfpAgProfile::IsAudioConnected("00:11:22:33:44:55");
    EXPECT_EQ(ret, false);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_IsAudioConnectedStatic end";
}

/*
 * @tc.number: HfpAgProfile029
 * @tc.name: PhoneStateChangeNoCrash
 * @tc.desc: PhoneStateChange with constructed state does not crash.
 */
HWTEST_F(HfpAgProfileTest, HfpAgProfile_UnitTest_PhoneStateChange_NoCrash, TestSize.Level1)
{
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_PhoneStateChange_NoCrash start";
    HfpAgProfile profile("00:11:22:33:44:55", BtProfileProto::HFP);
    HfpAgPhoneState phoneState;
    phoneState.activeNum = 0;
    phoneState.heldNum = 0;
    phoneState.callState = 0;
    phoneState.number = "";
    phoneState.type = 0;
    phoneState.name = "";
    profile.PhoneStateChange(phoneState);
    GTEST_LOG_(INFO) << "HfpAgProfile_UnitTest_PhoneStateChange_NoCrash end";
}

}  // namespace bluetooth
}  // namespace OHOS
