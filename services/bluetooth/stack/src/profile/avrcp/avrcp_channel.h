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

#ifndef BTSTACK_PROFILE_AVRCP_AVRCP_CHANNEL_H
#define BTSTACK_PROFILE_AVRCP_AVRCP_CHANNEL_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "btstack.h"
#include "packet.h"
#include "types/raw_address.h"

namespace bluetooth {
namespace avrcp {

constexpr uint16_t AVRC_AVCT_PID = 0x110E;

RawAddress AvrcpToReadableAddr(const RawAddress &stackAddr);
std::string AvrcpReadableAddrKey(const RawAddress &stackAddr);

class AvrcpChannelHandler {
public:
    virtual ~AvrcpChannelHandler() = default;

    virtual void OnAvctChannelEvent(uint8_t connId, uint8_t event, uint16_t result,
        const RawAddress &addr) = 0;

    virtual void OnAvctMessage(uint8_t connId, uint8_t label, uint8_t cr, uint8_t chType,
        const std::vector<uint8_t> &payload) = 0;
};

class AvrcpChannel final {
public:
    static constexpr uint8_t invalidConnId = 0xFF;

    static AvrcpChannel &GetInstance();

    void SetHandler(AvrcpChannelHandler *handler);

    void Start();

    void Enable(uint16_t controlMtu, uint16_t browseMtu);
    void Disable();
    bool IsEnabled() const
    {
        return enabled_.load();
    }

    void PostTask(std::function<void()> task);

    bool ConnectRequest(const RawAddress &addr, uint8_t &connId);
    void DisconnectRequest(uint8_t connId);

    uint8_t GetConnIdByAddr(const RawAddress &addr) const;

    uint8_t AcceptConnId() const
    {
        return acceptConnId_.load();
    }

private:
    AvrcpChannel() = default;
    ~AvrcpChannel()
    {
        StopWorker();
    }
    AvrcpChannel(const AvrcpChannel &) = delete;
    AvrcpChannel &operator=(const AvrcpChannel &) = delete;

    using Task = std::function<void()>;

    void StartWorker();
    void StopWorker();
    void RunWorker();

    static void ChannelEventCallback(uint8_t connId, uint8_t event, uint16_t result,
        const BtAddr *peerAddr, void *context);
    static void MessageCallback(uint8_t connId, uint8_t label, uint8_t cr, uint8_t chType,
        Packet *pkt, void *context);

    void HandleChannelEvent(uint8_t connId, uint8_t event, uint16_t result, const RawAddress &addr);
    void HandleMessage(uint8_t connId, uint8_t label, uint8_t cr, uint8_t chType,
        const std::vector<uint8_t> &payload);

    void BindAddress(const RawAddress &addr, uint8_t connId);
    void UnbindConnId(uint8_t connId);

    struct ConnBinding {
        RawAddress addr;
        uint8_t connId = invalidConnId;
    };

    std::atomic<AvrcpChannelHandler *> handler_ {nullptr};

    std::thread worker_;
    std::mutex taskMutex_;
    std::condition_variable taskCv_;
    std::deque<Task> tasks_;
    std::atomic_bool running_ {false};

    std::atomic<bool> enabled_ {false};
    std::atomic<uint8_t> acceptConnId_ {invalidConnId};
    mutable std::mutex bindingMutex_;
    std::vector<ConnBinding> connBindings_;
};

}  // namespace avrcp
}  // namespace bluetooth

#endif  // BTSTACK_PROFILE_AVRCP_AVRCP_CHANNEL_H
