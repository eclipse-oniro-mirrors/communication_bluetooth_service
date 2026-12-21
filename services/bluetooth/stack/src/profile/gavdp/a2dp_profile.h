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

#ifndef A2DP_PROFILE_H
#define A2DP_PROFILE_H

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "a2dp_codec_status.h"
#include "a2dp_def.h"
#include "a2dp_profile_peer.h"
#include "a2dp_sdp.h"
#include "base_def.h"
#include "btstack.h"
#include "codec/a2dp_codec_constant.h"
#include "gap_if.h"
#include "message.h"
#include "queue.h"
#include "timer.h"

namespace OHOS {
namespace bluetooth {
class GAVDP_LOCAL A2dpProfileObserver {
public:

    virtual void OnConnectStateChanged(const BtAddr &addr, const int state, void *context) = 0;

    virtual void OnCodecStateChanged(const BtAddr &addr, const A2dpSrcCodecStatus codecInfo, void *context) = 0;

    virtual void OnAudioStateChanged(const BtAddr &addr, const int state, void *context) = 0;

    virtual ~A2dpProfileObserver() = default;
};

class GAVDP_LOCAL A2dpProfile {
public:

    explicit A2dpProfile(const uint8_t role);

    virtual ~A2dpProfile();

    void Enable();

    void Disable();

    int Connect(const BtAddr &device);

    int Disconnect(const BtAddr &device);

    int Stop(const uint16_t handle, const bool suspend);

    int Start(const uint16_t handle);

    int Close(const uint16_t handle);

    bool HasStreaming();

    bool HasOpen();

    void SetDisableTag(bool tag);

    bool GetDisableTag();

    void CloseAll();

    int CloseRsp(const uint16_t handle, const uint8_t errorCode) const;

    static int SendDelay(const uint16_t handle, const uint16_t delayValue);

    int Reconfigure(const uint16_t handle, uint8_t *codecInfo) const;

    void RegisterObserver(A2dpProfileObserver *observer);

    void ProcessSDPCallback(const BtAddr &addr, uint8_t result);

    uint8_t GetRole() const;

    static void DeregisterObserver(A2dpProfileObserver *observer);

    bool DeletePeer(const BtAddr &peerAddress);

    void StartSdpTimeoutTimer(const BtAddr &addr, bool resetRetry = true);
    void HandleSdpTimeout(const BtAddr &addr, uint32_t seq);
    bool IsSpuriousConnectFailed(const BtAddr &addr);

    void StopSdpTimeoutTimer(const BtAddr &addr);

    void StopAllSdpTimeoutTimers();

    void SdpTimeoutDropPeer(const BtAddr &addr);

    bool SdpTimeoutHandleRetryResult(const BtAddr &addr, int retryRet);

    void StartBringUpWatchdog(const BtAddr &addr);

    void StopBringUpWatchdog(const BtAddr &addr);

    void StopAllBringUpWatchdogs();

    void EnsureBringUp();

    void RecoverFromStaleAvdtChannel(const BtAddr &addr);

    bool GetProfileEnable() const;

    void SetProfileEnable(bool value);

    void SetMaxConnectedDevices(int maxDevices);

    bool JudgeAllowedStreaming() const;

    std::shared_ptr<A2dpProfilePeer> FindPeerByAddress(const BtAddr &peerAddress) const;

    std::shared_ptr<A2dpProfilePeer> FindPeerByHandle(uint16_t handle) const;

    std::shared_ptr<A2dpProfilePeer> FindOrCreatePeer(const BtAddr &peerAddress, uint8_t localRole);

    void SetActivePeer(const BtAddr &peer);

    BtAddr GetActivePeer() const;

    ConfigureStream GetConfigure() const;

    void SetConfigure(const BtAddr &addr);

    static void BuildCodecInfo(A2dpCodecIndex index, uint8_t *data);

    static bool CreateSEPConfigureInfo(uint8_t role);
    static bool CreateOneSepEntry(AvdtStreamConfig &sepCfg, int codecIndex);

    void ProcessAvdtpCallback(const BtAddr &addr, const utility::Message &message);

    void ConnectStateChangedNotify(const BtAddr &addr, const int state, void *context);

    void AudioStateChangedNotify(const BtAddr &addr, const int state, void *context) const;

    void CodecChangedNotify(const BtAddr &addr, void *context) const;

    void ProcessSignalingTimeoutCallback(const BtAddr &addr) const;

    int SetUserCodecConfigure(const BtAddr &addr, const A2dpSrcCodecInfo &info);

    bool IsActiveDevice(const BtAddr &addr) const;

    void ClearActiveDevice();

    bool EnableOptionalCodec(const BtAddr &addr, bool value);

    void NotifyEncoder(const BtAddr &addr) const;

    void NotifyDecoder(const BtAddr &addr) const;

    void GetRenderPosition(uint32_t &delayValue, uint64_t &sendDataSize, uint32_t &timeStamp);

    void DelayReportNotify(const BtAddr &addr, const uint16_t delayValue);

private:

    A2dpSdpManager &GetSDPInstance(void);

    bool UpdateNumberPeerDevice(bool plus);

    uint8_t GetConnectedPeerDevice();

    void ClearNumberPeerDevice();

    static void UpdateGapRegisterInfo(bool value);

    static bool GetGapRegisterInfo();

    static bool RegisterGapSecurity();

    static int RegisterServiceSecurity(GAP_ServiceConnectDirection direction, GAP_Service serviceId,
                                       GAP_SecMultiplexingProtocol protocolId, GapSecChannel channelId,
                                       uint16_t securityMode);

    static int DeregisterServiceSecurity(GAP_ServiceConnectDirection direction, GAP_Service serviceId);

    void ResetDelayValue(const BtAddr &device);

    void FlushPacketQueue();

    BT_DISALLOW_COPY_AND_ASSIGN(A2dpProfile);
    A2dpProfile() = delete;
    bool enable_ = false;
    uint8_t role_ = A2DP_ROLE_SOURCE;
    uint8_t linkNum_ = 0;
    static bool g_registGap;
    BtAddr activePeer_{};
    std::map<std::string, std::shared_ptr<A2dpProfilePeer>> peers_{};

    mutable std::mutex peersMutex_{};
    ConfigureStream configureStream_ = {};
    A2dpSdpManager sdpInstance_{};

    std::atomic<A2dpProfileObserver *> a2dpSvcCBack_{nullptr};
    Queue *packetQueue_ = nullptr;
    bool packetQueueUsable_ = false;
    uint8_t maxConnectedDevices_ = A2DP_CONNECT_NUM_MAX;
    bool isDoDisable_ = false;
    std::atomic<uint16_t> delayValue_{0};

    std::mutex sdpTimerMutex_{};

    std::mutex staleRecoverMutex_{};
    std::string staleRecoverAddr_{};
    uint32_t staleRecoverTimes_ = 0;

    void BringUpTick();
    void BringUpStep(const BtAddr &addr, uint32_t seq);

    bool BringUpShouldStopForState(const std::string &stateName, uint32_t tries, const BtAddr &addr);

    bool BringUpShouldStopForCmd(uint8_t currentCmd, const BtAddr &addr);

    void BringUpDriveDiscover(const BtAddr &addr, const std::shared_ptr<A2dpProfilePeer> &peer);

    struct SdpTimerState {
        std::atomic<uint32_t> seq{0};
        int retryAttempts = 0;
    };
    std::map<std::string, std::shared_ptr<SdpTimerState>> sdpStates_{};
    std::map<std::string, std::unique_ptr<utility::Timer>> sdpTimers_{};

    struct BringUpState {
        BtAddr target{};
        std::atomic<uint32_t> seq{0};
        uint32_t tries = 0;
        bool running = false;
    };
    std::map<std::string, std::shared_ptr<BringUpState>> bringUpStates_{};
    std::unique_ptr<utility::Timer> bringUpTimer_{};
    std::mutex bringUpMutex_{};
};
GAVDP_LOCAL void ProcessSinkStream(uint16_t handle, Packet *pkt, uint32_t timeStamp, uint8_t pt, uint16_t streamHandle);
typedef void (*A2dpSinkMediaDataCallback)(uint16_t streamHandle, const uint8_t *data, uint32_t length,
                                          uint32_t timeStamp, uint8_t payloadType, void *context);
GAVDP_LOCAL void SetA2dpSinkMediaDataCallback(A2dpSinkMediaDataCallback callback, void *context);
GAVDP_LOCAL void CleanPacketData(void *data);

struct PacketData {
    Packet *packet;
    size_t frames;
    uint32_t bytes;
    uint32_t pktTimeStamp;
};
} // namespace bluetooth
} // namespace OHOS
#endif // A2DP_PROFILE_H
