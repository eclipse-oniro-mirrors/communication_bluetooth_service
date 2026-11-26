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
#define LOG_TAG "btif_sock_l2cap"
#endif

#include "btif/profiles/socket/socket.h"
#include "btif/profiles/socket/socket_fd_util.h"
#include "btif/profiles/socket/socket_l2cap.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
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

using namespace btif_sock_util;

namespace bluetooth {
namespace btif {
namespace sock {

class BtifSockConnection;

struct BtifSockServer {
    int transportFd = BTIF_SOCK_INVALID_FD;
    int appFd = BTIF_SOCK_INVALID_FD;
    btsock_type_t type = BTSOCK_L2CAP;
    uint16_t lpsm = 0;
    bool dynamicPsm = false;
    int flags = 0;
    bool gapRegistered = false;
    std::atomic_bool closed {false};
};

class BtifSockConnection {
public:
    int transportFd_ = BTIF_SOCK_INVALID_FD;
    int wakeFd_ = BTIF_SOCK_INVALID_FD;
    int wakeWriteFd_ = BTIF_SOCK_INVALID_FD;
    uint16_t handle_ = 0;
    btsock_type_t type_ = BTSOCK_L2CAP;
    bool isServer_ = false;
    RawAddress bdAddr_ {};
    uint16_t sendMtu_ = 0;
    uint16_t recvMtu_ = 0;
    uint32_t channelValue_ = 0;
    std::string uuidString_;
    std::shared_ptr<BtifSockServer> server_;
    uint64_t sessionId_ = 0;

    std::atomic_bool closed_ {false};
    uint16_t aclRefHandle_ = 0;
    bool aclRefHeld_ = false;
    uint16_t localPsm_ = 0;          /* client-side service PSM registered in SockConnectL2cap */
    bool gapOutL2capRegistered_ = false;
    int flags_ = 0;
    RawAddress peerAddr_ {};               /* stack order (not byte-swapped), for GAP requests */
    std::atomic_bool secRequested_ {false};
    std::atomic_bool stackDataReady_ {false};
    std::atomic_bool delivered_ {false};
    std::atomic<int> l2capConfigState_ {0};
    std::atomic<uint8_t> dataMode_ {L2CAP_BASIC_MODE};
    std::atomic_bool remoteBusy_ {false};
    std::mutex remoteBusyMutex_;
    std::condition_variable remoteBusyCv_;

    std::mutex dataMutex_;
    std::vector<uint8_t> pendingData_;
    std::vector<uint8_t> pendingTxData_;
    std::mutex stackMutex_;
    std::mutex closeMutex_;
    std::thread forwardThread_;

    ~BtifSockConnection();
    void ForwardLoop();
    bool OnAppDataAvailable();
    void OnStackDataAvailable();
    void WaitRemoteReady();
    void QueueStackData(const uint8_t *data, size_t len);
    void QueueTxData(const uint8_t *data, size_t len);
    void FlushPendingToApp();
    void FlushPendingTxToStack();
    void JoinForwardThread();
    void WakeThread();
    void Close();
    void CloseFds();

private:
    bool SendToStack(const uint8_t *data, size_t len);
};

struct L2capSecurityRef {
    uint16_t mode = 0;
    int refCount = 0;
};

static std::mutex g_l2capSecurityMutex;
static std::map<uint16_t, L2capSecurityRef> g_outgoingSecurityRef;
static std::map<uint16_t, L2capSecurityRef> g_incomingSecurityRef;

static uint16_t ComputeSecurityMode(int flags)
{
    uint16_t mode = 0;
    if ((flags & BTSOCK_FLAG_AUTH) != 0) {
        mode |= GAP_SEC_IN_AUTHENTICATION | GAP_SEC_OUT_AUTHENTICATION;
    }
    if ((flags & BTSOCK_FLAG_ENCRYPT) != 0) {
        mode |= GAP_SEC_IN_ENCRYPTION | GAP_SEC_OUT_ENCRYPTION;
    }
    return mode;
}

static GapServiceSecurityInfo BuildSecurityInfo(uint16_t psm, GAP_ServiceConnectDirection direction)
{
    GapServiceSecurityInfo info {};
    info.direction = direction;
    info.serviceId = UNKNOWN_SERVICE;
    info.protocolId = SEC_PROTOCOL_L2CAP;
    info.channelId.l2capPsm = psm;
    return info;
}

static bool UpgradeL2capGapRegistration(uint16_t psm, uint16_t newMode, uint16_t oldMode, int oldRef,
    GAP_ServiceConnectDirection direction, std::map<uint16_t, L2capSecurityRef> &refMap)
{
    uint16_t combinedMode = oldMode | newMode;
    GapServiceSecurityInfo securityInfo = BuildSecurityInfo(psm, direction);
    int gapRet = GAPIF_DeregisterServiceSecurity(nullptr, &securityInfo);
    LOG_INFO("%{public}s upgrade deregister psm=0x%{public}04X dir=%{public}d gapRet=%{public}d oldRef=%{public}d",
        __func__, psm, direction, gapRet, oldRef);

    gapRet = GAPIF_RegisterServiceSecurity(nullptr, &securityInfo, combinedMode);
    LOG_INFO("%{public}s upgrade register psm=0x%{public}04X dir=%{public}d mode=%{public}d gapRet=%{public}d",
        __func__, psm, direction, static_cast<int>(combinedMode), gapRet);
    if (gapRet != BT_SUCCESS && gapRet != GAP_ERR_REPEATED) {
        gapRet = GAPIF_RegisterServiceSecurity(nullptr, &securityInfo, oldMode);
        LOG_INFO("%{public}s restore old register psm=0x%{public}04X dir=%{public}d mode=%{public}d gapRet=%{public}d",
            __func__, psm, direction, static_cast<int>(oldMode), gapRet);
        if (gapRet == BT_SUCCESS || gapRet == GAP_ERR_REPEATED) {
            L2capSecurityRef restore {};
            restore.mode = oldMode;
            restore.refCount = oldRef;
            refMap[psm] = restore;
        }
        return false;
    }
    L2capSecurityRef ref {};
    ref.mode = combinedMode;
    ref.refCount = oldRef + 1;
    refMap[psm] = ref;
    return true;
}

/* Register L2CAP GAP security with reference counting.
 * - First register: refCount=1, mode from flags.
 * - Same mode re-register: refCount++.
 * - Mode upgrade: deregister old, register combined mode (old | new),
 *   refCount++. On upgrade failure, restore old registration.
 * - Hard failure (non-repeated GAP error): return false.
 * INCOMING with mode==0 is rejected immediately. */
static bool RegisterL2capGapWithRef(uint16_t psm, int flags, GAP_ServiceConnectDirection direction,
    std::map<uint16_t, L2capSecurityRef> &refMap)
{
    uint16_t mode = ComputeSecurityMode(flags);
    if (mode == 0 && direction == INCOMING) {
        return false;
    }

    std::lock_guard<std::mutex> lock(g_l2capSecurityMutex);
    auto it = refMap.find(psm);
    if (it != refMap.end()) {
        if ((it->second.mode & mode) == mode) {
            it->second.refCount++;
            LOG_INFO("%{public}s ref++ psm=0x%{public}04X dir=%{public}d ref=%{public}d",
                __func__, psm, direction, it->second.refCount);
            return true;
        }
        uint16_t oldMode = it->second.mode;
        int oldRef = it->second.refCount;
        refMap.erase(it);
        return UpgradeL2capGapRegistration(psm, mode, oldMode, oldRef, direction, refMap);
    }

    GapServiceSecurityInfo securityInfo = BuildSecurityInfo(psm, direction);
    int gapRet = GAPIF_RegisterServiceSecurity(nullptr, &securityInfo, mode);
    LOG_INFO("%{public}s register psm=0x%{public}04X dir=%{public}d mode=%{public}d gapRet=%{public}d",
        __func__, psm, direction, static_cast<int>(mode), gapRet);
    if (gapRet != BT_SUCCESS && gapRet != GAP_ERR_REPEATED) {
        return false;
    }
    L2capSecurityRef ref {};
    ref.mode = mode;
    ref.refCount = 1;
    refMap[psm] = ref;
    return true;
}

static void DeregisterL2capGapWithRef(uint16_t psm, GAP_ServiceConnectDirection direction,
    std::map<uint16_t, L2capSecurityRef> &refMap)
{
    std::lock_guard<std::mutex> lock(g_l2capSecurityMutex);
    auto it = refMap.find(psm);
    if (it == refMap.end()) {
        return;
    }
    it->second.refCount--;
    LOG_INFO("%{public}s ref-- psm=0x%{public}04X dir=%{public}d ref=%{public}d",
        __func__, psm, direction, it->second.refCount);
    if (it->second.refCount > 0) {
        return;
    }
    GapServiceSecurityInfo securityInfo {};
    securityInfo.direction = direction;
    securityInfo.serviceId = UNKNOWN_SERVICE;
    securityInfo.protocolId = SEC_PROTOCOL_L2CAP;
    securityInfo.channelId.l2capPsm = psm;
    int gapRet = GAPIF_DeregisterServiceSecurity(nullptr, &securityInfo);
    LOG_INFO("%{public}s deregister psm=0x%{public}04X dir=%{public}d gapRet=%{public}d",
        __func__, psm, direction, gapRet);
    refMap.erase(it);
}

std::mutex g_l2capMutex;
std::map<uint16_t, std::shared_ptr<BtifSockServer>> g_l2capServers;
std::map<uint16_t, std::shared_ptr<BtifSockConnection>> g_l2capConnections;
std::map<const BtifSockConnection *, std::shared_ptr<BtifSockConnection>> g_connectionsByPointer;
std::map<uint64_t, std::shared_ptr<BtifSockConnection>> g_connectionsBySessionId;
std::map<std::string, uint16_t> g_l2capCidByUuid;
uint16_t g_nextLocalPsm = BTIF_SOCK_L2CAP_LOCAL_PSM_BASE;
std::atomic<uint64_t> g_nextSessionId {1};

void L2capRecvConnectionReqCallback(uint16_t lcid, uint8_t id, const L2capConnectionInfo *info,
    uint16_t lpsm, void *ctx);
void L2capRecvConnectionRspCallback(uint16_t lcid, const L2capConnectionInfo *info, uint16_t result,
    uint16_t status, void *ctx);
void L2capRecvConfigReqCallback(uint16_t lcid, uint8_t id, const L2capConfigInfo *cfg, void *ctx);
void L2capRecvConfigRspCallback(uint16_t lcid, const L2capConfigInfo *cfg, uint16_t result, void *ctx);
void L2capRecvDisconnectionReqCallback(uint16_t lcid, uint8_t id, void *ctx);
void L2capRecvDisconnectionRspCallback(uint16_t lcid, void *ctx);
void L2capDisconnectAbnormalCallback(uint16_t lcid, uint8_t reason, void *ctx);
void L2capRecvDataCallback(uint16_t lcid, Packet *pkt, void *ctx);
void L2capRemoteBusyCallback(uint16_t lcid, uint8_t isBusy, void *ctx);

void L2capReverseAddress(const RawAddress &src, RawAddress *dst)
{
    if (dst == nullptr) {
        return;
    }
    for (size_t i = 0; i < RawAddress::kLength; i++) {
        dst->address[i] = src.address[RawAddress::kLength - 1 - i];
    }
}

int L2capSetNonBlocking(int fd)
{
    return SetNonBlocking(fd) ? 0 : -1;
}

void BuildL2capConfig(L2capConfigInfo *cfg)
{
    if (cfg == nullptr) {
        return;
    }
    if (memset_s(cfg, sizeof(*cfg), 0, sizeof(L2capConfigInfo)) != EOK) {
        LOG_ERROR("clear l2cap config failed");
        return;
    }
    cfg->mtu = BTIF_SOCK_L2CAP_MTU;
    cfg->flushTimeout = BTIF_SOCK_L2CAP_FLUSH_TIMEOUT;
    cfg->fcs = BTIF_SOCK_L2CAP_FCS;
    cfg->rfc.mode = BTIF_SOCK_L2CAP_RFC_MODE;
}

/* Outgoing L2CAP security: without this register the stack aborts the security
 * procedure for PSM 0x1025 locally and the L2CAP Connection Request never
 * reaches the air. Mirrors RegisterOutgoingRfcommGap for the RFCOMM path.
 * Returns true if this call created a new register (caller must deregister). */
bool RegisterOutgoingL2capGap(uint16_t rpsm, int flags)
{
    return RegisterL2capGapWithRef(rpsm, flags, OUTGOING, g_outgoingSecurityRef);
}

void DeregisterOutgoingL2capGap(uint16_t rpsm)
{
    DeregisterL2capGapWithRef(rpsm, OUTGOING, g_outgoingSecurityRef);
}

bool RegisterIncomingL2capGap(uint16_t lpsm, int flags)
{
    return RegisterL2capGapWithRef(lpsm, flags, INCOMING, g_incomingSecurityRef);
}

void DeregisterIncomingL2capGap(uint16_t lpsm)
{
    DeregisterL2capGapWithRef(lpsm, INCOMING, g_incomingSecurityRef);
}

uint16_t AllocLocalPsm()
{
    std::lock_guard<std::mutex> lock(g_l2capMutex);
    for (uint16_t scanned = 0; scanned <= BTIF_SOCK_L2CAP_PSM_MAX - BTIF_SOCK_L2CAP_LOCAL_PSM_BASE;
        scanned += BTIF_SOCK_L2CAP_PSM_STEP) {
        uint16_t psm = g_nextLocalPsm;
        g_nextLocalPsm += BTIF_SOCK_L2CAP_PSM_STEP;
        if (g_nextLocalPsm > BTIF_SOCK_L2CAP_PSM_MAX) {
            g_nextLocalPsm = BTIF_SOCK_L2CAP_LOCAL_PSM_BASE;
        }
        if (g_l2capServers.find(psm) == g_l2capServers.end()) {
            return psm;
        }
    }
    LOG_ERROR("AllocLocalPsm exhausted, no free psm");
    return 0;
}

std::shared_ptr<BtifSockConnection> FindConnByPointer(const BtifSockConnection *conn)
{
    std::lock_guard<std::mutex> lock(g_l2capMutex);
    auto it = g_connectionsByPointer.find(conn);
    if (it != g_connectionsByPointer.end()) {
        return it->second;
    }
    return nullptr;
}

std::shared_ptr<BtifSockConnection> FindConnBySessionId(uint64_t sessionId)
{
    std::lock_guard<std::mutex> lock(g_l2capMutex);
    auto it = g_connectionsBySessionId.find(sessionId);
    if (it != g_connectionsBySessionId.end()) {
        return it->second;
    }
    return nullptr;
}

std::shared_ptr<BtifSockConnection> FindL2capConnection(uint16_t lcid, void *ctx)
{
    std::lock_guard<std::mutex> lock(g_l2capMutex);
    auto it = g_l2capConnections.find(lcid);
    if (it != g_l2capConnections.end()) {
        return it->second;
    }
    auto sit = g_connectionsBySessionId.find(reinterpret_cast<uintptr_t>(ctx));
    if (sit != g_connectionsBySessionId.end()) {
        return sit->second;
    }
    return nullptr;
}

void EraseL2capConnection(uint16_t lcid)
{
    std::lock_guard<std::mutex> lock(g_l2capMutex);
    auto it = g_l2capConnections.find(lcid);
    if (it != g_l2capConnections.end()) {
        g_connectionsByPointer.erase(it->second.get());
        g_connectionsBySessionId.erase(it->second->sessionId_);
        g_l2capConnections.erase(it);
    }
    for (auto cit = g_l2capCidByUuid.begin(); cit != g_l2capCidByUuid.end();) {
        if (cit->second == lcid) {
            cit = g_l2capCidByUuid.erase(cit);
        } else {
            ++cit;
        }
    }
}

int CreateL2capSocketPair(BtifSockConnection *conn, int *appFd)
{
    if (conn == nullptr || appFd == nullptr) {
        return -1;
    }
    int socketPair[2] = {BTIF_SOCK_INVALID_FD, BTIF_SOCK_INVALID_FD};
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, socketPair) != 0) {
        return -1;
    }
    int appFlags = fcntl(socketPair[0], F_GETFD);
    if (appFlags >= 0) {
        (void)fcntl(socketPair[0], F_SETFD, appFlags | FD_CLOEXEC);
    }
    int transportFlags = fcntl(socketPair[1], F_GETFD);
    if (transportFlags >= 0) {
        (void)fcntl(socketPair[1], F_SETFD, transportFlags | FD_CLOEXEC);
    }
    if (L2capSetNonBlocking(socketPair[1]) != 0) {
        (void)close(socketPair[0]);
        (void)close(socketPair[1]);
        return -1;
    }
    conn->transportFd_ = socketPair[1];
    *appFd = socketPair[0];
    return 0;
}

int CreateWakePipe(BtifSockConnection *conn)
{
    if (conn == nullptr) {
        return -1;
    }
    int pipeFd[2] = {BTIF_SOCK_INVALID_FD, BTIF_SOCK_INVALID_FD};
    if (pipe(pipeFd) != 0) {
        return -1;
    }
    int readFlags = fcntl(pipeFd[0], F_GETFD);
    if (readFlags >= 0) {
        (void)fcntl(pipeFd[0], F_SETFD, readFlags | FD_CLOEXEC);
    }
    int writeFlags = fcntl(pipeFd[1], F_GETFD);
    if (writeFlags >= 0) {
        (void)fcntl(pipeFd[1], F_SETFD, writeFlags | FD_CLOEXEC);
    }
    if (L2capSetNonBlocking(pipeFd[1]) != 0) {
        (void)close(pipeFd[0]);
        (void)close(pipeFd[1]);
        return -1;
    }
    conn->wakeFd_ = pipeFd[0];
    conn->wakeWriteFd_ = pipeFd[1];
    return 0;
}

std::atomic<int> g_forwardThreadCount {0};
constexpr int K_FORWARD_THREAD_WARN_THRESHOLD = 16;
constexpr int K_MAX_L2CAP_CONNECTIONS = 64;
constexpr size_t K_MAX_L2CAP_PENDING_BYTES = 512 * 1024;

BtifSockConnection::~BtifSockConnection()
{
    JoinForwardThread();
}

void BtifSockConnection::JoinForwardThread()
{
    if (!forwardThread_.joinable()) {
        return;
    }
    if (forwardThread_.get_id() == std::this_thread::get_id()) {
        forwardThread_.detach();
        return;
    }
    forwardThread_.join();
}

void StartForwardThread(const std::shared_ptr<BtifSockConnection> &conn)
{
    if (conn == nullptr || conn->forwardThread_.joinable()) {
        return;
    }
    int running = g_forwardThreadCount.fetch_add(1) + 1;
    if (running > K_FORWARD_THREAD_WARN_THRESHOLD) {
        LOG_WARN("forward thread count %{public}d exceeds threshold %{public}d, check connection release",
            running, K_FORWARD_THREAD_WARN_THRESHOLD);
    }
    conn->forwardThread_ = std::thread([conn]() {
        conn->ForwardLoop();
        int left = g_forwardThreadCount.fetch_sub(1) - 1;
        (void)left;
    });
}

void BtifSockConnection::WakeThread()
{
    int fd = BTIF_SOCK_INVALID_FD;
    {
        std::lock_guard<std::mutex> lock(closeMutex_);
        fd = wakeWriteFd_;
    }
    if (fd >= 0) {
        uint8_t byte = BTIF_SOCK_WAKE_BYTE;
        (void)write(fd, &byte, sizeof(byte));
    }
}

void BtifSockConnection::CloseFds()
{
    std::lock_guard<std::mutex> lock(closeMutex_);
    if (transportFd_ >= 0) {
        (void)shutdown(transportFd_, SHUT_RDWR);
        (void)close(transportFd_);
        transportFd_ = BTIF_SOCK_INVALID_FD;
    }
    if (wakeFd_ >= 0) {
        (void)close(wakeFd_);
        wakeFd_ = BTIF_SOCK_INVALID_FD;
    }
    if (wakeWriteFd_ >= 0) {
        (void)close(wakeWriteFd_);
        wakeWriteFd_ = BTIF_SOCK_INVALID_FD;
    }
}

void BtifSockConnection::Close()
{
    bool alreadyClosed = closed_.exchange(true);
    LOG_INFO("BtifSockConnection::Close handle=%{public}u type=%{public}d isServer=%{public}d "
        "alreadyClosed=%{public}d transportFd=%{public}d", handle_, type_, isServer_ ? 1 : 0,
        alreadyClosed ? 1 : 0, transportFd_);
    if (alreadyClosed) {
        return;
    }
    if (type_ == BTSOCK_RFCOMM) {
        if (handle_ != 0) {
            LOG_INFO("BtifSockConnection::Close RFCOMM_DisconnectChannel handle:%{public}u", handle_);
            (void)RFCOMM_DisconnectChannel(handle_);
        }
    } else {
        if (handle_ != 0) {
            LOG_INFO("BtifSockConnection::Close L2CIF_DisconnectionReq lcid=%{public}u", handle_);
            L2CIF_DisconnectionReq(handle_, nullptr);
        }
        if (localPsm_ != 0) {
            LOG_INFO("BtifSockConnection::Close L2CIF_DeregisterService lpsm=0x%{public}04X", localPsm_);
            L2CIF_DeregisterService(localPsm_, nullptr);
            localPsm_ = 0;
        }
        if (gapOutL2capRegistered_) {
            DeregisterOutgoingL2capGap(static_cast<uint16_t>(channelValue_));
            gapOutL2capRegistered_ = false;
        }
    }
    if (aclRefHeld_) {
        LOG_INFO("BtifSockConnection::Close BTM_AclRelease handle:%{public}u", aclRefHandle_);
        BTM_AclRelease(aclRefHandle_);
        aclRefHeld_ = false;
    }
    WakeThread();
}

bool BtifSockConnection::SendToStack(const uint8_t *data, size_t len)
{
    if (closed_.load() || data == nullptr || len == 0) {
        return false;
    }
    Packet *pkt = PacketMalloc(0, 0, static_cast<uint32_t>(len));
    if (pkt == nullptr) {
        return false;
    }
    if (PacketPayloadWrite(pkt, data, 0, static_cast<uint32_t>(len)) != len) {
        PacketFree(pkt);
        return false;
    }
    std::lock_guard<std::mutex> lock(stackMutex_);
    if (type_ == BTSOCK_RFCOMM) {
        int ret = RFCOMM_Write(handle_, pkt);
        if (ret != BT_SUCCESS) {
            LOG_ERROR("BtifSockConnection::SendToStack RFCOMM_Write fail handle:%{public}u "
                "len:%{public}d ret:%{public}d errno:%{public}d closed:%{public}d isServer:%{public}d",
                handle_, static_cast<int>(len), ret, errno, closed_.load() ? 1 : 0, isServer_ ? 1 : 0);
        } else {
            LOG_INFO("BtifSockConnection::SendToStack RFCOMM_Write handle:%{public}u len:%{public}d ret:%{public}d "
                "sendMtu:%{public}u type:%{public}d isServer:%{public}d closed:%{public}d",
                handle_, static_cast<int>(len), ret, sendMtu_, type_, isServer_ ? 1 : 0, closed_.load() ? 1 : 0);
        }
        PacketFree(pkt);
        return ret == BT_SUCCESS;
    }
    int ret = L2CIF_SendData(handle_, pkt, nullptr);
    if (ret != BT_SUCCESS) {
        LOG_ERROR("BtifSockConnection::SendToStack L2CIF_SendData fail lcid:%{public}u "
            "len:%{public}d ret:%{public}d errno:%{public}d closed:%{public}d",
            handle_, static_cast<int>(len), ret, errno, closed_.load() ? 1 : 0);
    } else {
        LOG_INFO("BtifSockConnection::SendToStack L2CIF_SendData lcid:%{public}u len:%{public}d ret:%{public}d",
            handle_, static_cast<int>(len), ret);
    }
    PacketFree(pkt);
    return ret == BT_SUCCESS;
}

void BtifSockConnection::WaitRemoteReady()
{
    if (type_ != BTSOCK_L2CAP) {
        return;
    }
    std::unique_lock<std::mutex> lock(remoteBusyMutex_);
    remoteBusyCv_.wait_for(lock, std::chrono::milliseconds(BTIF_SOCK_REMOTE_BUSY_TIMEOUT_MS),
        [this] { return !remoteBusy_.load() || closed_.load(); });
}

bool BtifSockConnection::OnAppDataAvailable()
{
    int fd = BTIF_SOCK_INVALID_FD;
    {
        std::lock_guard<std::mutex> lock(closeMutex_);
        fd = transportFd_;
    }
    if (fd < 0) {
        return false;
    }
    uint8_t buf[BTIF_SOCK_L2CAP_MTU] = {0};
    size_t writeMtu = sendMtu_ > 0 ? sendMtu_ : BTIF_SOCK_L2CAP_MTU;
    writeMtu = std::min(writeMtu, static_cast<size_t>(BTIF_SOCK_L2CAP_MTU));
    for (int round = 0; round < K_MAX_READ_ROUNDS; ++round) {
        WaitRemoteReady();
        ssize_t n = read(fd, buf, writeMtu);
        LOG_INFO("BtifSockConnection::OnAppDataAvailable handle:%{public}u read:%{public}d errno:%{public}d",
            handle_, static_cast<int>(n), n < 0 ? errno : 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return true;
            }
            return false;
        }
        if (n == 0) {
            return false;
        }
        if (!SendToStack(buf, static_cast<size_t>(n))) {
            QueueTxData(buf, static_cast<size_t>(n));
            return true;
        }
        if (n < static_cast<ssize_t>(writeMtu)) {
            break;
        }
    }
    return true;
}

void BtifSockConnection::OnStackDataAvailable()
{
    stackDataReady_.store(false);
    if (type_ != BTSOCK_RFCOMM) {
        return;
    }
    Packet *pkt = nullptr;
    while (RFCOMM_Read(handle_, &pkt) == RFCOMM_SUCCESS && pkt != nullptr) {
        uint32_t len = PacketPayloadSize(pkt);
        if (len > 0) {
            std::vector<uint8_t> data(len);
            (void)PacketPayloadRead(pkt, data.data(), 0, len);
            QueueStackData(data.data(), len);
        }
        PacketFree(pkt);
        pkt = nullptr;
    }
}

void BtifSockConnection::QueueStackData(const uint8_t *data, size_t len)
{
    if (data == nullptr || len == 0) {
        return;
    }
    bool overflow = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (pendingData_.size() + len > K_MAX_L2CAP_PENDING_BYTES) {
            overflow = true;
        } else {
            pendingData_.insert(pendingData_.end(), data, data + len);
        }
    }
    if (overflow) {
        LOG_ERROR("BtifSockConnection::QueueStackData pending exceed limit handle:%{public}u", handle_);
        Close();
        CloseFds();
        return;
    }
    WakeThread();
}

void BtifSockConnection::QueueTxData(const uint8_t *data, size_t len)
{
    if (data == nullptr || len == 0) {
        return;
    }
    bool overflow = false;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (pendingTxData_.size() + len > K_MAX_L2CAP_PENDING_BYTES) {
            overflow = true;
        } else {
            pendingTxData_.insert(pendingTxData_.end(), data, data + len);
        }
    }
    if (overflow) {
        LOG_ERROR("BtifSockConnection::QueueTxData pending exceed limit handle:%{public}u", handle_);
        Close();
        CloseFds();
        return;
    }
    WakeThread();
}

void BtifSockConnection::FlushPendingTxToStack()
{
    std::vector<uint8_t> data;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        if (pendingTxData_.empty() || closed_.load()) {
            return;
        }
        data.swap(pendingTxData_);
    }
    WaitRemoteReady();
    size_t offset = 0;
    size_t chunkSize = sendMtu_ > 0 ? sendMtu_ : BTIF_SOCK_L2CAP_MTU;
    while (offset < data.size()) {
        size_t sendLen = std::min(chunkSize, data.size() - offset);
        if (!SendToStack(data.data() + offset, sendLen)) {
            std::lock_guard<std::mutex> lock(dataMutex_);
            pendingTxData_.insert(pendingTxData_.begin(),
                data.begin() + static_cast<std::ptrdiff_t>(offset), data.end());
            return;
        }
        offset += sendLen;
    }
}

void BtifSockConnection::FlushPendingToApp()
{
    int fd = BTIF_SOCK_INVALID_FD;
    {
        std::lock_guard<std::mutex> lock(closeMutex_);
        fd = transportFd_;
    }
    if (fd < 0) {
        return;
    }
    std::vector<uint8_t> data;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        data.swap(pendingData_);
    }
    size_t offset = 0;
    while (offset < data.size()) {
        ssize_t n = send(fd, data.data() + offset, data.size() - offset, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                std::lock_guard<std::mutex> lock(dataMutex_);
                pendingData_.insert(pendingData_.begin(), data.begin() + static_cast<long>(offset), data.end());
                return;
            }
            if (!closed_.load()) {
                std::lock_guard<std::mutex> lock(dataMutex_);
                pendingData_.insert(pendingData_.begin(), data.begin() + static_cast<long>(offset), data.end());
                LOG_ERROR("BtifSockConnection::FlushPendingToApp send failed handle:%{public}u errno:%{public}d",
                    handle_, errno);
            }
            return;
        }
        if (n == 0) {
            return;
        }
        offset += static_cast<size_t>(n);
    }
}

void PrepareForwardPollFds(BtifSockConnection &conn, struct pollfd (&fds)[2])
{
    {
        std::lock_guard<std::mutex> lock(conn.closeMutex_);
        fds[0].fd = conn.transportFd_;
        fds[1].fd = conn.wakeFd_;
    }
    fds[0].events = POLLIN | POLLHUP | POLLERR;
    {
        std::lock_guard<std::mutex> lock(conn.dataMutex_);
        if (!conn.pendingData_.empty() || !conn.pendingTxData_.empty()) {
            fds[0].events |= POLLOUT;
        }
    }
    fds[0].revents = 0;
    fds[1].events = POLLIN;
    fds[1].revents = 0;
}

bool HandleForwardEvents(BtifSockConnection &conn, const struct pollfd (&fds)[2])
{
    if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
        uint8_t byte = 0;
        (void)read(fds[1].fd, &byte, sizeof(byte));
    }
    if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
        if (!conn.OnAppDataAvailable()) {
            LOG_ERROR("BtifSockConnection::ForwardLoop app data closed handle:%{public}u", conn.handle_);
            return false;
        }
    }
    if (fds[0].revents & POLLOUT) {
        conn.FlushPendingTxToStack();
        conn.FlushPendingToApp();
    }
    if (conn.stackDataReady_.load()) {
        conn.OnStackDataAvailable();
    }
    return !conn.closed_.load();
}

void BtifSockConnection::ForwardLoop()
{
#ifdef __linux__
    (void)pthread_setname_np(pthread_self(), "btif_sock_fwd");
#endif
    struct pollfd fds[2] = {};
    while (!closed_.load()) {
        PrepareForwardPollFds(*this, fds);
        int ret = poll(fds, 2, -1);
        LOG_DEBUG("BtifSockConnection::ForwardLoop handle:%{public}u pollRet:%{public}d "
            "transportRevents:0x%{public}x wakeRevents:0x%{public}x closed:%{public}d",
            handle_, ret, fds[0].revents, fds[1].revents, closed_.load() ? 1 : 0);
        if (ret < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (!HandleForwardEvents(*this, fds)) {
            break;
        }
    }
    Close();
    CloseFds();
}

void EraseConnByPointer(const BtifSockConnection *conn);

static void AbortDeliverConnection(const std::shared_ptr<BtifSockConnection> &conn, int appFd)
{
    if (appFd >= 0) {
        (void)close(appFd);
    }
    EraseL2capConnection(conn->handle_);
    EraseConnByPointer(conn.get());
    conn->Close();
    conn->CloseFds();
}

void DeliverServerConnection(const std::shared_ptr<BtifSockConnection> &conn)
{
    if (conn == nullptr || conn->server_ == nullptr) {
        LOG_ERROR("DeliverServerConnection null conn or server");
        return;
    }
    int appFd = BTIF_SOCK_INVALID_FD;
    if (CreateL2capSocketPair(conn.get(), &appFd) != 0 || CreateWakePipe(conn.get()) != 0) {
        LOG_ERROR("DeliverServerConnection create accept fds fail");
        AbortDeliverConnection(conn, appFd);
        return;
    }
    sock_connect_signal_t signal = {};
    RawAddress appAddr {};
    L2capReverseAddress(conn->bdAddr_, &appAddr);
    BuildConnectSignal(&signal, appAddr, static_cast<int>(conn->channelValue_), conn->sendMtu_,
        conn->recvMtu_);
    int ret = SendFdMsg(conn->server_->transportFd,
        reinterpret_cast<const uint8_t *>(&signal), sizeof(signal), appFd);
    (void)close(appFd);
    appFd = BTIF_SOCK_INVALID_FD;
    if (ret < 0 || ret > static_cast<int>(sizeof(signal))) {
        LOG_ERROR("DeliverServerConnection SendFdMsg fail handle:%{public}u ret:%{public}d",
            conn->handle_, ret);
        AbortDeliverConnection(conn, BTIF_SOCK_INVALID_FD);
        return;
    }
    if (ret < static_cast<int>(sizeof(signal))) {
        const auto *data = reinterpret_cast<const uint8_t *>(&signal);
        if (SendBytes(conn->server_->transportFd, data + ret, sizeof(signal) - static_cast<size_t>(ret)) < 0) {
            LOG_ERROR("DeliverServerConnection send signal remainder fail handle:%{public}u", conn->handle_);
            AbortDeliverConnection(conn, BTIF_SOCK_INVALID_FD);
            return;
        }
    }
    LOG_INFO("DeliverServerConnection SendFdMsg ok handle:%{public}u", conn->handle_);
    StartForwardThread(conn);
}

void SendClientConnectInfo(const std::shared_ptr<BtifSockConnection> &conn)
{
    if (conn == nullptr) {
        LOG_ERROR("SendClientConnectInfo null conn");
        return;
    }
    int32_t channel = static_cast<int32_t>(conn->channelValue_);
    if (SendBytes(conn->transportFd_, reinterpret_cast<const uint8_t *>(&channel),
        BTIF_SOCK_CHANNEL_BYTE_LEN) < 0) {
        LOG_ERROR("SendClientConnectInfo SendBytes channel fail handle:%{public}u", conn->handle_);
        EraseL2capConnection(conn->handle_);
        EraseConnByPointer(conn.get());
        conn->Close();
        conn->CloseFds();
        return;
    }
    sock_connect_signal_t signal = {};
    RawAddress appAddr {};
    L2capReverseAddress(conn->bdAddr_, &appAddr);
    BuildConnectSignal(&signal, appAddr, static_cast<int>(conn->channelValue_), conn->sendMtu_,
        conn->recvMtu_);
    if (SendBytes(conn->transportFd_, reinterpret_cast<const uint8_t *>(&signal), sizeof(signal)) < 0) {
        LOG_ERROR("SendClientConnectInfo SendBytes signal fail handle:%{public}u", conn->handle_);
        EraseL2capConnection(conn->handle_);
        EraseConnByPointer(conn.get());
        conn->Close();
        conn->CloseFds();
        return;
    }
    LOG_INFO("SendClientConnectInfo ok handle:%{public}u", conn->handle_);
    StartForwardThread(conn);
}

/* A-approach: never poke HCI_Set_Connection_Encryption directly. Enqueue the
 * requirement through GAP so it is serialized with authentication, watchdogged
 * (GapWaitEncryptTimeout tears the ACL down on failure) and retried on reconnect. */
void L2capSecurityResultCallback(uint16_t result, GapServiceSecurityInfo serviceInfo, void *context)
{
    (void)serviceInfo;
    auto conn = FindConnBySessionId(reinterpret_cast<uintptr_t>(context));
    if (conn == nullptr) {
        LOG_WARN("L2capSecurityResultCallback no conn, result=%{public}u", result);
        return;
    }
    LOG_INFO("L2capSecurityResultCallback lcid=%{public}u result=%{public}u",
        conn->handle_, result);
    if (result != GAP_STATUS_SUCCESS) {
        LOG_ERROR("L2capSecurityResultCallback security failed lcid=%{public}u result=%{public}u",
            conn->handle_, result);
        EraseL2capConnection(conn->handle_);
        conn->Close();
        conn->CloseFds();
        return;
    }
    SendClientConnectInfo(conn);
}

/* Client channels are only handed to the upper layer once the link is encrypted,
 * otherwise profiles start exchanging payload over a plaintext ACL. */
void ProceedClientChannelReady(const std::shared_ptr<BtifSockConnection> &conn)
{
    if (conn == nullptr) {
        return;
    }
    bool needSecurity = conn->gapOutL2capRegistered_ &&
        (conn->flags_ & (BTSOCK_FLAG_AUTH | BTSOCK_FLAG_ENCRYPT)) != 0;
    if (!needSecurity) {
        SendClientConnectInfo(conn);
        return;
    }
    if (conn->secRequested_.exchange(true)) {
        LOG_INFO("ProceedClientChannelReady security already in flight handle:%{public}u",
            conn->handle_);
        return;
    }
    BtAddr btAddr = {};
    if (memcpy_s(btAddr.addr, sizeof(btAddr.addr), conn->peerAddr_.address, RawAddress::kLength) != EOK) {
        LOG_ERROR("copy peer address failed, handle:%{public}u", conn->handle_);
        return;
    }
    btAddr.type = BT_PUBLIC_DEVICE_ADDRESS;
    GapRequestSecurityParam param = {};
    param.info.direction = OUTGOING;
    param.info.serviceId = UNKNOWN_SERVICE;
    param.info.protocolId = SEC_PROTOCOL_L2CAP;
    param.info.channelId.l2capPsm = static_cast<uint16_t>(conn->channelValue_);
    param.callback = L2capSecurityResultCallback;
    param.context = reinterpret_cast<void *>(static_cast<uintptr_t>(conn->sessionId_));
    int ret = GAPIF_RequestSecurityAsync(&btAddr, &param);
    LOG_INFO("ProceedClientChannelReady request security handle:%{public}u psm:0x%{public}04X ret:%{public}d",
        conn->handle_, static_cast<uint16_t>(conn->channelValue_), ret);
    if (ret != BT_SUCCESS) {
        conn->secRequested_.store(false);
        LOG_ERROR("ProceedClientChannelReady security request failed, close handle:%{public}u",
            conn->handle_);
        EraseL2capConnection(conn->handle_);
        conn->Close();
        conn->CloseFds();
    }
}

static std::shared_ptr<BtifSockServer> FindL2capServer(uint16_t lpsm)
{
    std::lock_guard<std::mutex> lock(g_l2capMutex);
    auto it = g_l2capServers.find(lpsm);
    if (it != g_l2capServers.end()) {
        return it->second;
    }
    return nullptr;
}

static std::shared_ptr<BtifSockConnection> BuildIncomingL2capConn(
    uint16_t lcid, uint16_t lpsm, const L2capConnectionInfo *info,
    const std::shared_ptr<BtifSockServer> &server)
{
    auto conn = std::make_shared<BtifSockConnection>();
    conn->handle_ = lcid;
    conn->type_ = BTSOCK_L2CAP;
    conn->isServer_ = true;
    conn->server_ = server;
    conn->channelValue_ = lpsm;
    conn->sendMtu_ = BTIF_SOCK_L2CAP_MTU;
    conn->recvMtu_ = BTIF_SOCK_L2CAP_MTU;
    if (info != nullptr) {
        if (memcpy_s(conn->bdAddr_.address, RawAddress::kLength, info->addr.addr, RawAddress::kLength) != EOK) {
            LOG_ERROR("copy peer address failed, lcid:%{public}u", lcid);
        }
    }
    return conn;
}

static bool AcceptL2capConnection(
    uint16_t lcid, uint8_t id, uint16_t lpsm, const std::shared_ptr<BtifSockConnection> &conn)
{
    std::lock_guard<std::mutex> lock(g_l2capMutex);
    auto it = g_l2capConnections.find(lcid);
    if (it != g_l2capConnections.end() && it->second.get() != conn.get()) {
        LOG_WARN("L2capRecvConnectionReqCallback lcid=%{public}u owned by another conn, reject", lcid);
        return false;
    }
    if (static_cast<int>(g_l2capConnections.size()) >= K_MAX_L2CAP_CONNECTIONS) {
        LOG_ERROR("L2capRecvConnectionReqCallback too many connections, reject lpsm=0x%{public}04x", lpsm);
        return false;
    }
    conn->sessionId_ = g_nextSessionId.fetch_add(1);
    g_connectionsByPointer[conn.get()] = conn;
    g_connectionsBySessionId[conn->sessionId_] = conn;
    g_l2capConnections[lcid] = conn;
    return true;
}

void L2capRecvConnectionReqCallback(uint16_t lcid, uint8_t id, const L2capConnectionInfo *info,
    uint16_t lpsm, void *ctx)
{
    (void)ctx;
    auto server = FindL2capServer(lpsm);
    if (server == nullptr || server->closed.load()) {
        LOG_WARN("L2capRecvConnectionReqCallback reject: no server for lpsm=0x%{public}04X", lpsm);
        L2CIF_ConnectRsp(lcid, id, L2CAP_NO_RESOURCES_AVAILABLE, 0, nullptr);
        return;
    }
    LOG_INFO("L2capRecvConnectionReqCallback accept lcid=%{public}u lpsm=0x%{public}04X", lcid, lpsm);
    auto conn = BuildIncomingL2capConn(lcid, lpsm, info, server);
    if (!AcceptL2capConnection(lcid, id, lpsm, conn)) {
        L2CIF_ConnectRsp(lcid, id, L2CAP_NO_RESOURCES_AVAILABLE, 0, nullptr);
        return;
    }
    L2CIF_ConnectRsp(lcid, id, L2CAP_CONNECTION_SUCCESSFUL, 0, nullptr);
    conn->l2capConfigState_.fetch_or(BTIF_SOCK_L2CAP_CONFIG_SEND_REQ);
    L2capConfigInfo cfg = {};
    BuildL2capConfig(&cfg);
    (void)L2CIF_ConfigReq(conn->handle_, &cfg, nullptr);
}

void L2capRecvConnectionRspCallback(uint16_t lcid, const L2capConnectionInfo *info, uint16_t result,
    uint16_t status, void *ctx)
{
    LOG_INFO("L2capRecvConnectionRspCallback lcid=%{public}u result=%{public}u status=%{public}u",
        lcid, result, status);
    auto conn = FindL2capConnection(lcid, ctx);
    if (conn == nullptr) {
        LOG_WARN("L2capRecvConnectionRspCallback no conn lcid=%{public}u", lcid);
        return;
    }
    if (result != L2CAP_CONNECTION_SUCCESSFUL) {
        LOG_ERROR("L2capRecvConnectionRspCallback failed lcid=%{public}u result=%{public}u status=%{public}u",
            lcid, result, status);
        EraseL2capConnection(lcid);
        conn->Close();
        conn->CloseFds();
        return;
    }
    conn->handle_ = lcid;
    {
        std::lock_guard<std::mutex> lock(g_l2capMutex);
        auto it = g_l2capConnections.find(lcid);
        if (it != g_l2capConnections.end() && it->second.get() != conn.get()) {
            LOG_WARN("L2capRecvConnectionRspCallback lcid=%{public}u owned by another conn, skip", lcid);
            return;
        }
        g_l2capConnections[lcid] = conn;
    }
    conn->l2capConfigState_.fetch_or(BTIF_SOCK_L2CAP_CONFIG_SEND_REQ);
    L2capConfigInfo cfg = {};
    BuildL2capConfig(&cfg);
    (void)L2CIF_ConfigReq(conn->handle_, &cfg, nullptr);
    LOG_INFO("L2capRecvConnectionRspCallback config req sent lcid=%{public}u", lcid);
}

void L2capRecvConfigReqCallback(uint16_t lcid, uint8_t id, const L2capConfigInfo *cfg, void *ctx)
{
    LOG_INFO("L2capRecvConfigReqCallback lcid=%{public}u id=%{public}u", lcid, id);
    auto conn = FindL2capConnection(lcid, ctx);
    if (conn == nullptr) {
        LOG_WARN("L2capRecvConfigReqCallback no conn lcid=%{public}u", lcid);
        return;
    }
    if (cfg != nullptr) {
        conn->sendMtu_ = cfg->mtu;
        conn->dataMode_.store(cfg->rfc.mode);
    }
    L2capConfigInfo rsp = {};
    BuildL2capConfig(&rsp);
    L2CIF_ConfigRsp(lcid, id, &rsp, L2CAP_SUCCESS, nullptr);
    int old = conn->l2capConfigState_.fetch_or(BTIF_SOCK_L2CAP_CONFIG_RECV_REQ);
    if ((old | BTIF_SOCK_L2CAP_CONFIG_RECV_REQ) == BTIF_SOCK_L2CAP_CONFIG_COMPLETE) {
        if (conn->delivered_.exchange(true)) {
            LOG_WARN("%{public}s duplicate delivery lcid=%{public}u isServer=%{public}d", __func__,
                lcid, conn->isServer_ ? 1 : 0);
            return;
        }
        LOG_INFO("L2capRecvConfigReqCallback config complete lcid=%{public}u isServer=%{public}d",
            lcid, conn->isServer_ ? 1 : 0);
        if (conn->isServer_) {
            DeliverServerConnection(conn);
        } else {
            ProceedClientChannelReady(conn);
        }
    }
}

void L2capRecvConfigRspCallback(uint16_t lcid, const L2capConfigInfo *cfg, uint16_t result, void *ctx)
{
    LOG_INFO("L2capRecvConfigRspCallback lcid=%{public}u result=%{public}u", lcid, result);
    auto conn = FindL2capConnection(lcid, ctx);
    if (conn == nullptr) {
        LOG_WARN("L2capRecvConfigRspCallback no conn lcid=%{public}u", lcid);
        return;
    }
    if (result != L2CAP_SUCCESS) {
        LOG_ERROR("L2capRecvConfigRspCallback failed lcid=%{public}u result=%{public}u",
            lcid, result);
        EraseL2capConnection(lcid);
        conn->Close();
        conn->CloseFds();
        return;
    }
    if (cfg != nullptr) {
        conn->recvMtu_ = cfg->mtu;
        conn->dataMode_.store(cfg->rfc.mode);
    }
    int old = conn->l2capConfigState_.fetch_or(BTIF_SOCK_L2CAP_CONFIG_RECV_RSP);
    if ((old | BTIF_SOCK_L2CAP_CONFIG_RECV_RSP) == BTIF_SOCK_L2CAP_CONFIG_COMPLETE) {
        if (conn->delivered_.exchange(true)) {
            LOG_WARN("%{public}s duplicate delivery lcid=%{public}u isServer=%{public}d", __func__,
                lcid, conn->isServer_ ? 1 : 0);
            return;
        }
        LOG_INFO("L2capRecvConfigRspCallback config complete lcid=%{public}u isServer=%{public}d",
            lcid, conn->isServer_ ? 1 : 0);
        if (conn->isServer_) {
            DeliverServerConnection(conn);
        } else {
            ProceedClientChannelReady(conn);
        }
    }
}

void L2capRecvDisconnectionReqCallback(uint16_t lcid, uint8_t id, void *ctx)
{
    LOG_INFO("L2capRecvDisconnectionReqCallback lcid=%{public}u id=%{public}u", lcid, id);
    auto conn = FindL2capConnection(lcid, ctx);
    L2CIF_DisconnectionRsp(lcid, id, nullptr);
    if (conn != nullptr) {
        conn->Close();
        conn->CloseFds();
    }
    EraseL2capConnection(lcid);
}

void L2capRecvDisconnectionRspCallback(uint16_t lcid, void *ctx)
{
    LOG_INFO("L2capRecvDisconnectionRspCallback lcid=%{public}u", lcid);
    auto conn = FindL2capConnection(lcid, ctx);
    if (conn != nullptr) {
        conn->Close();
        conn->CloseFds();
    }
    EraseL2capConnection(lcid);
}

void L2capDisconnectAbnormalCallback(uint16_t lcid, uint8_t reason, void *ctx)
{
    LOG_ERROR("L2capDisconnectAbnormalCallback lcid=%{public}u reason=%{public}u",
        lcid, reason);
    auto conn = FindL2capConnection(lcid, ctx);
    if (conn != nullptr) {
        conn->Close();
        conn->CloseFds();
    }
    EraseL2capConnection(lcid);
}

/* The packet is only valid for the duration of this callback; it is released
 * by the L2CAP stack after this function returns.  Do NOT hold or free it. */
void L2capRecvDataCallback(uint16_t lcid, Packet *pkt, void *ctx)
{
    auto conn = FindL2capConnection(lcid, ctx);
    if (conn == nullptr || pkt == nullptr) {
        return;
    }
    uint32_t len = PacketPayloadSize(pkt);
    LOG_INFO("L2capRecvDataCallback lcid=%{public}u len=%{public}u", lcid, len);
    if (len > 0) {
        std::vector<uint8_t> data(len);
        (void)PacketPayloadRead(pkt, data.data(), 0, len);
        conn->QueueStackData(data.data(), len);
    }
}

void L2capRemoteBusyCallback(uint16_t lcid, uint8_t isBusy, void *ctx)
{
    auto conn = FindL2capConnection(lcid, ctx);
    if (conn == nullptr) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(conn->remoteBusyMutex_);
        conn->remoteBusy_.store(isBusy != 0);
    }
    conn->remoteBusyCv_.notify_all();
}

void EraseConnByPointer(const BtifSockConnection *conn)
{
    std::lock_guard<std::mutex> lock(g_l2capMutex);
    g_connectionsByPointer.erase(conn);
    if (conn != nullptr) {
        g_connectionsBySessionId.erase(conn->sessionId_);
    }
}

void L2capConnectReqCallback(const BtAddr *addr, uint16_t lcid, int result, void *context)
{
    (void)addr;
    LOG_INFO("L2capConnectReqCallback lcid=%{public}u result=%{public}d", lcid, result);
    auto conn = FindConnBySessionId(reinterpret_cast<uintptr_t>(context));
    if (conn == nullptr) {
        LOG_WARN("L2capConnectReqCallback no conn");
        return;
    }
    if (result != BT_SUCCESS || lcid == 0) {
        LOG_ERROR("L2capConnectReqCallback fail lcid=%{public}u result=%{public}d", lcid, result);
        if (conn->localPsm_ != 0) {
            L2CIF_DeregisterService(conn->localPsm_, nullptr);
            conn->localPsm_ = 0;
        }
        if (conn->gapOutL2capRegistered_) {
            DeregisterOutgoingL2capGap(static_cast<uint16_t>(conn->channelValue_));
            conn->gapOutL2capRegistered_ = false;
        }
        EraseL2capConnection(lcid);
        EraseConnByPointer(conn.get());
        conn->Close();
        conn->CloseFds();
        return;
    }
    conn->handle_ = lcid;
    {
        std::lock_guard<std::mutex> lock(g_l2capMutex);
        auto it = g_l2capConnections.find(lcid);
        if (it != g_l2capConnections.end() && it->second.get() != conn.get()) {
            LOG_WARN("L2capConnectReqCallback lcid=%{public}u owned by another conn, skip", lcid);
            return;
        }
        g_l2capConnections[lcid] = conn;
        if (!conn->uuidString_.empty()) {
            g_l2capCidByUuid[conn->uuidString_] = lcid;
        }
    }
    LOG_INFO("L2capConnectReqCallback ok lcid=%{public}u", lcid);
}

void L2capRegisterCallback(uint16_t lpsm, int result)
{
    LOG_INFO("register l2cap psm=0x%{public}04X result=%{public}d", lpsm, result);
}

const L2capService g_l2capService = {
    L2capRecvConnectionReqCallback,
    L2capRecvConnectionRspCallback,
    L2capRecvConfigReqCallback,
    L2capRecvConfigRspCallback,
    L2capRecvDisconnectionReqCallback,
    L2capRecvDisconnectionRspCallback,
    L2capDisconnectAbnormalCallback,
    L2capRecvDataCallback,
    L2capRemoteBusyCallback,
};

bt_status_t StartL2capConnect(const BtAddr &btAddr, int channel, uint16_t localPsm,
    const std::shared_ptr<BtifSockConnection> &conn)
{
    if (!RegisterOutgoingL2capGap(static_cast<uint16_t>(channel), conn->flags_)) {
        LOG_ERROR("SockConnectL2cap security register fail psm=%{public}u", channel);
        L2CIF_DeregisterService(localPsm, nullptr);
        conn->localPsm_ = 0;
        EraseL2capConnection(0);
        EraseConnByPointer(conn.get());
        conn->CloseFds();
        return BT_STATUS_FAIL;
    }
    conn->gapOutL2capRegistered_ = true;
    int ret = L2CIF_ConnectReq(&btAddr, localPsm, static_cast<uint16_t>(channel),
        reinterpret_cast<void *>(static_cast<uintptr_t>(conn->sessionId_)), L2capConnectReqCallback);
    if (ret == BT_SUCCESS) {
        return BT_STATUS_SUCCESS;
    }
    LOG_ERROR("SockConnectL2cap ConnectReq fail psm=%{public}u ret=%{public}d", channel, ret);
    DeregisterOutgoingL2capGap(static_cast<uint16_t>(channel));
    conn->gapOutL2capRegistered_ = false;
    L2CIF_DeregisterService(localPsm, nullptr);
    conn->localPsm_ = 0;
    EraseL2capConnection(0);
    EraseConnByPointer(conn.get());
    conn->CloseFds();
    return BT_STATUS_FAIL;
}

static bt_status_t ValidateL2capConnectParams(const RawAddress *bdAddr, int channel)
{
    if (bdAddr == nullptr || channel <= 0 || channel > UINT16_MAX || !(channel & 0x1)) {
        LOG_ERROR("SockConnectL2cap param invalid channel=%{public}d (0x%{public}x)",
            channel, static_cast<uint32_t>(channel));
        return BT_STATUS_PARM_INVALID;
    }
    return BT_STATUS_SUCCESS;
}

static bt_status_t SetupL2capClientPsm(const std::shared_ptr<BtifSockConnection> &conn,
    uint16_t &localPsm)
{
    localPsm = AllocLocalPsm();
    if (localPsm == 0) {
        LOG_ERROR("SockConnectL2cap no free local psm");
        conn->CloseFds();
        return BT_STATUS_NOMEM;
    }
    conn->localPsm_ = localPsm;
    bt_status_t status = BT_STATUS_SUCCESS;
    {
        std::lock_guard<std::mutex> lock(g_l2capMutex);
        if (static_cast<int>(g_l2capConnections.size()) >= K_MAX_L2CAP_CONNECTIONS) {
            LOG_ERROR("SockConnectL2cap too many connections, reject");
            status = BT_STATUS_NOMEM;
        } else if (IsSocketStopping()) {
            status = BT_STATUS_FAIL;
        } else {
            conn->sessionId_ = g_nextSessionId.fetch_add(1);
            g_connectionsByPointer[conn.get()] = conn;
            g_connectionsBySessionId[conn->sessionId_] = conn;
        }
    }
    if (status != BT_STATUS_SUCCESS) {
        conn->localPsm_ = 0;
        conn->CloseFds();
    }
    return status;
}

bt_status_t SockConnectL2cap(const RawAddress *bdAddr, int channel, int flags,
    const std::shared_ptr<BtifSockConnection> &conn)
{
    bt_status_t status = ValidateL2capConnectParams(bdAddr, channel);
    if (status != BT_STATUS_SUCCESS) {
        return status;
    }
    conn->flags_ = flags;
    conn->bdAddr_ = *bdAddr;
    conn->peerAddr_ = *bdAddr;
    conn->channelValue_ = static_cast<uint32_t>(channel);
    conn->sendMtu_ = BTIF_SOCK_L2CAP_MTU;
    conn->recvMtu_ = BTIF_SOCK_L2CAP_MTU;
    BtAddr btAddr = {};
    if (memcpy_s(btAddr.addr, sizeof(btAddr.addr), bdAddr->address, RawAddress::kLength) != EOK) {
        LOG_ERROR("copy peer address failed");
        conn->CloseFds();
        return BT_STATUS_FAIL;
    }
    btAddr.type = BT_PUBLIC_DEVICE_ADDRESS;
    uint16_t localPsm = 0;
    status = SetupL2capClientPsm(conn, localPsm);
    if (status != BT_STATUS_SUCCESS) {
        return status;
    }
    int ret = L2CIF_RegisterService(localPsm, &g_l2capService, conn.get(), L2capRegisterCallback);
    if (ret != BT_SUCCESS) {
        LOG_ERROR("SockConnectL2cap RegisterService fail localPsm=%{public}u ret=%{public}d",
            localPsm, ret);
        conn->localPsm_ = 0;
        EraseConnByPointer(conn.get());
        conn->CloseFds();
        return BT_STATUS_FAIL;
    }
    if (StartL2capConnect(btAddr, channel, localPsm, conn) != BT_STATUS_SUCCESS) {
        return BT_STATUS_FAIL;
    }
    LOG_INFO("SockConnectL2cap ok psm=%{public}u localPsm=%{public}u", channel, localPsm);
    return BT_STATUS_SUCCESS;
}

void L2capRegisterServerCallback(uint16_t lpsm, int result)
{
    LOG_INFO("L2capRegisterServerCallback lpsm=0x%{public}04X result=%{public}d", lpsm, result);
    std::shared_ptr<BtifSockServer> server;
    {
        std::lock_guard<std::mutex> lock(g_l2capMutex);
        auto it = g_l2capServers.find(lpsm);
        if (it != g_l2capServers.end()) {
            server = it->second;
        }
    }
    if (server == nullptr || server->closed.load()) {
        return;
    }
    if (result != BT_SUCCESS || !server->dynamicPsm) {
        return;
    }
    int32_t psm = static_cast<int32_t>(lpsm);
    (void)SendBytes(server->transportFd, reinterpret_cast<const uint8_t *>(&psm), sizeof(psm));
    LOG_INFO("L2capRegisterServerCallback psm delivered lpsm=0x%{public}04X", lpsm);
}

static uint16_t ResolveL2capServerPsm(const std::shared_ptr<BtifSockServer> &server, int channel)
{
    if (channel == BTIF_SOCK_DYNAMIC_PSM) {
        uint16_t lpsm = AllocLocalPsm();
        if (lpsm == 0) {
            LOG_ERROR("RegisterL2capServer no free local psm");
            return 0;
        }
        server->dynamicPsm = true;
        return lpsm;
    }
    if (channel > 0 && channel <= UINT16_MAX && (channel & 0x1)) {
        return static_cast<uint16_t>(channel);
    }
    LOG_ERROR("RegisterL2capServer invalid channel=%{public}d", channel);
    return 0;
}

static bt_status_t RegisterL2capStackService(uint16_t lpsm,
    const std::shared_ptr<BtifSockServer> &server)
{
    int ret = L2CIF_RegisterService(lpsm, &g_l2capService, server.get(), L2capRegisterServerCallback);
    if (ret != BT_SUCCESS) {
        LOG_ERROR("RegisterL2capServer RegisterService fail lpsm=0x%{public}04X ret=%{public}d",
            lpsm, ret);
        std::lock_guard<std::mutex> lock(g_l2capMutex);
        auto it = g_l2capServers.find(lpsm);
        if (it != g_l2capServers.end() && it->second == server) {
            g_l2capServers.erase(it);
        }
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

static bt_status_t RegisterL2capIncomingSecurity(uint16_t lpsm,
    const std::shared_ptr<BtifSockServer> &server)
{
    if (server->flags == 0) {
        return BT_STATUS_SUCCESS;
    }
    server->gapRegistered = RegisterIncomingL2capGap(lpsm, server->flags);
    if (!server->gapRegistered) {
        LOG_ERROR("RegisterL2capServer incoming security registration failed lpsm=0x%{public}04X",
            lpsm);
        L2CIF_DeregisterService(lpsm, nullptr);
        std::lock_guard<std::mutex> lock(g_l2capMutex);
        g_l2capServers.erase(lpsm);
        server->closed.store(true);
        if (server->transportFd >= 0) {
            (void)close(server->transportFd);
            server->transportFd = BTIF_SOCK_INVALID_FD;
        }
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t RegisterL2capServer(const std::shared_ptr<BtifSockServer> &server, int channel)
{
    uint16_t lpsm = ResolveL2capServerPsm(server, channel);
    if (lpsm == 0) {
        return (channel == BTIF_SOCK_DYNAMIC_PSM) ? BT_STATUS_NOMEM : BT_STATUS_PARM_INVALID;
    }
    LOG_INFO("RegisterL2capServer channel=%{public}d lpsm=0x%{public}04X dynamic=%{public}d",
        channel, lpsm, server->dynamicPsm ? 1 : 0);
    server->lpsm = lpsm;
    {
        std::lock_guard<std::mutex> lock(g_l2capMutex);
        if (IsSocketStopping()) {
            return BT_STATUS_FAIL;
        }
        auto it = g_l2capServers.find(lpsm);
        if (it != g_l2capServers.end() && it->second != nullptr && !it->second->closed.load()) {
            LOG_ERROR("RegisterL2capServer lpsm=0x%{public}04x already occupied", lpsm);
            return BT_STATUS_BUSY;
        }
        g_l2capServers[lpsm] = server;
    }
    bt_status_t status = RegisterL2capStackService(lpsm, server);
    if (status != BT_STATUS_SUCCESS) {
        return status;
    }
    status = RegisterL2capIncomingSecurity(lpsm, server);
    if (status != BT_STATUS_SUCCESS) {
        return status;
    }
    LOG_INFO("RegisterL2capServer ok lpsm=0x%{public}04X", lpsm);
    return BT_STATUS_SUCCESS;
}

void RemoveL2capServer(const std::shared_ptr<BtifSockServer> &server)
{
    if (server == nullptr || server->closed.exchange(true)) {
        return;
    }
    LOG_INFO("RemoveL2capServer lpsm=0x%{public}04X", server->lpsm);
    if (server->gapRegistered) {
        DeregisterIncomingL2capGap(server->lpsm);
        server->gapRegistered = false;
    }
    if (server->transportFd >= 0) {
        (void)close(server->transportFd);
        server->transportFd = BTIF_SOCK_INVALID_FD;
    }
    L2CIF_DeregisterService(server->lpsm, nullptr);
}

void CleanupL2capConnections()
{
    std::vector<std::shared_ptr<BtifSockConnection>> conns;
    {
        std::lock_guard<std::mutex> lock(g_l2capMutex);
        for (auto &item : g_connectionsByPointer) {
            conns.push_back(item.second);
        }
        g_connectionsByPointer.clear();
        g_connectionsBySessionId.clear();
        g_l2capConnections.clear();
        g_l2capCidByUuid.clear();
    }
    for (auto &conn : conns) {
        conn->Close();
        conn->CloseFds();
        conn->JoinForwardThread();
    }
}

void CleanupL2capServers()
{
    std::vector<std::shared_ptr<BtifSockServer>> servers;
    {
        std::lock_guard<std::mutex> lock(g_l2capMutex);
        for (auto &item : g_l2capServers) {
            servers.push_back(item.second);
        }
        g_l2capServers.clear();
    }
    for (auto &server : servers) {
        RemoveL2capServer(server);
    }
}

bt_status_t ListenL2cap(int channel, int *sockFd, int flags)
{
    if (IsSocketStopping()) {
        return BT_STATUS_FAIL;
    }
    if (channel != BTIF_SOCK_DYNAMIC_PSM && (channel <= 0 || channel > UINT16_MAX || !(channel & 0x1))) {
        LOG_ERROR("SockListen (l2cap) invalid channel:%{public}d", channel);
        return BT_STATUS_PARM_INVALID;
    }
    auto server = std::make_shared<BtifSockServer>();
    server->type = BTSOCK_L2CAP;
    server->flags = flags;
    int socketPair[2] = {BTIF_SOCK_INVALID_FD, BTIF_SOCK_INVALID_FD};
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, socketPair) != 0) {
        LOG_ERROR("SockListen (l2cap) socketpair fail errno:%{public}d", errno);
        return BT_STATUS_FAIL;
    }
    server->appFd = socketPair[0];
    server->transportFd = socketPair[1];
    int appFlags = fcntl(server->appFd, F_GETFD);
    if (appFlags >= 0) {
        (void)fcntl(server->appFd, F_SETFD, appFlags | FD_CLOEXEC);
    }
    int transportFlags = fcntl(server->transportFd, F_GETFD);
    if (transportFlags >= 0) {
        (void)fcntl(server->transportFd, F_SETFD, transportFlags | FD_CLOEXEC);
    }
    SetSocketSendTimeout(server->transportFd);
    *sockFd = server->appFd;
    bt_status_t ret = RegisterL2capServer(server, channel);
    if (ret == BT_STATUS_SUCCESS) {
        LOG_INFO("SockListen (l2cap) ok channel:%{public}d sockFd:%{public}d", channel, *sockFd);
        return ret;
    }
    LOG_ERROR("SockListen (l2cap) register fail channel:%{public}d ret:%{public}d", channel, ret);
    if (*sockFd >= 0) {
        (void)close(*sockFd);
        *sockFd = BTIF_SOCK_INVALID_FD;
    }
    if (server->transportFd >= 0) {
        (void)close(server->transportFd);
        server->transportFd = BTIF_SOCK_INVALID_FD;
    }
    return ret;
}

bt_status_t ConnectL2cap(const RawAddress *bdAddr, const bluetooth::Uuid *uuid, int channel,
    int *sockFd, int flags)
{
    if (IsSocketStopping()) {
        return BT_STATUS_FAIL;
    }
    if (bdAddr == nullptr || sockFd == nullptr || uuid == nullptr) {
        LOG_ERROR("SockConnect (l2cap) null param");
        return BT_STATUS_PARM_INVALID;
    }
    *sockFd = BTIF_SOCK_INVALID_FD;
    auto conn = std::make_shared<BtifSockConnection>();
    conn->type_ = BTSOCK_L2CAP;
    if (CreateL2capSocketPair(conn.get(), sockFd) != 0 || CreateWakePipe(conn.get()) != 0) {
        LOG_ERROR("SockConnect (l2cap) create fds fail");
        if (*sockFd >= 0) {
            (void)close(*sockFd);
            *sockFd = BTIF_SOCK_INVALID_FD;
        }
        conn->CloseFds();
        return BT_STATUS_FAIL;
    }
    conn->uuidString_ = uuid->ToString();
    bt_status_t ret = SockConnectL2cap(bdAddr, channel, flags, conn);
    if (ret != BT_STATUS_SUCCESS) {
        LOG_ERROR("SockConnect (l2cap) inner fail channel:%{public}d ret:%{public}d", channel, ret);
        if (*sockFd >= 0) {
            (void)close(*sockFd);
            *sockFd = BTIF_SOCK_INVALID_FD;
        }
        conn->CloseFds();
        return ret;
    }
    LOG_INFO("SockConnect (l2cap) ok sockFd:%{public}d channel:%{public}d", *sockFd, channel);
    return ret;
}

}  // namespace sock
}  // namespace btif
}  // namespace bluetooth
