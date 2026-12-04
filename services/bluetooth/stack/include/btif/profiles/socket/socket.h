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

#ifndef BTIF_PROFILES_SOCKET_SOCKET_H
#define BTIF_PROFILES_SOCKET_SOCKET_H

#include <cstdint>
#include "types/raw_address.h"

#include "hardware/bluetooth.h"
#include "hardware/bt_sock.h"

namespace bluetooth {
namespace btif {
namespace sock {

/* Release all socket resources: the slot table, the poll thread and L2CAP connections/servers. */
void CleanupSockets();

bool IsSocketStopping();

}  // namespace sock
}  // namespace btif
}  // namespace bluetooth

#endif // BTIF_PROFILES_SOCKET_SOCKET_H
