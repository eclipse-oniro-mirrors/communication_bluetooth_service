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

#include "a2dp_stack_interface.h"

extern "C" uint16_t AvdtGetPeerMediaMtu(uint16_t streamHandle);

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>

#include "audio_hal_interface/a2dp_audio_hdi_client.h"
#include "a2dp_avdtp.h"
#include "a2dp_profile.h"
#include "a2dp_profile_peer.h"
#include "a2dp_stack_env.h"
#include "a2dp_state_machine.h"
#include "btm.h"
#include "codec/a2dp_codec_constant.h"
#include "log.h"
#include "log_util.h"
#include "packet.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {
namespace {
constexpr int A2DP_STACK_OK = 0;
constexpr int A2DP_STACK_FAIL = -1;
constexpr uint8_t HCI_STATUS_SUCCESS = 0x00;
constexpr uint32_t CODEC_INFO_LOG_BYTES = 4;
constexpr uint32_t CODEC_INFO_LOG_B0 = 0;
constexpr uint32_t CODEC_INFO_LOG_B1 = 1;
constexpr uint32_t CODEC_INFO_LOG_B2 = 2;
constexpr uint32_t CODEC_INFO_LOG_B3 = 3;
static_assert(CODEC_INFO_LOG_B3 < CODEC_INFO_LOG_BYTES, "codec info log byte offsets out of range");

constexpr auto ROLE_SWITCH_WAIT_TIMEOUT = std::chrono::milliseconds(1500);

std::mutex g_roleSwitchLock;
std::condition_variable g_roleSwitchCv;
BtAddr g_roleSwitchPeer = {};
bool g_roleSwitchPending = false;
uint8_t g_roleSwitchStatus = HCI_STATUS_SUCCESS;
std::once_flag g_roleSwitchCallbackOnce;
BtmAclCallbacks g_roleAclCallbacks = {};

A2dpHalAddr ToHalAddr(const BtAddr &addr)
{
    A2dpHalAddr halAddr {};
    halAddr.type = addr.type;
    if (memcpy_s(halAddr.addr, sizeof(halAddr.addr), addr.addr, sizeof(addr.addr)) != EOK) {
        LOG_ERROR("[gavdp] %{public}s memcpy_s failed", __func__);
    }
    return halAddr;
}

void OnAclRoleChange(uint8_t status, const BtAddr *addr, uint8_t newRole, void *context)
{
    (void)newRole;
    (void)context;
    if (addr == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_roleSwitchLock);
    if (!g_roleSwitchPending || std::memcmp(addr->addr, g_roleSwitchPeer.addr, sizeof(addr->addr)) != 0) {
        return;
    }
    g_roleSwitchStatus = status;
    g_roleSwitchPending = false;
    g_roleSwitchCv.notify_all();
}

inline bool IsProfileReady()
{
    A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SOURCE);
    return profile != nullptr && profile->GetProfileEnable();
}

int PostControlTask(const std::function<void()> &task)
{
    auto dispatcher = A2dpStackGetDispatcher();
    if (dispatcher == nullptr) {
        LOG_ERROR("[gavdp] dispatcher is not ready");
        return A2DP_STACK_FAIL;
    }
    dispatcher->PostTask(task);
    return A2DP_STACK_OK;
}
} // namespace

bool A2dpStackEnsureMasterRole(const BtAddr &addr)
{
    std::call_once(g_roleSwitchCallbackOnce, []() {
        g_roleAclCallbacks.roleChange = OnAclRoleChange;
        (void)BTM_RegisterAclCallbacks(&g_roleAclCallbacks, nullptr);
    });

    uint8_t currentRole = BTM_ROLE_MASTER;
    if (BTM_GetRole(&addr, &currentRole) != BT_SUCCESS) {
        LOG_INFO("[gavdp] %{public}s: no acl link for peer", __func__);
        return false;
    }
    LOG_INFO("[gavdp] %{public}s: current role=%{public}u", __func__, currentRole);
    if (currentRole == BTM_ROLE_MASTER) {
        LOG_INFO("[gavdp] %{public}s: already central, skip", __func__);
        return true;
    }

    {
        std::lock_guard<std::mutex> lock(g_roleSwitchLock);
        g_roleSwitchPeer = addr;
        g_roleSwitchPending = true;
        g_roleSwitchStatus = HCI_STATUS_SUCCESS;
    }

    if (BTM_SwitchRole(&addr, BTM_ROLE_MASTER) != BT_SUCCESS) {
        std::lock_guard<std::mutex> lock(g_roleSwitchLock);
        g_roleSwitchPending = false;

        LOG_WARN("[gavdp] %{public}s: role switch rejected, keep current role", __func__);
        return false;
    }

    std::unique_lock<std::mutex> lock(g_roleSwitchLock);
    bool finished = g_roleSwitchCv.wait_for(lock, ROLE_SWITCH_WAIT_TIMEOUT,
        []() { return !g_roleSwitchPending; });
    if (!finished) {
        g_roleSwitchPending = false;
        LOG_WARN("[gavdp] %{public}s: role switch timeout, keep current role", __func__);
        return false;
    }
    LOG_INFO("[gavdp] %{public}s: role switch result=%{public}u", __func__, g_roleSwitchStatus);
    return g_roleSwitchStatus == HCI_STATUS_SUCCESS;
}

int A2dpStackSrcInit(int maxConnectedDevices)
{
    LOG_INFO("[gavdp] %{public}s maxConnectedDevices(%{public}d)", __func__, maxConnectedDevices);
    A2dpStackStartDispatcher(A2DP_ROLE_SOURCE);
    A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SOURCE);
    if (profile == nullptr) {
        LOG_ERROR("[gavdp] %{public}s no source profile", __func__);
        A2dpStackStopDispatcher(A2DP_ROLE_SOURCE);
        return A2DP_STACK_FAIL;
    }
    profile->SetMaxConnectedDevices(maxConnectedDevices);
    profile->Enable();
    return A2DP_STACK_OK;
}

void A2dpStackSrcCleanup()
{
    LOG_INFO("[gavdp] %{public}s", __func__);
    A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SOURCE);
    if (profile != nullptr) {
        profile->Disable();
    }
    A2dpStackStopDispatcher(A2DP_ROLE_SOURCE);
}

int A2dpStackSrcConnect(const BtAddr &addr)
{
    LOG_INFO("[gavdp] %{public}s", __func__);
    if (!IsProfileReady()) {
        LOG_ERROR("[gavdp] %{public}s profile not enabled", __func__);
        return A2DP_STACK_FAIL;
    }
    return PostControlTask([addr]() {
        A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SOURCE);
        if (profile == nullptr) {
            return;
        }
        BTM_AclConnect(&addr);
        profile->Connect(addr);
    });
}

int A2dpStackSrcDisconnect(const BtAddr &addr)
{
    LOG_INFO("[gavdp] %{public}s", __func__);
    if (!IsProfileReady()) {
        LOG_ERROR("[gavdp] %{public}s profile not enabled", __func__);
        return A2DP_STACK_FAIL;
    }
    return PostControlTask([addr]() {
        A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SOURCE);
        if (profile != nullptr) {
            profile->Disconnect(addr);
        }
    });
}

int A2dpStackSrcSetActive(const BtAddr &addr, bool isEmpty)
{
    LOG_INFO("[gavdp] %{public}s isEmpty(%{public}d)", __func__, isEmpty);
    if (!IsProfileReady()) {
        LOG_ERROR("[gavdp] %{public}s profile not enabled", __func__);
        return A2DP_STACK_FAIL;
    }
    return PostControlTask([addr, isEmpty]() {
        A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SOURCE);
        if (profile == nullptr) {
            return;
        }
        if (isEmpty) {
            std::shared_ptr<A2dpProfilePeer> activePeer = profile->FindPeerByAddress(profile->GetActivePeer());
            profile->ClearActiveDevice();
            if (activePeer != nullptr && activePeer->GetStateMachine()->GetStateName() == A2DP_PROFILE_STREAMING) {
                profile->Stop(activePeer->GetStreamHandle(), true);
            }
            return;
        }
        profile->SetActivePeer(addr);
        A2dpAudioHdiClient::GetInstance().SetActivePeer(ToHalAddr(addr));
        std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(addr);
        if (peer == nullptr) {
            LOG_ERROR("[gavdp] %{public}s peer not found", __func__);
            return;
        }
        if (peer->GetStateMachine()->GetStateName() == A2DP_PROFILE_STREAMING) {
            LOG_INFO("[gavdp] %{public}s already streaming, re-notify playing state", __func__);
            uint8_t gavdpRole = A2DP_ROLE_INT;
            profile->AudioStateChangedNotify(addr, A2DP_IS_PLAYING, (void *)&gavdpRole);
            return;
        }
        if (peer->GetStateMachine()->GetStateName() == A2DP_PROFILE_OPEN) {
            profile->Start(peer->GetStreamHandle());
        }
    });
}

int A2dpStackSrcConfigCodec(const BtAddr &addr, const A2dpSrcCodecInfo &info)
{
    LOG_INFO("[gavdp] %{public}s", __func__);
    if (!IsProfileReady()) {
        LOG_ERROR("[gavdp] %{public}s profile not enabled", __func__);
        return A2DP_STACK_FAIL;
    }
    return PostControlTask([addr, info]() {
        A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SOURCE);
        if (profile != nullptr) {
            profile->SetUserCodecConfigure(addr, info);
        }
    });
}

int A2dpStackSrcFallbackToSbc(const BtAddr &addr)
{
    LOG_WARN("[gavdp] %{public}s local encoder unavailable, renegotiate to sbc", __func__);
    if (!IsProfileReady()) {
        LOG_ERROR("[gavdp] %{public}s profile not enabled", __func__);
        return A2DP_STACK_FAIL;
    }
    return PostControlTask([addr]() {
        A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SOURCE);
        if (profile == nullptr) {
            return;
        }
        A2dpSrcCodecInfo info = {};
        info.codecPriority = A2DP_CODEC_PRIORITY_HIGHEST;
        info.codecType = A2DP_CODEC_TYPE_SBC;
        info.sampleRate = A2DP_SBC_SAMPLE_RATE_48000 | A2DP_SBC_SAMPLE_RATE_44100;
        info.bitsPerSample = A2DP_SAMPLE_BITS_16;
        info.channelMode = A2DP_SBC_CHANNEL_MODE_JOINT_STEREO | A2DP_SBC_CHANNEL_MODE_STEREO |
            A2DP_SBC_CHANNEL_MODE_DUAL | A2DP_SBC_CHANNEL_MODE_MONO;
        profile->SetUserCodecConfigure(addr, info);
    });
}

namespace {
int SendMediaPacket(uint16_t streamHandle, const uint8_t *data, uint32_t size, uint32_t timeStamp)
{
    Packet *pkt = PacketMalloc(0, 0, size);
    if (pkt == nullptr) {
        LOG_ERROR("[gavdp] %{public}s PacketMalloc failed", __func__);
        return A2DP_STACK_FAIL;
    }
    if (PacketPayloadWrite(pkt, data, 0, size) != size) {
        LOG_ERROR("[gavdp] %{public}s PacketPayloadWrite failed", __func__);
        PacketFree(pkt);
        return A2DP_STACK_FAIL;
    }
    uint16_t ret = A2dpAvdtp::WriteStream(streamHandle, pkt, timeStamp, A2DP_SBC_PAYLOAD_TYPE, 0);
    PacketFree(pkt);
    if (ret != A2DP_SUCCESS) {
        LOG_ERROR("[gavdp] %{public}s WriteStream failed ret(%{public}u) size(%{public}u) handle(%{public}u)",
            __func__, ret, size, streamHandle);
        return A2DP_STACK_FAIL;
    }
    return A2DP_STACK_OK;
}
} // namespace

int A2dpStackSrcWriteFrame(const uint8_t *data, uint32_t size, uint32_t timeStamp)
{
    if (data == nullptr || size == 0) {
        return A2DP_STACK_FAIL;
    }
    if (!IsProfileReady()) {
        return A2DP_STACK_FAIL;
    }
    A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SOURCE);
    if (profile == nullptr) {
        return A2DP_STACK_FAIL;
    }
    std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(profile->GetActivePeer());
    if (peer == nullptr) {
        LOG_DEBUG("[gavdp] %{public}s peer not found for active device, drop frame", __func__);
        return A2DP_STACK_FAIL;
    }
    uint16_t streamHandle = peer->GetStreamHandle();
    if (streamHandle == 0) {
        LOG_DEBUG("[gavdp] %{public}s stream not opened yet, drop frame", __func__);
        return A2DP_STACK_FAIL;
    }
    if (peer->GetStateMachine() == nullptr ||
        peer->GetStateMachine()->GetStateName() != A2DP_PROFILE_STREAMING) {
        LOG_DEBUG("[gavdp] %{public}s peer not streaming, drop frame", __func__);
        return A2DP_STACK_FAIL;
    }
    return SendMediaPacket(streamHandle, data, size, timeStamp);
}

bool A2dpStackIsStreaming()
{
    const uint8_t roles[] = {A2DP_ROLE_SOURCE, A2DP_ROLE_SINK};
    for (uint8_t role : roles) {
        A2dpProfile *profile = GetProfileInstance(role);
        if (profile == nullptr || !profile->GetProfileEnable()) {
            continue;
        }
        std::shared_ptr<A2dpProfilePeer> peer = profile->FindPeerByAddress(profile->GetActivePeer());
        if (peer != nullptr && peer->GetStateMachine()->GetStateName() == A2DP_PROFILE_STREAMING) {
            return true;
        }
    }
    return false;
}

uint16_t A2dpStackGetDelayValue()
{
    constexpr uint16_t AVDTP_DELAY_UNKNOWN = 0xFFFF;
    const uint8_t roles[] = {A2DP_ROLE_SOURCE, A2DP_ROLE_SINK};
    for (uint8_t role : roles) {
        A2dpProfile *profile = GetProfileInstance(role);
        if (profile == nullptr || !profile->GetProfileEnable()) {
            continue;
        }
        uint32_t delay = 0;
        uint64_t sendDataSize = 0;
        uint32_t timeStamp = 0;
        profile->GetRenderPosition(delay, sendDataSize, timeStamp);
        if (delay != 0) {
            if (delay >= AVDTP_DELAY_UNKNOWN) {
                LOG_WARN("[gavdp] %{public}s delay(%{public}u) reaches AVDTP unknown sentinel(0xFFFF), clamp to 0xFFFE",
                    __func__, delay);
                return static_cast<uint16_t>(AVDTP_DELAY_UNKNOWN - 1);
            }
            return static_cast<uint16_t>(delay);
        }
    }
    return 0;
}

int A2dpStackSrcGetStreamCodecInfo(const BtAddr &addr, uint8_t *codecInfo, uint32_t len)
{
    if (codecInfo == nullptr || len < A2DP_CODEC_SIZE) {
        return A2DP_STACK_FAIL;
    }
    if (!IsProfileReady()) {
        return A2DP_STACK_FAIL;
    }
    A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SOURCE);
    std::shared_ptr<A2dpProfilePeer> peer = (profile != nullptr) ? profile->FindPeerByAddress(addr) : nullptr;
    if (peer == nullptr || peer->GetCodecConfigure() == nullptr ||
        peer->GetCodecConfigure()->GetCodecConfig() == nullptr) {
        LOG_ERROR("[gavdp] %{public}s peer/codec config not found", __func__);
        return A2DP_STACK_FAIL;
    }
    if (peer->GetSentCodecConfig(codecInfo)) {
        LOG_INFO("[gavdp] %{public}s use sent snapshot cfg(%{public}02x %{public}02x %{public}02x %{public}02x)",
            __func__, codecInfo[CODEC_INFO_LOG_B0], codecInfo[CODEC_INFO_LOG_B1],
            codecInfo[CODEC_INFO_LOG_B2], codecInfo[CODEC_INFO_LOG_B3]);
        return A2DP_STACK_OK;
    }
    const ConfigureStream &cfg = peer->GetConfigure();
    if (cfg.acpSeid != 0) {
        if (memcpy_s(codecInfo, A2DP_CODEC_SIZE, cfg.cfg.codecInfo, A2DP_CODEC_SIZE) != EOK) {
            LOG_ERROR("[gavdp] %{public}s memcpy_s codec info failed", __func__);
            return A2DP_STACK_FAIL;
        }
        LOG_INFO("[gavdp] %{public}s use SET_CONFIG snapshot acpSeid(%{public}u) "
            "cfg(%{public}02x %{public}02x %{public}02x %{public}02x)",
            __func__, cfg.acpSeid, codecInfo[CODEC_INFO_LOG_B0], codecInfo[CODEC_INFO_LOG_B1],
            codecInfo[CODEC_INFO_LOG_B2], codecInfo[CODEC_INFO_LOG_B3]);
        return A2DP_STACK_OK;
    }
    bool ok = peer->GetCodecConfigure()->GetCodecConfig()->CopyOutOtaCodecConfig(codecInfo);
    LOG_INFO("[gavdp] %{public}s fallback ota acpSeid(0) ok(%{public}d) "
        "cfg(%{public}02x %{public}02x %{public}02x %{public}02x)",
        __func__, ok, codecInfo[CODEC_INFO_LOG_B0], codecInfo[CODEC_INFO_LOG_B1],
        codecInfo[CODEC_INFO_LOG_B2], codecInfo[CODEC_INFO_LOG_B3]);
    return ok ? A2DP_STACK_OK : A2DP_STACK_FAIL;
}

int A2dpStackSrcGetMediaMtu(const BtAddr &addr)
{
    if (!IsProfileReady()) {
        return 0;
    }
    A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SOURCE);
    std::shared_ptr<A2dpProfilePeer> peer = (profile != nullptr) ? profile->FindPeerByAddress(addr) : nullptr;
    if (peer == nullptr) {
        LOG_DEBUG("[gavdp] %{public}s peer not found, return 0", __func__);
        return 0;
    }
    uint16_t curMtu = peer->GetPeerMtu();
    if (curMtu == 0) {
        uint16_t mediaMtu = AvdtGetPeerMediaMtu(peer->GetStreamHandle());
        if (mediaMtu > 0) {
            peer->UpdatePeerMtu(mediaMtu);
            curMtu = mediaMtu;
        }
    }
    return curMtu;
}

void A2dpStackSrcRegisterObserver(A2dpProfileObserver *observer)
{
    A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SOURCE);
    if (profile != nullptr) {
        profile->RegisterObserver(observer);
    }
}

inline bool IsSnkProfileReady()
{
    A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SINK);
    return profile != nullptr && profile->GetProfileEnable();
}

int A2dpStackSnkInit(int maxConnectedDevices)
{
    LOG_INFO("[gavdp] %{public}s maxConnectedDevices(%{public}d)", __func__, maxConnectedDevices);
    A2dpStackStartDispatcher(A2DP_ROLE_SINK);
    A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SINK);
    if (profile == nullptr) {
        LOG_ERROR("[gavdp] %{public}s no sink profile", __func__);
        A2dpStackStopDispatcher(A2DP_ROLE_SINK);
        return A2DP_STACK_FAIL;
    }
    profile->SetMaxConnectedDevices(maxConnectedDevices);
    profile->Enable();
    return A2DP_STACK_OK;
}

void A2dpStackSnkCleanup()
{
    LOG_INFO("[gavdp] %{public}s", __func__);
    A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SINK);
    if (profile != nullptr) {
        profile->Disable();
    }
    A2dpStackStopDispatcher(A2DP_ROLE_SINK);
}

int A2dpStackSnkConnect(const BtAddr &addr)
{
    LOG_INFO("[gavdp] %{public}s", __func__);
    if (!IsSnkProfileReady()) {
        LOG_ERROR("[gavdp] %{public}s sink profile not enabled", __func__);
        return A2DP_STACK_FAIL;
    }
    return PostControlTask([addr]() {
        A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SINK);
        if (profile == nullptr) {
            return;
        }
        BTM_AclConnect(&addr);
        profile->Connect(addr);
    });
}

int A2dpStackSnkDisconnect(const BtAddr &addr)
{
    LOG_INFO("[gavdp] %{public}s", __func__);
    if (!IsSnkProfileReady()) {
        LOG_ERROR("[gavdp] %{public}s sink profile not enabled", __func__);
        return A2DP_STACK_FAIL;
    }
    return PostControlTask([addr]() {
        A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SINK);
        if (profile != nullptr) {
            profile->Disconnect(addr);
        }
    });
}

int A2dpStackSnkSetActive(const BtAddr &addr, bool isEmpty)
{
    LOG_INFO("[gavdp] %{public}s isEmpty(%{public}d)", __func__, isEmpty);
    if (!IsSnkProfileReady()) {
        LOG_ERROR("[gavdp] %{public}s sink profile not enabled", __func__);
        return A2DP_STACK_FAIL;
    }
    return PostControlTask([addr, isEmpty]() {
        A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SINK);
        if (profile == nullptr) {
            return;
        }
        if (isEmpty) {
            std::shared_ptr<A2dpProfilePeer> activePeer = profile->FindPeerByAddress(profile->GetActivePeer());
            profile->ClearActiveDevice();
            if (activePeer != nullptr && activePeer->GetStateMachine()->GetStateName() == A2DP_PROFILE_STREAMING) {
                profile->Stop(activePeer->GetStreamHandle(), true);
            }
            return;
        }
        profile->SetActivePeer(addr);
    });
}

void A2dpStackSnkRegisterObserver(A2dpProfileObserver *observer)
{
    A2dpProfile *profile = GetProfileInstance(A2DP_ROLE_SINK);
    if (profile != nullptr) {
        profile->RegisterObserver(observer);
    }
}

void A2dpStackSnkSetMediaDataCallback(A2dpStackSinkMediaCb callback, void *context)
{
    SetA2dpSinkMediaDataCallback(callback, context);
}
} // namespace bluetooth
} // namespace OHOS
