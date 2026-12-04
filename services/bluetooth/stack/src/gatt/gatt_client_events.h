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

#ifndef BTSTACK_GATT_CLIENT_EVENTS_H
#define BTSTACK_GATT_CLIENT_EVENTS_H

#include <cstdint>

#include "att.h"

namespace OHOS {
namespace bluetooth {

class GattClientEvents {
public:
    static GattClientEvents &GetInstance();

    static void AttCallback(uint16_t connectHandle, uint16_t event,
                            void *eventData, Buffer *buffer, void *context);
    static void AttSendDataCallback(uint16_t connectHandle, int result, void *context);

private:
    GattClientEvents() = default;
    GattClientEvents(const GattClientEvents &) = delete;
    GattClientEvents &operator=(const GattClientEvents &) = delete;

    static bool IsBufferOnlyEvent(uint16_t event);
    static bool IsDiscoveryEvent(uint16_t event);
    void DispatchDiscoveryEvent(uint16_t connectHandle, uint16_t event, AttEventData *data);
    void DispatchIoEvent(uint16_t connectHandle, uint16_t event, Buffer *buffer,
                         AttEventData *data, int clientIf);
    void OnExchangeMtuResponse(uint16_t connectHandle, AttEventData *data);
    void OnErrorResponse(uint16_t connectHandle, AttEventData *data);
    void OnTransactionTimeout(uint16_t connectHandle);
    void OnReadResponse(uint16_t connectHandle, Buffer *buffer);
    void OnReadBlobResponse(uint16_t connectHandle, Buffer *buffer);
    void OnReadMultipleResponse(uint16_t connectHandle, Buffer *buffer);
    void OnWriteResponse(uint16_t connectHandle);
    void OnPrepareWriteResponse(uint16_t connectHandle);
    void OnExecuteWriteResponse(uint16_t connectHandle);
    void OnNotification(uint16_t connectHandle, AttEventData *data, Buffer *buffer, int clientIf);
    void OnIndication(uint16_t connectHandle, AttEventData *data, Buffer *buffer, int clientIf);
};

}  // namespace bluetooth
}  // namespace OHOS

#endif  // BTSTACK_GATT_CLIENT_EVENTS_H
