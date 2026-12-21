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

#include <cstddef>
#include <cstdint>

#include "btif/profiles/a2dp/av.h"

using namespace testing::ext;

namespace {
class BtifAvInterfaceTest : public testing::Test {};
} // namespace

HWTEST_F(BtifAvInterfaceTest, BtifAv_GetSourceInterfaceTable_00100, TestSize.Level1)
{
    const btav_source_interface_t *table = btif_av_get_source_interface();
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(table->size, sizeof(btav_source_interface_t));
    EXPECT_NE(table->init, nullptr);
    EXPECT_NE(table->connect, nullptr);
    EXPECT_NE(table->disconnect, nullptr);
    EXPECT_NE(table->set_silence_device, nullptr);
    EXPECT_NE(table->set_active_device, nullptr);
    EXPECT_NE(table->config_codec, nullptr);
    EXPECT_NE(table->cleanup, nullptr);
}

HWTEST_F(BtifAvInterfaceTest, BtifAv_GetSinkInterfaceTable_00200, TestSize.Level1)
{
    const btav_sink_interface_t *table = btif_av_get_sink_interface();
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(table->size, sizeof(btav_sink_interface_t));
    EXPECT_NE(table->init, nullptr);
    EXPECT_NE(table->connect, nullptr);
    EXPECT_NE(table->disconnect, nullptr);
    EXPECT_NE(table->set_audio_focus_state, nullptr);
    EXPECT_NE(table->set_audio_track_gain, nullptr);
    EXPECT_NE(table->set_active_device, nullptr);
}

HWTEST_F(BtifAvInterfaceTest, BtifAv_WriteFrameNotReady_00300, TestSize.Level1)
{
    uint8_t frame[] = {0x00};
    EXPECT_EQ(btif_av_write_frame(frame, sizeof(frame), 0), BT_STATUS_NOT_READY);
    EXPECT_EQ(btif_av_write_frame(nullptr, 0, 0), BT_STATUS_NOT_READY);
}

HWTEST_F(BtifAvInterfaceTest, BtifAv_WritePcmNotReady_00400, TestSize.Level1)
{
    uint8_t pcm[] = {0x00};
    EXPECT_EQ(btif_av_write_pcm(pcm, sizeof(pcm), 0), BT_STATUS_NOT_READY);
    EXPECT_EQ(btif_av_write_pcm(nullptr, 0, 0), BT_STATUS_NOT_READY);
}

HWTEST_F(BtifAvInterfaceTest, BtifAv_SetSinkCodecPrioritiesParamCheck_00500, TestSize.Level1)
{
    EXPECT_EQ(btif_av_set_sink_codec_priorities(nullptr, 0), BT_STATUS_PARM_INVALID);
    EXPECT_EQ(btif_av_set_sink_codec_priorities(nullptr, 1), BT_STATUS_PARM_INVALID);

    btav_a2dp_codec_config_t config = {};
    config.codec_type = BTAV_A2DP_CODEC_INDEX_SINK_SBC;
    config.codec_priority = BTAV_A2DP_CODEC_PRIORITY_DEFAULT;
    EXPECT_EQ(btif_av_set_sink_codec_priorities(&config, 1), BT_STATUS_SUCCESS);
}

HWTEST_F(BtifAvInterfaceTest, BtifAv_IsStreamingIdle_00600, TestSize.Level1)
{
    EXPECT_FALSE(BtifAvIsStreaming());
}

HWTEST_F(BtifAvInterfaceTest, BtifAv_GetDelayValueIdle_00700, TestSize.Level1)
{
    EXPECT_EQ(BtifAvGetDelayValue(), 0);
}
