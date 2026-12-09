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

#ifndef BTIF_PROFILES_SOCKET_SOCKET_FD_UTIL_H
#define BTIF_PROFILES_SOCKET_SOCKET_FD_UTIL_H

#include <cstddef>
#include <cstdint>

#include "btstack.h"
#include "types/raw_address.h"

#include "hardware/bt_sock.h"

namespace btif_sock_util {

/* socket fd 读写与超时设置的基础封装 */
bool SetNonBlocking(int fd);
bool WriteFully(int fd, const void *buf, size_t len);
int WaitSocketWritable(int fd, int timeoutMs);
int SendBytes(int fd, const uint8_t *buf, size_t len);
void SetSocketSendTimeout(int fd);
int SendFdMsg(int fd, const uint8_t *buf, size_t len, int passFd);
bool SendChannel(int fd, int channel);

/* 地址编解码与连接信号组装 */
void RawToBtAddr(const RawAddress &raw, BtAddr *addr);
void BtAddrToRaw(const BtAddr *addr, RawAddress *raw);
void BuildConnectSignal(sock_connect_signal_t *signal, const RawAddress &hciAddr, int channel,
    uint16_t txMtu, uint16_t rxMtu);
void BuildConnectInfo(sock_connect_info_t *info, const RawAddress &hciAddr,
    uint16_t txMtu, uint16_t rxMtu);

} // namespace btif_sock_util

#endif // BTIF_PROFILES_SOCKET_SOCKET_FD_UTIL_H
