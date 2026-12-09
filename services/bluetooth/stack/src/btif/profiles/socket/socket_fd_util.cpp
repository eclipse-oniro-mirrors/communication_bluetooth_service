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

#include "btif/profiles/socket/socket_fd_util.h"

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "btif/profiles/socket/socket.h"
#include "btstack.h"
#include "log.h"
#include "securec.h"

namespace btif_sock_util {

namespace {
constexpr int BTIF_SOCK_SIGNAL_SEND_TIMEOUT_MS = 3000;
constexpr int K_MS_PER_SECOND = 1000;
constexpr int K_US_PER_MS = 1000;
} // namespace

bool SetNonBlocking(int fd)
{
    if (fd < 0) {
        return false;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        LOG_ERROR("SetNonBlocking get flags failed, fd=%{public}d errno=%{public}d", fd, errno);
        return false;
    }
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        LOG_ERROR("SetNonBlocking set flags failed, fd=%{public}d errno=%{public}d", fd, errno);
        return false;
    }
    return true;
}

int SendBytes(int fd, const uint8_t *buf, size_t len)
{
    if (fd < 0 || buf == nullptr) {
        return -1;
    }
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n == 0) {
            return -1;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            return -1;
        }
        if (WaitSocketWritable(fd, BTIF_SOCK_SIGNAL_SEND_TIMEOUT_MS) <= 0) {
            return -1;
        }
    }
    return static_cast<int>(sent);
}

bool WriteFully(int fd, const void *buf, size_t len)
{
    const uint8_t *p = static_cast<const uint8_t *>(buf);
    size_t left = len;
    while (left > 0) {
        ssize_t n = send(fd, p, left, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return false;
            }
            return false;
        }
        if (n == 0) {
            return false;
        }
        p += n;
        left -= static_cast<size_t>(n);
    }
    return true;
}

int WaitSocketWritable(int fd, int timeoutMs)
{
    if (fd < 0) {
        return -1;
    }
    struct pollfd pfd = {fd, POLLOUT, 0};
    int ret = poll(&pfd, 1, timeoutMs);
    if (ret < 0 && errno == EINTR) {
        return 0;
    }
    return ret;
}

void SetSocketSendTimeout(int fd)
{
    if (fd < 0) {
        return;
    }
    struct timeval tv = {};
    tv.tv_sec = BTIF_SOCK_SIGNAL_SEND_TIMEOUT_MS / K_MS_PER_SECOND;
    tv.tv_usec = (BTIF_SOCK_SIGNAL_SEND_TIMEOUT_MS % K_MS_PER_SECOND) * K_US_PER_MS;
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

int SendFdMsg(int fd, const uint8_t *buf, size_t len, int passFd)
{
    if (fd < 0 || buf == nullptr || passFd < 0) {
        return -1;
    }
    struct iovec iov = {};
    iov.iov_base = const_cast<uint8_t *>(buf);
    iov.iov_len = len;
    char control[CMSG_SPACE(sizeof(int))] = {0};
    struct msghdr msg = {};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof(control);
    struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
    if (cmsg == nullptr) {
        return -1;
    }
    cmsg->cmsg_len = CMSG_LEN(sizeof(int));
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    if (memcpy_s(CMSG_DATA(cmsg), sizeof(passFd), &passFd, sizeof(int)) != EOK) {
        LOG_ERROR("copy pass fd to cmsg failed");
        return -1;
    }
    ssize_t n = sendmsg(fd, &msg, MSG_NOSIGNAL);
    if (n < 0) {
        LOG_ERROR("sendmsg fail, errno=%{public}d", errno);
        return -1;
    }
    return static_cast<int>(n);
}

void RawToBtAddr(const RawAddress &raw, BtAddr *addr)
{
    if (memcpy_s(addr->addr, RawAddress::kLength, raw.address, RawAddress::kLength) != EOK) {
        LOG_ERROR("copy raw address to bt addr failed");
        return;
    }
    addr->type = BT_PUBLIC_DEVICE_ADDRESS;
}

void BtAddrToRaw(const BtAddr *addr, RawAddress *raw)
{
    if (memcpy_s(raw->address, RawAddress::kLength, addr->addr, RawAddress::kLength) != EOK) {
        LOG_ERROR("copy bt addr to raw address failed");
        return;
    }
}

bool SendChannel(int fd, int channel)
{
    return WriteFully(fd, &channel, sizeof(channel));
}

void BuildConnectSignal(sock_connect_signal_t *signal, const RawAddress &hciAddr, int channel,
    uint16_t txMtu, uint16_t rxMtu)
{
    if (signal == nullptr) {
        return;
    }
    signal->size = static_cast<short>(sizeof(sock_connect_signal_t));
    signal->bd_addr = hciAddr;
    signal->channel = channel;
    signal->status = static_cast<int>(BT_STATUS_SUCCESS);
    signal->max_tx_packet_size = txMtu;
    signal->max_rx_packet_size = rxMtu;
}

void BuildConnectInfo(sock_connect_info_t *info, const RawAddress &hciAddr,
    uint16_t txMtu, uint16_t rxMtu)
{
    if (info == nullptr) {
        return;
    }
    info->status = true;
    info->bd_addr = hciAddr;
    info->max_tx_packet_size = txMtu;
    info->max_rx_packet_size = rxMtu;
}

} // namespace btif_sock_util
