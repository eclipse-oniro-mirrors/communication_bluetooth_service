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

#include "a2dp_stack_env.h"

#include "a2dp_def.h"
#include "a2dp_profile.h"
#include "a2dp_sink.h"
#include "a2dp_source.h"
#include "log.h"
#include <memory>

#include "timer.h"

namespace OHOS {
namespace bluetooth {
namespace {
std::mutex g_dispatcherMutex;
std::shared_ptr<utility::Dispatcher> g_dispatcher{};
bool g_srcDispatcherStarted = false;
bool g_snkDispatcherStarted = false;
} // namespace

A2dpStackInject &A2dpStackGetInject()
{
    static A2dpStackInject inject;
    return inject;
}

std::shared_ptr<utility::Dispatcher> A2dpStackGetDispatcher()
{
    std::lock_guard<std::mutex> lock(g_dispatcherMutex);
    return g_dispatcher;
}

void A2dpStackStartDispatcher(uint8_t role)
{
    std::lock_guard<std::mutex> lock(g_dispatcherMutex);
    if (role != A2DP_ROLE_SOURCE && role != A2DP_ROLE_SINK) {
        return;
    }
    bool &started = (role == A2DP_ROLE_SOURCE) ? g_srcDispatcherStarted : g_snkDispatcherStarted;
    if (started) {
        return;
    }
    if (g_dispatcher == nullptr) {
        g_dispatcher = std::make_shared<utility::Dispatcher>("a2dp-gavdp");
        g_dispatcher->Initialize();
        utility::InitializeTimerManager();
        LOG_INFO("[gavdp] dispatcher started");
    }
    started = true;
}

void A2dpStackStopDispatcher(uint8_t role)
{
    std::lock_guard<std::mutex> lock(g_dispatcherMutex);
    if (role != A2DP_ROLE_SOURCE && role != A2DP_ROLE_SINK) {
        return;
    }
    bool &started = (role == A2DP_ROLE_SOURCE) ? g_srcDispatcherStarted : g_snkDispatcherStarted;
    if (!started) {
        return;
    }
    started = false;
    if (g_srcDispatcherStarted || g_snkDispatcherStarted) {
        return;
    }
    if (g_dispatcher != nullptr) {
        g_dispatcher->Uninitialize();
        g_dispatcher = nullptr;
        LOG_INFO("[gavdp] dispatcher stopped");
    }
}

A2dpProfile *GetProfileInstance(uint8_t role)
{
    if (role == A2DP_ROLE_SOURCE) {
        return A2dpSrcProfile::GetInstance();
    }
    if (role == A2DP_ROLE_SINK) {
        return A2dpSnkProfile::GetInstance();
    }
    return nullptr;
}
} // namespace bluetooth
} // namespace OHOS
