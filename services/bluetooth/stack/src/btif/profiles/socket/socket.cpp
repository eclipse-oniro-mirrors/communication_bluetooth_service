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
#define LOG_TAG "btif_sock"
#endif

#include "btif/profiles/socket/socket.h"

#include "btif/profiles/profile_interfaces.h"
#include "btif/profiles/socket/socket_fd_util.h"
#include "btif/profiles/socket/socket_l2cap.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include "btstack.h"
#include "gap_if.h"
#include "log.h"
#include "securec.h"
#include "l2cap_def.h"
#include "l2cap_if.h"
#include "btm.h"
#include "btm/btm_acl.h"
#include "packet.h"
#include "rfcomm.h"
#include "types/raw_address.h"

#ifndef BT_STATUS_SOCKET_ERROR
#define BT_STATUS_SOCKET_ERROR BT_STATUS_FAIL
#endif

using namespace btif_sock_util;
using namespace bluetooth::btif::sock;

namespace {

constexpr uint16_t K_DEFAULT_RFC_MTU = 1500;
constexpr int K_MAX_SLOTS = 64;
constexpr int64_t K_DUP_RETRY_INTERVAL_MS = 1000;
constexpr size_t K_MAX_APP_PENDING_BYTES = 512 * 1024;
constexpr uint32_t K_RFC_EVENTS = RFCOMM_CHANNEL_EV_CONNECT_INCOMING | RFCOMM_CHANNEL_EV_CONNECT_SUCCESS |
                                RFCOMM_CHANNEL_EV_CONNECT_FAIL | RFCOMM_CHANNEL_EV_DISCONNECTED |
                                RFCOMM_CHANNEL_EV_DISCONNECT_SUCCESS | RFCOMM_CHANNEL_EV_DISCONNECT_FAIL |
                                RFCOMM_CHANNEL_EV_REV_DATA | RFCOMM_CHANNEL_EV_FC_ON;

enum SockRole {
    ROLE_NONE = 0,
    ROLE_LISTEN = 1,
    ROLE_CONNECTION = 2,
};

enum SockState {
    STATE_IDLE = 0,
    STATE_LISTENING,
    STATE_CONNECTING,
    STATE_CONNECTED,
    STATE_CLOSING,
};

struct SockSlot {
    int id {0};
    btsock_type_t type {BTSOCK_RFCOMM};
    SockRole role {ROLE_NONE};
    SockState state {STATE_IDLE};
    int stackFd {BTIF_SOCK_INVALID_FD};
    int appFd {BTIF_SOCK_INVALID_FD};
    uint16_t rfcHandle {0};
    uint8_t scn {0};
    int channel {0};
    bool ownScn {false};
    RawAddress addr {};
    bluetooth::Uuid uuid {};
    uint16_t txMtu {K_DEFAULT_RFC_MTU};
    uint16_t rxMtu {K_DEFAULT_RFC_MTU};
    int flags {0};
    bool gapRegistered {false};
    bool gapOutRfcommRegistered {false};
    bool txBlocked {false};
    int64_t dupFailTsMs {0};
    bool appWriteBlocked {false};
    std::vector<uint8_t> pendingToApp;
    bool acceptedFromListen {false};
};

static int64_t NowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct PendingIncoming {
    int listenSlotId {0};
    RawAddress addr {};
};

struct SlotRelease {
    int id {0};
    SockRole role {ROLE_NONE};
    uint16_t rfcHandle {0};
    uint8_t scn {0};
    bool ownScn {false};
    bool gapRegistered {false};
    bool gapOutRfcommRegistered {false};
    bool deregisterServer {false};
    bool disconnectRfc {false};
    std::vector<uint16_t> pendingDisconnectHandles;
    int stackFd {BTIF_SOCK_INVALID_FD};
    int appFd {BTIF_SOCK_INVALID_FD};
};

std::mutex g_mutex;
std::map<int, SockSlot> g_slots;
std::map<uint16_t, int> g_handleToSlot;
std::map<uint8_t, int> g_scnToListenSlot;
std::map<uint16_t, PendingIncoming> g_pendingIncoming;
std::atomic<int> g_nextSlotId {1};
std::atomic<bool> g_pollRunning {false};
std::mutex g_pollLifecycleMutex;
int g_wakeFd {BTIF_SOCK_INVALID_FD};
std::thread g_pollThread;

std::mutex g_releaseMutex;
std::condition_variable g_releaseCv;
std::deque<SlotRelease> g_releaseQueue;
std::thread g_releaseThread;
bool g_releaseRunning {false};
bool g_releaseStopped {false};

thread_local bool g_tInRfcCallback = false;

struct RfcCallbackScope {
    RfcCallbackScope()
    {
        g_tInRfcCallback = true;
    }
    ~RfcCallbackScope()
    {
        g_tInRfcCallback = false;
    }
};

void WakePollThread()
{
    std::lock_guard<std::mutex> lock(g_pollLifecycleMutex);
    if (g_wakeFd >= 0) {
        uint64_t one = 1;
        (void)write(g_wakeFd, &one, sizeof(one));
    }
}

RawAddress ReverseAddress(const RawAddress &in)
{
    RawAddress out {};
    for (unsigned int i = 0; i < RawAddress::kLength; ++i) {
        out.address[i] = in.address[RawAddress::kLength - 1 - i];
    }
    return out;
}

bool SendConnectSignal(int fd, const SockSlot &slot, int status, int acceptFd)
{
    sock_connect_info_t info {};
    info.status = (status == 0);
    info.bd_addr = ReverseAddress(slot.addr);
    info.max_tx_packet_size = slot.txMtu;
    info.max_rx_packet_size = slot.rxMtu;

    if (acceptFd < 0) {
        return WriteFully(fd, &info, sizeof(info));
    }

    struct msghdr msg {};
    struct iovec iov {};
    char cmsgBuf[CMSG_SPACE(sizeof(int))] = {0};
    iov.iov_base = &info;
    iov.iov_len = sizeof(info);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cmsgBuf;
    msg.msg_controllen = sizeof(cmsgBuf);
    struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
    if (cmsg == nullptr) {
        return false;
    }
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int));
    if (memcpy_s(CMSG_DATA(cmsg), sizeof(acceptFd), &acceptFd, sizeof(acceptFd)) != EOK) {
        LOG_ERROR("copy accept fd to cmsg failed, slot:%{public}d", slot.id);
        return false;
    }
    ssize_t n = sendmsg(fd, &msg, MSG_NOSIGNAL);
    return n == static_cast<ssize_t>(sizeof(info));
}

bool UseShortConnectInfo(const bluetooth::Uuid &uuid)
{
    uint16_t classId = uuid.As16Bit();
    return classId == 0x1105 || classId == 0x1133 || classId == 0x112F;
}

bool SendRfcConnectInfo(int fd, const SockSlot &slot, int status)
{
    if (UseShortConnectInfo(slot.uuid)) {
        sock_connect_info_t info {};
        info.status = (status == 0);
        info.bd_addr = ReverseAddress(slot.addr);
        info.max_tx_packet_size = slot.txMtu;
        info.max_rx_packet_size = slot.rxMtu;
        return WriteFully(fd, &info, sizeof(info));
    }

    sock_connect_signal_t cs {};
    cs.size = static_cast<short>(sizeof(cs));
    cs.bd_addr = ReverseAddress(slot.addr);
    cs.channel = slot.channel;
    cs.status = status;
    cs.max_tx_packet_size = slot.txMtu;
    cs.max_rx_packet_size = slot.rxMtu;
    return WriteFully(fd, &cs, sizeof(cs));
}

/* RFCOMM RequestSecurity looks up Register by SCN + UNKNOWN_SERVICE.
 * Without a matching Register (AUTH/ENCRYPT), incoming accept can fail security.
 * Returns true if this call created a new register (caller must deregister later). */
bool RegisterIncomingRfcommGap(uint8_t scn, int flags)
{
    uint16_t mode = 0;
    if ((flags & BTSOCK_FLAG_AUTH) != 0) {
        mode |= GAP_SEC_IN_AUTHENTICATION | GAP_SEC_OUT_AUTHENTICATION;
    }
    if ((flags & BTSOCK_FLAG_ENCRYPT) != 0) {
        mode |= GAP_SEC_IN_ENCRYPTION | GAP_SEC_OUT_ENCRYPTION;
    }
    GapServiceSecurityInfo securityInfo {};
    securityInfo.direction = INCOMING;
    securityInfo.serviceId = UNKNOWN_SERVICE;
    securityInfo.protocolId = SEC_PROTOCOL_RFCOMM;
    securityInfo.channelId.rfcommChannel = scn;
    int gapRet = GAPIF_RegisterServiceSecurity(nullptr, &securityInfo, mode);
    LOG_INFO("%{public}s scn=%{public}u flags=%{public}d gapRet=%{public}d", __func__, scn, flags, gapRet);
    return gapRet == BT_SUCCESS;
}

void DeregisterIncomingRfcommGap(uint8_t scn)
{
    GapServiceSecurityInfo securityInfo {};
    securityInfo.direction = INCOMING;
    securityInfo.serviceId = UNKNOWN_SERVICE;
    securityInfo.protocolId = SEC_PROTOCOL_RFCOMM;
    securityInfo.channelId.rfcommChannel = scn;
    int gapRet = GAPIF_DeregisterServiceSecurity(nullptr, &securityInfo);
    LOG_INFO("%{public}s scn=%{public}u gapRet=%{public}d", __func__, scn, gapRet);
}

bool RegisterOutgoingRfcommGap(uint8_t scn, int flags)
{
    uint16_t mode = GAP_SEC_OUT_AUTHENTICATION | GAP_SEC_OUT_ENCRYPTION;
    if ((flags & BTSOCK_FLAG_AUTH) != 0) {
        mode |= GAP_SEC_IN_AUTHENTICATION;
    }
    if ((flags & BTSOCK_FLAG_ENCRYPT) != 0) {
        mode |= GAP_SEC_IN_ENCRYPTION;
    }
    GapServiceSecurityInfo securityInfo {};
    securityInfo.direction = OUTGOING;
    securityInfo.serviceId = UNKNOWN_SERVICE;
    securityInfo.protocolId = SEC_PROTOCOL_RFCOMM;
    securityInfo.channelId.rfcommChannel = scn;
    int gapRet = GAPIF_RegisterServiceSecurity(nullptr, &securityInfo, mode);
    LOG_INFO("%{public}s scn=%{public}u flags=%{public}d mode=%{public}d gapRet=%{public}d",
        __func__, scn, flags, static_cast<int>(mode), gapRet);
    return gapRet == BT_SUCCESS;
}

void DeregisterOutgoingRfcommGap(uint8_t scn)
{
    GapServiceSecurityInfo securityInfo {};
    securityInfo.direction = OUTGOING;
    securityInfo.serviceId = UNKNOWN_SERVICE;
    securityInfo.protocolId = SEC_PROTOCOL_RFCOMM;
    securityInfo.channelId.rfcommChannel = scn;
    int gapRet = GAPIF_DeregisterServiceSecurity(nullptr, &securityInfo);
    LOG_INFO("%{public}s scn=%{public}u gapRet=%{public}d", __func__, scn, gapRet);
}

void PerformRelease(const SlotRelease &release)
{
    if (release.disconnectRfc && release.rfcHandle != 0) {
        (void)RFCOMM_DisconnectChannel(release.rfcHandle);
    }
    for (uint16_t handle : release.pendingDisconnectHandles) {
        (void)RFCOMM_DisconnectChannel(handle);
    }
    if (release.role == ROLE_LISTEN && release.scn != 0) {
        if (release.deregisterServer) {
            (void)RFCOMM_DeregisterServer(release.scn, true);
        }
        if (release.gapRegistered) {
            DeregisterIncomingRfcommGap(release.scn);
        }
        if (release.ownScn) {
            (void)RFCOMM_FreeServerNum(release.scn);
        }
    }
    if (release.gapOutRfcommRegistered && release.scn != 0) {
        DeregisterOutgoingRfcommGap(release.scn);
    }
    if (release.stackFd >= 0) {
        (void)shutdown(release.stackFd, SHUT_RDWR);
        (void)close(release.stackFd);
    }
    if (release.appFd >= 0) {
        (void)close(release.appFd);
    }
}

void ReleaseWorkerMain()
{
    bool running = true;
    while (running) {
        SlotRelease release {};
        bool stop = false;
        {
            std::unique_lock<std::mutex> lock(g_releaseMutex);
            g_releaseCv.wait(lock, [] { return !g_releaseRunning || !g_releaseQueue.empty(); });
            if (!g_releaseRunning && g_releaseQueue.empty()) {
                stop = true;
            } else {
                release = g_releaseQueue.front();
                g_releaseQueue.pop_front();
            }
        }
        if (stop) {
            running = false;
        } else {
            PerformRelease(release);
        }
    }
}

void EnsureReleaseWorkerLocked()
{
    if (g_releaseRunning || g_releaseStopped) {
        return;
    }
    g_releaseRunning = true;
    g_releaseThread = std::thread(ReleaseWorkerMain);
}

void EnqueueRelease(const SlotRelease &release)
{
    {
        std::lock_guard<std::mutex> lock(g_releaseMutex);
        if (!g_releaseStopped) {
            EnsureReleaseWorkerLocked();
            g_releaseQueue.push_back(release);
            g_releaseCv.notify_one();
            return;
        }
    }
    if (g_tInRfcCallback) {
        if (release.stackFd >= 0) {
            (void)close(release.stackFd);
        }
        if (release.appFd >= 0) {
            (void)close(release.appFd);
        }
        LOG_ERROR("%{public}s release worker stopped, drop slot=%{public}d", __func__, release.id);
        return;
    }
    PerformRelease(release);
}

void StopReleaseWorker()
{
    std::thread worker;
    {
        std::lock_guard<std::mutex> lock(g_releaseMutex);
        g_releaseStopped = true;
        if (!g_releaseRunning) {
            return;
        }
        g_releaseRunning = false;
        g_releaseCv.notify_all();
        worker = std::move(g_releaseThread);
    }
    if (worker.joinable()) {
        worker.join();
    }
}

void ResetReleaseWorkerForNewSession()
{
    std::lock_guard<std::mutex> lock(g_releaseMutex);
    g_releaseStopped = false;
}

void ReleaseSlotResources(const SlotRelease &release)
{
    if (g_tInRfcCallback) {
        EnqueueRelease(release);
        return;
    }
    PerformRelease(release);
}

bool DetachSlotLocked(int slotId, SlotRelease &release, bool disconnectRfc)
{
    auto it = g_slots.find(slotId);
    if (it == g_slots.end()) {
        return false;
    }
    SockSlot &slot = it->second;
    if (slot.state == STATE_CLOSING) {
        return false;
    }
    slot.state = STATE_CLOSING;

    release.id = slot.id;
    release.role = slot.role;
    release.scn = slot.scn;
    release.disconnectRfc = disconnectRfc;
    if (slot.rfcHandle != 0) {
        release.rfcHandle = slot.rfcHandle;
        g_handleToSlot.erase(slot.rfcHandle);
        slot.rfcHandle = 0;
    }
    if (slot.role == ROLE_LISTEN && slot.scn != 0) {
        release.deregisterServer = true;
        release.ownScn = slot.ownScn;
        release.gapRegistered = slot.gapRegistered;
        g_scnToListenSlot.erase(slot.scn);
        slot.ownScn = false;
        slot.gapRegistered = false;
        for (auto pending = g_pendingIncoming.begin(); pending != g_pendingIncoming.end();) {
            if (pending->second.listenSlotId == slot.id) {
                g_handleToSlot.erase(pending->first);
                release.pendingDisconnectHandles.push_back(pending->first);
                pending = g_pendingIncoming.erase(pending);
            } else {
                ++pending;
            }
        }
    }
    release.gapOutRfcommRegistered = slot.gapOutRfcommRegistered;
    slot.gapOutRfcommRegistered = false;
    release.stackFd = slot.stackFd;
    release.appFd = slot.appFd;
    slot.stackFd = BTIF_SOCK_INVALID_FD;
    slot.appFd = BTIF_SOCK_INVALID_FD;
    slot.pendingToApp.clear();
    slot.appWriteBlocked = false;
    g_slots.erase(it);
    return true;
}

void EraseSlot(int slotId)
{
    SlotRelease release {};
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!DetachSlotLocked(slotId, release, true)) {
            return;
        }
    }
    WakePollThread();
    ReleaseSlotResources(release);
}

SockSlot *FindSlotByHandleLocked(uint16_t handle)
{
    auto it = g_handleToSlot.find(handle);
    if (it == g_handleToSlot.end()) {
        return nullptr;
    }
    auto slotIt = g_slots.find(it->second);
    if (slotIt == g_slots.end()) {
        return nullptr;
    }
    return &slotIt->second;
}

bool FlushToAppLocked(SockSlot &slot)
{
    while (!slot.pendingToApp.empty()) {
        ssize_t n = send(slot.stackFd, slot.pendingToApp.data(), slot.pendingToApp.size(),
            MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n > 0) {
            slot.pendingToApp.erase(slot.pendingToApp.begin(),
                slot.pendingToApp.begin() + static_cast<std::ptrdiff_t>(n));
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            slot.appWriteBlocked = true;
            return true;
        }
        LOG_ERROR("%{public}s slot=%{public}d send failed errno=%{public}d", __func__, slot.id, errno);
        return false;
    }
    slot.appWriteBlocked = false;
    return true;
}

bool QueueToAppLocked(SockSlot &slot, const uint8_t *data, size_t len)
{
    if (slot.stackFd < 0) {
        return false;
    }
    if (slot.pendingToApp.size() + len > K_MAX_APP_PENDING_BYTES) {
        LOG_ERROR("%{public}s slot=%{public}d pending bytes exceed limit", __func__, slot.id);
        return false;
    }
    slot.pendingToApp.insert(slot.pendingToApp.end(), data, data + len);
    return FlushToAppLocked(slot);
}

bool ForwardRfcommToSocket(SockSlot &slot)
{
    Packet *pkt = nullptr;
    if (RFCOMM_Read(slot.rfcHandle, &pkt) != RFCOMM_SUCCESS || pkt == nullptr) {
        return true;
    }
    uint32_t size = PacketPayloadSize(pkt);
    if (size == 0) {
        PacketFree(pkt);
        return true;
    }
    std::vector<uint8_t> buf(size);
    (void)PacketPayloadRead(pkt, buf.data(), 0, size);
    PacketFree(pkt);
    return QueueToAppLocked(slot, buf.data(), buf.size());
}

static bool CheckSlotStillConnected(int slotId, uint16_t expectedHandle)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_slots.find(slotId);
    if (it == g_slots.end()) {
        return false;
    }
    return it->second.state == STATE_CONNECTED && it->second.rfcHandle == expectedHandle;
}

static bool DrainAvailable(int fd, uint16_t rfcHandle, int txMtu, bool &blocked, int slotId)
{
    int available = 0;
    if (ioctl(fd, FIONREAD, &available) != 0 || available <= 0) {
        uint8_t probe = 0;
        ssize_t n = recv(fd, &probe, 1, MSG_DONTWAIT);
        return n == 0;
    }
    while (available > 0) {
        if (!CheckSlotStillConnected(slotId, rfcHandle)) {
            break;
        }
        int chunk = available > txMtu ? txMtu : available;
        std::vector<uint8_t> buf(static_cast<size_t>(chunk));
        ssize_t n = recv(fd, buf.data(), static_cast<size_t>(chunk), MSG_DONTWAIT);
        if (n <= 0) {
            return n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR);
        }
        Packet *pkt = PacketMalloc(0, 0, static_cast<uint32_t>(n));
        if (pkt == nullptr) {
            break;
        }
        (void)PacketPayloadWrite(pkt, buf.data(), 0, static_cast<uint32_t>(n));
        int ret = RFCOMM_Write(rfcHandle, pkt);
        PacketFree(pkt);
        if (ret != RFCOMM_SUCCESS) {
            blocked = true;
            break;
        }
        available -= static_cast<int>(n);
    }
    return false;
}

static void FinalizeDrain(int slotId, bool peerClosed, bool blocked)
{
    if (!peerClosed) {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_slots.find(slotId);
        if (it != g_slots.end() && it->second.state == STATE_CONNECTED) {
            it->second.txBlocked = blocked;
        }
        return;
    }
    EraseSlot(slotId);
}

void DrainSocketToRfcomm(int slotId)
{
    int fd = BTIF_SOCK_INVALID_FD;
    uint16_t rfcHandle = 0;
    int txMtu = K_DEFAULT_RFC_MTU;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_slots.find(slotId);
        if (it == g_slots.end()) {
            return;
        }
        SockSlot &slot = it->second;
        if (slot.stackFd < 0 || slot.rfcHandle == 0 || slot.state != STATE_CONNECTED) {
            return;
        }
        fd = dup(slot.stackFd);
        if (fd < 0) {
            slot.dupFailTsMs = NowMs();
        } else {
            slot.dupFailTsMs = 0;
        }
        rfcHandle = slot.rfcHandle;
        txMtu = slot.txMtu;
    }
    if (fd < 0) {
        return;
    }

    bool blocked = false;
    bool peerClosed = DrainAvailable(fd, rfcHandle, txMtu, blocked, slotId);
    (void)close(fd);
    FinalizeDrain(slotId, peerClosed, blocked);
}

void FlushSlotToApp(int slotId)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_slots.find(slotId);
    if (it == g_slots.end()) {
        return;
    }
    (void)FlushToAppLocked(it->second);
}

void CollectPollFds(std::vector<struct pollfd> &pfds, std::vector<int> &slotIds)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    pfds.push_back({g_wakeFd, POLLIN, 0});
    slotIds.push_back(-1);
    for (auto &kv : g_slots) {
        SockSlot &slot = kv.second;
        if (slot.stackFd < 0) {
            continue;
        }
        if (slot.state == STATE_CONNECTED || slot.state == STATE_CONNECTING ||
            slot.state == STATE_LISTENING) {
            bool dupRetryPending = slot.dupFailTsMs != 0 &&
                NowMs() - slot.dupFailTsMs < K_DUP_RETRY_INTERVAL_MS;
            short events = static_cast<short>((slot.txBlocked || dupRetryPending ? 0 : POLLIN) |
                (slot.appWriteBlocked ? POLLOUT : 0) | POLLHUP | POLLERR);
            pfds.push_back({slot.stackFd, events, 0});
            slotIds.push_back(slot.id);
        }
    }
}

void DispatchPollEvents(const std::vector<struct pollfd> &pfds, const std::vector<int> &slotIds)
{
    for (size_t i = 1; i < pfds.size(); ++i) {
        if (pfds[i].revents == 0) {
            continue;
        }
        int slotId = slotIds[i];
        if ((pfds[i].revents & (POLLHUP | POLLERR)) != 0) {
            EraseSlot(slotId);
            continue;
        }
        if ((pfds[i].revents & POLLIN) != 0) {
            DrainSocketToRfcomm(slotId);
        }
        if ((pfds[i].revents & POLLOUT) != 0) {
            FlushSlotToApp(slotId);
        }
    }
}

void PollThreadMain()
{
    std::vector<struct pollfd> pfds;
    std::vector<int> slotIds;
    while (g_pollRunning.load()) {
        pfds.clear();
        slotIds.clear();
        CollectPollFds(pfds, slotIds);
        int ret = poll(pfds.data(), static_cast<nfds_t>(pfds.size()), 1000);
        if (ret < 0) {
            if (errno == EINTR) {
                continue;
            }
            LOG_ERROR("%{public}s poll error=%{public}d", __func__, errno);
            break;
        }
        if (ret == 0) {
            continue;
        }
        if ((pfds[0].revents & POLLIN) != 0) {
            uint64_t discard = 0;
            (void)read(g_wakeFd, &discard, sizeof(discard));
        }
        DispatchPollEvents(pfds, slotIds);
    }
    g_pollRunning.store(false);
}

void EnsurePollThread()
{
    std::lock_guard<std::mutex> lock(g_pollLifecycleMutex);
    ResetReleaseWorkerForNewSession();
    if (g_pollRunning.load()) {
        return;
    }
    if (g_pollThread.joinable()) {
        g_pollThread.join();
    }
    if (g_wakeFd >= 0) {
        (void)close(g_wakeFd);
        g_wakeFd = BTIF_SOCK_INVALID_FD;
    }
    g_wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (g_wakeFd < 0) {
        LOG_ERROR("%{public}s eventfd failed errno=%{public}d", __func__, errno);
        return;
    }
    g_pollRunning.store(true);
    g_pollThread = std::thread(PollThreadMain);
}

void StopPollThread()
{
    std::thread worker;
    {
        std::lock_guard<std::mutex> lock(g_pollLifecycleMutex);
        if (!g_pollRunning.exchange(false)) {
            return;
        }
        worker = std::move(g_pollThread);
    }
    WakePollThread();
    if (worker.joinable()) {
        worker.join();
    }
    {
        std::lock_guard<std::mutex> lock(g_pollLifecycleMutex);
        if (g_wakeFd >= 0) {
            (void)close(g_wakeFd);
            g_wakeFd = BTIF_SOCK_INVALID_FD;
        }
    }
}

bool CreateSocketPair(SockSlot &slot)
{
    int fds[2] = {BTIF_SOCK_INVALID_FD, BTIF_SOCK_INVALID_FD};
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
        LOG_ERROR("%{public}s socketpair failed errno=%{public}d", __func__, errno);
        return false;
    }
    slot.stackFd = fds[0];
    slot.appFd = fds[1];
    if (!SetNonBlocking(slot.stackFd)) {
        (void)close(fds[0]);
        (void)close(fds[1]);
        slot.stackFd = BTIF_SOCK_INVALID_FD;
        slot.appFd = BTIF_SOCK_INVALID_FD;
        return false;
    }
    int appFlags = fcntl(slot.appFd, F_GETFD);
    if (appFlags >= 0) {
        (void)fcntl(slot.appFd, F_SETFD, appFlags | FD_CLOEXEC);
    }
    int stackFlags = fcntl(slot.stackFd, F_GETFD);
    if (stackFlags >= 0) {
        (void)fcntl(slot.stackFd, F_SETFD, stackFlags | FD_CLOEXEC);
    }
    return true;
}

static void ApplyConnectedMtu(SockSlot &slot, const RfcommConnectedInfo *info)
{
    if (info == nullptr) {
        return;
    }
    slot.txMtu = info->sendMTU != 0 ? info->sendMTU : K_DEFAULT_RFC_MTU;
    slot.rxMtu = info->recvMTU != 0 ? info->recvMTU : K_DEFAULT_RFC_MTU;
}

static SockSlot MakeAcceptedSlot(const SockSlot &listenSlot, const PendingIncoming &pending, uint16_t handle)
{
    SockSlot acceptSlot {};
    acceptSlot.id = g_nextSlotId.fetch_add(1);
    acceptSlot.type = BTSOCK_RFCOMM;
    acceptSlot.role = ROLE_CONNECTION;
    acceptSlot.state = STATE_CONNECTED;
    acceptSlot.rfcHandle = handle;
    acceptSlot.scn = listenSlot.scn;
    acceptSlot.channel = listenSlot.channel;
    acceptSlot.addr = pending.addr;
    acceptSlot.uuid = listenSlot.uuid;
    acceptSlot.txMtu = listenSlot.txMtu;
    acceptSlot.rxMtu = listenSlot.rxMtu;
    acceptSlot.flags = listenSlot.flags;
    acceptSlot.acceptedFromListen = true;
    return acceptSlot;
}

void AcceptServerConnection(uint16_t handle, const PendingIncoming &pendingRef, const void *eventData)
{
    PendingIncoming pending = pendingRef;
    g_pendingIncoming.erase(handle);
    auto it = g_slots.find(pending.listenSlotId);
    if (it == g_slots.end()) {
        LOG_WARN("%{public}s listen slot missing slot=%{public}d handle=%{public}u", __func__,
            pending.listenSlotId, handle);
        g_handleToSlot.erase(handle);
        (void)RFCOMM_DisconnectChannel(handle);
        return;
    }
    SockSlot &listenSlot = it->second;
    LOG_INFO("%{public}s listenSlot=%{public}d scn=%{public}d handle=%{public}u", __func__,
        listenSlot.id, listenSlot.scn, handle);
    SockSlot acceptSlot = MakeAcceptedSlot(listenSlot, pending, handle);
    ApplyConnectedMtu(acceptSlot, static_cast<const RfcommConnectedInfo *>(eventData));
    if (static_cast<int>(g_slots.size()) >= K_MAX_SLOTS) {
        LOG_ERROR("%{public}s too many slots scn=%{public}d", __func__, listenSlot.scn);
        g_handleToSlot.erase(handle);
        (void)RFCOMM_DisconnectChannel(handle);
        return;
    }
    if (!CreateSocketPair(acceptSlot)) {
        LOG_ERROR("%{public}s accept CreateSocketPair failed scn=%{public}d", __func__, listenSlot.scn);
        g_handleToSlot.erase(handle);
        (void)RFCOMM_DisconnectChannel(handle);
        return;
    }
    int appFd = acceptSlot.appFd;
    acceptSlot.appFd = BTIF_SOCK_INVALID_FD; /* ownership transferred via SCM_RIGHTS */
    if (!SendConnectSignal(listenSlot.stackFd, acceptSlot, 0, appFd)) {
        LOG_ERROR("%{public}s send accept signal failed scn=%{public}d", __func__, listenSlot.scn);
        (void)close(appFd);
        if (acceptSlot.stackFd >= 0) {
            (void)close(acceptSlot.stackFd);
        }
        g_handleToSlot.erase(handle);
        (void)RFCOMM_DisconnectChannel(handle);
        return;
    }
    (void)close(appFd);
    g_handleToSlot[handle] = acceptSlot.id;
    g_slots[acceptSlot.id] = acceptSlot;
    WakePollThread();
    LOG_INFO("%{public}s accept signal sent slot=%{public}d scn=%{public}d", __func__,
        acceptSlot.id, listenSlot.scn);
}

void HandleSlotEvent(SockSlot &slot, uint32_t eventId, const void *eventData,
    std::vector<SlotRelease> &releases);

void OnRfcConnectSuccess(SockSlot &slot, const RfcommConnectedInfo *info, std::vector<SlotRelease> &releases)
{
    if (slot.acceptedFromListen || slot.role == ROLE_LISTEN) {
        LOG_WARN("%{public}s ignore duplicated CONNECT_SUCCESS slot=%{public}d handle=%{public}u",
            __func__, slot.id, slot.rfcHandle);
        return;
    }
    if (info != nullptr) {
        slot.txMtu = info->sendMTU != 0 ? info->sendMTU : K_DEFAULT_RFC_MTU;
        slot.rxMtu = info->recvMTU != 0 ? info->recvMTU : K_DEFAULT_RFC_MTU;
    }
    slot.state = STATE_CONNECTED;
    LOG_INFO("%{public}s client CONNECT_SUCCESS slot=%{public}d scn=%{public}d", __func__, slot.id, slot.scn);
    if (!SendRfcConnectInfo(slot.stackFd, slot, 0)) {
        LOG_ERROR("%{public}s send rfcomm connect info failed slot=%{public}d scn=%{public}u",
            __func__, slot.id, slot.scn);
        SlotRelease release {};
        if (DetachSlotLocked(slot.id, release, true)) {
            releases.push_back(release);
        }
        return;
    }
    WakePollThread();
}

void HandleIncomingConnection(uint16_t handle, const void *eventData)
{
    const auto *incoming = static_cast<const RfcommIncomingInfo *>(eventData);
    if (incoming == nullptr) {
        (void)RFCOMM_RejectConnection(handle);
        return;
    }
    auto scnIt = g_scnToListenSlot.find(incoming->scn);
    if (scnIt == g_scnToListenSlot.end()) {
        LOG_ERROR("%{public}s reject: no listen for scn=%{public}u", __func__, incoming->scn);
        (void)RFCOMM_RejectConnection(handle);
        return;
    }
    auto slotIt = g_slots.find(scnIt->second);
    if (slotIt == g_slots.end() || slotIt->second.role != ROLE_LISTEN) {
        LOG_ERROR("%{public}s reject: listen slot missing scn=%{public}u", __func__, incoming->scn);
        (void)RFCOMM_RejectConnection(handle);
        return;
    }
    PendingIncoming pending {};
    pending.listenSlotId = slotIt->second.id;
    BtAddrToRaw(&incoming->addr, &pending.addr);
    g_pendingIncoming[handle] = pending;
    g_handleToSlot[handle] = slotIt->second.id;
    LOG_INFO("%{public}s CONNECT_INCOMING handle=%{public}u scn=%{public}u listenSlot=%{public}d",
        __func__, handle, incoming->scn, pending.listenSlotId);
    if (RFCOMM_AcceptConnection(handle) != RFCOMM_SUCCESS) {
        LOG_ERROR("%{public}s AcceptConnection failed handle=%{public}u scn=%{public}u",
            __func__, handle, incoming->scn);
        g_pendingIncoming.erase(handle);
        g_handleToSlot.erase(handle);
    }
}

void HandleSlotEvent(SockSlot &slot, uint32_t eventId, const void *eventData,
    std::vector<SlotRelease> &releases)
{
    switch (eventId) {
        case RFCOMM_CHANNEL_EV_CONNECT_SUCCESS: {
            const auto *info = static_cast<const RfcommConnectedInfo *>(eventData);
            OnRfcConnectSuccess(slot, info, releases);
            break;
        }
        case RFCOMM_CHANNEL_EV_CONNECT_FAIL:
        case RFCOMM_CHANNEL_EV_DISCONNECTED:
        case RFCOMM_CHANNEL_EV_DISCONNECT_SUCCESS:
        case RFCOMM_CHANNEL_EV_DISCONNECT_FAIL: {
            SlotRelease release {};
            if (DetachSlotLocked(slot.id, release, true)) {
                releases.push_back(release);
            }
            break;
        }
        case RFCOMM_CHANNEL_EV_REV_DATA:
            if (!ForwardRfcommToSocket(slot)) {
                SlotRelease release {};
                if (DetachSlotLocked(slot.id, release, true)) {
                    releases.push_back(release);
                }
            }
            break;
        case RFCOMM_CHANNEL_EV_FC_ON:
            slot.txBlocked = false;
            WakePollThread();
            break;
        default:
            break;
    }
}

void RfcEventCallback(uint16_t handle, uint32_t eventId, const void *eventData, void *context)
{
    (void)context;
    RfcCallbackScope callbackScope;
    std::vector<SlotRelease> releases;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (eventId == RFCOMM_CHANNEL_EV_CONNECT_INCOMING) {
            HandleIncomingConnection(handle, eventData);
            return;
        }
        auto pending = g_pendingIncoming.find(handle);
        if (pending != g_pendingIncoming.end()) {
            if (eventId == RFCOMM_CHANNEL_EV_CONNECT_SUCCESS) {
                AcceptServerConnection(handle, pending->second, eventData);
            } else {
                LOG_WARN("%{public}s pending handle=%{public}u event=0x%{public}x dropped",
                    __func__, handle, eventId);
                g_pendingIncoming.erase(pending);
                g_handleToSlot.erase(handle);
            }
        } else {
            SockSlot *slot = FindSlotByHandleLocked(handle);
            if (slot == nullptr) {
                LOG_WARN("%{public}s no slot for handle=%{public}u event=0x%{public}x", __func__, handle, eventId);
                return;
            }
            HandleSlotEvent(*slot, eventId, eventData, releases);
        }
    }
    for (auto &release : releases) {
        ReleaseSlotResources(release);
    }
}

bt_status_t CreatePairAndReturnAppFd(SockSlot &slot, int *sockFd)
{
    if (sockFd == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    *sockFd = BTIF_SOCK_INVALID_FD;
    if (!CreateSocketPair(slot)) {
        return BT_STATUS_SOCKET_ERROR;
    }
    *sockFd = slot.appFd;
    slot.appFd = BTIF_SOCK_INVALID_FD; /* ownership moved to caller */
    return BT_STATUS_SUCCESS;
}

static bt_status_t AllocListenScn(SockSlot &slot, int channel, uint8_t &scn)
{
    if (channel != 0 && (channel < 0 || channel > BTIF_SOCK_RFCOMM_SCN_MAX)) {
        LOG_ERROR("%{public}s invalid fixed channel=%{public}d", __func__, channel);
        return BT_STATUS_PARM_INVALID;
    }
    if (channel > 0 && channel <= BTIF_SOCK_RFCOMM_SCN_MAX) {
        uint8_t requested = static_cast<uint8_t>(channel);
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_scnToListenSlot.find(requested) != g_scnToListenSlot.end()) {
                LOG_ERROR("%{public}s scn=%{public}d already in use", __func__, static_cast<int>(requested));
                return BT_STATUS_BUSY;
            }
        }
        slot.ownScn = false;
        scn = requested;
        return BT_STATUS_SUCCESS;
    }
    uint8_t assigned = RFCOMM_AssignServerNum();
    if (assigned == 0) {
        LOG_ERROR("%{public}s AssignServerNum failed", __func__);
        return BT_STATUS_NOMEM;
    }
    slot.ownScn = true;
    scn = assigned;
    return BT_STATUS_SUCCESS;
}

static void ReleaseListenSetup(SockSlot &slot, int *sockFd, bool deregisterServer)
{
    SlotRelease release {};
    release.id = slot.id;
    release.role = ROLE_LISTEN;
    release.scn = slot.scn;
    release.ownScn = slot.ownScn;
    release.gapRegistered = slot.gapRegistered;
    release.deregisterServer = deregisterServer;
    release.stackFd = slot.stackFd;
    ReleaseSlotResources(release);
    if (sockFd != nullptr && *sockFd >= 0) {
        (void)close(*sockFd);
        *sockFd = BTIF_SOCK_INVALID_FD;
    }
    slot.stackFd = BTIF_SOCK_INVALID_FD;
    slot.appFd = BTIF_SOCK_INVALID_FD;
}

static bool InitListenSlot(SockSlot &slot, btsock_type_t type, const bluetooth::Uuid *serviceUuid, int flags)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (static_cast<int>(g_slots.size()) >= K_MAX_SLOTS) {
        return false;
    }
    slot.id = g_nextSlotId.fetch_add(1);
    slot.type = type;
    slot.role = ROLE_LISTEN;
    slot.state = STATE_LISTENING;
    slot.flags = flags;
    if (serviceUuid != nullptr) {
        slot.uuid = *serviceUuid;
    }
    return true;
}

static bool InsertRfcommListenSlot(uint8_t scn, SockSlot &slot, int *sockFd)
{
    bool inserted = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!IsSocketStopping()) {
            g_scnToListenSlot[scn] = slot.id;
            g_slots[slot.id] = slot;
            inserted = true;
        }
    }
    if (!inserted) {
        ReleaseListenSetup(slot, sockFd, true);
        return false;
    }
    WakePollThread();
    return true;
}

static bt_status_t ListenRfcomm(btsock_type_t type, const bluetooth::Uuid *serviceUuid, int channel,
    int *sockFd, int flags)
{
    if (IsSocketStopping()) {
        return BT_STATUS_FAIL;
    }
    EnsurePollThread();

    SockSlot slot {};
    if (!InitListenSlot(slot, type, serviceUuid, flags)) {
        return BT_STATUS_NOMEM;
    }

    uint8_t scn = 0;
    bt_status_t scnRet = AllocListenScn(slot, channel, scn);
    if (scnRet != BT_STATUS_SUCCESS) {
        return scnRet;
    }
    slot.scn = scn;
    slot.channel = scn;

    bt_status_t ret = CreatePairAndReturnAppFd(slot, sockFd);
    if (ret != BT_STATUS_SUCCESS) {
        if (slot.ownScn) {
            (void)RFCOMM_FreeServerNum(scn);
        }
        return ret;
    }

    int registerRet = RFCOMM_RegisterServer(scn, K_DEFAULT_RFC_MTU, K_RFC_EVENTS, RfcEventCallback, nullptr);
    if (registerRet != RFCOMM_SUCCESS) {
        LOG_ERROR("%{public}s RegisterServer failed ret=%{public}d", __func__, registerRet);
        ReleaseListenSetup(slot, sockFd, false);
        return BT_STATUS_SOCKET_ERROR;
    }

    slot.gapRegistered = RegisterIncomingRfcommGap(scn, flags);
    if (slot.ownScn && !SendChannel(slot.stackFd, slot.channel)) {
        LOG_ERROR("%{public}s SendChannel failed", __func__);
        ReleaseListenSetup(slot, sockFd, true);
        return BT_STATUS_SOCKET_ERROR;
    }

    if (!InsertRfcommListenSlot(scn, slot, sockFd)) {
        return BT_STATUS_FAIL;
    }
    LOG_INFO("%{public}s ok slot=%{public}d scn=%{public}u", __func__, slot.id, scn);
    return BT_STATUS_SUCCESS;
}

static bt_status_t SockListen(btsock_type_t type, const char *service_name, const bluetooth::Uuid *service_uuid,
    int channel, int *sock_fd, int flags, int callingUid, int callingPid, const char *appName)
{
    (void)service_name;
    (void)callingPid;
    (void)appName;
    (void)callingUid;
    LOG_INFO("%{public}s type=%{public}d channel=%{public}d flags=%{public}d", __func__,
        static_cast<int>(type), channel, flags);
    if (sock_fd == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    *sock_fd = BTIF_SOCK_INVALID_FD;
    if (type == BTSOCK_RFCOMM) {
        return ListenRfcomm(type, service_uuid, channel, sock_fd, flags);
    }
    if (type == BTSOCK_L2CAP) {
        return ListenL2cap(channel, sock_fd, flags);
    }
    LOG_ERROR("%{public}s unsupported type=%{public}d", __func__, static_cast<int>(type));
    return BT_STATUS_UNSUPPORTED;
}

static bt_status_t ReleaseConnectSetup(SockSlot &slot, int *sockFd, uint16_t rfcHandle = 0)
{
    SlotRelease release {};
    release.id = slot.id;
    release.role = slot.role;
    release.scn = slot.scn;
    release.gapOutRfcommRegistered = slot.gapOutRfcommRegistered;
    if (rfcHandle != 0) {
        release.rfcHandle = rfcHandle;
        release.disconnectRfc = true;
    }
    release.stackFd = slot.stackFd;
    ReleaseSlotResources(release);
    if (sockFd != nullptr && *sockFd >= 0) {
        (void)close(*sockFd);
        *sockFd = BTIF_SOCK_INVALID_FD;
    }
    slot.stackFd = BTIF_SOCK_INVALID_FD;
    slot.appFd = BTIF_SOCK_INVALID_FD;
    return BT_STATUS_FAIL;
}

static bt_status_t StartRfcommConnect(SockSlot &slot, int *sockFd)
{
    BtAddr btAddr {};
    RawToBtAddr(slot.addr, &btAddr);
    RfcommConnectReqInfo req {};
    req.addr = btAddr;
    req.scn = slot.scn;
    req.mtu = K_DEFAULT_RFC_MTU;
    req.eventMask = K_RFC_EVENTS;
    req.callback = RfcEventCallback;
    req.context = nullptr;

    uint16_t handle = 0;
    int ret = RFCOMM_ConnectChannel(&req, &handle);
    if (ret != RFCOMM_SUCCESS) {
        LOG_ERROR("%{public}s (rfcomm) RFCOMM_ConnectChannel failed ret=%{public}d", __func__, ret);
        return ReleaseConnectSetup(slot, sockFd);
    }
    slot.rfcHandle = handle;
    slot.state = STATE_CONNECTING;
    bool inserted = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!IsSocketStopping()) {
            g_handleToSlot[handle] = slot.id;
            g_slots[slot.id] = slot;
            inserted = true;
        }
    }
    if (!inserted) {
        return ReleaseConnectSetup(slot, sockFd, handle);
    }

    if (!SendChannel(slot.stackFd, slot.channel)) {
        LOG_ERROR("%{public}s (rfcomm) SendChannel failed", __func__);
        EraseSlot(slot.id);
        if (sockFd != nullptr && *sockFd >= 0) {
            (void)close(*sockFd);
            *sockFd = BTIF_SOCK_INVALID_FD;
        }
        slot.stackFd = BTIF_SOCK_INVALID_FD;
        slot.appFd = BTIF_SOCK_INVALID_FD;
        return BT_STATUS_SOCKET_ERROR;
    }
    WakePollThread();
    LOG_INFO("%{public}s (rfcomm) ok slot=%{public}d handle=%{public}u scn=%{public}d", __func__,
        slot.id, handle, slot.channel);
    return BT_STATUS_SUCCESS;
}

static bt_status_t ConnectRfcomm(const RawAddress *bdAddr, btsock_type_t type, const bluetooth::Uuid *uuid,
    int channel, int *sockFd, int flags)
{
    if (IsSocketStopping()) {
        return BT_STATUS_FAIL;
    }
    LOG_INFO("%{public}s (rfcomm) type=%{public}d channel=%{public}d flags=%{public}d", __func__,
        static_cast<int>(type), channel, flags);
    if (sockFd == nullptr || bdAddr == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    *sockFd = BTIF_SOCK_INVALID_FD;
    if (channel <= 0 || channel > BTIF_SOCK_RFCOMM_SCN_MAX) {
        LOG_ERROR("%{public}s (rfcomm) channel/SCN required (got %{public}d)", __func__, channel);
        return BT_STATUS_PARM_INVALID;
    }

    EnsurePollThread();

    SockSlot slot {};
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (static_cast<int>(g_slots.size()) >= K_MAX_SLOTS) {
            return BT_STATUS_NOMEM;
        }
        slot.id = g_nextSlotId.fetch_add(1);
        slot.type = type;
        slot.role = ROLE_CONNECTION;
        slot.state = STATE_CONNECTING;
        slot.addr = *bdAddr;
        slot.channel = channel;
        slot.scn = static_cast<uint8_t>(channel);
        slot.flags = flags;
        if (uuid != nullptr) {
            slot.uuid = *uuid;
        }
    }

    bt_status_t st = CreatePairAndReturnAppFd(slot, sockFd);
    if (st != BT_STATUS_SUCCESS) {
        return st;
    }
    slot.gapOutRfcommRegistered = RegisterOutgoingRfcommGap(slot.scn, flags);
    return StartRfcommConnect(slot, sockFd);
}

static bt_status_t SockConnect(const RawAddress *bd_addr, btsock_type_t type, const bluetooth::Uuid *uuid,
    int channel, int *sock_fd, int flags, int callingUid, int callingPid, const char *appName)
{
    (void)callingPid;
    (void)appName;
    (void)callingUid;
    if (type == BTSOCK_RFCOMM) {
        return ConnectRfcomm(bd_addr, type, uuid, channel, sock_fd, flags);
    }
    if (type == BTSOCK_L2CAP) {
        return ConnectL2cap(bd_addr, uuid, channel, sock_fd, flags);
    }
    LOG_ERROR("%{public}s unsupported type=%{public}d", __func__, static_cast<int>(type));
    return BT_STATUS_UNSUPPORTED;
}

static void SockRequestMaxTxDataLength(const RawAddress &bd_addr)
{
    (void)bd_addr;
}

}  // namespace

static const btsock_interface_t g_sockInterface = {
    sizeof(btsock_interface_t),
    SockListen,
    SockConnect,
    SockRequestMaxTxDataLength,
};

const btsock_interface_t *btif_sock_get_interface(void)
{
    return &g_sockInterface;
}

namespace bluetooth {
namespace btif {
namespace sock {

static std::atomic<bool> g_stopping {false};

void CleanupSockets()
{
    std::vector<SlotRelease> releases;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_stopping.store(true);
        std::vector<int> ids;
        for (auto &kv : g_slots) {
            ids.push_back(kv.first);
        }
        for (int id : ids) {
            SlotRelease release {};
            if (DetachSlotLocked(id, release, true)) {
                releases.push_back(release);
            }
        }
        g_pendingIncoming.clear();
        g_handleToSlot.clear();
        g_scnToListenSlot.clear();
    }
    for (auto &release : releases) {
        ReleaseSlotResources(release);
    }
    StopPollThread();
    StopReleaseWorker();
    CleanupL2capConnections();
    CleanupL2capServers();
    g_stopping.store(false);
}

bool IsSocketStopping()
{
    return g_stopping.load();
}

}  // namespace sock
}  // namespace btif
}  // namespace bluetooth

const void *ProfileInterfaces::GetSocket()
{
    return &g_sockInterface;
}
