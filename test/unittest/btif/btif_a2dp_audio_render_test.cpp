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
#include <memory>

#include "a2dp_audio_render_interface.h"

using namespace testing::ext;
using OHOS::bluetooth::IA2dpAudioRender;

extern "C" void A2dpAudioRenderSetInstance(std::shared_ptr<IA2dpAudioRender> instance);

namespace {
class FakeA2dpAudioRender : public IA2dpAudioRender {
public:
    bool CreateRender(int freq, int bits, int channels) override
    {
        (void)freq;
        (void)bits;
        (void)channels;
        return true;
    }
    bool StartRender() override { return true; }
    bool StopRender() override { return true; }
    bool PauseRender() override { return true; }
    bool ReleaseRender() override { return true; }
    bool WriteStream(uint8_t *buffer, size_t size) override
    {
        (void)buffer;
        (void)size;
        return true;
    }
};

class BtifA2dpAudioRenderTest : public testing::Test {
public:
    void TearDown() override { IA2dpAudioRender::SetInstance(nullptr); }
};
} // namespace

HWTEST_F(BtifA2dpAudioRenderTest, BtifA2dpAudioRender_GetInstanceInitiallyNull_00100, TestSize.Level1)
{
    EXPECT_EQ(IA2dpAudioRender::GetInstance(), nullptr);
}

HWTEST_F(BtifA2dpAudioRenderTest, BtifA2dpAudioRender_SetGetRoundTrip_00200, TestSize.Level1)
{
    std::shared_ptr<IA2dpAudioRender> first = std::make_shared<FakeA2dpAudioRender>();
    IA2dpAudioRender::SetInstance(first);
    EXPECT_EQ(IA2dpAudioRender::GetInstance(), first);

    std::shared_ptr<IA2dpAudioRender> second = std::make_shared<FakeA2dpAudioRender>();
    IA2dpAudioRender::SetInstance(second);
    EXPECT_EQ(IA2dpAudioRender::GetInstance(), second);
}

HWTEST_F(BtifA2dpAudioRenderTest, BtifA2dpAudioRender_ExternCInjectionEntry_00300, TestSize.Level1)
{
    std::shared_ptr<IA2dpAudioRender> render = std::make_shared<FakeA2dpAudioRender>();
    A2dpAudioRenderSetInstance(render);
    EXPECT_EQ(IA2dpAudioRender::GetInstance(), render);
}

HWTEST_F(BtifA2dpAudioRenderTest, BtifA2dpAudioRender_SetNullClears_00400, TestSize.Level1)
{
    IA2dpAudioRender::SetInstance(std::make_shared<FakeA2dpAudioRender>());
    ASSERT_NE(IA2dpAudioRender::GetInstance(), nullptr);

    IA2dpAudioRender::SetInstance(nullptr);
    EXPECT_EQ(IA2dpAudioRender::GetInstance(), nullptr);
}

HWTEST_F(BtifA2dpAudioRenderTest, BtifA2dpAudioRender_SharedOwnership_00500, TestSize.Level1)
{
    std::shared_ptr<IA2dpAudioRender> render = std::make_shared<FakeA2dpAudioRender>();
    IA2dpAudioRender::SetInstance(render);
    {
        std::shared_ptr<IA2dpAudioRender> observed = IA2dpAudioRender::GetInstance();
        ASSERT_EQ(observed, render);
        EXPECT_EQ(observed.use_count(), 3);
    }
    EXPECT_EQ(render.use_count(), 2);
}
