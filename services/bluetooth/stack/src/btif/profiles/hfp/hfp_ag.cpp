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

#include "btif/profiles/hfp/hfp.h"
#include "btif/profiles/profile_interfaces.h"

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <iterator>
#include <mutex>
#include <map>
#include <sstream>
#include <cstring>

#include "bt_profile_proto.h"
#include "dispatcher.h"
#include "hfp_ag_message.h"
#include "hfp_ag_profile.h"
#include "log_util.h"
#include "raw_address.h"

namespace bluetooth {
namespace headset {

namespace {

static RawAddress ParseRawAddress(const std::string &str)
{
    RawAddress addr;
    RawAddress::FromString(str, addr);
    return addr;
}

static int SafeStoi(const std::string &token)
{
    if (token.empty()) {
        return 0;
    }
    char *endptr = nullptr;
    errno = 0;
    long val = std::strtol(token.c_str(), &endptr, 10);
    if (errno == ERANGE || endptr != token.c_str() + token.length() ||
        val > INT_MAX || val < INT_MIN) {
        return 0;
    }
    return static_cast<int>(val);
}

using OHOS::bluetooth::GetEncryptAddr;
using OHOS::bluetooth::HfpAgMessage;
using OHOS::bluetooth::HfpAgProfile;
using OHOS::bluetooth::HFP_AG_ACCEPTOR;
using OHOS::bluetooth::HFP_AG_INITIATOR;
using OHOS::bluetooth::HFP_AG_INBAND_RING_ENABLE;
using OHOS::bluetooth::HFP_AG_INBAND_RING_DISABLE;
using OHOS::bluetooth::HFP_AG_CALL_ACTIVE;
using OHOS::bluetooth::HFP_AG_CALL_INACTIVE;
using OHOS::bluetooth::HFP_AG_CALLHELD_INACTIVE;
using OHOS::bluetooth::HFP_AG_CALLHELD_ACTIVE;
using OHOS::bluetooth::HFP_AG_CALLHELD_NOACTIVE;
using OHOS::bluetooth::HFP_AG_CALL_STATE_ACTIVE;
using OHOS::bluetooth::HFP_AG_CALL_STATE_INCOMING;
using OHOS::bluetooth::HFP_AG_CALLSETUP_WAITING;
using OHOS::bluetooth::HFP_AG_CALLSETUP_INCOMING;
using OHOS::bluetooth::HFP_AG_CALLSETUP_OUTGOING;
using OHOS::bluetooth::HFP_AG_CALLSETUP_ALERTING;
using OHOS::bluetooth::HFP_AG_CALLSETUP_NONE;
using OHOS::bluetooth::HFP_AG_CODEC_CVSD;
// 上行事件常量与 AT 指令类型常量（来自 hfp_ag_defines.h）
using OHOS::bluetooth::BtProfileProto;
using OHOS::bluetooth::HFP_AG_CONNECT_REQUEST_EVT;
using OHOS::bluetooth::HFP_AG_CONNECTED_EVT;
using OHOS::bluetooth::HFP_AG_CONNECT_FAILED_EVT;
using OHOS::bluetooth::HFP_AG_DISCONNECTED_EVT;
using OHOS::bluetooth::HFP_AG_DISCONNECT_FAILED_EVT;
using OHOS::bluetooth::HFP_AG_SLC_ESTABLISHED_EVT;
using OHOS::bluetooth::HFP_AG_AUDIO_CONNECT_REQUEST_EVT;
using OHOS::bluetooth::HFP_AG_AUDIO_CONNECTING_EVT;
using OHOS::bluetooth::HFP_AG_AUDIO_CONNECTED_EVT;
using OHOS::bluetooth::HFP_AG_AUDIO_CONNECT_FAILED_EVT;
using OHOS::bluetooth::HFP_AG_AUDIO_DISCONNECTING_EVT;
using OHOS::bluetooth::HFP_AG_AUDIO_DISCONNECTED_EVT;
using OHOS::bluetooth::HFP_AG_AUDIO_DISCONNECT_FAILED_EVT;
using OHOS::bluetooth::HFP_AG_CODEC_NEGOTIATION_FAILED;
using OHOS::bluetooth::HFP_AG_SETUP_CODEC_CVSD;
using OHOS::bluetooth::HFP_AG_CODEC_NEGOTIATED_EVT;
using OHOS::bluetooth::HFP_AG_RETRY_CONNECT_AUDIO_EVT;
using OHOS::bluetooth::HFP_AG_SDP_DISCOVERY_RESULT_SUCCESS;
using OHOS::bluetooth::HFP_AG_SDP_DISCOVERY_RESULT_FAIL;
using OHOS::bluetooth::HFP_AG_DATA_AVAILABLE_EVT;
using OHOS::bluetooth::HFP_AG_CONNECT_AUDIO_EVT;
using OHOS::bluetooth::HFP_AG_DISCONNECT_AUDIO_EVT;
using OHOS::bluetooth::HFP_AG_REMOVE_STATE_MACHINE_EVT;
using OHOS::bluetooth::HFP_AG_CONTROL_OTHER_MODULES_EVT;
using OHOS::bluetooth::HFP_AG_PROCESS_CKPD_EVT;
using OHOS::bluetooth::HFP_AG_RING_TIMEOUT_EVT;
using OHOS::bluetooth::HFP_AG_GET_VOICE_NUMBER;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_ANSWER_CALL;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_HANGUP_CALL;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_VOLUME_CHANGED;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_DIAL_CALL;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_SEND_DTMF;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_NOISE_REDUCTION;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_VR_CHANGED;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_AT_CHLD;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_AT_CIND;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_AT_COPS;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_AT_CLCC;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_AT_BIND;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_AT_BIEV;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_AT_BIA;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_AT_UNKNOWN;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_SUBSCRIBER_NUMBER_REQUEST;
using OHOS::bluetooth::HFP_AG_MSG_TYPE_KEY_PRESSED;

enum BtHfAgEvent : int {
    HFP_AG_BTIF_INIT_EVT                = 1,
    HFP_AG_BTIF_CLEANUP_EVT             = 2,
    HFP_AG_BTIF_CONNECT_EVT             = 10,
    HFP_AG_BTIF_DISCONNECT_EVT          = 11,
    HFP_AG_BTIF_CONNECT_AUDIO_EVT       = 12,
    HFP_AG_BTIF_DISCONNECT_AUDIO_EVT    = 13,
    HFP_AG_BTIF_START_VR_EVT            = 14,
    HFP_AG_BTIF_STOP_VR_EVT             = 15,
    HFP_AG_BTIF_SET_VOLUME_EVT          = 16,
    HFP_AG_BTIF_COPS_RESPONSE_EVT       = 17,
    HFP_AG_BTIF_CIND_RESPONSE_EVT       = 18,
    HFP_AG_BTIF_FORMATTED_AT_EVT        = 19,
    HFP_AG_BTIF_AT_RESPONSE_EVT         = 23,
    HFP_AG_BTIF_CLCC_RESPONSE_EVT       = 24,
    HFP_AG_BTIF_PHONE_STATE_EVT         = 25,
    HFP_AG_BTIF_SET_ACTIVE_DEVICE_EVT   = 26,
    HFP_AG_BTIF_SEND_BSIR_EVT           = 27,
    HFP_AG_BTIF_DEVICE_STATUS_EVT       = 28,
};
constexpr const char *AG_DISPATCHER_THREAD_NAME = "BtifHfpAg";


class BtStackHfAgInterface : public Interface {
public:
    BtStackHfAgInterface() = default;
    ~BtStackHfAgInterface() override = default;

    // 每一个连接都是单独的profile实例。
    // profile表以(地址, 协议)为键。
    HfpAgProfile* GetOrCreateProfile(const RawAddress &addr, BtProfileProto proto)
    {
        std::lock_guard<std::recursive_mutex> lock(profilesMu_);
        //有一个最大连接字段需要判断，超出就不能再创建连接
        if (maxHfClients_ > 0 && profiles_.size() >= static_cast<size_t>(maxHfClients_)) {
            return nullptr;
        }

        ProfileKey key {addr, proto};
        auto it = profiles_.find(key);
        if (it != profiles_.end()) {
            // The profile table is keyed by (address, protocol) while the
            // profile keeps the address it was created with. Both are logged
            // to tell a key/object mismatch from a wrong address at the
            // caller.
            HILOGI("[HFP AG] GetOrCreateProfile: addr=%{public}s proto=%{public}d hit=1 "
                "profileAddr=%{public}s profileProto=%{public}d",
                GetEncryptAddr(addr.ToString()).c_str(), static_cast<int>(proto),
                GetEncryptAddr(it->second->GetAddress()).c_str(), static_cast<int>(it->second->GetProto()));
            return it->second.get();
        }
        auto profile = std::make_unique<HfpAgProfile>(addr.ToString(), proto);
        auto* raw = profile.get();
        profiles_.emplace(key, std::move(profile));
        addrProto_[addr] = proto;
        HILOGI("[HFP AG] GetOrCreateProfile: addr=%{public}s proto=%{public}d hit=0 profileAddr=%{public}s",
            GetEncryptAddr(addr.ToString()).c_str(), static_cast<int>(proto),
            GetEncryptAddr(raw->GetAddress()).c_str());
        return raw;
    }

    //查询地址对应的协议，未知地址默认按HFP处理
    BtProfileProto GetProtoOf(const RawAddress &addr) const
    {
        std::lock_guard<std::recursive_mutex> lock(profilesMu_);
        auto it = addrProto_.find(addr);
        return (it != addrProto_.end()) ? it->second : BtProfileProto::HFP;
    }

    //根据地址找到对应的profile实例
    HfpAgProfile* FindProfile(const RawAddress &addr)
    {
        std::lock_guard<std::recursive_mutex> lock(profilesMu_);
        return FindProfile(addr, GetProtoOf(addr));
    }

    //根据地址和协议找到对应的profile实例
    HfpAgProfile* FindProfile(const RawAddress &addr, BtProfileProto proto)
    {
        std::lock_guard<std::recursive_mutex> lock(profilesMu_);
        auto it = profiles_.find(ProfileKey {addr, proto});
        return (it != profiles_.end()) ? it->second.get() : nullptr;
    }

    //根据地址删除profile实例
    // 断开是按设备粒度发起的，按地址一并删除，避免残留实例占满连接数上限。
    void RemoveProfile(const RawAddress &addr)
    {
        std::lock_guard<std::recursive_mutex> lock(profilesMu_);
        for (auto it = profiles_.begin(); it != profiles_.end();) {
            it = (it->first.first == addr) ? profiles_.erase(it) : std::next(it);
        }
        addrProto_.erase(addr);
    }

    //根据地址和协议删除对应profile实例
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
        dispatcher_ = std::make_shared<utility::Dispatcher>(AG_DISPATCHER_THREAD_NAME);
        dispatcher_->Initialize();
        HILOGI("[HFP AG] dispatcher thread '%{public}s' started", AG_DISPATCHER_THREAD_NAME);
    }

    void ProcessFrameworkDownEvent(const HfpAgMessage &event)
    {
        switch (event.what_) {
            case HFP_AG_BTIF_INIT_EVT: HandleInit(event); break;
            case HFP_AG_BTIF_CLEANUP_EVT: HandleCleanup(event); break;
            case HFP_AG_BTIF_CONNECT_EVT: HandleConnect(event); break;
            case HFP_AG_BTIF_DISCONNECT_EVT: HandleDisconnect(event); break;
            case HFP_AG_BTIF_CONNECT_AUDIO_EVT: HandleConnectAudio(event); break;
            case HFP_AG_BTIF_DISCONNECT_AUDIO_EVT: HandleDisconnectAudio(event); break;
            case HFP_AG_BTIF_START_VR_EVT: HandleStartVr(event); break;
            case HFP_AG_BTIF_STOP_VR_EVT: HandleStopVr(event); break;
            case HFP_AG_BTIF_SET_VOLUME_EVT: HandleSetVolume(event); break;
            case HFP_AG_BTIF_COPS_RESPONSE_EVT: HandleCopsResponse(event); break;
            case HFP_AG_BTIF_CIND_RESPONSE_EVT: HandleCindResponse(event); break;
            case HFP_AG_BTIF_FORMATTED_AT_EVT: HandleFormattedAt(event); break;
            case HFP_AG_BTIF_AT_RESPONSE_EVT: HandleAtResponse(event); break;
            case HFP_AG_BTIF_CLCC_RESPONSE_EVT: HandleClccResponse(event); break;
            case HFP_AG_BTIF_PHONE_STATE_EVT: HandlePhoneState(event); break;
            case HFP_AG_BTIF_SET_ACTIVE_DEVICE_EVT: HandleSetActiveDevice(event); break;
            case HFP_AG_BTIF_SEND_BSIR_EVT: HandleSendBsir(event); break;
            case HFP_AG_BTIF_DEVICE_STATUS_EVT: HandleDeviceStatus(event); break;
            default: break;
        }
    }

    void ProcessStackUpEvent(const HfpAgMessage &event)
    {
        switch (event.what_) {
            case HFP_AG_SDP_DISCOVERY_RESULT_SUCCESS: HandleSdpResult(event, true); break;
            case HFP_AG_SDP_DISCOVERY_RESULT_FAIL: HandleSdpResult(event, false); break;
            case HFP_AG_CONNECT_REQUEST_EVT: HandleConnectRequest(event); break;
            case HFP_AG_CONNECTED_EVT: HandleConnected(event); break;
            case HFP_AG_CONNECT_FAILED_EVT: HandleConnectFailed(event); break;
            case HFP_AG_DISCONNECTED_EVT: HandleDisconnected(event); break;
            case HFP_AG_DISCONNECT_FAILED_EVT: HandleDisconnectFailed(event); break;
            case HFP_AG_DATA_AVAILABLE_EVT: HandleReadData(event); break;
            case HFP_AG_SLC_ESTABLISHED_EVT: HandleSlcEstablished(event); break;
            case HFP_AG_AUDIO_CONNECT_REQUEST_EVT: HandleAudioConnectRequest(event); break;
            case HFP_AG_AUDIO_CONNECTING_EVT: HandleAudioState(event, BTHF_AUDIO_STATE_CONNECTING); break;
            case HFP_AG_AUDIO_CONNECTED_EVT: HandleAudioState(event, BTHF_AUDIO_STATE_CONNECTED); break;
            case HFP_AG_AUDIO_CONNECT_FAILED_EVT: HandleAudioConnectFailed(event); break;
            case HFP_AG_AUDIO_DISCONNECTING_EVT: HandleAudioState(event, BTHF_AUDIO_STATE_DISCONNECTING); break;
            case HFP_AG_AUDIO_DISCONNECTED_EVT: HandleAudioState(event, BTHF_AUDIO_STATE_DISCONNECTED); break;
            case HFP_AG_AUDIO_DISCONNECT_FAILED_EVT: break;
            case HFP_AG_CONNECT_AUDIO_EVT: HandleConnectAudio(event); break;
            case HFP_AG_DISCONNECT_AUDIO_EVT: HandleDisconnectAudio(event); break;
            case HFP_AG_SETUP_CODEC_CVSD: HandleSetupCodec(event); break;
            case HFP_AG_CODEC_NEGOTIATION_FAILED: HandleConnectAudio(event); break;
            case HFP_AG_RETRY_CONNECT_AUDIO_EVT:
            case HFP_AG_CODEC_NEGOTIATED_EVT:
                HandleWbsNegotiated(event, BTHF_WBS_YES);
                break;
            default: break;
        }
    }

    void ProcessAtForwardEvent(const HfpAgMessage &event)
    {
        switch (event.what_) {
            case HFP_AG_CONTROL_OTHER_MODULES_EVT:
                HandleControlOtherModules(event);
                break;
            case HFP_AG_PROCESS_CKPD_EVT:
                HandleKeyPressed(event);
                break;
            default:
                break;
        }
    }

    void ProcessInternalTimeoutEvent(const HfpAgMessage &event)
    {
        switch (event.what_) {
            case HFP_AG_RING_TIMEOUT_EVT:
                HandleRingTimeout(event);
                break;
            case HFP_AG_GET_VOICE_NUMBER:
                break;
            case HFP_AG_REMOVE_STATE_MACHINE_EVT:
                break;
            default:
                break;
        }
    }

    void ProcessEvent(const HfpAgMessage &event)
    {
        HILOGI("[HFP AG] BtStackHfAgInterface::ProcessEvent event.what_:%{public}d", event.what_);
        switch (event.what_) {
            case HFP_AG_BTIF_INIT_EVT: case HFP_AG_BTIF_CLEANUP_EVT:
            case HFP_AG_BTIF_CONNECT_EVT: case HFP_AG_BTIF_DISCONNECT_EVT:
            case HFP_AG_BTIF_CONNECT_AUDIO_EVT: case HFP_AG_BTIF_DISCONNECT_AUDIO_EVT:
            case HFP_AG_BTIF_START_VR_EVT: case HFP_AG_BTIF_STOP_VR_EVT:
            case HFP_AG_BTIF_SET_VOLUME_EVT: case HFP_AG_BTIF_COPS_RESPONSE_EVT:
            case HFP_AG_BTIF_CIND_RESPONSE_EVT: case HFP_AG_BTIF_FORMATTED_AT_EVT:
            case HFP_AG_BTIF_AT_RESPONSE_EVT: case HFP_AG_BTIF_CLCC_RESPONSE_EVT:
            case HFP_AG_BTIF_PHONE_STATE_EVT: case HFP_AG_BTIF_SET_ACTIVE_DEVICE_EVT:
            case HFP_AG_BTIF_SEND_BSIR_EVT: case HFP_AG_BTIF_DEVICE_STATUS_EVT:
                ProcessFrameworkDownEvent(event);
                break;
            case HFP_AG_SDP_DISCOVERY_RESULT_SUCCESS: case HFP_AG_SDP_DISCOVERY_RESULT_FAIL:
            case HFP_AG_CONNECT_REQUEST_EVT: case HFP_AG_CONNECTED_EVT:
            case HFP_AG_CONNECT_FAILED_EVT: case HFP_AG_DISCONNECTED_EVT:
            case HFP_AG_DISCONNECT_FAILED_EVT: case HFP_AG_DATA_AVAILABLE_EVT:
            case HFP_AG_SLC_ESTABLISHED_EVT: case HFP_AG_AUDIO_CONNECT_REQUEST_EVT:
            case HFP_AG_AUDIO_CONNECTING_EVT: case HFP_AG_AUDIO_CONNECTED_EVT:
            case HFP_AG_AUDIO_CONNECT_FAILED_EVT: case HFP_AG_AUDIO_DISCONNECTING_EVT:
            case HFP_AG_AUDIO_DISCONNECTED_EVT: case HFP_AG_AUDIO_DISCONNECT_FAILED_EVT:
            case HFP_AG_CONNECT_AUDIO_EVT: case HFP_AG_DISCONNECT_AUDIO_EVT:
            case HFP_AG_SETUP_CODEC_CVSD: case HFP_AG_CODEC_NEGOTIATION_FAILED:
            case HFP_AG_RETRY_CONNECT_AUDIO_EVT: case HFP_AG_CODEC_NEGOTIATED_EVT:
                ProcessStackUpEvent(event);
                break;
            case HFP_AG_CONTROL_OTHER_MODULES_EVT: case HFP_AG_PROCESS_CKPD_EVT:
                ProcessAtForwardEvent(event);
                break;
            case HFP_AG_RING_TIMEOUT_EVT: case HFP_AG_GET_VOICE_NUMBER:
            case HFP_AG_REMOVE_STATE_MACHINE_EVT:
                ProcessInternalTimeoutEvent(event);
                break;
            default:
                break;
        }
    }

    bt_status_t Init(Callbacks *callbacks, int maxHfClients, bool inbandRingingEnabled) override
    {
        HILOGI("[HFP AG] Init maxHfClients=%{public}d, inband=%{public}d",
            maxHfClients, static_cast<int>(inbandRingingEnabled));
        if (callbacks == nullptr) {
            HILOGE("[HFP AG] Init failed: callbacks is null");
            return BT_STATUS_PARM_INVALID;
        }

        std::lock_guard<std::mutex> lock(stateMu_);
        if (initialized_) {
            HILOGW("[HFP AG] Init already done");
            return BT_STATUS_SUCCESS;
        }

        callbacks_ = callbacks;
        maxHfClients_ = maxHfClients;
        inbandRingingEnabled_ = inbandRingingEnabled;
        initialized_ = true;

        HfpAgProfile::RegisterService();
        EnsureDispatcher();
        return BT_STATUS_SUCCESS;
    }
    bt_status_t Connect(RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] Connect");
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }

        //通知到profile层，主动进行连接
        HfpAgMessage event(HFP_AG_BTIF_CONNECT_EVT);
        event.dev_ = bdAddr->ToString();
        HILOGI("[HFP AG] Connect: addr=%{public}s", GetEncryptAddr(event.dev_).c_str());
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t Disconnect(RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] Disconnect");
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }
        HfpAgMessage event(HFP_AG_BTIF_DISCONNECT_EVT);
        event.dev_ = bdAddr->ToString();
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t ConnectAudio(RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] ConnectAudio");
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }
        HfpAgMessage event(HFP_AG_BTIF_CONNECT_AUDIO_EVT);
        event.dev_ = bdAddr->ToString();
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t DisconnectAudio(RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] DisconnectAudio");
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }
        HfpAgMessage event(HFP_AG_BTIF_DISCONNECT_AUDIO_EVT);
        event.dev_ = bdAddr->ToString();
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t isNoiseReductionSupported(RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] isNoiseReductionSupported");
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }
        return BT_STATUS_SUCCESS;
    }
    bt_status_t isVoiceRecognitionSupported(RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] isVoiceRecognitionSupported");
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }

        std::lock_guard<std::recursive_mutex> lock(profilesMu_);
        HfpAgProfile *profile = FindProfile(*bdAddr);
        if (profile == nullptr) {
            HILOGW("[HFP AG] isVoiceRecognitionSupported: profile null for %{public}s",
                GetEncryptAddr(bdAddr->ToString()).c_str());
            return BT_STATUS_FAIL;
        }

        int ret = profile->IsVoiceRecognitionSupported();
        if (ret != 0) {
            return BT_STATUS_FAIL;
        }

        return BT_STATUS_SUCCESS;
    }
    bt_status_t StartVoiceRecognition(RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] StartVoiceRecognition");
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }

        //开始打开语音识别
        HfpAgMessage event(HFP_AG_BTIF_START_VR_EVT);
        event.dev_ = bdAddr->ToString();
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t StopVoiceRecognition(RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] StopVoiceRecognition");
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }

        //关闭语音识别
        HfpAgMessage event(HFP_AG_BTIF_STOP_VR_EVT);
        event.dev_ = bdAddr->ToString();
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t VolumeControl(bthf_volume_type_t type, int volume, RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] VolumeControl, type=%{public}d, volume=%{public}d",
            static_cast<int>(type), volume);
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }

        HfpAgMessage event(HFP_AG_BTIF_SET_VOLUME_EVT);
        event.arg1_ = static_cast<int>(type);
        event.arg3_ = volume;
        event.dev_ = bdAddr->ToString();
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t DeviceStatusNotification(bthf_network_state_t ntkState, bthf_service_type_t svcType,
        int signal, int battChg, RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] DeviceStatusNotification, ntk=%{public}d, svc=%{public}d, signal=%{public}d, "
            "batt=%{public}d",
            static_cast<int>(ntkState), static_cast<int>(svcType), signal, battChg);
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }
        HfpAgMessage event(HFP_AG_BTIF_DEVICE_STATUS_EVT);
        event.arg1_ = static_cast<int>(ntkState);
        event.arg3_ = static_cast<int>(svcType);
        event.str_   = std::to_string(signal) + "," + std::to_string(battChg);
        event.dev_ = bdAddr->ToString();
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t CopsResponse(const char *cops, RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] CopsResponse, cops:%{public}s", cops != nullptr ? cops : "(null)");
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }
        if (cops == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }

        HfpAgMessage event(HFP_AG_BTIF_COPS_RESPONSE_EVT);
        event.str_ = cops;
        event.dev_ = bdAddr->ToString();
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t CindResponse(int svc, int numActive, int numHeld,
                             bthf_call_state_t callSetup, int signal,
                             int roam, int battChg, RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] CindResponse, svc:%{public}d, numActive:%{public}d, numHeld:%{public}d, "
               "callSetup:%{public}d, signal:%{public}d, roam:%{public}d, battChg:%{public}d",
            svc, numActive, numHeld, callSetup, signal, roam, battChg);
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }

        HfpAgMessage event(HFP_AG_BTIF_CIND_RESPONSE_EVT);
        event.arg1_  = svc;
        event.arg3_  = static_cast<int>(callSetup);
        event.dev_   = bdAddr->ToString();
        event.str_   = std::to_string(numActive) + "," + std::to_string(numHeld) + "," + std::to_string(signal) + ","
            + std::to_string(roam) + "," + std::to_string(battChg);
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t FormattedAtResponse(const char *rsp, RawAddress *bdAddr) override
    {
        if (rsp == nullptr) {
            HILOGW("[HFP AG] FormattedAtResponse: rsp is null");
            return BT_STATUS_PARM_INVALID;
        }
        if (strlen(rsp) == 0) {
            HILOGW("[HFP AG] FormattedAtResponse: rsp is empty string");
        }
        HILOGI("[HFP AG] FormattedAtResponse, rspLen=%{public}zu", strlen(rsp));
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }

        HfpAgMessage event(HFP_AG_BTIF_FORMATTED_AT_EVT);
        event.str_ = rsp;
        event.dev_ = bdAddr->ToString();
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t AtResponse(bthf_at_response_t responseCode, int errorCode, RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] AtResponse, code=%{public}d, error=%{public}d",
            static_cast<int>(responseCode), errorCode);
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }

        HfpAgMessage event(HFP_AG_BTIF_AT_RESPONSE_EVT);
        event.arg1_ = static_cast<int>(responseCode);
        event.arg3_ = errorCode;
        event.dev_ = bdAddr->ToString();
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t ClccResponse(int index, bthf_call_direction_t dir,
                             bthf_call_state_t state, bthf_call_mode_t mode,
                             bthf_call_mpty_type_t mpty, const char *number,
                             bthf_call_addrtype_t type, RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] ClccResponse, index:%{public}d, dir:%{public}d, state:%{public}d, "
               "mode:%{public}d, mpty:%{public}d, numberLen=%{public}zu, type:%{public}d",
            index, dir, state, mode, mpty, (number != nullptr) ? strlen(number) : 0, type);
        if (number == nullptr) {
            HILOGW("[HFP AG] ClccResponse: number is null, will use empty string");
        }
        if (index < 0) {
            HILOGW("[HFP AG] ClccResponse: invalid index %{public}d", index);
        }
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }

        HfpAgMessage event(HFP_AG_BTIF_CLCC_RESPONSE_EVT);
        event.call_.index = index;
        event.call_.dir = static_cast<uint8_t>(dir);
        event.call_.state = static_cast<uint8_t>(state);
        event.call_.mode = static_cast<uint8_t>(mode);
        event.call_.mpty = static_cast<uint8_t>(mpty);
        event.call_.type = static_cast<uint8_t>(type);
        event.call_.number = number ? number : "";
        event.dev_ = bdAddr->ToString();
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t PhoneStateChange(int numActive, int numHeld,
                                 bthf_call_state_t callState,
                                 const char *number, bthf_call_addrtype_t type,
                                 const char *name, RawAddress *bdAddr) override
    {
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }

        HfpAgMessage event(HFP_AG_BTIF_PHONE_STATE_EVT);
        event.state_.activeNum = numActive;
        event.state_.heldNum = numHeld;
        event.state_.callState = static_cast<int>(callState);
        event.state_.number = number ? number : "";
        event.state_.type = static_cast<int>(type);
        event.state_.name = name ? name : "";
        event.dev_ = bdAddr->ToString();
        HILOGI("[HFP AG] PhoneStateChange, active=%{public}d, held=%{public}d, state=%{public}d, "
               "numberLen=%{public}zu, type=%{public}d, nameLen=%{public}zu, addr=%{public}s",
            event.state_.activeNum, event.state_.heldNum, event.state_.callState,
            event.state_.number.length(), event.state_.type, event.state_.name.length(),
            GetEncryptAddr(event.dev_).c_str());
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    void Cleanup() override
    {
        HILOGI("[HFP AG] Cleanup");
        std::shared_ptr<utility::Dispatcher> disp;
        std::map<ProfileKey, std::unique_ptr<HfpAgProfile>> oldProfiles;
        std::map<RawAddress, BtProfileProto> oldAddrProto;
        {
            std::lock_guard<std::mutex> lock(stateMu_);
            if (!initialized_) {
                HILOGW("[HFP AG] Cleanup skipped: not initialized");
                return;
            }
            HfpAgProfile::DeregisterService();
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
                HILOGW("[HFP AG] Cleanup skipped: re-initialized during stop");
                return;
            }
            callbacks_ = nullptr;
            maxHfClients_ = 1;
            inbandRingingEnabled_ = false;
            {
                std::lock_guard<std::recursive_mutex> lockP(profilesMu_);
                profiles_.clear();
                addrProto_.clear();
            }
        }
    }
    bt_status_t SetScoAllowed(bool value) override
    {
        HILOGI("[HFP AG] SetScoAllowed, value=%{public}d", static_cast<int>(value));
        return BT_STATUS_SUCCESS;
    }
    bt_status_t SendBsir(bool value, RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] SendBsir, value=%{public}d", static_cast<int>(value));
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }

        HfpAgMessage event(HFP_AG_BTIF_SEND_BSIR_EVT);
        event.arg1_ = value ? HFP_AG_INBAND_RING_ENABLE : HFP_AG_INBAND_RING_DISABLE;
        event.dev_ = bdAddr->ToString();
        return PostEvent(event) ? BT_STATUS_SUCCESS : BT_STATUS_BUSY;
    }
    bt_status_t SetActiveDevice(RawAddress *bdAddr) override
    {
        HILOGI("[HFP AG] SetActiveDevice");
        if (!initialized_) {
            return BT_STATUS_NOT_READY;
        }
        if (bdAddr == nullptr) {
            return BT_STATUS_PARM_INVALID;
        }

        //同步设置当前活跃设备
        std::string newAddress = bdAddr->ToString();
        HfpAgProfile::SetActiveDevice(newAddress);

        return BT_STATUS_SUCCESS;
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
            dispatcher_ = std::make_shared<utility::Dispatcher>(AG_DISPATCHER_THREAD_NAME);
            dispatcher_->Initialize();
            HILOGI("[HFP AG] dispatcher thread '%{public}s' started", AG_DISPATCHER_THREAD_NAME);
        }
        return dispatcher_;
    }

    bool PostEvent(const OHOS::bluetooth::HfpAgMessage &event)
    {
        if (!initialized_.load()) {
            HILOGE("[HFP AG] PostEvent: btif not init");
            return false;
        }
        std::lock_guard<std::mutex> lock(dispatcherMu_);
        if (!initialized_.load() || dispatcher_ == nullptr) {
            if (!initialized_.load()) {
                HILOGE("[HFP AG] PostEvent: btif not init");
                return false;
            }
            dispatcher_ = std::make_shared<utility::Dispatcher>(AG_DISPATCHER_THREAD_NAME);
            dispatcher_->Initialize();
            HILOGI("[HFP AG] dispatcher thread '%{public}s' started", AG_DISPATCHER_THREAD_NAME);
        }
        if (dispatcher_ == nullptr) {
            return false;
        }
        return dispatcher_->PostTask([this, e = event]() {
            ProcessEvent(e);
        });
    }

private:
    void HandleInit(const HfpAgMessage &event)
    {
        (void)event;
    }

    void HandleCleanup(const HfpAgMessage &event)
    {
        (void)event;
    }

    void HandleConnect(const HfpAgMessage &event)
    {
        HILOGI("[HFP AG] HandleConnect");
        HfpAgProfile *profile = GetOrCreateProfile(ParseRawAddress(event.dev_), event.proto_);
        if (profile == nullptr) {
            HILOGW("[HFP AG] DoConnect: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        HILOGI("[HFP AG] HandleConnect: eventAddr=%{public}s profileAddr=%{public}s",
            GetEncryptAddr(event.dev_).c_str(), GetEncryptAddr(profile->GetAddress()).c_str());
        profile->Init();
        profile->DoServiceDiscovery(HFP_AG_INITIATOR);
    }

    void HandleDisconnect(const HfpAgMessage &event)
    {
        HILOGI("[HFP AG] HandleDisconnect");
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleDisconnect: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        profile->ReleaseDataConnection();
        // Don't remove the profile here; wait for the RFCOMM disconnect-complete callback.
        // HandleDisconnected will then uniformly remove the profile and report DISCONNECTED.
    }

    void HandleConnectAudio(const HfpAgMessage &event)
    {
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleConnectAudio: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        //开始编解码协商和音频连接
        profile->SetupCodecConnection();

        //接收到对端codec请求协商后，是否需要回调
    }

    void HandleDisconnectAudio(const HfpAgMessage &event)
    {
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleDisconnectAudio: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        profile->ReleaseAudioConnection();
    }

    void HandleStartVr(const HfpAgMessage &event)
    {
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleStartVr: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        //打开语音识别
        profile->ActivateVoiceRecognition();
    }

    void HandleStopVr(const HfpAgMessage &event)
    {
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleStopVr: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        //关闭语音识别
        profile->DeactivateVoiceRecognition();
    }

    void HandleSetVolume(const HfpAgMessage &event)
    {
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleSetVolume: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        //调整麦克风和扬声器音量
        if (event.arg1_ == BTHF_VOLUME_TYPE_SPK) {
            //设置扬声器音量
            profile->SetSpeakerVolume(event.arg3_);
        } else if (event.arg1_ == BTHF_VOLUME_TYPE_MIC) {
            //设置麦克风音量
            profile->SetMicrophoneGain(event.arg3_);
        }
    }

    void HandleCopsResponse(const HfpAgMessage &event)
    {
        HILOGI("[HFP AG] BtStackHfAgInterface::HandleCopsResponse event.str_:%{public}s", event.str_.c_str());
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleCopsResponse: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        //响应AT+COPS查询
        std::string networkOperator = event.str_;
        profile->ReportCurrentNetworkOperator(networkOperator);
    }

    static int ComputeCallSetupState(int rawCallsetup)
    {
        switch (rawCallsetup) {
            case HFP_AG_CALLSETUP_INCOMING:
            case HFP_AG_CALLSETUP_WAITING:
            case BTHF_CALL_STATE_WAITING:
                return HFP_AG_CALLSETUP_INCOMING;
            case HFP_AG_CALLSETUP_OUTGOING:
                return HFP_AG_CALLSETUP_OUTGOING;
            case HFP_AG_CALLSETUP_ALERTING:
                return HFP_AG_CALLSETUP_ALERTING;
            case HFP_AG_CALLSETUP_NONE:
                return HFP_AG_CALLSETUP_NONE;
            default:
                HILOGW("[HFP AG] ComputeCallSetupState: unknown rawCallsetup=%{public}d", rawCallsetup);
                return HFP_AG_CALLSETUP_NONE;
        }
    }

    static int ComputeCallHeldState(int rawCallheld, int call)
    {
        if (rawCallheld == HFP_AG_CALLHELD_INACTIVE) {
            return HFP_AG_CALLHELD_INACTIVE;
        } else if (rawCallheld > HFP_AG_CALLHELD_INACTIVE && call > 0) {
            return HFP_AG_CALLHELD_ACTIVE;
        } else if (rawCallheld > HFP_AG_CALLHELD_INACTIVE && call == 0) {
            return HFP_AG_CALLHELD_NOACTIVE;
        }
        return HFP_AG_CALLHELD_INACTIVE;
    }

    static bool ParseCindString(const std::string &str, int &call, int &callheld,
                                int &signal, int &roam, int &battery)
    {
        if (str.empty()) {
            return true;
        }
        std::stringstream ss(str);
        std::string token;
        if (std::getline(ss, token, ',')) { call = SafeStoi(token); }
        if (std::getline(ss, token, ',')) { callheld = SafeStoi(token); }
        if (std::getline(ss, token, ',')) { signal = SafeStoi(token); }
        if (std::getline(ss, token, ',')) { roam = SafeStoi(token); }
        if (std::getline(ss, token, ',')) { battery = SafeStoi(token); }
        return true;
    }

    void HandleCindResponse(const HfpAgMessage &event)
    {
        HILOGI("[HFP AG] HandleCindResponse arg1:%{public}d, arg3:%{public}d, str:%{public}s",
            event.arg1_, event.arg3_, event.str_.c_str());
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleCindResponse: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }

        int call = 0;
        int callheld = 0;
        int signal = 0;
        int roam = 0;
        int battery = 0;
        (void)ParseCindString(event.str_, call, callheld, signal, roam, battery);

        call = (call > 0) ? HFP_AG_CALL_ACTIVE : HFP_AG_CALL_INACTIVE;
        int callsetup = ComputeCallSetupState(event.arg3_);
        callheld = ComputeCallHeldState(callheld, call);

        HfpAgProfile::CindIndicators indicators = {event.arg1_, call, callsetup, callheld, signal, roam, battery};
        profile->ReportIndicators(indicators);
    }

    void HandleFormattedAt(const HfpAgMessage &event)
    {
        HILOGI("[HFP AG] BtStackHfAgInterface::HandleFormattedAt atCmdLen=%{public}zu", event.str_.length());
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleFormattedAt: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        //发送格式化的后的信令字符串
        profile->FormattedAtResponse(event.str_);
    }

    void HandleAtResponse(const HfpAgMessage &event)
    {
        HILOGI("[HFP AG] BtStackHfAgInterface::HandleAtResponse code=%{public}d, errorCode=%{public}d",
            event.arg1_, event.arg3_);
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleAtResponse: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        //发送结果码和对应的错误码
        profile->AtResponse(event.arg1_, event.arg3_);
    }

    void HandleClccResponse(const HfpAgMessage &event)
    {
        HILOGI("[HFP AG] index:%{public}d, dir:%{public}d, state:%{public}d, mode:%{public}d, "
               "mpty:%{public}d, type:%{public}d, numberLen=%{public}zu",
            event.call_.index, event.call_.dir, event.call_.state, event.call_.mode,
            event.call_.mpty, event.call_.type, event.call_.number.length());
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleClccResponse: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        //响应AT+CLCC查询
        profile->ReportCurrentCallList(event.call_);
    }

    void HandlePhoneState(const HfpAgMessage &event)
    {
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandlePhoneState: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        //电话状态变更通知
        //第一次检测到active call时，确保设置active device
        if (event.state_.callState == HFP_AG_CALL_STATE_ACTIVE ||
            event.state_.callState == HFP_AG_CALL_STATE_INCOMING) {
            HILOGI("[HFP AG] BtStackHfAgInterface::HandlePhoneState SetActiveDevice");
            HfpAgProfile::SetActiveDevice(event.dev_);
        }
        profile->PhoneStateChange(event.state_);
    }

    void HandleSetActiveDevice(const HfpAgMessage &event)
    {
        //设置当前活跃设备
        HfpAgProfile::SetActiveDevice(event.dev_);
    }

    void HandleSendBsir(const HfpAgMessage &event)
    {
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleSendBsir: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        //1表示带内振铃，0本地振铃
        profile->SetInbandRingTone(event.arg1_);
    }

    void HandleDeviceStatus(const HfpAgMessage &event)
    {
        HILOGI("[HFP AG] HandleDeviceStatus arg1:%{public}d, arg3:%{public}d, str:%{public}s",
            event.arg1_, event.arg3_, event.str_.c_str());
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleDeviceStatus: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }

        int signal = 0;
        int battery = 0;
        if (!event.str_.empty()) {
            std::stringstream ss(event.str_);
            std::string token;
            if (std::getline(ss, token, ',')) {
                signal = SafeStoi(token);
            }
            if (std::getline(ss, token, ',')) {
                battery = SafeStoi(token);
            }
        }
        //网络服务
        profile->ReportRegistrationStatus(event.arg1_);
        //漫游
        profile->ReportRoamingState(event.arg3_);
        //信号
        profile->ReportSignalStrength(signal);
        //电量
        profile->ReportBatteryLevel(battery);
    }

    // ---- 上行处理：将 stack 事件通过 Callbacks 抛回 framework ----

    void HandleConnectRequest(const HfpAgMessage &event)
    {
        //被连接
        RawAddress addr = ParseRawAddress(event.dev_);
        HfpAgProfile *profile = FindProfile(addr, event.proto_);
        if (profile == nullptr) {
            // HFP 1.8 section 4.3: the HF may initiate the connection, so the
            // AG has to create the session on the incoming RFCOMM channel.
            // This is the normal flow for an Audio Gateway - the HF finds the
            // AG's service record, opens the RFCOMM channel and the AG has to
            // drive the SLC on it. Dropping the request here ("profile null")
            // left the incoming channel accepted by the RFCOMM layer but no
            // profile, no AT exchange and no SLC.
            profile = GetOrCreateProfile(addr, event.proto_);
            if (profile != nullptr) {
                // The remote address has to be known by the data/audio
                // connections before the session is used, Init() does that.
                profile->Init();
            }
        }
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleConnectRequest: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        profile->DoServiceDiscovery(HFP_AG_ACCEPTOR, event.arg1_);

        if (callbacks_ == nullptr) {
            HILOGE("[HFP AG] callbacks_ is null");
            return;
        }
        callbacks_->ConnectionStateCallback(BTHF_CONNECTION_STATE_CONNECTING, &addr);
    }

    void HandleConnected(const HfpAgMessage &event)
    {
        //协议栈返回rfcomm连接成功
        if (callbacks_ == nullptr) {
            HILOGE("[HFP AG] callbacks_ is null");
            return;
        }
        RawAddress addr = ParseRawAddress(event.dev_);
        callbacks_->ConnectionStateCallback(BTHF_CONNECTION_STATE_CONNECTED, &addr);
    }

    void HandleConnectFailed(const HfpAgMessage &event)
    {
        //通知清理
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleConnectFailed: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        profile->RemoveRemoteScnLoging();
        /* The connect failed, so Disconnect() is never called and the service
         * security registered for the outgoing RFCOMM channel would stay in the
         * GAP list. Release it before the state is reported: a leftover
         * registration is matched before the next one is created and keeps its
         * old security mode. */
        profile->ReleaseServiceSecurity();

        if (callbacks_ == nullptr) {
            HILOGE("[HFP AG] callbacks_ is null");
            return;
        }
        RawAddress addr = ParseRawAddress(event.dev_);
        // SDP/RFCOMM 连接失败等同于断开态
        callbacks_->ConnectionStateCallback(BTHF_CONNECTION_STATE_DISCONNECTED, &addr);
        // 删除 profile 实例，避免下次重连时复用残留状态
        RemoveProfile(ParseRawAddress(event.dev_));
    }

    void HandleDisconnected(const HfpAgMessage &event)
    {
        //通知清理
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleDisconnected: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        profile->RemoveRemoteScnLoging();
        /* The peer closed the session on its own, Disconnect() is not called
         * and the registration is still owned by this side. */
        profile->ReleaseServiceSecurity();

        if (callbacks_ == nullptr) {
            HILOGE("[HFP AG] callbacks_ is null");
            return;
        }
        RawAddress addr = ParseRawAddress(event.dev_);
        callbacks_->ConnectionStateCallback(BTHF_CONNECTION_STATE_DISCONNECTED, &addr);
        // 删除 profile 实例，避免下次重连时复用残留状态
        RemoveProfile(ParseRawAddress(event.dev_));
    }

    void HandleDisconnectFailed(const HfpAgMessage &event)
    {
        if (callbacks_ == nullptr) {
            HILOGE("[HFP AG] callbacks_ is null");
            return;
        }
        RawAddress addr = ParseRawAddress(event.dev_);
        callbacks_->ConnectionStateCallback(BTHF_CONNECTION_STATE_DISCONNECTED, &addr);
    }

    void HandleSlcEstablished(const HfpAgMessage &event)
    {
        //通知AG底层开始slc完成后处理
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleSlcEstablished: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        profile->ProcessSlcEstablished();

        //回调通知slc完成
        if (callbacks_ == nullptr) {
            HILOGE("[HFP AG] callbacks_ is null");
            return;
        }
        RawAddress addr = ParseRawAddress(event.dev_);
        callbacks_->ConnectionStateCallback(BTHF_CONNECTION_STATE_SLC_CONNECTED, &addr);
    }

    void HandleAudioConnectRequest(const HfpAgMessage &event)
    {
        //接到sco连接请求
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleAudioConnectRequest: profile null for %{public}s",
                GetEncryptAddr(event.dev_).c_str());
            return;
        }
        profile->ProcessAudioConnectRequest();

        if (callbacks_ == nullptr) {
            HILOGE("[HFP AG] callbacks_ is null");
            return;
        }
        RawAddress addr = ParseRawAddress(event.dev_);
        callbacks_->AudioStateCallback(BTHF_AUDIO_STATE_CONNECTING, &addr);
    }

    void HandleAudioState(const HfpAgMessage &event, bthf_audio_state_t state)
    {
        HILOGI("[HFP AG] BtStackHfAgInterface::HandleAudioState state:%{public}d", state);
        if (callbacks_ == nullptr) {
            HILOGE("[HFP AG] callbacks_ is null");
            return;
        }
        RawAddress addr = ParseRawAddress(event.dev_);
        callbacks_->AudioStateCallback(state, &addr);

        //成功上报协商编解码，需要profile中有个函数范湖当前使用编码格式
        if (state == BTHF_AUDIO_STATE_CONNECTED) {
            HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
            if (profile == nullptr) {
                HILOGW("[HFP AG] HandleWbsNegotiated: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
                return;
            }
            if (profile->GetCurrCodec() == HFP_AG_CODEC_CVSD) {
                //编解码cvsd格式
                callbacks_->WbsCallback(BTHF_WBS_NO, &addr);
            } else {
                //编解码msbc格式
                callbacks_->WbsCallback(BTHF_WBS_YES, &addr);
            }
        }
    }

    void HandleAudioConnectFailed(const HfpAgMessage &event)
    {
        if (callbacks_ == nullptr) {
            HILOGE("[HFP AG] callbacks_ is null");
            return;
        }
        RawAddress addr = ParseRawAddress(event.dev_);
        callbacks_->AudioStateCallback(BTHF_AUDIO_STATE_DISCONNECTED, &addr);
    }

    void HandleWbsNegotiated(const HfpAgMessage &event, bthf_wbs_config_t wbs)
    {
        //开始建立sco
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleWbsNegotiated: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        profile->EstablishAudioConnection();
    }

    void HandleSetupCodec(const HfpAgMessage &event)
    {
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleSetupCodec: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        //退步重新以cvsd编解码协商
        profile->SetupCodecCvsd();
    }

    void HandleSdpResult(const HfpAgMessage &event, bool /*success*/)
    {
        HILOGI("[HFP AG] SDP discovery result for %{public}s: %{public}s",
            GetEncryptAddr(event.dev_).c_str(), event.what_ == HFP_AG_SDP_DISCOVERY_RESULT_SUCCESS ? "ok" : "fail");
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (event.what_ == HFP_AG_SDP_DISCOVERY_RESULT_SUCCESS) {
            if (profile == nullptr) {
                HILOGE("[HFP AG] profile is null");
                return;
            }
            if (profile->ServiceDiscoveryResult() == OHOS::bluetooth::HFP_AG_SUCCESS) {
                // The discovered record decides the protocol of the session,
                // keep the address index in sync so that the later events
                // reach the right session.
                UpdateProfileProto(ParseRawAddress(event.dev_), profile->GetProto());
                // 发现成功：后续由 RFCOMM/SLC 流程推进，不能再通知断开
                return;
            }
            HILOGE("[HFP AG] SDP discovery failed, notify disconnect");
        }
        // SDP 发现失败：通知 framework 断开，状态机才能从 Connecting 退出来
        if (profile != nullptr) {
            profile->RemoveRemoteScnLoging();
            RemoveProfile(ParseRawAddress(event.dev_));
        }
        if (callbacks_ == nullptr) {
            HILOGE("[HFP AG] callbacks_ is null");
            return;
        }
        RawAddress addr = ParseRawAddress(event.dev_);
        callbacks_->ConnectionStateCallback(BTHF_CONNECTION_STATE_DISCONNECTED, &addr);
    }

    void HandleReadData(const HfpAgMessage &event)
    {
        HILOGI("[HFP AG] BtStackHfAgInterface::HandleReadData address:%{public}s", GetEncryptAddr(event.dev_).c_str());
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGE("[HFP AG] profile is null");
            return;
        }
        profile->ReadData();
    }

    void HandleKeyPressed(const HfpAgMessage &event)
    {
        if (callbacks_ == nullptr) {
            HILOGE("[HFP AG] callbacks_ is null");
            return;
        }
        RawAddress addr = ParseRawAddress(event.dev_);
        callbacks_->KeyPressedCallback(&addr);
    }

    void HandleRingTimeout(const HfpAgMessage &event)
    {
        HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
        if (profile == nullptr) {
            HILOGW("[HFP AG] HandleRingTimeout: profile null for %{public}s", GetEncryptAddr(event.dev_).c_str());
            return;
        }
        //循环开启响铃
        profile->SendRingAndClip();
    }

    void HandleCallControl(const HfpAgMessage &event, RawAddress &addr)
    {
        switch (event.type_) {
            case HFP_AG_MSG_TYPE_ANSWER_CALL:
                callbacks_->AnswerCallCallback(&addr);
                break;
            case HFP_AG_MSG_TYPE_HANGUP_CALL:
                callbacks_->HangupCallCallback(&addr);
                break;
            case HFP_AG_MSG_TYPE_DIAL_CALL: {
                HILOGI("[HFP AG] HandleCallControl HFP_AG_MSG_TYPE_DIAL_CALL");
                std::string number = event.str_;
                callbacks_->DialCallCallback(number.data(), &addr);
                break;
            }
            case HFP_AG_MSG_TYPE_SEND_DTMF:
                callbacks_->DtmfCmdCallback(static_cast<char>(event.arg1_), &addr);
                break;
            case HFP_AG_MSG_TYPE_AT_CHLD:
                callbacks_->AtChldCallback(
                    static_cast<bthf_chld_type_t>(event.arg1_), &addr);
                break;
            default:
                break;
        }
    }

    void HandleDeviceControl(const HfpAgMessage &event, RawAddress &addr)
    {
        switch (event.type_) {
            case HFP_AG_MSG_TYPE_VOLUME_CHANGED:
                callbacks_->VolumeControlCallback(
                    static_cast<bthf_volume_type_t>(event.arg1_),
                    event.arg3_, &addr);
                break;
            case HFP_AG_MSG_TYPE_NOISE_REDUCTION:
                callbacks_->NoiseReductionCallback(
                    static_cast<bthf_nrec_t>(event.arg1_), &addr);
                break;
            case HFP_AG_MSG_TYPE_VR_CHANGED:
                callbacks_->VoiceRecognitionCallback(
                    static_cast<bthf_vr_state_t>(event.arg1_), &addr);
                break;
            default:
                break;
        }
    }

    void HandleAtQuery(const HfpAgMessage &event, RawAddress &addr)
    {
        switch (event.type_) {
            case HFP_AG_MSG_TYPE_SUBSCRIBER_NUMBER_REQUEST:
                callbacks_->AtCnumCallback(&addr);
                break;
            case HFP_AG_MSG_TYPE_AT_CIND:
                HILOGI("[HFP AG] HandleAtQuery HFP_AG_MSG_TYPE_AT_CIND");
                callbacks_->AtCindCallback(&addr);
                break;
            case HFP_AG_MSG_TYPE_AT_COPS:
                callbacks_->AtCopsCallback(&addr);
                break;
            case HFP_AG_MSG_TYPE_AT_CLCC:
                callbacks_->AtClccCallback(&addr);
                break;
            default:
                break;
        }
    }

    void HandleAtCommand(const HfpAgMessage &event, RawAddress &addr)
    {
        switch (event.type_) {
            case HFP_AG_MSG_TYPE_KEY_PRESSED:
                callbacks_->KeyPressedCallback(&addr);
                break;
            case HFP_AG_MSG_TYPE_AT_BIND: {
                std::string ind = event.str_;
                callbacks_->AtBindCallback(ind.data(), &addr);
                break;
            }
            case HFP_AG_MSG_TYPE_AT_BIEV:
                callbacks_->AtBievCallback(
                    static_cast<bthf_hf_ind_type_t>(event.arg1_),
                    event.arg3_, &addr);
                break;
            case HFP_AG_MSG_TYPE_AT_BIA: {
                HfpAgProfile *profile = FindProfile(ParseRawAddress(event.dev_));
                if (profile != nullptr) {
                    profile->ProcessBia(
                        event.data_.service, event.data_.roam, event.data_.signal, event.data_.battery);
                }
                callbacks_->AtBiaCallback(event.data_.service, event.data_.roam,
                    event.data_.signal, event.data_.battery, &addr);
                break;
            }
            case HFP_AG_MSG_TYPE_AT_UNKNOWN: {
                std::string at = event.str_;
                callbacks_->UnknownAtCallback(at.data(), &addr);
                break;
            }
            default:
                break;
        }
    }

    void HandleControlOtherModules(const HfpAgMessage &event)
    {
        HILOGI("[HFP AG] HandleControlOtherModules addr:%{public}s, type:%{public}d",
            GetEncryptAddr(event.dev_).c_str(), event.type_);
        if (callbacks_ == nullptr) {
            HILOGE("[HFP AG] callbacks_ is null");
            return;
        }
        RawAddress addr = ParseRawAddress(event.dev_);
        switch (event.type_) {
            case HFP_AG_MSG_TYPE_ANSWER_CALL:
            case HFP_AG_MSG_TYPE_HANGUP_CALL:
            case HFP_AG_MSG_TYPE_DIAL_CALL:
            case HFP_AG_MSG_TYPE_SEND_DTMF:
            case HFP_AG_MSG_TYPE_AT_CHLD:
                HandleCallControl(event, addr);
                break;
            case HFP_AG_MSG_TYPE_VOLUME_CHANGED:
            case HFP_AG_MSG_TYPE_NOISE_REDUCTION:
            case HFP_AG_MSG_TYPE_VR_CHANGED:
                HandleDeviceControl(event, addr);
                break;
            case HFP_AG_MSG_TYPE_SUBSCRIBER_NUMBER_REQUEST:
            case HFP_AG_MSG_TYPE_AT_CIND:
            case HFP_AG_MSG_TYPE_AT_COPS:
            case HFP_AG_MSG_TYPE_AT_CLCC:
                HandleAtQuery(event, addr);
                break;
            case HFP_AG_MSG_TYPE_KEY_PRESSED:
            case HFP_AG_MSG_TYPE_AT_BIND:
            case HFP_AG_MSG_TYPE_AT_BIEV:
            case HFP_AG_MSG_TYPE_AT_BIA:
            case HFP_AG_MSG_TYPE_AT_UNKNOWN:
                HandleAtCommand(event, addr);
                break;
            default:
                HILOGW("[HFP AG] unhandled CONTROL_OTHER_MODULES type=%{public}d",
                    event.type_);
                break;
        }
    }

    /// 事件分发线程
    mutable std::shared_ptr<utility::Dispatcher> dispatcher_;
    mutable std::mutex dispatcherMu_ {};

    std::mutex stateMu_ {};
    std::atomic<bool> initialized_ {false};
    Callbacks *callbacks_ {nullptr};
    int maxHfClients_ {1};
    bool inbandRingingEnabled_ {false};

    // 多设备配置文件实例管理
    using ProfileKey = std::pair<RawAddress, BtProfileProto>;
    mutable std::recursive_mutex profilesMu_;
    std::map<ProfileKey, std::unique_ptr<HfpAgProfile>> profiles_;
    std::map<RawAddress, BtProfileProto> addrProto_;
};

static BtStackHfAgInterface g_hfAgInterface;

}  // namespace

}  // namespace headset
}  // namespace bluetooth

const void *ProfileInterfaces::GetHfpAg()
{
    return &bluetooth::headset::g_hfAgInterface;
}

namespace bluetooth {
namespace headset {

std::shared_ptr<utility::Dispatcher> BtifGetHfpAgDispatcher()
{
    return g_hfAgInterface.GetDispatcher();
}

void BtifPostHfpAgEvent(const OHOS::bluetooth::HfpAgMessage &event)
{
    g_hfAgInterface.PostEvent(event);
}

}  // namespace headset
}  // namespace bluetooth

