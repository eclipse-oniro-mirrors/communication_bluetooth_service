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

#include "btif/profiles/hfp/hfp.h"
#include "btif/profiles/profile_interfaces.h"

#include <atomic>
#include <iterator>
#include <mutex>
#include <map>

#include "bt_profile_proto.h"
#include "dispatcher.h"
#include "hfp_hf_message.h"
#include "raw_address.h"
#include "hfp_hf_profile.h"
#include "log_util.h"

namespace {

using OHOS::bluetooth::GetEncryptAddr;
using OHOS::bluetooth::BtProfileProto;
using OHOS::bluetooth::HfpHfMessage;
using OHOS::bluetooth::HfpHfProfile;
using OHOS::bluetooth::HFP_HF_INITIATOR;
using OHOS::bluetooth::HFP_HF_SUCCESS;
using OHOS::bluetooth::HFP_PEER_FEAT_NONE;
using OHOS::bluetooth::HFP_CHLD_FEAT_NONE;
using OHOS::bluetooth::HFP_HF_BTRH_ACTION_0;
using OHOS::bluetooth::HFP_HF_BTRH_ACTION_1;
using OHOS::bluetooth::HFP_HF_BTRH_ACTION_2;
using OHOS::bluetooth::HFP_HF_CHLD_ACTION_0;
using OHOS::bluetooth::HFP_HF_CHLD_ACTION_1;
using OHOS::bluetooth::HFP_HF_CHLD_ACTION_2;
using OHOS::bluetooth::HFP_HF_CHLD_ACTION_3;
using OHOS::bluetooth::HFP_HF_CHLD_ACTION_4;
// 上行事件常量（来自 hfp_hf_defines.h）
using OHOS::bluetooth::HFP_HF_INTERACTIVE_EVT;
using OHOS::bluetooth::HFP_HF_REMOVE_STATE_MACHINE_EVT;
using OHOS::bluetooth::HFP_HF_CONNECT_REQUEST_EVT;
using OHOS::bluetooth::HFP_HF_CONNECTED_EVT;
using OHOS::bluetooth::HFP_HF_CONNECT_FAILED_EVT;
using OHOS::bluetooth::HFP_HF_DISCONNECTED_EVT;
using OHOS::bluetooth::HFP_HF_DISCONNECT_FAILED_EVT;
using OHOS::bluetooth::HFP_HF_SLC_ESTABLISHED_EVT;
using OHOS::bluetooth::HFP_HF_DATA_AVAILABLE_EVT;
using OHOS::bluetooth::HFP_HF_AUDIO_CONNECT_REQUEST_EVT;
using OHOS::bluetooth::HFP_HF_AUDIO_CONNECTING_EVT;
using OHOS::bluetooth::HFP_HF_AUDIO_CONNECTED_EVT;
using OHOS::bluetooth::HFP_HF_AUDIO_CONNECT_FAILED_EVT;
using OHOS::bluetooth::HFP_HF_AUDIO_DISCONNECTING_EVT;
using OHOS::bluetooth::HFP_HF_AUDIO_DISCONNECTED_EVT;
using OHOS::bluetooth::HFP_HF_AUDIO_DISCONNECT_FAILED_EVT;
using OHOS::bluetooth::HFP_HF_SETUP_CODEC_CVSD;
using OHOS::bluetooth::HFP_HF_SDP_DISCOVERY_RESULT_SUCCESS;
using OHOS::bluetooth::HFP_HF_SDP_DISCOVERY_RESULT_FAIL;
using OHOS::bluetooth::HFP_HF_SEND_AT_COMMAND_EVT;
using OHOS::bluetooth::HFP_HF_TYPE_NETWORK_STATE;
using OHOS::bluetooth::HFP_HF_TYPE_NETWORK_ROAM;
using OHOS::bluetooth::HFP_HF_TYPE_NETWORK_SIGNAL;
using OHOS::bluetooth::HFP_HF_TYPE_BATTERY_LEVEL;
using OHOS::bluetooth::HFP_HF_TYPE_CURRENT_OPERATOR;
using OHOS::bluetooth::HFP_HF_TYPE_CALL_STATE;
using OHOS::bluetooth::HFP_HF_TYPE_CALL_SETUP_STATE;
using OHOS::bluetooth::HFP_HF_TYPE_CALL_HELD_STATE;
using OHOS::bluetooth::HFP_HF_TYPE_HOLD_RESULT;
using OHOS::bluetooth::HFP_HF_TYPE_CALLING_LINE_IDENTIFICATION;
using OHOS::bluetooth::HFP_HF_TYPE_CALL_WAITING;
using OHOS::bluetooth::HFP_HF_TYPE_CURRENT_CALLS;
using OHOS::bluetooth::HFP_HF_TYPE_SET_VOLUME;
using OHOS::bluetooth::HFP_HF_TYPE_AT_CMD_RESULT;
using OHOS::bluetooth::HFP_HF_TYPE_SUBSCRIBER_NUMBER;
using OHOS::bluetooth::HFP_HF_TYPE_INBAND_RING;
using OHOS::bluetooth::HFP_HF_TYPE_RING_ALERT;
using OHOS::bluetooth::HFP_HF_TYPE_UNKNOWN;
using OHOS::bluetooth::HFP_HF_TYPE_QUERY_CURRENT_CALLS_DONE;
using OHOS::bluetooth::HFP_HF_TYPE_VOICE_RECOGNITION_CHANGED;
using OHOS::bluetooth::HFP_HF_TYPE_OPEN_VR_RESULT;
using OHOS::bluetooth::HFP_HF_TYPE_CLOSE_VR_RESULT;

enum BtHfEvent : int {
    HFP_HF_BTIF_INIT_EVT              = 1,
    HFP_HF_BTIF_CLEANUP_EVT           = 2,
    HFP_HF_BTIF_CONNECT_EVT           = 10,
    HFP_HF_BTIF_DISCONNECT_EVT        = 11,
    HFP_HF_BTIF_CONNECT_AUDIO_EVT     = 12,
    HFP_HF_BTIF_DISCONNECT_AUDIO_EVT  = 13,
    HFP_HF_BTIF_START_VR_EVT          = 14,
    HFP_HF_BTIF_STOP_VR_EVT           = 15,
    HFP_HF_BTIF_SET_VOLUME_EVT        = 16,
    HFP_HF_BTIF_DIAL_EVT              = 17,
    HFP_HF_BTIF_DIAL_MEMORY_EVT       = 18,
    HFP_HF_BTIF_HANDLE_CALL_EVT       = 19,
    HFP_HF_BTIF_QUERY_CALLS_EVT       = 20,
    HFP_HF_BTIF_QUERY_OPERATOR_EVT    = 21,
    HFP_HF_BTIF_RETRIEVE_SUBSCRIBER_EVT = 22,
    HFP_HF_BTIF_SEND_DTMF_EVT         = 23,
    HFP_HF_BTIF_REQUEST_VOICE_TAG_EVT = 24,
    HFP_HF_BTIF_SEND_AT_CMD_EVT       = 25,
    HFP_HF_BTIF_SEND_PLATFORM_AT_EVT   = 26,
};
constexpr const char *HF_DISPATCHER_THREAD_NAME = "BtifHfpHf";

bool ParseDevAddress(const std::string &dev, RawAddress &addr)
{
    if (!RawAddress::FromString(dev, addr)) {
        HILOGW("[HFP HF] invalid address len=%{public}zu", dev.length());
        return false;
    }
    return true;
}

class BtifHfpHf {
public:
    BtifHfpHf() {}

    // 每一个连接都是单独的profile实例。
    // profile表以(地址, 协议)为键。
    HfpHfProfile* GetOrCreateProfile(const RawAddress &addr, BtProfileProto proto)
    {
        std::lock_guard<std::recursive_mutex> lock(profilesMu_);
        ProfileKey key {addr, proto};
        auto it = profiles_.find(key);
        if (it != profiles_.end()) {
            // The profile table is keyed by (address, protocol) while the
            // profile keeps the address it was created with. Both are logged
            // to tell a key/object mismatch from a wrong address at the
            // caller.
            HILOGI("[HFP HF] GetOrCreateProfile: addr=%{public}s proto=%{public}d hit=1 "
                "profileAddr=%{public}s profileProto=%{public}d",
                GetEncryptAddr(addr.ToString()).c_str(), static_cast<int>(proto),
                GetEncryptAddr(it->second->GetAddress()).c_str(), static_cast<int>(it->second->GetProto()));
            return it->second.get();
        }
        std::string profileAddr = addr.ToString();
        auto profile = std::make_unique<HfpHfProfile>(profileAddr, proto);
        auto* raw = profile.get();
        profiles_.emplace(key, std::move(profile));
        addrProto_[addr] = proto;
        HILOGI("[HFP HF] GetOrCreateProfile: addr=%{public}s proto=%{public}d hit=0 profileAddr=%{public}s",
            GetEncryptAddr(addr.ToString()).c_str(), static_cast<int>(proto),
            GetEncryptAddr(raw->GetAddress()).c_str());
        return raw;
    }

    // 查询地址对应的协议，未知地址默认按HFP处理
    BtProfileProto GetProtoOf(const RawAddress &addr) const
    {
        std::lock_guard<std::recursive_mutex> lock(profilesMu_);
        auto it = addrProto_.find(addr);
        return (it != addrProto_.end()) ? it->second : BtProfileProto::HFP;
    }

    HfpHfProfile* FindProfile(const RawAddress &addr)
    {
        std::lock_guard<std::recursive_mutex> lock(profilesMu_);
        return FindProfile(addr, GetProtoOf(addr));
    }

    HfpHfProfile* FindProfile(const RawAddress &addr, BtProfileProto proto)
    {
        std::lock_guard<std::recursive_mutex> lock(profilesMu_);
        auto it = profiles_.find(ProfileKey {addr, proto});
        return (it != profiles_.end()) ? it->second.get() : nullptr;
    }

    // 断开是按设备粒度发起的，按地址一并删除，避免残留实例占满连接数上限。
    void RemoveProfile(const RawAddress &addr)
    {
        std::lock_guard<std::recursive_mutex> lock(profilesMu_);
        for (auto it = profiles_.begin(); it != profiles_.end();) {
            it = (it->first.first == addr) ? profiles_.erase(it) : std::next(it);
        }
        addrProto_.erase(addr);
    }

    // 根据地址和协议删除对应 profile 实例
    void RemoveProfile(const RawAddress &addr, BtProfileProto proto)
    {
        std::lock_guard<std::recursive_mutex> lock(profilesMu_);
        profiles_.erase(ProfileKey {addr, proto});
        auto it = addrProto_.find(addr);
        if (it == addrProto_.end() || it->second != proto) {
            return;
        }
        // 同一地址下可能还有另一条协议的会话存活，地址索引改指向它。
        for (const auto &entry : profiles_) {
            if (entry.first.first == addr) {
                it->second = entry.first.second;
                return;
            }
        }
        addrProto_.erase(it);
    }

    // The profile table is keyed by (address, protocol), so the entry has to
    // be moved when the protocol changes, otherwise the later events would look
    // up a key that does not exist any more.
    void UpdateProfileProto(const RawAddress &addr, BtProfileProto proto)
    {
        std::lock_guard<std::recursive_mutex> lock(profilesMu_);
        BtProfileProto oldProto = GetProtoOf(addr);
        if (oldProto == proto) {
            addrProto_[addr] = proto;
            return;
        }
        addrProto_[addr] = proto;
        auto it = profiles_.find(ProfileKey {addr, oldProto});
        if (it == profiles_.end()) {
            return;
        }
        auto profile = std::move(it->second);
        profiles_.erase(it);
        profiles_[ProfileKey {addr, proto}] = std::move(profile);
    }

    void EnsureDispatcher() const
    {
        std::lock_guard<std::mutex> lock(dispatcherMu_);
        if (dispatcher_ != nullptr) {
            return;
        }
        dispatcher_ = std::make_shared<utility::Dispatcher>(HF_DISPATCHER_THREAD_NAME);
        dispatcher_->Initialize();
        HILOGI("[HFP HF] dispatcher thread '%{public}s' started", HF_DISPATCHER_THREAD_NAME);
    }

    bool PostEvent(const HfpHfMessage &event)
    {
        if (!initialized_.load()) {
            return false;
        }
        std::lock_guard<std::mutex> lock(dispatcherMu_);
        if (!initialized_.load() || dispatcher_ == nullptr) {
            if (!initialized_.load()) {
                return false;
            }
            dispatcher_ = std::make_shared<utility::Dispatcher>(HF_DISPATCHER_THREAD_NAME);
            dispatcher_->Initialize();
            HILOGI("[HFP HF] dispatcher thread '%{public}s' started", HF_DISPATCHER_THREAD_NAME);
        }
        if (dispatcher_ == nullptr) {
            return false;
        }
        return dispatcher_->PostTask(std::bind(&BtifHfpHf::ProcessEvent, this, event));
    }

    std::shared_ptr<utility::Dispatcher> GetDispatcher()
    {
        if (!initialized_.load()) {
            return nullptr;
        }
        std::lock_guard<std::mutex> lock(dispatcherMu_);
        if (!initialized_.load()) {
            return nullptr;
        }
        if (dispatcher_ == nullptr) {
            dispatcher_ = std::make_shared<utility::Dispatcher>(HF_DISPATCHER_THREAD_NAME);
            dispatcher_->Initialize();
            HILOGI("[HFP HF] dispatcher thread '%{public}s' started", HF_DISPATCHER_THREAD_NAME);
        }
        return dispatcher_;
    }

    bool Start(bthf_client_callbacks_t *callbacks)
    {
        std::lock_guard<std::mutex> lock(stateMu_);
        if (initialized_) {
            HILOGW("[HFP HF] Init already done");
            return true;
        }
        callbacks_ = callbacks;
        int ret = HfpHfProfile::RegisterService();
        if ((ret != BT_SUCCESS) && (ret != BT_ALREADY)) {
            HILOGE("[HFP HF] Init failed: register service failed, ret=%{public}d", ret);
            callbacks_ = nullptr;
            return false;
        }
        EnsureDispatcher();
        initialized_ = true;
        return true;
    }

    void Stop()
    {
        HILOGI("[HFP HF] Cleanup");
        std::shared_ptr<utility::Dispatcher> disp;
        std::map<ProfileKey, std::unique_ptr<HfpHfProfile>> oldProfiles;
        std::map<RawAddress, BtProfileProto> oldAddrProto;
        {
            std::lock_guard<std::mutex> lock(stateMu_);
            if (!initialized_) {
                HILOGW("[HFP HF] Cleanup skipped: not initialized");
                return;
            }
            HfpHfProfile::DeregisterService();
            initialized_ = false;
            {
                std::lock_guard<std::mutex> lockD(dispatcherMu_);
                disp = std::move(dispatcher_);
            }
            {
                std::lock_guard<std::recursive_mutex> lockP(profilesMu_);
                oldProfiles.swap(profiles_);
                oldAddrProto.swap(addrProto_);
            }
        }
        disp.reset();
        {
            std::lock_guard<std::mutex> lock(stateMu_);
            if (initialized_) {
                HILOGW("[HFP HF] Cleanup skipped: re-initialized during stop");
                return;
            }
            callbacks_ = nullptr;
            {
                std::lock_guard<std::recursive_mutex> lockP(profilesMu_);
                profiles_.clear();
                addrProto_.clear();
            }
        }
    }

    void ProcessFrameworkDownEvent(const HfpHfMessage &event)
    {
        switch (event.what_) {
            case HFP_HF_BTIF_INIT_EVT: HandleInit(event); break;
            case HFP_HF_BTIF_CLEANUP_EVT: HandleCleanup(event); break;
            case HFP_HF_BTIF_CONNECT_EVT: HandleConnect(event); break;
            case HFP_HF_BTIF_DISCONNECT_EVT: HandleDisconnect(event); break;
            case HFP_HF_BTIF_CONNECT_AUDIO_EVT: HandleConnectAudio(event); break;
            case HFP_HF_BTIF_DISCONNECT_AUDIO_EVT: HandleDisconnectAudio(event); break;
            case HFP_HF_BTIF_START_VR_EVT: HandleStartVr(event); break;
            case HFP_HF_BTIF_STOP_VR_EVT: HandleStopVr(event); break;
            case HFP_HF_BTIF_SET_VOLUME_EVT: HandleSetVolume(event); break;
            case HFP_HF_BTIF_DIAL_EVT: HandleDial(event); break;
            case HFP_HF_BTIF_DIAL_MEMORY_EVT: HandleDialMemory(event); break;
            case HFP_HF_BTIF_HANDLE_CALL_EVT: HandleCallAction(event); break;
            case HFP_HF_BTIF_QUERY_CALLS_EVT: HandleQueryCalls(event); break;
            case HFP_HF_BTIF_QUERY_OPERATOR_EVT: HandleQueryOperator(event); break;
            case HFP_HF_BTIF_RETRIEVE_SUBSCRIBER_EVT: HandleRetrieveSubscriber(event); break;
            case HFP_HF_BTIF_SEND_DTMF_EVT: HandleSendDtmf(event); break;
            case HFP_HF_BTIF_REQUEST_VOICE_TAG_EVT: HandleRequestVoiceTag(event); break;
            case HFP_HF_BTIF_SEND_AT_CMD_EVT: HandleSendAtCmd(event); break;
            case HFP_HF_BTIF_SEND_PLATFORM_AT_EVT: HandleSendPlatformAt(event); break;
            default: break;
        }
    }

    void ProcessStackUpEvent(const HfpHfMessage &event)
    {
        switch (event.what_) {
            case HFP_HF_CONNECT_REQUEST_EVT: HandleConnectRequest(event); break;
            case HFP_HF_CONNECTED_EVT: HandleConnected(event); break;
            case HFP_HF_CONNECT_FAILED_EVT: HandleConnectFailed(event); break;
            case HFP_HF_DISCONNECTED_EVT: HandleDisconnected(event); break;
            case HFP_HF_DISCONNECT_FAILED_EVT: HandleDisconnectFailed(event); break;
            case HFP_HF_SLC_ESTABLISHED_EVT: HandleSlcEstablished(event); break;
            case HFP_HF_DATA_AVAILABLE_EVT: HandleDataAvailable(event); break;
            case HFP_HF_AUDIO_CONNECT_REQUEST_EVT: HandleAudioConnectRequest(event); break;
            case HFP_HF_AUDIO_CONNECTING_EVT:
                HandleAudioState(event, BTHF_CLIENT_AUDIO_STATE_CONNECTING);
                break;
            case HFP_HF_AUDIO_CONNECTED_EVT: HandleAudioState(event, BTHF_CLIENT_AUDIO_STATE_CONNECTED); break;
            case HFP_HF_AUDIO_CONNECT_FAILED_EVT: HandleAudioState(event, BTHF_CLIENT_AUDIO_STATE_DISCONNECTED); break;
            case HFP_HF_AUDIO_DISCONNECTING_EVT: break;
            case HFP_HF_AUDIO_DISCONNECTED_EVT: HandleAudioState(event, BTHF_CLIENT_AUDIO_STATE_DISCONNECTED); break;
            case HFP_HF_AUDIO_DISCONNECT_FAILED_EVT:
                HandleAudioState(event, BTHF_CLIENT_AUDIO_STATE_DISCONNECTED);
                break;
            case HFP_HF_SETUP_CODEC_CVSD: break;
            case HFP_HF_SDP_DISCOVERY_RESULT_SUCCESS: HandleSdpResult(event, true); break;
            case HFP_HF_SDP_DISCOVERY_RESULT_FAIL: HandleSdpResult(event, false); break;
            default: break;
        }
    }

    void ProcessInternalEvent(const HfpHfMessage &event)
    {
        switch (event.what_) {
            case HFP_HF_REMOVE_STATE_MACHINE_EVT:
                HandleRemoveStateMachine(event);
                break;
            case HFP_HF_SEND_AT_COMMAND_EVT:
                break;
            case HFP_HF_INTERACTIVE_EVT:
                HandleInteractive(event);
                break;
            default:
                break;
        }
    }

    void ProcessEvent(const HfpHfMessage &event)
    {
        switch (event.what_) {
            case HFP_HF_BTIF_INIT_EVT: case HFP_HF_BTIF_CLEANUP_EVT:
            case HFP_HF_BTIF_CONNECT_EVT: case HFP_HF_BTIF_DISCONNECT_EVT:
            case HFP_HF_BTIF_CONNECT_AUDIO_EVT: case HFP_HF_BTIF_DISCONNECT_AUDIO_EVT:
            case HFP_HF_BTIF_START_VR_EVT: case HFP_HF_BTIF_STOP_VR_EVT:
            case HFP_HF_BTIF_SET_VOLUME_EVT: case HFP_HF_BTIF_DIAL_EVT:
            case HFP_HF_BTIF_DIAL_MEMORY_EVT: case HFP_HF_BTIF_HANDLE_CALL_EVT:
            case HFP_HF_BTIF_QUERY_CALLS_EVT: case HFP_HF_BTIF_QUERY_OPERATOR_EVT:
            case HFP_HF_BTIF_RETRIEVE_SUBSCRIBER_EVT: case HFP_HF_BTIF_SEND_DTMF_EVT:
            case HFP_HF_BTIF_REQUEST_VOICE_TAG_EVT: case HFP_HF_BTIF_SEND_AT_CMD_EVT:
            case HFP_HF_BTIF_SEND_PLATFORM_AT_EVT:
                ProcessFrameworkDownEvent(event);
                break;
            case HFP_HF_CONNECT_REQUEST_EVT: case HFP_HF_CONNECTED_EVT:
            case HFP_HF_CONNECT_FAILED_EVT: case HFP_HF_DISCONNECTED_EVT:
            case HFP_HF_DISCONNECT_FAILED_EVT: case HFP_HF_DATA_AVAILABLE_EVT:
            case HFP_HF_SLC_ESTABLISHED_EVT: case HFP_HF_AUDIO_CONNECT_REQUEST_EVT:
            case HFP_HF_AUDIO_CONNECTING_EVT: case HFP_HF_AUDIO_CONNECTED_EVT:
            case HFP_HF_AUDIO_CONNECT_FAILED_EVT: case HFP_HF_AUDIO_DISCONNECTING_EVT:
            case HFP_HF_AUDIO_DISCONNECTED_EVT: case HFP_HF_AUDIO_DISCONNECT_FAILED_EVT:
            case HFP_HF_SETUP_CODEC_CVSD: case HFP_HF_SDP_DISCOVERY_RESULT_SUCCESS:
            case HFP_HF_SDP_DISCOVERY_RESULT_FAIL:
                ProcessStackUpEvent(event);
                break;
            case HFP_HF_REMOVE_STATE_MACHINE_EVT: case HFP_HF_SEND_AT_COMMAND_EVT:
            case HFP_HF_INTERACTIVE_EVT:
                ProcessInternalEvent(event);
                break;
            default:
                break;
        }
    }

private:
    void HandleInit(const HfpHfMessage &event) {}
    void HandleCleanup(const HfpHfMessage &event) {}
    void HandleConnect(const HfpHfMessage &event)
    {
        HILOGI("[HFP HF] HandleConnect");
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) {
            return;
        }
        HfpHfProfile *profile = GetOrCreateProfile(addr, event.proto_);
        if (profile == nullptr) {
            HILOGW("[HFP HF] HandleConnect: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        profile->Init();
        if (profile->DoServiceDiscovery(HFP_HF_INITIATOR) != HFP_HF_SUCCESS) {
            HILOGE("[HFP HF] DoServiceDiscovery failed");
            profile->RemoveRemoteScnLoging();
            RemoveProfile(addr);
            if (callbacks_ != nullptr && callbacks_->connection_state_cb != nullptr) {
                callbacks_->connection_state_cb(&addr,
                    BTHF_CLIENT_CONNECTION_STATE_DISCONNECTED, HFP_PEER_FEAT_NONE, HFP_CHLD_FEAT_NONE);
            }
        }
    }
    void HandleDisconnect(const HfpHfMessage &event)
    {
        HILOGI("[HFP HF] HandleDisconnect");
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) {
            return;
        }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        profile->ReleaseDataConnection();
        profile->RemoveRemoteScnLoging();
        RemoveProfile(addr);
    }
    void HandleConnectAudio(const HfpHfMessage &event)
    {
        HILOGI("[HFP HF] HandleConnectAudio");
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) {
            return;
        }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        profile->SetupCodecConnection();
    }
    void HandleDisconnectAudio(const HfpHfMessage &event)
    {
        HILOGI("[HFP HF] HandleDisconnectAudio");
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) {
            return;
        }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        profile->ReleaseAudioConnection();
    }
    void HandleStartVr(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        profile->OpenVoiceRecognition();
    }
    void HandleStopVr(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        profile->CloseVoiceRecognition();
    }
    void HandleSetVolume(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        profile->SetHfVolume(event.arg3_, event.arg1_);
    }
    void HandleDial(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        if (event.str_.empty()) {
            profile->CallLastDialedNumber();
        } else {
            profile->DialOutCall(event.str_);
        }
    }
    void HandleDialMemory(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        profile->DialMemory(event.arg1_);
    }
    void HandleCallAction(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        auto action = static_cast<bthf_client_call_action_t>(event.arg1_);
        switch (action) {
            case BTHF_CLIENT_CALL_ACTION_CHLD_0:
                profile->SendChld(HFP_HF_CHLD_ACTION_0);
                break;
            case BTHF_CLIENT_CALL_ACTION_CHLD_1:
                profile->SendChld(HFP_HF_CHLD_ACTION_1);
                break;
            case BTHF_CLIENT_CALL_ACTION_CHLD_2:
                profile->SendChld(HFP_HF_CHLD_ACTION_2);
                break;
            case BTHF_CLIENT_CALL_ACTION_CHLD_3:
                profile->SendChld(HFP_HF_CHLD_ACTION_3);
                break;
            case BTHF_CLIENT_CALL_ACTION_CHLD_4:
                profile->SendChld(HFP_HF_CHLD_ACTION_4);
                break;
            case BTHF_CLIENT_CALL_ACTION_CHLD_1x:
                profile->SendChld(HFP_HF_CHLD_ACTION_1, event.arg3_);
                break;
            case BTHF_CLIENT_CALL_ACTION_CHLD_2x:
                profile->SendChld(HFP_HF_CHLD_ACTION_2, event.arg3_);
                break;
            case BTHF_CLIENT_CALL_ACTION_ATA:
                profile->SendAta();
                break;
            case BTHF_CLIENT_CALL_ACTION_CHUP:
                profile->SendChup();
                break;
            case BTHF_CLIENT_CALL_ACTION_BTRH_0:
                profile->SendBtrh(HFP_HF_BTRH_ACTION_0);
                break;
            case BTHF_CLIENT_CALL_ACTION_BTRH_1:
                profile->SendBtrh(HFP_HF_BTRH_ACTION_1);
                break;
            case BTHF_CLIENT_CALL_ACTION_BTRH_2:
                profile->SendBtrh(HFP_HF_BTRH_ACTION_2);
                break;
            default:
                HILOGW("[HFP HF] HandleCallAction unknown action=%{public}d", event.arg1_);
                break;
        }
    }
    void HandleQueryCalls(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        profile->QueryCurrentCalls();
    }
    void HandleQueryOperator(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        profile->QueryOperatorName(true);
    }
    void HandleRetrieveSubscriber(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        profile->QuerySubscriberInfo();
    }
    void HandleSendDtmf(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        profile->SendDtmf(static_cast<uint8_t>(event.arg1_));
    }
    void HandleRequestVoiceTag(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        profile->SendVoiceTag(event.arg1_);
    }
    void HandleSendAtCmd(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        int val1 = static_cast<int>(reinterpret_cast<intptr_t>(event.arg2_));
        profile->SendAtCommand(event.arg1_, event.str_, val1, event.arg3_);
    }
    void HandleSendPlatformAt(const HfpHfMessage &event)
    {
        // Profile 暂无专用 SendRawAt；platform AT 走通用 AT 命令通道
        HandleSendAtCmd(event);
    }

    // ---- 上行处理：将 stack 事件通过 bthf_client_callbacks_t 抛回 framework ----

    void HandleConnectRequest(const HfpHfMessage &event)
    {
        HILOGI("[HFP HF] HandleConnectRequest handle=%{public}d", event.arg1_);
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = GetOrCreateProfile(addr, event.proto_);
        if (profile == nullptr) {
            HILOGW("[HFP HF] HandleConnectRequest: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        profile->Init();
        // 必须先 Accept RFCOMM，否则对端入连停在 CONNECT_INCOMING，无法到 SLC/SCO
        profile->AcceptDataConnection(static_cast<uint16_t>(event.arg1_));
        if (callbacks_ != nullptr && callbacks_->connection_state_cb != nullptr) {
            callbacks_->connection_state_cb(&addr,
                BTHF_CLIENT_CONNECTION_STATE_CONNECTING, HFP_PEER_FEAT_NONE, HFP_CHLD_FEAT_NONE);
        }
    }

    void HandleConnected(const HfpHfMessage &event)
    {
        HILOGI("[HFP HF] HandleConnected");
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) {
            // 主动连路径可能先到 CONNECTED；兜底创建
            profile = GetOrCreateProfile(addr, event.proto_);
            if (profile != nullptr) {
                profile->Init();
            }
        }
        if (profile != nullptr) {
            profile->EstablishServiceLevelConnection();
        }
        if (callbacks_ != nullptr && callbacks_->connection_state_cb != nullptr) {
            callbacks_->connection_state_cb(&addr,
                BTHF_CLIENT_CONNECTION_STATE_CONNECTED, HFP_PEER_FEAT_NONE, HFP_CHLD_FEAT_NONE);
        }
    }

    void HandleConnectFailed(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile != nullptr) {
            (void)profile->ReleaseServiceSecurity();
            profile->RemoveRemoteScnLoging();
            RemoveProfile(addr);
        }
        if (callbacks_ != nullptr && callbacks_->connection_state_cb != nullptr) {
            callbacks_->connection_state_cb(&addr,
                BTHF_CLIENT_CONNECTION_STATE_DISCONNECTED, HFP_PEER_FEAT_NONE, HFP_CHLD_FEAT_NONE);
        }
    }

    void HandleDisconnected(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile != nullptr) {
            (void)profile->ReleaseServiceSecurity();
            profile->RemoveRemoteScnLoging();
            RemoveProfile(addr);
        }
        if (callbacks_ != nullptr && callbacks_->connection_state_cb != nullptr) {
            callbacks_->connection_state_cb(&addr,
                BTHF_CLIENT_CONNECTION_STATE_DISCONNECTED, HFP_PEER_FEAT_NONE, HFP_CHLD_FEAT_NONE);
        }
    }

    void HandleDisconnectFailed(const HfpHfMessage &event)
    {
        if (callbacks_ == nullptr || callbacks_->connection_state_cb == nullptr) { return; }
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        callbacks_->connection_state_cb(&addr,
            BTHF_CLIENT_CONNECTION_STATE_DISCONNECTED, HFP_PEER_FEAT_NONE, HFP_CHLD_FEAT_NONE);
    }

    void HandleSlcEstablished(const HfpHfMessage &event)
    {
        HILOGI("[HFP HF] HandleSlcEstablished");
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        unsigned int peerFeat = 0;
        unsigned int chldFeat = 0;
        HfpHfProfile *profile = FindProfile(addr);
        if (profile != nullptr) {
            peerFeat = profile->GetRemoteFeatures();
            chldFeat = profile->GetRemoteChldFeatures();
            profile->ProcessSlcEstablished();
        }
        HILOGI("[HFP HF] SLC peerFeat=0x%{public}x chldFeat=0x%{public}x", peerFeat, chldFeat);
        if (callbacks_ != nullptr && callbacks_->connection_state_cb != nullptr) {
            // 必须上报真实 BRSF/CHLD；业务层用 ECS(0x40) 做闸门，填 0 会立刻 disconnect
            callbacks_->connection_state_cb(&addr,
                BTHF_CLIENT_CONNECTION_STATE_SLC_CONNECTED, peerFeat, chldFeat);
        }
    }

    void HandleDataAvailable(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        profile->ReadData();
    }

    void HandleAudioConnectRequest(const HfpHfMessage &event)
    {
        HILOGI("[HFP HF] HandleAudioConnectRequest");
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile != nullptr) {
            profile->ProcessAudioConnectRequest();
        }
        if (callbacks_ != nullptr && callbacks_->audio_state_cb != nullptr) {
            callbacks_->audio_state_cb(&addr, BTHF_CLIENT_AUDIO_STATE_CONNECTING);
        }
    }

    void HandleAudioState(const HfpHfMessage &event, bthf_client_audio_state_t state)
    {
        if (callbacks_ == nullptr || callbacks_->audio_state_cb == nullptr) { return; }
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        callbacks_->audio_state_cb(&addr, state);
    }

    void HandleSdpResult(const HfpHfMessage &event, bool success)
    {
        HILOGI("[HFP HF] SDP discovery result for %{public}s: %{public}s",
            GetEncryptAddr(event.dev_).c_str(), success ? "ok" : "fail");
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        HfpHfProfile *profile = FindProfile(addr);
        if (profile == nullptr) { return; }
        if (success) {
            int result = profile->ServiceDiscoveryResult();
            // The discovered record decides the protocol of the session, keep
            // the address index in sync so that the later events reach the
            // right session.
            UpdateProfileProto(addr, profile->GetProto());
            if (result != HFP_HF_SUCCESS) {
                HILOGE("[HFP HF] ServiceDiscoveryResult failed");
                profile->RemoveRemoteScnLoging();
                RemoveProfile(addr);
                if (callbacks_ != nullptr && callbacks_->connection_state_cb != nullptr) {
                    callbacks_->connection_state_cb(&addr,
                        BTHF_CLIENT_CONNECTION_STATE_DISCONNECTED, HFP_PEER_FEAT_NONE, HFP_CHLD_FEAT_NONE);
                }
            }
        } else {
            profile->RemoveRemoteScnLoging();
            RemoveProfile(addr);
            if (callbacks_ != nullptr && callbacks_->connection_state_cb != nullptr) {
                callbacks_->connection_state_cb(&addr,
                    BTHF_CLIENT_CONNECTION_STATE_DISCONNECTED, HFP_PEER_FEAT_NONE, HFP_CHLD_FEAT_NONE);
            }
        }
    }

    void HandleRemoveStateMachine(const HfpHfMessage &event)
    {
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        RemoveProfile(addr);
    }

    void HandleNetworkStateInteractive(const HfpHfMessage &event, const RawAddress &addr)
    {
        switch (event.type_) {
            case HFP_HF_TYPE_NETWORK_STATE:
                if (callbacks_->network_state_cb != nullptr) {
                    callbacks_->network_state_cb(&addr,
                        static_cast<bthf_client_network_state_t>(event.arg1_));
                }
                break;
            case HFP_HF_TYPE_NETWORK_ROAM:
                if (callbacks_->network_roaming_cb != nullptr) {
                    callbacks_->network_roaming_cb(&addr,
                        static_cast<bthf_client_service_type_t>(event.arg1_));
                }
                break;
            case HFP_HF_TYPE_NETWORK_SIGNAL:
                if (callbacks_->network_signal_cb != nullptr) {
                    callbacks_->network_signal_cb(&addr, event.arg1_);
                }
                break;
            case HFP_HF_TYPE_BATTERY_LEVEL:
                if (callbacks_->battery_level_cb != nullptr) {
                    callbacks_->battery_level_cb(&addr, event.arg1_);
                }
                break;
            case HFP_HF_TYPE_CURRENT_OPERATOR:
                if (callbacks_->current_operator_cb != nullptr) {
                    std::string name = event.str_;
                    callbacks_->current_operator_cb(&addr, name.c_str());
                }
                break;
            default:
                break;
        }
    }

    void HandleCallStateInteractive(const HfpHfMessage &event, const RawAddress &addr)
    {
        switch (event.type_) {
            case HFP_HF_TYPE_CALL_STATE:
                if (callbacks_->call_cb != nullptr) {
                    callbacks_->call_cb(&addr,
                        static_cast<bthf_client_call_t>(event.arg1_));
                }
                break;
            case HFP_HF_TYPE_CALL_SETUP_STATE:
                if (callbacks_->callsetup_cb != nullptr) {
                    callbacks_->callsetup_cb(&addr,
                        static_cast<bthf_client_callsetup_t>(event.arg1_));
                }
                break;
            case HFP_HF_TYPE_CALL_HELD_STATE:
                if (callbacks_->callheld_cb != nullptr) {
                    callbacks_->callheld_cb(&addr,
                        static_cast<bthf_client_callheld_t>(event.arg1_));
                }
                break;
            case HFP_HF_TYPE_HOLD_RESULT:
                if (callbacks_->resp_and_hold_cb != nullptr) {
                    callbacks_->resp_and_hold_cb(&addr,
                        static_cast<bthf_client_resp_and_hold_t>(event.arg1_));
                }
                break;
            default:
                break;
        }
    }

    void HandleNumberInteractive(const HfpHfMessage &event, const RawAddress &addr)
    {
        switch (event.type_) {
            case HFP_HF_TYPE_CALLING_LINE_IDENTIFICATION:
                if (callbacks_->clip_cb != nullptr) {
                    std::string number = event.str_;
                    callbacks_->clip_cb(&addr, number.c_str());
                }
                break;
            case HFP_HF_TYPE_CALL_WAITING:
                if (callbacks_->call_waiting_cb != nullptr) {
                    std::string number = event.str_;
                    callbacks_->call_waiting_cb(&addr, number.c_str());
                }
                break;
            case HFP_HF_TYPE_CURRENT_CALLS:
                if (callbacks_->current_calls_cb != nullptr) {
                    std::string number = event.call_.number;
                    callbacks_->current_calls_cb(&addr,
                        static_cast<int>(event.call_.index),
                        static_cast<bthf_client_call_direction_t>(event.call_.dir),
                        static_cast<bthf_client_call_state_t>(event.call_.status),
                        static_cast<bthf_client_call_mpty_type_t>(event.call_.mprty),
                        number.c_str());
                }
                break;
            case HFP_HF_TYPE_SUBSCRIBER_NUMBER:
                if (callbacks_->subscriber_info_cb != nullptr) {
                    std::string number = event.str_;
                    callbacks_->subscriber_info_cb(&addr, number.c_str(),
                        static_cast<bthf_client_subscriber_service_type_t>(event.arg1_));
                }
                break;
            default:
                break;
        }
    }

    void HandleAudioInteractive(const HfpHfMessage &event, const RawAddress &addr)
    {
        switch (event.type_) {
            case HFP_HF_TYPE_SET_VOLUME:
                if (callbacks_->volume_change_cb != nullptr) {
                    callbacks_->volume_change_cb(&addr,
                        static_cast<bthf_client_volume_type_t>(event.arg1_),
                        event.arg3_);
                }
                break;
            case HFP_HF_TYPE_INBAND_RING:
                if (callbacks_->in_band_ring_tone_cb != nullptr) {
                    callbacks_->in_band_ring_tone_cb(&addr,
                        static_cast<bthf_client_in_band_ring_state_t>(event.arg1_));
                }
                break;
            case HFP_HF_TYPE_RING_ALERT: {
                if (callbacks_->ring_indication_cb != nullptr) {
                    callbacks_->ring_indication_cb(&addr);
                }
                break;
            }
            default:
                break;
        }
    }

    void HandleAtResultInteractive(const HfpHfMessage &event, const RawAddress &addr)
    {
        switch (event.type_) {
            case HFP_HF_TYPE_AT_CMD_RESULT:
                if (callbacks_->cmd_complete_cb != nullptr) {
                    callbacks_->cmd_complete_cb(&addr,
                        static_cast<bthf_client_cmd_complete_t>(event.arg1_),
                        event.arg3_);
                }
                break;
            case HFP_HF_TYPE_UNKNOWN:
                if (callbacks_->unknown_event_cb != nullptr) {
                    std::string at = event.str_;
                    callbacks_->unknown_event_cb(&addr, at.c_str());
                }
                break;
            case HFP_HF_TYPE_QUERY_CURRENT_CALLS_DONE:
                HILOGI("[HFP HF] QUERY_CURRENT_CALLS_DONE → cmd_complete OK");
                if (callbacks_->cmd_complete_cb != nullptr) {
                    callbacks_->cmd_complete_cb(&addr, BTHF_CLIENT_CMD_COMPLETE_OK, 0);
                }
                break;
            case HFP_HF_TYPE_VOICE_RECOGNITION_CHANGED:
                if (callbacks_->vr_cmd_cb != nullptr) {
                    callbacks_->vr_cmd_cb(&addr,
                        static_cast<bthf_client_vr_state_t>(event.arg1_));
                }
                break;
            case HFP_HF_TYPE_OPEN_VR_RESULT:
            case HFP_HF_TYPE_CLOSE_VR_RESULT:
                HILOGI("[HFP HF] VR %{public}s result=%{public}d",
                    event.type_ == HFP_HF_TYPE_OPEN_VR_RESULT ? "open" : "close",
                    event.arg1_);
                break;
            default:
                break;
        }
    }

    void HandleInteractive(const HfpHfMessage &event)
    {
        if (callbacks_ == nullptr) { return; }
        RawAddress addr;
        if (!ParseDevAddress(event.dev_, addr)) { return; }
        switch (event.type_) {
            case HFP_HF_TYPE_NETWORK_STATE:
            case HFP_HF_TYPE_NETWORK_ROAM:
            case HFP_HF_TYPE_NETWORK_SIGNAL:
            case HFP_HF_TYPE_BATTERY_LEVEL:
            case HFP_HF_TYPE_CURRENT_OPERATOR:
                HandleNetworkStateInteractive(event, addr);
                break;
            case HFP_HF_TYPE_CALL_STATE:
            case HFP_HF_TYPE_CALL_SETUP_STATE:
            case HFP_HF_TYPE_CALL_HELD_STATE:
            case HFP_HF_TYPE_HOLD_RESULT:
                HandleCallStateInteractive(event, addr);
                break;
            case HFP_HF_TYPE_CALLING_LINE_IDENTIFICATION:
            case HFP_HF_TYPE_CALL_WAITING:
            case HFP_HF_TYPE_CURRENT_CALLS:
            case HFP_HF_TYPE_SUBSCRIBER_NUMBER:
                HandleNumberInteractive(event, addr);
                break;
            case HFP_HF_TYPE_SET_VOLUME:
            case HFP_HF_TYPE_INBAND_RING:
            case HFP_HF_TYPE_RING_ALERT:
                HandleAudioInteractive(event, addr);
                break;
            case HFP_HF_TYPE_AT_CMD_RESULT:
            case HFP_HF_TYPE_UNKNOWN:
            case HFP_HF_TYPE_QUERY_CURRENT_CALLS_DONE:
            case HFP_HF_TYPE_VOICE_RECOGNITION_CHANGED:
            case HFP_HF_TYPE_OPEN_VR_RESULT:
            case HFP_HF_TYPE_CLOSE_VR_RESULT:
                HandleAtResultInteractive(event, addr);
                break;
            default:
                HILOGW("[HFP HF] unhandled INTERACTIVE_EVT type=%{public}d",
                    event.type_);
                break;
        }
    }

private:
    /// 事件分发线程
    mutable std::shared_ptr<utility::Dispatcher> dispatcher_;
    mutable std::mutex dispatcherMu_;

    std::mutex stateMu_ {};
    std::atomic<bool> initialized_ {false};
    bthf_client_callbacks_t *callbacks_ {nullptr};

    // 多设备配置文件实例管理
    using ProfileKey = std::pair<RawAddress, BtProfileProto>;
    mutable std::recursive_mutex profilesMu_;
    std::map<ProfileKey, std::unique_ptr<HfpHfProfile>> profiles_;
    std::map<RawAddress, BtProfileProto> addrProto_;
};

BtifHfpHf g_btHf;

bt_status_t HfInit(bthf_client_callbacks_t *callbacks)
{
    if (callbacks == nullptr) {
        HILOGE("[HFP HF] Init failed: callbacks is null");
        return BT_STATUS_PARM_INVALID;
    }
    if (!g_btHf.Start(callbacks)) {
        HILOGE("[HFP HF] Init failed: hfp hf service register failed");
        return BT_STATUS_FAIL;
    }
    HfpHfMessage event(HFP_HF_BTIF_INIT_EVT);
    g_btHf.PostEvent(event);
    return BT_STATUS_SUCCESS;
}
bt_status_t HfConnect(RawAddress *bdAddr)
{
    HILOGI("[HFP HF] Connect");
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_CONNECT_EVT);
    event.dev_ = bdAddr->ToString();
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfDisconnect(const RawAddress *bdAddr)
{
    HILOGI("[HFP HF] Disconnect");
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_DISCONNECT_EVT);
    event.dev_ = bdAddr->ToString();
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfConnectAudio(const RawAddress *bdAddr)
{
    HILOGI("[HFP HF] ConnectAudio");
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_CONNECT_AUDIO_EVT);
    event.dev_ = bdAddr->ToString();
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfDisconnectAudio(const RawAddress *bdAddr)
{
    HILOGI("[HFP HF] DisconnectAudio");
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_DISCONNECT_AUDIO_EVT);
    event.dev_ = bdAddr->ToString();
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfStartVoiceRecognition(const RawAddress *bdAddr)
{
    HILOGI("[HFP HF] StartVoiceRecognition");
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_START_VR_EVT);
    event.dev_ = bdAddr->ToString();
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfStopVoiceRecognition(const RawAddress *bdAddr)
{
    HILOGI("[HFP HF] StopVoiceRecognition");
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_STOP_VR_EVT);
    event.dev_ = bdAddr->ToString();
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfVolumeControl(const RawAddress *bdAddr, bthf_client_volume_type_t type,
                            int volume)
{
    HILOGI("[HFP HF] VolumeControl, type=%{public}d, volume=%{public}d",
        static_cast<int>(type), volume);
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_SET_VOLUME_EVT);
    event.arg1_ = static_cast<int>(type);
    event.arg3_ = volume;
    event.dev_ = bdAddr->ToString();
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfDial(const RawAddress *bdAddr, const char *number)
{
    HILOGI("[HFP HF] Dial");
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_DIAL_EVT);
    event.str_ = number ? number : "";
    event.dev_ = bdAddr->ToString();
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfDialMemory(const RawAddress *bdAddr, int location)
{
    HILOGI("[HFP HF] DialMemory");
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_DIAL_MEMORY_EVT);
    event.dev_ = bdAddr->ToString();
    event.arg1_ = location;
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfHandleCallAction(const RawAddress *bdAddr,
                               bthf_client_call_action_t action, int idx)
{
    HILOGI("[HFP HF] HandleCallAction, action=%{public}d", static_cast<int>(action));
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_HANDLE_CALL_EVT);
    event.arg1_ = static_cast<int>(action);
    event.arg3_ = idx;
    event.dev_ = bdAddr->ToString();
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfQueryCurrentCalls(const RawAddress *bdAddr)
{
    HILOGI("[HFP HF] QueryCurrentCalls");
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_QUERY_CALLS_EVT);
    event.dev_ = bdAddr->ToString();
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfQueryCurrentOperatorName(const RawAddress *bdAddr)
{
    HILOGI("[HFP HF] QueryCurrentOperatorName");
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_QUERY_OPERATOR_EVT);
    event.dev_ = bdAddr->ToString();
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfRetrieveSubscriberInfo(const RawAddress *bdAddr)
{
    HILOGI("[HFP HF] RetrieveSubscriberInfo");
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_RETRIEVE_SUBSCRIBER_EVT);
    event.dev_ = bdAddr->ToString();
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfSendDtmf(const RawAddress *bdAddr, char code)
{
    HILOGI("[HFP HF] SendDtmf, code=%{public}d", static_cast<int>(code));
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_SEND_DTMF_EVT, static_cast<int>(code));
    event.dev_ = bdAddr->ToString();
    event.arg1_ = static_cast<int>(code);
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
bt_status_t HfRequestLastVoiceTagNumber(const RawAddress *bdAddr)
{
    HILOGI("[HFP HF] RequestLastVoiceTagNumber");
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_REQUEST_VOICE_TAG_EVT);
    event.dev_ = bdAddr->ToString();
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}
void HfCleanup(void)
{
    HILOGI("[HFP HF] Cleanup");
    g_btHf.Stop();
}
bt_status_t HfSendAtCmd(const RawAddress *bdAddr, int cmd, int val1, int val2,
                        const char *arg)
{
    HILOGI("[HFP HF] SendAtCmd, cmd=%{public}d", cmd);
    if (bdAddr == nullptr) { return BT_STATUS_PARM_INVALID; }
    HfpHfMessage event(HFP_HF_BTIF_SEND_AT_CMD_EVT);
    event.dev_ = bdAddr->ToString();
    event.arg1_ = cmd;
    event.arg2_ = reinterpret_cast<void *>(static_cast<intptr_t>(val1));
    event.arg3_ = val2;
    event.str_  = arg ? arg : "";
    return g_btHf.PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
}

const bthf_client_interface_t g_hfInterface = {
    sizeof(bthf_client_interface_t),
    HfInit,
    HfConnect,
    HfDisconnect,
    HfConnectAudio,
    HfDisconnectAudio,
    HfStartVoiceRecognition,
    HfStopVoiceRecognition,
    HfVolumeControl,
    HfDial,
    HfDialMemory,
    HfHandleCallAction,
    HfQueryCurrentCalls,
    HfQueryCurrentOperatorName,
    HfRetrieveSubscriberInfo,
    HfSendDtmf,
    HfRequestLastVoiceTagNumber,
    HfCleanup,
    HfSendAtCmd,
};

}  // namespace

const void *ProfileInterfaces::GetHfpHf()
{
    return &g_hfInterface;
}

namespace OHOS {
namespace bluetooth {
std::shared_ptr<utility::Dispatcher> BtifGetHfpHfDispatcher()
{
    return g_btHf.GetDispatcher();
}

void BtifPostHfpHfEvent(const OHOS::bluetooth::HfpHfMessage &event)
{
    g_btHf.PostEvent(event);
}
}  // namespace bluetooth
}  // namespace OHOS
