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

#ifndef LOG_TAG
#define LOG_TAG "avrcp_channel"
#endif

#include "avrcp_channel.h"

#include <memory>
#include <set>

#include "avctp.h"
#include "log.h"

namespace bluetooth {
namespace avrcp {
namespace {
RawAddress ToRawAddress(const BtAddr &btAddr)
{
    uint8_t addr[RawAddress::kLength];
    for (size_t i = 0; i < RawAddress::kLength; ++i) {
        addr[i] = btAddr.addr[i];
    }
    return RawAddress(addr);
}

BtAddr ToBtAddr(const RawAddress &addr)
{
    BtAddr btAddr = {};
    for (size_t i = 0; i < RawAddress::kLength; ++i) {
        btAddr.addr[i] = addr.address[i];
    }
    btAddr.type = 0x00;
    return btAddr;
}
}  // namespace

RawAddress AvrcpToReadableAddr(const RawAddress &stackAddr)
{
    RawAddress readable;
    for (size_t i = 0; i < RawAddress::kLength; ++i) {
        readable.address[i] = stackAddr.address[RawAddress::kLength - 1 - i];
    }
    return readable;
}

std::string AvrcpReadableAddrKey(const RawAddress &stackAddr)
{
    return AvrcpToReadableAddr(stackAddr).ToString();
}

AvrcpChannel &AvrcpChannel::GetInstance()
{
    static AvrcpChannel instance;
    return instance;
}

void AvrcpChannel::StartWorker()
{
    {
        std::lock_guard<std::mutex> lock(taskMutex_);
        if (running_.load()) {
            return;
        }
        running_.store(true);
    }
    worker_ = std::thread([this]() { RunWorker(); });
}

void AvrcpChannel::StopWorker()
{
    {
        std::lock_guard<std::mutex> lock(taskMutex_);
        if (running_.load()) {
            running_.store(false);
            tasks_.clear();
        }
    }
    taskCv_.notify_all();
    if (worker_.joinable() && worker_.get_id() != std::this_thread::get_id()) {
        worker_.join();
    }
}

void AvrcpChannel::RunWorker()
{
    bool keepRunning = true;
    while (keepRunning) {
        Task task;
        {
            std::unique_lock<std::mutex> lock(taskMutex_);
            taskCv_.wait(lock, [this]() { return !running_.load() || !tasks_.empty(); });
            if (!running_.load() && tasks_.empty()) {
                keepRunning = false;
            } else {
                task = std::move(tasks_.front());
                tasks_.pop_front();
            }
        }
        if (task) {
            task();
        }
    }
}

void AvrcpChannel::PostTask(Task task)
{
    {
        std::lock_guard<std::mutex> lock(taskMutex_);
        if (!running_.load()) {
            return;
        }
        tasks_.push_back(std::move(task));
    }
    taskCv_.notify_one();
}

void AvrcpChannel::SetHandler(AvrcpChannelHandler *handler)
{
    handler_.store(handler);
}

void AvrcpChannel::Start()
{
    StartWorker();
}

void AvrcpChannel::Enable(uint16_t controlMtu, uint16_t browseMtu)
{
    StartWorker();
    PostTask([this, controlMtu, browseMtu]() {
        if (enabled_) {
            HILOGW("already enabled");
            return;
        }
        AVCT_Register(controlMtu, browseMtu, AVCT_TG);
        AvctConnectParam param = {ChannelEventCallback, MessageCallback, AVRC_AVCT_PID, AVCT_ACPT, this};
        BtAddr anyAddr = {};
        uint8_t connId = invalidConnId;
        if (AVCT_ConnectReq(&connId, &param, &anyAddr) != AVCT_SUCCESS) {
            HILOGE("AVCT_ConnectReq acceptor failed");
            return;
        }
        acceptConnId_.store(connId);
        enabled_.store(true);
        HILOGI("AVRCP channel enabled, acceptConnId: %{public}d", acceptConnId_.load());
    });
}

void AvrcpChannel::Disable()
{
    PostTask([this]() {
        if (!enabled_) {
            return;
        }
        std::set<uint8_t> connIds;
        {
            std::lock_guard<std::mutex> lock(bindingMutex_);
            for (const auto &entry : connBindings_) {
                connIds.insert(entry.connId);
            }
        }
        for (uint8_t connId : connIds) {
            (void)AVCT_DisconnectReq(connId);
        }
        {
            std::lock_guard<std::mutex> lock(bindingMutex_);
            connBindings_.clear();
        }
        acceptConnId_.store(invalidConnId);
        AVCT_Deregister();
        enabled_.store(false);
        HILOGI("AVRCP channel disabled");
    });
}

bool AvrcpChannel::ConnectRequest(const RawAddress &addr, uint8_t &connId)
{
    BtAddr peerAddr = ToBtAddr(addr);
    AvctConnectParam param = {ChannelEventCallback, MessageCallback, AVRC_AVCT_PID, AVCT_INIT, this};
    uint8_t newConnId = invalidConnId;
    if (AVCT_ConnectReq(&newConnId, &param, &peerAddr) != AVCT_SUCCESS) {
        HILOGE("AVCT_ConnectReq failed");
        return false;
    }
    connId = newConnId;
    return true;
}

void AvrcpChannel::DisconnectRequest(uint8_t connId)
{
    if (connId == invalidConnId) {
        return;
    }
    (void)AVCT_DisconnectReq(connId);
}

void AvrcpChannel::BindAddress(const RawAddress &addr, uint8_t connId)
{
    std::lock_guard<std::mutex> lock(bindingMutex_);
    for (auto &binding : connBindings_) {
        if (binding.connId == connId) {
            binding.addr = addr;
            return;
        }
    }
    connBindings_.push_back({addr, connId});
}

void AvrcpChannel::UnbindConnId(uint8_t connId)
{
    std::lock_guard<std::mutex> lock(bindingMutex_);
    for (auto it = connBindings_.begin(); it != connBindings_.end();) {
        if (it->connId == connId) {
            it = connBindings_.erase(it);
        } else {
            ++it;
        }
    }
}

uint8_t AvrcpChannel::GetConnIdByAddr(const RawAddress &addr) const
{
    std::lock_guard<std::mutex> lock(bindingMutex_);
    for (const auto &binding : connBindings_) {
        if (binding.addr == addr) {
            return binding.connId;
        }
    }
    for (const auto &binding : connBindings_) {
        if (AvrcpToReadableAddr(binding.addr) == addr) {
            return binding.connId;
        }
    }
    return invalidConnId;
}

void AvrcpChannel::ChannelEventCallback(uint8_t connId, uint8_t event, uint16_t result,
    const BtAddr *peerAddr, void *context)
{
    auto *channel = static_cast<AvrcpChannel *>(context);
    if (channel == nullptr || peerAddr == nullptr) {
        return;
    }
    RawAddress addr = ToRawAddress(*peerAddr);
    channel->PostTask([channel, connId, event, result, addr]() {
        channel->HandleChannelEvent(connId, event, result, addr);
    });
}

void AvrcpChannel::MessageCallback(uint8_t connId, uint8_t label, uint8_t cr, uint8_t chType,
    Packet *pkt, void *context)
{
    auto *channel = static_cast<AvrcpChannel *>(context);
    if (channel == nullptr || pkt == nullptr) {
        return;
    }
    uint32_t size = PacketPayloadSize(pkt);
    auto payload = std::make_shared<std::vector<uint8_t>>(size);
    if (size > 0) {
        PacketPayloadRead(pkt, payload->data(), 0, size);
    }
    channel->PostTask([channel, connId, label, cr, chType, payload]() {
        channel->HandleMessage(connId, label, cr, chType, *payload);
    });
}

void AvrcpChannel::HandleChannelEvent(uint8_t connId, uint8_t event, uint16_t result,
    const RawAddress &addr)
{
    switch (event) {
        case AVCT_CONNECT_IND_EVT:
        case AVCT_CONNECT_CFM_EVT:
            if (event == AVCT_CONNECT_IND_EVT || result == AVCT_SUCCESS) {
                BindAddress(addr, connId);
            }
            break;
        case AVCT_DISCONNECT_IND_EVT:
        case AVCT_DISCONNECT_CFM_EVT:
            UnbindConnId(connId);
            break;
        default:
            break;
    }
    AvrcpChannelHandler *handler = handler_.load();
    if (handler != nullptr) {
        handler->OnAvctChannelEvent(connId, event, result, addr);
    }
}

void AvrcpChannel::HandleMessage(uint8_t connId, uint8_t label, uint8_t cr, uint8_t chType,
    const std::vector<uint8_t> &payload)
{
    AvrcpChannelHandler *handler = handler_.load();
    if (handler == nullptr) {
        HILOGW("no handler registered, drop message, connId: %{public}d", connId);
        return;
    }
    handler->OnAvctMessage(connId, label, cr, chType, payload);
}

}  // namespace avrcp
}  // namespace bluetooth
