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

#ifndef BTIF_PROFILES_SOCKET_SOCKET_L2CAP_H
#define BTIF_PROFILES_SOCKET_SOCKET_L2CAP_H

#include <cstdint>

#include "btif/profiles/socket/socket.h"
#include "l2cap_def.h"

namespace bluetooth {
namespace btif {
namespace sock {

inline constexpr int K_MAX_READ_ROUNDS = 64;

inline constexpr int BTIF_SOCK_INVALID_FD = -1;
inline constexpr int BTIF_SOCK_DYNAMIC_PSM = -2;
inline constexpr int BTIF_SOCK_RFCOMM_SCN_MAX = 30;
inline constexpr int BTIF_SOCK_CHANNEL_BYTE_LEN = sizeof(int32_t);
inline constexpr uint8_t BTIF_SOCK_WAKE_BYTE = 0x01;
inline constexpr int BTIF_SOCK_REMOTE_BUSY_TIMEOUT_MS = 3000;
inline constexpr uint16_t BTIF_SOCK_L2CAP_MTU = L2CAP_DEFAULT_MTU;
inline constexpr uint16_t BTIF_SOCK_L2CAP_LOCAL_PSM_BASE = 0x3001;
inline constexpr uint16_t BTIF_SOCK_L2CAP_PSM_STEP = 2;
inline constexpr uint16_t BTIF_SOCK_L2CAP_PSM_MAX = 0x31FF;
inline constexpr uint8_t BTIF_SOCK_L2CAP_FCS = 0x01;
inline constexpr uint16_t BTIF_SOCK_L2CAP_FLUSH_TIMEOUT = 0xFFFF;
inline constexpr uint8_t BTIF_SOCK_L2CAP_RFC_MODE = L2CAP_ENHANCED_RETRANSMISSION_MODE;
inline constexpr int BTIF_SOCK_L2CAP_CONFIG_SEND_REQ = 0x01;
inline constexpr int BTIF_SOCK_L2CAP_CONFIG_RECV_RSP = 0x02;
inline constexpr int BTIF_SOCK_L2CAP_CONFIG_RECV_REQ = 0x04;
inline constexpr int BTIF_SOCK_L2CAP_CONFIG_COMPLETE =
    BTIF_SOCK_L2CAP_CONFIG_SEND_REQ | BTIF_SOCK_L2CAP_CONFIG_RECV_RSP | BTIF_SOCK_L2CAP_CONFIG_RECV_REQ;

bt_status_t ListenL2cap(int channel, int *sockFd, int flags);
bt_status_t ConnectL2cap(const RawAddress *bdAddr, const bluetooth::Uuid *uuid, int channel, int *sockFd,
    int flags);
void CleanupL2capConnections();
void CleanupL2capServers();

}  // namespace sock
}  // namespace btif
}  // namespace bluetooth

#endif  // BTIF_PROFILES_SOCKET_SOCKET_L2CAP_H
