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

#ifndef BTSTACK_GATT_SERVER_DB_READ_H
#define BTSTACK_GATT_SERVER_DB_READ_H

/* Read By Type declaration readers (characteristic/descriptor) live in
 * gatt_server_db_read.cpp; the GattServerManager member declarations live in
 * gatt_server_manager.h. FillUuidDeclValue is shared with
 * gatt_server_manager.cpp (Find Information / Read By Type value paths). */

#include <cstdint>

#include "types/bluetooth/uuid.h"

namespace OHOS {
namespace bluetooth {

bool FillUuidDeclValue(const ::bluetooth::Uuid &uuid, uint16_t valueLen, uint8_t *out);

}  // namespace bluetooth
}  // namespace OHOS

#endif  // BTSTACK_GATT_SERVER_DB_READ_H
